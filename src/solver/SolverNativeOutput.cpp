#include "SolverNativeOutput.h"
#include "model/NativeResultData.h"
#include <QMap>
#include <exception>

using namespace NativeResultData;

namespace {
QJsonObject Ledger(const QString& id, const QString& path, const QString& sha,
                   quint64 bytes, const QJsonArray& shape, const QString& dtype)
{
    return {{"id", id}, {"path", path}, {"sha256", sha}, {"size_bytes", static_cast<qint64>(bytes)},
        {"shape", shape}, {"dtype", dtype}, {"required", true}, {"media_type", "application/octet-stream"}};
}
QString FileName(const QString& prefix, quint64 index, const QString& suffix)
{ return QStringLiteral("native/%1-%2.%3").arg(prefix).arg(index, 6, 10, QLatin1Char('0')).arg(suffix); }
}

struct SolverNativeOutput::State
{
    quint64 rows = 0, columns = 0, steps = 0, interval = 0, quantities = 0, bases = 0, rasterQuantities = 0;
    double x = 0, y = 0, dx = 0, dy = 0, dt = 0;
    bool dynamic = false, active = false, invalid = false, finished = false, sawField = false;
    quint64 maximumMemory = 0, maximumBytes = 0, written = 0, geometryBytes = 0, lastStep = 0;
    QString directory, crs, datum;
    QJsonArray artifacts, epochs, fields;
    NativeGeometryData geometry;
    std::vector<CellLocator> cells;
    QMap<quint32, std::optional<quint64>> next;
    quint64 epochId = 0, epochStep = 0;

    bool writeBlock(QFile& file, const QByteArray& block, QCryptographicHash& hash,
                    QString* error, const LoadControl& control)
    {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Native output cancelled."));
        if (static_cast<quint64>(block.size()) > maximumBytes - std::min(maximumBytes, written))
            return Fail(error, QStringLiteral("Native output exceeds the shared staging byte budget."));
        if (!Space(file.fileName(), static_cast<quint64>(block.size())))
            return Fail(error, QStringLiteral("Native output would consume its disk reserve."));
        if (file.write(block) != block.size()) return Fail(error, QStringLiteral("Native output write failed."));
        hash.addData(block); written += static_cast<quint64>(block.size());
        control.report({QStringLiteral("native_result_write"), file.fileName(), written, maximumBytes, 0, 0});
        return !control.isCancelled() || Fail(error, QStringLiteral("Native output cancelled."));
    }
    bool bytes(const QString& id, const QString& path, const QByteArray& data,
               const QJsonArray& shape, const QString& dtype, QString* error, const LoadControl& control)
    {
        const QString target = QDir(directory).filePath(path);
        if (!SafePath(target, true)) return Fail(error, QStringLiteral("Native output path is unsafe."));
        QFile file(target); if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Fail(error, file.errorString());
        QCryptographicHash hash(QCryptographicHash::Sha256);
        for (qsizetype offset = 0; offset < data.size(); offset += LoadIo::ChunkBytes)
            if (!writeBlock(file, data.mid(offset, LoadIo::ChunkBytes), hash, error, control)) return false;
        if (!file.flush()) return Fail(error, QStringLiteral("Native output flush failed."));
        file.close();
        artifacts.append(Ledger(id, path, QString::fromLatin1(hash.result().toHex()), static_cast<quint64>(data.size()), shape, dtype));
        return true;
    }
    bool f64(const QString& id, const QString& path, const double* data, quint64 count,
             const QJsonArray& shape, const QString& dtype, QString* error, const LoadControl& control)
    {
        if (!data || count > NativeResultIndex::MaximumFieldBytes / 8)
            return Fail(error, QStringLiteral("Native output array exceeds its field byte limit."));
        const QString target = QDir(directory).filePath(path);
        if (!SafePath(target, true)) return Fail(error, QStringLiteral("Native output path is unsafe."));
        QFile file(target); if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Fail(error, file.errorString());
        QCryptographicHash hash(QCryptographicHash::Sha256);
        for (quint64 offset = 0; offset < count;) {
            const quint64 amount = std::min<quint64>(count - offset, static_cast<quint64>(LoadIo::ChunkBytes / 8));
            QByteArray block(static_cast<qsizetype>(amount * 8), Qt::Uninitialized);
            for (quint64 i = 0; i < amount; ++i) {
                const double value = data[static_cast<std::size_t>(offset + i)];
                if (!std::isfinite(value)) return Fail(error, QStringLiteral("Native output contains nonfinite nodal values."));
                qToLittleEndian<quint64>(std::bit_cast<quint64>(value), block.data() + static_cast<qsizetype>(i * 8));
            }
            if (!writeBlock(file, block, hash, error, control)) return false;
            offset += amount;
        }
        if (!file.flush()) return Fail(error, QStringLiteral("Native output flush failed."));
        file.close();
        artifacts.append(Ledger(id, path, QString::fromLatin1(hash.result().toHex()), count * 8, shape, dtype));
        return true;
    }
    QJsonObject root(bool descriptor) const
    {
        QJsonObject result{{"xllcorner", x}, {"yllcorner", y}, {"spacing_x", dx}, {"spacing_y", dy}};
        if (descriptor) {
            result.insert("rows", static_cast<qint64>(rows)); result.insert("columns", static_cast<qint64>(columns));
            result.insert("orientation", "north_to_south");
        } else {
            result.insert("rows", Decimal(rows)); result.insert("columns", Decimal(columns));
            result.insert("horizontal_crs", crs); result.insert("vertical_datum", datum);
        }
        return result;
    }
};

