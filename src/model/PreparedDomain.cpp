#include "PreparedDomain.h"
#include "RasterSource.h"
#include "CartesianCrsDeclaration.h"
#include "PreparedMeshValidation.h"
#include "DomainPreparationSpec.h"

#include "ScenarioDocument.h"
#include "StrictEsriAsciiGrid.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <istream>
#include <limits>
#include <numbers>
#include <stop_token>
#include <streambuf>

namespace {

constexpr qint64 MaximumManifestBytes = 1024 * 1024;
constexpr qint64 MaximumGridBytes = 128LL * 1024 * 1024;
constexpr int MaximumCells = 1000000;
// Source identity is metadata only: a bounded prepared root may come from a
// much larger original raster. Never use this cap for root/mesh allocation.
constexpr quint64 MaximumSourceCells = RasterSourceLimits{}.maximumSourceCells;

template<class T>
std::optional<T> fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return std::nullopt;
}

bool isHash(const QString& value)
{
    return value.size() == 64 && std::all_of(value.cbegin(), value.cend(), [](QChar c) {
        return (c >= QLatin1Char('0') && c <= QLatin1Char('9')) ||
            (c >= QLatin1Char('a') && c <= QLatin1Char('f'));
    });
}

bool integer(const QJsonValue& value, const int minimum, const int maximum, int& result)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || number < minimum || number > maximum ||
        number != std::floor(number)) return false;
    result = static_cast<int>(number);
    return true;
}

bool number(const QJsonValue& value, double& result)
{
    if (!value.isDouble() || !std::isfinite(value.toDouble())) return false;
    result = value.toDouble();
    return true;
}

bool nearlyEqual(const double left, const double right)
{
    return std::isfinite(left) && std::isfinite(right) &&
        std::abs(left - right) <= 1e-12 * std::max({1.0, std::abs(left), std::abs(right)});
}

bool exactlyKnownFields(const QJsonObject& object, const QSet<QString>& names)
{
    if (object.size() != names.size()) return false;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!names.contains(it.key())) return false;
    return true;
}

bool uniqueJsonKeys(const QByteArray& bytes, const LoadControl& control)
{
    // QJsonDocument has already checked syntax. Retain each object's decoded
    // keys before Qt's object representation can hide a duplicate spelling.
    struct Frame { bool object; QSet<QString> keys; };
    QVector<Frame> stack;
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        if ((i & 4095) == 0 && control.isCancelled()) return false;
        const char c = bytes.at(i);
        if (c == '{' || c == '[') stack.push_back({c == '{', {}});
        else if (c == '}' || c == ']') stack.removeLast();
        else if (c == '"') {
            const qsizetype start = i;
            for (++i; i < bytes.size(); ++i) {
                if (bytes.at(i) == '\\') ++i;
                else if (bytes.at(i) == '"') break;
            }
            qsizetype next = i + 1;
            while (next < bytes.size() && (bytes.at(next) == ' ' || bytes.at(next) == '\n' ||
                bytes.at(next) == '\r' || bytes.at(next) == '\t')) ++next;
            if (next < bytes.size() && bytes.at(next) == ':') {
                const auto decoded = QJsonDocument::fromJson('[' + bytes.mid(start, i - start + 1) + ']').array();
                if (stack.isEmpty() || !stack.last().object || decoded.size() != 1) return false;
                const QString key = decoded.at(0).toString();
                if (stack.last().keys.contains(key)) return false;
                stack.last().keys.insert(key);
            }
        }
    }
    return !control.isCancelled();
}

bool registeredEqual(const double left, const double right, const double step)
{
    const double roundoff = 32.0 * std::numeric_limits<double>::epsilon() *
        std::max({1.0, std::abs(left), std::abs(right)});
    return std::isfinite(left) && std::isfinite(right) &&
        std::abs(left - right) <= std::min(roundoff, step * 1e-7);
}

bool spacingEqual(const double left, const double right)
{
    return left > 0.0 && right > 0.0 && std::isfinite(left) && std::isfinite(right) &&
        std::abs(left - right) <= 32.0 * std::numeric_limits<double>::epsilon() * std::max(left, right);
}

bool representableAxis(const double origin, const double step, const int count)
{
    const double end = origin + count * step;
    const double first = origin + 0.5 * step;
    const double last = end - 0.5 * step;
    const double tolerance = std::max(step * 1e-7, std::numeric_limits<double>::denorm_min());
    return std::isfinite(origin) && std::isfinite(end) && std::isfinite(step) && step > 0.0 &&
        end > origin && first > origin && first < end && last > origin && last < end &&
        origin + step > origin && end - step < end &&
        std::abs((origin + step - origin) - step) <= tolerance &&
        std::abs((end - (end - step)) - step) <= tolerance;
}

double sampleElevation(const PreparedDomain& domain, const QPointF& point)
{
    int rows = domain.rows, columns = domain.columns, depth = 0;
    double x = domain.xllCorner, y = domain.yllCorner, step = domain.cellSize;
    const QVector<double>* values = &domain.elevations;
    for (const auto& level : domain.levels) {
        if (level.depth > depth && point.x() >= level.xllCorner && point.y() >= level.yllCorner &&
            point.x() <= level.xllCorner + level.columns * level.cellSize &&
            point.y() <= level.yllCorner + level.rows * level.cellSize) {
            depth = level.depth; rows = level.rows; columns = level.columns;
            x = level.xllCorner; y = level.yllCorner; step = level.cellSize; values = &level.elevations;
        }
    }
    const double column = std::clamp((point.x() - (x + 0.5 * step)) / step, 0.0, static_cast<double>(columns - 1));
    const double southRow = std::clamp((point.y() - (y + 0.5 * step)) / step, 0.0, static_cast<double>(rows - 1));
    const int c = static_cast<int>(column), r = static_cast<int>(southRow);
    const int c1 = std::min(c + 1, columns - 1), r1 = std::min(r + 1, rows - 1);
    const auto value = [&](int sr, int col) { return values->at((rows - 1 - sr) * columns + col); };
    const double wx = column - c, wy = southRow - r;
    return (value(r, c) * (1.0 - wx) + value(r, c1) * wx) * (1.0 - wy) +
        (value(r1, c) * (1.0 - wx) + value(r1, c1) * wx) * wy;
}

