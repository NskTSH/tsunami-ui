#include "PreparedResultGeometry.h"
#include "TerminalRunManifest.h"
#include <nsktsh/io/PreparedTriangleMesh.h>

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRectF>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <iterator>
#include <new>
#include <vector>

namespace {

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

const TerminalArtifact* Artifact(const TerminalRunManifest& manifest, const QString& id)
{
    for (const auto& artifact : manifest.artifacts()) {
        if (artifact.id == id) return &artifact;
    }
    return nullptr;
}

bool ReadArtifact(const TerminalRunManifest& manifest, const TerminalArtifact& artifact,
                  const qint64 maximumBytes, QByteArray& bytes, QString* error,
                  const LoadControl& control)
{
    const QString path = manifest.artifactPath(artifact.id);
    const QFileInfo info(path);
    if (artifact.sizeBytes <= 0 || artifact.sizeBytes > maximumBytes ||
        !info.isFile() || info.isSymLink() || info.size() != artifact.sizeBytes) {
        return Fail(error, QStringLiteral("Prepared result geometry artifact is unsafe or oversized: %1")
            .arg(artifact.id));
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) ||
        !LoadIo::ReadDocument(file, maximumBytes, bytes, control,
            QStringLiteral("prepared_geometry_read")) || bytes.size() != artifact.sizeBytes ||
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) != artifact.sha256) {
        return Fail(error, control.isCancelled() ? QStringLiteral("Result geometry loading cancelled.")
            : QStringLiteral("Prepared result geometry artifact failed checksum verification: %1").arg(artifact.id));
    }
    return true;
}

bool Integer(const QJsonObject& object, const QString& key, const int maximum, int& result)
{
    const QJsonValue value = object.value(key);
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || number < 1 || number > maximum || std::floor(number) != number) return false;
    result = static_cast<int>(number);
    return true;
}

bool Number(const QJsonObject& object, const QString& key, double& result)
{
    const QJsonValue value = object.value(key);
    if (!value.isDouble() || !std::isfinite(value.toDouble())) return false;
    result = value.toDouble();
    return true;
}

bool Near(const double left, const double right)
{
    return std::abs(left - right) <= 64 * std::numeric_limits<double>::epsilon() *
        std::max({1.0, std::abs(left), std::abs(right)});
}

struct Level {
    QString id;
    QString parent;
    QRectF bounds;
    double cellSize = 0;
    int depth = 0;
};

