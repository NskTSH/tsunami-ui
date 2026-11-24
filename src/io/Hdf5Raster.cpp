#include "Hdf5Raster.h"
#include "Hdf5Support.h"
#include "Hdf5BoundedRead.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryFile>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using Hdf5Support::Id;
using Hdf5Support::Fail;
constexpr quint64 MaximumLogicalBytes = 64ULL * 1024 * 1024 * 1024;
constexpr qint64 MaximumMetadataBytes = 8 * 1024;
constexpr hsize_t SliceValues = 8192;

bool ValidText(const QString& text, int maximum)
{
    if (text.isEmpty() || text.size() > maximum) return false;
    for (const auto character : text)
        if (character.unicode() < 32 || character.unicode() == 127) return false;
    return true;
}

bool ValidMetadata(const Hdf5RasterMetadata& metadata)
{
    if (metadata.rows <= 0 || metadata.columns <= 0 ||
        static_cast<quint64>(metadata.rows) > MaximumLogicalBytes / sizeof(double) / static_cast<quint64>(metadata.columns) ||
        !std::isfinite(metadata.xllCorner) || !std::isfinite(metadata.yllCorner) ||
        !std::isfinite(metadata.cellSize) || !std::isfinite(metadata.nodataValue) ||
        !ValidText(metadata.quantity, 128) || !ValidText(metadata.units, 64)) return false;
    if (metadata.georeferenced && (metadata.cellSize <= 0.0 ||
        !std::isfinite(metadata.xllCorner + metadata.columns * metadata.cellSize) ||
        !std::isfinite(metadata.yllCorner + metadata.rows * metadata.cellSize))) return false;
    return metadata.georeferenced || (metadata.cellSize == 0.0 && metadata.xllCorner == 0.0 && metadata.yllCorner == 0.0);
}

QByteArray Encode(const Hdf5RasterMetadata& metadata)
{
    return QJsonDocument(QJsonObject{{"format", "nsktsh-raster-hdf5"}, {"schema_version", 1},
        {"rows", metadata.rows}, {"columns", metadata.columns}, {"quantity", metadata.quantity},
        {"units", metadata.units}, {"orientation", metadata.georeferenced ? "row_major_north_first" : "row_major_index"},
        {"georeferenced", metadata.georeferenced}, {"xll_corner", metadata.xllCorner},
        {"yll_corner", metadata.yllCorner}, {"cell_size", metadata.cellSize},
        {"nodata_value", metadata.nodataValue}}).toJson(QJsonDocument::Compact);
}

bool Decode(const QByteArray& bytes, Hdf5RasterMetadata& output)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() ||
        document.toJson(QJsonDocument::Compact) != bytes) return false;
    const QJsonObject object = document.object();
    const QStringList required{"format", "schema_version", "rows", "columns", "quantity", "units", "orientation",
        "georeferenced", "xll_corner", "yll_corner", "cell_size", "nodata_value"};
    if (object.size() != required.size()) return false;
    for (const auto& key : required) if (!object.contains(key)) return false;
    if (object.value("format") != QJsonValue("nsktsh-raster-hdf5") ||
        object.value("schema_version") != QJsonValue(1) || !object.value("georeferenced").isBool() ||
        !object.value("quantity").isString() || !object.value("units").isString()) return false;
    for (const auto* key : {"rows", "columns", "xll_corner", "yll_corner", "cell_size", "nodata_value"})
        if (!object.value(key).isDouble() || !std::isfinite(object.value(key).toDouble())) return false;
    const double rows = object.value("rows").toDouble();
    const double columns = object.value("columns").toDouble();
    if (rows < 1 || rows > std::numeric_limits<int>::max() || std::floor(rows) != rows ||
        columns < 1 || columns > std::numeric_limits<int>::max() || std::floor(columns) != columns) return false;
    Hdf5RasterMetadata candidate;
    candidate.rows = static_cast<int>(rows);
    candidate.columns = static_cast<int>(columns);
    candidate.quantity = object.value("quantity").toString();
    candidate.units = object.value("units").toString();
    candidate.georeferenced = object.value("georeferenced").toBool();
    candidate.xllCorner = object.value("xll_corner").toDouble();
    candidate.yllCorner = object.value("yll_corner").toDouble();
    candidate.cellSize = object.value("cell_size").toDouble();
    candidate.nodataValue = object.value("nodata_value").toDouble();
    if (object.value("orientation").toString() != (candidate.georeferenced ? QStringLiteral("row_major_north_first")
        : QStringLiteral("row_major_index")) || !ValidMetadata(candidate)) return false;
    output = candidate;
    return true;
}

