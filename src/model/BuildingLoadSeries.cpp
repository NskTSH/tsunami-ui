#include "BuildingLoadSeries.h"
#include "BuildingModel.h"
#include "SolverGridProvenance.h"
#include "TerminalResultIndex.h"
#include "TerminalRunManifest.h"
#include "solver/PreparedBuildingGeometry.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QtEndian>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <vector>

namespace {
bool Fail(QString* error, const QString& message) { if (error) *error = message; return false; }
bool Keys(const QJsonObject& object, std::initializer_list<const char*> keys)
{ if (object.size() != static_cast<qsizetype>(keys.size())) return false; for (auto key : keys) if (!object.contains(QLatin1String(key))) return false; return true; }
bool Decimal(const QString& text, quint64& output)
{
    static const QRegularExpression pattern(QStringLiteral("^(0|[1-9][0-9]*)$"));
    bool ok = false; output = text.toULongLong(&ok); return ok && pattern.match(text).hasMatch();
}
bool Decimal(const QJsonValue& value, quint64& output) { return value.isString() && Decimal(value.toString(), output); }
bool Bits(const QJsonValue& value, double& output)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{16}$"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch()) return false;
    const auto bytes = QByteArray::fromHex(value.toString().toLatin1()); output = std::bit_cast<double>(qFromLittleEndian<quint64>(bytes.constData()));
    return std::isfinite(output);
}
bool Integer(const QJsonValue& value, quint64 maximum, quint64& output)
{
    if (!value.isDouble()) return false; const double d = value.toDouble();
    if (!std::isfinite(d) || d < 0 || d > static_cast<double>(maximum) || std::floor(d) != d) return false;
    output = static_cast<quint64>(d); return true;
}
bool Number(const QByteArray& text, double& output)
{
    static const QRegularExpression pattern(QStringLiteral("^[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?$"));
    if (text.size() > 128) return false;
    bool ok = false; output = text.toDouble(&ok); return ok && std::isfinite(output) && pattern.match(QString::fromLatin1(text)).hasMatch();
}
bool Close(double actual, double expected)
{ return std::isfinite(actual) && std::isfinite(expected) && std::abs(actual - expected) <= 64 * std::numeric_limits<double>::epsilon() * std::max({1.0, std::abs(actual), std::abs(expected)}); }
const TerminalArtifact* Find(const TerminalRunManifest& manifest, const QString& id)
{ for (const auto& artifact : manifest.artifacts()) if (artifact.id == id) return &artifact; return nullptr; }
bool Read(const TerminalRunManifest& manifest, const QString& id, qint64 maximum, QByteArray& bytes,
          QString* error, const LoadControl& control)
{
    const auto* artifact = Find(manifest, id);
    if (!artifact || !artifact->required || artifact->sizeBytes <= 0 || artifact->sizeBytes > maximum)
        return Fail(error, QStringLiteral("Building load artifact is missing, optional, empty or oversized: %1").arg(id));
    QFile file(manifest.artifactPath(id)); const QFileInfo info(file);
    if (!info.isFile() || info.isSymLink() || info.isJunction() || info.size() != artifact->sizeBytes || !file.open(QIODevice::ReadOnly) ||
        !LoadIo::ReadDocument(file, maximum, bytes, control, QStringLiteral("building-loads")) || file.error() != QFile::NoError ||
        bytes.size() != artifact->sizeBytes || QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) != artifact->sha256)
        return Fail(error, QStringLiteral("Building load artifact changed, failed to read or has a checksum mismatch: %1").arg(id));
    return true;
}
const char* Components[]{"Fx_N", "Fy_N", "Fz_N", "Mx_Nm", "My_Nm", "Mz_Nm"};
}

