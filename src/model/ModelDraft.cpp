#include "ModelDraft.h"

#include "DomainPreparationSpec.h"
#include "RasterSource.h"
#include "ModelDraftJson_p.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

#include <cmath>
#include <limits>

namespace {
bool Fail(QString* error, const QString& text)
{
    if (error) *error = text;
    return false;
}
bool Keys(const QJsonObject& value, const QSet<QString>& required, const QSet<QString>& optional = {})
{
    for (const auto& key : required) if (!value.contains(key)) return false;
    for (auto it = value.constBegin(); it != value.constEnd(); ++it)
        if (!required.contains(it.key()) && !optional.contains(it.key())) return false;
    return true;
}
bool Text(const QJsonValue& value, qsizetype maximum)
{
    if (!value.isString() || value.toString().size() > maximum) return false;
    for (const auto c : value.toString()) if (c.unicode() < 32 || c.unicode() == 127) return false;
    return true;
}
bool Number(const QJsonValue& value, double minimum, double maximum, bool integer = false)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    return std::isfinite(number) && number >= minimum && number <= maximum && (!integer || std::floor(number) == number);
}
bool Choice(const QJsonValue& value, const QStringList& choices)
{
    return value.isString() && choices.contains(value.toString());
}

bool ModelJsonBudget(const ModelDraft& draft, QString* error)
{
    QJsonObject shell{{"schema_version", ModelDraft::SchemaVersion},
        {"domain_preparation", QJsonObject{}}, {"buildings", QJsonArray{}}, {"rf_profile", QJsonObject{}}};
    if (draft.engineering) shell.insert(QStringLiteral("engineering"), QJsonObject{});
    qsizetype used = QJsonDocument(shell).toJson(QJsonDocument::Compact).size() - 6 - (draft.engineering ? 2 : 0);
    qsizetype nodes = 3; // Model root, schema number and the buildings array.
    const auto take = [&](qsizetype amount) {
        if (amount < 0 || amount > ModelDraft::MaximumDocumentBytes - used) return false;
        used += amount; return true;
    };
    const auto part = [&](const QJsonValue& value) {
        qsizetype bytes = 0;
        return ModelDraftJson::CountCompact(value, ModelDraft::MaximumDocumentBytes - used, bytes, error, &nodes) && take(bytes);
    };
    if (!part(draft.domainPreparation) || !take(2 + (draft.buildings.isEmpty() ? 0 : draft.buildings.size() - 1)))
        return Fail(error, QStringLiteral("Model draft exceeds the combined4MiB metadata budget."));
    for (const auto& building : draft.buildings) if (!part(building.toJson())) return false;
    if (!part(draft.rfProfile.toJson())) return false;
    // EngineeringDraft admitted its own bounded typed writer first. It does
    // not gain a separate allowance inside the complete ModelDraft.
    return !draft.engineering || part(draft.engineering->toJson());
}
}

