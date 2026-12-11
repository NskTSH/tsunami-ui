#include "ScenarioDocument.h"
#include "ScenarioConfigurationView.h"
#include "WorkspaceScenarioJson_p.h"
#include "NativeFilePath.h"
#include "ProjectAssetPromotion.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QCryptographicHash>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace {
using namespace ScenarioConfigurationOps;

constexpr qint64 MaximumScenarioBytes = 16 * 1024 * 1024;

QString Digest(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

struct ScenarioRevision
{
    bool exists = false;
    qint64 size = 0;
    QString sha256;
};

bool CaptureRevision(const QString& path, ScenarioRevision& revision, QString* error,
                     const LoadControl& control, qint64 maximumBytes)
{
    if (control.isCancelled()) return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig save cancelled."));
    if (!ProjectAssetPromotion::validatePath(path, false, error)) return false;
    const QFileInfo info(path);
    if (!info.exists()) {
        revision = {};
        return true;
    }
    QFile file(path);
    if (!info.isFile() || !file.open(QIODevice::ReadOnly))
        return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig destination is unavailable or changed on disk."));
    const qint64 size = file.size();
    if (size > maximumBytes)
        return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig destination is unavailable or changed on disk."));
    LoadControl bounded = control;
    bounded.cancelled = [&] { return control.isCancelled() || file.pos() > maximumBytes; };
    const QString sha256 = LoadIo::HashFile(file, bounded, QStringLiteral("scenario_source_revision"));
    if (sha256.isEmpty() || file.size() != size || file.pos() != size)
        return fail(error, control.isCancelled() ? QCoreApplication::translate("ScenarioDocument", "RunConfig save cancelled.")
            : QCoreApplication::translate("ScenarioDocument", "RunConfig destination is unavailable or changed on disk."));
    if (!ProjectAssetPromotion::validatePath(path, false, error)) return false;
    revision = {true, size, sha256};
    return true;
}

QString SaveLockPath(const QString& path)
{
    const QFileInfo target(path);
    QString identity = target.canonicalFilePath();
    if (identity.isEmpty()) identity = target.absoluteDir().canonicalPath() + '/' + target.fileName();
    identity = QDir::fromNativeSeparators(QDir::cleanPath(identity));
#ifdef Q_OS_WIN
    identity = identity.toCaseFolded();
#endif
    return target.absoluteDir().filePath(QStringLiteral(".nsktsh-scenario-save-%1.lock").arg(Digest(identity.toUtf8())));
}

void rebasePath(QJsonObject& configuration, const QString& key,
                const QDir& from, const QDir& to)
{
    const auto value = atPath(configuration, key.split('.'));
    if (!value.isString() || value.toString().isEmpty() || QDir::isAbsolutePath(value.toString())) return;
    put(configuration, key, to.relativeFilePath(from.absoluteFilePath(value.toString())));
}

// Only RunConfig's registered source locators are lifetime dependencies.
// Extension objects and arbitrary JSON strings never become filesystem reads.
QStringList RegisteredScenarioPaths(const QJsonObject& configuration, const QString& source)
{
    QStringList paths;
    if (!source.isEmpty()) paths.append(source);
    const QString base = source.isEmpty() ? QDir::currentPath() : QFileInfo(source).absolutePath();
    const auto resolved = ScenarioDocument::resolveInputPaths(configuration, base);
    const auto add = [&](const QJsonValue& value) {
        if (value.isString() && !value.toString().isEmpty()) paths.append(value.toString());
    };
    for (const auto& input : resolved.value(QStringLiteral("inputs")).toArray())
        add(input.toObject().value(QStringLiteral("path")));
    for (const auto& role : {QStringLiteral("topobathymetry"), QStringLiteral("roughness"), QStringLiteral("structures")})
        add(atPath(resolved, {QStringLiteral("coastal_data"), role, QStringLiteral("asset"), QStringLiteral("path")}));
    for (const auto& transform : atPath(resolved, {QStringLiteral("coastal_data"), QStringLiteral("vertical_datum_transformations")}).toArray())
        add(transform.toObject().value(QStringLiteral("report")).toObject().value(QStringLiteral("path")));
    paths.removeDuplicates();
    return paths;
}

} // namespace

