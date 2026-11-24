#include "PreparedMeshValidation.h"
#include "PreparedDomain.h"

#include <nsktsh/io/PreparedTriangleMesh.h>

#include <QBitArray>
#include <QFileInfo>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>
#include <stop_token>

namespace {
constexpr qint64 MaximumMeshBytes = 256LL * 1024 * 1024;
constexpr std::uint64_t MaximumCells = 1'000'000U;

bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool integerEquals(const QJsonValue& value, const std::uint64_t expected)
{
    return value.isDouble() && std::isfinite(value.toDouble()) &&
        value.toDouble() == static_cast<double>(expected);
}

class Tokens
{
public:
    explicit Tokens(const QByteArray& bytes)
        : remaining_(bytes.constData(), static_cast<std::size_t>(bytes.size())) {}

    bool next(std::string_view& token)
    {
        while (!remaining_.empty() && whitespace(remaining_.front())) remaining_.remove_prefix(1U);
        if (remaining_.empty()) return false;
        std::size_t length = 0U;
        while (length < remaining_.size() && !whitespace(remaining_[length])) {
            if (++length > 256U) return false;
        }
        token = remaining_.substr(0U, length);
        remaining_.remove_prefix(length);
        return true;
    }

    bool expect(const std::string_view expected)
    {
        std::string_view token;
        return next(token) && token == expected;
    }

    bool readInteger(std::uint64_t& result)
    {
        std::string_view token;
        if (!next(token) || token.front() == '-' || token.front() == '+') return false;
        const auto parsed = std::from_chars(token.data(), token.data() + token.size(), result);
        return parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size();
    }

    bool integer(const std::uint64_t expected)
    {
        std::uint64_t result = 0U;
        return readInteger(result) && result == expected;
    }

    bool number(double& result)
    {
        std::string_view token;
        if (!next(token)) return false;
        const auto parsed = std::from_chars(token.data(), token.data() + token.size(), result,
            std::chars_format::general);
        return parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size() && std::isfinite(result);
    }

    bool finished()
    {
        while (!remaining_.empty() && whitespace(remaining_.front())) remaining_.remove_prefix(1U);
        return remaining_.empty();
    }

private:
    static bool whitespace(const char value)
    {
        return value == ' ' || value == '\t' || value == '\n' || value == '\r' || value == '\f' || value == '\v';
    }
    std::string_view remaining_;
};
} // namespace