bool ModelDraft::validateDomainPreparation(const QJsonObject& value, QString* error)
{
    if (error) error->clear();
    if (!WorkspaceScenarioJson::Shape(value, WorkspaceScenarioJson::MaximumConfigurationDepth, error)) return false;
    if (value.isEmpty()) return true;
    qsizetype encoded = 0;
    if (!ModelDraftJson::CountCompact(value, MaximumDocumentBytes, encoded, error))
        return Fail(error, QStringLiteral("Domain authoring draft exceeds its metadata budget."));
    if (!Keys(value, {"schema_version", "source_path", "output_directory", "horizontal_crs", "vertical_datum",
            "crop_enabled", "crop_row", "crop_column", "crop_rows", "crop_columns", "refinement_ratio", "build_mesh",
            "definition_enabled", "definition", "runup"}, {"prepared_manifest_path", "raster_import"}) ||
        !Number(value.value("schema_version"), 1, 1, true))
        return Fail(error, QStringLiteral("Domain draft requires the complete known version-1 fields."));
    if (value.contains("raster_import")) {
        RasterImportOptions options;
        if (!value.value("raster_import").isObject() ||
            !RasterImportOptions::fromJson(value.value("raster_import").toObject(), options, error))
            return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Domain raster import options are invalid."));
    }
    for (const QString& key : {QStringLiteral("source_path"), QStringLiteral("output_directory"),
            QStringLiteral("horizontal_crs"), QStringLiteral("vertical_datum")})
        if (!Text(value.value(key), 4096)) return Fail(error, QStringLiteral("Domain draft text is invalid: %1").arg(key));
    if (value.contains("prepared_manifest_path") && !Text(value.value("prepared_manifest_path"), 4096))
        return Fail(error, QStringLiteral("Prepared manifest locator must be bounded text."));
    for (const QString& key : {QStringLiteral("crop_enabled"), QStringLiteral("build_mesh"), QStringLiteral("definition_enabled")})
        if (!value.value(key).isBool()) return Fail(error, QStringLiteral("Domain draft flag is not boolean: %1").arg(key));
    for (const QString& key : {QStringLiteral("crop_row"), QStringLiteral("crop_column")})
        if (!Number(value.value(key), 0, std::numeric_limits<int>::max(), true))
            return Fail(error, QStringLiteral("Domain draft ROI origin must be a bounded nonnegative integer."));
    for (const QString& key : {QStringLiteral("crop_rows"), QStringLiteral("crop_columns")})
        if (!Number(value.value(key), 1, std::numeric_limits<int>::max(), true))
            return Fail(error, QStringLiteral("Domain draft ROI extent must be a bounded positive integer."));
    if (!Number(value.value("refinement_ratio"), 1, 64, true) || !value.value("definition").isObject() ||
        !DomainPreparationSpec::validateDefinition(value.value("definition").toObject(), 0, 0, error))
        return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Domain draft refinement or hierarchy is invalid."));
    if (!value.value("runup").isObject()) return Fail(error, QStringLiteral("Domain draft runup options must be an object."));
    const auto runup = value.value("runup").toObject();
    if (!Keys(runup, {"solver_id", "still_water_level", "step_seconds", "steps", "max_cfl", "hierarchy_time_stepping",
            "dry_depth", "dynamic_adaptation", "adaptation_interval", "maximum_refinement_levels", "maximum_elements",
            "refine_threshold", "coarsen_threshold", "refine_wet_front", "boundary_model", "patch_enabled", "interface_column",
            "patch_ratio", "source_license", "source_version", "wave_enabled", "center_x", "center_y", "semi_axis_x", "semi_axis_y",
            "amplitude", "rotation_degrees"}))
        return Fail(error, QStringLiteral("Domain draft runup options have missing or unknown fields."));
    if (!Choice(runup.value("solver_id"), {"coastal-legacy-fv-cpu", "coastal-fv-reference-cpu", "coastal-structures-reference-cpu", "prepared-hierarchy-fv-cpu", "prepared-mesh-dg-cpu", "prepared-adaptive-dg-cpu"}) ||
        !Choice(runup.value("hierarchy_time_stepping"), {"synchronous", "local"}) ||
        !Choice(runup.value("boundary_model"), {"reflective", "absorbing"}) ||
        !Text(runup.value("source_license"), 1024) || !Text(runup.value("source_version"), 1024))
        return Fail(error, QStringLiteral("Domain draft runup selection or provenance text is invalid."));
    for (const QString& key : {QStringLiteral("dynamic_adaptation"), QStringLiteral("refine_wet_front"), QStringLiteral("patch_enabled"), QStringLiteral("wave_enabled")})
        if (!runup.value(key).isBool()) return Fail(error, QStringLiteral("Domain draft runup flag is not boolean: %1").arg(key));
    for (const QString& key : {QStringLiteral("still_water_level"), QStringLiteral("center_x"), QStringLiteral("center_y"), QStringLiteral("amplitude")})
        if (!Number(runup.value(key), -1e12, 1e12)) return Fail(error, QStringLiteral("Domain draft physical value must be finite and bounded: %1").arg(key));
    for (const QString& key : {QStringLiteral("semi_axis_x"), QStringLiteral("semi_axis_y")})
        if (!Number(runup.value(key), 1e-12, 1e12)) return Fail(error, QStringLiteral("Domain draft wave semi-axis must be positive."));
    if (!Number(runup.value("step_seconds"), 1e-12, 1e12) ||
        !Number(runup.value("steps"), 1, std::numeric_limits<int>::max(), true) ||
        !Number(runup.value("max_cfl"), 1e-12, 0.45) ||
        !Number(runup.value("dry_depth"), 1e-12, 1e-2) ||
        !Number(runup.value("adaptation_interval"), 1, 100000, true) ||
        !Number(runup.value("maximum_refinement_levels"), 0, 6, true) ||
        !Number(runup.value("maximum_elements"), 2, 20000, true) ||
        !Number(runup.value("refine_threshold"), 1e-12, 1e12) ||
        !Number(runup.value("coarsen_threshold"), 0, 1e12) ||
        !Number(runup.value("interface_column"), 3, std::numeric_limits<int>::max(), true) ||
        !Number(runup.value("patch_ratio"), 2, 64, true) || !Number(runup.value("rotation_degrees"), -180, 180))
        return Fail(error, QStringLiteral("Domain draft runup numbers exceed supported authoring bounds."));
    // Cross-profile numerical admission belongs to buildRunupConfiguration.
    // For example, an unfinished coarsen/refine pair remains a valid draft.
    return true;
}

