#include "HybridOverlay.h"
#include "model/ProjectStorage.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <utility>

namespace {

constexpr int MaximumGridSide = 200000;
constexpr qsizetype MaximumNodes = 20'000'000;
constexpr qsizetype MaximumTriangles = 40'000'000;

std::shared_ptr<const HybridOverlay> Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return nullptr;
}

struct OverlayTable
{
    QString path;
    QByteArray digest;
};

struct CachedOverlay
{
    QByteArray descriptionDigest;
    QList<OverlayTable> tables;
    std::weak_ptr<const HybridOverlay> overlay;
};

bool ReadTableBytes(const QString& path, QByteArray& bytes, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QCoreApplication::translate("HybridOverlay", "Cannot open %1.").arg(path);
        return false;
    }
    const bool withinBudget = file.size() <= HybridOverlayFormat::MaximumTableBytes;
    if (withinBudget)
        bytes = file.read(HybridOverlayFormat::MaximumTableBytes + 1);
    if (file.error() != QFileDevice::NoError) {
        if (error) *error = QCoreApplication::translate("HybridOverlay", "Cannot open %1.").arg(path);
        return false;
    }
    if (!withinBudget || bytes.size() > HybridOverlayFormat::MaximumTableBytes) {
        if (error) *error = QCoreApplication::translate("HybridOverlay", "%1 exceeds the computational mesh size limit.").arg(path);
        return false;
    }
    return true;
}

// Whitespace-separated numbers, `columns` per line; every line complete.
bool ReadTable(const QString& path, const int columns, std::vector<double>& values,
               QList<OverlayTable>& tables, QString* error)
{
    QByteArray bytes;
    if (!ReadTableBytes(path, bytes, error)) return false;
    tables.append({path, QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)});
    bytes.append('\0');
    const char* cursor = bytes.constData();
    const char* end = cursor + bytes.size() - 1;
    values.clear();
    values.reserve(static_cast<std::size_t>(bytes.size() / 8));
    int inLine = 0;
    while (cursor < end) {
        while (cursor < end && (*cursor == ' ' || *cursor == '\t' || *cursor == '\r')) ++cursor;
        if (cursor >= end) break;
        if (*cursor == '\n') {
            if (inLine != 0 && inLine != columns) {
                if (error) *error = QCoreApplication::translate("HybridOverlay", "%1: a line has %2 numbers, expected %3.").arg(path).arg(inLine).arg(columns);
                return false;
            }
            inLine = 0;
            ++cursor;
            continue;
        }
        char* parsedEnd = nullptr;
        errno = 0;
        const double value = std::strtod(cursor, &parsedEnd);
        if (parsedEnd == cursor || errno == ERANGE || !std::isfinite(value)) {
            if (error) *error = QCoreApplication::translate("HybridOverlay", "%1 contains a value that is not a finite number.").arg(path);
            return false;
        }
        values.push_back(value);
        ++inLine;
        cursor = parsedEnd;
    }
    if (inLine != 0 && inLine != columns) {
        if (error) *error = QCoreApplication::translate("HybridOverlay", "%1: the last line is incomplete.").arg(path);
        return false;
    }
    if (values.size() % static_cast<std::size_t>(columns) != 0) {
        if (error) *error = QCoreApplication::translate("HybridOverlay", "%1 does not hold whole rows.").arg(path);
        return false;
    }
    return true;
}

