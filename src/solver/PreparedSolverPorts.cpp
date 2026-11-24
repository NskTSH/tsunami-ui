#include "PreparedSolverPorts.h"
#include "PreparedSolverInput.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QtEndian>

#include <bit>
#include <cmath>
#include <exception>
#include <limits>
#include <vector>

namespace {
constexpr quint64 MaximumExactInteger = 9007199254740991ULL;
constexpr quint64 MaximumMetadataBytes = 1024ULL * 1024;
constexpr uint64_t Eta = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
constexpr uint64_t Velocities = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X) |
    NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y);
constexpr uint64_t Bases = NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P0) |
    NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P1) |
    NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P2);

bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }

bool Unsigned(const QJsonValue& value, quint64& output, bool positive = false)
{
    const double number = value.toDouble(-1);
    if (!value.isDouble() || !std::isfinite(number) || number < (positive ? 1.0 : 0.0) ||
        number > static_cast<double>(MaximumExactInteger) || std::floor(number) != number) return false;
    output = static_cast<quint64>(number);
    return true;
}

bool Flag(const QJsonObject& object, const QString& key, bool& result, QString* error)
{
    if (!object.contains(key)) { result = false; return true; }
    if (!object.value(key).isBool()) return Fail(error, QStringLiteral("Canonical output.%1 must be Boolean.").arg(key));
    result = object.value(key).toBool();
    return true;
}

QString Bits(double value)
{
    QByteArray bytes(8, Qt::Uninitialized);
    qToLittleEndian<quint64>(std::bit_cast<quint64>(value), bytes.data());
    return QString::fromLatin1(bytes.toHex());
}

bool Root(const nsktsh_solver_input_v1& base)
{
    if (base.abi_version != NSKTSH_SOLVER_ABI_V1 || base.struct_size != sizeof(base) ||
        !base.grids || base.grid_count == 0 || !base.steps || !std::isfinite(base.step_seconds) ||
        base.step_seconds <= 0 || !std::isfinite(base.step_seconds * static_cast<double>(base.steps)) ||
        (base.mesh_count && !base.meshes)) return false;
    const auto& root = base.grids[0];
    return root.struct_size == sizeof(root) && root.parent_index == -1 && root.rows > 0 && root.columns > 0 &&
        root.rows <= std::numeric_limits<uint64_t>::max() / root.columns &&
        root.value_count == root.rows * root.columns && root.depth && root.valid &&
        std::isfinite(root.xll_corner) && std::isfinite(root.yll_corner) &&
        std::isfinite(root.spacing_x) && std::isfinite(root.spacing_y) && root.spacing_x > 0 && root.spacing_y > 0 &&
        std::isfinite(root.xll_corner + static_cast<double>(root.columns) * root.spacing_x) &&
        std::isfinite(root.yll_corner + static_cast<double>(root.rows) * root.spacing_y);
}

bool SupportedPoint(const nsktsh_solver_grid_v1& root, double x, double y)
{
    const double xMax = root.xll_corner + static_cast<double>(root.columns) * root.spacing_x;
    const double yMax = root.yll_corner + static_cast<double>(root.rows) * root.spacing_y;
    if (!std::isfinite(x) || !std::isfinite(y) || x < root.xll_corner || x > xMax || y < root.yll_corner || y > yMax)
        return false;
    // Admit the closed physical rectangle. At its maximum edge use the last
    // cell; internal edges use the cell on the positive coordinate side.
    const double columnCoordinate = (x - root.xll_corner) / root.spacing_x;
    const double rowCoordinate = (y - root.yll_corner) / root.spacing_y;
    const auto column = columnCoordinate >= static_cast<double>(root.columns)
        ? root.columns - 1 : static_cast<uint64_t>(std::floor(columnCoordinate));
    const auto southRow = rowCoordinate >= static_cast<double>(root.rows)
        ? root.rows - 1 : static_cast<uint64_t>(std::floor(rowCoordinate));
    const auto index = (root.rows - 1 - southRow) * root.columns + column;
    return root.valid[index] == 1 && std::isfinite(root.depth[index]);
}
} // namespace