bool validatePreparedMesh(const QString& path, const QJsonObject& metadata,
    const int rows, const int columns, const double xllCorner, const double yllCorner,
    const double cellSize, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    const auto cancelled = [&]() {
        if (!control.isCancelled()) return false;
        fail(error, QStringLiteral("Prepared mesh validation cancelled."));
        return true;
    };
    if (cancelled()) return false;
    if (rows < 1 || columns < 1 || static_cast<std::uint64_t>(rows) > MaximumCells / static_cast<std::uint64_t>(columns) ||
        !std::isfinite(xllCorner) || !std::isfinite(yllCorner) || !std::isfinite(cellSize) || cellSize <= 0.0)
        return fail(error, QStringLiteral("Prepared mesh grid dimensions or coordinates are invalid."));
    const auto width = static_cast<std::uint64_t>(columns);
    const auto height = static_cast<std::uint64_t>(rows);
    const auto stride = width + 1U;
    const auto nodes = stride * (height + 1U);
    const auto triangles = 2U * width * height;
    const auto boundaries = 2U * (width + height);
    const auto expectedHash = metadata.value(QStringLiteral("sha256")).toString();
    const auto areaValue = metadata.value(QStringLiteral("min_area"));
    const double declaredArea = areaValue.toDouble();
    if (!integerEquals(metadata.value(QStringLiteral("node_count")), nodes) ||
        !integerEquals(metadata.value(QStringLiteral("triangle_count")), triangles) ||
        !integerEquals(metadata.value(QStringLiteral("boundary_edge_count")), boundaries) ||
        !areaValue.isDouble() || !std::isfinite(declaredArea) || declaredArea <= 0.0 ||
        expectedHash.size() != 64 || !std::all_of(expectedHash.begin(), expectedHash.end(), [](QChar value) {
            return (value >= QLatin1Char('0') && value <= QLatin1Char('9')) ||
                (value >= QLatin1Char('a') && value <= QLatin1Char('f'));
        })) return fail(error, QStringLiteral("Prepared mesh metadata disagrees with its regular grid."));
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink())
        return fail(error, QStringLiteral("Prepared mesh must be a regular non-symlink file."));
    QFile file(path);
    QByteArray bytes;
    if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > MaximumMeshBytes ||
        !LoadIo::ReadDocument(file, MaximumMeshBytes, bytes, control, QStringLiteral("Reading prepared mesh"))) {
        if (cancelled()) return false;
        return fail(error, QStringLiteral("Prepared mesh exceeds its byte limit or could not be read."));
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (qsizetype offset = 0; offset < bytes.size(); offset += LoadIo::ChunkBytes) {
        if (cancelled()) return false;
        hash.addData(QByteArrayView(bytes.constData() + offset,
            std::min<qsizetype>(LoadIo::ChunkBytes, bytes.size() - offset)));
    }
    if (QString::fromLatin1(hash.result().toHex()) != expectedHash)
        return fail(error, QStringLiteral("Prepared mesh SHA-256 mismatch."));
    Tokens tokens(bytes);
    const auto invalid = [&]() { return fail(error, QStringLiteral("Prepared mesh is not a complete canonical Gmsh 2.2 regular lattice.")); };
    if (!tokens.expect("$MeshFormat") || !tokens.expect("2.2") || !tokens.integer(0U) || !tokens.integer(8U) ||
        !tokens.expect("$EndMeshFormat") || !tokens.expect("$PhysicalNames") || !tokens.integer(5U)) return invalid();
    const char* const names[] = {"\"bottom\"", "\"right\"", "\"top\"", "\"left\"", "\"domain\""};
    for (std::uint64_t index = 0U; index < 5U; ++index) {
        if (!tokens.integer(index < 4U ? 1U : 2U) || !tokens.integer(index + 1U) || !tokens.expect(names[index])) return invalid();
    }
    if (!tokens.expect("$EndPhysicalNames") || !tokens.expect("$Nodes") || !tokens.integer(nodes)) return invalid();
    for (std::uint64_t index = 0U; index < nodes; ++index) {
        if ((index & 4095U) == 0U) {
            control.report({QStringLiteral("Validating prepared mesh nodes"), path, index, nodes, 0, 0});
            if (cancelled()) return false;
        }
        double x = 0.0, y = 0.0, z = 0.0;
        const double expectedX = xllCorner + static_cast<double>(index % stride) * cellSize;
        const double expectedY = yllCorner + static_cast<double>(index / stride) * cellSize;
        if (!tokens.integer(index + 1U) || !tokens.number(x) || !tokens.number(y) || !tokens.number(z) ||
            !std::isfinite(expectedX) || !std::isfinite(expectedY) || x != expectedX || y != expectedY || z != 0.0) return invalid();
    }
    if (!tokens.expect("$EndNodes") || !tokens.expect("$Elements") || !tokens.integer(boundaries + triangles)) return invalid();
    QBitArray boundarySeen(static_cast<qsizetype>(boundaries), false);
    for (std::uint64_t index = 0U; index < boundaries; ++index) {
        if ((index & 4095U) == 0U && cancelled()) return false;
        std::uint64_t tag = 0U, entity = 0U, a = 0U, b = 0U;
        if (!tokens.integer(index + 1U) || !tokens.integer(1U) || !tokens.integer(2U) ||
            !tokens.readInteger(tag) || !tokens.readInteger(entity) || !tokens.readInteger(a) || !tokens.readInteger(b) ||
            tag < 1U || tag > 4U || entity != tag || a < 1U || b < 1U || a > nodes || b > nodes) return invalid();
        --a; --b;
        if (a > b) std::swap(a, b);
        std::uint64_t boundary = boundaries;
        if (tag == 1U && a / stride == 0U && b == a + 1U && b / stride == 0U) boundary = a;
        else if (tag == 2U && a % stride == width && b == a + stride) boundary = width + a / stride;
        else if (tag == 3U && a / stride == height && b == a + 1U && b / stride == height)
            boundary = width + height + a % stride;
        else if (tag == 4U && a % stride == 0U && b == a + stride)
            boundary = 2U * width + height + a / stride;
        if (boundary >= boundaries || boundarySeen.testBit(static_cast<qsizetype>(boundary))) return invalid();
        boundarySeen.setBit(static_cast<qsizetype>(boundary));
    }
    double minimumArea = std::numeric_limits<double>::max();
    for (std::uint64_t index = 0U; index < triangles; ++index) {
        if ((index & 4095U) == 0U) {
            control.report({QStringLiteral("Validating prepared mesh triangles"), path, index, triangles, 0, 0});
            if (cancelled()) return false;
        }
        const auto cell = index / 2U;
        const auto column = cell % width;
        const auto row = cell / width;
        const auto southwest = row * stride + column + 1U;
        const bool upper = (index & 1U) != 0U;
        if (!tokens.integer(boundaries + index + 1U) || !tokens.integer(2U) || !tokens.integer(2U) ||
            !tokens.integer(5U) || !tokens.integer(5U) ||
            !tokens.integer(southwest + (upper ? 1U : 0U)) ||
            !tokens.integer(southwest + (upper ? stride + 1U : 1U)) ||
            !tokens.integer(southwest + stride)) return invalid();
        const double dx = (xllCorner + static_cast<double>(column + 1U) * cellSize) -
            (xllCorner + static_cast<double>(column) * cellSize);
        const double dy = (yllCorner + static_cast<double>(row + 1U) * cellSize) -
            (yllCorner + static_cast<double>(row) * cellSize);
        const double area = 0.5 * (dx * dy);
        if (!std::isfinite(area) || area < 1e-30 || dx <= 0.0 || dy <= 0.0) return invalid();
        minimumArea = std::min(minimumArea, area);
    }
    if (!tokens.expect("$EndElements") || !tokens.finished() || minimumArea != declaredArea) return invalid();
    return !cancelled();
}

