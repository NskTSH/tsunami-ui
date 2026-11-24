#include "LocalDomainPreparation.h"
#include "LocalPreparedMesh.h"
#include "DomainPreparationSpec.h"
#include "PreparedDomain.h"
#include "CartesianCrsDeclaration.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {
constexpr int MaximumCells = 1000000;
void require(bool value, const QString& error)
{ if (!value) throw std::runtime_error(error.toUtf8().constData()); }
void check(const LoadControl& control)
{ require(!control.isCancelled(), QStringLiteral("Domain preparation cancelled.")); }

bool safePath(const QString& path, bool output)
{
    const QString absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (path.isEmpty() || (output && absolute.startsWith("W:/", Qt::CaseInsensitive))) return false;
    for (const auto& part : absolute.split('/', Qt::SkipEmptyParts)) {
        const QString name = part.toLower();
        if (name == "secrets" || name == ".env" || name.startsWith(".env.") ||
            name.endsWith(".key") || name.endsWith(".pem") || name.endsWith(".pfx")) return false;
    }
    QString current = absolute;
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo entry(current);
        if (entry.isSymLink() || entry.isJunction()) return false;
        const QString parent = entry.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}

void reserveSpace(const QString& file, qint64 next)
{
    QStorageInfo volume(QFileInfo(file).absolutePath());
    volume.refresh();
    require(volume.isValid() && volume.isReady() && volume.bytesAvailable() >= next + 64LL * 1024 * 1024,
        QStringLiteral("Domain preparation requires free space for its data and a 64 MiB reserve."));
}

QString hash(const QByteArray& bytes, const LoadControl& control)
{
    QCryptographicHash digest(QCryptographicHash::Sha256);
    for (qsizetype offset = 0; offset < bytes.size(); offset += LoadIo::ChunkBytes) {
        check(control);
        digest.addData(QByteArrayView(bytes.constData() + offset, qMin<qsizetype>(LoadIo::ChunkBytes, bytes.size() - offset)));
    }
    return QString::fromLatin1(digest.result().toHex());
}

double outputNoData(const RasterSourceMetadata& source, const QVector<double>& values,
    const LoadControl& control)
{
    const double preferred = source.hasNoData ? source.noDataValue : -9999.0;
    require(std::isfinite(preferred), QStringLiteral("The source NODATA value must be finite."));
    bool collision = false;
    double minimum = std::numeric_limits<double>::infinity();
    double maximum = -std::numeric_limits<double>::infinity();
    for (qsizetype index = 0; index < values.size(); ++index) {
        if (index % LoadIo::ChunkBytes == 0) check(control);
        const double value = values.at(index);
        collision = collision || value == preferred;
        if (value < minimum) minimum = value;
        if (value > maximum) maximum = value;
    }
    if (!collision) return preferred;
    require(!source.hasNoData, QStringLiteral("The normalized source NODATA value collides with a valid selected cell."));
    // ASC requires a finite sentinel even for a fully valid source. A value
    // outside the selected range preserves every elevation exactly.
    const double below = std::nextafter(minimum, -std::numeric_limits<double>::infinity());
    if (std::isfinite(below)) return below;
    const double above = std::nextafter(maximum, std::numeric_limits<double>::infinity());
    if (std::isfinite(above)) return above;
    // Both finite extrema are present. The prepared-root budget bounds this
    // lookup, and n+1 distinct integer candidates guarantee an unused value.
    std::unordered_set<double> used;
    used.reserve(static_cast<std::size_t>(values.size()));
    for (qsizetype index = 0; index < values.size(); ++index) {
        if (index % LoadIo::ChunkBytes == 0) check(control);
        used.insert(values.at(index));
    }
    for (qsizetype index = 0; index <= values.size(); ++index) {
        if (index % LoadIo::ChunkBytes == 0) check(control);
        const double candidate = static_cast<double>(index);
        if (!used.contains(candidate)) return candidate;
    }
    throw std::runtime_error("Cannot choose a finite unused NODATA value.");
}

QByteArray number(double value) { return QByteArray::number(value, 'g', 17); }
QString saveBytes(const QString& path, const QByteArray& bytes, const LoadControl& control)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    require(file.open(QIODevice::WriteOnly), QStringLiteral("Cannot create prepared data file."));
    for (qsizetype offset = 0; offset < bytes.size(); offset += LoadIo::ChunkBytes) {
        check(control);
        const qint64 count = qMin<qsizetype>(LoadIo::ChunkBytes, bytes.size() - offset);
        reserveSpace(path, count);
        require(file.write(bytes.constData() + offset, count) == count, QStringLiteral("Cannot write prepared data."));
        control.report({QStringLiteral("Writing prepared data"), path, static_cast<quint64>(offset + count), static_cast<quint64>(bytes.size()), 0, 0});
    }
    check(control);
    require(file.commit(), QStringLiteral("Cannot finalize prepared data."));
    return hash(bytes, control);
}

