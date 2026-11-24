#include "LocalPreparedMesh.h"

#include <nsktsh/io/PreparedTriangleMesh.h>
#include <QCryptographicHash>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using Triangle = std::array<int, 3>;
quint64 key(int a, int b)
{
    const auto low = static_cast<quint32>(std::min(a, b));
    const auto high = static_cast<quint32>(std::max(a, b));
    return static_cast<quint64>(low) << 32U | high;
}
void check(const LoadControl& control)
{ if (control.isCancelled()) throw std::runtime_error("Domain preparation cancelled."); }
void require(bool value, const char* error)
{ if (!value) throw std::runtime_error(error); }

double elevation(const PreparedDomain& grid, const QPointF& point)
{
    int height = grid.rows, width = grid.columns, depth = 0;
    double x = grid.xllCorner, y = grid.yllCorner, cell = grid.cellSize;
    const QVector<double>* samples = &grid.elevations;
    for (const auto& level : grid.levels) {
        if (level.depth <= depth || point.x() < level.xllCorner || point.y() < level.yllCorner ||
            point.x() > level.xllCorner + level.columns * level.cellSize ||
            point.y() > level.yllCorner + level.rows * level.cellSize) continue;
        height = level.rows; width = level.columns; depth = level.depth;
        x = level.xllCorner; y = level.yllCorner; cell = level.cellSize; samples = &level.elevations;
    }
    const double px = std::clamp((point.x() - x) / cell - 0.5, 0.0, static_cast<double>(width - 1));
    const double py = std::clamp((point.y() - y) / cell - 0.5, 0.0, static_cast<double>(height - 1));
    const int left = static_cast<int>(px), bottom = static_cast<int>(py);
    const int right = std::min(left + 1, width - 1), top = std::min(bottom + 1, height - 1);
    const auto at = [&](int row, int column) { return samples->at((height - row - 1) * width + column); };
    const double dx = px - left, dy = py - bottom;
    return (at(bottom, left) * (1 - dx) + at(bottom, right) * dx) * (1 - dy) +
        (at(top, left) * (1 - dx) + at(top, right) * dx) * dy;
}

double target(const PreparedDomain& grid, const QJsonObject& options,
              const QVector<QPointF>& points, const Triangle& triangle)
{
    double west = std::numeric_limits<double>::infinity(), south = west, low = west;
    double east = -west, north = -west, high = -west, length = 0;
    QPointF center;
    for (int vertex = 0; vertex < 3; ++vertex) {
        const auto& point = points.at(triangle[vertex]);
        const auto& next = points.at(triangle[(vertex + 1) % 3]);
        west = std::min(west, point.x()); east = std::max(east, point.x());
        south = std::min(south, point.y()); north = std::max(north, point.y());
        const double value = elevation(grid, point);
        low = std::min(low, value); high = std::max(high, value);
        length = std::max(length, std::hypot(next.x() - point.x(), next.y() - point.y()));
        center += point;
    }
    const double value = elevation(grid, center / 3.0);
    low = std::min(low, value); high = std::max(high, value);
    double requested = std::numeric_limits<double>::infinity();
    for (const auto& level : grid.levels)
        if (east > level.xllCorner && west < level.xllCorner + level.columns * level.cellSize &&
            north > level.yllCorner && south < level.yllCorner + level.rows * level.cellSize)
            requested = std::min(requested, level.cellSize);
    const double band = options.value("coast_band_m").toDouble();
    const double slope = options.value("slope_threshold").toDouble();
    if ((band > 0 && low <= band && high >= -band) ||
        (slope > 0 && length > 0 && (high - low) / length >= slope))
        requested = std::min(requested, options.value("target_size").toDouble());
    return requested;
}

QByteArray number(double value) { return QByteArray::number(value, 'g', 17); }
}

std::optional<LocalPreparedMesh> buildLocalPreparedMesh(const PreparedDomain& grid,
    const QJsonObject& adaptation, bool schemaTwo, QString* error, const LoadControl& control)