const QVector<ScenarioField>& ScenarioDocument::fields()
{
    using Kind = ScenarioField::Kind;
    static const QVector<ScenarioField> result = []() {
        QVector<ScenarioField> fields;
        constexpr auto runSection = QT_TRANSLATE_NOOP("ScenarioEditor", "Run");
        constexpr auto solverSection = QT_TRANSLATE_NOOP("ScenarioEditor", "Solver options");
        constexpr auto gridSection = QT_TRANSLATE_NOOP("ScenarioEditor", "Grid");
        constexpr auto boundarySection = QT_TRANSLATE_NOOP("ScenarioEditor", "Boundary");
        constexpr auto coastalSection = QT_TRANSLATE_NOOP("ScenarioEditor", "Coastal data");
        constexpr auto patchSection = QT_TRANSLATE_NOOP("ScenarioEditor", "Nested patch");
        constexpr auto urbanSection = QT_TRANSLATE_NOOP("ScenarioEditor", "Urban drag");
        constexpr auto outputSection = QT_TRANSLATE_NOOP("ScenarioEditor", "Output");
        const auto add = [&](const char* path, const char* label, const char* section,
                             Kind kind = Kind::Text, QStringList choices = {}, bool optional = false) {
            fields.push_back({QString::fromLatin1(path), QString::fromLatin1(label),
                              QString::fromLatin1(section), kind, choices, optional});
        };
        add("solver.id", QT_TRANSLATE_NOOP("ScenarioEditor", "Solver"), runSection, Kind::Text,
            {"coastal-legacy-fv-cpu", "coastal-fv-reference-cpu", "prepared-hierarchy-fv-cpu", "prepared-mesh-dg-cpu", "prepared-adaptive-dg-cpu", "maccormack"});
        add("solver.version", QT_TRANSLATE_NOOP("ScenarioEditor", "Solver version"), runSection);
        add("execution_mode", QT_TRANSLATE_NOOP("ScenarioEditor", "Execution mode"), runSection, Kind::Text, {"developer", "production"});
        add("product_scope", QT_TRANSLATE_NOOP("ScenarioEditor", "Product scope"), runSection, Kind::Text,
            {"moving_shoreline_runup", "onshore_inundation", "nearshore_fixed_coast", "propagation_only"});
        add("precision", QT_TRANSLATE_NOOP("ScenarioEditor", "Precision"), runSection, Kind::Text, {"float64", "float32"});
        add("time.step_seconds", QT_TRANSLATE_NOOP("ScenarioEditor", "Time step (s)"), runSection, Kind::Number);
        add("time.steps", QT_TRANSLATE_NOOP("ScenarioEditor", "Time steps"), runSection, Kind::Integer);
        add("time.horizon_seconds", QT_TRANSLATE_NOOP("ScenarioEditor", "Horizon (s)"), runSection, Kind::Number);
        add("safety.max_cfl", QT_TRANSLATE_NOOP("ScenarioEditor", "Maximum CFL"), runSection, Kind::Number);
        add("resources.threads", QT_TRANSLATE_NOOP("ScenarioEditor", "CPU threads"), runSection, Kind::Integer);
        add("resources.subgrids", QT_TRANSLATE_NOOP("ScenarioEditor", "Subgrids"), runSection, Kind::Integer);
        add("resources.decomposition", QT_TRANSLATE_NOOP("ScenarioEditor", "Decomposition"), runSection, Kind::Text,
            {"x_stripes", "coastal_vertical_patch_v1"});
        add("solver.options.gravity_m_per_s2", QT_TRANSLATE_NOOP("ScenarioEditor", "Gravity (m/s2, decimal text)"), solverSection);
        add("solver.options.still_water_level", QT_TRANSLATE_NOOP("ScenarioEditor", "Prepared-domain still water level (m, decimal text)"), solverSection, Kind::Text, {}, true);
        add("solver.options.time_stepping", QT_TRANSLATE_NOOP("ScenarioEditor", "Hierarchy time stepping"), solverSection, Kind::Text, {"synchronous", "local"}, true);
        add("solver.options.dry_depth", QT_TRANSLATE_NOOP("ScenarioEditor", "DG dry depth / momentum limiter threshold (m, decimal text)"), solverSection, Kind::Text, {}, true);
        add("solver.options.adaptation", QT_TRANSLATE_NOOP("ScenarioEditor", "DG mesh adaptation during run"), solverSection, Kind::Text, {"disabled", "dynamic"}, true);
        add("solver.options.adapt_interval_steps", QT_TRANSLATE_NOOP("ScenarioEditor", "Adapt every N output steps (integer text)"), solverSection, Kind::Text, {}, true);
        add("solver.options.adapt_max_levels", QT_TRANSLATE_NOOP("ScenarioEditor", "Maximum refinement depth (integer text)"), solverSection, Kind::Text, {}, true);
        add("solver.options.adapt_max_elements", QT_TRANSLATE_NOOP("ScenarioEditor", "Maximum triangles (integer text)"), solverSection, Kind::Text, {}, true);
        add("solver.options.adapt_refine_threshold", QT_TRANSLATE_NOOP("ScenarioEditor", "Refinement indicator threshold (decimal text)"), solverSection, Kind::Text, {}, true);
        add("solver.options.adapt_coarsen_threshold", QT_TRANSLATE_NOOP("ScenarioEditor", "Coarsening indicator threshold (decimal text)"), solverSection, Kind::Text, {}, true);
        add("solver.options.adapt_wet_front", QT_TRANSLATE_NOOP("ScenarioEditor", "Refine wet/dry front"), solverSection, Kind::Text, {"true", "false"}, true);
        add("solver.options.velocity_desingularization_depth_m", QT_TRANSLATE_NOOP("ScenarioEditor", "Velocity regularization depth (m, decimal text)"), solverSection);
        add("solver.options.spatial_discretization", QT_TRANSLATE_NOOP("ScenarioEditor", "Spatial discretization"), solverSection, Kind::Text, {"hr_hll_first_order"});
        add("solver.options.time_integrator", QT_TRANSLATE_NOOP("ScenarioEditor", "Time integrator"), solverSection, Kind::Text, {"ssp_rk2"});
        add("solver.options.numerical_flux_policy", QT_TRANSLATE_NOOP("ScenarioEditor", "Numerical flux"), solverSection, Kind::Text, {"hll_v1"});
        add("solver.options.topographic_source_policy", QT_TRANSLATE_NOOP("ScenarioEditor", "Topographic source"), solverSection, Kind::Text, {"audusse_hydrostatic_face_v1"});
        add("solver.options.stage_state_policy", QT_TRANSLATE_NOOP("ScenarioEditor", "Stage-state policy"), solverSection, Kind::Text, {"positivity_clip_v1"});
        add("solver.options.cfl_step_policy", QT_TRANSLATE_NOOP("ScenarioEditor", "CFL policy"), solverSection, Kind::Text, {"fixed_reject_v1"});
        add("solver.options.flux_admissibility_policy", QT_TRANSLATE_NOOP("ScenarioEditor", "Flux admission"), solverSection, Kind::Text, {"positivity_clip_v1"});
        add("solver.options.wet_dry_deficit_policy", QT_TRANSLATE_NOOP("ScenarioEditor", "Wet/dry deficit ledger"), solverSection, Kind::Text, {"signed_ssp_rk2_clip_budget_v1"});
        add("domain.coordinate_system", QT_TRANSLATE_NOOP("ScenarioEditor", "Coordinates"), gridSection, Kind::Text, {"cartesian", "spherical"});
        add("domain.center_latitude_radians", QT_TRANSLATE_NOOP("ScenarioEditor", "Center latitude (rad)"), gridSection, Kind::Number, {}, true);
        add("grid.columns", QT_TRANSLATE_NOOP("ScenarioEditor", "Columns"), gridSection, Kind::Integer);
        add("grid.rows", QT_TRANSLATE_NOOP("ScenarioEditor", "Rows"), gridSection, Kind::Integer);
        add("grid.x.step", QT_TRANSLATE_NOOP("ScenarioEditor", "X spacing (CRS units)"), gridSection, Kind::Number);
        add("grid.y.step", QT_TRANSLATE_NOOP("ScenarioEditor", "Y spacing (CRS units)"), gridSection, Kind::Number);
        add("grid.x.spacing_model", QT_TRANSLATE_NOOP("ScenarioEditor", "X spacing model"), gridSection, Kind::Text, {"constant", "spherical_lonlat_rows_v1"});
        add("grid.y.spacing_model", QT_TRANSLATE_NOOP("ScenarioEditor", "Y spacing model"), gridSection, Kind::Text, {"constant", "spherical_lonlat_rows_v1"});
        add("grid.registration.model", QT_TRANSLATE_NOOP("ScenarioEditor", "Registration"), gridSection, Kind::Text,
            {"axis_aligned_cell_center_v1", "axis_aligned_north_to_south_cell_center_v1"});
        add("grid.registration.first_cell_center_x", QT_TRANSLATE_NOOP("ScenarioEditor", "First cell center X"), gridSection, Kind::Number);
        add("grid.registration.first_cell_center_y", QT_TRANSLATE_NOOP("ScenarioEditor", "First cell center Y"), gridSection, Kind::Number);
        const QStringList boundaries = {"absorbing", "reflective", "legacy_exchange_0", "legacy_exchange_1",
            "legacy_exchange_2", "legacy_exchange_3", "legacy_exchange_4", "legacy_exchange_5", "legacy_exchange_6", "legacy_exchange_7"};
        add("domain.boundary_model", QT_TRANSLATE_NOOP("ScenarioEditor", "Boundary policy"), boundarySection, Kind::Text, boundaries);
        add("domain.intermediate_boundary_model", QT_TRANSLATE_NOOP("ScenarioEditor", "Intermediate-stage boundary"), boundarySection, Kind::Text, boundaries);
        add("domain.shoreline_model", QT_TRANSLATE_NOOP("ScenarioEditor", "Shoreline model"), boundarySection, Kind::Text,
            {"moving_hydrostatic_reconstruction", "fixed_depth_cutoff"});
        add("domain.wet_dry_model", QT_TRANSLATE_NOOP("ScenarioEditor", "Wet/dry model"), boundarySection, Kind::Text,
            {"positivity_depth_threshold", "minimum_depth_threshold", "positivity_preserving_p1_v1"});
        add("domain.friction_model", QT_TRANSLATE_NOOP("ScenarioEditor", "Friction model"), boundarySection, Kind::Text,
            {"none", "manning_raster", "uniform_manning"});
        add("domain.structures_model", QT_TRANSLATE_NOOP("ScenarioEditor", "Structures model"), boundarySection, Kind::Text,
            {"none", "impermeable_face_barrier_raster", "isotropic_porous_drag_raster_v1"});
        add("coastal_data.horizontal_crs", QT_TRANSLATE_NOOP("ScenarioEditor", "Horizontal CRS"), coastalSection);
        add("coastal_data.axis_order", QT_TRANSLATE_NOOP("ScenarioEditor", "Axis order"), coastalSection, Kind::Text, {"easting,northing", "longitude,latitude"});
        add("coastal_data.vertical_datum", QT_TRANSLATE_NOOP("ScenarioEditor", "Vertical datum"), coastalSection);
        add("coastal_data.vertical_units", QT_TRANSLATE_NOOP("ScenarioEditor", "Vertical units"), coastalSection, Kind::Text, {"m"});
        add("coastal_data.vertical_value_convention", QT_TRANSLATE_NOOP("ScenarioEditor", "Vertical values"), coastalSection, Kind::Text,
            {"elevation_positive_up", "depth_positive_down"});
        add("coastal_data.still_water_level", QT_TRANSLATE_NOOP("ScenarioEditor", "Still-water level (m)"), coastalSection, Kind::Number);
        add("coastal_data.water_level_assumption", QT_TRANSLATE_NOOP("ScenarioEditor", "Water-level assumption"), coastalSection);
        add("coastal_data.subsidence_meters", QT_TRANSLATE_NOOP("ScenarioEditor", "Subsidence (m, optional)"), coastalSection, Kind::Number, {}, true);
        add("coastal_data.shoreline_rule", QT_TRANSLATE_NOOP("ScenarioEditor", "Shoreline extraction rule"), coastalSection);
        add("coastal_data.wet_min", QT_TRANSLATE_NOOP("ScenarioEditor", "Wetting threshold (m)"), coastalSection, Kind::Number);
        add("coastal_data.h_min", QT_TRANSLATE_NOOP("ScenarioEditor", "Minimum water depth (m)"), coastalSection, Kind::Number);
        add("coastal_data.minimum_display_island_area", QT_TRANSLATE_NOOP("ScenarioEditor", "Display island area (m2)"), coastalSection, Kind::Number);
        add("coastal_data.minimum_display_channel_width", QT_TRANSLATE_NOOP("ScenarioEditor", "Display channel width (m)"), coastalSection, Kind::Number);
        add("coastal_data.roughness_representation", QT_TRANSLATE_NOOP("ScenarioEditor", "Roughness representation"), coastalSection, Kind::Text,
            {"excluded", "parameterized", "resolved"});
        add("coastal_data.structures_representation", QT_TRANSLATE_NOOP("ScenarioEditor", "Structures representation"), coastalSection, Kind::Text,
            {"excluded", "parameterized", "resolved"});
        for (const char* roleKey : {QT_TRANSLATE_NOOP("ScenarioEditor", "topobathymetry"),
                                    QT_TRANSLATE_NOOP("ScenarioEditor", "roughness"),
                                    QT_TRANSLATE_NOOP("ScenarioEditor", "structures")}) {
            const QString role = QString::fromLatin1(roleKey);
            const QString prefix = QStringLiteral("coastal_data.") + role + '.';
            const auto raster = [&](const char* suffix, const char* label, Kind kind = Kind::Text,
                                    QStringList choices = {}) {
                fields.push_back({prefix + QLatin1String(suffix), QString::fromLatin1(label), role,
                                  kind, choices, false});
            };
            raster("asset.path", QT_TRANSLATE_NOOP("ScenarioEditor", "Raster file"));
            raster("asset.sha256", QT_TRANSLATE_NOOP("ScenarioEditor", "Asset SHA-256"));
            raster("format", QT_TRANSLATE_NOOP("ScenarioEditor", "Format"), Kind::Text, {"esri_ascii_grid", "geotiff"});
            raster("resolution_x", QT_TRANSLATE_NOOP("ScenarioEditor", "Source X resolution"), Kind::Number);
            raster("resolution_y", QT_TRANSLATE_NOOP("ScenarioEditor", "Source Y resolution"), Kind::Number);
            raster("value_uncertainty", QT_TRANSLATE_NOOP("ScenarioEditor", "Value uncertainty"), Kind::Number);
            raster("value_semantics.quantity", QT_TRANSLATE_NOOP("ScenarioEditor", "Physical quantity"));
            raster("value_semantics.units", QT_TRANSLATE_NOOP("ScenarioEditor", "Quantity units"));
            raster("nodata_policy", QT_TRANSLATE_NOOP("ScenarioEditor", "NODATA policy"), Kind::Text, {"reject"});
            raster("gap_fill_rule", QT_TRANSLATE_NOOP("ScenarioEditor", "Gap-fill rule"), Kind::Text, {"reject"});
            raster("provenance.resampling_pipeline", QT_TRANSLATE_NOOP("ScenarioEditor", "Resampling pipeline"));
            raster("provenance.resampling_pipeline_sha256", QT_TRANSLATE_NOOP("ScenarioEditor", "Pipeline SHA-256"));
        }
        add("coastal_patch.interface_column", QT_TRANSLATE_NOOP("ScenarioEditor", "Interface source-grid column"), patchSection, Kind::Integer);
        add("coastal_patch.refinement_ratio", QT_TRANSLATE_NOOP("ScenarioEditor", "Tangent refinement ratio (2..64)"), patchSection, Kind::Integer);
        add("coastal_patch.local_time_ratio", QT_TRANSLATE_NOOP("ScenarioEditor", "Coastal time substeps (2..64)"), patchSection, Kind::Integer);
        add("coastal_patch.spatial_mapping", QT_TRANSLATE_NOOP("ScenarioEditor", "Spatial mapping"), patchSection, Kind::Text, {"conservative_overlap_v1"});
        add("coastal_patch.temporal_interpolation", QT_TRANSLATE_NOOP("ScenarioEditor", "Time interpolation"), patchSection, Kind::Text, {"linear_coarse_endpoint_v1"});
        add("coastal_patch.reflux_model", QT_TRANSLATE_NOOP("ScenarioEditor", "Flux register"), patchSection, Kind::Text, {"per_face_scheme_flux_register_v1"});
        add("urban_porous_drag.drag_coefficient", QT_TRANSLATE_NOOP("ScenarioEditor", "Drag coefficient (0..10)"), urbanSection, Kind::Number);
        add("urban_porous_drag.characteristic_length_m", QT_TRANSLATE_NOOP("ScenarioEditor", "Characteristic length (m)"), urbanSection, Kind::Number);
        add("urban_porous_drag.minimum_porosity", QT_TRANSLATE_NOOP("ScenarioEditor", "Minimum fluid porosity (0..1)"), urbanSection, Kind::Number);
        add("urban_porous_drag.failure_load_threshold_newtons", QT_TRANSLATE_NOOP("ScenarioEditor", "Load screening threshold (N, optional)"), urbanSection, Kind::Number, {}, true);
        add("output.directory", QT_TRANSLATE_NOOP("ScenarioEditor", "Output directory"), outputSection);
        add("output.run_id", QT_TRANSLATE_NOOP("ScenarioEditor", "Run id"), outputSection);
        add("output.snapshot_interval_steps", QT_TRANSLATE_NOOP("ScenarioEditor", "Snapshot interval (steps)"), outputSection, Kind::Integer);
        add("output.coastal_output_format", QT_TRANSLATE_NOOP("ScenarioEditor", "Coastal output"), outputSection, Kind::Text, {"portable_binary_text_v1", "geotiff_v1"});
        add("output.checkpoints_enabled", QT_TRANSLATE_NOOP("ScenarioEditor", "Save checkpoints"), outputSection, Kind::Boolean);
        add("output.checkpoint_interval_seconds", QT_TRANSLATE_NOOP("ScenarioEditor", "Checkpoint interval (s)"), outputSection, Kind::Number);
        return fields;
    }();
    return result;
}

