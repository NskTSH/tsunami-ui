#include "SolverBuildingLoadOutput.h"
#include "PreparedBuildingGeometry.h"
#include "model/BuildingLoadSeries.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QtEndian>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <vector>

namespace {
bool Fail(QString* error, const QString& message) { if (error) *error = message; return false; }
QString Sha(const QByteArray& bytes) { return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QByteArray Number(double value) { return value == 0 && std::signbit(value) ? QByteArrayLiteral("-0") : QByteArray::number(value, 'g', 17); }
QString Bits(double value) { char bytes[8]; qToLittleEndian<quint64>(std::bit_cast<quint64>(value), bytes); return QString::fromLatin1(QByteArray(bytes, 8).toHex()); }
bool SafePath(const QString& path)
{
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) return false;
    QString current = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (current.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive)) return false;
    for (const auto& part : current.split('/')) {
        const auto lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower.startsWith(QStringLiteral(".env")) || lower.endsWith(QStringLiteral(".key")) ||
            lower.endsWith(QStringLiteral(".pem")) || lower.endsWith(QStringLiteral(".pfx"))) return false;
    }
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current); if (info.isSymLink() || info.isJunction()) return false;
        const auto parent = info.absolutePath(); if (parent == current) return true; current = parent;
    }
    return false;
}
const char* Components[]{"Fx_N", "Fy_N", "Fz_N", "Mx_Nm", "My_Nm", "Mz_Nm"};
}

struct SolverBuildingLoadOutput::State
{
    nsktsh_solver_grid_v1 root{};
    nsktsh_solver_structures_v3 structures{};
    std::vector<double> depth;
    std::vector<uint8_t> valid;
    std::vector<QByteArray> ids;
    std::vector<std::vector<double>> footprints;
    std::vector<nsktsh_solver_object_v3> objects;
    std::vector<uint32_t> owners;
    std::vector<nsktsh_solver_structure_face_v3> faces;
    QByteArray digest;
    QByteArray rootId;
    QString crs, datum, inputError, staging;
    QByteArray geometry;
    QJsonObject request;
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    quint64 maximumBytes = MaximumBytes, written = 0, csvBytes = 0;
    quint64 steps = 0, interval = 0, expectedRows = 0, rows = 0, nextStep = 0;
    double dt = 0, lastTime = 0;
    bool requested = false, begun = false, invalid = false, finished = false, finalSeen = false;

    bool write(QFile& target, const QByteArray& bytes, bool csv, QString* error, const LoadControl& control)
    {
        if (static_cast<quint64>(bytes.size()) > maximumBytes - qMin(written, maximumBytes) ||
            (csv && static_cast<quint64>(bytes.size()) > BuildingLoadSeries::MaximumCsvBytes - qMin<quint64>(csvBytes, BuildingLoadSeries::MaximumCsvBytes)))
            return Fail(error, QStringLiteral("Building load output exceeds its staging byte limit."));
        for (qsizetype offset = 0; offset < bytes.size(); offset += LoadIo::ChunkBytes) {
            if (control.isCancelled()) return Fail(error, QStringLiteral("Building load output cancelled."));
            const auto count = qMin<qsizetype>(LoadIo::ChunkBytes, bytes.size() - offset);
            QStorageInfo volume(staging); volume.refresh();
            if (!volume.isValid() || !volume.isReady() || volume.bytesAvailable() < 0 ||
                static_cast<quint64>(volume.bytesAvailable()) < 64ULL * 1024 * 1024 + static_cast<quint64>(count))
                return Fail(error, QStringLiteral("Insufficient disk space for building loads and reserve."));
            if (target.write(bytes.constData() + offset, count) != count) return Fail(error, target.errorString());
            if (csv) { hash.addData(QByteArrayView(bytes.constData() + offset, count)); csvBytes += static_cast<quint64>(count); }
            written += static_cast<quint64>(count);
            control.report({QStringLiteral("solver_building_loads_write"), target.fileName(), written, 0, rows, expectedRows});
        }
        return true;
    }
};