bool HierarchyEdges(const QJsonArray& levels, const PreparedResultGeometry& geometry,
                    QVector<QLineF>& edges, QString* error)
{
    if (levels.isEmpty() || levels.size() > 32) {
        return Fail(error, QStringLiteral("Prepared result hierarchy must contain 1 to 32 levels."));
    }
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$"));
    QMap<QString, Level> admitted;
    quint64 totalCells = 0;
    for (const auto& value : levels) {
        if (!value.isObject()) return Fail(error, QStringLiteral("Prepared result hierarchy level is not an object."));
        const QJsonObject object = value.toObject();
        Level level;
        level.id = object.value(QStringLiteral("id")).toString();
        level.parent = object.value(QStringLiteral("parent_id")).toString();
        int columns = 0;
        int rows = 0;
        double x = 0;
        double y = 0;
        if (!idPattern.match(level.id).hasMatch() || admitted.contains(level.id) ||
            !Integer(object, QStringLiteral("columns"), 1'000'000, columns) ||
            !Integer(object, QStringLiteral("rows"), 1'000'000, rows) ||
            !Number(object, QStringLiteral("xllcorner"), x) ||
            !Number(object, QStringLiteral("yllcorner"), y) ||
            !Number(object, QStringLiteral("cell_size"), level.cellSize) || level.cellSize <= 0) {
            return Fail(error, QStringLiteral("Prepared result hierarchy level registration is invalid."));
        }
        totalCells += static_cast<quint64>(rows) * static_cast<quint64>(columns);
        if (totalCells > 1'000'000U) return Fail(error, QStringLiteral("Prepared result hierarchy exceeds its cell limit."));
        level.bounds = QRectF(x, y, columns * level.cellSize, rows * level.cellSize);
        if (!std::isfinite(level.bounds.right()) || !std::isfinite(level.bounds.bottom())) {
            return Fail(error, QStringLiteral("Prepared result hierarchy extent is non-finite."));
        }
        if (admitted.isEmpty()) {
            if (!level.parent.isEmpty() || columns != geometry.columns() || rows != geometry.rows() ||
                !Near(x, geometry.xllCorner()) || !Near(y, geometry.yllCorner()) ||
                !Near(level.cellSize, geometry.cellSize()) || !Near(level.cellSize, geometry.spacingY())) {
                return Fail(error, QStringLiteral("Prepared result hierarchy root differs from raster registration."));
            }
        } else {
            const auto parent = admitted.constFind(level.parent);
            if (parent == admitted.cend() ||
                !parent->bounds.adjusted(parent->cellSize, parent->cellSize,
                    -parent->cellSize, -parent->cellSize).contains(level.bounds)) {
                return Fail(error, QStringLiteral("Prepared result hierarchy parent is missing or does not contain its child."));
            }
            const double ratio = parent->cellSize / level.cellSize;
            const double column = (x - parent->bounds.left()) / parent->cellSize;
            const double row = (y - parent->bounds.top()) / parent->cellSize;
            if (ratio < 2 || ratio > 8 || !Near(ratio, std::round(ratio)) ||
                !Near(column, std::round(column)) || !Near(row, std::round(row)) ||
                !Near(columns / ratio, std::round(columns / ratio)) ||
                !Near(rows / ratio, std::round(rows / ratio))) {
                return Fail(error, QStringLiteral("Prepared result hierarchy child is not aligned to its parent cells."));
            }
            level.depth = parent->depth + 1;
            if (level.depth > 6) return Fail(error, QStringLiteral("Prepared result hierarchy depth exceeds six."));
            for (const auto& sibling : admitted) {
                if (sibling.parent == level.parent && sibling.bounds.intersects(level.bounds)) {
                    return Fail(error, QStringLiteral("Prepared result hierarchy siblings overlap."));
                }
            }
        }
        const QPointF sw = geometry.scenePoint(x, y);
        const QPointF se = geometry.scenePoint(level.bounds.right(), y);
        const QPointF ne = geometry.scenePoint(level.bounds.right(), level.bounds.bottom());
        const QPointF nw = geometry.scenePoint(x, level.bounds.bottom());
        edges.append({QLineF(sw, se), QLineF(se, ne), QLineF(ne, nw), QLineF(nw, sw)});
        admitted.insert(level.id, level);
    }
    return true;
}