QString ScenarioDocument::validateStructure(const QJsonObject& configuration)
{
    QString shapeError;
    if (!WorkspaceScenarioJson::Shape(configuration, WorkspaceScenarioJson::MaximumConfigurationDepth, &shapeError))
        return shapeError;
    if (configuration.value("schema_version") != QJsonValue(1))
        return QStringLiteral("Only canonical RunConfig schema_version 1 can be edited.");
    for (const char* key : {"bathymetry", "domain", "grid", "metadata", "output", "resources", "safety", "solver", "time"}) {
        if (!configuration.value(QLatin1String(key)).isObject())
            return QStringLiteral("RunConfig.%1 must be an object.").arg(QLatin1String(key));
    }
    for (const char* key : {"inputs", "sources"}) {
        if (!configuration.value(QLatin1String(key)).isArray())
            return QStringLiteral("RunConfig.%1 must be an array.").arg(QLatin1String(key));
    }
    for (const char* key : {"execution_mode", "product_scope", "precision"}) {
        if (!configuration.value(QLatin1String(key)).isString())
            return QStringLiteral("RunConfig.%1 must be text.").arg(QLatin1String(key));
    }
    for (const char* key : {"coastal_data", "coastal_patch", "urban_porous_drag"}) {
        if (configuration.contains(QLatin1String(key)) && !configuration.value(QLatin1String(key)).isObject())
            return QStringLiteral("RunConfig.%1 must be an object when present.").arg(QLatin1String(key));
    }
    for (const auto& field : fields()) {
        QJsonValue current(configuration);
        const auto parts = field.path.split('.');
        for (const auto& part : parts) {
            if (current.isUndefined()) break;
            if (!current.isObject())
                return QStringLiteral("%1 has a non-object parent.").arg(field.path);
            current = current.toObject().value(part);
        }
        if (current.isUndefined()) continue;
        const bool valid = field.kind == ScenarioField::Kind::Text ? current.isString()
            : field.kind == ScenarioField::Kind::Boolean ? current.isBool()
            : current.isDouble() && std::isfinite(current.toDouble()) &&
                (field.kind != ScenarioField::Kind::Integer ||
                 (current.toDouble() >= 0.0 && current.toDouble() <= 9007199254740991.0 &&
                  std::floor(current.toDouble()) == current.toDouble()));
        if (!valid) return QStringLiteral("%1 has an invalid %2 value.").arg(field.path,
            field.kind == ScenarioField::Kind::Integer ? QStringLiteral("integer") : QStringLiteral("typed"));
    }
    return {};
}

