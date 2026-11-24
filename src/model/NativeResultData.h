#pragma once

// Shared mechanical codec/point evaluation for host-written native results.
#include "NativeResultIndex.h"
#include "nsktsh_solver_api_v2.h"
#include <nsktsh/io/PreparedTriangleMesh.h>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>

namespace NativeResultData {
inline constexpr quint64 KnownQuantities = 127;
inline constexpr quint64 KnownBases = 7;
inline constexpr quint64 MaximumCells = 1'000'000;
inline constexpr quint64 MaximumNodes = 2'000'000;
inline constexpr quint64 MaximumTriangles = 2'000'000;
inline constexpr quint64 ReserveBytes = 64ULL * 1024 * 1024;

inline bool Fail(QString* error, const QString& text)
{ if (error) *error = text; return false; }
inline QString Sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
inline bool Digest(const QString& text)
{ return QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(text).hasMatch(); }
inline QString Decimal(quint64 value) { return QString::number(value); }
inline bool Unsigned(const QJsonValue& value, quint64& output, bool positive = false)
{
    if (!value.isString() || !QRegularExpression(QStringLiteral("^(0|[1-9][0-9]*)$")).match(value.toString()).hasMatch()) return false;
    bool ok = false; const quint64 result = value.toString().toULongLong(&ok);
    if (!ok || (positive && !result) || QString::number(result) != value.toString()) return false;
    output = result; return true;
}
inline bool Number(const QJsonValue& value, double& output)
{ if (!value.isDouble() || !std::isfinite(value.toDouble())) return false; output = value.toDouble(); return true; }
inline bool Integer(const QJsonValue& value, quint32& output, quint32 minimum, quint32 maximum)
{
    double number = 0;
    if (!Number(value, number) || std::floor(number) != number || number < minimum || number > maximum) return false;
    output = static_cast<quint32>(number); return true;
}
inline bool Keys(const QJsonObject& object, const QStringList& keys)
{ if (object.size() != keys.size()) return false; for (const auto& key : keys) if (!object.contains(key)) return false; return true; }
inline bool Text(const QString& value, qsizetype maximum)
{
    if (value.isEmpty() || value.size() > maximum) return false;
    for (const QChar character : value) if (character.unicode() < 0x20 || character.unicode() == 0x7f) return false;
    return true;
}
inline bool SafePath(const QString& path, bool write = false)
{
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) return false;
    QString current = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (write && current.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive)) return false;
    for (const auto& part : current.split('/')) {
        const auto lower = part.toCaseFolded();
        if (lower == "secrets" || lower.startsWith(".env") || lower.endsWith(".key") || lower.endsWith(".pem") || lower.endsWith(".pfx")) return false;
    }
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        if (info.absolutePath() == current) return true;
        current = info.absolutePath();
    }
    return false;
}
inline bool Space(const QString& path, quint64 additional)
{
    QStorageInfo storage(QFileInfo(path).absolutePath()); storage.refresh();
    return storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0 &&
        additional <= std::numeric_limits<quint64>::max() - ReserveBytes &&
        static_cast<quint64>(storage.bytesAvailable()) >= ReserveBytes + additional;
}
inline quint64 Dofs(quint32 basis) { return basis == 1 ? 1 : basis == 2 ? 3 : basis == 3 ? 6 : 0; }
inline bool Time(quint64 step, double time, quint64 steps, double dt)
{
    const double expected = static_cast<double>(step) * dt;
    return step <= steps && std::isfinite(time) && time >= 0 && std::isfinite(static_cast<double>(steps) * dt) &&
        std::abs(time - expected) <= 1e-9 * std::max(1.0, std::abs(expected));
}
inline std::optional<quint64> Next(quint64 current, quint64 steps, quint64 interval)
{
    if (current == steps || !interval) return {};
    return interval >= steps - current ? steps : current + interval;
}
inline quint64 First(quint64 steps, quint64 interval) { return interval ? 0 : steps; }
inline const TerminalArtifact* Artifact(const TerminalRunManifest& manifest, const QString& id)
{ for (const auto& artifact : manifest.artifacts()) if (artifact.id == id) return &artifact; return nullptr; }
inline bool ReadBytes(const TerminalRunManifest& manifest, const TerminalArtifact& artifact,
                      quint64 maximum, QByteArray& output, QString* error, const LoadControl& control)
{
    const QString path = manifest.artifactPath(artifact.id); const QFileInfo info(path);
    if (artifact.sizeBytes <= 0 || static_cast<quint64>(artifact.sizeBytes) > maximum ||
        !SafePath(path) || !info.isFile() || info.size() != artifact.sizeBytes)
        return Fail(error, QStringLiteral("Native artifact is unsafe, missing or oversized: %1").arg(artifact.id));
    QFile file(path); QByteArray candidate;
    if (!file.open(QIODevice::ReadOnly) || !LoadIo::ReadDocument(file, static_cast<qint64>(maximum), candidate, control,
        QStringLiteral("native_result_read")) || candidate.size() != artifact.sizeBytes || Sha(candidate) != artifact.sha256)
        return Fail(error, control.isCancelled() ? QStringLiteral("Native result read cancelled.") : QStringLiteral("Native artifact checksum or size mismatch."));
    output = std::move(candidate); return true;
}
inline bool ReadF64(const TerminalRunManifest& manifest, const TerminalArtifact& artifact, quint64 count,
                    std::vector<double>& output, QString* error, const LoadControl& control,
                    const QString& dtype = QStringLiteral("float64-le"))
{
    if (count > NativeResultIndex::MaximumFieldBytes / 8 || count > std::vector<double>().max_size() ||
        artifact.dtype != dtype || artifact.sizeBytes < 0 || static_cast<quint64>(artifact.sizeBytes) != count * 8)
        return Fail(error, QStringLiteral("Native float64 shape, dtype or byte limit is invalid."));
    const QString path = manifest.artifactPath(artifact.id); QFile file(path); const QFileInfo info(path);
    if (!SafePath(path) || !info.isFile() || info.size() != artifact.sizeBytes || !file.open(QIODevice::ReadOnly))
        return Fail(error, QStringLiteral("Native float64 artifact is unavailable."));
    std::vector<double> values(static_cast<std::size_t>(count)); QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 done = 0;
    while (done < count) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Native result read cancelled."));
        const quint64 amount = std::min<quint64>(count - done, static_cast<quint64>(LoadIo::ChunkBytes / 8));
        const QByteArray block = file.read(static_cast<qint64>(amount * 8));
        if (block.size() != static_cast<qsizetype>(amount * 8)) return Fail(error, QStringLiteral("Native float64 artifact is truncated."));
        hash.addData(block);
        for (quint64 i = 0; i < amount; ++i) {
            const double value = std::bit_cast<double>(qFromLittleEndian<quint64>(block.constData() + static_cast<qsizetype>(i * 8)));
            if (!std::isfinite(value)) return Fail(error, QStringLiteral("Native float64 artifact contains nonfinite values."));
            values[static_cast<std::size_t>(done + i)] = value;
        }
        done += amount; control.report({QStringLiteral("native_field_read"), artifact.id, done * 8, count * 8, 0, 0});
    }
    if (control.isCancelled() || !file.atEnd() || file.error() != QFile::NoError ||
        QString::fromLatin1(hash.result().toHex()) != artifact.sha256)
        return Fail(error, control.isCancelled() ? QStringLiteral("Native result read cancelled.") : QStringLiteral("Native float64 checksum or size mismatch."));
    output = std::move(values); return true;
}

