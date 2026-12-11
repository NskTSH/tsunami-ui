#include "ScenarioConfigurationView.h"
#include "WorkspaceScenarioJson_p.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <cmath>
namespace ScenarioConfigurationOps {
QJsonValue atPath(QJsonValue root, const QStringList& parts)
{
    for (const auto& part : parts) {
        if (root.isObject()) root = root.toObject().value(part);
        else if (root.isArray()) {
            bool ok = false;
            const int index = part.toInt(&ok);
            const auto array = root.toArray();
            if (!ok || index < 0 || index >= array.size()) return QJsonValue::Undefined;
            root = array.at(index);
        } else return QJsonValue::Undefined;
    }
    return root;
}

bool replacePath(QJsonValue& node, const QStringList& parts, qsizetype depth,
                 const QJsonValue& replacement, bool remove)
{
    const QString& part = parts.at(depth);
    if (node.isUndefined()) node = QJsonObject{};
    if (node.isObject()) {
        auto object = node.toObject();
        if (depth + 1 == parts.size()) {
            if (remove) object.remove(part);
            else object.insert(part, replacement);
        } else {
            auto child = object.value(part);
            if (!replacePath(child, parts, depth + 1, replacement, remove)) return false;
            object.insert(part, child);
        }
        node = object;
        return true;
    }
    if (node.isArray()) {
        auto array = node.toArray();
        bool ok = false;
        const int index = part.toInt(&ok);
        if (!ok || index < 0 || index >= array.size()) return false;
        if (depth + 1 == parts.size()) {
            if (remove) array.removeAt(index);
            else array.replace(index, replacement);
        } else {
            auto child = array.at(index);
            if (!replacePath(child, parts, depth + 1, replacement, remove)) return false;
            array.replace(index, child);
        }
        node = array;
        return true;
    }
    return false;
}

void put(QJsonObject& object, const QString& path, const QJsonValue& value)
{
    QJsonValue root(object);
    if (replacePath(root, path.split('.'), 0, value, false)) object = root.toObject();
}

QJsonObject rasterDefaults(const QString& role)
{
    const QString sourceRole = role == QStringLiteral("topobathymetry")
        ? QStringLiteral("seamless_topobathymetry") : role;
    const QString quantity = role == QStringLiteral("roughness") ? QStringLiteral("manning_coefficient")
        : role == QStringLiteral("structures") ? QStringLiteral("impermeable_face_mask") : QStringLiteral("bed_elevation");
    const QString units = role == QStringLiteral("roughness") ? QStringLiteral("s_per_m_one_third")
        : role == QStringLiteral("structures") ? QStringLiteral("bitmask_nesw") : QStringLiteral("m");
    return {
        {"asset", QJsonObject{{"role", role}, {"path", ""}, {"sha256", ""}}},
        {"format", "esri_ascii_grid"}, {"resolution_x", 30.0}, {"resolution_y", 30.0},
        {"value_uncertainty", 0.0}, {"nodata_policy", "reject"}, {"gap_fill_rule", "reject"},
        {"value_semantics", QJsonObject{{"quantity", quantity}, {"units", units}}},
        {"provenance", QJsonObject{
            {"resampling_pipeline", ""}, {"resampling_pipeline_sha256", ""},
            {"sources", QJsonArray{QJsonObject{{"id", ""}, {"role", sourceRole},
                {"version", ""}, {"license", ""}, {"uri", ""}, {"horizontal_crs", ""},
                {"axis_order", "easting,northing"}, {"vertical_datum", ""},
                {"vertical_units", "m"}, {"vertical_value_convention", "elevation_positive_up"}}}}}}
    };
}

QJsonObject coastalDefaults()
{
    return {{"schema_version", 1}, {"horizontal_crs", ""}, {"axis_order", "easting,northing"},
        {"vertical_datum", ""}, {"vertical_units", "m"},
        {"vertical_value_convention", "elevation_positive_up"}, {"still_water_level", 0.0},
        {"water_level_assumption", "still_water_only"}, {"shoreline_rule", "elevation_le_still_water"},
        {"wet_min", 0.0001}, {"h_min", 0.001}, {"minimum_display_island_area", 0.0},
        {"minimum_display_channel_width", 0.0}, {"roughness_representation", "excluded"},
        {"structures_representation", "excluded"}, {"topobathymetry", rasterDefaults("topobathymetry")},
        {"vertical_datum_transformations", QJsonArray{}}, {"extensions", QJsonObject{}}};
}

}
using namespace ScenarioConfigurationOps;
namespace {
bool fail(QString* e,const QString& m) { if(e)*e=m; return false; }
bool accept(QJsonObject& out,const QJsonObject& candidate,QString* e) {
    const auto invalid=ScenarioDocument::validateStructure(candidate);
    if(!invalid.isEmpty()) return fail(e,invalid);
    out=candidate; if(e)e->clear(); return true;
}
bool pathOk(const QString& p) { return !p.isEmpty() && p.size()<=4096 && p.count('.')<60; }
}
QJsonValue ScenarioConfigurationView::value(const QJsonObject& c,const QString& p) {
    return pathOk(p)?atPath(c,p.split('.')):QJsonValue(QJsonValue::Undefined);
}
bool ScenarioConfigurationView::setValue(QJsonObject& c,const QString& p,const QJsonValue& v,QString* e) {
    if (!WorkspaceScenarioJson::Shape(c,60,e) || !WorkspaceScenarioJson::Shape(v,60,e)) return false;
    if(!pathOk(p) || p.split('.').contains(QString{}))return fail(e,QCoreApplication::translate("ScenarioConfigurationView", "Invalid bounded field path."));
    QJsonValue candidate(c);
    if(!replacePath(candidate,p.split('.'),0,v,false))return fail(e,QCoreApplication::translate("ScenarioConfigurationView", "Cannot set %1.").arg(p));
    return accept(c,candidate.toObject(),e);
}
bool ScenarioConfigurationView::removeValue(QJsonObject& c,const QString& p,QString* e) {
    if (!WorkspaceScenarioJson::Shape(c,60,e)) return false;
    if(!pathOk(p))return fail(e,QCoreApplication::translate("ScenarioConfigurationView", "Invalid bounded field path."));
    QJsonValue candidate(c);
    if(!replacePath(candidate,p.split('.'),0,{},true))return fail(e,QCoreApplication::translate("ScenarioConfigurationView", "Cannot remove %1.").arg(p));
    return accept(c,candidate.toObject(),e);
}
bool ScenarioConfigurationView::bindRasterInput(QJsonObject& configuration_, const QString& raster, const QString& path,
                                      const QString& sha256, QString* error)
{
    if (!WorkspaceScenarioJson::Shape(configuration_,60,error)) return false;
    const auto read = [&](const QString& field) { return value(configuration_, field); };
    if (!QStringList{"topobathymetry", "roughness", "structures"}.contains(raster))
        return fail(error, QCoreApplication::translate("ScenarioConfigurationView", "Unknown coastal raster role."));
    auto candidate = configuration_;
    const QString prefix = QStringLiteral("coastal_data.%1").arg(raster);
    if (!read(prefix).isObject()) return fail(error, QCoreApplication::translate("ScenarioConfigurationView", "Enable the raster first."));
    auto asset = read(prefix + ".asset").toObject();
    asset.insert("role", raster);
    asset.insert("path", path);
    asset.insert("sha256", sha256);
    put(candidate, prefix + ".asset", asset);
    auto inputs = candidate.value("inputs").toArray();
    bool replaced = false;
    for (qsizetype index = 0; index < inputs.size(); ++index) {
        auto input = inputs.at(index).toObject();
        if (input.value("role").toString() == raster) {
            input.insert("path", path); input.insert("sha256", sha256);
            inputs.replace(index, input); replaced = true;
        }
    }
    if (!replaced) inputs.append(asset);
    candidate.insert("inputs", inputs);
    return accept(configuration_, candidate, error);
}