bool adaptiveTargetsSatisfied(const PreparedDomain& domain, const LoadControl& control)
{
    const auto options = domain.adaptation.value("options").toObject();
    const double coast = options.value("coast_band_m").toDouble();
    const double slope = options.value("slope_threshold").toDouble();
    const double target = options.value("target_size").toDouble();
    for (qsizetype index = 0; index < domain.meshTriangles.size(); ++index) {
        if ((index & 4095) == 0 && control.isCancelled()) return false;
        const auto& triangle = domain.meshTriangles.at(index);
        const QPointF points[]{domain.meshNodes.at(triangle.a), domain.meshNodes.at(triangle.b), domain.meshNodes.at(triangle.c)};
        double minX = std::numeric_limits<double>::infinity(), minY = minX, minZ = minX;
        double maxX = -minX, maxY = -minX, maxZ = -minX, longest = 0.0;
        for (int i = 0; i < 3; ++i) {
            const auto& p = points[i];
            const auto& q = points[(i + 1) % 3];
            minX = std::min(minX, p.x()); maxX = std::max(maxX, p.x());
            minY = std::min(minY, p.y()); maxY = std::max(maxY, p.y());
            const double z = sampleElevation(domain, p);
            minZ = std::min(minZ, z); maxZ = std::max(maxZ, z);
            longest = std::max(longest, std::hypot(q.x() - p.x(), q.y() - p.y()));
        }
        const double center = sampleElevation(domain, (points[0] + points[1] + points[2]) / 3.0);
        minZ = std::min(minZ, center); maxZ = std::max(maxZ, center);
        double required = std::numeric_limits<double>::infinity();
        for (const auto& level : domain.levels) {
            if (maxX > level.xllCorner && minX < level.xllCorner + level.columns * level.cellSize &&
                maxY > level.yllCorner && minY < level.yllCorner + level.rows * level.cellSize)
                required = std::min(required, level.cellSize);
        }
        if ((coast > 0.0 && minZ <= coast && maxZ >= -coast) ||
            (slope > 0.0 && (maxZ - minZ) / longest >= slope)) required = std::min(required, target);
        if (!(longest <= required * (1.0 + 1e-10))) return false;
    }
    return !control.isCancelled();
}

QString confinedArtifact(const QDir& directory, const QString& relative)
{
    const QString normalized = QDir::fromNativeSeparators(relative);
    if (normalized.isEmpty() || QDir::isAbsolutePath(normalized) ||
        normalized.contains(QLatin1Char(':')) || normalized.contains(QChar::Null)) return {};
    const auto parts = normalized.split(QLatin1Char('/'));
    QString path = directory.absolutePath();
    for (const QString& part : parts) {
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String("..")) return {};
        path = QDir(path).filePath(part);
        const QFileInfo component(path);
        if (!component.exists() || component.isSymLink()) return {};
    }
    const QFileInfo artifact(path);
    if (!artifact.isFile()) return {};
    const QString canonical = artifact.canonicalFilePath();
    const QString root = QFileInfo(directory.absolutePath()).canonicalFilePath() + QLatin1Char('/');
#ifdef Q_OS_WIN
    constexpr auto caseSensitivity = Qt::CaseInsensitive;
#else
    constexpr auto caseSensitivity = Qt::CaseSensitive;
#endif
    return canonical.startsWith(root, caseSensitivity) ? canonical : QString{};
}

std::optional<QByteArray> readBounded(const QString& path, const qint64 maximum,
    const LoadControl& control, const QString& phase, QString* error)
{
    if (control.isCancelled()) return fail<QByteArray>(error, QStringLiteral("Prepared domain loading cancelled."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > maximum)
        return fail<QByteArray>(error, QStringLiteral("Cannot read bounded prepared-domain file: %1").arg(path));
    QByteArray bytes;
    if (!LoadIo::ReadDocument(file, maximum, bytes, control, phase))
        return fail<QByteArray>(error, control.isCancelled() ? QStringLiteral("Prepared domain loading cancelled.")
            : QStringLiteral("Prepared-domain file read failed: %1").arg(path));
    return bytes;
}

QString hashBytes(const QByteArray& bytes, const LoadControl& control)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (qsizetype offset = 0; offset < bytes.size(); offset += LoadIo::ChunkBytes) {
        if (control.isCancelled()) return {};
        hash.addData(QByteArrayView(bytes.constData() + offset,
            qMin<qsizetype>(LoadIo::ChunkBytes, bytes.size() - offset)));
    }
    return QString::fromLatin1(hash.result().toHex());
}

// Feed the shared strict reader from exactly the bytes whose digest was checked.
// Chunk boundaries bridge callback cancellation into its standard stop token.
class ByteStreamBuffer final : public std::streambuf
{
public:
    ByteStreamBuffer(QByteArray& bytes, const LoadControl& control, std::stop_source& stop)
        : bytes_(bytes), control_(control), stop_(stop) {}

protected:
    int_type underflow() override
    {
        if (control_.isCancelled()) {
            stop_.request_stop();
            return traits_type::eof();
        }
        if (offset_ == bytes_.size()) return traits_type::eof();
        const qsizetype count = qMin<qsizetype>(LoadIo::ChunkBytes, bytes_.size() - offset_);
        char* start = bytes_.data() + offset_;
        offset_ += count;
        setg(start, start, start + count);
        control_.report({QStringLiteral("Parsing prepared grid"), {},
            static_cast<quint64>(offset_), static_cast<quint64>(bytes_.size()), 0, 0});
        return traits_type::to_int_type(*gptr());
    }

private:
    QByteArray& bytes_;
    const LoadControl& control_;
    std::stop_source& stop_;
    qsizetype offset_ = 0;
};

} // namespace