bool ScenarioDocument::load(const QString& path, QString* error)
{
    if (path.isEmpty()) return fail(error, QCoreApplication::translate("ScenarioDocument", "Choose a RunConfig file path."));
    if (!ProjectAssetPromotion::validatePath(QFileInfo(path).absoluteFilePath(), false, error)) return false;
    ProjectMountLeaseSet readingLifetime;
    if (!ProjectMountStore::retainPaths({path}, readingLifetime, error)) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return fail(error, file.errorString());
    if (file.size() > MaximumScenarioBytes) return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig is larger than 16 MiB."));
    const auto bytes = file.read(MaximumScenarioBytes + 1);
    if (bytes.size() > MaximumScenarioBytes) return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig is larger than 16 MiB."));
    if (file.error() != QFileDevice::NoError) return fail(error, file.errorString());
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(error, QCoreApplication::translate("ScenarioDocument", "Invalid RunConfig JSON: %1").arg(parseError.errorString()));
    const auto candidate = document.object();
    const auto validation = validateStructure(candidate);
    if (!validation.isEmpty()) return fail(error, validation);
    ProjectMountLeaseSet candidateLifetime;
    if (!ProjectMountStore::retainPaths(RegisteredScenarioPaths(candidate, path), candidateLifetime, error)) return false;
    configuration_ = candidate;
    filePath_ = QFileInfo(path).absoluteFilePath();
    sourceSha256_ = Digest(bytes);
    sourceLifetime_ = std::move(candidateLifetime);
    dirty_ = false;
    if (error) error->clear();
    return true;
}