bool BuildingLoadSeries::loadRunPackage(const QString& packageDirectory, const QString& expectedRunId, QString* error,
    const QString& datasetId, const LoadControl& control, const QString& expectedManifestSha256)
{
    static const QRegularExpression sha(QStringLiteral("^[0-9a-f]{64}$"));
    if (!expectedManifestSha256.isEmpty() && !sha.match(expectedManifestSha256).hasMatch()) return Fail(error, QStringLiteral("Expected building result manifest SHA is invalid."));
    const auto manifest = TerminalRunManifest::load(packageDirectory, expectedRunId, ManifestVerification::VerifyArtifacts, control);
    if (!manifest.isValid()) return Fail(error, manifest.error());
    if (!expectedManifestSha256.isEmpty() && expectedManifestSha256 != manifest.manifestSha256()) return Fail(error, QStringLiteral("Building result manifest differs from the selected result."));
    return load(manifest, error, datasetId, control);
}

bool BuildingLoadSeries::load(const TerminalRunManifest& manifest, QString* error, const QString& datasetId, const LoadControl& control)
{
    if (error) error->clear();
    if (control.isCancelled() || !manifest.isValid() || !manifest.succeeded() || !manifest.artifactsVerified())
        return Fail(error, QStringLiteral("Building loads require an active admission of a verified completed run."));
    const auto output = manifest.effectiveConfig().value(QStringLiteral("solver_output")).toObject();
    const auto requestValue = output.value(QStringLiteral("building_load_request")); const auto request = requestValue.toObject();
    quint64 steps = 0, interval = 0; double dt = 0;
    if (output.value("format") != QJsonValue("nsktsh-solver-output-request") || output.value("schema_version") != QJsonValue(1) ||
        output.value("abi_version") != QJsonValue(3) || !requestValue.isObject() ||
        !Keys(request, {"schema_version", "method", "water_density_kg_m3", "gravity_m_s2", "force_units", "moment_units", "time_units", "coordinate_system", "action", "moment_reference", "object_ids", "geometry_sha256", "geometry_artifact_id", "sample_interval_steps", "steps", "step_seconds_f64le"}) ||
        request.value("schema_version") != QJsonValue(1) || request.value("method") != QJsonValue("hydrostatic_exterior_pressure_v1") ||
        request.value("water_density_kg_m3") != QJsonValue(NSKTSH_SOLVER_HYDROSTATIC_V1_DENSITY_KG_M3) || request.value("gravity_m_s2") != QJsonValue(NSKTSH_SOLVER_HYDROSTATIC_V1_GRAVITY_M_S2) ||
        request.value("force_units") != QJsonValue("N") || request.value("moment_units") != QJsonValue("N*m") || request.value("time_units") != QJsonValue("s") ||
        request.value("coordinate_system") != QJsonValue("right_handed_world_xyz_z_up_metres") || request.value("action") != QJsonValue("fluid_on_building") ||
        request.value("moment_reference") != QJsonValue("fixed_object_reference_xyz") || !request.value("object_ids").isArray() ||
        !Decimal(request.value("steps"), steps) || !steps || !Decimal(request.value("sample_interval_steps"), interval) ||
        !Bits(request.value("step_seconds_f64le"), dt) || dt <= 0 || !std::isfinite(dt * static_cast<double>(steps)) ||
        output.value("steps") != request.value("steps") || output.value("step_seconds_f64le") != request.value("step_seconds_f64le"))
        return Fail(error, QStringLiteral("Building load method, convention, units, geometry request or horizon is invalid."));
    BuildingLoadSeries candidate;
    static const QRegularExpression idPattern(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,127}$"));
    static const QRegularExpression shaPattern(QStringLiteral("^[0-9a-f]{64}$"));
    for (const auto& id : request.value("object_ids").toArray()) {
        if (!id.isString() || !idPattern.match(id.toString()).hasMatch() || candidate.objectIds_.contains(id.toString()))
            return Fail(error, QStringLiteral("Building result object order contains invalid or duplicate IDs."));
        candidate.objectIds_.append(id.toString());
    }
    if (candidate.objectIds_.size() > 1024) return Fail(error, QStringLiteral("Building result exceeds the object limit."));
    const auto index = TerminalResultIndex::load(manifest, control); if (!index.isValid()) return Fail(error, index.error());
    QList<TerminalResultDataset> tables;
    for (const auto& item : index.datasets()) if (item.datasetType == QStringLiteral("building_load_timeseries")) tables.append(item);
    if (candidate.objectIds_.isEmpty()) {
        if (!tables.isEmpty() || Find(manifest, QStringLiteral("building_geometry")) || Find(manifest, QStringLiteral("building_load_timeseries")) ||
            interval || request.value("geometry_sha256") != QJsonValue("") || request.value("geometry_artifact_id") != QJsonValue("") || !datasetId.isEmpty())
            return Fail(error, QStringLiteral("Disabled building request has unsolicited load or geometry artifacts."));
        clear(); return true;
    }
    if (tables.size() != 1 || (!datasetId.isEmpty() && tables.first().id != datasetId) ||
        request.value("geometry_artifact_id") != QJsonValue("building_geometry") || !shaPattern.match(request.value("geometry_sha256").toString()).hasMatch())
        return Fail(error, QStringLiteral("A building request requires exactly one bound geometry and complete object load table."));
    const auto& table = tables.first();
    quint64 expectedRows = 1;
    if (interval) {
        const auto multiples = steps / interval, tail = steps % interval ? quint64{1} : quint64{0};
        if (multiples > std::numeric_limits<quint64>::max() - 1 - tail) return Fail(error, QStringLiteral("Building sample count overflow."));
        expectedRows = multiples + 1 + tail;
    }
    if (expectedRows > static_cast<quint64>(MaximumCsvBytes) / (4 + static_cast<quint64>(candidate.objectIds_.size()) * 12))
        return Fail(error, QStringLiteral("Building requested sample count exceeds the bounded table limit."));
    if (expectedRows > MaximumSamples || expectedRows > MaximumLoadValues / (static_cast<quint64>(candidate.objectIds_.size()) * 6))
        return Fail(error, QStringLiteral("Building load schedule exceeds the 100000 sample or 4000000 scalar-value limit."));
    if (table.orientation != QStringLiteral("building_loads_by_object_v1") || table.dtype != QStringLiteral("csv_float64") ||
        table.units != QStringLiteral("time_seconds_force_N_moment_Nm") || table.rows != expectedRows || table.columns != 2 + 6 * static_cast<quint64>(candidate.objectIds_.size()) ||
        table.id != QStringLiteral("building_load_timeseries") || table.artifactId != QStringLiteral("building_load_timeseries") ||
        table.timestep != steps || !Close(table.timeSeconds, static_cast<double>(steps) * dt))
        return Fail(error, QStringLiteral("Building load table representation, units or requested schedule is inconsistent."));
    const auto* tableArtifact = Find(manifest, table.artifactId);
    if (!tableArtifact || tableArtifact->relativePath != QStringLiteral("results/building_loads.csv"))
        return Fail(error, QStringLiteral("Building load table has an unsupported artifact path."));
    const auto* geometryArtifact = Find(manifest, QStringLiteral("building_geometry"));
    if (!geometryArtifact || geometryArtifact->dtype != QStringLiteral("building-geometry-v1") ||
        geometryArtifact->shape != QList<quint64>{static_cast<quint64>(candidate.objectIds_.size())} ||
        geometryArtifact->relativePath != QStringLiteral("results/building_geometry.v1.json"))
        return Fail(error, QStringLiteral("Building geometry ledger representation is unsupported."));
    QByteArray geometryBytes;
    if (!Read(manifest, QStringLiteral("building_geometry"), MaximumGeometryBytes, geometryBytes, error, control)) return false;
    QJsonParseError jsonError; const auto document = QJsonDocument::fromJson(geometryBytes, &jsonError); const auto geometry = document.object();
    if (jsonError.error != QJsonParseError::NoError || !document.isObject() || document.toJson(QJsonDocument::Compact) != geometryBytes ||
        !Keys(geometry, {"format", "schema_version", "numeric_encoding", "method", "geometry_sha256", "root_binding_sha256", "horizontal_crs", "vertical_datum", "objects", "mapped_cell_owners", "mapped_faces"}) ||
        geometry.value("format") != QJsonValue("nsktsh-building-load-geometry") || geometry.value("schema_version") != QJsonValue(1) ||
        geometry.value("numeric_encoding") != QJsonValue("ieee754-f64le-hex") || geometry.value("method") != QJsonValue("sealed_rigid_cells_v1") ||
        geometry.value("geometry_sha256") != request.value("geometry_sha256") || !geometry.value("objects").isArray() ||
        !geometry.value("mapped_cell_owners").isArray() || !geometry.value("mapped_faces").isArray() ||
        geometry.value("horizontal_crs") != QJsonValue(table.horizontalCrs) || geometry.value("vertical_datum") != QJsonValue(table.verticalDatum))
        return Fail(error, QStringLiteral("Building geometry snapshot is malformed or differs from its load request."));
    SolverGridProvenance provenance;
    if (!SolverGridProvenance::load(manifest, provenance, error, control) || !provenance.isValid())
        return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Building geometry needs verified root-grid provenance."));
    const auto count = provenance.rows() * provenance.columns();
    if (!provenance.columns() || !provenance.rows() || provenance.rows() > 1000000 / provenance.columns() ||
        provenance.horizontalCrs() != table.horizontalCrs || provenance.verticalDatum() != table.verticalDatum)
        return Fail(error, QStringLiteral("Building geometry root size or coordinate registration is unsupported."));
    QByteArray depthBytes, validBytes;
    if (!Read(manifest, QStringLiteral("solver_root_depth"), 8000000, depthBytes, error, control) ||
        !Read(manifest, QStringLiteral("solver_root_valid"), 1000000, validBytes, error, control) ||
        static_cast<quint64>(depthBytes.size()) != count * 8 || static_cast<quint64>(validBytes.size()) != count) return false;
    std::vector<double> depth(static_cast<size_t>(count));
    for (quint64 i = 0; i < count; ++i) depth[static_cast<size_t>(i)] = std::bit_cast<double>(qFromLittleEndian<quint64>(depthBytes.constData() + i * 8));
    nsktsh_solver_grid_v1 root{}; root.struct_size = sizeof(root); root.parent_index = -1; root.rows = provenance.rows(); root.columns = provenance.columns();
    root.xll_corner = provenance.xllCorner(); root.yll_corner = provenance.yllCorner(); root.spacing_x = provenance.spacingX(); root.spacing_y = provenance.spacingY();
    root.depth = depth.data(); root.valid = reinterpret_cast<const uint8_t*>(validBytes.constData()); root.value_count = count;
    const auto objectsJson = geometry.value("objects").toArray(), ownersJson = geometry.value("mapped_cell_owners").toArray(), facesJson = geometry.value("mapped_faces").toArray();
    if (objectsJson.size() != candidate.objectIds_.size() || static_cast<quint64>(ownersJson.size()) != count || facesJson.isEmpty() || facesJson.size() > 100000)
        return Fail(error, QStringLiteral("Building geometry array cardinality is invalid."));
    std::vector<QByteArray> ids; std::vector<std::vector<double>> footprints; std::vector<nsktsh_solver_object_v3> objects;
    ids.reserve(objectsJson.size()); footprints.reserve(objectsJson.size()); objects.reserve(objectsJson.size());
    quint64 totalVertices = 0, polygonOperations = 0;
    for (qsizetype i = 0; i < objectsJson.size(); ++i) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Building geometry loading cancelled."));
        const auto object = objectsJson[i].toObject(); const auto points = object.value("footprint_xy").toArray();
        nsktsh_solver_object_v3 item{}; item.struct_size = sizeof(item);
        if (!objectsJson[i].isObject() || !Keys(object, {"id", "base_elevation", "top_elevation", "reference_x", "reference_y", "reference_z", "footprint_xy"}) ||
            object.value("id") != QJsonValue(candidate.objectIds_[i]) || !object.value("footprint_xy").isArray() ||
            points.size() < 6 || points.size() > 8192 || points.size() % 2 || (totalVertices += static_cast<quint64>(points.size() / 2)) > 65536 ||
            !Bits(object.value("base_elevation"), item.base_elevation) || !Bits(object.value("top_elevation"), item.top_elevation) || item.top_elevation <= item.base_elevation ||
            !Bits(object.value("reference_x"), item.reference_x) || !Bits(object.value("reference_y"), item.reference_y) || !Bits(object.value("reference_z"), item.reference_z))
            return Fail(error, QStringLiteral("Building original object geometry or reference point is invalid."));
        ids.push_back(candidate.objectIds_[i].toLatin1()); footprints.emplace_back(); auto& footprint = footprints.back(); footprint.reserve(points.size());
        QJsonArray decodedPoints; for (const auto& point : points) { double coordinate = 0; if (!Bits(point, coordinate)) return Fail(error, QStringLiteral("Building footprint numeric encoding is invalid.")); footprint.push_back(coordinate); decodedPoints.append(coordinate); }
        const auto vertices = static_cast<quint64>(footprint.size() / 2);
        const auto operations = vertices * (vertices - 1) / 2;
        if (operations > PreparedBuildingGeometry::MaximumGeometryOperations - polygonOperations)
            return Fail(error, QStringLiteral("Building original-polygon validation exceeds its 32000000 operation budget."));
        polygonOperations += operations;
        BuildingModel original;
        original.id = candidate.objectIds_[i]; original.name = original.id;
        original.horizontalCrs = table.horizontalCrs; original.verticalDatum = table.verticalDatum;
        original.baseElevation = item.base_elevation; original.height = item.top_elevation - item.base_elevation;
        original.footprint.reserve(static_cast<qsizetype>(vertices));
        for (size_t vertex = 0; vertex < static_cast<size_t>(vertices); ++vertex)
            original.footprint.append(QPointF(footprint[vertex * 2], footprint[vertex * 2 + 1]));
        QString polygonError;
        if (!original.validate(&polygonError)) return Fail(error, QStringLiteral("Building original footprint is invalid: %1").arg(polygonError));
        item.id = {ids.back().constData(), static_cast<uint64_t>(ids.back().size())}; item.footprint_xy = footprint.data(); item.vertex_count = static_cast<uint64_t>(points.size() / 2); objects.push_back(item);
        candidate.objectMetadata_.insert(candidate.objectIds_[i], QJsonObject{{"id", candidate.objectIds_[i]}, {"name", candidate.objectIds_[i]},
            {"base_elevation", item.base_elevation}, {"top_elevation", item.top_elevation}, {"reference_x", item.reference_x}, {"reference_y", item.reference_y},
            {"reference_z", item.reference_z}, {"footprint_xy", decodedPoints}, {"geometry_sha256", request.value("geometry_sha256")},
            {"root_binding_sha256", geometry.value("root_binding_sha256")}, {"method", "hydrostatic_exterior_pressure_v1"}});
    }
    std::vector<uint32_t> owners; owners.reserve(ownersJson.size()); std::vector<quint64> occupied(objects.size(), 0);
    std::vector<QJsonArray> mappedCells(objects.size()), mappedFaces(objects.size());
    for (qsizetype i = 0; i < ownersJson.size(); ++i) {
        quint64 owner = 0; if (!Integer(ownersJson[i], objects.size(), owner) || (owner && !root.valid[i])) return Fail(error, QStringLiteral("Building mapped cell owner is invalid."));
        owners.push_back(static_cast<uint32_t>(owner)); if (owner) { ++occupied[static_cast<size_t>(owner - 1)]; mappedCells[static_cast<size_t>(owner - 1)].append(QString::number(i)); }
    }
    std::vector<nsktsh_solver_structure_face_v3> faces; faces.reserve(facesJson.size()); QSet<QString> faceKeys;
    for (const auto& value : facesJson) {
        const auto object = value.toObject(); nsktsh_solver_structure_face_v3 face{}; face.struct_size = sizeof(face); quint64 objectIndex = 0, solidCell = 0, fluidCell = 0;
        if (!value.isObject() || !Keys(object, {"object_index", "solid_cell", "fluid_cell", "normal_x", "normal_y", "center_x", "center_y", "length", "bottom_elevation"}) ||
            !Integer(object.value("object_index"), objects.size() - 1, objectIndex) || !Decimal(object.value("solid_cell"), solidCell) ||
            !Decimal(object.value("fluid_cell"), fluidCell) || solidCell >= count || fluidCell >= count ||
            !Bits(object.value("normal_x"), face.normal_x) || !Bits(object.value("normal_y"), face.normal_y) ||
            !Bits(object.value("center_x"), face.center_x) || !Bits(object.value("center_y"), face.center_y) ||
            !Bits(object.value("length"), face.length) || !Bits(object.value("bottom_elevation"), face.bottom_elevation))
            return Fail(error, QStringLiteral("Building mapped face is malformed."));
        face.object_index = static_cast<uint32_t>(objectIndex); face.solid_cell = solidCell; face.fluid_cell = fluidCell;
        const quint64 sr = face.solid_cell / root.columns, sc = face.solid_cell % root.columns, fr = face.fluid_cell / root.columns, fc = face.fluid_cell % root.columns;
        const qint64 dr = static_cast<qint64>(fr) - static_cast<qint64>(sr), dc = static_cast<qint64>(fc) - static_cast<qint64>(sc);
        const QString key = QString::number(face.solid_cell) + '/' + QString::number(face.fluid_cell);
        if (owners[face.solid_cell] != objectIndex + 1 || owners[face.fluid_cell] || !root.valid[face.fluid_cell] || std::abs(dr) + std::abs(dc) != 1 ||
            faceKeys.contains(key) || face.normal_x != static_cast<double>(dc) || face.normal_y != static_cast<double>(-dr) ||
            !Close(face.length, dc ? root.spacing_y : root.spacing_x) ||
            !Close(face.center_x, root.xll_corner + (static_cast<double>(sc) + 0.5 + 0.5 * static_cast<double>(dc)) * root.spacing_x) ||
            !Close(face.center_y, root.yll_corner + (static_cast<double>(root.rows - 1 - sr) + 0.5 - 0.5 * static_cast<double>(dr)) * root.spacing_y) ||
            !Close(face.bottom_elevation, std::max({objects[objectIndex].base_elevation, -root.depth[face.solid_cell], -root.depth[face.fluid_cell]})) ||
            face.bottom_elevation >= objects[objectIndex].top_elevation)
            return Fail(error, QStringLiteral("Building mapped face differs from its root-cell boundary geometry."));
        faceKeys.insert(key); faces.push_back(face); mappedFaces[static_cast<size_t>(objectIndex)].append(value);
    }
    quint64 expectedFaces = 0;
    quint64 occupiedTotal = 0;
    for (quint64 cell = 0; cell < count; ++cell) if (owners[cell]) {
        if (++occupiedTotal > 100000 || objects[owners[cell] - 1].base_elevation > -root.depth[cell] || objects[owners[cell] - 1].top_elevation <= -root.depth[cell])
            return Fail(error, QStringLiteral("Building occupied-cell budget, ground contact or roof elevation is invalid."));
        const quint64 row = cell / root.columns, column = cell % root.columns;
        if (!row || !column || row + 1 == root.rows || column + 1 == root.columns) return Fail(error, QStringLiteral("Building touches the unsupported root boundary."));
        for (qint64 dr = -1; dr <= 1; ++dr) for (qint64 dc = -1; dc <= 1; ++dc) {
            const quint64 neighbor = static_cast<quint64>(static_cast<qint64>(row) + dr) * root.columns + static_cast<quint64>(static_cast<qint64>(column) + dc);
            if (!root.valid[neighbor] || (owners[neighbor] && owners[neighbor] != owners[cell]))
                return Fail(error, QStringLiteral("Building lacks a valid fluid halo or touches another object."));
        }
        for (const auto neighbor : {cell - root.columns, cell + root.columns, cell - 1, cell + 1}) {
            if (!root.valid[neighbor]) return Fail(error, QStringLiteral("Building touches a terrain no-data cell."));
            if (!owners[neighbor]) { ++expectedFaces; if (!faceKeys.contains(QString::number(cell) + '/' + QString::number(neighbor))) return Fail(error, QStringLiteral("Building boundary face was omitted.")); }
        }
    }
    if (expectedFaces != faces.size() || std::any_of(occupied.cbegin(), occupied.cend(), [](quint64 n) { return n == 0; }))
        return Fail(error, QStringLiteral("Building mapped geometry omits an object or exterior face."));
    for (qsizetype i = 0; i < candidate.objectIds_.size(); ++i) {
        auto& metadata = candidate.objectMetadata_[candidate.objectIds_[i]];
        metadata.insert("mapped_area", static_cast<double>(occupied[static_cast<size_t>(i)]) * root.spacing_x * root.spacing_y);
        metadata.insert("mapped_cell_indices", mappedCells[static_cast<size_t>(i)]); metadata.insert("mapped_faces", mappedFaces[static_cast<size_t>(i)]);
        long double area = 0; const auto& points = footprints[static_cast<size_t>(i)]; const auto n = points.size() / 2;
        for (size_t v = 0; v < n; ++v) { const auto next = (v + 1) % n;
            const long double x = static_cast<long double>(points[2 * v]) - points[0], y = static_cast<long double>(points[2 * v + 1]) - points[1];
            const long double nextX = static_cast<long double>(points[2 * next]) - points[0], nextY = static_cast<long double>(points[2 * next + 1]) - points[1];
            area += x * nextY - nextX * y;
        }
        if (!std::isfinite(area) || area == 0) return Fail(error, QStringLiteral("Building footprint has zero or nonfinite area."));
        metadata.insert("original_area", static_cast<double>(std::abs(area) / 2));
    }
    const QByteArray hash = request.value("geometry_sha256").toString().toLatin1();
    nsktsh_solver_structures_v3 structures{}; structures.struct_size = sizeof(structures); structures.method = NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1;
    structures.geometry_sha256 = {hash.constData(), static_cast<uint64_t>(hash.size())}; structures.objects = objects.data(); structures.object_count = objects.size();
    structures.cell_owners = owners.data(); structures.cell_owner_count = owners.size(); structures.faces = faces.data(); structures.face_count = faces.size(); structures.sample_interval_steps = interval;
    if (SolverStructuresRootBindingSha256(root, table.horizontalCrs, table.verticalDatum, error, control) != geometry.value("root_binding_sha256").toString() ||
        SolverStructuresGeometrySha256(root, structures, table.horizontalCrs, table.verticalDatum, error, control) != QString::fromLatin1(hash))
        return Fail(error, QStringLiteral("Building immutable original/mapped geometry SHA or root binding mismatch."));
    QByteArray csv;
    if (!Read(manifest, table.artifactId, MaximumCsvBytes, csv, error, control)) return false;
    if (!csv.endsWith('\n') || csv.contains('\r') || csv.contains('\0')) return Fail(error, QStringLiteral("Building load CSV requires canonical LF ASCII records."));
    QByteArray header("completed_step,time_seconds");
    for (const auto& id : candidate.objectIds_) for (const auto* component : Components) header += ',' + id.toLatin1() + '_' + component;
    const auto headerEnd = csv.indexOf('\n');
    if (headerEnd < 0 || csv.first(headerEnd) != header) return Fail(error, QStringLiteral("Building load CSV changed object/component order or units."));
    quint64 nextStep = interval ? 0 : steps; qsizetype offset = headerEnd + 1;
    while (offset < csv.size()) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Building load CSV loading cancelled."));
        const auto end = csv.indexOf('\n', offset); if (end < offset) return Fail(error, QStringLiteral("Building load CSV is truncated."));
        const auto fields = csv.mid(offset, end - offset).split(','); offset = end + 1;
        quint64 step = 0; double seconds = 0;
        if (static_cast<quint64>(fields.size()) != table.columns || candidate.completedSteps_.size() >= static_cast<qsizetype>(expectedRows) ||
            !Decimal(QString::fromLatin1(fields[0]), step) || step != nextStep || !Number(fields[1], seconds) || seconds < 0 || !Close(seconds, static_cast<double>(step) * dt) ||
            (!candidate.timeSeconds_.isEmpty() && seconds <= candidate.timeSeconds_.last()))
            return Fail(error, QStringLiteral("Building load CSV omitted, duplicated or changed a requested step/time."));
        candidate.completedSteps_.append(step); candidate.timeSeconds_.append(seconds);
        for (qsizetype object = 0; object < candidate.objectIds_.size(); ++object) for (int component = 0; component < 6; ++component) {
            double load = 0; if (!Number(fields[2 + object * 6 + component], load) || (component == 2 && load != 0)) return Fail(error, QStringLiteral("Building CSV has nonfinite loads or unsupported nonzero Fz."));
            candidate.values_[candidate.objectIds_[object]][static_cast<size_t>(component)].append(load);
        }
        if (step < steps) nextStep = interval >= steps - step ? steps : step + interval;
    }
    if (static_cast<quint64>(candidate.completedSteps_.size()) != expectedRows || candidate.completedSteps_.isEmpty() || candidate.completedSteps_.last() != steps)
        return Fail(error, QStringLiteral("Building CSV is missing requested samples or the final load state."));
    candidate.runId_ = manifest.runId(); candidate.manifestSha256_ = manifest.manifestSha256(); candidate.datasetId_ = table.id;
    candidate.horizontalCrs_ = table.horizontalCrs; candidate.verticalDatum_ = table.verticalDatum;
    *this = std::move(candidate); return true;
}