std::optional<PreparedDomain> PreparedDomain::load(const QString& path, QString* error,
    const LoadControl& control)
{
    if (error) error->clear();
    ProjectMountLeaseSet sourceLifetime;
    if (!ProjectMountStore::retainPaths({path}, sourceLifetime, error, control)) return std::nullopt;
    const QFileInfo manifestInfo(path);
    if (!manifestInfo.isFile() || manifestInfo.isSymLink())
        return fail<PreparedDomain>(error, QStringLiteral("Prepared-domain manifest must be an existing regular file."));
    auto bytes = readBounded(manifestInfo.canonicalFilePath(), MaximumManifestBytes, control,
        QStringLiteral("Reading prepared-domain manifest"), error);
    if (!bytes) return std::nullopt;
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(*bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail<PreparedDomain>(error, QStringLiteral("Prepared-domain manifest must be a JSON object: %1").arg(parseError.errorString()));
    PreparedDomain result;
    result.sourceLifetime = std::move(sourceLifetime);
    result.manifest = document.object();
    result.manifestPath = manifestInfo.canonicalFilePath();
    result.manifestSha256 = hashBytes(*bytes, control);
    int schema = 0;
    if (!integer(result.manifest.value("schema_version"), 1, 2, schema) ||
        result.manifest.value("kind").toString() != QLatin1String("nsktsh-prepared-domain") ||
        result.manifest.value("solver_binding").toString() !=
            (schema == 1 ? QLatin1String("asset_only") : QLatin1String("prepared_domain_v2")))
        return fail<PreparedDomain>(error, QStringLiteral("Unsupported prepared-domain manifest schema or kind."));
    result.schemaVersion = schema;
    auto knownRoot = result.manifest;
    knownRoot.remove(QStringLiteral("normalization"));
    if (schema == 2 && (!uniqueJsonKeys(*bytes, control) ||
        !exactlyKnownFields(knownRoot, {"schema_version", "kind", "solver_binding", "source", "grid", "provenance", "hierarchy", "adaptation", "mesh"})))
        return fail<PreparedDomain>(error, QStringLiteral("Prepared V2 manifest has duplicate, missing or unknown fields."));
    if (result.manifest.contains(QStringLiteral("normalization")) &&
        (!uniqueJsonKeys(*bytes, control) || !result.manifest.value(QStringLiteral("normalization")).isObject() ||
         !RasterSource::validateNormalizationRecord(result.manifest.value(QStringLiteral("normalization")).toObject(), error)))
        return fail<PreparedDomain>(error, QStringLiteral("Prepared-domain source normalization is invalid."));
    const auto source = result.manifest.value("source").toObject();
    result.sourcePath = source.value("path").toString();
    result.sourceSha256 = source.value("sha256").toString();
    int sourceRows = 0, sourceColumns = 0;
    if (!QDir::isAbsolutePath(result.sourcePath) || !isHash(result.sourceSha256) ||
        !integer(source.value("rows"), 1, std::numeric_limits<int>::max(), sourceRows) ||
        !integer(source.value("columns"), 1, std::numeric_limits<int>::max(), sourceColumns) ||
        static_cast<quint64>(sourceRows) * static_cast<quint64>(sourceColumns) > MaximumSourceCells)
        return fail<PreparedDomain>(error, QStringLiteral("Prepared-domain source identity is invalid."));
    const auto grid = result.manifest.value("grid").toObject();
    const QSet<QString> gridFields{"path", "sha256", "rows", "columns", "cell_size", "xllcorner", "yllcorner", "first_center_x", "first_center_y", "orientation"};
    if (schema == 2 && (!exactlyKnownFields(source, {"path", "sha256", "rows", "columns"}) ||
        !exactlyKnownFields(grid, gridFields) || grid.value("path").toString() != QLatin1String("grid.asc")))
        return fail<PreparedDomain>(error, QStringLiteral("Prepared V2 source or grid descriptor has missing, unknown or noncanonical fields."));
    double firstCenterX = 0.0, firstCenterY = 0.0;
    result.gridSha256 = grid.value("sha256").toString();
    if (!integer(grid.value("rows"), 1, MaximumCells, result.rows) ||
        !integer(grid.value("columns"), 1, MaximumCells, result.columns) ||
        result.rows > MaximumCells / result.columns || !isHash(result.gridSha256) ||
        !number(grid.value("cell_size"), result.cellSize) || result.cellSize <= 0.0 ||
        !number(grid.value("xllcorner"), result.xllCorner) ||
        !number(grid.value("yllcorner"), result.yllCorner) ||
        !number(grid.value("first_center_x"), firstCenterX) ||
        !number(grid.value("first_center_y"), firstCenterY) ||
        !nearlyEqual(firstCenterX, result.xllCorner + result.cellSize * 0.5) ||
        !nearlyEqual(firstCenterY, result.yllCorner + result.cellSize * 0.5) ||
        grid.value("orientation").toString() != QLatin1String("north_to_south"))
        return fail<PreparedDomain>(error, QStringLiteral("Prepared-domain grid shape, hash, orientation or cell-center registration is invalid."));
    const auto provenance = result.manifest.value("provenance").toObject();
    if (schema == 2 && !exactlyKnownFields(provenance, {"horizontal_crs", "vertical_datum", "horizontal_units", "coordinate_system",
        "vertical_units", "vertical_value_convention", "sampling", "refinement_ratio", "crop_row", "crop_column", "crop_rows", "crop_columns"}))
        return fail<PreparedDomain>(error, QStringLiteral("Prepared V2 provenance has missing or unknown fields."));
    result.horizontalCrs = provenance.value("horizontal_crs").toString().trimmed();
    result.verticalDatum = provenance.value("vertical_datum").toString().trimmed();
    if (!CartesianCrsDeclaration::validate(result.horizontalCrs, error)) return std::nullopt;
    int ratio = 0, cropRow = 0, cropColumn = 0, cropRows = 0, cropColumns = 0;
    if (result.horizontalCrs.isEmpty() || result.verticalDatum.isEmpty() ||
        provenance.value("horizontal_units").toString() != QLatin1String("m") ||
        provenance.value("coordinate_system").toString() != QLatin1String("cartesian") ||
        provenance.value("vertical_units").toString() != QLatin1String("m") ||
        provenance.value("vertical_value_convention").toString() != QLatin1String("positive_up") ||
        provenance.value("sampling").toString() != QLatin1String("nearest_cell_replication") ||
        !integer(provenance.value("refinement_ratio"), 1, 64, ratio) ||
        !integer(provenance.value("crop_row"), 0, sourceRows - 1, cropRow) ||
        !integer(provenance.value("crop_column"), 0, sourceColumns - 1, cropColumn) ||
        !integer(provenance.value("crop_rows"), 1, sourceRows - cropRow, cropRows) ||
        !integer(provenance.value("crop_columns"), 1, sourceColumns - cropColumn, cropColumns) ||
        static_cast<qint64>(cropRows) * ratio != result.rows ||
        static_cast<qint64>(cropColumns) * ratio != result.columns)
        return fail<PreparedDomain>(error, QStringLiteral("Prepared-domain provenance, crop or refinement metadata is invalid."));
    if (result.manifest.contains(QStringLiteral("normalization"))) {
        const auto normalization = result.manifest.value(QStringLiteral("normalization")).toObject();
        const double cell = normalization.value(QStringLiteral("cell_size")).toDouble();
        const double west = normalization.value(QStringLiteral("xll_corner")).toDouble() + cropColumn * cell;
        const double south = normalization.value(QStringLiteral("yll_corner")).toDouble() + (sourceRows - cropRow - cropRows) * cell;
        if (!normalization.value(QStringLiteral("georeferenced")).toBool() ||
            !nearlyEqual(cell / ratio, result.cellSize) ||
            !registeredEqual(west, result.xllCorner, result.cellSize) ||
            !registeredEqual(south, result.yllCorner, result.cellSize))
            return fail<PreparedDomain>(error, QStringLiteral("Prepared geometry disagrees with its source normalization and crop."));
    }
    if (schema == 2 && (!representableAxis(result.xllCorner, result.cellSize, result.columns) ||
        !representableAxis(result.yllCorner, result.cellSize, result.rows) ||
        !registeredEqual(firstCenterX, result.xllCorner + result.cellSize * 0.5, result.cellSize) ||
        !registeredEqual(firstCenterY, result.yllCorner + result.cellSize * 0.5, result.cellSize)))
        return fail<PreparedDomain>(error, QStringLiteral("Prepared root grid registration is not representable at its declared cell spacing."));
    const QDir directory(manifestInfo.canonicalPath());
    result.gridPath = confinedArtifact(directory, grid.value("path").toString());
    if (result.gridPath.isEmpty())
        return fail<PreparedDomain>(error, QStringLiteral("Prepared grid path must name a regular file inside its package."));
    auto gridBytes = readBounded(result.gridPath, MaximumGridBytes, control,
        QStringLiteral("Reading prepared grid"), error);
    if (!gridBytes) return std::nullopt;
    if (hashBytes(*gridBytes, control) != result.gridSha256)
        return fail<PreparedDomain>(error, control.isCancelled() ? QStringLiteral("Prepared domain loading cancelled.")
            : QStringLiteral("Prepared grid SHA-256 mismatch."));
    std::stop_source stop;
    ByteStreamBuffer buffer(*gridBytes, control, stop);
    std::istream stream(&buffer);
    auto parsed = nsktsh::io::ReadStrictEsriAsciiGrid(stream,
        static_cast<std::uintmax_t>(gridBytes->size()),
        {static_cast<std::uintmax_t>(MaximumGridBytes), MaximumCells}, stop.get_token());
    if (control.isCancelled())
        return fail<PreparedDomain>(error, QStringLiteral("Prepared domain loading cancelled."));
    if (!parsed.Succeeded())
        return fail<PreparedDomain>(error, QString::fromStdString(parsed.code + ": " + parsed.message));
    const auto& actual = *parsed.grid;
    if (actual.rows != static_cast<std::uint64_t>(result.rows) ||
        actual.columns != static_cast<std::uint64_t>(result.columns) ||
        !nearlyEqual(actual.cell_size, result.cellSize) ||
        !nearlyEqual(actual.first_cell_center_x, firstCenterX) ||
        !nearlyEqual(actual.first_cell_center_y, firstCenterY))
        return fail<PreparedDomain>(error, QStringLiteral("Prepared grid bytes disagree with manifest shape or registration."));
    if (schema == 2 && (!spacingEqual(actual.cell_size, result.cellSize) ||
        !registeredEqual(actual.first_cell_center_x, firstCenterX, result.cellSize) ||
        !registeredEqual(actual.first_cell_center_y, firstCenterY, result.cellSize)))
        return fail<PreparedDomain>(error, QStringLiteral("Prepared V2 grid bytes disagree with the precise manifest registration."));
    result.elevations = QVector<double>(actual.north_to_south_values.begin(), actual.north_to_south_values.end());
    if (schema == 2) {
        const auto hierarchy = result.manifest.value("hierarchy").toObject();
        if (!exactlyKnownFields(hierarchy, {"model", "levels"}) ||
            hierarchy.value("model").toString() != QLatin1String("aligned_integer_tree_v1") ||
            !hierarchy.value("levels").isArray() || !result.manifest.value("adaptation").isObject())
            return fail<PreparedDomain>(error, QStringLiteral("Prepared hierarchy model, levels or adaptation metadata is invalid."));
        result.adaptation = result.manifest.value("adaptation").toObject();
        if (!exactlyKnownFields(result.adaptation, {"options", "stats"}) ||
            !result.adaptation.value("options").isObject() || !result.adaptation.value("stats").isObject() ||
            !exactlyKnownFields(result.adaptation.value("options").toObject(),
                {"enabled", "max_passes", "max_triangles", "coast_band_m", "slope_threshold", "target_size"}))
            return fail<PreparedDomain>(error, QStringLiteral("Prepared adaptation must contain options and statistics."));
        {
            const auto stats = result.adaptation.value("stats").toObject();
            int passes = 0, marked = 0, split = 0;
            if (!exactlyKnownFields(stats, {"passes", "marked_elements", "split_edges", "target_satisfied"}) ||
                !integer(stats.value("passes"), 0, 64, passes) ||
                !integer(stats.value("marked_elements"), 0, 128000000, marked) ||
                !integer(stats.value("split_edges"), 0, 128000000, split) ||
                !stats.value("target_satisfied").isBool() || !stats.value("target_satisfied").toBool() ||
                passes > result.adaptation.value("options").toObject().value("max_passes").toInt())
                return fail<PreparedDomain>(error, QStringLiteral("Prepared adaptation statistics are invalid."));
        }
        QJsonArray definitions;
        const auto levelValues = hierarchy.value("levels").toArray();
        for (const auto& entry : levelValues) {
            if (!entry.isObject()) return fail<PreparedDomain>(error, QStringLiteral("Prepared hierarchy level must be an object."));
            auto definition = entry.toObject();
            definition.remove("grid");
            definitions.push_back(definition);
        }
        const QJsonObject specification{{"schema_version", 1}, {"levels", definitions},
            {"adaptation", result.adaptation.value("options").toObject()}};
        if (!DomainPreparationSpec::validateDefinition(specification, result.rows, result.columns, error)) return std::nullopt;
        for (qsizetype index = 0; index < levelValues.size(); ++index) {
            if (control.isCancelled()) return fail<PreparedDomain>(error, QStringLiteral("Prepared domain loading cancelled."));
            const auto value = levelValues.at(index).toObject();
            const auto descriptor = value.value("grid").toObject();
            PreparedDomainLevel level;
            level.id = value.value("id").toString();
            level.parentId = value.value("parent").toString();
            level.cropRow = value.value("row").toInt();
            level.cropColumn = value.value("column").toInt();
            level.cropRows = value.value("rows").toInt();
            level.cropColumns = value.value("columns").toInt();
            level.ratio = value.value("ratio").toInt();
            const PreparedDomainLevel* parent = nullptr;
            if (level.parentId != QLatin1String("root")) {
                for (qsizetype parentIndex = 0; parentIndex < result.levels.size(); ++parentIndex) {
                    if (result.levels.at(parentIndex).id == level.parentId) {
                        level.parentIndex = static_cast<int>(parentIndex);
                        parent = &result.levels.at(parentIndex);
                        break;
                    }
                }
                if (!parent) return fail<PreparedDomain>(error, QStringLiteral("Prepared hierarchy parent must precede its child."));
            }
            const int parentRows = parent ? parent->rows : result.rows;
            const int parentColumns = parent ? parent->columns : result.columns;
            const double parentSize = parent ? parent->cellSize : result.cellSize;
            const double parentX = parent ? parent->xllCorner : result.xllCorner;
            const double parentY = parent ? parent->yllCorner : result.yllCorner;
            const auto& parentElevations = parent ? parent->elevations : result.elevations;
            level.rows = level.cropRows * level.ratio;
            level.columns = level.cropColumns * level.ratio;
            level.depth = parent ? parent->depth + 1 : 1;
            level.cellSize = parentSize / level.ratio;
            level.xllCorner = parentX + level.cropColumn * parentSize;
            level.yllCorner = parentY + (parentRows - level.cropRow - level.cropRows) * parentSize;
            level.gridSha256 = descriptor.value("sha256").toString();
            double size = 0.0, x = 0.0, y = 0.0, centerX = 0.0, centerY = 0.0;
            int declaredRows = 0, declaredColumns = 0;
            if (!exactlyKnownFields(descriptor, gridFields) ||
                descriptor.value("path").toString() != QStringLiteral("grid_%1.asc").arg(level.id) ||
                !representableAxis(level.xllCorner, level.cellSize, level.columns) ||
                !representableAxis(level.yllCorner, level.cellSize, level.rows) ||
                !integer(descriptor.value("rows"), 1, MaximumCells, declaredRows) || declaredRows != level.rows ||
                !integer(descriptor.value("columns"), 1, MaximumCells, declaredColumns) || declaredColumns != level.columns ||
                !number(descriptor.value("cell_size"), size) || !spacingEqual(size, level.cellSize) ||
                !number(descriptor.value("xllcorner"), x) || !registeredEqual(x, level.xllCorner, level.cellSize) ||
                !number(descriptor.value("yllcorner"), y) || !registeredEqual(y, level.yllCorner, level.cellSize) ||
                !number(descriptor.value("first_center_x"), centerX) || !registeredEqual(centerX, level.xllCorner + level.cellSize * 0.5, level.cellSize) ||
                !number(descriptor.value("first_center_y"), centerY) || !registeredEqual(centerY, level.yllCorner + level.cellSize * 0.5, level.cellSize) ||
                descriptor.value("orientation").toString() != QLatin1String("north_to_south") || !isHash(level.gridSha256))
                return fail<PreparedDomain>(error, QStringLiteral("Prepared child grid registration disagrees with its parent ROI: %1").arg(level.id));
            level.gridPath = confinedArtifact(directory, descriptor.value("path").toString());
            if (level.gridPath.isEmpty())
                return fail<PreparedDomain>(error, QStringLiteral("Prepared child grid must name a regular file inside its package."));
            auto childBytes = readBounded(level.gridPath, MaximumGridBytes, control, QStringLiteral("Reading child grid"), error);
            if (!childBytes) return std::nullopt;
            if (hashBytes(*childBytes, control) != level.gridSha256)
                return fail<PreparedDomain>(error, QStringLiteral("Prepared child grid SHA-256 mismatch: %1").arg(level.id));
            std::stop_source childStop;
            ByteStreamBuffer childBuffer(*childBytes, control, childStop);
            std::istream childStream(&childBuffer);
            const auto childParsed = nsktsh::io::ReadStrictEsriAsciiGrid(childStream,
                static_cast<std::uintmax_t>(childBytes->size()),
                {static_cast<std::uintmax_t>(MaximumGridBytes), MaximumCells}, childStop.get_token());
            if (!childParsed.Succeeded())
                return fail<PreparedDomain>(error, QString::fromStdString(childParsed.code + ": " + childParsed.message));
            const auto& child = *childParsed.grid;
            if (child.rows != static_cast<std::uint64_t>(level.rows) || child.columns != static_cast<std::uint64_t>(level.columns) ||
                !spacingEqual(child.cell_size, level.cellSize) || !registeredEqual(child.first_cell_center_x, centerX, level.cellSize) ||
                !registeredEqual(child.first_cell_center_y, centerY, level.cellSize))
                return fail<PreparedDomain>(error, QStringLiteral("Prepared child grid bytes disagree with manifest registration: %1").arg(level.id));
            level.elevations = QVector<double>(child.north_to_south_values.begin(), child.north_to_south_values.end());
            for (int row = 0; row < level.rows; ++row) {
                if (control.isCancelled()) return fail<PreparedDomain>(error, QStringLiteral("Prepared domain loading cancelled."));
                for (int column = 0; column < level.columns; ++column) {
                    const double expected = parentElevations.at((level.cropRow + row / level.ratio) * parentColumns +
                        level.cropColumn + column / level.ratio);
                    if (level.elevations.at(row * level.columns + column) != expected)
                        return fail<PreparedDomain>(error, QStringLiteral("Prepared child elevations disagree with declared nearest-cell parent sampling: %1").arg(level.id));
                }
            }
            result.levels.push_back(std::move(level));
        }
    }
    const QJsonValue meshValue = result.manifest.value("mesh");
    if (!meshValue.isNull()) {
        if (!meshValue.isObject())
            return fail<PreparedDomain>(error, QStringLiteral("Prepared mesh must be null or an asset object."));
        const auto mesh = meshValue.toObject();
        if (schema == 2 && (!exactlyKnownFields(mesh,
            {"path", "sha256", "node_count", "triangle_count", "boundary_edge_count", "min_area", "generator"}) ||
            mesh.value("path").toString() != QLatin1String("mesh.msh")))
            return fail<PreparedDomain>(error, QStringLiteral("Prepared V2 mesh descriptor has missing, unknown or noncanonical fields."));
        result.meshPath = confinedArtifact(directory, mesh.value("path").toString());
        if (result.meshPath.isEmpty())
            return fail<PreparedDomain>(error, QStringLiteral("Prepared mesh path must name a regular file inside its package."));
        if (schema == 1) {
            if (!validatePreparedMesh(result.meshPath, mesh, result.rows, result.columns,
                    result.xllCorner, result.yllCorner, result.cellSize, error, control)) return std::nullopt;
            // V1 validation proves every node and triangle is exactly this
            // canonical lattice, so this is the verified asset geometry.
            result.meshNodes.reserve((result.rows + 1) * (result.columns + 1));
            result.meshTriangles.reserve(2 * result.rows * result.columns);
            for (int row = 0; row <= result.rows; ++row) {
                if (control.isCancelled()) return fail<PreparedDomain>(error, QStringLiteral("Prepared domain loading cancelled."));
                for (int column = 0; column <= result.columns; ++column)
                    result.meshNodes.push_back({result.xllCorner + column * result.cellSize,
                        result.yllCorner + row * result.cellSize});
            }
            for (int row = 0; row < result.rows; ++row) {
                for (int column = 0; column < result.columns; ++column) {
                    const int southwest = row * (result.columns + 1) + column;
                    result.meshTriangles.push_back({southwest, southwest + 1, southwest + result.columns + 1});
                    result.meshTriangles.push_back({southwest + 1, southwest + result.columns + 2, southwest + result.columns + 1});
                }
            }
        } else if (!loadPreparedConformingMesh(result.meshPath, mesh, result.rows, result.columns,
            result.xllCorner, result.yllCorner, result.cellSize, result.meshNodes, result.meshTriangles,
            error, control)) return std::nullopt;
    }
    if (schema == 2) {
        const auto options = result.adaptation.value("options").toObject();
        const auto stats = result.adaptation.value("stats").toObject();
        const QString generator = meshValue.toObject().value("generator").toString();
        if (options.value("enabled").toBool()) {
            if (result.meshTriangles.isEmpty() || generator != QLatin1String("conforming_longest_edge_v1") ||
                result.meshTriangles.size() > options.value("max_triangles").toInt() ||
                !adaptiveTargetsSatisfied(result, control))
                return fail<PreparedDomain>(error, control.isCancelled() ? QStringLiteral("Prepared domain loading cancelled.") :
                    QStringLiteral("Prepared mesh does not satisfy its declared adaptive generator, limits or physical targets."));
        } else if (stats.value("passes").toInt() != 0 || stats.value("marked_elements").toInt() != 0 ||
            stats.value("split_edges").toInt() != 0 || (!meshValue.isNull() && generator != QLatin1String("regular_triangles_v1")))
            return fail<PreparedDomain>(error, QStringLiteral("Disabled adaptation requires zero refinement statistics and a regular mesh."));
    }
    if (control.isCancelled()) return fail<PreparedDomain>(error, QStringLiteral("Prepared domain loading cancelled."));
    return result;
}

std::optional<QJsonObject> PreparedDomain::buildRunupConfiguration(
    const RunupScenarioOptions& options, QString* error) const
{
    if (error) error->clear();
    const bool reference = options.solverId == QLatin1String("coastal-fv-reference-cpu");
    const bool structures = options.solverId == QLatin1String("coastal-structures-reference-cpu");
    const bool dg = options.solverId == QLatin1String("prepared-mesh-dg-cpu");
    const bool adaptiveDg = options.solverId == QLatin1String("prepared-adaptive-dg-cpu");
    const bool hierarchy = options.solverId == QLatin1String("prepared-hierarchy-fv-cpu");
    const bool preparedSolver = dg || adaptiveDg || hierarchy;
    if (!reference && !structures && !preparedSolver && options.solverId != QLatin1String("coastal-legacy-fv-cpu"))
        return fail<QJsonObject>(error, QStringLiteral("Select a supported CPU coastal, hierarchy or prepared-mesh solver."));
    if (structures && !options.applicationOwnedOutput)
        return fail<QJsonObject>(error, QStringLiteral("The buildings reference profile requires a compatible solver library and application-owned output; it cannot be run by the CLI engine."));
    if (structures && (options.patchEnabled || !levels.isEmpty() || !meshPath.isEmpty()))
        return fail<QJsonObject>(error, QStringLiteral("The buildings reference profile accepts one static regular grid without a mesh, hierarchy or coastal patch. Keep the current geometry, or prepare a separate compatible domain."));
    if ((!hierarchy && options.hierarchyTimeStepping != QLatin1String("synchronous")) ||
        (hierarchy && options.hierarchyTimeStepping != QLatin1String("synchronous") &&
            options.hierarchyTimeStepping != QLatin1String("local")))
        return fail<QJsonObject>(error, QStringLiteral("Hierarchy time stepping must be synchronous or local; local stepping requires the hierarchy FV profile."));
    const RunupScenarioOptions defaults;
    if (!adaptiveDg && (options.dryDepth != defaults.dryDepth ||
        options.dynamicAdaptation != defaults.dynamicAdaptation ||
        options.adaptationIntervalSteps != defaults.adaptationIntervalSteps ||
        options.maximumRefinementLevels != defaults.maximumRefinementLevels ||
        options.maximumElements != defaults.maximumElements || options.refineThreshold != defaults.refineThreshold ||
        options.coarsenThreshold != defaults.coarsenThreshold || options.refineWetFront != defaults.refineWetFront))
        return fail<QJsonObject>(error, QStringLiteral("Dry-depth and dynamic mesh options require the adaptive DG profile."));
    if (adaptiveDg && (!std::isfinite(options.dryDepth) || options.dryDepth < 1e-12 || options.dryDepth > 1e-2 ||
        options.adaptationIntervalSteps < 1 || options.adaptationIntervalSteps > 100000 ||
        options.maximumRefinementLevels < 0 || options.maximumRefinementLevels > 6 ||
        options.maximumElements < 2 || options.maximumElements > 20000 ||
        !std::isfinite(options.refineThreshold) || options.refineThreshold <= 0.0 || options.refineThreshold > 1e6 ||
        !std::isfinite(options.coarsenThreshold) || options.coarsenThreshold < 0.0 ||
        options.coarsenThreshold >= options.refineThreshold))
        return fail<QJsonObject>(error, QStringLiteral("Adaptive DG requires dry depth 1e-12..1e-2 m, interval 1..100000, levels 0..6, elements 2..20000, and 0 <= coarsen < refine <= 1e6 m."));
    if (adaptiveDg && (!std::isfinite(options.maxCfl) || options.maxCfl <= 0.0 || options.maxCfl > 0.25))
        return fail<QJsonObject>(error, QStringLiteral("Adaptive DG requires CFL in (0, 0.25]."));
    if (preparedSolver && (schemaVersion != 2 || !QDir::isAbsolutePath(manifestPath) || !isHash(manifestSha256)))
        return fail<QJsonObject>(error, QStringLiteral("Prepared hierarchy and DG profiles require a verified version 2 domain."));
    if (preparedSolver && !adaptation.value("stats").toObject().value("target_satisfied").toBool())
        return fail<QJsonObject>(error, QStringLiteral("Prepared adaptation did not satisfy its requested resolution targets."));
    if (!preparedSolver && !levels.isEmpty())
        return fail<QJsonObject>(error, QStringLiteral("A domain with nested levels requires the prepared hierarchy or DG profile."));
    if (preparedSolver && (options.patchEnabled || options.boundaryModel != QLatin1String("reflective")))
        return fail<QJsonObject>(error, QStringLiteral("Prepared hierarchy and DG profiles require reflective boundaries and do not accept the legacy strip patch."));
    if (dg && (meshPath.isEmpty() || meshNodes.isEmpty() || meshTriangles.isEmpty() || meshTriangles.size() > 20000))
        return fail<QJsonObject>(error, QStringLiteral("DG requires a verified conforming mesh with at most 20000 triangles."));
    if (adaptiveDg && (meshPath.isEmpty() || meshNodes.isEmpty() || meshTriangles.isEmpty() ||
        meshTriangles.size() > options.maximumElements))
        return fail<QJsonObject>(error, QStringLiteral("Adaptive DG requires a verified mesh within the configured maximum element count."));
    if (hierarchy) {
        qint64 storedCells = static_cast<qint64>(rows) * columns;
        qint64 activeCells = storedCells;
        for (const auto& level : levels) {
            const qint64 childCells = static_cast<qint64>(level.rows) * level.columns;
            storedCells += childCells;
            activeCells += childCells - static_cast<qint64>(level.cropRows) * level.cropColumns;
        }
        if (storedCells > 300000 || activeCells > 200000)
            return fail<QJsonObject>(error, QStringLiteral("The hierarchy execution profile supports at most 200000 active and 300000 stored cells."));
    }
    if (rows < 3 || columns < 3 || rows > MaximumCells / columns ||
        elevations.size() != static_cast<qsizetype>(rows) * columns ||
        !std::isfinite(cellSize) || cellSize <= 0.0 || !std::isfinite(xllCorner) || !std::isfinite(yllCorner) ||
        horizontalCrs.isEmpty() || verticalDatum.isEmpty() || !QDir::isAbsolutePath(gridPath) || !isHash(gridSha256))
        return fail<QJsonObject>(error, QStringLiteral("A verified grid with at least three rows and columns is required."));
    if (!std::isfinite(options.stillWaterLevel) || !std::isfinite(options.stepSeconds) ||
        options.stepSeconds <= 0.0 || options.steps < 1 ||
        !std::isfinite(options.stepSeconds * options.steps) || !std::isfinite(options.maxCfl) ||
        options.maxCfl <= 0.0 || options.maxCfl > 0.45 ||
        (options.boundaryModel != QLatin1String("reflective") && options.boundaryModel != QLatin1String("absorbing")) ||
        options.sourceLicense.trimmed().isEmpty() || options.sourceVersion.trimmed().isEmpty())
        return fail<QJsonObject>(error, QStringLiteral("Run time, boundary, CFL (0..0.45], license or source version is invalid."));
    if (std::any_of(elevations.cbegin(), elevations.cend(), [](double value) { return !std::isfinite(value); }))
        return fail<QJsonObject>(error, QStringLiteral("Prepared elevations must be finite."));
    if (dg) {
        const double minimumDisplacement = options.waveEnabled ? qMin(0.0, options.waveAmplitude) : 0.0;
        const auto fullyWet = [&](const QVector<double>& values) {
            return std::all_of(values.cbegin(), values.cend(), [&](const double value) {
                return options.stillWaterLevel + minimumDisplacement - value > 1e-6;
            });
        };
        if (!fullyWet(elevations) || std::any_of(levels.cbegin(), levels.cend(), [&](const auto& level) {
            return !fullyWet(level.elevations);
        })) return fail<QJsonObject>(error, QStringLiteral("The DG propagation profile requires a fully wet domain with depth above 0.000001 m, including the initial wave trough."));
    }
    if (options.patchEnabled) {
        if (reference)
            return fail<QJsonObject>(error, QStringLiteral("The reference coastal FV profile does not execute nested patches."));
        if (options.patchRatio < 2 || options.patchRatio > 64 || options.interfaceColumn < 3 ||
            options.interfaceColumn > columns - 3 || (rows - 2) % options.patchRatio != 0 ||
            (rows - 2) / options.patchRatio < 2)
            return fail<QJsonObject>(error, QStringLiteral("Patch requires at least three columns per side and (rows - 2) divisible by ratio, with at least two coarse rows."));
        for (int row = 1; row < rows - 1; ++row) {
            for (int column = 0; column < options.interfaceColumn; ++column) {
                if (options.stillWaterLevel - elevations.at(row * columns + column) < 0.001)
                    return fail<QJsonObject>(error, QStringLiteral("Every active cell left of the patch interface must be offshore with depth at least h_min (0.001 m)."));
            }
        }
    }
    if (options.waveEnabled && (!std::isfinite(options.waveCenterX) || !std::isfinite(options.waveCenterY) ||
        !std::isfinite(options.waveSemiAxisX) || !std::isfinite(options.waveSemiAxisY) ||
        options.waveSemiAxisX <= 0.0 || options.waveSemiAxisY <= 0.0 ||
        options.waveSemiAxisX > 1e7 || options.waveSemiAxisY > 1e7 ||
        !std::isfinite(options.waveAmplitude) || options.waveAmplitude == 0.0 || std::abs(options.waveAmplitude) > 1000.0 ||
        !std::isfinite(options.waveRotationRadians) || std::abs(options.waveRotationRadians) > std::numbers::pi))
        return fail<QJsonObject>(error, QStringLiteral("Wave parameters require finite SI values, nonzero amplitude within +/-1000 m, positive semi-axes <=1e7 m and rotation within +/-pi."));

    QJsonObject configuration = ScenarioDocument::newCoastalConfiguration();
    auto solver = configuration.value("solver").toObject();
    solver.insert("id", options.solverId);
    if (structures) {
        solver.insert("version", "1.0.0");
        solver.insert("options", QJsonObject{});
        auto bathymetry = configuration.value("bathymetry").toObject();
        bathymetry.insert("minimum_calculation_depth", 0.0);
        configuration.insert("bathymetry", bathymetry);
    } else if (preparedSolver) {
        solver.insert("version", "1");
        QJsonObject solverOptions{{"still_water_level", QString::number(options.stillWaterLevel, 'g', 17)}};
        if (hierarchy) solverOptions.insert("time_stepping", options.hierarchyTimeStepping);
        if (adaptiveDg) {
            solverOptions.insert("dry_depth", QString::number(options.dryDepth, 'g', 17));
            solverOptions.insert("adaptation", options.dynamicAdaptation ? "dynamic" : "disabled");
            solverOptions.insert("adapt_interval_steps", QString::number(options.adaptationIntervalSteps));
            solverOptions.insert("adapt_max_levels", QString::number(options.maximumRefinementLevels));
            solverOptions.insert("adapt_max_elements", QString::number(options.maximumElements));
            solverOptions.insert("adapt_refine_threshold", QString::number(options.refineThreshold, 'g', 17));
            solverOptions.insert("adapt_coarsen_threshold", QString::number(options.coarsenThreshold, 'g', 17));
            solverOptions.insert("adapt_wet_front", options.refineWetFront ? "true" : "false");
        }
        solver.insert("options", solverOptions);
        configuration.insert("product_scope", adaptiveDg ? "onshore_inundation" : "propagation_only");
    } else if (reference) {
        solver.insert("options", QJsonObject{{"gravity_m_per_s2", "9.81"},
            {"cfl_step_policy", "fixed_reject_v1"}, {"flux_admissibility_policy", "draining_time_v1"},
            {"numerical_flux_policy", "hll_v1"}, {"spatial_discretization", "hr_hll_first_order"},
            {"stage_state_policy", "positivity_only_v1"}, {"time_integrator", "ssp_rk2"},
            {"topographic_source_policy", "hydrostatic_face_v1"},
            {"velocity_desingularization_depth_m", "0.001"}, {"wave_speed_policy", "characteristic_v1"}});
    }
    configuration.insert("solver", solver);
    configuration.insert("time", QJsonObject{{"step_seconds", options.stepSeconds},
        {"steps", options.steps}, {"horizon_seconds", options.stepSeconds * options.steps}});
    auto domain = configuration.value("domain").toObject();
    domain.insert("boundary_model", options.boundaryModel);
    domain.insert("intermediate_boundary_model", options.boundaryModel);
    if (structures) {
        domain.insert("friction_model", "none");
        domain.insert("structures_model", "none"); // Typed building geometry is supplied by the UI through ABI v3.
    }
    if (preparedSolver) {
        domain.insert("shoreline_model", dg ? "fixed" : "moving_hydrostatic_reconstruction");
        domain.insert("wet_dry_model", dg ? "none" : adaptiveDg ? "positivity_preserving_p1_v1" : "hydrostatic_reconstruction");
    }
    configuration.insert("domain", domain);
    configuration.insert("grid", QJsonObject{{"columns", columns}, {"rows", rows}, {"generation_model", "input"},
        {"x", QJsonObject{{"spacing_model", "constant"}, {"step", cellSize}}},
        {"y", QJsonObject{{"spacing_model", "constant"}, {"step", cellSize}}},
        {"registration", QJsonObject{{"model", "axis_aligned_cell_center_v1"},
            {"first_cell_center_x", xllCorner + 0.5 * cellSize}, {"first_cell_center_y", yllCorner + 0.5 * cellSize}}}});
    const QJsonObject asset{{"role", preparedSolver ? "bathymetry" : "topobathymetry"}, {"path", gridPath}, {"sha256", gridSha256}};
    const QJsonObject coastalAsset{{"role", "topobathymetry"}, {"path", gridPath}, {"sha256", gridSha256}};
    QJsonArray inputs{asset};
    if (preparedSolver) {
        inputs.push_back(QJsonObject{{"role", "prepared_domain"}, {"path", manifestPath}, {"sha256", manifestSha256}});
        for (const auto& level : levels) {
            inputs.push_back(QJsonObject{{"role", QStringLiteral("prepared_grid_%1").arg(level.id)},
                {"path", level.gridPath}, {"sha256", level.gridSha256}});
        }
        if (!meshPath.isEmpty())
            inputs.push_back(QJsonObject{{"role", "prepared_mesh"}, {"path", meshPath},
                {"sha256", manifest.value("mesh").toObject().value("sha256")}});
        auto bathymetry = configuration.value("bathymetry").toObject();
        bathymetry.insert("asset_role", "bathymetry");
        bathymetry.insert("minimum_calculation_depth", 0.0);
        configuration.insert("bathymetry", bathymetry);
        auto resources = configuration.value("resources").toObject();
        resources.insert("decomposition", "none");
        configuration.insert("resources", resources);
    }
    if (adaptiveDg) inputs.push_back(coastalAsset);
    configuration.insert("inputs", inputs);
    auto coastal = configuration.value("coastal_data").toObject();
    coastal.insert("horizontal_crs", horizontalCrs);
    coastal.insert("vertical_datum", verticalDatum);
    coastal.insert("still_water_level", options.stillWaterLevel);
    if (adaptiveDg) {
        // Onshore scope describes the admitted shoreline threshold explicitly.
        // This is metadata for the P1 kernel, not a numerical depth floor.
        coastal.insert("wet_min", options.dryDepth);
        coastal.insert("h_min", options.dryDepth);
    }
    const auto normalization = manifest.value(QStringLiteral("normalization")).toObject();
    const QString sourceConvention = normalization.value(QStringLiteral("source_convention")).toString() == QLatin1String("positive_down")
        ? QStringLiteral("depth_positive_down") : QStringLiteral("elevation_positive_up");
    const QJsonObject source{{"id", "prepared-domain-source"}, {"role", "seamless_topobathymetry"},
        {"version", options.sourceVersion}, {"license", options.sourceLicense},
        {"uri", QUrl::fromLocalFile(sourcePath).toString(QUrl::FullyEncoded)},
        {"horizontal_crs", horizontalCrs}, {"axis_order", "easting,northing"},
        {"vertical_datum", verticalDatum}, {"vertical_units", "m"},
        {"vertical_value_convention", sourceConvention}};
    auto pipelineRecord = manifest.value(QStringLiteral("provenance")).toObject();
    if (!normalization.isEmpty()) pipelineRecord.insert(QStringLiteral("source_normalization"), normalization);
    const QByteArray pipeline = QJsonDocument(pipelineRecord).toJson(QJsonDocument::Compact);
    auto raster = coastal.value("topobathymetry").toObject();
    raster.insert("asset", adaptiveDg ? coastalAsset : asset);
    raster.insert("resolution_x", cellSize);
    raster.insert("resolution_y", cellSize);
    raster.insert("provenance", QJsonObject{{"sources", QJsonArray{source}},
        {"resampling_pipeline", QString::fromUtf8(pipeline)},
        {"resampling_pipeline_sha256", QString::fromLatin1(QCryptographicHash::hash(pipeline, QCryptographicHash::Sha256).toHex())}});
    coastal.insert("topobathymetry", raster);
    if (options.waveEnabled) {
        coastal.insert("water_level_assumption", "instantaneous_surface_displacement_v1");
        configuration.insert("sources", QJsonArray{QJsonObject{{"id", "initial-wave"},
            {"model", "raised_cosine_ellipse_v1"},
            {"parameters", QJsonObject{{"center_x_m", options.waveCenterX}, {"center_y_m", options.waveCenterY},
                {"semi_axis_x_m", options.waveSemiAxisX}, {"semi_axis_y_m", options.waveSemiAxisY},
                {"amplitude_m", options.waveAmplitude}, {"rotation_radians", options.waveRotationRadians}}}}});
    }
    configuration.insert("coastal_data", coastal);
    if (preparedSolver && !adaptiveDg) configuration.remove("coastal_data");
    if (options.patchEnabled) {
        configuration.insert("coastal_patch", QJsonObject{{"schema_version", 1}, {"model", "vertical_coastal_patch_v1"},
            {"interface_column", options.interfaceColumn}, {"refinement_ratio", options.patchRatio},
            {"local_time_ratio", options.patchRatio}, {"spatial_mapping", "conservative_overlap_v1"},
            {"temporal_interpolation", "linear_coarse_endpoint_v1"}, {"reflux_model", "per_face_scheme_flux_register_v1"}});
        auto resources = configuration.value("resources").toObject();
        resources.insert("subgrids", 2);
        resources.insert("decomposition", "coastal_vertical_patch_v1");
        configuration.insert("resources", resources);
    }
    auto output = configuration.value("output").toObject();
    if (structures) {
        output.insert("save_velocities", false);
        output.insert("save_bathymetry", false);
    }
    output.insert("directory", QDir(QFileInfo(manifestPath).absolutePath()).filePath(
        dg ? QStringLiteral("dg-output") : adaptiveDg ? QStringLiteral("adaptive-dg-output") :
        hierarchy ? QStringLiteral("hierarchy-output") : QStringLiteral("runup-output")));
    output.insert("run_id", dg ? "prepared-dg" : adaptiveDg ? "prepared-adaptive-dg" : hierarchy ? "prepared-hierarchy" : "prepared-runup");
    qint64 sampleIntervals = 100;
    if (reference) {
        // Match CoastalOutputAccumulator's V1 admission bound, including the
        // initial and terminal observations. This changes output cadence only.
        constexpr qint64 maximumShorelineFaceRecords = 16LL * 1024 * 1024;
        const qint64 internalFaces = static_cast<qint64>(rows) * (columns - 1) +
            static_cast<qint64>(rows - 1) * columns;
        const qint64 maximumSamples = qMin(qint64{101}, maximumShorelineFaceRecords / internalFaces);
        if (maximumSamples < 2)
            return fail<QJsonObject>(error, QStringLiteral("Grid exceeds the reference profile's shoreline output budget."));
        sampleIntervals = maximumSamples - 1;
    }
    output.insert("snapshot_interval_steps", qMax(1, static_cast<int>(
        (static_cast<qint64>(options.steps) + sampleIntervals - 1) / sampleIntervals)));
    output.insert("checkpoint_interval_seconds", 0.0);
    if (options.applicationOwnedOutput) output.remove("run_package_storage");
    else output.insert("run_package_storage", QJsonObject{{"schema_version", 1},
        {"maximum_total_bytes", 34359738368.0}, {"minimum_free_bytes_after_write", 67108864},
        {"reservation_mode", "physical_preallocation_v1"}});
    configuration.insert("output", output);
    auto safety = configuration.value("safety").toObject();
    safety.insert("max_cfl", options.maxCfl);
    configuration.insert("safety", safety);
    configuration.insert("metadata", QJsonObject{{"prepared_domain_manifest", manifestPath},
        {"prepared_domain_manifest_sha256", manifestSha256}, {"source_sha256", sourceSha256},
        {"mesh_asset", meshPath}, {"mesh_usage", "exported asset; structured FV grid is used for this run"}});
    if (preparedSolver) {
        configuration.insert("metadata", QJsonObject{{"prepared_domain_manifest_sha256", manifestSha256},
            {"source_sha256", sourceSha256}, {"prepared_level_count", QString::number(levels.size() + 1)},
            {"mesh_sha256", manifest.value("mesh").toObject().value("sha256").toString()},
            {"mesh_usage", dg ? "native DG P2 mesh; root raster is a sampled visualization" :
                adaptiveDg ? "native wet-dry DG P1 mesh; dynamic adaptation is recorded in mesh epochs" :
                "conservative active-leaf FV hierarchy; mesh is a geometry artifact"}});
    }
    const QString structureError = ScenarioDocument::validateStructure(configuration);
    if (!structureError.isEmpty()) return fail<QJsonObject>(error, structureError);
    return configuration;
}