bool ScenarioDocument::save(const QString& path, QString* error, const LoadControl& control)
{
    if (control.isCancelled()) return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig save cancelled."));
    if (path.isEmpty()) return fail(error, QCoreApplication::translate("ScenarioDocument", "Choose a RunConfig file path."));
    const QString destinationPath = QFileInfo(path).absoluteFilePath();
    if (!ProjectAssetPromotion::validatePath(destinationPath, true, error)) return false;
    QJsonObject candidate = configuration_;
    const QDir to = QFileInfo(destinationPath).absoluteDir();
    if (!to.exists()) return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig destination directory is unavailable."));
    if (!filePath_.isEmpty() && QFileInfo(filePath_).absoluteDir() != to) {
        const QDir from = QFileInfo(filePath_).absoluteDir();
        const auto inputs = candidate.value("inputs").toArray();
        for (qsizetype index = 0; index < inputs.size(); ++index)
            rebasePath(candidate, QStringLiteral("inputs.%1.path").arg(index), from, to);
        for (const QString& role : {QStringLiteral("topobathymetry"), QStringLiteral("roughness"), QStringLiteral("structures")})
            rebasePath(candidate, QStringLiteral("coastal_data.%1.asset.path").arg(role), from, to);
        const auto transforms = atPath(candidate, {"coastal_data", "vertical_datum_transformations"}).toArray();
        for (qsizetype index = 0; index < transforms.size(); ++index)
            rebasePath(candidate, QStringLiteral("coastal_data.vertical_datum_transformations.%1.report.path").arg(index), from, to);
        rebasePath(candidate, QStringLiteral("output.directory"), from, to);
    }
    const auto validation = validateStructure(candidate);
    if (!validation.isEmpty()) return fail(error, validation);
    const QString lockPath = SaveLockPath(destinationPath);
    if (!ProjectAssetPromotion::validatePath(lockPath, true, error)) return false;
    QLockFile lock(NativeFilePath(lockPath));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return fail(error, lock.error() == QLockFile::LockFailedError
            ? QCoreApplication::translate("ScenarioDocument", "Another scenario save is active for this destination. Retry after it finishes.")
            : QCoreApplication::translate("ScenarioDocument", "Cannot lock the RunConfig destination for saving."));
    const QFileInfo destination(destinationPath);
    const QFileInfo source(filePath_);
    const bool sameName = !filePath_.isEmpty() &&
        QDir::cleanPath(destinationPath) == QDir::cleanPath(source.absoluteFilePath());
    const bool sameFile = !filePath_.isEmpty() && destination.exists() && source.exists() &&
        destination.canonicalFilePath() == source.canonicalFilePath();
    const qint64 maximumRevisionBytes = !sourceSha256_.isEmpty() && (sameName || sameFile)
        ? MaximumScenarioBytes : std::numeric_limits<qint64>::max();
    ScenarioRevision expected;
    if (!CaptureRevision(destinationPath, expected, error, control, maximumRevisionBytes)) return false;
    if (!sourceSha256_.isEmpty() && (sameName || sameFile) && expected.exists &&
        (expected.size > MaximumScenarioBytes || expected.sha256 != sourceSha256_))
        return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig changed on disk. Reopen it or save edits under another filename."));
    std::shared_ptr<ProjectAssetPromotion> promotion;
    QJsonObject promoted;
    // Existing rebasing makes candidate paths relative to the destination.
    // An external save promotes managed dependencies before the JSON escapes;
    // saving inside a private workspace remains an ordinary editable save.
    if (!ProjectAssetPromotion::prepareScenario(candidate, destinationPath, destinationPath, promoted, promotion, error, control)) return false;
    candidate = std::move(promoted);
    ProjectMountLeaseSet candidateLifetime;
    if (!ProjectMountStore::retainPaths(RegisteredScenarioPaths(candidate, destinationPath), candidateLifetime, error, control)) return false;
    const auto bytes = QJsonDocument(candidate).toJson(QJsonDocument::Indented);
    if (bytes.size() > MaximumScenarioBytes) return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig is larger than 16 MiB."));
    QSaveFile file(destinationPath);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) return fail(error, file.errorString());
    for (qint64 offset = 0; offset < bytes.size();) {
        if (control.isCancelled()) return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig save cancelled."));
        const qint64 size = qMin(LoadIo::ChunkBytes, static_cast<qint64>(bytes.size()) - offset);
        if (file.write(bytes.constData() + offset, size) != size) return fail(error, file.errorString());
        offset += size;
        control.report({QStringLiteral("scenario_write"), destinationPath, static_cast<quint64>(offset), static_cast<quint64>(bytes.size()), 0, 0});
    }
    ScenarioRevision current;
    if (!CaptureRevision(destinationPath, current, error, control, maximumRevisionBytes)) return false;
    if (current.exists != expected.exists || current.size != expected.size || current.sha256 != expected.sha256)
        return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig changed on disk. Reopen it or save edits under another filename."));
    if (control.isCancelled()) return fail(error, QCoreApplication::translate("ScenarioDocument", "RunConfig save cancelled."));
    if (!ProjectAssetPromotion::validatePath(destinationPath, true, error)) return false;
    if (promotion) promotion->beginPublication();
    if (!file.commit()) return fail(error, file.errorString());
    if (promotion) promotion->commit();
    configuration_ = candidate;
    filePath_ = destinationPath;
    sourceSha256_ = Digest(bytes);
    sourceLifetime_ = std::move(candidateLifetime);
    dirty_ = false;
    if (error) error->clear();
    return true;
}

