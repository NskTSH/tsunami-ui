#pragma once

#include "model/LoadControl.h"
#include "model/NativeFilePath.h"

#include <hdf5.h>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStorageInfo>
#include <algorithm>
#include <chrono>
#include <limits>
#include <mutex>
#include <utility>

// Shared policy for the data-only HDF5 readers. Do not call HDF5 outside Guard:
// initialization and process-wide plugin policy must precede every file open.
namespace Hdf5Support {

class Id
{
public:
    Id() = default;
    Id(hid_t value, herr_t (*closer)(hid_t)) : value_(value), closer_(closer) {}
    ~Id() { close(); }
    Id(const Id&) = delete;
    Id& operator=(const Id&) = delete;
    Id(Id&& other) noexcept : value_(std::exchange(other.value_, -1)), closer_(other.closer_) {}
    Id& operator=(Id&& other) noexcept
    {
        if (this != &other) { close(); value_ = std::exchange(other.value_, -1); closer_ = other.closer_; }
        return *this;
    }
    hid_t get() const { return value_; }
    explicit operator bool() const { return value_ >= 0; }
    bool close()
    {
        const hid_t value = std::exchange(value_, -1);
        return value < 0 || (closer_ && closer_(value) >= 0);
    }
private:
    hid_t value_ = -1;
    herr_t (*closer_)(hid_t) = nullptr;
};

inline std::recursive_timed_mutex& Mutex() { static std::recursive_timed_mutex value; return value; }

class Guard
{
public:
    explicit Guard(const LoadControl& control = {}) : lock_(Mutex(), std::defer_lock)
    {
        // A second worker must be cancellable even while another operation
        // owns HDF5 for a large project. Never enter the library without the
        // lock; recursive acquisition on the owning thread remains supported.
        if (control.isCancelled()) return;
        while (!lock_.try_lock_for(std::chrono::milliseconds(10)))
            if (control.isCancelled()) return;
        if (control.isCancelled()) return;
        static const bool initialized = [] {
            // H5open inspects driver/VOL configuration before the plugin mask
            // can be set. Reject an ambient custom connector before that first
            // call; do not change the process environment while workers run.
            const QByteArray connector = qgetenv("HDF5_VOL_CONNECTOR").trimmed();
            if ((!connector.isEmpty() && connector != "native") ||
                !qgetenv("HDF5_DRIVER").trimmed().isEmpty() ||
                !qgetenv("HDF5_DRIVER_CONFIG").trimmed().isEmpty()) return false;
            return H5open() >= 0 && H5PLset_loading_state(0) >= 0;
        }();
        ready_ = initialized && H5Eget_auto2(H5E_DEFAULT, &printer_, &printerData_) >= 0;
        if (ready_) H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
    }
    ~Guard() { if (ready_) H5Eset_auto2(H5E_DEFAULT, printer_, printerData_); }
    bool ready() const { return ready_; }
private:
    std::unique_lock<std::recursive_timed_mutex> lock_;
    H5E_auto2_t printer_ = nullptr;
    void* printerData_ = nullptr;
    bool ready_ = false;
};

inline bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }

inline bool Sensitive(const QString& path)
{
    for (const auto& part : QDir::fromNativeSeparators(path).split('/', Qt::SkipEmptyParts)) {
        const QString lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower == QStringLiteral(".env") ||
            lower.startsWith(QStringLiteral(".env.")) || lower.endsWith(QStringLiteral(".pfx")) ||
            lower.endsWith(QStringLiteral(".key")) || lower.endsWith(QStringLiteral(".pem"))) return true;
    }
    return false;
}

inline bool NoLinks(const QString& path)
{
    QString current = QFileInfo(path).absoluteFilePath();
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const QString parent = info.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}

inline bool SafeFilePath(const QString& path, bool writable = false)
{
    const QFileInfo info(path);
    const QString absolute = QDir::fromNativeSeparators(info.absoluteFilePath());
    return !path.isEmpty() && !Sensitive(absolute) && NoLinks(path) &&
        (!writable || !absolute.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive)) &&
        (writable ? info.absoluteDir().exists() && (!info.exists() || info.isFile()) : info.isFile());
}

inline bool SafeEntry(const QString& path, QSet<QString>& names, QSet<QString>& directories)
{
    if (path.isEmpty() || path.toUtf8().size() >= 512 || path.startsWith('/') ||
        path.endsWith('/') || path.contains('\\') || path.contains(':') ||
        path != path.normalized(QString::NormalizationForm_C) || Sensitive(path)) return false;
    for (const QChar character : path)
        if (character.unicode() < 32 || character.unicode() == 127) return false;
    const auto parts = path.split('/');
    if (parts.size() > 16) return false;
    static const QRegularExpression reserved(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
        QRegularExpression::CaseInsensitiveOption);
    for (const auto& part : parts)
        if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral("..") ||
            part.endsWith('.') || part.endsWith(' ') || reserved.match(part).hasMatch()) return false;
    const QString folded = path.toCaseFolded();
    if (names.contains(folded) || directories.contains(folded)) return false;
    QString prefix;
    for (qsizetype index = 0; index + 1 < parts.size(); ++index) {
        prefix += (prefix.isEmpty() ? QString() : QStringLiteral("/")) + parts[index].toCaseFolded();
        if (names.contains(prefix)) return false;
        directories.insert(prefix);
    }
    names.insert(folded);
    return true;
}