QList<double> BuildingLoadSeries::values(const QString& id, BuildingLoadComponent component) const
{
    const int index = static_cast<int>(component); const auto found = values_.constFind(id);
    return found == values_.cend() || index < 0 || index >= 6 ? QList<double>{} : found.value()[static_cast<size_t>(index)];
}

bool BuildingLoadSeries::exportCsv(const QString& path, const QStringList& selectedIds, QString* error) const
{
    if (!isLoaded() || selectedIds.isEmpty()) return Fail(error, QStringLiteral("Select recorded building loads to export."));
    QSet<QString> unique;
    for (const auto& id : selectedIds) if (!values_.contains(id) || unique.contains(id)) return Fail(error, QStringLiteral("CSV export has an unknown or duplicate building.")); else unique.insert(id);
    QSaveFile file(path); if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    const QByteArray header("run_id,manifest_sha256,object_id,geometry_sha256,method,reference_x_m,reference_y_m,reference_z_m,completed_step,time_seconds,Fx_N,Fy_N,Fz_N,Mx_Nm,My_Nm,Mz_Nm\n");
    if (file.write(header) != header.size()) return Fail(error, file.errorString());
    for (const auto& id : selectedIds) {
        const auto metadata = objectMetadata_.value(id);
        const QByteArray context = runId_.toUtf8() + ',' + manifestSha256_.toLatin1() + ',' + id.toLatin1() + ',' + metadata.value("geometry_sha256").toString().toLatin1() + ',' + method().toLatin1() + ',' +
            QByteArray::number(metadata.value("reference_x").toDouble(), 'g', 17) + ',' + QByteArray::number(metadata.value("reference_y").toDouble(), 'g', 17) + ',' + QByteArray::number(metadata.value("reference_z").toDouble(), 'g', 17) + ',';
        const auto& loads = values_[id];
        for (qsizetype row = 0; row < timeSeconds_.size(); ++row) {
            QByteArray line = context + QByteArray::number(completedSteps_[row]) + ',' + QByteArray::number(timeSeconds_[row], 'g', 17);
            for (int component = 0; component < 6; ++component) line += ',' + QByteArray::number(loads[static_cast<size_t>(component)][row], 'g', 17);
            line += '\n'; if (file.write(line) != line.size()) return Fail(error, file.errorString());
        }
    }
    return file.commit() || Fail(error, file.errorString());
}