inline bool GeometryBudget(quint64 nodes, quint64 triangles, quint64 edges, quint64 maximum)
{
    return nodes >= 4 && nodes <= MaximumNodes && triangles >= 2 && triangles <= MaximumTriangles &&
        edges >= 4 && edges <= nodes + triangles && nodes <= maximum / 192 &&
        triangles <= (maximum - nodes * 192) / 256 && edges <= (maximum - nodes * 192 - triangles * 256) / 48;
}
inline bool ParseGeometry(const QByteArray& bytes, double x, double y, double width, double height,
                          quint64 nodes, quint64 triangles, NativeGeometryData& output,
                          QString* error, const LoadControl& control)
{
    if (bytes.size() > static_cast<qint64>(NativeResultIndex::MaximumGeometryBytes))
        return Fail(error, QStringLiteral("Native mesh bytes exceed their limit."));
    // Admit declared allocation limits before handing the text to the core
    // parser. A small index shape must not permit a much larger mesh header.
    const qsizetype marker = bytes.indexOf("\n$Elements\n");
    const qsizetype countStart = marker < 0 ? -1 : marker + 11;
    const qsizetype countEnd = countStart < 0 ? -1 : bytes.indexOf('\n', countStart);
    quint64 elements = 0;
    if (countStart < 0 || countEnd < countStart || countEnd - countStart > 20 ||
        !Unsigned(QString::fromLatin1(bytes.mid(countStart, countEnd - countStart)), elements, true) ||
        elements < triangles || !GeometryBudget(nodes, triangles, elements - triangles, NativeResultIndex::MaximumGeometryBytes))
        return Fail(error, QStringLiteral("Native mesh header exceeds its declared shape or memory budget."));
    nsktsh::io::PreparedTriangleMeshLimits limits;
    limits.maximum_nodes = nodes; limits.maximum_triangles = triangles;
    limits.maximum_bytes = NativeResultIndex::MaximumGeometryBytes;
    const auto parsed = nsktsh::io::ReadPreparedTriangleMesh(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
        {x, y, width, height}, limits, {}, [&control] { return control.isCancelled(); });
    if (!parsed.Succeeded()) return Fail(error, QStringLiteral("Native mesh topology is invalid: %1").arg(QString::fromStdString(parsed.message)));
    if (parsed.mesh->nodes.size() != nodes || parsed.mesh->triangles.size() != triangles)
        return Fail(error, QStringLiteral("Native mesh shape differs from its index."));
    NativeGeometryData data; data.xy.reserve(static_cast<std::size_t>(nodes * 2));
    data.triangles.reserve(static_cast<std::size_t>(triangles * 3));
    for (const auto& node : parsed.mesh->nodes) { data.xy.push_back(node.x); data.xy.push_back(node.y); }
    for (const auto& triangle : parsed.mesh->triangles) for (const auto index : triangle.nodes) data.triangles.push_back(index);
    for (const auto& edge : parsed.mesh->boundary_edges) {
        data.boundaryEdges.push_back(edge.nodes[0]); data.boundaryEdges.push_back(edge.nodes[1]); data.boundaryTags.push_back(static_cast<quint32>(edge.tag));
    }
    if (control.isCancelled()) return Fail(error, QStringLiteral("Native mesh read cancelled."));
    output = std::move(data); return true;
}