SolverNativeOutput::SolverNativeOutput(const nsktsh_solver_input_v2& input, QString crs, QString datum,
    quint64 maximumMemoryBytes, quint64 maximumStagingBytes) : state_(std::make_unique<State>())
{
    auto& value = *state_;
    value.maximumMemory = maximumMemoryBytes; value.maximumBytes = maximumStagingBytes;
    value.crs = std::move(crs); value.datum = std::move(datum);
    value.invalid = input.abi_version != NSKTSH_SOLVER_ABI_V2 || input.struct_size != sizeof(input) ||
        input.base.abi_version != NSKTSH_SOLVER_ABI_V1 || input.base.struct_size != sizeof(input.base) ||
        input.base.grid_count == 0 || !input.base.grids || input.native_output.struct_size != sizeof(input.native_output) ||
        input.native_output.allow_dynamic_mesh > 1;
    if (value.invalid) return;
    const auto& root = input.base.grids[0];
    if (root.struct_size != sizeof(root) || !root.rows || !root.columns || root.rows > MaximumCells / root.columns ||
        root.value_count != root.rows * root.columns) { value.invalid = true; return; }
    value.rows = root.rows; value.columns = root.columns; value.x = root.xll_corner; value.y = root.yll_corner;
    value.dx = root.spacing_x; value.dy = root.spacing_y; value.dt = input.base.step_seconds;
    value.steps = input.base.steps; value.interval = input.base.snapshot_interval_steps;
    value.quantities = input.native_output.quantity_mask; value.bases = input.native_output.basis_mask;
    value.rasterQuantities = input.raster_quantity_mask; value.dynamic = input.native_output.allow_dynamic_mesh != 0;
}
SolverNativeOutput::~SolverNativeOutput() = default;
quint64 SolverNativeOutput::bytesWritten() const { return state_->written; }

bool SolverNativeOutput::setRemainingBudget(quint64 available, QString* error)
{
    auto& value = *state_;
    if (available > std::numeric_limits<quint64>::max() - value.written) {
        value.invalid = true; return Fail(error, QStringLiteral("Native staging budget overflows."));
    }
    value.maximumBytes = value.written + available; return true;
}

