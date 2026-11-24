#pragma once

#include "LoadControl.h"
#include <QJsonObject>
#include <QString>
#include <cstdint>
#include <vector>

// Source interpretation belongs to the project/UI, never to a solver plugin.
// Auto keeps legacy ASC elevations and Z/HDF5 bathymetry depths unchanged in
// physical meaning. Registration is required before preparing index-only data.
struct RasterImportOptions
{
    QString verticalConvention = QStringLiteral("auto");
    bool registrationEnabled = false;
    double xllCorner = 0, yllCorner = 0, cellSize = 1;
    bool noDataEnabled = false;
    double noDataValue = -9999;

    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject&, RasterImportOptions&, QString* error = nullptr);
    bool operator==(const RasterImportOptions&) const = default;
};

struct RasterReadLimits
{
    quint64 maximumFileBytes = 512ULL * 1024 * 1024;
    quint64 maximumCells = 64ULL * 1024 * 1024;
};

struct NormalizedRaster
{
    int rows = 0, columns = 0;
    std::vector<double> elevations; // Cartesian metres, positive upward, north first.
    std::vector<std::uint8_t> valid; // Explicit mask, independent of registration.
    bool georeferenced = false;
    double xllCorner = 0, yllCorner = 0, cellSize = 0;
    bool hasNoData = false;
    double noDataValue = -9999; // In positive-up representation, if hasNoData.
    QString format; // asc / z / hdf5
    QString sourceConvention; // resolved positive_up / positive_down
    QString sourceSha256; // Original bytes; never the normalized field's digest.
    RasterImportOptions importOptions;

    QJsonObject normalizationRecord() const;
};

// Encoded source size and logical extent are independent of selected decoded
// memory. Defaults admit 72 GiB physical files and up to 4G source cells.
struct RasterSourceLimits
{
    quint64 maximumFileBytes = 72ULL * 1024 * 1024 * 1024;
    quint64 maximumSourceCells = 4ULL * 1024 * 1024 * 1024;
};

struct RasterWindowLimits
{
    quint64 maximumCells = 1000000;
    quint64 maximumDecodedBytes = 16ULL * 1024 * 1024; // values AND explicit mask
};

struct RasterSourceMetadata
{
    int rows = 0, columns = 0; // Original dimensions, never a preview/window size.
    bool georeferenced = false;
    double xllCorner = 0, yllCorner = 0, cellSize = 0;
    bool hasNoData = false;
    double noDataValue = -9999; // positive_up
    QString format, sourceConvention, sourceSha256; // SHA of every original byte
    RasterImportOptions importOptions;
    QJsonObject normalizationRecord() const;
};

struct NormalizedRasterWindow
{
    RasterSourceMetadata source;
    int startRow = 0, startColumn = 0, rows = 0, columns = 0;
    std::vector<double> elevations; // Exact ROI, positive_up, north_first.
    std::vector<std::uint8_t> valid;
    double xllCorner() const { return source.xllCorner + startColumn * source.cellSize; }
    double yllCorner() const { return source.yllCorner + (source.rows - startRow - rows) * source.cellSize; }
};

class RasterSource
{
public:
    enum class Format { Auto, Asc, Z, Hdf5 };
    // Transactional output, bounded reads, Unicode paths, cancellation and exact
    // source identity. HDF5 quantity is authoritative; conflicting overrides fail.
    static bool read(const QString& path, NormalizedRaster& output, QString* error = nullptr,
                     const RasterImportOptions& options = {}, const LoadControl& control = {},
                     const RasterReadLimits& limits = {}, Format format = Format::Auto);
    // Text inspection/window reads validate all tokens using bounded buffers;
    // only selected cells are retained. HDF5 inspection admits metadata/storage,
    // and validates payload only in the selected window. All source hashes cover
    // the full encoded file. Windows pins deny concurrent writes/deletion;
    // other platforms use before/after hashes, without immutable-snapshot claims.
    static bool inspect(const QString& path, RasterSourceMetadata& output, QString* error = nullptr,
                        const RasterImportOptions& options = {}, const LoadControl& control = {},
                        const RasterSourceLimits& limits = {}, Format format = Format::Auto);
    static bool readWindow(const QString& path, const RasterSourceMetadata& expected,
                           int startRow, int startColumn, int rows, int columns,
                           NormalizedRasterWindow& output, QString* error = nullptr,
                           const LoadControl& control = {}, const RasterSourceLimits& sourceLimits = {},
                           const RasterWindowLimits& windowLimits = {});
    static bool validateNormalizationRecord(const QJsonObject&, QString* error = nullptr);
};