void ScenarioDocument::noteSavedRevision(const ScenarioDocument& captured, const ScenarioDocument& saved)
{
    if (filePath_.isEmpty() || filePath_ != captured.filePath_ || filePath_ != saved.filePath_ ||
        sourceSha256_ != captured.sourceSha256_) return;
    sourceSha256_ = saved.sourceSha256_;
    dirty_ = true;
}

bool ScenarioDocument::setConfiguration(const QJsonObject& configuration, QString* error)
{
    const auto validation = validateStructure(configuration);
    if (!validation.isEmpty()) return fail(error, validation);
    ProjectMountLeaseSet candidateLifetime;
    if (!ProjectMountStore::retainPaths(RegisteredScenarioPaths(configuration, filePath_), candidateLifetime, error)) return false;
    if (configuration_ != configuration) { configuration_ = configuration; dirty_ = true; }
    sourceLifetime_ = std::move(candidateLifetime);
    if (error) error->clear();
    return true;
}

QJsonValue ScenarioDocument::value(const QString& path) const
{ return ScenarioConfigurationView::value(configuration_, path); }
bool ScenarioDocument::setValue(const QString& path,const QJsonValue& value,QString* error) {
    auto c=configuration_; return ScenarioConfigurationView::setValue(c,path,value,error) && setConfiguration(c,error);
}
bool ScenarioDocument::removeValue(const QString& path,QString* error) {
    auto c=configuration_; return ScenarioConfigurationView::removeValue(c,path,error) && setConfiguration(c,error);
}
bool ScenarioDocument::bindRasterInput(const QString& raster,const QString& path,const QString& sha,QString* error) {
    auto c=configuration_; return ScenarioConfigurationView::bindRasterInput(c,raster,path,sha,error) && setConfiguration(c,error);
}
bool ScenarioDocument::setSectionEnabled(const QString& section,bool enabled,QString* error) {
    auto c=configuration_; return ScenarioConfigurationView::setSectionEnabled(c,section,enabled,error) && setConfiguration(c,error);
}
ScenarioGeometry ScenarioDocument::geometry() const
{ return ScenarioConfigurationView::geometry(configuration_); }