bool ScenarioConfigurationView::setSectionEnabled(QJsonObject& configuration_, const QString& section, bool enabled, QString* error)
{
    if (!WorkspaceScenarioJson::Shape(configuration_,60,error)) return false;
    const auto read = [&](const QString& field) { return value(configuration_, field); };
    auto candidate = configuration_;
    const bool structuresSection = section == "coastal_data.structures";
    const bool urbanSection = section == "urban_porous_drag";
    if (enabled && read(section).isObject() && !structuresSection && !urbanSection) {
        if (error) error->clear();
        return true;
    }
    QString clearInputRole;
    const auto compatibleStructures = [&](const QString& model, const QString& quantity, const QString& units) {
        return read("domain.structures_model").toString() == model &&
            read("coastal_data.structures").isObject() &&
            read("coastal_data.structures.value_semantics.quantity").toString() == quantity &&
            read("coastal_data.structures.value_semantics.units").toString() == units;
    };
    QJsonObject defaults;
    if (section == "coastal_data") defaults = coastalDefaults();
    else if (section == "coastal_patch") {
        defaults = {{"schema_version", 1}, {"model", "vertical_coastal_patch_v1"},
            {"interface_column", 4}, {"refinement_ratio", 2}, {"local_time_ratio", 2},
            {"spatial_mapping", "conservative_overlap_v1"},
            {"temporal_interpolation", "linear_coarse_endpoint_v1"},
            {"reflux_model", "per_face_scheme_flux_register_v1"}};
        put(candidate, "resources.subgrids", enabled ? 2 : 1);
        put(candidate, "resources.decomposition", enabled ? "coastal_vertical_patch_v1" : "x_stripes");
    } else if (urbanSection) {
        if (!candidate.value("coastal_data").isObject())
            return fail(error, QCoreApplication::translate("ScenarioConfigurationView", "Enable coastal data before adding urban drag."));
        defaults = {{"schema_version", 1}, {"model", "isotropic_porous_drag_v1"},
            {"drag_coefficient", 1.0}, {"characteristic_length_m", 10.0}, {"minimum_porosity", 0.1}};
        if (enabled) {
            if (read(section).isObject()) defaults = read(section).toObject();
            const bool compatible = compatibleStructures("isotropic_porous_drag_raster_v1",
                "fluid_plan_area_porosity", "dimensionless");
            // A face bitmask is not a porosity field. A model change requires a
            // new binding and provenance, never relabelling the existing asset.
            auto structures = compatible ? read("coastal_data.structures").toObject() : rasterDefaults("structures");
            if (!compatible) {
                clearInputRole = "structures";
                structures.insert("value_semantics", QJsonObject{{"quantity", "fluid_plan_area_porosity"}, {"units", "dimensionless"}});
            }
            put(candidate, "coastal_data.structures", structures);
            put(candidate, "coastal_data.structures_representation", "resolved");
            put(candidate, "domain.structures_model", "isotropic_porous_drag_raster_v1");
        } else if (read("domain.structures_model").toString() == "isotropic_porous_drag_raster_v1" ||
                   read("coastal_data.structures.value_semantics.quantity").toString() == "fluid_plan_area_porosity") {
            put(candidate, "domain.structures_model", "none");
            put(candidate, "coastal_data.structures_representation", "excluded");
            auto coastal = candidate.value("coastal_data").toObject();
            coastal.remove("structures"); candidate.insert("coastal_data", coastal);
            clearInputRole = "structures";
        }
    } else if (section == "coastal_data.roughness" || section == "coastal_data.structures") {
        if (!candidate.value("coastal_data").isObject())
            return fail(error, QCoreApplication::translate("ScenarioConfigurationView", "Enable coastal data before adding a raster."));
        const QString role = section.section('.', -1);
        defaults = rasterDefaults(role);
        put(candidate, QStringLiteral("coastal_data.%1_representation").arg(role), enabled ? "resolved" : "excluded");
        if (role == "roughness") put(candidate, "domain.friction_model", enabled ? "manning_raster" : "none");
        if (role == "structures") {
            const bool compatible = compatibleStructures("impermeable_face_barrier_raster",
                "impermeable_face_mask", "bitmask_nesw");
            if (enabled && compatible) defaults = read(section).toObject();
            else clearInputRole = role;
            candidate.remove("urban_porous_drag");
            put(candidate, "domain.structures_model", enabled ? "impermeable_face_barrier_raster" : "none");
        } else if (!enabled) clearInputRole = role;
    } else return fail(error, QCoreApplication::translate("ScenarioConfigurationView", "Unknown optional scenario section."));
    QJsonValue root(candidate);
    if (!replacePath(root, section.split('.'), 0, defaults, !enabled))
        return fail(error, QCoreApplication::translate("ScenarioConfigurationView", "Cannot change this section."));
    candidate = root.toObject();
    if (!clearInputRole.isEmpty()) {
        auto inputs = candidate.value("inputs").toArray();
        for (qsizetype index = inputs.size(); index > 0; --index)
            if (inputs.at(index - 1).toObject().value("role").toString() == clearInputRole) inputs.removeAt(index - 1);
        candidate.insert("inputs", inputs);
    }
    return accept(configuration_, candidate, error);
}

