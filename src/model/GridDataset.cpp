#include "GridDataset.h"
#include "io/Hdf5Raster.h"

#include <QFile>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
// A raster without a declared mask can still contain the historical sentinel.
// Choose an unused finite value so exporting HDF5 cannot erase a valid sample.
double unusedSentinel(const GridDataset::ParsedGrid& parsed, const LoadControl& control)
{
    std::size_t visited = 0;
    const auto check = [&] {
        if ((visited++ & 4095U) == 0U && control.isCancelled())
            throw std::runtime_error("Grid loading was cancelled.");
    };
    bool collision = false;
    for (const auto& row : parsed.data)
        for (double value : row) { check(); collision = collision || value == -9999.0; }
    if (!collision) return -9999.0;
    const double below = std::nextafter(parsed.minimum, -std::numeric_limits<double>::infinity());
    if (std::isfinite(below)) return below;
    const double above = std::nextafter(parsed.maximum, std::numeric_limits<double>::infinity());
    if (std::isfinite(above)) return above;
    const std::size_t count = static_cast<std::size_t>(parsed.rows) * parsed.cols;
    std::vector<std::uint8_t> used(count + 1, 0);
    const auto base = std::bit_cast<std::uint64_t>(-std::numeric_limits<double>::max());
    for (const auto& row : parsed.data) for (double value : row) {
        check();
        const auto bits = std::bit_cast<std::uint64_t>(value);
        if (bits <= base && base - bits <= count) used[static_cast<std::size_t>(base - bits)] = 1;
    }
    const auto index = static_cast<std::uint64_t>(std::find(used.begin(), used.end(), 0) - used.begin());
    return std::bit_cast<double>(base - index);
}
} // namespace

GridDataset::GridDataset(QObject* parent)
    : QObject(parent)
{
}

void GridDataset::clear()
{
    loaded_ = false;
    rows_ = 0;
    cols_ = 0;
    data_.reset();
    minVal_ = 0.0;
    maxVal_ = 0.0;
    georeferenced_ = false;
    xllCorner_ = 0.0;
    yllCorner_ = 0.0;
    cellSize_ = 0.0;
    nodataValue_ = -9999.0;
    hasNoData_ = false;
    normalization_ = {};
    rasterImport_ = {};
}

bool GridDataset::loadRaster(const QString& path, QString* error, const LoadCallbacks& callbacks,
    const RasterImportOptions& options, RasterSource::Format format)
{
    const LoadControl control{callbacks.isCancelled, [&callbacks](const LoadProgress& progress) {
        if (callbacks.progress && (progress.phase == QLatin1String("Opening source grid") ||
                progress.phase == QLatin1String("Reading source grid") || progress.phase == QLatin1String("hdf5_raster_read")))
            callbacks.progress(static_cast<qint64>(progress.bytesCompleted), static_cast<qint64>(progress.bytesTotal));
    }};
    NormalizedRaster raster;
    if (!RasterSource::read(path, raster, error, options, control, {}, format)) return false;
    try {
        ParsedGrid parsed;
        parsed.rows = raster.rows; parsed.cols = raster.columns;
        parsed.georeferenced = raster.georeferenced;
        parsed.xllCorner = raster.xllCorner; parsed.yllCorner = raster.yllCorner; parsed.cellSize = raster.cellSize;
        parsed.hasNoData = raster.hasNoData; parsed.nodataValue = -raster.noDataValue;
        parsed.normalization = raster.normalizationRecord(); parsed.rasterImport = options;
        parsed.data.reserve(static_cast<std::size_t>(parsed.rows));
        bool found = false;
        for (int row = 0; row < parsed.rows; ++row) {
            if (control.isCancelled()) { if (error) *error = QStringLiteral("Grid loading was cancelled."); return false; }
            std::vector<double> values;
            values.reserve(static_cast<std::size_t>(parsed.cols));
            for (int column = 0; column < parsed.cols; ++column) {
                if ((column & 4095) == 0 && control.isCancelled()) {
                    if (error) *error = QStringLiteral("Grid loading was cancelled.");
                    return false;
                }
                const auto index = static_cast<std::size_t>(row) * parsed.cols + column;
                const double value = raster.valid[index] ? -raster.elevations[index] : parsed.nodataValue;
                values.push_back(value);
                if (!raster.valid[index]) continue;
                if (!found) { parsed.minimum = value; parsed.maximum = value; found = true; }
                else { parsed.minimum = std::min(parsed.minimum, value); parsed.maximum = std::max(parsed.maximum, value); }
            }
            parsed.data.push_back(std::move(values));
        }
        parsed.hasValueRange = true;
        if (!parsed.hasNoData) parsed.nodataValue = unusedSentinel(parsed, control);
        if (control.isCancelled()) { if (error) *error = QStringLiteral("Grid loading was cancelled."); return false; }
        applyParsedData(std::move(parsed));
        return true;
    } catch (const std::exception& exception) {
        if (error) *error = QString::fromUtf8(exception.what());
        return false;
    }
}

bool GridDataset::loadASC(const QString& path, QString* error, const LoadCallbacks& callbacks, const RasterImportOptions& options)
{ return loadRaster(path, error, callbacks, options, RasterSource::Format::Asc); }