try
{
    if (error) error->clear();
    check(control);
    const bool adaptive = adaptation.value("enabled").toBool();
    const int maximum = adaptive ? adaptation.value("max_triangles").toInt(200000) : 2000000;
    const int maximumPasses = adaptation.value("max_passes").toInt(12);
    require(grid.rows > 0 && grid.columns > 0 &&
        static_cast<qint64>(grid.rows) * grid.columns <= maximum / 2, "Initial mesh exceeds its triangle budget.");
    QVector<QPointF> points;
    QVector<Triangle> triangles;
    const int stride = grid.columns + 1;
    for (int row = 0; row <= grid.rows; ++row) {
        check(control);
        for (int column = 0; column <= grid.columns; ++column)
            points.push_back({grid.xllCorner + column * grid.cellSize, grid.yllCorner + row * grid.cellSize});
    }
    for (int row = 0; row < grid.rows; ++row)
        for (int column = 0; column < grid.columns; ++column) {
            const int a = row * stride + column;
            triangles.push_back({a, a + 1, a + stride});
            triangles.push_back({a + 1, a + stride + 1, a + stride});
        }
    int passes = 0, markedElements = 0, splitEdges = 0;
    for (;;) {
        check(control);
        QSet<quint64> marked;
        int markedThisPass = 0;
        if (adaptive) for (qsizetype index = 0; index < triangles.size(); ++index) {
            if ((index & 4095) == 0) check(control);
            const auto& triangle = triangles.at(index);
            int longest = 0;
            double length = 0;
            for (int edge = 0; edge < 3; ++edge) {
                const auto difference = points.at(triangle[(edge + 1) % 3]) - points.at(triangle[edge]);
                const double candidate = std::hypot(difference.x(), difference.y());
                if (candidate > length) { length = candidate; longest = edge; }
            }
            const double requested = target(grid, adaptation, points, triangle);
            if (length <= requested * (1 + 1e-10)) continue;
            ++markedThisPass;
            marked.insert(key(triangle[longest], triangle[(longest + 1) % 3]));
        }
        if (marked.isEmpty()) break;
        require(passes < maximumPasses, "Adaptive mesh did not meet its targets within the pass limit.");
        qint64 nextCount = triangles.size();
        for (const auto& triangle : triangles)
            for (int edge = 0; edge < 3; ++edge)
                nextCount += marked.contains(key(triangle[edge], triangle[(edge + 1) % 3])) ? 1 : 0;
        require(nextCount <= maximum && points.size() + marked.size() <= 2000000,
            "Adaptive mesh exceeds the element or vertex budget.");
        auto sorted = marked.values();
        std::sort(sorted.begin(), sorted.end());
        QHash<quint64, int> midpoints;
        for (const quint64 edge : sorted) {
            const int first = static_cast<int>(edge >> 32U), second = static_cast<int>(edge & 0xffffffffU);
            const QPointF middle = (points.at(first) + points.at(second)) * 0.5;
            require(middle != points.at(first) && middle != points.at(second), "Mesh refinement exceeds coordinate precision.");
            midpoints.insert(edge, static_cast<int>(points.size()));
            points.push_back(middle);
        }
        QVector<Triangle> refined;
        refined.reserve(static_cast<qsizetype>(nextCount));
        for (qsizetype index = 0; index < triangles.size(); ++index) {
            if ((index & 4095) == 0) check(control);
            const auto& triangle = triangles.at(index);
            const int mids[3]{midpoints.value(key(triangle[0], triangle[1]), -1),
                midpoints.value(key(triangle[1], triangle[2]), -1), midpoints.value(key(triangle[2], triangle[0]), -1)};
            const int count = (mids[0] >= 0) + (mids[1] >= 0) + (mids[2] >= 0);
            if (count == 0) { refined.push_back(triangle); continue; }
            if (count == 3) {
                refined.push_back({triangle[0], mids[0], mids[2]});
                refined.push_back({mids[0], triangle[1], mids[1]});
                refined.push_back({mids[2], mids[1], triangle[2]});
                refined.push_back({mids[0], mids[1], mids[2]});
            } else {
                int edge = 0;
                if (count == 1) { while (mids[edge] < 0) ++edge; }
                else { while (!(mids[edge] >= 0 && mids[(edge + 1) % 3] >= 0)) ++edge; }
                const int a = triangle[edge], b = triangle[(edge + 1) % 3], c = triangle[(edge + 2) % 3];
                const int ab = mids[edge];
                if (count == 1) {
                    refined.push_back({a, ab, c}); refined.push_back({ab, b, c});
                } else {
                    const int bc = mids[(edge + 1) % 3];
                    refined.push_back({ab, b, bc}); refined.push_back({a, ab, bc}); refined.push_back({a, bc, c});
                }
            }
        }
        triangles = std::move(refined);
        ++passes; markedElements += markedThisPass; splitEdges += static_cast<int>(sorted.size());
        control.report({QStringLiteral("Refining mesh"), {}, static_cast<quint64>(passes), static_cast<quint64>(maximumPasses), 0, 0});
    }
    struct Edge { int a{}, b{}, count{}; };
    QHash<quint64, Edge> edges;
    double minimum = std::numeric_limits<double>::infinity();
    for (const auto& triangle : triangles) {
        const auto a = points.at(triangle[1]) - points.at(triangle[0]);
        const auto b = points.at(triangle[2]) - points.at(triangle[0]);
        const double area = (a.x() * b.y() - a.y() * b.x()) * 0.5;
        require(std::isfinite(area) && area >= 1e-30, "Mesh contains a degenerate or inverted triangle.");
        minimum = std::min(minimum, area);
        for (int index = 0; index < 3; ++index) {
            const int u = triangle[index], v = triangle[(index + 1) % 3];
            auto& edge = edges[key(u, v)];
            if (edge.count == 0) { edge.a = u; edge.b = v; }
            ++edge.count;
            require(edge.count <= 2, "Mesh edge is non-manifold.");
        }
    }
    std::array<QVector<std::array<int, 2>>, 4> boundary;
    const double xmax = grid.xllCorner + grid.columns * grid.cellSize;
    const double ymax = grid.yllCorner + grid.rows * grid.cellSize;
    for (const auto& edge : edges) if (edge.count == 1) {
        const auto& a = points.at(edge.a); const auto& b = points.at(edge.b);
        int side = -1;
        if (a.y() == grid.yllCorner && b.y() == grid.yllCorner) side = 0;
        else if (a.x() == xmax && b.x() == xmax) side = 1;
        else if (a.y() == ymax && b.y() == ymax) side = 2;
        else if (a.x() == grid.xllCorner && b.x() == grid.xllCorner) side = 3;
        require(side >= 0, "Mesh has a hanging or unmatched interior edge.");
        boundary[static_cast<std::size_t>(side)].push_back({edge.a, edge.b});
    }
    int boundaryCount = 0;
    for (std::size_t side = 0; side < boundary.size(); ++side) {
        auto& lines = boundary[side];
        std::sort(lines.begin(), lines.end(), [&](const auto& a, const auto& b) {
            return side < 2 ? a[0] < b[0] : a[0] > b[0];
        });
        boundaryCount += static_cast<int>(lines.size());
    }
    QByteArray bytes("$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$PhysicalNames\n5\n1 1 \"bottom\"\n1 2 \"right\"\n1 3 \"top\"\n1 4 \"left\"\n2 5 \"domain\"\n$EndPhysicalNames\n$Nodes\n");
    bytes += QByteArray::number(points.size()) + '\n';
    for (qsizetype index = 0; index < points.size(); ++index) {
        if ((index & 4095) == 0) check(control);
        bytes += QByteArray::number(index + 1) + ' ' + number(points[index].x()) + ' ' + number(points[index].y()) + " 0\n";
    }
    bytes += "$EndNodes\n$Elements\n" + QByteArray::number(triangles.size() + boundaryCount) + '\n';
    int element = 0;
    for (std::size_t side = 0; side < boundary.size(); ++side)
        for (const auto& edge : boundary[side]) {
            const auto tag = QByteArray::number(static_cast<int>(side) + 1);
            bytes += QByteArray::number(++element) + " 1 2 " + tag + ' ' + tag + ' ' + QByteArray::number(edge[0] + 1) + ' ' + QByteArray::number(edge[1] + 1) + '\n';
        }
    for (const auto& triangle : triangles) {
        if ((element & 4095) == 0) check(control);
        bytes += QByteArray::number(++element) + " 2 2 5 5 " + QByteArray::number(triangle[0] + 1) + ' ' +
            QByteArray::number(triangle[1] + 1) + ' ' + QByteArray::number(triangle[2] + 1) + '\n';
        require(bytes.size() <= 256LL * 1024 * 1024, "Mesh output exceeds its byte budget.");
    }
    bytes += "$EndElements\n";
    const auto verified = nsktsh::io::ReadPreparedTriangleMesh(
        std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())),
        {grid.xllCorner, grid.yllCorner, grid.columns * grid.cellSize, grid.rows * grid.cellSize}, {}, {},
        [&] { return control.isCancelled(); });
    require(verified.Succeeded(), "Generated mesh did not pass the shared geometry reader.");
    LocalPreparedMesh result;
    result.bytes = std::move(bytes);
    result.descriptor = {{"path", "mesh.msh"}, {"sha256", QString::fromLatin1(QCryptographicHash::hash(result.bytes, QCryptographicHash::Sha256).toHex())},
        {"node_count", static_cast<int>(points.size())}, {"triangle_count", static_cast<int>(triangles.size())},
        {"boundary_edge_count", boundaryCount}, {"min_area", minimum}};
    if (schemaTwo) result.descriptor.insert("generator", adaptive ? "conforming_longest_edge_v1" : "regular_triangles_v1");
    result.statistics = {{"passes", passes}, {"marked_elements", markedElements}, {"split_edges", splitEdges}, {"target_satisfied", true}};
    return result;
}
catch (const std::exception& exception)
{ if (error) *error = QString::fromUtf8(exception.what()); return std::nullopt; }