inline bool HasDiskReserve(const QString& path, quint64 additionalBytes = 0)
{
    constexpr quint64 Reserve = 64ULL * 1024 * 1024;
    const QFileInfo target(path);
    QStorageInfo volume(target.isDir() ? target.absoluteFilePath() : target.absolutePath());
    return volume.isValid() && volume.isReady() && volume.bytesAvailable() >= 0 &&
        additionalBytes <= std::numeric_limits<quint64>::max() - Reserve &&
        static_cast<quint64>(volume.bytesAvailable()) >= Reserve + additionalBytes;
}

inline Id FileAccess()
{
    Id result(H5Pcreate(H5P_FILE_ACCESS), H5Pclose);
    if (!result || H5Pset_fapl_sec2(result.get()) < 0 ||
        H5Pset_vol(result.get(), H5VL_NATIVE, nullptr) < 0 ||
        H5Pset_cache(result.get(), 0, 521, 64 * 1024, 0.75) < 0) return {};
    return result;
}

inline bool IsHdf5(const QString& path)
{
    if (!SafeFilePath(path)) return false;
    QFile file(path);
    // Our schemas do not use an HDF5 user block. Detection never calls HDF5.
    return file.open(QIODevice::ReadOnly) && file.read(8) == QByteArray::fromHex("894844460d0a1a0a");
}

// Open only explicitly named hard links, never a soft/external/user-defined link.
inline Id OpenLocalDataset(hid_t file, const QByteArray& path)
{
    const QList<QByteArray> parts = path.split('/');
    QByteArray prefix;
    for (const auto& part : parts) {
        if (part.isEmpty()) continue;
        prefix += '/' + part;
        H5L_info2_t info{};
        if (H5Lget_info2(file, prefix.constData(), &info, H5P_DEFAULT) < 0 || info.type != H5L_TYPE_HARD) return {};
    }
    return Id(H5Dopen2(file, path.constData(), H5P_DEFAULT), H5Dclose);
}

inline bool LocalStorage(hid_t dataset, quint64 maximumChunkBytes)
{
    Id properties(H5Dget_create_plist(dataset), H5Pclose);
    Id type(H5Dget_type(dataset), H5Tclose);
    if (!properties || !type || H5Pget_external_count(properties.get()) != 0) return false;
    const auto layout = H5Pget_layout(properties.get());
    if (layout != H5D_CONTIGUOUS && layout != H5D_CHUNKED && layout != H5D_COMPACT) return false;
    if (layout == H5D_CHUNKED) {
        hsize_t chunks[2]{};
        const int rank = H5Pget_chunk(properties.get(), 2, chunks);
        if (rank < 1 || rank > 2) return false;
        quint64 bytes = static_cast<quint64>(H5Tget_size(type.get()));
        if (!bytes) return false;
        for (int index = 0; index < rank; ++index) {
            if (chunks[index] == 0 || chunks[index] > maximumChunkBytes / bytes) return false;
            bytes *= chunks[index];
        }
    }
    const int filters = H5Pget_nfilters(properties.get());
    if (filters < 0 || filters > 3) return false;
    for (int index = 0; index < filters; ++index) {
        const H5Z_filter_t filter = H5Pget_filter2(properties.get(), static_cast<unsigned>(index),
            nullptr, nullptr, nullptr, 0, nullptr, nullptr);
        if (filter != H5Z_FILTER_DEFLATE && filter != H5Z_FILTER_SHUFFLE && filter != H5Z_FILTER_FLETCHER32) return false;
    }
    return true;
}

// HDF5 writes to a private same-directory temporary file. Close every HDF5
// handle before copying it through QSaveFile's atomic replacement boundary.
inline bool CommitTemporary(const QString& source, const QString& destination,
                            QString* error, const LoadControl& control)
{
    if (!SafeFilePath(source) || !SafeFilePath(destination, true))
        return Fail(error, QStringLiteral("HDF5 destination is unavailable or unsafe."));
    QFile input(source);
    QSaveFile output(destination);
    output.setDirectWriteFallback(false);
    if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly))
        return Fail(error, QStringLiteral("Cannot publish HDF5 file atomically."));
    const qint64 expected = input.size();
    if (expected < 0 || static_cast<quint64>(expected) > 72ULL * 1024 * 1024 * 1024)
        return Fail(error, QStringLiteral("HDF5 file exceeds the physical file size limit."));
    qint64 copied = 0;
    while (copied < expected) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 operation cancelled."));
        const qint64 wanted = std::min(LoadIo::ChunkBytes, expected - copied);
        if (!HasDiskReserve(destination, static_cast<quint64>(wanted)))
            return Fail(error, QStringLiteral("Insufficient free space to publish HDF5 with its disk reserve."));
        const QByteArray bytes = input.read(wanted);
        if (bytes.isEmpty() || output.write(bytes) != bytes.size())
            return Fail(error, QStringLiteral("Cannot copy the completed HDF5 file."));
        copied += bytes.size();
        control.report({QStringLiteral("hdf5_atomic_publish"), destination,
            static_cast<quint64>(copied), static_cast<quint64>(expected), 0, 0});
    }
    if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 operation cancelled."));
    if (!HasDiskReserve(destination, 0))
        return Fail(error, QStringLiteral("Insufficient free space to commit HDF5 with its disk reserve."));
    if (input.error() != QFile::NoError || input.size() != expected || !input.read(1).isEmpty() || !output.commit())
        return Fail(error, QStringLiteral("Cannot commit the completed HDF5 file."));
    return true;
}

} // namespace Hdf5Support