QJsonObject ScenarioDocument::newCoastalConfiguration()
{
    // Typed legacy FV defaults follow LegacyCoastalFvConfig and the canonical
    // schema. Source provenance, CRS, datum and asset paths remain user inputs.
    return {{"schema_version", 1}, {"execution_mode", "developer"},
        {"product_scope", "moving_shoreline_runup"}, {"precision", "float64"},
        {"solver", QJsonObject{{"id", "coastal-legacy-fv-cpu"}, {"version", "0.1.0-gated"},
            {"options", QJsonObject{{"spatial_discretization", "hr_hll_first_order"},
                {"time_integrator", "ssp_rk2"}, {"numerical_flux_policy", "hll_v1"},
                {"topographic_source_policy", "audusse_hydrostatic_face_v1"},
                {"stage_state_policy", "positivity_clip_v1"}, {"cfl_step_policy", "fixed_reject_v1"},
                {"flux_admissibility_policy", "positivity_clip_v1"},
                {"wet_dry_deficit_policy", "signed_ssp_rk2_clip_budget_v1"},
                {"gravity_m_per_s2", "9.81"}, {"velocity_desingularization_depth_m", "0.001"}}}}},
        {"time", QJsonObject{{"step_seconds", 0.05}, {"steps", 200}, {"horizon_seconds", 10.0}}},
        {"domain", QJsonObject{{"coordinate_system", "cartesian"}, {"boundary_model", "reflective"},
            {"intermediate_boundary_model", "reflective"}, {"shoreline_model", "moving_hydrostatic_reconstruction"},
            {"wet_dry_model", "positivity_depth_threshold"}, {"friction_model", "none"}, {"structures_model", "none"}}},
        {"grid", QJsonObject{{"columns", 8}, {"rows", 6}, {"generation_model", "input"},
            {"x", QJsonObject{{"spacing_model", "constant"}, {"step", 30.0}}},
            {"y", QJsonObject{{"spacing_model", "constant"}, {"step", 30.0}}},
            {"registration", QJsonObject{{"model", "axis_aligned_cell_center_v1"},
                {"first_cell_center_x", 15.0}, {"first_cell_center_y", 15.0}}}}},
        {"bathymetry", QJsonObject{{"asset_role", "topobathymetry"}, {"generation_model", "input"},
            {"format", "esri_ascii_grid"}, {"minimum_calculation_depth", 0.001}}},
        {"inputs", QJsonArray{}}, {"sources", QJsonArray{}}, {"metadata", QJsonObject{}},
        {"coastal_data", coastalDefaults()},
        {"resources", QJsonObject{{"threads", 1}, {"subgrids", 1}, {"decomposition", "x_stripes"}, {"devices", QJsonArray{"cpu"}}}},
        {"output", QJsonObject{{"directory", ""}, {"run_id", "coastal-run"}, {"snapshot_interval_steps", 1},
            {"save_velocities", true}, {"save_bathymetry", true}, {"result_schema_version", 1},
            {"coastal_output_format", "portable_binary_text_v1"}, {"checkpoints_enabled", false},
            {"checkpoint_interval_seconds", 300.0}}},
        {"safety", QJsonObject{{"max_cfl", 0.45}, {"non_finite_budget", 0}, {"recovery_budget", 0},
            {"deterministic", true}, {"fast_math", false}}}};
}