ScenarioGeometry ScenarioConfigurationView::geometry(const QJsonObject& configuration_)
{
    const auto read = [&](const QString& field) { return value(configuration_, field); };
    ScenarioGeometry result;
    result.columns = read("grid.columns").toDouble(); result.rows = read("grid.rows").toDouble();
    result.dx = read("grid.x.step").toDouble(); result.dy = read("grid.y.step").toDouble();
    const auto firstXValue = read("grid.registration.first_cell_center_x");
    const auto firstYValue = read("grid.registration.first_cell_center_y");
    const QString registration = read("grid.registration.model").toString();
    if (result.columns < 2 || result.rows < 2 || result.dx <= 0 || result.dy <= 0 ||
        !firstXValue.isDouble() || !firstYValue.isDouble() ||
        (registration != "axis_aligned_cell_center_v1" &&
         registration != "axis_aligned_north_to_south_cell_center_v1")) {
        result.summary = QCoreApplication::translate("ScenarioEditor",
            "Set grid rows, columns, spacing and cell-center registration to preview geometry.");
        return result;
    }
    const double firstX = firstXValue.toDouble();
    const double firstY = firstYValue.toDouble();
    result.west = firstX - 0.5 * result.dx;
    result.east = result.west + result.columns * result.dx;
    const bool northFirst = registration == "axis_aligned_north_to_south_cell_center_v1";
    result.south = northFirst ? firstY - (result.rows - 0.5) * result.dy : firstY - 0.5 * result.dy;
    result.north = result.south + result.rows * result.dy;
    if (!std::isfinite(result.west) || !std::isfinite(result.east) || !std::isfinite(result.south) || !std::isfinite(result.north) ||
        result.east <= result.west || result.north <= result.south) {
        result.summary = QCoreApplication::translate("ScenarioEditor",
            "Grid extent exceeds the finite numeric range or available coordinate precision."); return result;
    }
    result.available = true;
    result.summary = QCoreApplication::translate("ScenarioEditor",
        "%1 columns x %2 rows (%3 cells)\nSpacing: %4 x %5 CRS units\nX: [%6, %7]\nY: [%8, %9]")
        .arg(result.columns, 0, 'g', 12).arg(result.rows, 0, 'g', 12)
        .arg(result.columns * result.rows, 0, 'g', 12).arg(result.dx, 0, 'g', 12).arg(result.dy, 0, 'g', 12)
        .arg(result.west, 0, 'g', 12).arg(result.east, 0, 'g', 12).arg(result.south, 0, 'g', 12).arg(result.north, 0, 'g', 12);
    if (read("coastal_patch").isObject()) {
        result.interfaceColumn = read("coastal_patch.interface_column").toDouble();
        result.refinementRatio = read("coastal_patch.refinement_ratio").toDouble();
        result.localTimeRatio = read("coastal_patch.local_time_ratio").toDouble();
        result.summary += QCoreApplication::translate("ScenarioEditor",
            "\nPatch interface X: %1\nOffshore tangent spacing: %2\nCoastal substep: %3 s")
            .arg(result.west + result.interfaceColumn * result.dx, 0, 'g', 12)
            .arg(result.dy * result.refinementRatio, 0, 'g', 12)
            .arg(result.localTimeRatio > 0 ? read("time.step_seconds").toDouble() / result.localTimeRatio : 0.0, 0, 'g', 12);
    }
    return result;
}
