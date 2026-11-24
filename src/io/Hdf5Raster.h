#pragma once

#include "model/LoadControl.h"
#include <QString>
#include <functional>
#include <vector>

struct Hdf5RasterMetadata
{
    int rows = 0;
    int columns = 0;
    bool georeferenced = false;
    double xllCorner = 0.0;
    double yllCorner = 0.0;
    double cellSize = 0.0;
    double nodataValue = -9999.0;
    QString quantity = QStringLiteral("bathymetry_depth");
    QString units = QStringLiteral("m");
};

struct Hdf5RasterData
{
    Hdf5RasterMetadata metadata;
    std::vector<double> values; // row-major, north-first when georeferenced
};

class Hdf5Raster
{
public:
    static constexpr quint64 DefaultMaximumBytes = 512ULL * 1024 * 1024;
    using Provider = std::function<bool(int row, int column, int count, double* output)>;

    // Signature-only detection; schema admission happens in read().
    static bool isHdf5File(const QString& path);

    // Admit metadata and values type/shape/local storage without decoding values.
    static bool readMetadata(const QString& path, Hdf5RasterMetadata& output,
                             QString* error = nullptr, const LoadControl& control = {});

    static bool read(const QString& path, Hdf5RasterData& output, QString* error = nullptr,
                     const LoadControl& control = {}, quint64 maximumBytes = DefaultMaximumBytes);
    static bool readWindow(const QString& path, int startRow, int startColumn,
                           int rows, int columns, Hdf5RasterData& output,
                           QString* error = nullptr, const LoadControl& control = {},
                           quint64 maximumBytes = DefaultMaximumBytes);
    static bool write(const QString& path, const Hdf5RasterMetadata& metadata,
                      const Provider& provider, QString* error = nullptr,
                      const LoadControl& control = {});
};