bool loadPreparedConformingMesh(const QString& path, const QJsonObject& metadata,
    const int rows, const int columns, const double xllCorner, const double yllCorner,
    const double cellSize, QVector<QPointF>& nodes, QVector<PreparedMeshTriangle>& triangles,
    QString* error, const LoadControl& control)
{
    if (error) error->clear();
    nodes.clear();
    triangles.clear();
    const QString generator = metadata.value("generator").toString();
    if (generator != QLatin1String("regular_triangles_v1") &&
        generator != QLatin1String("conforming_longest_edge_v1"))
        return fail(error, QStringLiteral("Prepared mesh has an unsupported generator."));
    if (rows < 1 || columns < 1 || static_cast<qint64>(rows) * columns > 1000000 ||
        !std::isfinite(xllCorner) || !std::isfinite(yllCorner) || !std::isfinite(cellSize) || cellSize <= 0.0)
        return fail(error, QStringLiteral("Prepared mesh root registration is invalid."));
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink())
        return fail(error, QStringLiteral("Prepared mesh must be a regular non-symlink file."));
    QFile file(path);
    QByteArray bytes;
    if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > MaximumMeshBytes ||
        !LoadIo::ReadDocument(file, MaximumMeshBytes, bytes, control, QStringLiteral("Reading prepared conforming mesh")))
        return fail(error, control.isCancelled() ? QStringLiteral("Prepared mesh validation cancelled.") :
            QStringLiteral("Prepared mesh exceeds its byte limit or could not be read."));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (qsizetype offset = 0; offset < bytes.size(); offset += LoadIo::ChunkBytes) {
        if (control.isCancelled()) return fail(error, QStringLiteral("Prepared mesh validation cancelled."));
        hash.addData(QByteArrayView(bytes.constData() + offset,
            qMin<qsizetype>(LoadIo::ChunkBytes, bytes.size() - offset)));
    }
    if (QString::fromLatin1(hash.result().toHex()) != metadata.value("sha256").toString())
        return fail(error, QStringLiteral("Prepared mesh SHA-256 mismatch."));
    if (control.isCancelled()) return fail(error, QStringLiteral("Prepared mesh validation cancelled."));
    const nsktsh::io::PreparedMeshRectangle rectangle{xllCorner, yllCorner, columns * cellSize, rows * cellSize};
    const auto parsed = nsktsh::io::ReadPreparedTriangleMesh(
        std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())), rectangle, {}, {},
        [&]() { return control.isCancelled(); });
    if (control.isCancelled()) return fail(error, QStringLiteral("Prepared mesh validation cancelled."));
    if (!parsed.Succeeded()) return fail(error, QString::fromStdString(parsed.code + ": " + parsed.message));
    const auto& mesh = *parsed.mesh;
    const auto minimum = metadata.value("min_area");
    if (!integerEquals(metadata.value("node_count"), mesh.nodes.size()) ||
        !integerEquals(metadata.value("triangle_count"), mesh.triangles.size()) ||
        !integerEquals(metadata.value("boundary_edge_count"), mesh.boundary_edges.size()) ||
        !minimum.isDouble() || !std::isfinite(minimum.toDouble()) || minimum.toDouble() <= 0.0 ||
        std::abs(minimum.toDouble() - mesh.min_area) > 32.0 * std::numeric_limits<double>::epsilon() *
            std::max(minimum.toDouble(), mesh.min_area))
        return fail(error, QStringLiteral("Prepared mesh counts or minimum area disagree with the admitted topology."));
    if (generator == QLatin1String("regular_triangles_v1") &&
        !validatePreparedMesh(path, metadata, rows, columns, xllCorner, yllCorner, cellSize, error, control)) return false;
    nodes.reserve(static_cast<qsizetype>(mesh.nodes.size()));
    for (const auto& node : mesh.nodes) nodes.push_back({node.x, node.y});
    triangles.reserve(static_cast<qsizetype>(mesh.triangles.size()));
    for (const auto& triangle : mesh.triangles)
        triangles.push_back({static_cast<int>(triangle.nodes[0]), static_cast<int>(triangle.nodes[1]), static_cast<int>(triangle.nodes[2])});
    return true;
}