bool ValidateHierarchyCells(const QByteArray& bytes, const QJsonArray& levels,
                            QString* error, const LoadControl& control)
{
    struct NativeLevel {
        QByteArray id;
        QByteArray parent;
        int columns;
        int rows;
        double x;
        double y;
        double cell;
    };
    std::vector<NativeLevel> expected;
    for (const auto& value : levels) {
        const auto level = value.toObject();
        expected.push_back({level.value(QStringLiteral("id")).toString().toUtf8(),
            level.value(QStringLiteral("parent_id")).toString().toUtf8(),
            level.value(QStringLiteral("columns")).toInt(), level.value(QStringLiteral("rows")).toInt(),
            level.value(QStringLiteral("xllcorner")).toDouble(), level.value(QStringLiteral("yllcorner")).toDouble(),
            level.value(QStringLiteral("cell_size")).toDouble()});
    }
    std::string_view remaining(bytes.constData(), static_cast<std::size_t>(bytes.size()));
    const auto line = [&remaining](std::string_view& result) {
        if (remaining.empty()) return false;
        const auto end = remaining.find('\n');
        const auto length = end == std::string_view::npos ? remaining.size() : end;
        if (length > 1024U) return false;
        result = remaining.substr(0U, length);
        remaining.remove_prefix(length + (end != std::string_view::npos ? 1U : 0U));
        if (!result.empty() && result.back() == '\r') result.remove_suffix(1U);
        return true;
    };
    const auto number = [](const std::string_view token, double& result) {
        const auto parsed = std::from_chars(token.data(), token.data() + token.size(), result,
            std::chars_format::general);
        return parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size() && std::isfinite(result);
    };
    const auto integer = [](const std::string_view token, const int expectedValue) {
        int value = -1;
        const auto parsed = std::from_chars(token.data(), token.data() + token.size(), value);
        return parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size() && value == expectedValue;
    };
    std::string_view record;
    if (!line(record) || record != "level_id,parent_id,column,north_row,x_m,y_m,cell_size_m,elevation_m,active,area_m2") {
        return Fail(error, QStringLiteral("Native hierarchy geometry CSV header is invalid."));
    }
    for (const auto& level : expected) {
        for (int row = 0; row < level.rows; ++row) {
            if (control.isCancelled()) return Fail(error, QStringLiteral("Result geometry loading cancelled."));
            for (int column = 0; column < level.columns; ++column) {
                if (!line(record)) return Fail(error, QStringLiteral("Native hierarchy geometry is truncated."));
                std::array<std::string_view, 10> fields;
                for (std::size_t index = 0; index < fields.size(); ++index) {
                    const auto separator = record.find(',');
                    if ((index + 1U < fields.size()) != (separator != std::string_view::npos)) {
                        return Fail(error, QStringLiteral("Native hierarchy geometry CSV field count is invalid."));
                    }
                    fields[index] = record.substr(0U, separator);
                    if (separator != std::string_view::npos) record.remove_prefix(separator + 1U);
                }
                const double expectedX = level.x + (column + 0.5) * level.cell;
                const double expectedY = level.y + (level.rows - row - 0.5) * level.cell;
                double x = 0;
                double y = 0;
                double cell = 0;
                double elevation = 0;
                double area = 0;
                int active = 1;
                for (const auto& child : expected) {
                    if (child.parent == level.id && expectedX >= child.x && expectedY >= child.y &&
                        expectedX < child.x + child.columns * child.cell &&
                        expectedY < child.y + child.rows * child.cell) active = 0;
                }
                if (fields[0] != std::string_view(level.id.constData(), static_cast<std::size_t>(level.id.size())) ||
                    fields[1] != std::string_view(level.parent.constData(), static_cast<std::size_t>(level.parent.size())) ||
                    !integer(fields[2], column) || !integer(fields[3], row) ||
                    !number(fields[4], x) || !Near(x, expectedX) ||
                    !number(fields[5], y) || !Near(y, expectedY) ||
                    !number(fields[6], cell) || !Near(cell, level.cell) ||
                    !number(fields[7], elevation) || !integer(fields[8], active) ||
                    !number(fields[9], area) || !Near(area, level.cell * level.cell)) {
                    return Fail(error, QStringLiteral("Native hierarchy cells disagree with the result geometry descriptor."));
                }
            }
        }
    }
    if (!remaining.empty()) return Fail(error, QStringLiteral("Native hierarchy geometry contains unexpected trailing cells."));
    return true;
}

} // namespace

QPointF PreparedResultGeometry::scenePoint(const double x, const double y) const
{
    return {(x - xllCorner_) / cellSize_, rows_ - (y - yllCorner_) / spacingY_};
}

bool PreparedResultGeometry::sameRegistration(const PreparedResultGeometry& other) const
{
    return rows_ == other.rows_ && columns_ == other.columns_ &&
        Near(xllCorner_, other.xllCorner_) && Near(yllCorner_, other.yllCorner_) &&
        Near(cellSize_, other.cellSize_) && Near(spacingY_, other.spacingY_);
}

