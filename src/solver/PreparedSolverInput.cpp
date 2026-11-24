#include "PreparedSolverInput.h"

#include "model/ParameterSnapshot.h"
#include "model/CartesianCrsDeclaration.h"
#include "model/PreparedDomain.h"
#include "model/PreparedDomainRelation.h"
#include "model/ScenarioDocument.h"
#include "model/CanonicalEnvelopeBudget.h"
#include "model/CanonicalScenarioPaths_p.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <utility>
#include <vector>

namespace {
constexpr quint64 MaximumMetadataBytes = 1024 * 1024;
constexpr quint64 MaximumDependencyBytes = 256ULL * 1024 * 1024;
constexpr double MaximumExactInteger = 9007199254740991.0;

bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }

struct Budget {
    quint64 maximum = 0;
    quint64 used = 0;
    bool take(quint64 count, quint64 stride)
    {
        if (stride && count > (maximum - used) / stride) return false;
        used += count * stride;
        return true;
    }
};

struct OwnedGrid {
    QByteArray id;
    int parent = -1;
    int rows = 0, columns = 0;
    double x = 0, y = 0, dx = 1, dy = 1;
    std::vector<double> depth;
    std::vector<uint8_t> valid;
};
struct OwnedMesh {
    QByteArray id;
    std::vector<double> xy, depth;
    std::vector<uint64_t> triangles;
};
struct BoundInput { QString path, sha; };

bool SafePath(const QString& path) { return PreparedDomainInputFiles::safePath(path); }
QString Identity(const QString& path) { return PreparedDomainInputFiles::identity(path); }
QString HashExact(const QString& path, const LoadControl& control) { return PreparedDomainInputFiles::hashExact(path,control); }

bool Unsigned(const QJsonValue& value, quint64& result, bool positive = false)
{
    const double number = value.toDouble(-1);
    if (!value.isDouble() || !std::isfinite(number) || number < (positive ? 1.0 : 0.0) ||
        number > MaximumExactInteger || std::floor(number) != number) return false;
    result = static_cast<quint64>(number);
    return true;
}

bool GridSpace(OwnedGrid& grid, Budget& budget, QString* error)
{
    if (grid.rows <= 0 || grid.columns <= 0 || !std::isfinite(grid.x) || !std::isfinite(grid.y) ||
        !std::isfinite(grid.dx) || !std::isfinite(grid.dy) || grid.dx <= 0 || grid.dy <= 0 ||
        !std::isfinite(grid.x + grid.columns * grid.dx) || !std::isfinite(grid.y + grid.rows * grid.dy))
        return Fail(error, QStringLiteral("Prepared solver grid registration is invalid."));
    const quint64 cells = static_cast<quint64>(grid.rows) * static_cast<quint64>(grid.columns);
    if (cells > std::vector<double>().max_size() ||
        !budget.take(cells, sizeof(double) + sizeof(uint8_t)) ||
        !budget.take(1, sizeof(nsktsh_solver_grid_v1) + static_cast<quint64>(grid.id.size())))
        return Fail(error, QStringLiteral("Prepared solver input exceeds its numeric byte budget."));
    grid.depth.resize(static_cast<std::size_t>(cells));
    grid.valid.resize(static_cast<std::size_t>(cells), 1);
    return true;
}