bool Metadata(hid_t file, Hdf5RasterMetadata& output, const LoadControl& control)
{
    H5G_info_t root{};
    if (H5Gget_info(file, &root) < 0 || root.nlinks != 2) return false;
    Id dataset = Hdf5Support::OpenLocalDataset(file, "/metadata");
    if (!dataset || !Hdf5Support::LocalStorage(dataset.get(), 64 * 1024)) return false;
    Id type(H5Dget_type(dataset.get()), H5Tclose);
    Id space(H5Dget_space(dataset.get()), H5Sclose);
    hsize_t dimensions[1]{};
    if (!type || !space || H5Tequal(type.get(), H5T_STD_U8LE) <= 0 ||
        H5Sget_simple_extent_ndims(space.get()) != 1 || H5Sget_simple_extent_dims(space.get(), dimensions, nullptr) < 0 ||
        dimensions[0] == 0 || dimensions[0] > static_cast<hsize_t>(MaximumMetadataBytes)) return false;
    QByteArray bytes(static_cast<qsizetype>(dimensions[0]), Qt::Uninitialized);
    const hsize_t start[1]{0};
    return Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, dimensions, bytes.data(), control) && Decode(bytes, output);
}

bool ReadImpl(const QString& path, int startRow, int startColumn, int rows, int columns,
              Hdf5RasterData& output, QString* error, const LoadControl& control, quint64 maximumBytes,
              bool metadataOnly = false)
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 raster reading was cancelled."));
    if (!Hdf5Support::SafeFilePath(path) || !Hdf5Support::IsHdf5(path))
        return Fail(error, QStringLiteral("Not a permitted HDF5 raster file."));
    const QFileInfo original(path);
    const qint64 originalSize = original.size();
    const QDateTime originalModified = original.lastModified();
    const QString originalIdentity = original.canonicalFilePath();
    if (originalSize < 0 || static_cast<quint64>(originalSize) > 72ULL * 1024 * 1024 * 1024)
        return Fail(error, QStringLiteral("HDF5 raster file exceeds the supported physical size."));
    Hdf5Support::Guard guard(control);
    if (!guard.ready()) return Fail(error, control.isCancelled()
        ? QStringLiteral("HDF5 raster reading was cancelled.")
        : QStringLiteral("HDF5 initialization failed or custom driver configuration is unsupported."));
    Id access = Hdf5Support::FileAccess();
    Id file(access ? H5Fopen(NativeFilePath(path).toUtf8().constData(), H5F_ACC_RDONLY, access.get()) : -1, H5Fclose);
    Hdf5RasterMetadata metadata;
    if (!file || !Metadata(file.get(), metadata, control))
        return Fail(error, control.isCancelled()
            ? QStringLiteral("HDF5 raster reading was cancelled.")
            : QStringLiteral("HDF5 raster metadata is invalid or unsupported."));
    Id values = Hdf5Support::OpenLocalDataset(file.get(), "/values");
    Id type(values ? H5Dget_type(values.get()) : -1, H5Tclose);
    Id space(values ? H5Dget_space(values.get()) : -1, H5Sclose);
    hsize_t dimensions[2]{};
    if (!values || !type || !space ||
        (H5Tequal(type.get(), H5T_IEEE_F64LE) <= 0 && H5Tequal(type.get(), H5T_IEEE_F64BE) <= 0) ||
        H5Sget_simple_extent_ndims(space.get()) != 2 || H5Sget_simple_extent_dims(space.get(), dimensions, nullptr) < 0 ||
        dimensions[0] != static_cast<hsize_t>(metadata.rows) || dimensions[1] != static_cast<hsize_t>(metadata.columns) ||
        !Hdf5Support::LocalStorage(values.get(), 64 * 1024))
        return Fail(error, QStringLiteral("HDF5 raster values have an invalid shape, type, filter or storage dependency."));
    if (metadataOnly) {
        values.close(); space.close(); type.close();
        if (!file.close()) return Fail(error, QStringLiteral("Cannot finish reading HDF5 raster metadata."));
        const QFileInfo after(path);
        if (after.size() != originalSize || after.lastModified() != originalModified ||
            after.canonicalFilePath() != originalIdentity || !Hdf5Support::SafeFilePath(path))
            return Fail(error, QStringLiteral("HDF5 raster changed while being read."));
        if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 raster reading was cancelled."));
        Hdf5RasterData candidate;
        candidate.metadata = metadata;
        output = std::move(candidate);
        return true;
    }
    if (startRow == -1) { startRow = 0; startColumn = 0; rows = metadata.rows; columns = metadata.columns; }
    if (startRow < 0 || startColumn < 0 || rows <= 0 || columns <= 0 ||
        startRow > metadata.rows || rows > metadata.rows - startRow ||
        startColumn > metadata.columns || columns > metadata.columns - startColumn ||
        static_cast<quint64>(rows) > maximumBytes / sizeof(double) / static_cast<quint64>(columns))
        return Fail(error, QStringLiteral("HDF5 raster window is outside the dataset or exceeds the decoded byte budget."));
    Hdf5RasterData candidate;
    candidate.metadata = metadata;
    candidate.metadata.rows = rows;
    candidate.metadata.columns = columns;
    if (metadata.georeferenced) {
        candidate.metadata.xllCorner += startColumn * metadata.cellSize;
        candidate.metadata.yllCorner += (metadata.rows - startRow - rows) * metadata.cellSize;
    }
    const quint64 totalBytes = static_cast<quint64>(rows) * static_cast<quint64>(columns) * sizeof(double);
    if (totalBytes / sizeof(double) > candidate.values.max_size())
        return Fail(error, QStringLiteral("HDF5 raster window exceeds the supported allocation."));
    candidate.values.resize(static_cast<std::size_t>(totalBytes / sizeof(double)));
    quint64 completed = 0;
    control.report({QStringLiteral("hdf5_raster_read"), path, 0, totalBytes, 0, 1});
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns;) {
            if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 raster reading was cancelled."));
            const int count = std::min(columns - column, static_cast<int>(SliceValues));
            const hsize_t offset[2]{static_cast<hsize_t>(startRow + row), static_cast<hsize_t>(startColumn + column)};
            const hsize_t extent[2]{1, static_cast<hsize_t>(count)};
            double* destination = candidate.values.data() + static_cast<std::size_t>(row) * static_cast<std::size_t>(columns) + column;
            if (!Hdf5Support::ReadSlice(values.get(), H5T_NATIVE_DOUBLE, 2, offset, extent, destination, control))
                return Fail(error, control.isCancelled()
                    ? QStringLiteral("HDF5 raster reading was cancelled.")
                    : QStringLiteral("HDF5 raster chunk is corrupt or unreadable."));
            for (int index = 0; index < count; ++index)
                if (!std::isfinite(destination[index])) return Fail(error, QStringLiteral("HDF5 raster contains a non-finite value."));
            completed += static_cast<quint64>(count) * sizeof(double);
            control.report({QStringLiteral("hdf5_raster_read"), path, completed, totalBytes, 0, 1});
            if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 raster reading was cancelled."));
            column += count;
        }
    }
    values.close(); space.close(); type.close();
    if (!file.close()) return Fail(error, QStringLiteral("Cannot finish reading HDF5 raster."));
    const QFileInfo after(path);
    if (after.size() != originalSize || after.lastModified() != originalModified ||
        after.canonicalFilePath() != originalIdentity || !Hdf5Support::SafeFilePath(path))
        return Fail(error, QStringLiteral("HDF5 raster changed while being read."));
    if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 raster reading was cancelled."));
    output = std::move(candidate);
    return true;
}
}