bool PreparedResultGeometryTimeline::load(const TerminalRunManifest& manifest,
    std::shared_ptr<const PreparedResultGeometryTimeline>& result, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    result.reset();
    if (!manifest.isValid() || !manifest.artifactsVerified() || !manifest.succeeded()) {
        return Fail(error, QStringLiteral("Prepared geometry requires a verified completed run manifest."));
    }
    const auto* descriptor = Artifact(manifest, QStringLiteral("prepared_result_geometry"));
    if (!descriptor) return true;
    QByteArray bytes;
    if (!ReadArtifact(manifest, *descriptor, PreparedResultGeometry::MaximumDescriptorBytes, bytes, error, control)) return false;
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return Fail(error, QStringLiteral("Prepared result geometry descriptor is not valid JSON."));
    }
    const QJsonObject object = document.object();
    const bool dynamic = object.value(QStringLiteral("schema_version")) == QJsonValue(2) ||
        object.value(QStringLiteral("schema_version")) == QJsonValue(3);
    if (!dynamic && object.value(QStringLiteral("schema_version")) != QJsonValue(1)) {
        return Fail(error, QStringLiteral("Prepared result geometry schema is unsupported."));
    }
    auto timeline = std::make_shared<PreparedResultGeometryTimeline>();
    timeline->dynamic_ = dynamic;
    if (!dynamic) {
        std::shared_ptr<const PreparedResultGeometry> geometry;
        if (!PreparedResultGeometry::loadDescriptor(manifest, object, geometry, error, control)) return false;
        timeline->retainedEdgeBytes_ = static_cast<quint64>(geometry->edges().size()) * sizeof(QLineF);
        timeline->epochs_.append({0, 0, std::move(geometry)});
        result = std::move(timeline);
        return true;
    }
    const QString projection = object.value(QStringLiteral("projection_method")).toString();
    if ((projection != QStringLiteral("dg_p0_root_cell_center") &&
        projection != QStringLiteral("dg_p1_root_cell_center") && projection != QStringLiteral("dg_p2_root_cell_center") &&
        projection != QStringLiteral("triangle_nodal_root_cell_center")) ||
        object.value(QStringLiteral("projection_edge_rule")).toString() != QStringLiteral("lowest_element_index")) {
        return Fail(error, QStringLiteral("Dynamic prepared geometry requires an explicitly defined DG raster projection."));
    }
    const QJsonArray epochs = object.value(QStringLiteral("epochs")).toArray();
    if (epochs.isEmpty() || epochs.size() > MaximumEpochs) {
        return Fail(error, QStringLiteral("Dynamic prepared geometry must contain 1 to 64 mesh epochs."));
    }
    QSet<QString> artifactIds;
    QMap<QString, std::shared_ptr<const PreparedResultGeometry>> geometryByHash;
    quint64 meshBytes = 0;
    for (const auto& value : epochs) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Result geometry loading cancelled."));
        if (!value.isObject()) return Fail(error, QStringLiteral("Prepared mesh epoch is not an object."));
        const auto epoch = value.toObject();
        const auto keys = epoch.keys();
        if (QSet<QString>(keys.cbegin(), keys.cend()) != QSet<QString>{QStringLiteral("first_step"),
            QStringLiteral("time_seconds"), QStringLiteral("mesh_artifact_id"), QStringLiteral("mesh_sha256")}) {
            return Fail(error, QStringLiteral("Prepared mesh epoch fields do not match schema 2."));
        }
        const auto stepValue = epoch.value(QStringLiteral("first_step"));
        double time = 0;
        if (!stepValue.isDouble() || !std::isfinite(stepValue.toDouble()) || stepValue.toDouble() < 0 ||
            stepValue.toDouble() > std::numeric_limits<int>::max() ||
            std::floor(stepValue.toDouble()) != stepValue.toDouble() ||
            !Number(epoch, QStringLiteral("time_seconds"), time) || time < 0) {
            return Fail(error, QStringLiteral("Prepared mesh epoch step or physical time is invalid."));
        }
        const quint64 firstStep = static_cast<quint64>(stepValue.toDouble());
        if ((timeline->epochs_.isEmpty() && (firstStep != 0 || time != 0)) ||
            (!timeline->epochs_.isEmpty() && (firstStep <= timeline->epochs_.back().firstStep ||
                                             time <= timeline->epochs_.back().timeSeconds))) {
            return Fail(error, QStringLiteral("Prepared mesh epochs must start at step/time zero and increase strictly."));
        }
        const QString artifactId = epoch.value(QStringLiteral("mesh_artifact_id")).toString();
        const QString hash = epoch.value(QStringLiteral("mesh_sha256")).toString();
        const auto* artifact = Artifact(manifest, artifactId);
        if (artifactIds.contains(artifactId) || !artifact || artifact->sha256 != hash || artifact->sizeBytes <= 0) {
            return Fail(error, QStringLiteral("Prepared mesh epoch artifact is duplicated or its checksum binding is invalid."));
        }
        const auto size = static_cast<quint64>(artifact->sizeBytes);
        if (size > MaximumTotalMeshBytes - meshBytes) {
            return Fail(error, QStringLiteral("Prepared mesh epochs exceed the aggregate 256 MiB mesh byte limit."));
        }
        meshBytes += size;
        artifactIds.insert(artifactId);
        std::shared_ptr<const PreparedResultGeometry> geometry;
        const auto existing = geometryByHash.constFind(hash);
        if (existing != geometryByHash.cend()) {
            // Regridding can return to an earlier topology. Verify this epoch's
            // durable bytes too, then share the already admitted edge vector.
            QByteArray duplicate;
            if (!ReadArtifact(manifest, *artifact, PreparedResultGeometry::MaximumMeshBytes,
                duplicate, error, control)) return false;
            auto shared = std::make_shared<PreparedResultGeometry>(*existing.value());
            shared->sourceArtifactId_ = artifactId;
            geometry = std::move(shared);
        } else {
            QJsonObject epochDescriptor = object;
            epochDescriptor.insert(QStringLiteral("mesh_artifact_id"), artifactId);
            epochDescriptor.insert(QStringLiteral("mesh_sha256"), hash);
            if (!PreparedResultGeometry::loadDescriptor(manifest, epochDescriptor, geometry, error, control)) return false;
            const quint64 edges = static_cast<quint64>(geometry->edges().size()) * sizeof(QLineF);
            if (edges > MaximumRetainedEdgeBytes - timeline->retainedEdgeBytes_) {
                return Fail(error, QStringLiteral("Prepared mesh epochs exceed the aggregate 256 MiB decoded edge limit."));
            }
            timeline->retainedEdgeBytes_ += edges;
            geometryByHash.insert(hash, geometry);
        }
        timeline->epochs_.append({firstStep, time, std::move(geometry)});
    }
    const auto& final = timeline->epochs_.back().geometry;
    if (object.value(QStringLiteral("mesh_artifact_id")).toString() != final->sourceArtifactId() ||
        object.value(QStringLiteral("mesh_sha256")).toString() != final->sourceSha256()) {
        return Fail(error, QStringLiteral("Prepared result final mesh differs from the final timeline epoch."));
    }
    if (control.isCancelled()) return Fail(error, QStringLiteral("Result geometry loading cancelled."));
    result = std::move(timeline);
    return true;
}