bool SolverNativeOutput::begin(const QString& stagingDirectory, QString* error, const LoadControl& control)
try
{
    auto& value = *state_;
    if (control.isCancelled()) { value.invalid = true; return Fail(error, QStringLiteral("Native output cancelled.")); }
    if (value.invalid || value.active || value.finished || !SafePath(stagingDirectory, true) ||
        !QFileInfo(stagingDirectory).isDir() || !Text(value.crs, 128) || !Text(value.datum, 128) ||
        !value.rows || !value.columns || value.rows > MaximumCells / value.columns ||
        value.rows * value.columns > value.maximumMemory / (sizeof(CellLocator) + sizeof(double)) ||
        !std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.dx) || !std::isfinite(value.dy) ||
        value.dx <= 0 || value.dy <= 0 || !std::isfinite(value.x + static_cast<double>(value.columns) * value.dx) ||
        !std::isfinite(value.y + static_cast<double>(value.rows) * value.dy) || !value.steps ||
        value.steps > static_cast<quint64>(std::numeric_limits<int>::max()) || !std::isfinite(value.dt) || value.dt <= 0 ||
        !std::isfinite(static_cast<double>(value.steps) * value.dt) || !value.quantities || (value.quantities & ~KnownQuantities) ||
        !value.bases || (value.bases & ~KnownBases) || !(value.quantities & NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA)) ||
        (value.rasterQuantities & ~value.quantities)) {
        value.invalid = true; return Fail(error, QStringLiteral("Native output root, request, resources or destination is invalid."));
    }
    const QString native = QDir(stagingDirectory).filePath(QStringLiteral("native"));
    if (!SafePath(native, true) || QFileInfo::exists(native) || !QDir().mkdir(native)) {
        value.invalid = true; return Fail(error, QStringLiteral("Cannot create new native result staging."));
    }
    value.directory = stagingDirectory; value.active = true;
    for (quint32 quantity = 1; quantity <= 7; ++quantity) if (value.quantities & NSKTSH_SOLVER_QUANTITY_BIT(quantity))
        value.next.insert(quantity, First(value.steps, value.interval));
    return true;
}
catch (...) { state_->invalid = true; return Fail(error, QStringLiteral("Native output initialization failed.")); }