bool GridDataset::loadZ(const QString& path, QString* error, const LoadCallbacks& callbacks, const RasterImportOptions& options)
{ return loadRaster(path, error, callbacks, options, RasterSource::Format::Z); }

bool GridDataset::loadHdf5(const QString& path, QString* error, const LoadCallbacks& callbacks, const RasterImportOptions& options)
{ return loadRaster(path, error, callbacks, options, RasterSource::Format::Hdf5); }

bool GridDataset::loadFile(const QString& path, QString* error, const LoadCallbacks& callbacks, const RasterImportOptions& options)
{ return loadRaster(path, error, callbacks, options, RasterSource::Format::Auto); }

bool GridDataset::saveHdf5(const QString& path, QString* error, const LoadCallbacks& callbacks) const
{
    if (!loaded_) { if (error) *error = QStringLiteral("Load a bathymetry grid before exporting HDF5."); return false; }
    Hdf5RasterMetadata metadata;
    metadata.rows = rows_; metadata.columns = cols_; metadata.georeferenced = georeferenced_;
    metadata.xllCorner = xllCorner_; metadata.yllCorner = yllCorner_; metadata.cellSize = cellSize_;
    metadata.nodataValue = nodataValue_;
    const LoadControl control{callbacks.isCancelled, [&callbacks](const LoadProgress& progress) {
        if (callbacks.progress) callbacks.progress(static_cast<qint64>(progress.bytesCompleted), static_cast<qint64>(progress.bytesTotal));
    }};
    return Hdf5Raster::write(path, metadata, [this](int row, int column, int count, double* output) {
        const auto& values = (*data_)[static_cast<std::size_t>(row)];
        std::copy_n(values.cbegin() + column, count, output);
        return true;
    }, error, control);
}

double GridDataset::value(int row, int col) const
{
    if (row < 0 || row >= rows_ || col < 0 || col >= cols_)
        return 0.0;
    return (*data_)[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)];
}

bool GridDataset::isValidCell(int row, int col) const
{
    return loaded_ && row >= 0 && row < rows_ && col >= 0 && col < cols_ &&
        (!hasNoData_ || value(row, col) != nodataValue_);
}

double GridDataset::worldX(int col) const
{
    if (!georeferenced_) return static_cast<double>(col);
    return xllCorner_ + (static_cast<double>(col) + 0.5) * cellSize_;
}

double GridDataset::worldY(int row) const
{
    if (!georeferenced_) return static_cast<double>(row);
    // ASC format: row 0 is top (north), yllCorner is bottom
    return yllCorner_ + (static_cast<double>(rows_ - row) - 0.5) * cellSize_;
}

void GridDataset::applyParsedData(ParsedGrid&& parsed)
{
    auto replacement = std::make_shared<RowStorage>(std::move(parsed.data));
    rows_ = parsed.rows;
    cols_ = parsed.cols;
    data_ = std::move(replacement);
    georeferenced_ = parsed.georeferenced;
    xllCorner_ = parsed.xllCorner;
    yllCorner_ = parsed.yllCorner;
    cellSize_ = parsed.cellSize;
    nodataValue_ = parsed.nodataValue;
    hasNoData_ = parsed.hasNoData;
    normalization_ = std::move(parsed.normalization);
    rasterImport_ = parsed.rasterImport;

    if (parsed.hasValueRange) {
        minVal_ = parsed.minimum;
        maxVal_ = parsed.maximum;
    } else {
        computeMinMax();
    }
    loaded_ = true;
    emit dataLoaded();
}

GridDataset::ParsedGrid GridDataset::takeParsedData()
{
    ParsedGrid parsed;
    parsed.rows = rows_;
    parsed.cols = cols_;
    if (data_) {
        if (data_.use_count() == 1) parsed.data = std::move(*data_);
        else parsed.data = *data_;
    }
    parsed.georeferenced = georeferenced_;
    parsed.xllCorner = xllCorner_;
    parsed.yllCorner = yllCorner_;
    parsed.cellSize = cellSize_;
    parsed.nodataValue = nodataValue_;
    parsed.hasNoData = hasNoData_;
    parsed.normalization = normalization_;
    parsed.rasterImport = rasterImport_;
    parsed.hasValueRange = loaded_;
    parsed.minimum = minVal_;
    parsed.maximum = maxVal_;
    clear();
    return parsed;
}

void GridDataset::computeMinMax()
{
    minVal_ = std::numeric_limits<double>::max();
    maxVal_ = std::numeric_limits<double>::lowest();

    for (int r = 0; r < rows_; ++r) {
        for (int c = 0; c < cols_; ++c) {
            double v = (*data_)[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)];
            // Skip NODATA values
            if (hasNoData_ && v == nodataValue_)
                continue;
            if (v < minVal_) minVal_ = v;
            if (v > maxVal_) maxVal_ = v;
        }
    }

    // Handle case where all values are NODATA or grid is empty
    if (minVal_ > maxVal_) {
        minVal_ = 0.0;
        maxVal_ = 0.0;
    }
}