std::shared_ptr<const PreparedResultGeometry> PreparedResultGeometryTimeline::atStep(const quint64 step) const
{
    const auto next = std::upper_bound(epochs_.cbegin(), epochs_.cend(), step,
        [](const quint64 target, const PreparedResultGeometryEpoch& epoch) { return target < epoch.firstStep; });
    return next == epochs_.cbegin() ? nullptr : std::prev(next)->geometry;
}

std::shared_ptr<const PreparedResultGeometry> PreparedResultGeometryTimeline::finalGeometry() const
{
    return epochs_.isEmpty() ? nullptr : epochs_.back().geometry;
}

bool PreparedResultGeometryTimeline::acceptsSample(const quint64 step, const double timeSeconds) const
{
    if (!dynamic_) return true;
    if (!std::isfinite(timeSeconds) || timeSeconds < 0) return false;
    const auto next = std::upper_bound(epochs_.cbegin(), epochs_.cend(), step,
        [](const quint64 target, const PreparedResultGeometryEpoch& epoch) { return target < epoch.firstStep; });
    if (next == epochs_.cbegin()) return false;
    const auto& current = *std::prev(next);
    if (step == current.firstStep) return Near(timeSeconds, current.timeSeconds);
    return timeSeconds > current.timeSeconds &&
        (next == epochs_.cend() || timeSeconds < next->timeSeconds);
}