bool Hdf5Raster::isHdf5File(const QString& path) { return Hdf5Support::IsHdf5(path); }

bool Hdf5Raster::readMetadata(const QString& path, Hdf5RasterMetadata& output, QString* error,
                               const LoadControl& control)
try {
    Hdf5RasterData candidate;
    if (!ReadImpl(path, 0, 0, 0, 0, candidate, error, control, 0, true)) return false;
    output = std::move(candidate.metadata);
    return true;
} catch (const std::exception& exception) {
    return Fail(error, QStringLiteral("HDF5 raster metadata reading failed: %1").arg(QString::fromUtf8(exception.what())));
}

bool Hdf5Raster::read(const QString& path, Hdf5RasterData& output, QString* error,
                      const LoadControl& control, quint64 maximumBytes)
try { return ReadImpl(path, -1, 0, 0, 0, output, error, control, maximumBytes); }
catch (const std::exception& exception) { return Fail(error, QStringLiteral("HDF5 raster reading failed: %1").arg(QString::fromUtf8(exception.what()))); }

bool Hdf5Raster::readWindow(const QString& path, int startRow, int startColumn, int rows, int columns,
                            Hdf5RasterData& output, QString* error, const LoadControl& control, quint64 maximumBytes)
try {
    if (startRow < 0) return Fail(error, QStringLiteral("HDF5 raster window origin is invalid."));
    return ReadImpl(path, startRow, startColumn, rows, columns, output, error, control, maximumBytes);
} catch (const std::exception& exception) { return Fail(error, QStringLiteral("HDF5 raster reading failed: %1").arg(QString::fromUtf8(exception.what()))); }