SolverBuildingLoadOutput::SolverBuildingLoadOutput(const nsktsh_solver_input_v3& input,
    QString horizontalCrs, QString verticalDatum, quint64 maximumBytes) : state_(std::make_unique<State>())
{
    auto& s = *state_; s.crs = std::move(horizontalCrs); s.datum = std::move(verticalDatum);
    s.maximumBytes = qMin(maximumBytes, MaximumBytes); s.steps = input.base.base.steps; s.dt = input.base.base.step_seconds;
    s.interval = input.structures.sample_interval_steps; s.requested = input.structures.object_count != 0;
    const auto reject = [&](const QString& message) { s.inputError = message; };
    const auto& b = input.base.base; const auto& structures = input.structures;
    if (input.abi_version != NSKTSH_SOLVER_ABI_V3 || input.struct_size != sizeof(input) ||
        input.base.abi_version != NSKTSH_SOLVER_ABI_V2 || input.base.struct_size != sizeof(input.base) ||
        b.abi_version != NSKTSH_SOLVER_ABI_V1 || b.struct_size != sizeof(b) || structures.struct_size != sizeof(structures) ||
        structures.reserved || !s.steps || !std::isfinite(s.dt) || s.dt <= 0 || !std::isfinite(s.dt * static_cast<double>(s.steps))) {
        reject(QStringLiteral("Building load request ABI or horizon is invalid.")); return;
    }
    if (!s.requested) {
        if (structures.method || structures.grid_index || structures.objects || structures.cell_owners || structures.cell_owner_count ||
            structures.faces || structures.face_count || structures.sample_interval_steps || structures.geometry_sha256.data || structures.geometry_sha256.size)
            reject(QStringLiteral("Disabled building load request contains geometry or cadence."));
    } else {
        if (!b.grids || b.grid_count != 1 || b.mesh_count || input.base.native_output.quantity_mask ||
            structures.grid_index || structures.method != NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1 ||
            !structures.geometry_sha256.data || structures.geometry_sha256.size != 64) {
            reject(QStringLiteral("Building loads require sealed rigid cells on one static regular root.")); return;
        }
        // The shared bounded validator runs before any pointer arithmetic/copy.
        QString validation;
        const auto originalSha = SolverStructuresGeometrySha256(b.grids[0], structures, s.crs, s.datum, &validation);
        if (originalSha.isEmpty() || originalSha.toLatin1() != QByteArray(structures.geometry_sha256.data, 64)) {
            reject(validation.isEmpty() ? QStringLiteral("Building request geometry SHA does not match its numerical geometry.") : validation); return;
        }
        s.root = b.grids[0];
        if ((s.root.id.size && !s.root.id.data) || s.root.id.size > 4096) { reject(QStringLiteral("Building root ID is invalid or oversized.")); return; }
        if (s.root.id.size) s.rootId = QByteArray(s.root.id.data, static_cast<qsizetype>(s.root.id.size));
        s.root.id = {s.rootId.constData(), static_cast<uint64_t>(s.rootId.size())};
        s.depth.assign(s.root.depth, s.root.depth + s.root.value_count);
        s.valid.assign(s.root.valid, s.root.valid + s.root.value_count); s.root.depth = s.depth.data(); s.root.valid = s.valid.data();
        s.structures = structures; s.ids.reserve(static_cast<size_t>(structures.object_count));
        s.footprints.reserve(static_cast<size_t>(structures.object_count)); s.objects.reserve(static_cast<size_t>(structures.object_count));
        QJsonArray objectJson;
        for (quint64 index = 0; index < structures.object_count; ++index) {
            const auto& object = structures.objects[index];
            s.ids.emplace_back(object.id.data, static_cast<qsizetype>(object.id.size));
            s.footprints.emplace_back(object.footprint_xy, object.footprint_xy + object.vertex_count * 2);
            s.objects.push_back(object); auto& copy = s.objects.back();
            copy.id = {s.ids.back().constData(), static_cast<uint64_t>(s.ids.back().size())}; copy.footprint_xy = s.footprints.back().data();
            QJsonArray footprint; for (double coordinate : s.footprints.back()) footprint.append(Bits(coordinate));
            objectJson.append(QJsonObject{{"id", QString::fromLatin1(s.ids.back())}, {"base_elevation", Bits(copy.base_elevation)},
                {"top_elevation", Bits(copy.top_elevation)}, {"reference_x", Bits(copy.reference_x)}, {"reference_y", Bits(copy.reference_y)},
                {"reference_z", Bits(copy.reference_z)}, {"footprint_xy", footprint}});
        }
        s.owners.assign(structures.cell_owners, structures.cell_owners + structures.cell_owner_count);
        s.faces.assign(structures.faces, structures.faces + structures.face_count);
        s.structures.objects = s.objects.data(); s.structures.cell_owners = s.owners.data(); s.structures.faces = s.faces.data();
        s.digest = originalSha.toLatin1(); s.structures.geometry_sha256 = {s.digest.constData(), static_cast<uint64_t>(s.digest.size())};
        if (SolverStructuresGeometrySha256(s.root, s.structures, s.crs, s.datum, &validation) != originalSha) {
            reject(QStringLiteral("Building numerical request changed while being copied.")); return;
        }
        QJsonArray ownerJson; for (auto owner : s.owners) ownerJson.append(static_cast<qint64>(owner));
        QJsonArray faceJson; for (const auto& face : s.faces) faceJson.append(QJsonObject{
            {"object_index", static_cast<qint64>(face.object_index)}, {"solid_cell", QString::number(face.solid_cell)},
            {"fluid_cell", QString::number(face.fluid_cell)}, {"normal_x", Bits(face.normal_x)}, {"normal_y", Bits(face.normal_y)},
            {"center_x", Bits(face.center_x)}, {"center_y", Bits(face.center_y)}, {"length", Bits(face.length)}, {"bottom_elevation", Bits(face.bottom_elevation)}});
        const auto rootBinding = SolverStructuresRootBindingSha256(s.root, s.crs, s.datum, &validation);
        s.geometry = QJsonDocument(QJsonObject{{"format", "nsktsh-building-load-geometry"}, {"schema_version", 1}, {"numeric_encoding", "ieee754-f64le-hex"},
            {"method", "sealed_rigid_cells_v1"}, {"geometry_sha256", originalSha}, {"root_binding_sha256", rootBinding},
            {"horizontal_crs", s.crs}, {"vertical_datum", s.datum}, {"objects", objectJson},
            {"mapped_cell_owners", ownerJson}, {"mapped_faces", faceJson}}).toJson(QJsonDocument::Compact);
        if (rootBinding.isEmpty() || s.geometry.size() > BuildingLoadSeries::MaximumGeometryBytes) {
            reject(QStringLiteral("Building geometry snapshot is invalid or exceeds the result geometry limit.")); return;
        }
        if (s.interval) {
            const quint64 multiples = s.steps / s.interval, tail = s.steps % s.interval ? 1 : 0;
            if (multiples > std::numeric_limits<quint64>::max() - 1 - tail) { reject(QStringLiteral("Building sample count overflow.")); return; }
            s.expectedRows = multiples + 1 + tail;
        } else s.expectedRows = 1;
        s.nextStep = s.interval ? 0 : s.steps;
        if (s.expectedRows > BuildingLoadSeries::MaximumSamples ||
            s.expectedRows > BuildingLoadSeries::MaximumLoadValues / (structures.object_count * 6)) {
            reject(QStringLiteral("Building load schedule exceeds the 100000 sample or 4000000 scalar-value limit.")); return;
        }
        if (s.expectedRows > static_cast<quint64>(BuildingLoadSeries::MaximumCsvBytes) / (4 + structures.object_count * 12))
            reject(QStringLiteral("Building load schedule exceeds its bounded output size."));
    }
    QJsonArray ids; for (const auto& id : s.ids) ids.append(QString::fromLatin1(id));
    s.request = {{"schema_version", 1}, {"method", "hydrostatic_exterior_pressure_v1"},
        {"water_density_kg_m3", NSKTSH_SOLVER_HYDROSTATIC_V1_DENSITY_KG_M3}, {"gravity_m_s2", NSKTSH_SOLVER_HYDROSTATIC_V1_GRAVITY_M_S2},
        {"force_units", "N"}, {"moment_units", "N*m"}, {"time_units", "s"},
        {"coordinate_system", "right_handed_world_xyz_z_up_metres"}, {"action", "fluid_on_building"},
        {"moment_reference", "fixed_object_reference_xyz"}, {"object_ids", ids},
        {"geometry_sha256", QString::fromLatin1(s.digest)}, {"geometry_artifact_id", s.requested ? "building_geometry" : ""},
        {"sample_interval_steps", QString::number(s.interval)}, {"steps", QString::number(s.steps)}, {"step_seconds_f64le", Bits(s.dt)}};
}