struct PreparedSolverPorts::Storage {
    nsktsh_solver_input_v2 input{};
    std::vector<QByteArray> ids;
    std::vector<nsktsh_solver_gauge_point_v2> points;
    QJsonObject effective;
    bool requiresV2 = false;
};

PreparedSolverPorts::PreparedSolverPorts() : storage_(std::make_unique<Storage>()) {}
PreparedSolverPorts::~PreparedSolverPorts() = default;
const nsktsh_solver_input_v2& PreparedSolverPorts::abi() const { return storage_->input; }
bool PreparedSolverPorts::requiresV2() const { return storage_->requiresV2; }
QJsonObject PreparedSolverPorts::effectiveOutput() const { return storage_->effective; }

std::shared_ptr<PreparedSolverPorts> PreparedSolverPorts::prepare(
    const PreparedSolverInput& prepared, const QList<GaugeDefinition>& projectGauges,
    const RunProfile& requestedProfile, QString* error, const LoadControl& control, quint64 maximumBytes)
try
{
    if (error) error->clear();
    const auto reject = [&](const QString& message) -> std::shared_ptr<PreparedSolverPorts> { Fail(error, message); return {}; };
    if (control.isCancelled()) return reject(QStringLiteral("Solver output preparation cancelled."));
    if (!Root(prepared.abi())) return reject(QStringLiteral("Solver output requests require an admitted finite registered root grid."));
    if (maximumBytes < sizeof(Storage) + sizeof(nsktsh_solver_input_v2))
        return reject(QStringLiteral("Solver output requests exceed their byte budget."));
    auto result = std::shared_ptr<PreparedSolverPorts>(new PreparedSolverPorts);
    auto& value = *result->storage_;
    value.input.abi_version = NSKTSH_SOLVER_ABI_V2;
    value.input.struct_size = static_cast<uint32_t>(sizeof(value.input));
    value.input.base = prepared.abi();
    value.input.gauges.struct_size = static_cast<uint32_t>(sizeof(value.input.gauges));
    value.input.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
    value.input.native_output.struct_size = static_cast<uint32_t>(sizeof(value.input.native_output));
    value.input.raster_quantity_mask = Eta;
    value.input.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    if (value.input.base.grid_count > 1) value.input.required_capabilities |= NSKTSH_SOLVER_CAP_GRID_HIERARCHY;
    if (value.input.base.mesh_count) value.input.required_capabilities |= NSKTSH_SOLVER_CAP_TRIANGLE_MESH;

    QList<GaugeDefinition> gauges;
    quint64 gaugeInterval = 1;
    bool saveVelocities = false, saveBathymetry = false;
    if (prepared.isCanonical()) {
        const auto output = prepared.canonicalOutput();
        static const QSet<QString> supportedKeys{QStringLiteral("snapshot_interval_steps"),
            QStringLiteral("save_velocities"), QStringLiteral("save_bathymetry"),
            QStringLiteral("result_schema_version"), QStringLiteral("coastal_output_format"),
            QStringLiteral("checkpoints_enabled"), QStringLiteral("checkpoint_interval_seconds"),
            QStringLiteral("gauges"), QStringLiteral("gauge_sample_interval_steps")};
        for (auto field = output.constBegin(); field != output.constEnd(); ++field)
            if (!supportedKeys.contains(field.key()))
                return reject(QStringLiteral("Canonical output.%1 is not represented by the solver library API.").arg(field.key()));
        if (output.contains(QStringLiteral("gauges")) &&
            !GaugeDefinitions::fromJson(output.value(QStringLiteral("gauges")), gauges, error)) return {};
        if (output.contains(QStringLiteral("gauge_sample_interval_steps")) &&
            !Unsigned(output.value(QStringLiteral("gauge_sample_interval_steps")), gaugeInterval, !gauges.isEmpty()))
            return reject(QStringLiteral("Canonical output.gauge_sample_interval_steps must be an exact nonnegative integer, positive with requested gauges."));
        if (!Flag(output, QStringLiteral("save_velocities"), saveVelocities, error) ||
            !Flag(output, QStringLiteral("save_bathymetry"), saveBathymetry, error)) return {};
        bool checkpoints = false;
        if (!Flag(output, QStringLiteral("checkpoints_enabled"), checkpoints, error)) return {};
        if (checkpoints) return reject(QStringLiteral("Canonical checkpoint output is not represented by the solver library API."));
        if (output.contains(QStringLiteral("result_schema_version")) && output.value(QStringLiteral("result_schema_version")).toDouble(-1) != 1)
            return reject(QStringLiteral("Canonical result_schema_version is not supported by the application result writer."));
        if (output.contains(QStringLiteral("coastal_output_format")) &&
            output.value(QStringLiteral("coastal_output_format")).toString() != QStringLiteral("portable_binary_text_v1"))
            return reject(QStringLiteral("Canonical coastal_output_format is not supported by the application result writer."));
    } else {
        gauges = projectGauges;
        if (requestedProfile.snapshotIntervalSteps > MaximumExactInteger ||
            (!gauges.isEmpty() && (requestedProfile.gaugeSampleIntervalSteps == 0 || requestedProfile.gaugeSampleIntervalSteps > MaximumExactInteger)))
            return reject(QStringLiteral("Project snapshot or observation cadence is invalid."));
        value.input.base.snapshot_interval_steps = requestedProfile.snapshotIntervalSteps;
        gaugeInterval = requestedProfile.gaugeSampleIntervalSteps;
        // These legacy CLI checkboxes are disabled for library profiles. They
        // are not implicit native output requirements for old saved projects.
    }
    const QString gaugeError = GaugeDefinitions::validate(gauges);
    if (!gaugeError.isEmpty()) return reject(gaugeError);
    if (!gauges.isEmpty() && (gaugeInterval == 0 || gaugeInterval > MaximumExactInteger))
        return reject(QStringLiteral("Requested gauges require a positive exact observation cadence."));
    const auto& settings = value.input.base.settings_json;
    if (!settings.data || settings.size == 0 || settings.size > MaximumMetadataBytes)
        return reject(QStringLiteral("Prepared solver settings are unavailable or oversized."));
    QJsonParseError settingsError;
    const auto settingsDocument = QJsonDocument::fromJson(QByteArray(settings.data, static_cast<qsizetype>(settings.size)), &settingsError);
    if (settingsError.error != QJsonParseError::NoError || !settingsDocument.isObject())
        return reject(QStringLiteral("Prepared solver settings are invalid."));
    const bool dynamicMesh = settingsDocument.object().value(QStringLiteral("solver")).toObject()
        .value(QStringLiteral("options")).toObject().value(QStringLiteral("adaptation")).toString() == QStringLiteral("dynamic");
    if (saveVelocities) value.input.raster_quantity_mask |= Velocities;
    if (value.input.base.mesh_count || dynamicMesh) {
        value.input.native_output.allow_dynamic_mesh = 1;
        value.input.native_output.quantity_mask = value.input.raster_quantity_mask;
        if (saveBathymetry) value.input.native_output.quantity_mask |= NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_BED);
        value.input.native_output.basis_mask = Bases;
        value.input.required_capabilities |= NSKTSH_SOLVER_CAP_NATIVE_OUTPUT;
        if (dynamicMesh) value.input.required_capabilities |= NSKTSH_SOLVER_CAP_DYNAMIC_MESH;
    }

    quint64 bytes = sizeof(Storage) + sizeof(nsktsh_solver_input_v2);
    const auto take = [&](quint64 count) {
        if (bytes > maximumBytes || count > maximumBytes - bytes) return false;
        bytes += count;
        return true;
    };
    if (!take(static_cast<quint64>(gauges.size()) * (sizeof(nsktsh_solver_gauge_point_v2) + sizeof(QByteArray))))
        return reject(QStringLiteral("Solver output requests exceed their byte budget."));
    value.ids.reserve(static_cast<std::size_t>(gauges.size()));
    value.points.reserve(static_cast<std::size_t>(gauges.size()));
    for (const auto& gauge : gauges) {
        if (control.isCancelled()) return reject(QStringLiteral("Solver output preparation cancelled."));
        if (!SupportedPoint(value.input.base.grids[0], gauge.x, gauge.y))
            return reject(QStringLiteral("Gauge %1 is outside the registered root domain or has missing input support.").arg(gauge.id));
        const QByteArray id = gauge.id.toUtf8();
        if (!take(static_cast<quint64>(id.size()))) return reject(QStringLiteral("Solver observation IDs exceed their byte budget."));
        value.ids.push_back(id);
        const auto& owned = value.ids.back();
        value.points.push_back({static_cast<uint32_t>(sizeof(nsktsh_solver_gauge_point_v2)), 0,
            {owned.constData(), static_cast<uint64_t>(owned.size())}, gauge.x, gauge.y});
        control.report({QStringLiteral("solver_output_points"), gauge.id, bytes, maximumBytes,
            static_cast<quint64>(value.points.size()), static_cast<quint64>(gauges.size())});
    }
    value.input.gauges.points = value.points.empty() ? nullptr : value.points.data();
    value.input.gauges.point_count = static_cast<uint64_t>(value.points.size());
    value.input.gauges.sample_interval_steps = value.points.empty() ? 0 : gaugeInterval;
    if (!value.points.empty()) value.input.required_capabilities |= NSKTSH_SOLVER_CAP_GAUGE_OUTPUT;
    value.requiresV2 = !value.points.empty() || value.input.native_output.quantity_mask != 0 || value.input.raster_quantity_mask != Eta;

    const QJsonObject observations{{QStringLiteral("quantity"), QStringLiteral("water_surface_elevation")},
        {QStringLiteral("units"), QStringLiteral("m")}, {QStringLiteral("points"), GaugeDefinitions::toJson(gauges)},
        {QStringLiteral("sample_interval_steps"), QString::number(value.input.gauges.sample_interval_steps)},
        {QStringLiteral("steps"), QString::number(value.input.base.steps)},
        {QStringLiteral("step_seconds_f64le"), Bits(value.input.base.step_seconds)}, {QStringLiteral("evaluation_method"), 0}};
    value.effective = QJsonObject{{QStringLiteral("format"), QStringLiteral("nsktsh-solver-output-request")},
        {QStringLiteral("schema_version"), 1}, {QStringLiteral("source"), prepared.isCanonical() ? QStringLiteral("canonical_config") : QStringLiteral("project")},
        {QStringLiteral("steps"), QString::number(value.input.base.steps)},
        {QStringLiteral("step_seconds_f64le"), Bits(value.input.base.step_seconds)},
        {QStringLiteral("snapshot_interval_steps"), QString::number(value.input.base.snapshot_interval_steps)},
        {QStringLiteral("raster_quantity_mask"), QString::number(value.input.raster_quantity_mask)},
        {QStringLiteral("required_capabilities"), QString::number(value.input.required_capabilities)},
        {QStringLiteral("save_velocities"), saveVelocities}, {QStringLiteral("save_bathymetry"), saveBathymetry},
        {QStringLiteral("gauge_request"), observations}, {QStringLiteral("native_request"), QJsonObject{
            {QStringLiteral("quantity_mask"), QString::number(value.input.native_output.quantity_mask)},
            {QStringLiteral("basis_mask"), QString::number(value.input.native_output.basis_mask)},
            {QStringLiteral("require_dynamic_mesh"), dynamicMesh},
            {QStringLiteral("allow_dynamic_mesh"), value.input.native_output.allow_dynamic_mesh != 0}}}};
    const auto effectiveBytes = static_cast<quint64>(QJsonDocument(value.effective).toJson(QJsonDocument::Compact).size());
    if (effectiveBytes > MaximumMetadataBytes || !take(effectiveBytes))
        return reject(QStringLiteral("Solver output metadata exceeds its byte budget."));
    if (control.isCancelled()) return reject(QStringLiteral("Solver output preparation cancelled."));
    return result;
}
catch (const std::exception& exception)
{ Fail(error, QStringLiteral("Solver output preparation failed: %1").arg(QString::fromUtf8(exception.what()))); return {}; }
catch (...)
{ Fail(error, QStringLiteral("Solver output preparation failed.")); return {}; }