bool Hdf5Raster::write(const QString& path, const Hdf5RasterMetadata& metadata,
                       const Provider& provider, QString* error, const LoadControl& control)
try {
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 raster writing was cancelled."));
    if (!Hdf5Support::SafeFilePath(path, true) || !ValidMetadata(metadata) || !provider)
        return Fail(error, QStringLiteral("HDF5 raster metadata or destination is invalid."));
    if (!Hdf5Support::HasDiskReserve(QFileInfo(path).absolutePath(), 64 * 1024))
        return Fail(error, QStringLiteral("Insufficient free space for HDF5 raster and reserve."));
    const QByteArray encoded = Encode(metadata);
    if (encoded.size() > MaximumMetadataBytes) return Fail(error, QStringLiteral("HDF5 raster metadata exceeds its byte limit."));
    QTemporaryFile temporary(QFileInfo(path).absoluteDir().filePath(QStringLiteral(".tsunami-raster-XXXXXX")));
    if (!temporary.open()) return Fail(error, temporary.errorString());
    temporary.close();
    Hdf5Support::Guard guard(control);
    if (!guard.ready()) return Fail(error, control.isCancelled()
        ? QStringLiteral("HDF5 raster writing was cancelled.")
        : QStringLiteral("HDF5 initialization failed or custom driver configuration is unsupported."));
    Id access = Hdf5Support::FileAccess();
    Id file(access ? H5Fcreate(NativeFilePath(temporary.fileName()).toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()) : -1, H5Fclose);
    const hsize_t metadataShape[1]{static_cast<hsize_t>(encoded.size())};
    Id metadataSpace(H5Screate_simple(1, metadataShape, nullptr), H5Sclose);
    Id metadataDataset(file && metadataSpace ? H5Dcreate2(file.get(), "/metadata", H5T_STD_U8LE,
        metadataSpace.get(), H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1, H5Dclose);
    if (!metadataDataset || H5Dwrite(metadataDataset.get(), H5T_NATIVE_UCHAR, H5S_ALL, H5S_ALL,
        H5P_DEFAULT, encoded.constData()) < 0) return Fail(error, QStringLiteral("Cannot write HDF5 raster metadata."));
    metadataDataset.close(); metadataSpace.close();
    const hsize_t shape[2]{static_cast<hsize_t>(metadata.rows), static_cast<hsize_t>(metadata.columns)};
    const hsize_t chunks[2]{1, std::min(shape[1], SliceValues)};
    Id space(H5Screate_simple(2, shape, nullptr), H5Sclose);
    Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
    if (!properties || H5Pset_chunk(properties.get(), 2, chunks) < 0 || H5Pset_shuffle(properties.get()) < 0 ||
        H5Pset_deflate(properties.get(), 4) < 0 || H5Pset_fletcher32(properties.get()) < 0)
        return Fail(error, QStringLiteral("HDF5 compression filters are unavailable."));
    Id dataset(space ? H5Dcreate2(file.get(), "/values", H5T_IEEE_F64LE, space.get(), H5P_DEFAULT,
        properties.get(), H5P_DEFAULT) : -1, H5Dclose);
    if (!dataset) return Fail(error, QStringLiteral("Cannot create the compressed HDF5 raster."));
    std::vector<double> buffer(static_cast<std::size_t>(std::min(shape[1], SliceValues)));
    const quint64 total = static_cast<quint64>(metadata.rows) * static_cast<quint64>(metadata.columns) * sizeof(double);
    quint64 completed = 0;
    control.report({QStringLiteral("hdf5_raster_write"), path, 0, total, 0, 1});
    for (int row = 0; row < metadata.rows; ++row) {
        for (int column = 0; column < metadata.columns;) {
            if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 raster writing was cancelled."));
            const int count = std::min(metadata.columns - column, static_cast<int>(SliceValues));
            if (!Hdf5Support::HasDiskReserve(QFileInfo(path).absolutePath(), static_cast<quint64>(count) * sizeof(double)))
                return Fail(error, QStringLiteral("Insufficient free space while writing HDF5 raster."));
            if (!provider(row, column, count, buffer.data())) return Fail(error, QStringLiteral("HDF5 raster source could not provide a slice."));
            for (int index = 0; index < count; ++index)
                if (!std::isfinite(buffer[static_cast<std::size_t>(index)])) return Fail(error, QStringLiteral("HDF5 raster source contains a non-finite value."));
            const hsize_t offset[2]{static_cast<hsize_t>(row), static_cast<hsize_t>(column)};
            const hsize_t extent[2]{1, static_cast<hsize_t>(count)};
            Id memory(H5Screate_simple(2, extent, nullptr), H5Sclose);
            if (!memory || H5Sselect_hyperslab(space.get(), H5S_SELECT_SET, offset, nullptr, extent, nullptr) < 0 ||
                H5Dwrite(dataset.get(), H5T_NATIVE_DOUBLE, memory.get(), space.get(), H5P_DEFAULT, buffer.data()) < 0)
                return Fail(error, QStringLiteral("Cannot write HDF5 raster slice."));
            completed += static_cast<quint64>(count) * sizeof(double);
            control.report({QStringLiteral("hdf5_raster_write"), path, completed, total, 0, 1});
            if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 raster writing was cancelled."));
            column += count;
        }
    }
    if (!Hdf5Support::HasDiskReserve(QFileInfo(path).absolutePath(), 64 * 1024))
        return Fail(error, QStringLiteral("Insufficient free space to finish HDF5 raster."));
    if (!dataset.close() || !space.close() || !properties.close() || H5Fflush(file.get(), H5F_SCOPE_GLOBAL) < 0 || !file.close())
        return Fail(error, QStringLiteral("Cannot finish the HDF5 raster."));
    return Hdf5Support::CommitTemporary(temporary.fileName(), path, error, control);
} catch (const std::exception& exception) { return Fail(error, QStringLiteral("HDF5 raster writing failed: %1").arg(QString::fromUtf8(exception.what()))); }
