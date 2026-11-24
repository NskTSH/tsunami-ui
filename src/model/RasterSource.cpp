#include "RasterSource.h"
#include "RasterSessionBackend_p.h"
#include <QCoreApplication>
#include <QThread>
#include "io/Hdf5Raster.h"
#include "io/Hdf5Support.h"
#include "NativeFilePath.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
constexpr quint64 MaximumFileBytes = 512ULL * 1024 * 1024;
constexpr quint64 MaximumCells = 64ULL * 1024 * 1024;

// Held only by the new source/window path: the legacy full reader's observable
// behaviour and limits remain unchanged. A competing writer/deleter on Windows
// cannot alter bytes between hashing and HDF5's separate read descriptor.
class SourcePin
{
public:
    explicit SourcePin(const QString& path)
    {
#ifdef Q_OS_WIN
        // HDF5 opens by pathname. Pin each parent root-to-leaf too, so renaming
        // an ancestor cannot redirect that later open to a replacement source.
        QStringList ancestors;
        QString current = QFileInfo(path).absolutePath();
        for (int depth = 0; depth < 1024; ++depth) {
            ancestors.prepend(current);
            const QString parent = QFileInfo(current).absolutePath();
            if (parent == current) break;
            current = parent;
            if (depth == 1023) throw std::runtime_error("Raster source path has too many ancestors.");
        }
        for (const auto& ancestor : ancestors) handles_.push_back(open(ancestor, true));
        handles_.push_back(open(path, false));
#else
        Q_UNUSED(path);
#endif
    }
    ~SourcePin() = default;
    bool stable() const
    {
#ifdef Q_OS_WIN
        if (handles_.empty()) return false;
        for (const auto& handle : handles_) {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(handle.get(), &info) ||
                (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return false;
        }
        return true;
#else
        return false;
#endif
    }
    SourcePin(const SourcePin&) = delete;
    SourcePin& operator=(const SourcePin&) = delete;
private:
#ifdef Q_OS_WIN
    struct CloseHandleDeleter {
        void operator()(void* handle) const { if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    };
    using Handle = std::unique_ptr<void, CloseHandleDeleter>;
    static Handle open(const QString& path, bool directory)
    {
        const QString native = NativeFilePath(path);
        Handle handle(CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
            directory ? FILE_READ_ATTRIBUTES : GENERIC_READ | FILE_READ_ATTRIBUTES,
            directory ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT |
                (directory ? FILE_FLAG_BACKUP_SEMANTICS : FILE_ATTRIBUTE_NORMAL), nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (handle.get() == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(handle.get(), &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory)
            throw std::runtime_error("Raster source or parent is busy or cannot be pinned for stable reading; close writers and retry.");
        return handle;
    }
    std::vector<Handle> handles_;
#endif
};

struct Selection
{
    bool metadataOnly = true;
    int row = 0, column = 0, rows = 0, columns = 0;
    bool contains(int sampleRow, int sampleColumn) const
    {
        return !metadataOnly && sampleRow >= row && sampleColumn >= column &&
            sampleRow - row < rows && sampleColumn - column < columns;
    }
};

bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }

void Require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }

void CheckCancelled(const LoadControl& control)
{ Require(!control.isCancelled(), "Raster reading was cancelled."); }

bool ExactKeys(const QJsonObject& object, const QStringList& keys)
{
    if (object.size() != keys.size()) return false;
    for (const auto& key : keys) if (!object.contains(key)) return false;
    return true;
}

bool FiniteField(const QJsonObject& object, const char* key)
{ return object.value(key).isDouble() && std::isfinite(object.value(key).toDouble()); }

bool ResolvedConvention(const QString& convention)
{ return convention == QStringLiteral("positive_up") || convention == QStringLiteral("positive_down"); }

struct Fingerprint {
    qint64 size;
    QDateTime modified, created;
    QString canonical;
};

Fingerprint Stamp(const QString& path)
{
    const QFileInfo info(path);
    return {info.size(), info.lastModified(), info.birthTime(), info.canonicalFilePath()};
}

bool Unchanged(const QString& path, const Fingerprint& before)
{
    if (!Hdf5Support::SafeFilePath(path)) return false;
    const Fingerprint after = Stamp(path);
    return after.size == before.size && after.modified == before.modified &&
        after.created == before.created && after.canonical == before.canonical;
}

// This token is private to this translation unit and refers to an actually
// retained native pin. No JSON/API caller can assert a boolean "already read".
struct RetainedRead
{
    const SourcePin* pin = nullptr;
    Fingerprint original;
    QString sourceSha256;
};

QString HashSource(QFile& file, const LoadControl& control, quint64 maximumBytes, const QString& phase)
{
    CheckCancelled(control);
    Require(file.seek(0), "Cannot rewind the raster source.");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 completed = 0;
    for (;;) {
        CheckCancelled(control);
        const QByteArray block = file.read(LoadIo::ChunkBytes);
        Require(file.error() == QFileDevice::NoError, "Cannot read the raster source.");
        if (block.isEmpty()) break;
        Require(static_cast<quint64>(block.size()) <= maximumBytes - completed,
                "Raster source exceeds the file byte budget.");
        completed += static_cast<quint64>(block.size());
        hash.addData(block);
        control.report({phase, file.fileName(), completed,
                        static_cast<quint64>(qMax(qint64{0}, file.size())), 0, 1});
        CheckCancelled(control);
    }
    return QString::fromLatin1(hash.result().toHex());
}

// Like GridTextReader, this accepts ASCII whitespace and bounds each token,
// while hashing exactly the bytes staged from this same descriptor.
class TextReader
{
public:
    TextReader(QFile& file, const LoadControl& control, quint64 maximumBytes)
        : file_(file), control_(control), maximumBytes_(maximumBytes), originalBytes_(file.size())
    {
        CheckCancelled(control_);
        Require(originalBytes_ >= 0, "Cannot determine the raster source size.");
        control_.report({QStringLiteral("Opening source grid"), file_.fileName(), 0,
                         static_cast<quint64>(originalBytes_), 0, 1});
        CheckCancelled(control_);
    }

    bool nextToken(QByteArray& token, bool* newRow = nullptr)
    {
        token.clear();
        if (newRow) *newRow = false;
        while (ensureByte() && isSpace(buffer_[position_])) {
            if (newRow && (buffer_[position_] == '\n' || buffer_[position_] == '\r')) *newRow = true;
            ++position_;
        }
        while (ensureByte() && !isSpace(buffer_[position_])) {
            token.append(buffer_[position_++]);
            Require(token.size() <= 4096, "Raster contains an excessively long numeric token.");
        }
        return !token.isEmpty();
    }

    QString digest() const { return QString::fromLatin1(hash_.result().toHex()); }

private:
    static bool isSpace(char c)
    { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }

    bool ensureByte()
    {
        if (position_ < buffer_.size()) return true;
        if (atEnd_) return false;
        CheckCancelled(control_);
        const quint64 remaining = static_cast<quint64>(originalBytes_) - bytesRead_;
        if (remaining == 0) {
            Require(file_.size() == originalBytes_, "Raster source changed while being read.");
            atEnd_ = true;
            return false;
        }
        buffer_ = file_.read(static_cast<qint64>(std::min(static_cast<quint64>(LoadIo::ChunkBytes), remaining)));
        position_ = 0;
        Require(file_.error() == QFileDevice::NoError, "Cannot read the raster source.");
        Require(!buffer_.isEmpty(), "Raster source changed while being read.");
        Require(static_cast<quint64>(buffer_.size()) <= maximumBytes_ - bytesRead_,
                "Raster source exceeds the file byte budget.");
        bytesRead_ += static_cast<quint64>(buffer_.size());
        hash_.addData(buffer_);
        control_.report({QStringLiteral("Reading source grid"), file_.fileName(), bytesRead_,
                         static_cast<quint64>(originalBytes_), 0, 1});
        CheckCancelled(control_);
        return true;
    }

    QFile& file_;
    const LoadControl& control_;
    quint64 maximumBytes_, bytesRead_ = 0;
    qint64 originalBytes_;
    QByteArray buffer_;
    qsizetype position_ = 0;
    bool atEnd_ = false;
    QCryptographicHash hash_{QCryptographicHash::Sha256};
};

double Number(const QByteArray& token)
{
    const char* first = token.constData();
    const char* last = first + token.size();
    if (first != last && *first == '+') {
        ++first;
        Require(first == last || *first != '-', "Raster contains a malformed number.");
    }
    double value = 0;
    const auto parsed = std::from_chars(first, last, value);
    Require(first != last && parsed.ec == std::errc{} && parsed.ptr == last && std::isfinite(value),
            "Raster contains a malformed or non-finite number.");
    return value;
}

int Dimension(const QByteArray& token)
{
    const char* first = token.constData();
    const char* last = first + token.size();
    if (first != last && *first == '+') ++first;
    int value = 0;
    const auto parsed = std::from_chars(first, last, value);
    Require(first != last && parsed.ec == std::errc{} && parsed.ptr == last && value > 0,
            "Raster dimensions must be positive whole numbers within the supported range.");
    return value;
}

QByteArray Header(TextReader& reader, const char* expected)
{
    QByteArray key, value;
    Require(reader.nextToken(key) && key.compare(expected, Qt::CaseInsensitive) == 0 && reader.nextToken(value),
            "ASC contains an invalid or missing header.");
    return value;
}

void CheckExtent(const NormalizedRaster& raster)
{
    Require(std::isfinite(raster.xllCorner) && std::isfinite(raster.yllCorner) &&
            std::isfinite(raster.cellSize), "Raster registration is not finite.");
    if (raster.georeferenced) {
        Require(raster.cellSize > 0 &&
                std::isfinite(raster.xllCorner + raster.columns * raster.cellSize) &&
                std::isfinite(raster.yllCorner + raster.rows * raster.cellSize),
                "Raster registration has a non-positive cell size or non-finite extent.");
    }
}

void ApplyRegistration(NormalizedRaster& raster, const RasterImportOptions& options)
{
    if (options.registrationEnabled) {
        Require(!raster.georeferenced || (raster.xllCorner == options.xllCorner &&
                raster.yllCorner == options.yllCorner && raster.cellSize == options.cellSize),
                "Import registration conflicts with the source registration.");
        raster.georeferenced = true;
        raster.xllCorner = options.xllCorner;
        raster.yllCorner = options.yllCorner;
        raster.cellSize = options.cellSize;
    }
    CheckExtent(raster);
}

void ApplyNoData(NormalizedRaster& raster, const RasterImportOptions& options)
{
    if (options.noDataEnabled) {
        Require(!raster.hasNoData || raster.noDataValue == options.noDataValue,
                "Import NODATA conflicts with the source NODATA value.");
        raster.hasNoData = true;
        raster.noDataValue = options.noDataValue;
    }
}

void Append(NormalizedRaster& raster, double sourceValue)
{
    const bool valid = !raster.hasNoData || sourceValue != raster.noDataValue;
    raster.elevations.push_back(raster.sourceConvention == QStringLiteral("positive_down") ? -sourceValue : sourceValue);
    raster.valid.push_back(static_cast<std::uint8_t>(valid));
}

void AppendSelected(NormalizedRaster& raster, double value, int row, int column, const Selection* selection)
{
    if (!selection || selection->contains(row, column)) Append(raster, value);
}

void FinishNoData(NormalizedRaster& raster)
{
    if (raster.hasNoData && raster.sourceConvention == QStringLiteral("positive_down"))
        raster.noDataValue = -raster.noDataValue;
}

void ReadAsc(TextReader& reader, NormalizedRaster& raster, const RasterImportOptions& options,
             const LoadControl& control, quint64 maximumCells, quint64 sourceBytes,
             const Selection* selection = nullptr)
{
    raster.format = QStringLiteral("asc");
    raster.sourceConvention = options.verticalConvention == QStringLiteral("auto")
        ? QStringLiteral("positive_up") : options.verticalConvention;
    raster.columns = Dimension(Header(reader, "ncols"));
    raster.rows = Dimension(Header(reader, "nrows"));
    const quint64 cells = static_cast<quint64>(raster.rows) * static_cast<quint64>(raster.columns);
    Require(cells <= maximumCells && cells <= sourceBytes, "ASC dimensions exceed the cell budget or available payload.");
    QByteArray key, value;
    Require(reader.nextToken(key) && reader.nextToken(value), "ASC is missing its X registration.");
    const bool xCenter = key.compare("xllcenter", Qt::CaseInsensitive) == 0;
    Require(xCenter || key.compare("xllcorner", Qt::CaseInsensitive) == 0, "ASC X registration must be a corner or center.");
    raster.xllCorner = Number(value);
    Require(reader.nextToken(key) && reader.nextToken(value), "ASC is missing its Y registration.");
    const bool yCenter = key.compare("yllcenter", Qt::CaseInsensitive) == 0;
    Require((yCenter || key.compare("yllcorner", Qt::CaseInsensitive) == 0) && xCenter == yCenter,
            "ASC X and Y registration must use matching corner or center origins.");
    raster.yllCorner = Number(value);
    raster.cellSize = Number(Header(reader, "cellsize"));
    if (xCenter) { raster.xllCorner -= raster.cellSize / 2; raster.yllCorner -= raster.cellSize / 2; }
    raster.georeferenced = true;
    ApplyRegistration(raster, options);
    bool hasFirst = reader.nextToken(value);
    if (hasFirst && value.compare("nodata_value", Qt::CaseInsensitive) == 0) {
        Require(reader.nextToken(value), "ASC is missing its NODATA value.");
        raster.hasNoData = true;
        raster.noDataValue = Number(value);
        hasFirst = reader.nextToken(value);
    }
    ApplyNoData(raster, options);
    const quint64 retained = !selection ? cells : selection->metadataOnly ? 0 :
        static_cast<quint64>(selection->rows) * static_cast<quint64>(selection->columns);
    raster.elevations.reserve(static_cast<std::size_t>(retained));
    raster.valid.reserve(static_cast<std::size_t>(retained));
    for (quint64 index = 0; index < cells; ++index) {
        if ((index & 4095U) == 0) CheckCancelled(control);
        Require(index == 0 ? hasFirst : reader.nextToken(value), "ASC payload ended before the declared number of cells.");
        AppendSelected(raster, Number(value), static_cast<int>(index / static_cast<quint64>(raster.columns)),
            static_cast<int>(index % static_cast<quint64>(raster.columns)), selection);
    }
    Require(!reader.nextToken(value), "ASC contains data after the declared grid.");
    FinishNoData(raster);
}

void ReadZ(TextReader& reader, NormalizedRaster& raster, const RasterImportOptions& options,
           const LoadControl& control, quint64 maximumCells, const Selection* selection = nullptr)
{
    raster.format = QStringLiteral("z");
    raster.sourceConvention = options.verticalConvention == QStringLiteral("auto")
        ? QStringLiteral("positive_down") : options.verticalConvention;
    ApplyNoData(raster, options);
    if (selection && !selection->metadataOnly) {
        const auto cells = static_cast<std::size_t>(selection->rows) * static_cast<std::size_t>(selection->columns);
        raster.elevations.reserve(cells); raster.valid.reserve(cells);
    }
    quint64 rowCells = 0;
    quint64 totalCells = 0;
    const auto finishRow = [&] {
        if (rowCells == 0) return;
        Require(rowCells <= static_cast<quint64>(std::numeric_limits<int>::max()) &&
                raster.rows < std::numeric_limits<int>::max(), "Z grid dimensions exceed the supported range.");
        Require(raster.columns == 0 || rowCells == static_cast<quint64>(raster.columns),
                "Z grid rows must all contain the same number of cells.");
        raster.columns = static_cast<int>(rowCells);
        ++raster.rows;
        rowCells = 0;
    };
    QByteArray token;
    bool newRow = false;
    while (reader.nextToken(token, &newRow)) {
        if (newRow) finishRow();
        if ((totalCells & 4095U) == 0) CheckCancelled(control);
        Require(totalCells < maximumCells && rowCells < static_cast<quint64>(std::numeric_limits<int>::max()),
                "Z grid exceeds the cell budget or supported row width.");
        AppendSelected(raster, Number(token), raster.rows, static_cast<int>(rowCells), selection);
        ++rowCells;
        ++totalCells;
    }
    finishRow();
    Require(raster.rows != 0, "Z grid contains no cells.");
    ApplyRegistration(raster, options);
    FinishNoData(raster);
}

void HdfMetadata(const Hdf5RasterMetadata& metadata, NormalizedRaster& raster, const RasterImportOptions& options)
{
    Require(metadata.units == QStringLiteral("m"), "HDF5 terrain or bathymetry must use metres.");
    Require(metadata.quantity == QStringLiteral("bathymetry_depth") || metadata.quantity == QStringLiteral("terrain_elevation"),
            "HDF5 raster quantity must be bathymetry_depth or terrain_elevation.");
    raster.format = QStringLiteral("hdf5");
    raster.sourceConvention = metadata.quantity == QStringLiteral("bathymetry_depth")
        ? QStringLiteral("positive_down") : QStringLiteral("positive_up");
    Require(options.verticalConvention == QStringLiteral("auto") || options.verticalConvention == raster.sourceConvention,
            "Import vertical convention conflicts with the authoritative HDF5 quantity.");
    raster.rows = metadata.rows;
    raster.columns = metadata.columns;
    raster.georeferenced = metadata.georeferenced;
    raster.xllCorner = metadata.xllCorner;
    raster.yllCorner = metadata.yllCorner;
    raster.cellSize = metadata.cellSize;
    raster.hasNoData = true; // HDF5 metadata declares a sentinel even for index-only data.
    raster.noDataValue = metadata.nodataValue;
    ApplyRegistration(raster, options);
    ApplyNoData(raster, options);
}

void ReadHdf5(const QString& path, NormalizedRaster& raster, const RasterImportOptions& options,
              const LoadControl& control, quint64 maximumCells)
{
    Hdf5RasterData source;
    QString error;
    if (!Hdf5Raster::read(path, source, &error, control, maximumCells * sizeof(double)))
        throw std::runtime_error(error.toStdString());
    HdfMetadata(source.metadata, raster, options);
    raster.elevations = std::move(source.values);
    raster.valid.resize(raster.elevations.size());
    for (std::size_t index = 0; index < raster.elevations.size(); ++index) {
        if ((index & 4095U) == 0) CheckCancelled(control);
        double& value = raster.elevations[index];
        Require(std::isfinite(value), "HDF5 raster contains a non-finite value.");
        raster.valid[index] = static_cast<std::uint8_t>(value != raster.noDataValue);
        if (raster.sourceConvention == QStringLiteral("positive_down")) value = -value;
    }
    FinishNoData(raster);
}

RasterSourceMetadata MetadataOf(const NormalizedRaster& raster)
{
    RasterSourceMetadata metadata;
    metadata.rows = raster.rows; metadata.columns = raster.columns;
    metadata.georeferenced = raster.georeferenced;
    metadata.xllCorner = raster.xllCorner; metadata.yllCorner = raster.yllCorner; metadata.cellSize = raster.cellSize;
    metadata.hasNoData = raster.hasNoData; metadata.noDataValue = raster.noDataValue;
    metadata.format = raster.format; metadata.sourceConvention = raster.sourceConvention;
    metadata.sourceSha256 = raster.sourceSha256; metadata.importOptions = raster.importOptions;
    return metadata;
}

// No complete source-value array is constructed here. Text is scanned to EOF
// for shape/numeric admission and its original-byte hash, retaining only ROI.
// Non-Windows before/after verification detects persistent mutations, including
// timestamp-restored changes; it is not an immutable snapshot against ABA writes.
NormalizedRaster ReadBounded(const QString& path, const RasterImportOptions& options,
    const LoadControl& control, const RasterSourceLimits& limits, RasterSource::Format format,
    const Selection& selection, const RasterSourceMetadata* expected, const RetainedRead* retained = nullptr)
{
    CheckCancelled(control);
    QString reason;
    if (!options.validate(&reason)) throw std::runtime_error(reason.toStdString());
    Require(limits.maximumFileBytes > 0 && limits.maximumSourceCells > 0, "Raster source budgets must be positive.");
    Require(Hdf5Support::SafeFilePath(path), "Raster source path is not a permitted regular file.");
    std::unique_ptr<SourcePin> transientPin;
    if (!retained) transientPin = std::make_unique<SourcePin>(path);
    else Require(retained->pin && retained->pin->stable() && Unchanged(path, retained->original),
        "Retained raster source identity is no longer stable.");
    const Fingerprint original = retained ? retained->original : Stamp(path);
    Require(original.size >= 0 && static_cast<quint64>(original.size) <= limits.maximumFileBytes,
        "Raster source exceeds the encoded file byte budget.");
    QFile file(path);
    Require(file.open(QIODevice::ReadOnly), "Cannot open the raster source.");
    Require(file.size() == original.size && Unchanged(path, original), "Raster source changed before reading.");
    if (format == RasterSource::Format::Auto) {
        const QByteArray signature = file.peek(8);
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (signature == QByteArray::fromHex("894844460d0a1a0a") || suffix == QStringLiteral("h5") || suffix == QStringLiteral("hdf5"))
            format = RasterSource::Format::Hdf5;
        else format = suffix == QStringLiteral("asc") ? RasterSource::Format::Asc : RasterSource::Format::Z;
    }
    const QString before = retained ? retained->sourceSha256 : HashSource(file, control, limits.maximumFileBytes,
        expected ? QStringLiteral("raster_window_before_hash") : QStringLiteral("raster_inspect_before_hash"));
    Require(Unchanged(path, original), "Raster source changed while hashing.");
    if (expected) Require(before == expected->sourceSha256, "Raster source SHA-256 changed since inspection.");
    NormalizedRaster candidate;
    candidate.importOptions = options;
    if (format == RasterSource::Format::Hdf5) {
        file.close();
        Hdf5RasterMetadata metadata;
        if (!Hdf5Raster::readMetadata(path, metadata, &reason, control)) throw std::runtime_error(reason.toStdString());
        Require(static_cast<quint64>(metadata.rows) * static_cast<quint64>(metadata.columns) <= limits.maximumSourceCells,
            "HDF5 raster exceeds the logical source cell budget.");
        HdfMetadata(metadata, candidate, options);
        if (!selection.metadataOnly) {
            Hdf5RasterData window;
            const quint64 cells = static_cast<quint64>(selection.rows) * static_cast<quint64>(selection.columns);
            if (!Hdf5Raster::readWindow(path, selection.row, selection.column, selection.rows, selection.columns,
                    window, &reason, control, cells * sizeof(double))) throw std::runtime_error(reason.toStdString());
            Require(window.metadata.rows == selection.rows && window.metadata.columns == selection.columns &&
                window.metadata.georeferenced == metadata.georeferenced && window.metadata.cellSize == metadata.cellSize &&
                (!metadata.georeferenced ||
                 (window.metadata.xllCorner == metadata.xllCorner + selection.column * metadata.cellSize &&
                  window.metadata.yllCorner == metadata.yllCorner + (metadata.rows - selection.row - selection.rows) * metadata.cellSize)),
                "HDF5 window registration differs from the original source.");
            candidate.elevations = std::move(window.values);
            candidate.valid.resize(candidate.elevations.size());
            for (std::size_t index = 0; index < candidate.elevations.size(); ++index) {
                if ((index & 4095U) == 0) CheckCancelled(control);
                double& value = candidate.elevations[index];
                candidate.valid[index] = static_cast<std::uint8_t>(value != candidate.noDataValue);
                if (candidate.sourceConvention == QStringLiteral("positive_down")) value = -value;
            }
        }
        FinishNoData(candidate);
        Require(file.open(QIODevice::ReadOnly), "Cannot reopen the raster source for verification.");
    } else {
        Require(format == RasterSource::Format::Asc || format == RasterSource::Format::Z, "Unsupported raster source format.");
        Require(file.seek(0), "Cannot rewind the raster source.");
        TextReader reader(file, control, limits.maximumFileBytes);
        if (format == RasterSource::Format::Asc)
            ReadAsc(reader, candidate, options, control, limits.maximumSourceCells, static_cast<quint64>(original.size), &selection);
        else ReadZ(reader, candidate, options, control, limits.maximumSourceCells, &selection);
        Require(reader.digest() == before, "Raster source changed while parsing.");
    }
    candidate.sourceSha256 = retained ? before : HashSource(file, control, limits.maximumFileBytes,
        expected ? QStringLiteral("raster_window_verify") : QStringLiteral("raster_inspect_verify"));
    Require(candidate.sourceSha256 == before && Unchanged(path, original) && file.size() == original.size,
        "Raster source changed while being read.");
    if (expected) {
        const auto metadata = MetadataOf(candidate);
        Require(metadata.rows == expected->rows && metadata.columns == expected->columns &&
            metadata.normalizationRecord() == expected->normalizationRecord(),
            "Raster source metadata or interpretation differs from inspection.");
    }
    CheckCancelled(control);
    return candidate;
}
} // namespace

QJsonObject RasterSourceMetadata::normalizationRecord() const
{
    NormalizedRaster raster;
    raster.rows = rows; raster.columns = columns; raster.georeferenced = georeferenced;
    raster.xllCorner = xllCorner; raster.yllCorner = yllCorner; raster.cellSize = cellSize;
    raster.hasNoData = hasNoData; raster.noDataValue = noDataValue;
    raster.format = format; raster.sourceConvention = sourceConvention;
    raster.sourceSha256 = sourceSha256; raster.importOptions = importOptions;
    return raster.normalizationRecord();
}

bool RasterImportOptions::validate(QString* error) const
{
    if (error) error->clear();
    if (verticalConvention != QStringLiteral("auto") && !ResolvedConvention(verticalConvention))
        return Fail(error, QStringLiteral("Unknown raster vertical convention."));
    if (!std::isfinite(xllCorner) || !std::isfinite(yllCorner) || !std::isfinite(cellSize) ||
        cellSize <= 0 || !std::isfinite(noDataValue))
        return Fail(error, QStringLiteral("Raster import registration and NODATA must be finite; cell size must be positive."));
    return true;
}

QJsonObject RasterImportOptions::toJson() const
{
    return {{"schema_version", 1}, {"vertical_convention", verticalConvention},
        {"registration_enabled", registrationEnabled}, {"xll_corner", xllCorner},
        {"yll_corner", yllCorner}, {"cell_size", cellSize},
        {"nodata_enabled", noDataEnabled}, {"nodata_value", noDataValue}};
}

bool RasterImportOptions::fromJson(const QJsonObject& object, RasterImportOptions& output, QString* error)
{
    if (error) error->clear();
    if (!ExactKeys(object, {"schema_version", "vertical_convention", "registration_enabled", "xll_corner",
                           "yll_corner", "cell_size", "nodata_enabled", "nodata_value"}) ||
        object.value("schema_version") != QJsonValue(1) || !object.value("vertical_convention").isString() ||
        !object.value("registration_enabled").isBool() || !object.value("nodata_enabled").isBool() ||
        !FiniteField(object, "xll_corner") || !FiniteField(object, "yll_corner") ||
        !FiniteField(object, "cell_size") || !FiniteField(object, "nodata_value"))
        return Fail(error, QStringLiteral("Raster import options have an invalid schema, version or field type."));
    RasterImportOptions candidate;
    candidate.verticalConvention = object.value("vertical_convention").toString();
    candidate.registrationEnabled = object.value("registration_enabled").toBool();
    candidate.xllCorner = object.value("xll_corner").toDouble();
    candidate.yllCorner = object.value("yll_corner").toDouble();
    candidate.cellSize = object.value("cell_size").toDouble();
    candidate.noDataEnabled = object.value("nodata_enabled").toBool();
    candidate.noDataValue = object.value("nodata_value").toDouble();
    if (!candidate.validate(error)) return false;
    output = candidate;
    return true;
}

QJsonObject NormalizedRaster::normalizationRecord() const
{
    return {{"schema_version", 1}, {"format", format}, {"source_convention", sourceConvention},
        {"target_convention", "positive_up"}, {"units", "m"}, {"orientation", "north_first"},
        {"georeferenced", georeferenced}, {"xll_corner", xllCorner}, {"yll_corner", yllCorner},
        {"cell_size", cellSize}, {"has_nodata", hasNoData}, {"nodata_value", noDataValue},
        {"import_options", importOptions.toJson()}};
}

bool RasterSource::validateNormalizationRecord(const QJsonObject& object, QString* error)
{
    if (error) error->clear();
    if (QJsonDocument(object).toJson(QJsonDocument::Compact).size() > 8192 ||
        !ExactKeys(object, {"schema_version", "format", "source_convention", "target_convention", "units",
            "orientation", "georeferenced", "xll_corner", "yll_corner", "cell_size", "has_nodata",
            "nodata_value", "import_options"}) || object.value("schema_version") != QJsonValue(1) ||
        !object.value("format").isString() || !object.value("source_convention").isString() ||
        !ResolvedConvention(object.value("source_convention").toString()) ||
        object.value("target_convention") != QJsonValue("positive_up") ||
        object.value("units") != QJsonValue("m") || object.value("orientation") != QJsonValue("north_first") ||
        !object.value("georeferenced").isBool() || !object.value("has_nodata").isBool() ||
        !FiniteField(object, "xll_corner") || !FiniteField(object, "yll_corner") ||
        !FiniteField(object, "cell_size") || !FiniteField(object, "nodata_value") ||
        !object.value("import_options").isObject())
        return Fail(error, QStringLiteral("Raster normalization record has an invalid schema, version or field type."));
    const QString format = object.value("format").toString();
    if (format != QStringLiteral("asc") && format != QStringLiteral("z") && format != QStringLiteral("hdf5"))
        return Fail(error, QStringLiteral("Raster normalization record has an unknown source format."));
    const double x = object.value("xll_corner").toDouble(), y = object.value("yll_corner").toDouble();
    const double cell = object.value("cell_size").toDouble();
    if (object.value("georeferenced").toBool() ? cell <= 0 : (x != 0 || y != 0 || cell != 0))
        return Fail(error, QStringLiteral("Raster normalization record has invalid registration."));
    RasterImportOptions options;
    if (!RasterImportOptions::fromJson(object.value("import_options").toObject(), options, error)) return false;
    const bool georeferenced = object.value("georeferenced").toBool();
    const QString sourceConvention = object.value("source_convention").toString();
    const bool automaticConvention = options.verticalConvention == QStringLiteral("auto");
    if ((format == QStringLiteral("asc") && (!georeferenced ||
         (automaticConvention && sourceConvention != QStringLiteral("positive_up")))) ||
        (format == QStringLiteral("z") && (georeferenced != options.registrationEnabled ||
         (automaticConvention && sourceConvention != QStringLiteral("positive_down")))) ||
        (format == QStringLiteral("hdf5") && !object.value("has_nodata").toBool()))
        return Fail(error, QStringLiteral("Raster normalization record conflicts with its source format."));
    if ((options.verticalConvention != QStringLiteral("auto") &&
         options.verticalConvention != object.value("source_convention").toString()) ||
        (options.registrationEnabled && (!object.value("georeferenced").toBool() ||
         options.xllCorner != x || options.yllCorner != y || options.cellSize != cell)) ||
        (options.noDataEnabled && (!object.value("has_nodata").toBool() ||
         (object.value("source_convention") == QJsonValue("positive_down") ? -options.noDataValue : options.noDataValue)
             != object.value("nodata_value").toDouble())))
        return Fail(error, QStringLiteral("Raster normalization record conflicts with its import options."));
    return true;
}

bool RasterSource::read(const QString& path, NormalizedRaster& output, QString* error,
                        const RasterImportOptions& options, const LoadControl& control,
                        const RasterReadLimits& limits, Format format)
{
    if (error) error->clear();
    try {
        CheckCancelled(control);
        if (!options.validate(error)) return false;
        Require(limits.maximumCells > 0 && limits.maximumFileBytes > 0, "Raster read budgets must be positive.");
        const quint64 cellBudget = std::min(limits.maximumCells, MaximumCells);
        const quint64 fileBudget = std::min(limits.maximumFileBytes, MaximumFileBytes);
        Require(Hdf5Support::SafeFilePath(path), "Raster source path is not a permitted regular file.");
        const Fingerprint original = Stamp(path);
        Require(original.size >= 0 && static_cast<quint64>(original.size) <= fileBudget,
                "Raster source exceeds the file byte budget.");
        QFile file(path);
        Require(file.open(QIODevice::ReadOnly), "Cannot open the raster source.");
        Require(file.size() == original.size && Unchanged(path, original), "Raster source changed before reading.");
        if (format == Format::Auto) {
            const QByteArray signature = file.peek(8);
            const QString suffix = QFileInfo(path).suffix().toLower();
            if (signature == QByteArray::fromHex("894844460d0a1a0a") || suffix == QStringLiteral("h5") || suffix == QStringLiteral("hdf5"))
                format = Format::Hdf5;
            else format = suffix == QStringLiteral("asc") ? Format::Asc : Format::Z;
        }
        NormalizedRaster candidate;
        candidate.importOptions = options;
        if (format == Format::Hdf5) {
            const QString before = HashSource(file, control, fileBudget, QStringLiteral("raster_source_before_hash"));
            Require(Unchanged(path, original), "Raster source changed while hashing.");
            file.close();
            ReadHdf5(path, candidate, options, control, cellBudget);
            Require(Unchanged(path, original), "Raster source changed while being read.");
            Require(file.open(QIODevice::ReadOnly), "Cannot reopen the raster source for verification.");
            candidate.sourceSha256 = HashSource(file, control, fileBudget, QStringLiteral("raster_source_after_hash"));
            Require(candidate.sourceSha256 == before, "Raster source changed while being read.");
        } else {
            Require(format == Format::Asc || format == Format::Z, "Unsupported raster source format.");
            TextReader reader(file, control, fileBudget);
            if (format == Format::Asc)
                ReadAsc(reader, candidate, options, control, cellBudget, static_cast<quint64>(original.size));
            else ReadZ(reader, candidate, options, control, cellBudget);
            candidate.sourceSha256 = reader.digest();
            // A bounded second pass on the same descriptor also detects in-place
            // changes after a chunk was staged, even if its timestamp is restored.
            Require(HashSource(file, control, fileBudget, QStringLiteral("raster_source_verify")) == candidate.sourceSha256,
                    "Raster source changed while being read.");
        }
        CheckCancelled(control);
        Require(Unchanged(path, original) && file.size() == original.size,
                "Raster source changed while being read.");
        output = std::move(candidate);
        return true;
    } catch (const std::exception& exception) {
        return Fail(error, QString::fromUtf8(exception.what()));
    }
}

bool RasterSource::inspect(const QString& path, RasterSourceMetadata& output, QString* error,
    const RasterImportOptions& options, const LoadControl& control,
    const RasterSourceLimits& limits, Format format)
{
    if (error) error->clear();
    try {
        const auto raster = ReadBounded(path, options, control, limits, format, Selection{}, nullptr);
        auto candidate = MetadataOf(raster);
        CheckCancelled(control);
        output = std::move(candidate);
        return true;
    } catch (const std::exception& exception) { return Fail(error, QString::fromUtf8(exception.what())); }
}

namespace {
bool ReadSessionWindow(const QString& path, const RasterSourceMetadata& expected,
    int startRow, int startColumn, int rows, int columns, NormalizedRasterWindow& output,
    QString* error, const LoadControl& control, const RasterSourceLimits& sourceLimits,
    const RasterWindowLimits& windowLimits, const RetainedRead* retained)
{
    if (error) error->clear();
    try {
        CheckCancelled(control);
        Require(expected.rows > 0 && expected.columns > 0 &&
            RasterSource::validateNormalizationRecord(expected.normalizationRecord(), error), "Raster source descriptor is invalid.");
        Require(startRow >= 0 && startColumn >= 0 && rows > 0 && columns > 0 &&
            startRow < expected.rows && startColumn < expected.columns &&
            rows <= expected.rows - startRow && columns <= expected.columns - startColumn,
            "Raster window is outside the original source extent.");
        const quint64 cells = static_cast<quint64>(rows) * static_cast<quint64>(columns);
        Require(windowLimits.maximumCells > 0 && windowLimits.maximumDecodedBytes > 0 &&
            cells <= windowLimits.maximumCells &&
            cells <= windowLimits.maximumDecodedBytes / (sizeof(double) + sizeof(std::uint8_t)),
            "Raster window exceeds its selected-cell or decoded values-and-mask byte budget.");
        Require(cells <= std::vector<double>{}.max_size() && cells <= std::vector<std::uint8_t>{}.max_size(),
            "Raster window exceeds the supported allocation.");
        const Selection selection{false, startRow, startColumn, rows, columns};
        RasterSource::Format format = RasterSource::Format::Auto;
        if (expected.format == QStringLiteral("asc")) format = RasterSource::Format::Asc;
        else if (expected.format == QStringLiteral("z")) format = RasterSource::Format::Z;
        else if (expected.format == QStringLiteral("hdf5")) format = RasterSource::Format::Hdf5;
        auto raster = ReadBounded(path, expected.importOptions, control, sourceLimits, format, selection, &expected, retained);
        Require(raster.elevations.size() == cells && raster.valid.size() == cells,
            "Raster window does not contain the exact selected source cells.");
        NormalizedRasterWindow candidate;
        candidate.source = MetadataOf(raster);
        candidate.startRow = startRow; candidate.startColumn = startColumn;
        candidate.rows = rows; candidate.columns = columns;
        candidate.elevations = std::move(raster.elevations); candidate.valid = std::move(raster.valid);
        CheckCancelled(control);
        output = std::move(candidate);
        return true;
    } catch (const std::exception& exception) { return Fail(error, QString::fromUtf8(exception.what())); }
}
} // namespace

bool RasterSource::readWindow(const QString& path, const RasterSourceMetadata& expected,
    int startRow, int startColumn, int rows, int columns, NormalizedRasterWindow& output,
    QString* error, const LoadControl& control, const RasterSourceLimits& sourceLimits,
    const RasterWindowLimits& windowLimits)
{
    return ReadSessionWindow(path, expected, startRow, startColumn, rows, columns,
        output, error, control, sourceLimits, windowLimits, nullptr);
}

struct RasterSessionBackend::State
{
    explicit State(QString locator) : path(std::move(locator)), pin(path), original(Stamp(path)) {}
    QString path;
    SourcePin pin;
    Fingerprint original;
    RasterSourceMetadata metadata;
};

RasterSessionBackend::RasterSessionBackend(std::unique_ptr<State> state) : state_(std::move(state)) {}
RasterSessionBackend::~RasterSessionBackend() = default;

namespace {
bool RasterSessionWorkerThread(QString* error)
{
    const auto* application = QCoreApplication::instance();
    return !application || QThread::currentThread() != application->thread() ||
        Fail(error, QStringLiteral("Native raster sessions may only access files on the source worker."));
}
} // namespace

std::unique_ptr<RasterSessionBackend> RasterSessionBackend::open(const QString& path,
    const RasterImportOptions& options, const LoadControl& control, QString* error)
{
    if (error) error->clear();
#ifndef Q_OS_WIN
    Q_UNUSED(path); Q_UNUSED(options); Q_UNUSED(control);
    Fail(error, QStringLiteral("Retained immutable raster sessions require the verified Windows native pin implementation."));
    return {};
#else
    if (!RasterSessionWorkerThread(error)) return {};
    try {
        CheckCancelled(control);
        Require(Hdf5Support::SafeFilePath(path), "Raster source path is not an admitted ordinary file.");
        auto state = std::make_unique<State>(QFileInfo(path).absoluteFilePath());
        if (!RasterSource::inspect(state->path, state->metadata, error, options, control)) return {};
        Require(state->pin.stable() && Unchanged(state->path, state->original),
            "Raster source changed during retained-session admission.");
        CheckCancelled(control);
        return std::unique_ptr<RasterSessionBackend>(new RasterSessionBackend(std::move(state)));
    } catch (const std::exception& exception) {
        Fail(error, QString::fromUtf8(exception.what())); return {};
    }
#endif
}

const RasterSourceMetadata& RasterSessionBackend::metadata() const { return state_->metadata; }
quint64 RasterSessionBackend::encodedBytes() const { return static_cast<quint64>(state_->original.size); }

bool RasterSessionBackend::verify(QString* error) const
{
    if (!RasterSessionWorkerThread(error)) return false;
    return (state_->pin.stable() && Unchanged(state_->path, state_->original)) ||
        Fail(error, QStringLiteral("Retained raster source identity is no longer stable; reopen/repair the source."));
}

bool RasterSessionBackend::readWindow(int row, int column, int rows, int columns,
    NormalizedRasterWindow& output, const LoadControl& control, QString* error)
{
    if (error) error->clear();
    if (!verify(error) || control.isCancelled()) return false;
    const RetainedRead retained{&state_->pin, state_->original, state_->metadata.sourceSha256};
    return ReadSessionWindow(state_->path, state_->metadata, row, column, rows, columns,
        output, error, control, RasterSourceLimits{}, RasterWindowLimits{}, &retained);
}