QJsonObject gridFile(const QString& directory, const QString& filename,
    int rows, int columns, double x, double y, double cell, double nodata,
    const QVector<double>& values, const LoadControl& control)
{
    QByteArray bytes = "ncols " + QByteArray::number(columns) + "\nnrows " + QByteArray::number(rows) +
        "\nxllcorner " + number(x) + "\nyllcorner " + number(y) + "\ncellsize " + number(cell) + "\nNODATA_value " + number(nodata) + '\n';
    for (int row = 0; row < rows; ++row) {
        check(control);
        for (int column = 0; column < columns; ++column) {
            bytes += number(values.at(row * columns + column));
            bytes += column + 1 == columns ? '\n' : ' ';
        }
    }
    const QString sha = saveBytes(QDir(directory).filePath(filename), bytes, control);
    return {{"path", filename}, {"sha256", sha}, {"rows", rows}, {"columns", columns},
        {"xllcorner", x}, {"yllcorner", y}, {"cell_size", cell},
        {"first_center_x", x + cell * 0.5}, {"first_center_y", y + cell * 0.5}, {"orientation", "north_to_south"}};
}

bool publish(const QString& staging, const QString& destination)
{
#ifdef Q_OS_WIN
    const auto from = QDir::toNativeSeparators(staging), to = QDir::toNativeSeparators(destination);
    return MoveFileW(reinterpret_cast<LPCWSTR>(from.utf16()), reinterpret_cast<LPCWSTR>(to.utf16())) != 0;
#elif defined(Q_OS_LINUX) && defined(SYS_renameat2)
    const auto from = QFile::encodeName(staging), to = QFile::encodeName(destination);
    return syscall(SYS_renameat2, AT_FDCWD, from.constData(), AT_FDCWD, to.constData(), 1U) == 0;
#else
    Q_UNUSED(staging)
    Q_UNUSED(destination)
    return false; // No replacement-prone fallback on an unverified platform.
#endif
}
}

bool LocalDomainPreparation::validatePaths(const QString& inputPath, const QString& outputDirectory,
    QString* error)
{
    if (error) error->clear();
    if (safePath(inputPath, false) && safePath(outputDirectory, true)) return true;
    if (error) *error = QStringLiteral("Preparation paths are unavailable or not permitted.");
    return false;
}

bool LocalDomainPreparation::prepare(const LocalDomainPreparationOptions& options,
    QString* manifestPath, QString* error, const LoadControl& control)