// Restored from the 2026-11-06 snapshot: the definition was lost when the JSON
// helpers moved to ScenarioConfigurationOps on 2026-11-07, while every caller
// (storage, run request, solver input, authoring) still links against it.
QJsonObject ScenarioDocument::resolveInputPaths(const QJsonObject& configuration,
                                               const QString& baseDirectory)
{
    auto resolved = configuration;
    const QDir base(baseDirectory);
    const auto resolve = [&](const QString& key) {
        const auto current = atPath(resolved, key.split('.'));
        if (current.isString() && !current.toString().isEmpty() && QDir::isRelativePath(current.toString()))
            put(resolved, key, QDir::cleanPath(base.absoluteFilePath(current.toString())));
    };
    const auto inputs = resolved.value("inputs").toArray();
    for (qsizetype index = 0; index < inputs.size(); ++index)
        resolve(QStringLiteral("inputs.%1.path").arg(index));
    for (const QString& role : {QStringLiteral("topobathymetry"), QStringLiteral("roughness"), QStringLiteral("structures")})
        resolve(QStringLiteral("coastal_data.%1.asset.path").arg(role));
    const auto transforms = atPath(resolved, {"coastal_data", "vertical_datum_transformations"}).toArray();
    for (qsizetype index = 0; index < transforms.size(); ++index)
        resolve(QStringLiteral("coastal_data.vertical_datum_transformations.%1.report.path").arg(index));
    return resolved;
}
