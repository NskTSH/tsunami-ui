#pragma once

#include <QObject>
#include <QString>
#include <functional>
#include <memory>
#include <vector>
#include "RasterSource.h"

// Stores loaded bathymetry grid data and metadata
class GridDataset : public QObject
{
    Q_OBJECT

public:
    explicit GridDataset(QObject* parent = nullptr);

    // Blocking readers; use AsyncGridLoader for background publication.
    struct LoadCallbacks {
        // Called on the reading thread; callbacks must not mutate this dataset.
        std::function<bool()> isCancelled;
        std::function<void(qint64 bytesRead, qint64 totalBytes)> progress;
    };
    bool loadASC(const QString& path, QString* error = nullptr,
                 const LoadCallbacks& callbacks = {}, const RasterImportOptions& options = {});
    bool loadZ(const QString& path, QString* error = nullptr,
               const LoadCallbacks& callbacks = {}, const RasterImportOptions& options = {});
    bool loadHdf5(const QString& path, QString* error = nullptr,
                  const LoadCallbacks& callbacks = {}, const RasterImportOptions& options = {});
    bool loadFile(const QString& path, QString* error = nullptr,
                  const LoadCallbacks& callbacks = {}, const RasterImportOptions& options = {});
    bool saveHdf5(const QString& path, QString* error = nullptr,
                  const LoadCallbacks& callbacks = {}) const;

    bool isLoaded() const { return loaded_; }
    void clear();

    int rows() const { return rows_; }
    int cols() const { return cols_; }

    double value(int row, int col) const;
    double maxValue() const { return maxVal_; }
    double minValue() const { return minVal_; }

    // Georeferencing for ASC and registered HDF5 rasters.
    bool isGeoreferenced() const { return georeferenced_; }
    double xllCorner() const { return xllCorner_; }
    double yllCorner() const { return yllCorner_; }
    double cellSize() const { return cellSize_; }

    // ASC sample centers; unregistered Z grids retain index coordinates.
    double worldX(int col) const;
    double worldY(int row) const;

    double nodataValue() const { return nodataValue_; }
    bool hasNoData() const { return hasNoData_; }
    bool isValidCell(int row, int col) const;
    const QJsonObject& normalizationRecord() const { return normalization_; }
    const RasterImportOptions& rasterImportOptions() const { return rasterImport_; }

    using RowStorage = std::vector<std::vector<double>>;
    const RowStorage& data() const
    {
        static const RowStorage empty;
        return data_ ? *data_ : empty;
    }
    // Immutable rows remain alive while a background export uses a snapshot.
    std::shared_ptr<const RowStorage> sharedData() const { return data_; }

    // Accept pre-parsed data (thread-safe transfer from worker)
    struct ParsedGrid {
        int rows = 0, cols = 0;
        std::vector<std::vector<double>> data;
        bool georeferenced = false;
        bool hasNoData = false;
        QJsonObject normalization;
        RasterImportOptions rasterImport;
        double xllCorner = 0, yllCorner = 0, cellSize = 0, nodataValue = -9999.0;
        bool hasValueRange = false;
        double minimum = 0, maximum = 0;
    };
    void applyParsedData(ParsedGrid&& parsed);
    // Move a validated grid into another dataset without reopening or copying it.
    ParsedGrid takeParsedData();

signals:
    void dataLoaded();

private:
    bool loadRaster(const QString&, QString*, const LoadCallbacks&, const RasterImportOptions&, RasterSource::Format);
    void computeMinMax();

    bool loaded_ = false;
    int rows_ = 0;
    int cols_ = 0;
    std::shared_ptr<RowStorage> data_;

    // Min/max values
    double minVal_ = 0.0;
    double maxVal_ = 0.0;

    // Geo metadata (ASC only)
    bool georeferenced_ = false;
    double xllCorner_ = 0.0;
    double yllCorner_ = 0.0;
    double cellSize_ = 0.0;
    double nodataValue_ = -9999.0;
    bool hasNoData_ = false;
    QJsonObject normalization_;
    RasterImportOptions rasterImport_;
};