SolverBuildingLoadOutput::~SolverBuildingLoadOutput() = default;
bool SolverBuildingLoadOutput::enabled() const { return state_->requested; }
quint64 SolverBuildingLoadOutput::bytesWritten() const { return state_->written; }
void SolverBuildingLoadOutput::setByteLimit(quint64 maximumBytes) { state_->maximumBytes = qMin(maximumBytes, MaximumBytes); }
const nsktsh_solver_grid_v1& SolverBuildingLoadOutput::root() const { return state_->root; }

bool SolverBuildingLoadOutput::begin(const QString& stagingDirectory, QString* error, const LoadControl& control)
{
    auto& s = *state_; if (error) error->clear();
    if (s.begun || s.invalid || !s.inputError.isEmpty()) return Fail(error, s.inputError.isEmpty() ? QStringLiteral("Building output already started or failed.") : s.inputError);
    s.invalid = true;
    if (control.isCancelled() || !SafePath(stagingDirectory) || !QFileInfo(stagingDirectory).isDir())
        return Fail(error, QStringLiteral("Building output needs a safe staging directory and active request."));
    s.staging = QFileInfo(stagingDirectory).absoluteFilePath();
    if (enabled()) {
        const QString directory = QDir(s.staging).filePath(QStringLiteral("results"));
        if (!SafePath(directory) || (!QFileInfo(directory).isDir() && !QDir(s.staging).mkdir(QStringLiteral("results"))))
            return Fail(error, QStringLiteral("Cannot create building result directory."));
        QFile geometry(QDir(directory).filePath(QStringLiteral("building_geometry.v1.json")));
        if (!SafePath(geometry.fileName()) || !geometry.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
            !s.write(geometry, s.geometry, false, error, control) || !geometry.flush())
            return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Cannot persist building geometry snapshot."));
        geometry.close();
        s.file.setFileName(QDir(directory).filePath(QStringLiteral("building_loads.csv")));
        if (!SafePath(s.file.fileName()) || !s.file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Fail(error, s.file.errorString());
        QByteArray header("completed_step,time_seconds");
        for (const auto& id : s.ids) for (const auto* component : Components) header += ',' + id + '_' + component;
        header += '\n'; if (!s.write(s.file, header, true, error, control)) return false;
    }
    s.begun = true; s.invalid = false; return true;
}

bool SolverBuildingLoadOutput::append(const nsktsh_solver_object_load_sample_v3& sample, QString* error, const LoadControl& control)
{
    auto& s = *state_; if (error) error->clear();
    if (!s.begun || s.invalid || s.finished) return Fail(error, QStringLiteral("Building load stream is inactive or has failed."));
    s.invalid = true;
    const double expected = static_cast<double>(sample.completed_step) * s.dt;
    if (control.isCancelled() || !enabled() || s.finalSeen || sample.struct_size != sizeof(sample) || sample.reserved || !sample.values ||
        sample.object_count != s.objects.size() || sample.completed_step != s.nextStep || !std::isfinite(sample.time_seconds) ||
        sample.time_seconds < 0 || (s.rows && sample.time_seconds <= s.lastTime) ||
        std::abs(sample.time_seconds - expected) > 64 * std::numeric_limits<double>::epsilon() * std::max({1.0, std::abs(expected), std::abs(sample.time_seconds)}))
        return Fail(error, QStringLiteral("Building sample omitted, duplicated or changed its object count, cadence or time."));
    QByteArray row = QByteArray::number(sample.completed_step) + ',' + Number(sample.time_seconds);
    for (quint64 index = 0; index < sample.object_count * 6; ++index) {
        if (!std::isfinite(sample.values[index]) || (index % 6 == 2 && sample.values[index] != 0))
            return Fail(error, QStringLiteral("Building sample has a nonfinite load or nonzero Fz for exterior hydrostatic pressure."));
        row += ',' + Number(sample.values[index]);
    }
    row += '\n'; if (!s.write(s.file, row, true, error, control)) return false;
    ++s.rows; s.lastTime = sample.time_seconds; s.finalSeen = sample.completed_step == s.steps;
    if (!s.finalSeen) s.nextStep = s.interval >= s.steps - sample.completed_step ? s.steps : sample.completed_step + s.interval;
    s.invalid = false; return true;
}

bool SolverBuildingLoadOutput::finish(QJsonArray& artifacts, QStringList& datasetLines, int datasetIndex,
    QJsonObject& loadMetadata, QString* error, const LoadControl& control)
{
    auto& s = *state_; if (error) error->clear();
    if (!s.begun || s.invalid || s.finished || datasetIndex < 0 || s.written > s.maximumBytes)
        return Fail(error, QStringLiteral("Building output is not ready for final admission."));
    s.invalid = true;
    if (control.isCancelled() || (enabled() && (!s.finalSeen || s.rows != s.expectedRows)))
        return Fail(error, QStringLiteral("Solver completed without the complete requested building load schedule."));
    if (enabled()) {
        if (!s.file.flush() || s.file.size() < 0 || static_cast<quint64>(s.file.size()) != s.csvBytes) return Fail(error, QStringLiteral("Cannot flush building load stream."));
        s.file.close(); const QString hash = QString::fromLatin1(s.hash.result().toHex()); const quint64 columns = 2 + s.objects.size() * 6;
        artifacts.append(QJsonObject{{"id", "building_load_timeseries"}, {"path", "results/building_loads.csv"}, {"sha256", hash},
            {"size_bytes", static_cast<qint64>(s.csvBytes)}, {"shape", QJsonArray{static_cast<qint64>(s.rows), static_cast<qint64>(columns)}},
            {"dtype", "building-load-timeseries-v1"}, {"required", true}, {"media_type", "text/csv; charset=utf-8"}});
        artifacts.append(QJsonObject{{"id", "building_geometry"}, {"path", "results/building_geometry.v1.json"}, {"sha256", Sha(s.geometry)},
            {"size_bytes", static_cast<qint64>(s.geometry.size())}, {"shape", QJsonArray{static_cast<qint64>(s.objects.size())}},
            {"dtype", "building-geometry-v1"}, {"required", true}, {"media_type", "application/json"}});
        const QString prefix = QStringLiteral("dataset.%1.").arg(datasetIndex);
        datasetLines += QStringList{prefix + "id=building_load_timeseries", prefix + "artifact_id=building_load_timeseries",
            prefix + "dataset_type=building_load_timeseries", prefix + "timestep=" + QString::number(s.steps),
            prefix + "time_seconds=" + QString::number(static_cast<double>(s.steps) * s.dt, 'g', 17),
            prefix + "rows=" + QString::number(s.rows), prefix + "columns=" + QString::number(columns),
            prefix + "orientation=building_loads_by_object_v1", prefix + "dtype=csv_float64",
            prefix + "units=time_seconds_force_N_moment_Nm", prefix + "horizontal_crs=" + s.crs,
            prefix + "vertical_datum=" + s.datum, prefix + "sha256=" + hash};
    }
    loadMetadata = {{"building_load_request", s.request}}; s.finished = true; s.invalid = false; return true;
}