bool SolverNativeOutput::appendGeometry(const nsktsh_solver_geometry_v2& geometry, QString* error, const LoadControl& control)
try
{
    auto& value = *state_;
    if (!value.active || value.finished || value.invalid) return Fail(error, QStringLiteral("Native output is inactive or has rejected data."));
    value.invalid = true;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Native output cancelled."));
    const quint64 rootBytes = value.rows * value.columns * (sizeof(CellLocator) + sizeof(double));
    if (geometry.struct_size != sizeof(geometry) || geometry.reserved || !geometry.xy || !geometry.node_depth ||
        !geometry.triangles || !geometry.boundary_edges || !geometry.boundary_tags || value.epochs.size() >= 64 ||
        !GeometryBudget(geometry.node_count, geometry.triangle_count, geometry.boundary_edge_count,
            std::min(value.maximumMemory - rootBytes, NativeResultIndex::MaximumGeometryBytes)) ||
        !Time(geometry.first_step, geometry.time_seconds, value.steps, value.dt) ||
        (value.epochs.isEmpty() ? geometry.epoch_id != 0 || geometry.first_step != 0 || geometry.time_seconds != 0
            : !value.dynamic || geometry.epoch_id <= value.epochId || geometry.first_step <= value.epochStep ||
                (value.sawField && geometry.first_step <= value.lastStep)))
        return Fail(error, QStringLiteral("Native geometry epoch, shape, time or memory budget is invalid."));
    value.geometry = {}; value.cells.clear();
    QByteArray mesh("$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$PhysicalNames\n5\n1 1 \"bottom\"\n1 2 \"right\"\n1 3 \"top\"\n1 4 \"left\"\n2 5 \"domain\"\n$EndPhysicalNames\n$Nodes\n");
    mesh += QByteArray::number(geometry.node_count) + '\n';
    const auto checkSize = [&] { return static_cast<quint64>(mesh.size()) <= NativeResultIndex::MaximumGeometryBytes &&
        static_cast<quint64>(mesh.size()) <= value.maximumMemory; };
    for (quint64 node = 0; node < geometry.node_count; ++node) {
        if ((node & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Native output cancelled."));
        const double x = geometry.xy[static_cast<std::size_t>(node * 2)], y = geometry.xy[static_cast<std::size_t>(node * 2 + 1)];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(geometry.node_depth[static_cast<std::size_t>(node)]))
            return Fail(error, QStringLiteral("Native geometry coordinates or depths are nonfinite."));
        mesh += QByteArray::number(node + 1) + ' ' + QByteArray::number(x, 'g', 17) + ' ' + QByteArray::number(y, 'g', 17) + " 0\n";
        if (!checkSize()) return Fail(error, QStringLiteral("Native mesh serialization exceeds its byte limit."));
    }
    mesh += "$EndNodes\n$Elements\n" + QByteArray::number(geometry.boundary_edge_count + geometry.triangle_count) + '\n';
    for (quint64 edge = 0; edge < geometry.boundary_edge_count; ++edge) {
        if ((edge & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Native output cancelled."));
        const quint64 a = geometry.boundary_edges[static_cast<std::size_t>(edge * 2)], b = geometry.boundary_edges[static_cast<std::size_t>(edge * 2 + 1)];
        const quint32 tag = geometry.boundary_tags[static_cast<std::size_t>(edge)];
        if (a >= geometry.node_count || b >= geometry.node_count || a == b || tag < 1 || tag > 4)
            return Fail(error, QStringLiteral("Native geometry boundary connectivity or tag is invalid."));
        mesh += QByteArray::number(edge + 1) + " 1 2 " + QByteArray::number(tag) + ' ' + QByteArray::number(tag) + ' ' +
            QByteArray::number(a + 1) + ' ' + QByteArray::number(b + 1) + '\n';
        if (!checkSize()) return Fail(error, QStringLiteral("Native mesh serialization exceeds its byte limit."));
    }
    for (quint64 triangle = 0; triangle < geometry.triangle_count; ++triangle) {
        if ((triangle & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Native output cancelled."));
        const quint64 a = geometry.triangles[static_cast<std::size_t>(triangle * 3)], b = geometry.triangles[static_cast<std::size_t>(triangle * 3 + 1)], c = geometry.triangles[static_cast<std::size_t>(triangle * 3 + 2)];
        if (a >= geometry.node_count || b >= geometry.node_count || c >= geometry.node_count)
            return Fail(error, QStringLiteral("Native geometry triangle index is invalid."));
        mesh += QByteArray::number(geometry.boundary_edge_count + triangle + 1) + " 2 2 5 5 " + QByteArray::number(a + 1) + ' ' + QByteArray::number(b + 1) + ' ' + QByteArray::number(c + 1) + '\n';
        if (!checkSize()) return Fail(error, QStringLiteral("Native mesh serialization exceeds its byte limit."));
    }
    mesh += "$EndElements\n";
    const quint64 newBytes = static_cast<quint64>(mesh.size()) + geometry.node_count * 8;
    if (newBytes > NativeResultIndex::MaximumGeometryBytes - value.geometryBytes)
        return Fail(error, QStringLiteral("Native geometry epochs exceed their aggregate byte limit."));
    NativeGeometryData candidate;
    if (!ParseGeometry(mesh, value.x, value.y, static_cast<double>(value.columns) * value.dx, static_cast<double>(value.rows) * value.dy,
        geometry.node_count, geometry.triangle_count, candidate, error, control) ||
        !Locate(candidate, value.rows, value.columns, value.x, value.y, value.dx, value.dy, value.cells, error, control)) return false;
    candidate.nodeDepth.assign(geometry.node_depth, geometry.node_depth + static_cast<std::size_t>(geometry.node_count));
    const quint64 ordinal = static_cast<quint64>(value.epochs.size());
    const QString meshId = QStringLiteral("native_mesh_%1").arg(ordinal, 6, 10, QLatin1Char('0'));
    const QString depthId = QStringLiteral("native_depth_%1").arg(ordinal, 6, 10, QLatin1Char('0'));
    if (!value.bytes(meshId, FileName("mesh-epoch", ordinal, "msh"), mesh, QJsonArray{static_cast<qint64>(geometry.triangle_count), 3},
            QStringLiteral("gmsh-2.2-triangle-mesh"), error, control) ||
        !value.f64(depthId, FileName("depth-epoch", ordinal, "bin"), candidate.nodeDepth.data(), geometry.node_count,
            QJsonArray{static_cast<qint64>(geometry.node_count)}, QStringLiteral("float64-le"), error, control)) return false;
    value.epochs.append(QJsonObject{{"epoch_id", Decimal(geometry.epoch_id)}, {"first_step", Decimal(geometry.first_step)},
        {"time_seconds", geometry.time_seconds}, {"mesh_artifact_id", meshId}, {"mesh_sha256", Sha(mesh)},
        {"depth_artifact_id", depthId}, {"depth_sha256", value.artifacts.last().toObject().value("sha256")},
        {"node_count", Decimal(geometry.node_count)}, {"triangle_count", Decimal(geometry.triangle_count)}});
    value.geometry = std::move(candidate); value.epochId = geometry.epoch_id; value.epochStep = geometry.first_step;
    value.geometryBytes += newBytes; value.invalid = false; return true;
}
catch (...) { state_->invalid = true; return Fail(error, QStringLiteral("Native geometry could not be allocated, encoded or validated.")); }

bool SolverNativeOutput::appendField(const nsktsh_solver_native_field_v2& field, QList<NativeRasterProjection>& projections,
    QString* error, const LoadControl& control)
try
{
    auto& value = *state_;
    if (!value.active || value.finished || value.invalid) return Fail(error, QStringLiteral("Native output is inactive or has rejected data."));
    value.invalid = true;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Native output cancelled."));
    const quint64 dofs = Dofs(field.basis);
    if (field.struct_size != sizeof(field) || field.reserved || !field.values || value.epochs.isEmpty() ||
        field.epoch_id != value.epochId || field.completed_step < value.epochStep || !Time(field.completed_step, field.time_seconds, value.steps, value.dt) ||
        field.quantity < 1 || field.quantity > 7 || !value.next.contains(field.quantity) || !value.next.value(field.quantity) ||
        *value.next.value(field.quantity) != field.completed_step || !dofs || !(value.bases & NSKTSH_SOLVER_BASIS_BIT(field.basis)) ||
        field.dofs_per_element != dofs || field.element_count != value.geometry.triangles.size() / 3 ||
        field.element_count > NativeResultIndex::MaximumFieldBytes / 8 / dofs || field.value_count != field.element_count * dofs ||
        (value.sawField && field.completed_step < value.lastStep) || value.fields.size() >= 10000)
        return Fail(error, QStringLiteral("Native field epoch, quantity, basis, shape, cadence or time is invalid."));
    const quint64 ordinal = static_cast<quint64>(value.fields.size());
    const QString id = QStringLiteral("native_field_%1").arg(ordinal, 6, 10, QLatin1Char('0'));
    if (!value.f64(id, FileName("field", ordinal, "bin"), field.values, field.value_count,
        QJsonArray{static_cast<qint64>(field.element_count), static_cast<qint64>(dofs)}, QStringLiteral("triangle-nodal-float64-le-v1"), error, control)) return false;
    QList<NativeRasterProjection> candidate;
    if (value.rasterQuantities & NSKTSH_SOLVER_QUANTITY_BIT(field.quantity)) {
        NativeRasterProjection projection;
        projection.quantity = field.quantity; projection.step = field.completed_step; projection.timeSeconds = field.time_seconds;
        projection.rows = value.rows; projection.columns = value.columns;
        if (!Project(value.cells, field.values, field.value_count, field.basis, projection.values, error, control)) return false;
        candidate.append(std::move(projection));
    }
    value.fields.append(QJsonObject{{"artifact_id", id}, {"sha256", value.artifacts.last().toObject().value("sha256")},
        {"epoch_id", Decimal(field.epoch_id)}, {"step", Decimal(field.completed_step)}, {"time_seconds", field.time_seconds},
        {"quantity", static_cast<int>(field.quantity)}, {"basis", static_cast<int>(field.basis)},
        {"element_count", Decimal(field.element_count)}, {"dofs_per_element", Decimal(dofs)}, {"value_count", Decimal(field.value_count)}});
    value.next[field.quantity] = Next(field.completed_step, value.steps, value.interval);
    value.lastStep = field.completed_step; value.sawField = true;
    projections = std::move(candidate); value.invalid = false; return true;
}
catch (...) { state_->invalid = true; return Fail(error, QStringLiteral("Native field could not be encoded or projected.")); }

bool SolverNativeOutput::finish(QJsonArray& artifacts, QJsonObject& nativeMetadata, QString* error, const LoadControl& control)
try
{
    auto& value = *state_;
    if (!value.active || value.finished || value.invalid)
        return Fail(error, QStringLiteral("Native result stream is incomplete or has rejected data."));
    value.invalid = true;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Native output cancelled."));
    if (value.epochs.isEmpty() || value.fields.isEmpty())
        return Fail(error, QStringLiteral("Native result stream is incomplete or has rejected data."));
    for (auto iterator = value.next.cbegin(); iterator != value.next.cend(); ++iterator) if (iterator.value())
        return Fail(error, QStringLiteral("Native result stream is missing requested initial, intermediate or final fields."));
    const QJsonObject index{{"format", "nsktsh-native-results"}, {"schema_version", 1}, {"root", value.root(false)},
        {"time", QJsonObject{{"step_seconds", value.dt}, {"steps", Decimal(value.steps)}, {"snapshot_interval_steps", Decimal(value.interval)}}},
        {"request", QJsonObject{{"quantity_mask", Decimal(value.quantities)}, {"basis_mask", Decimal(value.bases)}, {"allow_dynamic_mesh", value.dynamic}}},
        {"epochs", value.epochs}, {"fields", value.fields}};
    const QByteArray bytes = QJsonDocument(index).toJson(QJsonDocument::Compact);
    if (bytes.size() > NativeResultIndex::MaximumIndexBytes) return Fail(error, QStringLiteral("Native result index exceeds its metadata limit."));
    if (!value.bytes(QStringLiteral("native_result_index"), QStringLiteral("native/native_result_index.json"), bytes,
        QJsonArray{1}, QStringLiteral("json"), error, control)) return false;
    QJsonArray epochs;
    for (const auto& item : value.epochs) {
        const auto epoch = item.toObject();
        epochs.append(QJsonObject{{"first_step", static_cast<qint64>(epoch.value("first_step").toString().toULongLong())},
            {"time_seconds", epoch.value("time_seconds")}, {"mesh_artifact_id", epoch.value("mesh_artifact_id")}, {"mesh_sha256", epoch.value("mesh_sha256")}});
    }
    const auto final = value.epochs.last().toObject();
    const QJsonObject descriptor{{"kind", "nsktsh-prepared-result-geometry"}, {"schema_version", 3},
        {"projection_method", "triangle_nodal_root_cell_center"}, {"projection_edge_rule", "lowest_element_index"},
        {"result_orientation", "x_rows_y_columns"}, {"raster_y_direction", "north_to_south"}, {"root", value.root(true)},
        {"mesh_artifact_id", final.value("mesh_artifact_id")}, {"mesh_sha256", final.value("mesh_sha256")}, {"epochs", epochs}};
    const QByteArray geometry = QJsonDocument(descriptor).toJson(QJsonDocument::Compact);
    if (geometry.size() > 1024 * 1024 || !value.bytes(QStringLiteral("prepared_result_geometry"), QStringLiteral("native/prepared_result_geometry.json"),
        geometry, QJsonArray{1}, QStringLiteral("json"), error, control)) return false;
    QJsonArray merged = artifacts;
    for (const auto& artifact : value.artifacts) merged.append(artifact);
    artifacts = std::move(merged);
    nativeMetadata = {{"schema_version", 1}, {"index_artifact_id", "native_result_index"},
        {"quantity_mask", Decimal(value.quantities)}, {"basis_mask", Decimal(value.bases)},
        {"projection", "root_cell_center_lagrange_v1"}, {"projection_edge_rule", "lowest_element_index"}};
    value.finished = true; value.invalid = false; return true;
}
catch (...) { state_->invalid = true; return Fail(error, QStringLiteral("Native result metadata could not be finalized.")); }