bool ModelDraft::validateAuthoringParts(QString* error) const
{
    if (error) error->clear();
    if (!WorkspaceScenarioJson::Shape(domainPreparation, WorkspaceScenarioJson::MaximumConfigurationDepth, error)) return false;
    if (buildings.size() > MaximumBuildings)
        return Fail(error, QStringLiteral("A model draft supports at most 1024 buildings."));
    qsizetype vertices = 0;
    QSet<QString> ids;
    for (const auto& building : buildings) {
        if (building.footprint.size() > MaximumTotalVertices - vertices)
            return Fail(error, QStringLiteral("Model draft building vertices exceed the shared 65536 budget."));
        vertices += building.footprint.size();
        if (!building.validate(error)) return false;
        if (ids.contains(building.id)) return Fail(error, QStringLiteral("Building IDs must be unique in a model draft."));
        ids.insert(building.id);
    }
    if (!rfProfile.validate(error) || !validateDomainPreparation(domainPreparation, error)) return false;
    if (engineering && !engineering->validate(error)) return false;
    if (!ModelJsonBudget(*this, error)) return false;
    return true;
}

bool ModelDraft::validate(QString* error) const
{
    return validateAuthoringParts(error) && (!engineering || engineering->crossValidate(buildings, rfProfile, error));
}

QJsonObject ModelDraft::toJson() const
{
    if (!validate()) return {};
    return toAuthoringJson(); // One bounded writer; accepted refs were checked above.
}

QJsonObject ModelDraft::toAuthoringJson(QString* error) const
{
    if (!validateAuthoringParts(error)) return {};
    QJsonArray catalog;
    for (const auto& building : buildings) catalog.append(building.toJson());
    QJsonObject object{{"schema_version", SchemaVersion}, {"domain_preparation", domainPreparation},
            {"buildings", catalog}, {"rf_profile", rfProfile.toJson()}};
    EngineeringDraft::writeOptionalField(object, engineering);
    return object;
}

bool ModelDraft::fromAuthoringJson(const QJsonValue& value, ModelDraft& output, QString* error)
{
    if (error) error->clear();
    if (!WorkspaceScenarioJson::Shape(value, WorkspaceScenarioJson::MaximumDepth, error)) return false;
    if (!value.isObject()) return Fail(error, QStringLiteral("Model draft must be an object."));
    const auto object = value.toObject();
    if (!Keys(object, {"schema_version", "domain_preparation", "buildings", "rf_profile"}, {"engineering"}) ||
        !Number(object.value("schema_version"), SchemaVersion, SchemaVersion, true) ||
        !object.value("domain_preparation").isObject() || !object.value("buildings").isArray() ||
        object.value("buildings").toArray().size() > MaximumBuildings)
        return Fail(error, QStringLiteral("Model draft requires the complete bounded version-1 schema."));
    ModelDraft candidate;
    candidate.domainPreparation = object.value("domain_preparation").toObject();
    if (!RfDesignProfile::fromJson(object.value("rf_profile"), candidate.rfProfile, error)) return false;
    for (const auto& entry : object.value("buildings").toArray()) {
        BuildingModel building;
        if (!BuildingModel::fromJson(entry, building, error)) return false;
        candidate.buildings.append(std::move(building));
    }
    if (!EngineeringDraft::readOptionalField(object, candidate.engineering, error) || !candidate.validateAuthoringParts(error)) return false;
    output = std::move(candidate);
    if (error) error->clear();
    return true;
}

bool ModelDraft::fromJson(const QJsonValue& value, ModelDraft& output, QString* error)
{
    ModelDraft candidate;
    if (!fromAuthoringJson(value, candidate, error) || !candidate.validate(error)) return false;
    output = std::move(candidate); return true;
}

QByteArray ModelDraft::fingerprint() const
{
    const auto object = toJson();
    return object.isEmpty() ? QByteArray{} : QCryptographicHash::hash(QJsonDocument(object).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex();
}

bool ModelDraft::operator==(const ModelDraft& other) const
{
    return toJson() == other.toJson();
}