try
{
    if (error) error->clear();
    check(control);
    QString pathError;
    const bool permitted = validatePaths(options.inputPath, options.outputDirectory, &pathError);
    require(permitted, pathError);
    const QFileInfo destination(options.outputDirectory);
    require(!destination.exists() && !destination.isSymLink() && destination.dir().exists(),
        QStringLiteral("Choose a new output folder inside an existing parent."));
    require(!options.horizontalCrs.trimmed().isEmpty() && !options.verticalDatum.trimmed().isEmpty() &&
        options.horizontalCrs.size() <= 1024 && options.verticalDatum.size() <= 1024,
        QStringLiteral("Declare the existing Cartesian CRS and vertical datum."));
    for (const auto& text : {options.horizontalCrs, options.verticalDatum})
        for (const auto character : text)
            require(character.unicode() >= 32 && character.unicode() != 127,
                QStringLiteral("CRS and datum declarations cannot contain control characters."));
    QString crsError;
    const bool cartesianDeclaration = CartesianCrsDeclaration::validate(options.horizontalCrs, &crsError);
    require(cartesianDeclaration, crsError);
    require(options.refinementRatio >= 1 && options.refinementRatio <= 64, QStringLiteral("Refinement ratio must be 1..64."));
    const QString parentIdentity = destination.dir().canonicalPath();
    RasterSourceMetadata source;
    QString sourceError;
    const bool loaded = RasterSource::inspect(options.inputPath, source, &sourceError,
        options.rasterImport, control);
    require(loaded, sourceError);
    check(control);
    require(source.georeferenced,
        QStringLiteral("Domain preparation requires raster registration. Set the lower-left corner and cell size for index-only Z/HDF5 data."));
    const int sourceRows = source.rows, sourceColumns = source.columns;
    const int top = options.cropEnabled ? options.cropRow : 0, left = options.cropEnabled ? options.cropColumn : 0;
    const int selectedRows = options.cropEnabled ? options.cropRows : sourceRows;
    const int selectedColumns = options.cropEnabled ? options.cropColumns : sourceColumns;
    require(top >= 0 && left >= 0 && selectedRows > 0 && selectedColumns > 0 &&
        top < sourceRows && left < sourceColumns && selectedRows <= sourceRows - top && selectedColumns <= sourceColumns - left,
        QStringLiteral("Crop must be a nonempty source-cell rectangle."));
    const int ratio = options.refinementRatio;
    const qint64 rows = static_cast<qint64>(selectedRows) * ratio, columns = static_cast<qint64>(selectedColumns) * ratio;
    require(rows <= MaximumCells && columns <= MaximumCells && rows * columns <= MaximumCells,
        QStringLiteral("Prepared root exceeds the one-million-cell budget."));
    NormalizedRasterWindow window;
    const bool selected = RasterSource::readWindow(options.inputPath, source, top, left,
        selectedRows, selectedColumns, window, &sourceError, control);
    require(selected, sourceError);
    // Invalid cells outside the selected crop do not affect the prepared
    // domain. Every selected cell must be physical terrain before staging.
    for (int row = 0; row < selectedRows; ++row) {
        check(control);
        for (int column = 0; column < selectedColumns; ++column) {
            const auto index = static_cast<std::size_t>(row) * static_cast<std::size_t>(selectedColumns) + column;
            require(window.valid.at(index) != 0 && std::isfinite(window.elevations.at(index)),
                QStringLiteral("Selected source cell at row %1, column %2 is NODATA or invalid. Choose a crop containing only valid terrain cells.")
                    .arg(top + row + 1).arg(left + column + 1));
        }
    }
    PreparedDomain geometry;
    geometry.rows = static_cast<int>(rows); geometry.columns = static_cast<int>(columns);
    geometry.cellSize = source.cellSize / ratio;
    geometry.xllCorner = window.xllCorner();
    geometry.yllCorner = window.yllCorner();
    geometry.elevations.reserve(static_cast<qsizetype>(rows * columns));
    for (int row = 0; row < geometry.rows; ++row) {
        check(control);
        for (int column = 0; column < geometry.columns; ++column)
            geometry.elevations.push_back(window.elevations[static_cast<std::size_t>(
                row / ratio) * static_cast<std::size_t>(selectedColumns) + column / ratio]);
    }
    const double nodata = outputNoData(source, geometry.elevations, control);
    const bool schemaTwo = !options.definition.isEmpty();
    QJsonObject definition = options.definition;
    QJsonObject adaptation{{"enabled", false}, {"max_passes", 12}, {"max_triangles", 200000},
        {"coast_band_m", 0.0}, {"slope_threshold", 0.0}, {"target_size", 0.0}};
    if (schemaTwo) {
        QString definitionError;
        const bool valid = DomainPreparationSpec::validateDefinition(definition, geometry.rows, geometry.columns, &definitionError);
        require(valid, definitionError);
        const auto requested = definition.value("adaptation").toObject();
        for (auto entry = requested.constBegin(); entry != requested.constEnd(); ++entry) adaptation.insert(entry.key(), entry.value());
    }
    require(!adaptation.value("enabled").toBool() || options.mesh, QStringLiteral("Mesh adaptation requires mesh output."));
    QJsonArray levels;
    for (const auto& entry : definition.value("levels").toArray()) {
        check(control);
        const auto requested = entry.toObject();
        const QString parent = requested.value("parent").toString();
        const PreparedDomainLevel* ancestor = nullptr;
        for (const auto& level : geometry.levels) if (level.id == parent) ancestor = &level;
        const int parentRows = ancestor ? ancestor->rows : geometry.rows;
        const int parentColumns = ancestor ? ancestor->columns : geometry.columns;
        const double parentCell = ancestor ? ancestor->cellSize : geometry.cellSize;
        const auto& parentValues = ancestor ? ancestor->elevations : geometry.elevations;
        PreparedDomainLevel child;
        child.id = requested.value("id").toString(); child.parentId = parent;
        child.cropRow = requested.value("row").toInt(); child.cropColumn = requested.value("column").toInt();
        child.cropRows = requested.value("rows").toInt(); child.cropColumns = requested.value("columns").toInt();
        child.ratio = requested.value("ratio").toInt(); child.rows = child.cropRows * child.ratio; child.columns = child.cropColumns * child.ratio;
        child.depth = ancestor ? ancestor->depth + 1 : 1;
        child.xllCorner = (ancestor ? ancestor->xllCorner : geometry.xllCorner) + child.cropColumn * parentCell;
        child.yllCorner = (ancestor ? ancestor->yllCorner : geometry.yllCorner) + (parentRows - child.cropRow - child.cropRows) * parentCell;
        child.cellSize = parentCell / child.ratio;
        child.elevations.reserve(static_cast<qsizetype>(child.rows) * child.columns);
        for (int row = 0; row < child.rows; ++row) {
            check(control);
            for (int column = 0; column < child.columns; ++column)
                child.elevations.push_back(parentValues.at((child.cropRow + row / child.ratio) * parentColumns +
                    child.cropColumn + column / child.ratio));
        }
        geometry.levels.push_back(std::move(child));
    }
    reserveSpace(destination.absoluteFilePath(), 64 * 1024);
    QTemporaryDir staging(destination.dir().filePath(QStringLiteral(".nsktsh-domain-XXXXXX")));
    require(staging.isValid(), QStringLiteral("Cannot reserve private preparation staging."));
    const auto rootGrid = gridFile(staging.path(), "grid.asc", geometry.rows, geometry.columns,
        geometry.xllCorner, geometry.yllCorner, geometry.cellSize, nodata, geometry.elevations, control);
    for (qsizetype index = 0; index < geometry.levels.size(); ++index) {
        const auto& level = geometry.levels.at(index);
        auto record = definition.value("levels").toArray().at(index).toObject();
        record.insert("grid", gridFile(staging.path(), QStringLiteral("grid_%1.asc").arg(level.id), level.rows, level.columns,
            level.xllCorner, level.yllCorner, level.cellSize, nodata, level.elevations, control));
        levels.append(record);
    }
    QJsonValue mesh(QJsonValue::Null);
    QJsonObject stats{{"passes", 0}, {"marked_elements", 0}, {"split_edges", 0}, {"target_satisfied", true}};
    if (options.mesh) {
        auto built = buildLocalPreparedMesh(geometry, adaptation, schemaTwo, error, control);
        require(built.has_value(), error ? *error : QStringLiteral("Mesh preparation failed."));
        saveBytes(staging.filePath("mesh.msh"), built->bytes, control);
        mesh = built->descriptor; stats = built->statistics;
    }
    QJsonObject manifest{{"schema_version", schemaTwo ? 2 : 1}, {"kind", "nsktsh-prepared-domain"},
        {"solver_binding", schemaTwo ? "prepared_domain_v2" : "asset_only"},
        {"source", QJsonObject{{"path", QFileInfo(options.inputPath).absoluteFilePath()}, {"sha256", source.sourceSha256}, {"rows", sourceRows}, {"columns", sourceColumns}}},
        {"normalization", source.normalizationRecord()},
        {"grid", rootGrid}, {"mesh", mesh}, {"provenance", QJsonObject{
            {"horizontal_crs", options.horizontalCrs}, {"vertical_datum", options.verticalDatum},
            {"horizontal_units", "m"}, {"coordinate_system", "cartesian"}, {"vertical_units", "m"},
            {"vertical_value_convention", "positive_up"}, {"sampling", "nearest_cell_replication"},
            {"refinement_ratio", ratio}, {"crop_row", top}, {"crop_column", left}, {"crop_rows", selectedRows}, {"crop_columns", selectedColumns}}}};
    if (schemaTwo) {
        manifest.insert("hierarchy", QJsonObject{{"model", "aligned_integer_tree_v1"}, {"levels", levels}});
        manifest.insert("adaptation", QJsonObject{{"options", adaptation}, {"stats", stats}});
    }
    const QString prepared = staging.filePath("prepared-domain.json");
    saveBytes(prepared, QJsonDocument(manifest).toJson(QJsonDocument::Compact), control);
    QString admission;
    const auto admitted = PreparedDomain::load(prepared, &admission, control);
    require(admitted.has_value(), QStringLiteral("Prepared data failed validation: %1").arg(admission));
    check(control);
    require(safePath(destination.absoluteFilePath(), true) && !QFileInfo::exists(destination.absoluteFilePath()) &&
        destination.dir().canonicalPath() == parentIdentity && publish(staging.path(), destination.absoluteFilePath()),
        QStringLiteral("Cannot publish the new prepared domain without replacing existing data."));
    staging.setAutoRemove(false);
    if (manifestPath) *manifestPath = destination.absoluteFilePath() + QStringLiteral("/prepared-domain.json");
    return true;
}
catch (const std::exception& exception)
{ if (error) *error = QString::fromUtf8(exception.what()); return false; }