bool PreparedResultGeometry::load(const TerminalRunManifest& manifest,
    std::shared_ptr<const PreparedResultGeometry>& result, QString* error, const LoadControl& control)
{
    result.reset();
    std::shared_ptr<const PreparedResultGeometryTimeline> timeline;
    if (!PreparedResultGeometryTimeline::load(manifest, timeline, error, control)) return false;
    if (timeline) result = timeline->finalGeometry();
    return true;
}

bool PreparedResultGeometry::loadDescriptor(const TerminalRunManifest& manifest, const QJsonObject& object,
    std::shared_ptr<const PreparedResultGeometry>& result, QString* error, const LoadControl& control)
{
    if (object.value(QStringLiteral("kind")).toString() != QStringLiteral("nsktsh-prepared-result-geometry") ||
        object.value(QStringLiteral("result_orientation")).toString() != QStringLiteral("x_rows_y_columns")) {
        return Fail(error, QStringLiteral("Prepared result geometry kind or result orientation is unsupported."));
    }
    auto candidate = std::make_shared<PreparedResultGeometry>();
    const QString yDirection = object.value(QStringLiteral("raster_y_direction")).toString();
    if (yDirection != QStringLiteral("north_to_south") && yDirection != QStringLiteral("south_to_north")) {
        return Fail(error, QStringLiteral("Prepared result geometry raster y direction is missing or unsupported."));
    }
    candidate->rasterSouthToNorth_ = yDirection == QStringLiteral("south_to_north");
    const QJsonObject root = object.value(QStringLiteral("root")).toObject();
    const bool anisotropic = object.value(QStringLiteral("schema_version")) == QJsonValue(3);
    if (!Number(root, anisotropic ? QStringLiteral("spacing_x") : QStringLiteral("cell_size"), candidate->cellSize_) ||
        candidate->cellSize_ <= 0 ||
        (anisotropic && (!Number(root, QStringLiteral("spacing_y"), candidate->spacingY_) || candidate->spacingY_ <= 0)))
        return Fail(error, QStringLiteral("Prepared result root spacing is invalid."));
    if (!anisotropic) candidate->spacingY_ = candidate->cellSize_;
    if (!Integer(root, QStringLiteral("columns"), 1'000'000, candidate->columns_) ||
        !Integer(root, QStringLiteral("rows"), 1'000'000, candidate->rows_) ||
        static_cast<quint64>(candidate->columns_) * static_cast<quint64>(candidate->rows_) > 1'000'000U ||
        !Number(root, QStringLiteral("xllcorner"), candidate->xllCorner_) ||
        !Number(root, QStringLiteral("yllcorner"), candidate->yllCorner_) ||
        !std::isfinite(candidate->xllCorner_ + candidate->columns_ * candidate->cellSize_) ||
        !std::isfinite(candidate->yllCorner_ + candidate->rows_ * candidate->spacingY_) ||
        root.value(QStringLiteral("orientation")).toString() != QStringLiteral("north_to_south")) {
        return Fail(error, QStringLiteral("Prepared result root registration is invalid."));
    }
    candidate->projectionMethod_ = object.value(QStringLiteral("projection_method")).toString();
    const bool mesh = candidate->projectionMethod_ == QStringLiteral("dg_p2_root_cell_center") ||
        candidate->projectionMethod_ == QStringLiteral("dg_p1_root_cell_center") ||
        candidate->projectionMethod_ == QStringLiteral("dg_p0_root_cell_center") ||
        candidate->projectionMethod_ == QStringLiteral("triangle_nodal_root_cell_center");
    if (!mesh && candidate->projectionMethod_ != QStringLiteral("fv_leaf_area_average")) {
        return Fail(error, QStringLiteral("Prepared result projection method is unsupported."));
    }
    candidate->sourceArtifactId_ = object.value(mesh ? QStringLiteral("mesh_artifact_id")
        : QStringLiteral("hierarchy_geometry_artifact_id")).toString();
    candidate->sourceSha256_ = object.value(mesh ? QStringLiteral("mesh_sha256")
        : QStringLiteral("hierarchy_geometry_sha256")).toString();
    const auto* source = Artifact(manifest, candidate->sourceArtifactId_);
    if (!source || source->sha256 != candidate->sourceSha256_) {
        return Fail(error, QStringLiteral("Prepared result geometry is not bound to its terminal source artifact checksum."));
    }
    if (mesh) {
        QByteArray meshBytes;
        if (!ReadArtifact(manifest, *source, MaximumMeshBytes, meshBytes, error, control)) return false;
        const nsktsh::io::PreparedMeshRectangle rectangle{candidate->xllCorner_, candidate->yllCorner_,
            candidate->columns_ * candidate->cellSize_, candidate->rows_ * candidate->spacingY_};
        const auto parsed = nsktsh::io::ReadPreparedTriangleMesh(
            std::string_view(meshBytes.constData(), static_cast<std::size_t>(meshBytes.size())), rectangle,
            {}, {}, [&control]() { return control.isCancelled(); });
        if (!parsed.Succeeded()) return Fail(error, QStringLiteral("Prepared result mesh is invalid: %1")
            .arg(QString::fromStdString(parsed.message)));
        if (control.isCancelled()) return Fail(error, QStringLiteral("Result geometry loading cancelled."));
        try {
            const auto& native = *parsed.mesh;
            candidate->triangleCount_ = static_cast<qsizetype>(native.triangles.size());
            // One segment for each native triangle edge. Sorting removes the
            // shared edges without inventing any regular-grid triangulation.
            std::vector<std::uint64_t> edgeKeys;
            edgeKeys.reserve(native.triangles.size() * 3U);
            for (const auto& triangle : native.triangles) {
                if (control.isCancelled()) return Fail(error, QStringLiteral("Result geometry loading cancelled."));
                for (std::size_t edge = 0; edge < 3U; ++edge) {
                    const auto a = triangle.nodes[edge];
                    const auto b = triangle.nodes[(edge + 1U) % 3U];
                    edgeKeys.push_back((static_cast<std::uint64_t>(std::min(a, b)) << 32U) | std::max(a, b));
                }
            }
            std::sort(edgeKeys.begin(), edgeKeys.end());
            edgeKeys.erase(std::unique(edgeKeys.begin(), edgeKeys.end()), edgeKeys.end());
            candidate->edges_.reserve(static_cast<qsizetype>(edgeKeys.size()));
            for (const auto key : edgeKeys) {
                if (control.isCancelled()) return Fail(error, QStringLiteral("Result geometry loading cancelled."));
                const auto& a = native.nodes[static_cast<std::size_t>(key >> 32U)];
                const auto& b = native.nodes[static_cast<std::size_t>(key & 0xffffffffULL)];
                candidate->edges_.append(QLineF(candidate->scenePoint(a.x, a.y), candidate->scenePoint(b.x, b.y)));
            }
        } catch (const std::bad_alloc&) {
            return Fail(error, QStringLiteral("Prepared result geometry exceeds available memory."));
        }
    } else {
        const auto levels = object.value(QStringLiteral("levels")).toArray();
        if (!HierarchyEdges(levels, *candidate, candidate->edges_, error)) return false;
        QByteArray nativeCells;
        if (!ReadArtifact(manifest, *source, MaximumMeshBytes, nativeCells, error, control) ||
            !ValidateHierarchyCells(nativeCells, levels, error, control)) return false;
        candidate->hierarchyLevelCount_ = static_cast<int>(levels.size());
    }
    if (control.isCancelled()) return Fail(error, QStringLiteral("Result geometry loading cancelled."));
    result = std::move(candidate);
    return true;
}