std::shared_ptr<const HybridOverlay> ParseOverlay(const QString& path, const QByteArray& bytes,
                                                  QList<OverlayTable>& tables, QString* error)
{
    QJsonObject root;
    if (!HybridOverlayFormat::Decode(bytes, path, root, error)) return nullptr;

    auto overlay = std::make_shared<HybridOverlay>();
    overlay->title = root.value(QStringLiteral("title")).toString().left(512);
    overlay->runId = root.value(QStringLiteral("run_id")).toString().left(256);
    const QJsonObject grid = root.value(QStringLiteral("grid")).toObject();
    overlay->rows = grid.value(QStringLiteral("rows")).toInt(0);
    overlay->columns = grid.value(QStringLiteral("columns")).toInt(0);
    const double dx = grid.value(QStringLiteral("dx_m")).toDouble(0.0);
    const double dy = grid.value(QStringLiteral("dy_m")).toDouble(0.0);
    if (overlay->rows <= 0 || overlay->columns <= 0 || overlay->rows > MaximumGridSide ||
        overlay->columns > MaximumGridSide || !(dx > 0) || !(dy > 0) || !std::isfinite(dx) || !std::isfinite(dy))
        return Fail(error, QCoreApplication::translate("HybridOverlay", "The structured grid has invalid dimensions or spacing (rows, columns, dx_m, dy_m)."));
    if (grid.contains(QStringLiteral("xllcorner")) || grid.contains(QStringLiteral("yllcorner")) ||
        grid.contains(QStringLiteral("cellsize"))) {
        const double xll = grid.value(QStringLiteral("xllcorner")).toDouble(std::nan(""));
        const double yll = grid.value(QStringLiteral("yllcorner")).toDouble(std::nan(""));
        const double cell = grid.value(QStringLiteral("cellsize")).toDouble(std::nan(""));
        if (!std::isfinite(xll) || !std::isfinite(yll) || !(cell > 0) || !std::isfinite(cell))
            return Fail(error, QCoreApplication::translate("HybridOverlay", "The structured grid has an invalid georeference (xllcorner, yllcorner, cellsize)."));
        overlay->georeference = std::array<double, 3>{xll, yll, cell};
    }

    // The lines: contiguous strips of columns covering the grid.
    int expectedBegin = 0;
    for (const QJsonValue& value : root.value(QStringLiteral("strips")).toArray()) {
        const QJsonObject object = value.toObject();
        HybridStrip strip;
        strip.beginColumn = object.value(QStringLiteral("begin")).toInt(-1);
        strip.endColumn = object.value(QStringLiteral("end")).toInt(-1);
        strip.method = object.value(QStringLiteral("method")).toString();
        if (strip.beginColumn != expectedBegin || strip.endColumn <= strip.beginColumn ||
            strip.endColumn > overlay->columns ||
            (strip.method != QStringLiteral("MC") && strip.method != QStringLiteral("DG")))
            return Fail(error, QCoreApplication::translate("HybridOverlay", "Subdomain %1 must have a supported method and start at the end of the preceding subdomain.")
                                .arg(overlay->strips.size() + 1));
        expectedBegin = strip.endColumn;
        overlay->strips.push_back(strip);
    }
    if (overlay->strips.isEmpty() || expectedBegin != overlay->columns)
        return Fail(error, QCoreApplication::translate("HybridOverlay", "The subdomains must cover all %1 columns.").arg(overlay->columns));

    const QJsonObject mesh = root.value(QStringLiteral("mesh")).toObject();
    if (mesh.isEmpty()) return overlay;
    if (mesh.value(QStringLiteral("node_registration")).toString() != QStringLiteral("cell_center_y_from_south"))
        return Fail(error, QCoreApplication::translate("HybridOverlay", "The mesh node registration is not supported."));
    const QDir base = QFileInfo(path).absoluteDir();
    const auto resolve = [&base](const QString& name) { return QDir::cleanPath(base.absoluteFilePath(name)); };
    const auto [nodePath, trianglePath, valuesName] = HybridOverlayFormat::TablePaths(mesh);

    std::vector<double> nodes;
    std::vector<double> triangles;
    if (!ReadTable(resolve(nodePath), 2, nodes, tables, error) ||
        !ReadTable(resolve(trianglePath), 3, triangles, tables, error))
        return nullptr;
    const auto nodeCount = static_cast<qsizetype>(nodes.size() / 2);
    const auto triangleCount = static_cast<qsizetype>(triangles.size() / 3);
    if (nodeCount < 3 || triangleCount < 1 || nodeCount > MaximumNodes || triangleCount > MaximumTriangles)
        return Fail(error, QCoreApplication::translate("HybridOverlay", "The unstructured mesh is empty or exceeds the size limit."));

    overlay->nodes.reserve(nodeCount);
    double left = std::numeric_limits<double>::max(), right = std::numeric_limits<double>::lowest();
    double top = std::numeric_limits<double>::max(), bottom = std::numeric_limits<double>::lowest();
    for (qsizetype i = 0; i < nodeCount; ++i) {
        // A node at (i*dx, j*dy) is the centre of column i and of the j-th row from the south.
        const double x = nodes[static_cast<std::size_t>(2 * i)] / dx + 0.5;
        const double y = overlay->rows - 0.5 - nodes[static_cast<std::size_t>(2 * i + 1)] / dy;
        if (x < -1 || x > overlay->columns + 1 || y < -1 || y > overlay->rows + 1)
            return Fail(error, QCoreApplication::translate("HybridOverlay", "Unstructured mesh node %1 lies outside the grid.").arg(i));
        overlay->nodes.append(QPointF(x, y));
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
    }
    overlay->meshBounds = QRectF(QPointF(left, top), QPointF(right, bottom));
    overlay->triangles.reserve(triangleCount);
    for (qsizetype i = 0; i < triangleCount; ++i) {
        std::array<int, 3> triangle{};
        for (int k = 0; k < 3; ++k) {
            const double index = triangles[static_cast<std::size_t>(3 * i + k)];
            if (index < 0 || index >= static_cast<double>(nodeCount) || index != std::floor(index))
                return Fail(error, QCoreApplication::translate("HybridOverlay", "Triangle %1 refers to a missing node.").arg(i));
            triangle[static_cast<std::size_t>(k)] = static_cast<int>(index);
        }
        overlay->triangles.append(triangle);
    }

    if (!valuesName.isEmpty()) {
        const int columns = mesh.value(QStringLiteral("element_value_columns")).toInt(1);
        const int column = mesh.value(QStringLiteral("element_value_column")).toInt(0);
        if (columns < 1 || columns > 16 || column < 0 || column >= columns)
            return Fail(error, QCoreApplication::translate("HybridOverlay", "The element value column is invalid."));
        std::vector<double> table;
        if (!ReadTable(resolve(valuesName), columns, table, tables, error)) return nullptr;
        if (static_cast<qsizetype>(table.size() / static_cast<std::size_t>(columns)) != triangleCount)
            return Fail(error, QCoreApplication::translate("HybridOverlay", "There must be one row of field values per triangle."));
        overlay->elementValues.resize(static_cast<std::size_t>(triangleCount));
        overlay->elementValueMinimum = std::numeric_limits<double>::max();
        overlay->elementValueMaximum = std::numeric_limits<double>::lowest();
        for (qsizetype i = 0; i < triangleCount; ++i) {
            const double value = table[static_cast<std::size_t>(i * columns + column)];
            overlay->elementValues[static_cast<std::size_t>(i)] = value;
            overlay->elementValueMinimum = std::min(overlay->elementValueMinimum, value);
            overlay->elementValueMaximum = std::max(overlay->elementValueMaximum, value);
        }
        overlay->elementValueLabel = mesh.value(QStringLiteral("element_value_label")).toString().left(256);
        const auto datasetId = mesh.value(QStringLiteral("element_value_dataset_id"));
        if (!datasetId.isUndefined()) {
            const QString id = datasetId.toString();
            if (id.isEmpty() || id.size() > 512 || id != id.trimmed() ||
                std::any_of(id.cbegin(), id.cend(), [](QChar c) {
                    return c.unicode() < 32 || c.unicode() == 127;
                }))
                return Fail(error, QCoreApplication::translate("HybridOverlay", "The element value dataset ID is invalid."));
            overlay->elementValueDatasetId = id;
        }
    }
    return overlay;
}

} // namespace