bool AddElevations(std::vector<OwnedGrid>& grids, const QByteArray& id, int parent,
                   int rows, int columns, double x, double y, double cell,
                   const QVector<double>& elevations, Budget& budget,
                   QString* error, const LoadControl& control)
{
    OwnedGrid grid;
    grid.id = id; grid.parent = parent; grid.rows = rows; grid.columns = columns;
    grid.x = x; grid.y = y; grid.dx = cell; grid.dy = cell;
    if (static_cast<quint64>(elevations.size()) != static_cast<quint64>(rows) * static_cast<quint64>(columns) ||
        !GridSpace(grid, budget, error)) return false;
    for (std::size_t index = 0; index < grid.depth.size(); ++index) {
        if ((index & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Solver input preparation cancelled."));
        const double value = elevations[static_cast<qsizetype>(index)];
        if (!std::isfinite(value)) return Fail(error, QStringLiteral("Prepared elevations contain a non-finite value."));
        grid.depth[index] = -value;
    }
    grids.push_back(std::move(grid));
    return true;
}

bool InterpolateDepth(const OwnedGrid& grid, double x, double y, double& result)
{
    const double column = std::clamp((x - grid.x) / grid.dx - 0.5, 0.0, static_cast<double>(grid.columns - 1));
    const double row = std::clamp(static_cast<double>(grid.rows) - (y - grid.y) / grid.dy - 0.5,
        0.0, static_cast<double>(grid.rows - 1));
    const int c0 = static_cast<int>(std::floor(column)), r0 = static_cast<int>(std::floor(row));
    const int c1 = std::min(c0 + 1, grid.columns - 1), r1 = std::min(r0 + 1, grid.rows - 1);
    const double wx = column - c0, wy = row - r0;
    result = 0;
    for (int r = 0; r < 2; ++r) for (int c = 0; c < 2; ++c) {
        const double weight = (r ? wy : 1 - wy) * (c ? wx : 1 - wx);
        if (weight == 0) continue;
        const std::size_t index = static_cast<std::size_t>(r ? r1 : r0) * static_cast<std::size_t>(grid.columns) +
            static_cast<std::size_t>(c ? c1 : c0);
        if (!grid.valid[index]) return false;
        result += weight * grid.depth[index];
    }
    return std::isfinite(result);
}

bool AddMesh(const PreparedDomain& domain, const OwnedGrid& root, std::vector<OwnedMesh>& meshes,
             Budget& budget, QString* error, const LoadControl& control)
{
    if (domain.meshNodes.isEmpty() && domain.meshTriangles.isEmpty()) return true;
    const quint64 nodes = static_cast<quint64>(domain.meshNodes.size());
    const quint64 triangles = static_cast<quint64>(domain.meshTriangles.size());
    if (!nodes || !triangles || !budget.take(nodes, 3 * sizeof(double)) ||
        !budget.take(triangles, 3 * sizeof(uint64_t)) || !budget.take(1, sizeof(nsktsh_solver_mesh_v1) + 4))
        return Fail(error, QStringLiteral("Prepared mesh exceeds its numeric byte budget."));
    OwnedMesh mesh;
    mesh.id = "mesh";
    mesh.xy.resize(static_cast<std::size_t>(nodes * 2));
    mesh.depth.resize(static_cast<std::size_t>(nodes));
    mesh.triangles.resize(static_cast<std::size_t>(triangles * 3));
    for (qsizetype index = 0; index < domain.meshNodes.size(); ++index) {
        if ((index & 4095) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Solver mesh preparation cancelled."));
        const auto point = domain.meshNodes[index];
        if (!std::isfinite(point.x()) || !std::isfinite(point.y()) ||
            !InterpolateDepth(root, point.x(), point.y(), mesh.depth[static_cast<std::size_t>(index)]))
            return Fail(error, QStringLiteral("Prepared mesh bed sampling encountered invalid or missing grid data."));
        mesh.xy[static_cast<std::size_t>(index) * 2] = point.x();
        mesh.xy[static_cast<std::size_t>(index) * 2 + 1] = point.y();
    }
    for (qsizetype index = 0; index < domain.meshTriangles.size(); ++index) {
        if ((index & 4095) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Solver mesh preparation cancelled."));
        const auto triangle = domain.meshTriangles[index];
        if (triangle.a < 0 || triangle.b < 0 || triangle.c < 0 ||
            static_cast<quint64>(triangle.a) >= nodes || static_cast<quint64>(triangle.b) >= nodes || static_cast<quint64>(triangle.c) >= nodes ||
            triangle.a == triangle.b || triangle.b == triangle.c || triangle.a == triangle.c)
            return Fail(error, QStringLiteral("Prepared mesh connectivity is invalid."));
        const auto base = static_cast<std::size_t>(index) * 3;
        mesh.triangles[base] = static_cast<uint64_t>(triangle.a);
        mesh.triangles[base + 1] = static_cast<uint64_t>(triangle.b);
        mesh.triangles[base + 2] = static_cast<uint64_t>(triangle.c);
    }
    meshes.push_back(std::move(mesh));
    return true;
}

// Calculation settings may contain arbitrary plugin options, but v1 has no
// file-backed option ports. Fail instead of silently dropping such an option.
bool PathFree(const QJsonValue& value)
{
    if (value.isObject()) {
        const auto object = value.toObject();
        for (auto entry = object.begin(); entry != object.end(); ++entry) {
            const QString key = entry.key().toLower();
            if (key == "path" || key == "uri" || key == "directory" || key == "filename" || key == "file" ||
                key.endsWith("_path") || key.endsWith("_file") || key.endsWith("_uri") || !PathFree(entry.value())) return false;
        }
    } else if (value.isArray()) {
        for (const auto& entry : value.toArray()) if (!PathFree(entry)) return false;
    } else if (value.isString()) {
        const QString text = value.toString();
        static const QRegularExpression drive(QStringLiteral("^[A-Za-z]:[/\\\\]"));
        if (QDir::isAbsolutePath(text) || drive.match(text).hasMatch() || text.startsWith('\\') || text.contains("://")) return false;
    }
    return true;
}

bool EstimatePrepared(const QString& path, quint64 maximum, const LoadControl& control, QString* error)
{
    QFile file(path);
    QByteArray bytes;
    if (!file.open(QIODevice::ReadOnly) || file.size() > static_cast<qint64>(MaximumMetadataBytes) ||
        !LoadIo::ReadDocument(file, static_cast<qint64>(MaximumMetadataBytes), bytes, control, QStringLiteral("Preparing domain admission")))
        return Fail(error, QStringLiteral("Cannot read the bounded prepared-domain manifest."));
    const auto manifest = QJsonDocument::fromJson(bytes).object();
    Budget estimate{maximum};
    const auto gridCost = [&](const QJsonObject& object) {
        quint64 rows = 0, columns = 0;
        return Unsigned(object.value("rows"), rows, true) && Unsigned(object.value("columns"), columns, true) &&
            rows <= std::numeric_limits<quint64>::max() / columns &&
            estimate.take(rows * columns, sizeof(double) + sizeof(uint8_t));
    };
    if (!gridCost(manifest.value("grid").toObject())) return Fail(error, QStringLiteral("Prepared grid exceeds its numeric byte budget."));
    for (const auto& level : manifest.value("hierarchy").toObject().value("levels").toArray())
        if (!gridCost(level.toObject().value("grid").toObject())) return Fail(error, QStringLiteral("Prepared hierarchy exceeds its numeric byte budget."));
    const auto mesh = manifest.value("mesh");
    if (mesh.isObject()) {
        quint64 nodes = 0, triangles = 0;
        if (!Unsigned(mesh.toObject().value("node_count"), nodes, true) ||
            !Unsigned(mesh.toObject().value("triangle_count"), triangles, true) ||
            !estimate.take(nodes, 3 * sizeof(double)) || !estimate.take(triangles, 3 * sizeof(uint64_t)))
            return Fail(error, QStringLiteral("Prepared mesh exceeds its numeric byte budget."));
    }
    return true;
}

nsktsh_solver_string_v1 String(const QByteArray& bytes)
{ return {bytes.constData(), static_cast<uint64_t>(bytes.size())}; }
} // namespace

struct PreparedSolverInput::Storage {
    nsktsh_solver_input_v1 input{};
    std::vector<OwnedGrid> grids;
    std::vector<OwnedMesh> meshes;
    std::vector<nsktsh_solver_grid_v1> gridViews;
    std::vector<nsktsh_solver_mesh_v1> meshViews;
    QByteArray settings;
    QString crs = QStringLiteral("local_cartesian_unspecified");
    QString datum = QStringLiteral("simulation_input_unspecified");
    bool georeferenced = false;
    bool canonical = false;
    QJsonObject output;
};

PreparedSolverInput::PreparedSolverInput() : storage_(std::make_unique<Storage>()) {}
PreparedSolverInput::~PreparedSolverInput() = default;
const nsktsh_solver_input_v1& PreparedSolverInput::abi() const { return storage_->input; }
QString PreparedSolverInput::horizontalCrs() const { return storage_->crs; }
QString PreparedSolverInput::verticalDatum() const { return storage_->datum; }
bool PreparedSolverInput::isGeoreferenced() const { return storage_->georeferenced; }
bool PreparedSolverInput::isCanonical() const { return storage_->canonical; }
QJsonObject PreparedSolverInput::canonicalOutput() const { return storage_->output; }

std::shared_ptr<PreparedSolverInput> PreparedSolverInput::prepare(
    const QJsonObject& parameterSnapshot, const QString& bathymetryPath,
    const QString& canonicalConfigPath, QString* error, const LoadControl& control,
    quint64 maximumBytes, const RasterImportOptions& rasterImport)
{
    return prepareImpl(parameterSnapshot,bathymetryPath,canonicalConfigPath,nullptr,
        error,control,maximumBytes,rasterImport);
}
std::shared_ptr<PreparedSolverInput> PreparedSolverInput::prepareCanonicalObject(
    const QJsonObject& configuration,QString* error,const LoadControl& control,quint64 maximumBytes)
{
    if(!CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::AuthoringExport,configuration,error))return{};
    const auto validation=ScenarioDocument::validateStructure(configuration);
    if(!validation.isEmpty()){Fail(error,validation);return{};}
    if(!CanonicalScenarioPaths::resolved(configuration,error))return{};
    return prepareImpl({}, {}, {}, &configuration,error,control,maximumBytes,{});
}
std::shared_ptr<PreparedSolverInput> PreparedSolverInput::prepareImpl(
    const QJsonObject& parameterSnapshot, const QString& bathymetryPath,
    const QString& canonicalConfigPath, const QJsonObject* capturedCanonical,
    QString* error, const LoadControl& control,
    quint64 maximumBytes, const RasterImportOptions& rasterImport)
try
{
    if (error) error->clear();
    const auto reject = [&](const QString& message) -> std::shared_ptr<PreparedSolverInput> { Fail(error, message); return {}; };
    if (control.isCancelled()) return reject(QStringLiteral("Solver input preparation cancelled."));
    if (!maximumBytes) return reject(QStringLiteral("Prepared solver input has no numeric byte budget."));
    if (!rasterImport.validate(error)) return {};
    auto result = std::shared_ptr<PreparedSolverInput>(new PreparedSolverInput);
    auto& storage = *result->storage_;
    Budget budget{maximumBytes};
    QJsonObject settings;
    QMap<QString, BoundInput> bindings;
    if (!capturedCanonical && canonicalConfigPath.isEmpty()) {
        if (!ValidateParameterSnapshot(parameterSnapshot, error)) return {};
        if (parameterSnapshot.value("coord_system").toString() != "Cartesian" ||
            parameterSnapshot.value("delta_x_type").toInt() != 0 || parameterSnapshot.value("delta_y_type").toInt() != 0)
            return reject(QStringLiteral("Solver ABI v1 requires a constant-spacing Cartesian grid."));
        if (!SafePath(bathymetryPath)) return reject(QStringLiteral("Select a regular bathymetry file for solver preparation."));
        OwnedGrid grid;
        grid.id = "root";
        RasterReadLimits limits;
        limits.maximumFileBytes = MaximumDependencyBytes;
        limits.maximumCells = maximumBytes / (sizeof(double) + sizeof(uint8_t));
        NormalizedRaster raster;
        if (!RasterSource::read(bathymetryPath, raster, error, rasterImport, control, limits)) return {};
        grid.rows = raster.rows; grid.columns = raster.columns;
        grid.x = raster.xllCorner; grid.y = raster.yllCorner;
        grid.dx = raster.georeferenced ? raster.cellSize : parameterSnapshot.value("delta_x_step").toDouble();
        grid.dy = raster.georeferenced ? raster.cellSize : parameterSnapshot.value("delta_y_step").toDouble();
        storage.georeferenced = raster.georeferenced;
        const quint64 cells = static_cast<quint64>(grid.rows) * static_cast<quint64>(grid.columns);
        if (cells != raster.elevations.size() || cells != raster.valid.size())
            return reject(QStringLiteral("Normalized raster dimensions disagree with its values and validity mask."));
        // Reuse the application reader's owned arrays; the ABI representation is
        // depth-positive-down. An invalid cell always has numeric depth zero.
        grid.depth = std::move(raster.elevations);
        grid.valid = std::move(raster.valid);
        if (!GridSpace(grid, budget, error)) return {};
        for (std::size_t index = 0; index < grid.depth.size(); ++index) {
            if ((index & 4095U) == 0 && control.isCancelled()) return reject(QStringLiteral("Solver input preparation cancelled."));
            const bool valid = grid.valid[index] != 0;
            if (valid && !std::isfinite(grid.depth[index]))
                return reject(QStringLiteral("Normalized raster contains a non-finite valid elevation."));
            grid.valid[index] = valid ? uint8_t{1} : uint8_t{0};
            grid.depth[index] = valid ? -grid.depth[index] : 0;
        }
        storage.input.step_seconds = parameterSnapshot.value("delta_t").toDouble();
        storage.input.steps = static_cast<uint64_t>(parameterSnapshot.value("timesteps").toInt());
        storage.input.snapshot_interval_steps = 1;
        QJsonObject parameters = parameterSnapshot;
        parameters.remove("input_bathymetry_type"); parameters.remove("input_bathymetry_generation_type");
        parameters.insert("delta_x_step", grid.dx); parameters.insert("delta_y_step", grid.dy);
        settings.insert("parameters", parameters);
        storage.grids.push_back(std::move(grid));
    } else {
        // Both entries join the identical existing canonical preparation below.
        // A file-based caller keeps its ordinary compatibility path. Captured
        // callers supply already materialized absolute registered inputs.
        ScenarioDocument scenario;
        QJsonObject config;
        if(capturedCanonical) config=*capturedCanonical;
        else {
            if (!SafePath(canonicalConfigPath)) return reject(QStringLiteral("Select a regular canonical RunConfig."));
            if (!scenario.load(canonicalConfigPath, error)) return {};
            config=ScenarioDocument::resolveInputPaths(scenario.configuration(), QFileInfo(canonicalConfigPath).absolutePath());
        }
        storage.canonical = true;
        storage.output = config.value("output").toObject();
        storage.output.remove(QStringLiteral("directory"));
        storage.output.remove(QStringLiteral("run_id"));
        if (!PathFree(storage.output))
            return reject(QStringLiteral("Canonical output policy contains a file-backed option not exposed by the solver API."));
        const QByteArray outputBytes = QJsonDocument(storage.output).toJson(QJsonDocument::Compact);
        if (static_cast<quint64>(outputBytes.size()) > MaximumMetadataBytes ||
            !budget.take(static_cast<quint64>(outputBytes.size()), 1))
            return reject(QStringLiteral("Canonical output policy exceeds its metadata byte budget."));
        if (config.value("domain").toObject().value("coordinate_system").toString() != "cartesian")
            return reject(QStringLiteral("Solver ABI v1 accepts Cartesian geometry only."));
        const QSet<QString> roles{"bathymetry", "topobathymetry", "prepared_domain", "prepared_mesh"};
        static const QRegularExpression hashPattern(QStringLiteral("^[0-9a-fA-F]{64}$"));
        for (const auto& value : config.value("inputs").toArray()) {
            const auto input = value.toObject();
            const QString role = input.value("role").toString();
            const QString path = input.value("path").toString();
            const QString sha = input.value("sha256").toString().toLower();
            if (!roles.contains(role) && !role.startsWith("prepared_grid_"))
                return reject(QStringLiteral("Solver ABI v1 has no prepared numeric port for input role '%1'.").arg(role));
            if (bindings.contains(role) || !hashPattern.match(sha).hasMatch() || !SafePath(path) || HashExact(path, control) != sha)
                return reject(control.isCancelled() ? QStringLiteral("Solver input preparation cancelled.")
                    : QStringLiteral("Canonical input '%1' is missing, duplicated or has a SHA-256 mismatch.").arg(role));
            bindings.insert(role, {path, sha});
        }
        if (config.contains("coastal_patch") || config.contains("urban_porous_drag"))
            return reject(QStringLiteral("Solver ABI v1 does not yet prepare strip patches or porous-drag fields."));
        if (bindings.contains("prepared_mesh") && !bindings.contains("prepared_domain"))
            return reject(QStringLiteral("A prepared mesh requires its verified prepared-domain binding."));
        QString rootPath;
        if (bindings.contains("topobathymetry")) rootPath = bindings.value("topobathymetry").path;
        if (bindings.contains("bathymetry")) {
            if (!rootPath.isEmpty() && Identity(rootPath) != Identity(bindings.value("bathymetry").path))
                return reject(QStringLiteral("Canonical bathymetry aliases disagree."));
            rootPath = bindings.value("bathymetry").path;
        }
        if (bindings.contains("prepared_domain")) {
            const QString path = bindings.value("prepared_domain").path;
            if (!EstimatePrepared(path, maximumBytes, control, error)) return {};
            const auto relation = VerifiedPreparedDomainRelation::load(config, error, control);
            if (!relation) return {};
            const auto* domain = &relation->domain();
            storage.crs = domain->horizontalCrs; storage.datum = domain->verticalDatum; storage.georeferenced = true;
            rootPath = domain->gridPath;
            if (!AddElevations(storage.grids, "root", -1, domain->rows, domain->columns,
                    domain->xllCorner, domain->yllCorner, domain->cellSize, domain->elevations, budget, error, control)) return {};
            for (const auto& level : domain->levels) {
                if (!AddElevations(storage.grids, level.id.toUtf8(), level.parentIndex + 1,
                        level.rows, level.columns, level.xllCorner, level.yllCorner, level.cellSize,
                        level.elevations, budget, error, control)) return {};
            }
            if (!AddMesh(*domain, storage.grids.front(), storage.meshes, budget, error, control)) return {};
        } else {
            for (auto binding = bindings.cbegin(); binding != bindings.cend(); ++binding)
                if (binding.key().startsWith("prepared_grid_")) return reject(QStringLiteral("A child-grid input requires its prepared domain."));
            if (rootPath.isEmpty()) return reject(QStringLiteral("Canonical solver input needs a registered bathymetry or prepared domain."));
            auto parameters = DefaultParameterSnapshot();
            const auto spacing = config.value("grid").toObject();
            parameters.insert("delta_x_step", spacing.value("x").toObject().value("step"));
            parameters.insert("delta_y_step", spacing.value("y").toObject().value("step"));
            auto gridOnly = prepare(parameters, rootPath, {}, error, control, maximumBytes, rasterImport);
            if (!gridOnly) return {};
            storage.grids = std::move(gridOnly->storage_->grids);
            storage.georeferenced = gridOnly->storage_->georeferenced;
            // Reaccount the moved arrays in this snapshot's settings budget.
            for (const auto& grid : storage.grids)
                if (!budget.take(static_cast<quint64>(grid.depth.size()), sizeof(double) + sizeof(uint8_t)) ||
                    !budget.take(1, sizeof(nsktsh_solver_grid_v1) + static_cast<quint64>(grid.id.size()))) return reject(QStringLiteral("Prepared solver input exceeds its byte budget."));
        }
        const auto gridConfig = config.value("grid").toObject();
        if (gridConfig.value("rows").toDouble(-1) != storage.grids.front().rows ||
            gridConfig.value("columns").toDouble(-1) != storage.grids.front().columns)
            return reject(QStringLiteral("Canonical grid dimensions disagree with the prepared numeric grid."));
        const auto xAxis = gridConfig.value("x").toObject(), yAxis = gridConfig.value("y").toObject();
        const auto closeSpacing = [](double first, double second) {
            return std::isfinite(first) && std::abs(first - second) <= 1e-12 * std::max({1.0, std::abs(first), std::abs(second)});
        };
        if (xAxis.value("spacing_model").toString() != "constant" || yAxis.value("spacing_model").toString() != "constant" ||
            !closeSpacing(xAxis.value("step").toDouble(-1), storage.grids.front().dx) ||
            !closeSpacing(yAxis.value("step").toDouble(-1), storage.grids.front().dy))
            return reject(QStringLiteral("Canonical grid spacing disagrees with the prepared constant-spacing grid."));
        const auto coastal = config.value("coastal_data").toObject();
        if ((!coastal.isEmpty() && (coastal.value("roughness_representation").toString("excluded") != "excluded" ||
                coastal.value("structures_representation").toString("excluded") != "excluded")) ||
            !coastal.value("vertical_datum_transformations").toArray().isEmpty())
            return reject(QStringLiteral("Solver ABI v1 does not yet expose roughness, structures or datum-report ports."));
        if (!PreparedDomainInputFiles::validateCoastalAlias(config, rootPath, error, control)) return {};
        const auto time = config.value("time").toObject();
        quint64 steps = 0;
        if (!Unsigned(time.value("steps"), steps, true) ||
            !time.value("step_seconds").isDouble() || !std::isfinite(time.value("step_seconds").toDouble()) || time.value("step_seconds").toDouble() <= 0)
            return reject(QStringLiteral("Canonical calculation time is invalid."));
        storage.input.step_seconds = time.value("step_seconds").toDouble();
        storage.input.steps = static_cast<uint64_t>(steps);
        if (time.contains("horizon_seconds")) {
            const double declared = time.value("horizon_seconds").toDouble(-1);
            const double computed = storage.input.step_seconds * static_cast<double>(storage.input.steps);
            if (!std::isfinite(declared) || !closeSpacing(declared, computed))
                return reject(QStringLiteral("Canonical horizon disagrees with calculation step and count."));
        }
        quint64 interval = 0;
        if (!Unsigned(config.value("output").toObject().value("snapshot_interval_steps"), interval))
            return reject(QStringLiteral("Canonical snapshot interval is invalid."));
        storage.input.snapshot_interval_steps = static_cast<uint64_t>(interval);
        for (const auto* key : {"schema_version", "execution_mode", "product_scope", "precision", "solver", "time", "domain", "sources", "safety"})
            if (config.contains(QLatin1String(key))) settings.insert(QLatin1String(key), config.value(QLatin1String(key)));
        QJsonObject coastalSettings;
        for (const auto* key : {"still_water_level", "wet_min", "h_min", "water_level_assumption", "shoreline_rule"})
            if (coastal.contains(QLatin1String(key))) coastalSettings.insert(QLatin1String(key), coastal.value(QLatin1String(key)));
        if (!coastalSettings.isEmpty()) settings.insert("coastal_data", coastalSettings);
        const QString crs = coastal.value("horizontal_crs").toString(), datum = coastal.value("vertical_datum").toString();
        if (bindings.contains("prepared_domain") &&
            ((!crs.isEmpty() && crs != storage.crs) || (!datum.isEmpty() && datum != storage.datum)))
            return reject(QStringLiteral("Canonical CRS or datum disagrees with its prepared domain."));
        if (!crs.isEmpty()) storage.crs = crs;
        if (!datum.isEmpty()) storage.datum = datum;
        auto bathymetrySettings = config.value("bathymetry").toObject();
        bathymetrySettings.remove("asset_role"); bathymetrySettings.remove("format"); bathymetrySettings.remove("generation_model");
        settings.insert("bathymetry", bathymetrySettings);
        for (const auto& input : std::as_const(bindings))
            if (HashExact(input.path, control) != input.sha) return reject(control.isCancelled()
                ? QStringLiteral("Solver input preparation cancelled.") : QStringLiteral("Canonical input changed during solver preparation."));
    }
    if (!std::isfinite(storage.input.step_seconds * static_cast<double>(storage.input.steps)))
        return reject(QStringLiteral("Calculation horizon exceeds the finite numeric range."));
    if (!CartesianCrsDeclaration::validate(storage.crs, error)) return {};
    const auto& root = storage.grids.front();
    settings.insert("coordinates", QJsonObject{{"horizontal_crs", storage.crs}, {"vertical_datum", storage.datum},
        {"horizontal_units", "m"}, {"vertical_units", "m"}, {"georeferenced", storage.georeferenced}});
    settings.insert("grid", QJsonObject{{"rows", root.rows}, {"columns", root.columns}, {"xll_corner", root.x},
        {"yll_corner", root.y}, {"spacing_x", root.dx}, {"spacing_y", root.dy}});
    settings.insert("preparation", QJsonObject{{"mesh_bed_sampling", "bilinear_cell_centers_clamped_v1"},
        {"depth_convention", "positive_down"}, {"orientation", "row_major_north_first"}});
    if (!PathFree(settings)) return reject(QStringLiteral("Solver settings include a file-backed option not represented by ABI v1."));
    const auto settingsEnvelope=CanonicalEnvelopeBudget::encode(CanonicalEnvelopeKind::SolverSettings,settings,error);
    if(!settingsEnvelope)return{};
    storage.settings=settingsEnvelope->bytes();
    if (static_cast<quint64>(storage.settings.size()) > MaximumMetadataBytes ||
        !budget.take(static_cast<quint64>(storage.settings.size()), 1)) return reject(QStringLiteral("Solver settings exceed their byte budget."));
    storage.gridViews.reserve(storage.grids.size());
    for (const auto& grid : storage.grids) {
        nsktsh_solver_grid_v1 view{};
        view.struct_size = static_cast<uint32_t>(sizeof(view)); view.parent_index = grid.parent; view.id = String(grid.id);
        view.rows = static_cast<uint64_t>(grid.rows); view.columns = static_cast<uint64_t>(grid.columns);
        view.xll_corner = grid.x; view.yll_corner = grid.y; view.spacing_x = grid.dx; view.spacing_y = grid.dy;
        view.depth = grid.depth.data(); view.valid = grid.valid.data(); view.value_count = static_cast<uint64_t>(grid.depth.size());
        storage.gridViews.push_back(view);
    }
    storage.meshViews.reserve(storage.meshes.size());
    for (const auto& mesh : storage.meshes) {
        nsktsh_solver_mesh_v1 view{};
        view.struct_size = static_cast<uint32_t>(sizeof(view)); view.id = String(mesh.id); view.xy = mesh.xy.data(); view.node_depth = mesh.depth.data();
        view.node_count = static_cast<uint64_t>(mesh.depth.size()); view.triangles = mesh.triangles.data(); view.triangle_count = static_cast<uint64_t>(mesh.triangles.size() / 3);
        storage.meshViews.push_back(view);
    }
    storage.input.abi_version = NSKTSH_SOLVER_ABI_V1; storage.input.struct_size = static_cast<uint32_t>(sizeof(storage.input));
    storage.input.grids = storage.gridViews.data(); storage.input.grid_count = static_cast<uint64_t>(storage.gridViews.size());
    storage.input.meshes = storage.meshViews.data(); storage.input.mesh_count = static_cast<uint64_t>(storage.meshViews.size());
    storage.input.settings_json = String(storage.settings);
    if (control.isCancelled()) return reject(QStringLiteral("Solver input preparation cancelled."));
    return result;
}
catch (const std::exception& exception)
{ Fail(error, QStringLiteral("Solver input preparation failed: %1").arg(QString::fromUtf8(exception.what()))); return {}; }