struct CellLocator { quint64 triangle = std::numeric_limits<quint64>::max(); std::array<double, 3> weights{}; };
inline bool Locate(const NativeGeometryData& geometry, quint64 rows, quint64 columns,
                   double x, double y, double dx, double dy, std::vector<CellLocator>& output,
                   QString* error, const LoadControl& control)
{
    if (!rows || !columns || rows > MaximumCells / columns) return Fail(error, QStringLiteral("Native projection root shape is invalid."));
    std::vector<CellLocator> cells(static_cast<std::size_t>(rows * columns));
    for (quint64 element = 0; element < geometry.triangles.size() / 3; ++element) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Native projection cancelled."));
        const auto at = [&](quint64 vertex, quint64 axis) { return geometry.xy[static_cast<std::size_t>(geometry.triangles[static_cast<std::size_t>(element * 3 + vertex)] * 2 + axis)]; };
        const double ax = at(0, 0), ay = at(0, 1), bx = at(1, 0), by = at(1, 1), cx = at(2, 0), cy = at(2, 1);
        const double minimumX = std::min({ax, bx, cx}), maximumX = std::max({ax, bx, cx});
        const double minimumY = std::min({ay, by, cy}), maximumY = std::max({ay, by, cy});
        const auto lower = [](double number, quint64 limit) { return static_cast<quint64>(std::clamp(std::floor(number), 0.0, static_cast<double>(limit - 1))); };
        const quint64 left = lower((minimumX - x) / dx, columns), right = lower((maximumX - x) / dx, columns);
        const quint64 bottom = lower((minimumY - y) / dy, rows), top = lower((maximumY - y) / dy, rows);
        const long double determinant = (static_cast<long double>(bx) - ax) * (static_cast<long double>(cy) - ay) -
            (static_cast<long double>(by) - ay) * (static_cast<long double>(cx) - ax);
        if (!std::isfinite(determinant) || determinant <= 0) return Fail(error, QStringLiteral("Native projection triangle orientation is invalid."));
        for (quint64 southRow = bottom; southRow <= top; ++southRow) {
            if (control.isCancelled()) return Fail(error, QStringLiteral("Native projection cancelled."));
            for (quint64 column = left; column <= right; ++column) {
                auto& cell = cells[static_cast<std::size_t>((rows - southRow - 1) * columns + column)];
                if (cell.triangle != std::numeric_limits<quint64>::max()) continue;
                const long double px = static_cast<long double>(x) + (static_cast<long double>(column) + 0.5L) * dx;
                const long double py = static_cast<long double>(y) + (static_cast<long double>(southRow) + 0.5L) * dy;
                const long double u = ((static_cast<long double>(bx) - px) * (static_cast<long double>(cy) - py) -
                    (static_cast<long double>(by) - py) * (static_cast<long double>(cx) - px)) / determinant;
                const long double v = ((static_cast<long double>(cx) - px) * (static_cast<long double>(ay) - py) -
                    (static_cast<long double>(cy) - py) * (static_cast<long double>(ax) - px)) / determinant;
                const long double w = 1 - u - v;
                constexpr long double tolerance = 128 * std::numeric_limits<double>::epsilon();
                if (u < -tolerance || v < -tolerance || w < -tolerance || u > 1 + tolerance || v > 1 + tolerance || w > 1 + tolerance) continue;
                cell.triangle = element;
                cell.weights = {static_cast<double>(u), static_cast<double>(v), static_cast<double>(w)};
            }
        }
    }
    for (const auto& cell : cells) if (cell.triangle == std::numeric_limits<quint64>::max())
        return Fail(error, QStringLiteral("Native mesh does not cover every registered root-cell centre."));
    output = std::move(cells); return true;
}
inline bool Project(const std::vector<CellLocator>& cells, const double* values, quint64 count, quint32 basis,
                    std::vector<double>& output, QString* error, const LoadControl& control)
{
    const quint64 dofs = Dofs(basis);
    if (!dofs || !values) return Fail(error, QStringLiteral("Native nodal basis or buffer is invalid."));
    std::vector<double> projected(cells.size());
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if ((i & 4095U) == 0 && control.isCancelled()) return Fail(error, QStringLiteral("Native projection cancelled."));
        const auto& cell = cells[i];
        if (cell.triangle >= count / dofs) return Fail(error, QStringLiteral("Native projection field shape is invalid."));
        const auto* state = values + static_cast<std::size_t>(cell.triangle * dofs);
        const double a = cell.weights[0], b = cell.weights[1], c = cell.weights[2];
        const double result = basis == 1 ? state[0] : basis == 2 ? a * state[0] + b * state[1] + c * state[2]
            : a * (2 * a - 1) * state[0] + b * (2 * b - 1) * state[1] + c * (2 * c - 1) * state[2] +
                4 * a * b * state[3] + 4 * b * c * state[4] + 4 * c * a * state[5];
        if (!std::isfinite(result)) return Fail(error, QStringLiteral("Native polynomial projection is nonfinite."));
        projected[i] = result;
    }
    output = std::move(projected); return !control.isCancelled() || Fail(error, QStringLiteral("Native projection cancelled."));
}
} // namespace NativeResultData