std::shared_ptr<const HybridOverlay> LoadHybridOverlay(const QString& path, QString* error)
{
    if (error) error->clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > HybridOverlayFormat::MaximumDescriptionBytes)
        return Fail(error, QCoreApplication::translate("HybridOverlay", "Cannot read the computational mesh description %1.").arg(path));
    const auto bytes = file.read(HybridOverlayFormat::MaximumDescriptionBytes + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > HybridOverlayFormat::MaximumDescriptionBytes)
        return Fail(error, QCoreApplication::translate("HybridOverlay", "Cannot read the computational mesh description %1.").arg(path));
    // Keep the relative table paths tied to the description's directory.
    // Validate bytes even if a sidecar was replaced without changing its size.
    static thread_local QHash<QString, CachedOverlay> cache;
    const QString key = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    const auto previous = cache.constFind(key);
    if (previous != cache.cend() && previous->descriptionDigest == digest) {
        if (const auto overlay = previous->overlay.lock(); overlay &&
            std::all_of(previous->tables.cbegin(), previous->tables.cend(), [](const OverlayTable& table) {
                QByteArray content;
                return ReadTableBytes(table.path, content, nullptr) &&
                    QCryptographicHash::hash(content, QCryptographicHash::Sha256) == table.digest;
            })) return overlay;
    }
    cache.removeIf([](decltype(cache)::iterator it) { return it.value().overlay.expired(); });
    QList<OverlayTable> tables;
    auto overlay = ParseOverlay(path, bytes, tables, error);
    if (overlay) cache.insert(key, {digest, std::move(tables), overlay});
    return overlay;
}
