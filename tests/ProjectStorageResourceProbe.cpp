// Opt-in Windows console resource probe. This is deliberately not a small unit
// fixture: nominal writes 704 MB of result text, large writes 2.464 GB. Every
// measured case runs in a fresh process; fixture creation cannot pollute its OS
// lifetime high-water counters. Only the small JSON report survives cleanup.
#include "model/Hdf5ProjectArchive.h"
#include "model/ProjectStorage.h"
#include "model/ResultDataset.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QRegularExpression>
#include <QRecursiveMutex>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>
#include <psapi.h>
#include <aclapi.h>
#include <sddl.h>
#include <winioctl.h>
#endif

namespace {
constexpr quint64 MiB = 1024ULL * 1024ULL;
constexpr quint64 GiB = 1024ULL * MiB;
constexpr int Rows = 1000;
constexpr int Columns = 1000;
constexpr int TokenBytes = 22; // 21-character finite decimal plus one separator.
constexpr quint64 FrameBytes = static_cast<quint64>(Rows) * Columns * sizeof(double);
constexpr quint64 CacheBudget = 32 * MiB;
constexpr quint64 MaximumFrameBytes = 16 * MiB;
constexpr quint64 MaximumExtraMemory = 256 * MiB;
constexpr quint64 CancelAfterBytes = 64 * MiB;
constexpr qint64 MaximumCancelMilliseconds = 2000;
constexpr qint64 MaximumHeartbeatGapMilliseconds = 500;
constexpr quint64 ClosedMountAllowance = 64 * 1024;
constexpr int RepeatOpenCount = 5;
constexpr qint64 MaximumSmallDocument = 1024 * 1024;
constexpr int MaximumDiskSnapshotAttempts = 8;
const QString SourceName = QStringLiteral("\u0438\u0441\u0445\u043e\u0434\u043d\u044b\u0435_\u6d77");
const QString MovedSourceName = QStringLiteral("\u043f\u0435\u0440\u0435\u043d\u0435\u0441\u0451\u043d\u043d\u044b\u0435_\u6ce2");
const QString OwnerFilename = QStringLiteral("probe-owner.json");
const QString FixtureFilename = QStringLiteral("fixture.json");
const QString RunId = QStringLiteral("project-resource-fixture");

struct Failure {
    QString message;
    quint32 nativeError = 0;
    bool namespaceChanged = false;
};

void Require(const bool condition, const QString& message)
{
    if (!condition) throw Failure{message};
}

QString Absolute(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool Below(const QString& path, const QString& root)
{
    return Absolute(path).startsWith(Absolute(root) + QLatin1Char('/'), Qt::CaseInsensitive);
}

// Check spelling and every existing ancestor before opening any path. Do not
// canonicalize first: that would follow a junction before we rejected it.
bool SafePath(const QString& path, QString& error, quint32* nativeError = nullptr)
{
    if (nativeError) *nativeError = 0;
    const QString absolute = QDir::fromNativeSeparators(Absolute(path));
    if (!QDir::isAbsolutePath(path) || absolute.startsWith(QStringLiteral("//")) ||
        !QRegularExpression(QStringLiteral("^[A-VX-Za-vx-z]:/")).match(absolute).hasMatch()) {
        error = QStringLiteral("Only an explicit local absolute path outside W: is permitted: %1").arg(path);
        return false;
    }
    const QStringList parts = absolute.mid(3).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QString ancestor = absolute.left(3);
    for (const auto& part : parts) {
        const QString lower = part.toLower();
        if (lower == QStringLiteral("secrets") || lower == QStringLiteral("secret") ||
            lower == QStringLiteral(".env") || lower.startsWith(QStringLiteral(".env.")) ||
            lower.endsWith(QStringLiteral(".pem")) || lower.endsWith(QStringLiteral(".key")) ||
            lower.endsWith(QStringLiteral(".pfx")) || lower.contains(QLatin1Char(':')) ||
            lower.endsWith(QLatin1Char('.')) || lower.endsWith(QLatin1Char(' '))) {
            error = QStringLiteral("Secret/device/ambiguous path is forbidden: %1").arg(path);
            return false;
        }
        ancestor = QDir(ancestor).filePath(part);
#ifdef Q_OS_WIN
        const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(ancestor.utf16()));
        const DWORD code = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            error = QStringLiteral("Symlink/junction/reparse ancestor is forbidden: %1").arg(ancestor);
            return false;
        }
        if (attributes == INVALID_FILE_ATTRIBUTES && code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND) {
            if (nativeError) *nativeError = code;
            error = QStringLiteral("Cannot inspect path attributes: %1 (Win32 %2)").arg(ancestor).arg(code);
            return false;
        }
#else
        const QFileInfo info(ancestor);
        if (info.isSymLink()) { error = QStringLiteral("Symlink ancestor is forbidden."); return false; }
#endif
    }
    return true;
}

void CheckPath(const QString& path)
{
    QString error;
    quint32 nativeError = 0;
    if (!SafePath(path, error, &nativeError)) throw Failure{error, nativeError};
}

QByteArray ReadSmall(const QString& path, const qint64 maximum = MaximumSmallDocument)
{
    CheckPath(path);
    QFile file(path);
    Require(file.open(QIODevice::ReadOnly) && file.size() >= 0 && file.size() <= maximum,
            QStringLiteral("Cannot read bounded metadata: %1").arg(path));
    const QByteArray bytes = file.read(maximum + 1);
    Require(file.error() == QFile::NoError && bytes.size() <= maximum && file.atEnd(),
            QStringLiteral("Oversized or unreadable metadata: %1").arg(path));
    return bytes;
}

QJsonObject ReadJson(const QString& path)
{
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(ReadSmall(path), &parse);
    Require(parse.error == QJsonParseError::NoError && document.isObject(),
            QStringLiteral("Invalid metadata JSON: %1").arg(path));
    return document.object();
}

void WriteNew(const QString& path, const QByteArray& bytes)
{
    CheckPath(path);
    Require(QDir().mkpath(QFileInfo(path).absolutePath()), QStringLiteral("Cannot create output parent."));
    QFile file(path);
    Require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly),
            QStringLiteral("Output exists or cannot be created: %1").arg(path));
    Require(file.write(bytes) == bytes.size() && file.flush(), file.errorString());
}

void WriteJson(const QString& path, const QJsonObject& object)
{
    WriteNew(path, QJsonDocument(object).toJson(QJsonDocument::Indented));
}

QString Hash(const QString& path, const LoadControl& control = {})
{
    CheckPath(path);
    QFile file(path);
    Require(file.open(QIODevice::ReadOnly | QIODevice::Unbuffered), file.errorString());
    const QString result = LoadIo::HashFile(file, control, QStringLiteral("probe_hash_verify"));
    Require(!result.isEmpty(), QStringLiteral("Hash verification failed: %1").arg(path));
    return result;
}

struct DiskUsage {
    quint64 logical = 0;
    quint64 allocated = 0;
    quint64 files = 0;
    quint64 snapshotRetries = 0;
    quint32 lastRetryNativeError = 0;
    quint64 directoryBatches = 0;
    quint64 relativeOpens = 0;
    quint64 namespaceQueries = 0;
    quint64 allocationQueries = 0;
};

void ObserveDiskPeak(DiskUsage& peak, const DiskUsage& value)
{
    peak.logical = std::max(peak.logical, value.logical);
    peak.allocated = std::max(peak.allocated, value.allocated);
    peak.files = std::max(peak.files, value.files);
}

void ObserveDiskWork(DiskUsage& total, const DiskUsage& value)
{
    total.directoryBatches += value.directoryBatches;
    total.relativeOpens += value.relativeOpens;
    total.namespaceQueries += value.namespaceQueries;
    total.allocationQueries += value.allocationQueries;
}

#ifdef Q_OS_WIN
// Hold the admitted namespace, rather than re-resolving every textual ancestor
// for every entry. Relative opens never follow a reparse point, and all handles
// permit concurrent reads, writes and deletion. A moved directory invalidates
// the snapshot before its next file is counted; all handles unwind on retry.
class DiskHandle {
public:
    explicit DiskHandle(HANDLE value = INVALID_HANDLE_VALUE) : value_(value) {}
    ~DiskHandle() { if (valid()) CloseHandle(value_); }
    DiskHandle(const DiskHandle&) = delete;
    DiskHandle& operator=(const DiskHandle&) = delete;
    DiskHandle(DiskHandle&& other) noexcept : value_(other.release()) {}
    DiskHandle& operator=(DiskHandle&& other) noexcept
    {
        if (this != &other) { if (valid()) CloseHandle(value_); value_ = other.release(); }
        return *this;
    }
    bool valid() const { return value_ != INVALID_HANDLE_VALUE && value_ != nullptr; }
    HANDLE get() const { return value_; }
private:
    HANDLE release() { const HANDLE value = value_; value_ = INVALID_HANDLE_VALUE; return value; }
    HANDLE value_;
};

using DiskNtCreateFile = NTSTATUS (NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES,
    PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
using DiskStatusToError = ULONG (WINAPI*)(NTSTATUS);

template<class Function>
Function DiskNativeFunction(const char* name)
{
    const FARPROC address = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name);
    Require(address != nullptr, QStringLiteral("Required native sampler API is unavailable: %1").arg(QString::fromLatin1(name)));
    static_assert(sizeof(Function) == sizeof(address));
    Function function = nullptr;
    std::memcpy(&function, &address, sizeof(function));
    return function;
}

bool DiskMissing(const DWORD code) { return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND; }

void DiskNativeFailure(const QString& operation, const QString& path, const DWORD code)
{
    throw Failure{QStringLiteral("%1: %2 (Win32 %3)").arg(operation, path).arg(code), code};
}

void DiskLeaf(const QString& leaf, const QString& path)
{
    const QString lower = leaf.toLower();
    Require(!leaf.isEmpty() && leaf != QStringLiteral(".") && leaf != QStringLiteral("..") &&
        !leaf.contains(QLatin1Char('/')) && !leaf.contains(QLatin1Char('\\')) && !leaf.contains(QChar::Null) &&
        lower != QStringLiteral("secrets") && lower != QStringLiteral("secret") && lower != QStringLiteral(".env") &&
        !lower.startsWith(QStringLiteral(".env.")) && !lower.endsWith(QStringLiteral(".pem")) &&
        !lower.endsWith(QStringLiteral(".key")) && !lower.endsWith(QStringLiteral(".pfx")) &&
        !lower.contains(QLatin1Char(':')) && !lower.endsWith(QLatin1Char('.')) && !lower.endsWith(QLatin1Char(' ')) &&
        leaf.size() <= static_cast<qsizetype>(std::numeric_limits<USHORT>::max() / sizeof(wchar_t)),
        QStringLiteral("Secret/device/ambiguous sampled leaf is forbidden: %1").arg(path));
}

DiskHandle DiskOpenRelative(const HANDLE parent, const QString& leaf, const QString& path,
                            const bool listDirectory, DiskUsage& usage)
{
    DiskLeaf(leaf, path);
    UNICODE_STRING name{};
    name.Length = static_cast<USHORT>(leaf.size() * sizeof(wchar_t));
    name.MaximumLength = name.Length;
    name.Buffer = reinterpret_cast<PWSTR>(const_cast<ushort*>(leaf.utf16()));
    OBJECT_ATTRIBUTES attributes{};
    attributes.Length = static_cast<ULONG>(sizeof(attributes));
    attributes.RootDirectory = parent;
    attributes.ObjectName = &name;
    attributes.Attributes = 0x00000040UL; // OBJ_CASE_INSENSITIVE
    IO_STATUS_BLOCK statusBlock{};
    HANDLE result = INVALID_HANDLE_VALUE;
    static const auto createFile = DiskNativeFunction<DiskNtCreateFile>("NtCreateFile");
    static const auto statusToError = DiskNativeFunction<DiskStatusToError>("RtlNtStatusToDosError");
    constexpr ULONG openExisting = 1; // FILE_OPEN
    constexpr ULONG openReparsePoint = 0x00200000UL; // FILE_OPEN_REPARSE_POINT
    constexpr ULONG synchronousNonAlert = 0x00000020UL; // FILE_SYNCHRONOUS_IO_NONALERT
    constexpr ULONG directoryFile = 0x00000001UL; // FILE_DIRECTORY_FILE
    ++usage.relativeOpens;
    const NTSTATUS status = createFile(&result, FILE_READ_ATTRIBUTES | SYNCHRONIZE |
        (listDirectory ? FILE_LIST_DIRECTORY : 0), &attributes, &statusBlock, nullptr, 0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, openExisting,
        openReparsePoint | synchronousNonAlert | (listDirectory ? directoryFile : 0), nullptr, 0);
    if (status < 0) {
        const DWORD code = statusToError(status);
        if (DiskMissing(code)) return DiskHandle{};
        DiskNativeFailure(QStringLiteral("Cannot open relative sampled entry"), path, code);
    }
    return DiskHandle(result);
}

FILE_ATTRIBUTE_TAG_INFO DiskAttributes(const HANDLE handle, const QString& path)
{
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &attributes, sizeof(attributes))) {
        const DWORD code = GetLastError();
        if (DiskMissing(code)) throw Failure{QStringLiteral("Sampled handle disappeared during attribute validation."), code, true};
        DiskNativeFailure(QStringLiteral("Cannot inspect sampled handle attributes"), path, code);
    }
    Require((attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0,
            QStringLiteral("Reparse sampled entry is forbidden: %1").arg(path));
    return attributes;
}

QString DiskHandlePath(const HANDLE handle, const QString& path, DiskUsage& usage)
{
    ++usage.namespaceQueries;
    std::array<wchar_t, 512> local{};
    DWORD length = GetFinalPathNameByHandleW(handle, local.data(), static_cast<DWORD>(local.size()),
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length == 0) {
        const DWORD code = GetLastError();
        if (DiskMissing(code)) throw Failure{QStringLiteral("Sampled directory disappeared during namespace validation."), code, true};
        DiskNativeFailure(QStringLiteral("Cannot validate sampled directory namespace"), path, code);
    }
    QString result;
    if (length >= local.size()) {
        Require(length <= 32768, QStringLiteral("Oversized sampled directory namespace."));
        std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1);
        length = GetFinalPathNameByHandleW(handle, buffer.data(), static_cast<DWORD>(buffer.size()),
            FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (length == 0) {
            const DWORD code = GetLastError();
            if (DiskMissing(code)) throw Failure{QStringLiteral("Sampled directory disappeared during namespace validation."), code, true};
            DiskNativeFailure(QStringLiteral("Cannot validate sampled directory namespace"), path, code);
        }
        Require(length < buffer.size(), QStringLiteral("Unstable sampled directory namespace."));
        result = QString::fromWCharArray(buffer.data(), static_cast<qsizetype>(length));
    } else {
        result = QString::fromWCharArray(local.data(), static_cast<qsizetype>(length));
    }
    result = QDir::fromNativeSeparators(result);
    while (result.endsWith(QLatin1Char('/'))) result.chop(1);
    return result;
}

void DiskValidateDirectory(const HANDLE handle, const QString& expected, const QString& path, DiskUsage& usage)
{
    const auto attributes = DiskAttributes(handle, path);
    Require((attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
            QStringLiteral("Sampled directory handle changed type: %1").arg(path));
    if (DiskHandlePath(handle, path, usage).compare(expected, Qt::CaseInsensitive) != 0)
        throw Failure{QStringLiteral("Sampled directory moved or changed namespace: %1").arg(path), 0, true};
}

FILE_STANDARD_INFO DiskStandard(const HANDLE handle, const QString& path, DiskUsage& usage)
{
    FILE_STANDARD_INFO standard{};
    ++usage.allocationQueries;
    if (!GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard)))
        DiskNativeFailure(QStringLiteral("Cannot obtain sampled file allocation size"), path, GetLastError());
    if (standard.DeletePending)
        DiskNativeFailure(QStringLiteral("Sampled entry is delete-pending"), path, ERROR_DELETE_PENDING);
    Require(standard.EndOfFile.QuadPart >= 0 && standard.AllocationSize.QuadPart >= 0,
            QStringLiteral("Invalid sampled file allocation size: %1").arg(path));
    return standard;
}

bool DiskSameFile(const HANDLE left, const HANDLE right, const QString& path)
{
    BY_HANDLE_FILE_INFORMATION first{}, second{};
    if (!GetFileInformationByHandle(left, &first) || !GetFileInformationByHandle(right, &second))
        DiskNativeFailure(QStringLiteral("Cannot validate sampled directory identity"), path, GetLastError());
    return first.dwVolumeSerialNumber == second.dwVolumeSerialNumber &&
        first.nFileIndexHigh == second.nFileIndexHigh && first.nFileIndexLow == second.nFileIndexLow;
}

struct DiskDirectory {
    DiskHandle handle;
    QString path;
    QString expected;
    // Heap storage is aligned for FILE_ID_BOTH_DIR_INFO and bounded per depth.
    std::vector<quint64> buffer = std::vector<quint64>(64 * 1024 / sizeof(quint64));
    DWORD offset = 0;
    bool buffered = false;
};

void ScanDiskWindows(const QString& root, DiskUsage& usage, const std::function<void(const QString&)>& beforeInspect)
{
    // The lexical/ancestor admission remains strict; retained relative handles
    // close its check/open race without repeating an O(depth) string walk for
    // every file. No process-global ancestor cache or enumeration sizes are used.
    CheckPath(root);
    const QString absolute = QDir::fromNativeSeparators(Absolute(root));
    const QString drive = absolute.left(3);
    DiskHandle driveHandle(CreateFileW(reinterpret_cast<LPCWSTR>(drive.utf16()),
        FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!driveHandle.valid()) DiskNativeFailure(QStringLiteral("Cannot hold sampled drive root"), drive, GetLastError());
    DiskAttributes(driveHandle.get(), drive);
    std::vector<DiskHandle> ancestors;
    ancestors.push_back(std::move(driveHandle));
    QString parentPath = drive;
    QString expected = DiskHandlePath(ancestors.back().get(), drive, usage);
    const QStringList parts = absolute.mid(3).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        const QString path = QDir(parentPath).filePath(part);
        DiskHandle child = DiskOpenRelative(ancestors.back().get(), part, path, false, usage);
        if (!child.valid()) return;
        const auto attributes = DiskAttributes(child.get(), path);
        // A missing or non-directory root has no enumerable descendants, as in
        // the former QDirIterator implementation. Unsafe reparse roots still
        // fail above, before this absence check.
        if ((attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) return;
        DiskValidateDirectory(ancestors.back().get(), expected, parentPath, usage);
        const QString childExpected = DiskHandlePath(child.get(), path, usage);
        const QString prefix = expected + QLatin1Char('/');
        if (!childExpected.startsWith(prefix, Qt::CaseInsensitive) || childExpected.mid(prefix.size()).contains(QLatin1Char('/')))
            throw Failure{QStringLiteral("Sampled root ancestor moved during admission: %1").arg(path), 0, true};
        DiskLeaf(childExpected.mid(prefix.size()), path);
        expected = childExpected;
        parentPath = path;
        ancestors.push_back(std::move(child));
    }
    // Re-open the admitted root with directory-enumeration rights. Identity is
    // compared while both handles are retained; a replacement is never followed.
    DiskHandle scanRoot;
    if (parts.isEmpty()) {
        scanRoot = DiskHandle(CreateFileW(reinterpret_cast<LPCWSTR>(drive.utf16()),
            FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY | SYNCHRONIZE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!scanRoot.valid()) DiskNativeFailure(QStringLiteral("Cannot enumerate sampled root"), drive, GetLastError());
    } else {
        scanRoot = DiskOpenRelative(ancestors[ancestors.size() - 2].get(), parts.back(), absolute, true, usage);
        if (!scanRoot.valid()) return;
    }
    DiskAttributes(scanRoot.get(), absolute);
    if (!DiskSameFile(ancestors.back().get(), scanRoot.get(), absolute))
        throw Failure{QStringLiteral("Sampled root was replaced during admission."), 0, true};
    DiskValidateDirectory(scanRoot.get(), expected, absolute, usage);
    std::vector<DiskDirectory> stack;
    stack.push_back({std::move(scanRoot), absolute, expected});
    while (!stack.empty()) {
        auto& directory = stack.back();
        if (!directory.buffered) {
            ++usage.directoryBatches;
            if (!GetFileInformationByHandleEx(directory.handle.get(), FileIdBothDirectoryInfo,
                directory.buffer.data(), static_cast<DWORD>(directory.buffer.size() * sizeof(quint64)))) {
                const DWORD code = GetLastError();
                if (DiskMissing(code)) throw Failure{QStringLiteral("Sampled directory disappeared during enumeration."), code, true};
                if (code != ERROR_NO_MORE_FILES)
                    DiskNativeFailure(QStringLiteral("Cannot enumerate sampled directory handle"), directory.path, code);
                DiskStandard(directory.handle.get(), directory.path, usage);
                DiskValidateDirectory(directory.handle.get(), directory.expected, directory.path, usage);
                stack.pop_back();
                continue;
            }
            directory.offset = 0;
            directory.buffered = true;
        }
        const size_t capacity = directory.buffer.size() * sizeof(quint64);
        constexpr size_t nameOffset = offsetof(FILE_ID_BOTH_DIR_INFO, FileName);
        Require(directory.offset <= capacity && capacity - directory.offset >= nameOffset,
                QStringLiteral("Malformed native directory enumeration record."));
        const auto* entry = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(
            reinterpret_cast<const unsigned char*>(directory.buffer.data()) + directory.offset);
        const DWORD next = entry->NextEntryOffset;
        const size_t recordBytes = next == 0 ? capacity - directory.offset : static_cast<size_t>(next);
        Require(recordBytes >= nameOffset && recordBytes <= capacity - directory.offset &&
            entry->FileNameLength % sizeof(wchar_t) == 0 && entry->FileNameLength <= recordBytes - nameOffset &&
            (next == 0 || next % alignof(FILE_ID_BOTH_DIR_INFO) == 0),
            QStringLiteral("Malformed native directory enumeration name."));
        const QString leaf = QString::fromWCharArray(entry->FileName,
            static_cast<qsizetype>(entry->FileNameLength / sizeof(wchar_t)));
        if (next == 0) directory.buffered = false;
        else directory.offset += next;
        if (leaf == QStringLiteral(".") || leaf == QStringLiteral("..")) continue;
        const QString path = QDir(directory.path).filePath(leaf);
        if (beforeInspect) beforeInspect(path);
        DiskLeaf(leaf, path);
        DiskValidateDirectory(directory.handle.get(), directory.expected, directory.path, usage);
        DiskHandle child = DiskOpenRelative(directory.handle.get(), leaf, path, false, usage);
        if (!child.valid()) continue; // A concurrently reclaimed leaf is absent.
        const auto attributes = DiskAttributes(child.get(), path);
        if ((attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            DiskHandle listing = DiskOpenRelative(directory.handle.get(), leaf, path, true, usage);
            if (!listing.valid()) continue;
            DiskAttributes(listing.get(), path);
            if (!DiskSameFile(child.get(), listing.get(), path))
                throw Failure{QStringLiteral("Sampled child directory was replaced: %1").arg(path), 0, true};
            const QString childExpected = directory.expected + QLatin1Char('/') + leaf;
            DiskValidateDirectory(directory.handle.get(), directory.expected, directory.path, usage);
            DiskValidateDirectory(listing.get(), childExpected, path, usage);
            stack.push_back({std::move(listing), path, childExpected});
        } else {
            const auto standard = DiskStandard(child.get(), path, usage);
            Require(!standard.Directory, QStringLiteral("Sampled entry changed directory type: %1").arg(path));
            // Recheck after metadata acquisition: a rename at beforeInspect or
            // during a native call cannot make an outside file enter the sample.
            DiskValidateDirectory(directory.handle.get(), directory.expected, directory.path, usage);
            const auto logical = static_cast<quint64>(standard.EndOfFile.QuadPart);
            const auto allocated = static_cast<quint64>(standard.AllocationSize.QuadPart);
            Require(logical <= std::numeric_limits<quint64>::max() - usage.logical &&
                allocated <= std::numeric_limits<quint64>::max() - usage.allocated,
                QStringLiteral("Sampled disk byte count overflow."));
            usage.logical += logical;
            usage.allocated += allocated;
            ++usage.files;
        }
    }
}
#endif

void ScanDisk(const QString& root, DiskUsage& usage, const std::function<void(const QString&)>& beforeInspect)
{
#ifdef Q_OS_WIN
    ScanDiskWindows(root, usage, beforeInspect);
#else
    CheckPath(root);
    if (!QFileInfo::exists(root)) return;
    QDirIterator iterator(root, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::System |
        QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        const QString path = iterator.next();
        if (beforeInspect) beforeInspect(path);
        CheckPath(path);
        const QFileInfo info(path);
        if (!info.isFile()) continue;
        usage.logical += static_cast<quint64>(qMax(qint64{0}, info.size()));
        usage.allocated = usage.logical;
        ++usage.files;
    }
#endif
}

DiskUsage Disk(const QString& root, const std::function<void(const QString&)>& beforeInspect = {})
{
    DiskUsage peak;
    for (int attempt = 1; ; ++attempt) {
        DiskUsage current;
        try {
            ScanDisk(root, current, beforeInspect);
        } catch (const Failure& failure) {
            ObserveDiskPeak(peak, current);
            ObserveDiskWork(peak, current);
#ifdef Q_OS_WIN
            const bool retryable = failure.nativeError == ERROR_ACCESS_DENIED ||
                failure.nativeError == ERROR_SHARING_VIOLATION || failure.nativeError == ERROR_DELETE_PENDING || failure.namespaceChanged;
            if (retryable && attempt < MaximumDiskSnapshotAttempts) {
                // ScanDisk has unwound its retained handles. Closing them
                // lets Windows finish deleting directories observed by this scan.
                // A retry must complete every strict path check. Persistent ACL
                // failures and unsafe paths never become a successful sample.
                ++peak.snapshotRetries;
                peak.lastRetryNativeError = failure.nativeError;
                QThread::msleep(2);
                continue;
            }
#endif
            throw Failure{failure.message + QStringLiteral(" (disk snapshot attempt %1/%2)")
                .arg(attempt).arg(MaximumDiskSnapshotAttempts), failure.nativeError, failure.namespaceChanged};
        }
        ObserveDiskPeak(peak, current);
        ObserveDiskWork(peak, current);
        return peak;
    }
}

QJsonObject DiskJson(const DiskUsage& usage)
{
    return {{QStringLiteral("logical_bytes"), static_cast<qint64>(usage.logical)},
            {QStringLiteral("allocated_file_bytes"), static_cast<qint64>(usage.allocated)},
            {QStringLiteral("file_count"), static_cast<qint64>(usage.files)},
            {QStringLiteral("snapshot_retries"), static_cast<qint64>(usage.snapshotRetries)},
            {QStringLiteral("last_retry_win32_error"), static_cast<qint64>(usage.lastRetryNativeError)},
            {QStringLiteral("native_directory_batches"), static_cast<qint64>(usage.directoryBatches)},
            {QStringLiteral("native_relative_opens"), static_cast<qint64>(usage.relativeOpens)},
            {QStringLiteral("native_namespace_queries"), static_cast<qint64>(usage.namespaceQueries)},
            {QStringLiteral("native_allocation_queries"), static_cast<qint64>(usage.allocationQueries)}};
}

void RemoveOwned(const QString& path, const QString& workspace)
{
    Require(Below(path, workspace), QStringLiteral("Cleanup target escaped the owned workspace."));
    // A complete walk rejects reparse points before recursive removal.
    Disk(path);
    Require(!QFileInfo::exists(path) || (QFileInfo(path).isDir()
        ? QDir(path).removeRecursively() : QFile::remove(path)), QStringLiteral("Cannot clean owned path: %1").arg(path));
}

struct MemorySample {
    quint64 workingSet = 0;
    quint64 peakWorkingSet = 0;
    quint64 privateBytes = 0;
    quint64 peakCommit = 0;
};

MemorySample Memory()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = static_cast<DWORD>(sizeof(counters));
    Require(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
        static_cast<DWORD>(sizeof(counters))) != FALSE,
        QStringLiteral("GetProcessMemoryInfo failed: %1").arg(GetLastError()));
    return {static_cast<quint64>(counters.WorkingSetSize), static_cast<quint64>(counters.PeakWorkingSetSize),
        static_cast<quint64>(counters.PrivateUsage), static_cast<quint64>(counters.PeakPagefileUsage)};
#else
    throw Failure{QStringLiteral("This resource probe requires Windows GetProcessMemoryInfo.")};
#endif
}

struct ThreadCpuSample {
    quint64 kernel100ns = 0;
    quint64 user100ns = 0;
    quint32 error = 0;
};

ThreadCpuSample ThreadCpu()
{
#ifdef Q_OS_WIN
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return {0, 0, GetLastError()};
    const auto ticks = [](const FILETIME& time) {
        return (static_cast<quint64>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    return {ticks(kernel), ticks(user), 0};
#else
    return {};
#endif
}

QJsonObject MemoryJson(const MemorySample& sample)
{
    return {{QStringLiteral("working_set_bytes"), static_cast<qint64>(sample.workingSet)},
            {QStringLiteral("os_peak_working_set_bytes"), static_cast<qint64>(sample.peakWorkingSet)},
            {QStringLiteral("private_usage_bytes"), static_cast<qint64>(sample.privateBytes)},
            {QStringLiteral("os_peak_commit_bytes"), static_cast<qint64>(sample.peakCommit)}};
}

quint64 Extra(const quint64 peak, const quint64 baseline) { return peak > baseline ? peak - baseline : 0; }

// Progress callbacks and the owner event-loop timer sample the same process.
// Only bounded metadata is retained; no payload is copied into the sampler.
class Measurement {
public:
    class CleanupPause {
    public:
        explicit CleanupPause(Measurement& owner) : owner_(owner), lock_(&owner.diskMutex_)
        {
            ++owner_.cleanupPauseDepth_;
            ++owner_.cleanupSamplingPauses_;
        }
        ~CleanupPause() { --owner_.cleanupPauseDepth_; }
        CleanupPause(const CleanupPause&) = delete;
        CleanupPause& operator=(const CleanupPause&) = delete;
    private:
        Measurement& owner_;
        QMutexLocker<QRecursiveMutex> lock_;
    };

    explicit Measurement(QString workspace) : workspace_(std::move(workspace)), baseline_(Memory()), latest_(baseline_)
    {
        sampledPrivate_ = baseline_.privateBytes;
        sampledWorkingSet_ = baseline_.workingSet;
        checkpoint(QStringLiteral("before"));
        elapsed_.start();
    }

    void sample()
    {
        const MemorySample value = Memory();
        QMutexLocker lock(&mutex_);
        latest_ = value;
        sampledPrivate_ = std::max(sampledPrivate_, value.privateBytes);
        sampledWorkingSet_ = std::max(sampledWorkingSet_, value.workingSet);
        ++samples_;
    }

    void checkpoint(const QString& phase)
    {
        const QMutexLocker diskLock(&diskMutex_);
        if (cleanupPauseDepth_ > 0) { ++cleanupSkippedCheckpoints_; return; }
        QElapsedTimer timer;
        timer.start();
        const DiskUsage value = Disk(workspace_);
        const qint64 nanoseconds = timer.nsecsElapsed();
        QMutexLocker lock(&mutex_);
        ObserveDiskPeak(peakDisk_, value);
        ObserveDiskWork(diskWork_, value);
        ++diskSnapshots_;
        if (phase == QStringLiteral("periodic_latest")) ++periodicDiskSnapshots_;
        diskNanoseconds_ += nanoseconds;
        maximumDiskNanoseconds_ = std::max(maximumDiskNanoseconds_, nanoseconds);
        diskSnapshotRetries_ += value.snapshotRetries;
        diskPhases_.insert(phase, DiskJson(value));
    }

    void recordThreadCpu(const QString& role, const ThreadCpuSample& before, const ThreadCpuSample& after)
    {
        const QMutexLocker lock(&mutex_);
        const bool valid = before.error == 0 && after.error == 0 &&
            after.kernel100ns >= before.kernel100ns && after.user100ns >= before.user100ns;
        threadCpu_.insert(role, QJsonObject{{QStringLiteral("available"), valid},
            {QStringLiteral("win32_error"), static_cast<qint64>(before.error != 0 ? before.error : after.error)},
            {QStringLiteral("kernel_100ns"), valid ? static_cast<qint64>(after.kernel100ns - before.kernel100ns) : 0},
            {QStringLiteral("user_100ns"), valid ? static_cast<qint64>(after.user100ns - before.user100ns) : 0}});
    }

    void relocateFixture(const QString& source, const QString& destination)
    {
        Require(Below(source, workspace_) && Below(destination, workspace_),
                QStringLiteral("Fixture relocation escaped the owned workspace."));
        CheckPath(source);
        CheckPath(destination);
        // Directory enumeration is part of the sampler. Release its Windows
        // search handles before moving that same fixture directory.
        const QMutexLocker diskLock(&diskMutex_);
        const bool renamed = QDir().rename(source, destination);
#ifdef Q_OS_WIN
        const quint64 nativeError = renamed ? 0 : GetLastError();
#else
        const quint64 nativeError = 0;
#endif
        Require(renamed, QStringLiteral("Cannot relocate owned fixture %1 to %2 (source exists %3, destination exists %4, native error %5).")
            .arg(source, destination).arg(QFileInfo::exists(source)).arg(QFileInfo::exists(destination)).arg(nativeError));
    }

    void releaseDocument(ProjectStorageDocument& document)
    {
        checkpoint(QStringLiteral("before_mount_cleanup"));
        // Enumeration handles can prevent a Windows directory from being
        // renamed or finally removed. No payload is created in this phase.
        // Keep disk boundaries around cleanup and leave memory/heartbeat
        // sampling active while the real asynchronous reclaimer runs.
        {
            const CleanupPause pause(*this);
            document = {};
            Require(waitForMountCleanup(10000), QStringLiteral("Project mount cleanup did not finish."));
        }
        checkpoint(QStringLiteral("after_mount_cleanup"));
    }

    bool waitForMountCleanup(const int timeoutMs)
    {
        const QJsonObject before = ProjectMountStore::cleanupDiagnostics();
        QElapsedTimer timer;
        timer.start();
        const bool completed = ProjectMountStore::waitForCleanup(timeoutMs);
        const qint64 elapsed = timer.elapsed();
        const QJsonObject after = ProjectMountStore::cleanupDiagnostics();
        const QMutexLocker lock(&mutex_);
        // Retain the timed-out state before the caller can throw. Diagnostics
        // contain fixed stage/error codes, never mounted file paths or data.
        if (cleanupWaits_.size() < 32)
            cleanupWaits_.append(QJsonObject{{"wait_budget_ms", timeoutMs}, {"elapsed_ms", elapsed},
                {"completed", completed}, {"before", before}, {"after", after}});
        return completed;
    }

    void publishMountMetadata(const std::function<void()>& publish)
    {
        // The allocation handle permits delete sharing, but the directory
        // walk also owns Windows search handles until ScanDisk returns. Keep
        // those observers away from QSaveFile's metadata replacement. The
        // payload writes and snapshots between publications remain sampled.
        const QMutexLocker diskLock(&diskMutex_);
        ++metadataPublicationPauses_;
        publish();
    }

    void tick()
    {
        const qint64 now = elapsed_.elapsed();
        heartbeatGap_ = std::max(heartbeatGap_, now - previousTick_);
        previousTick_ = now;
        ++heartbeats_;
        sample();
    }

    void completeHeartbeat()
    {
        runDuration_ = elapsed_.elapsed();
        heartbeatGap_ = std::max(heartbeatGap_, runDuration_ - previousTick_);
    }

    LoadControl control(std::function<bool()> cancelled = {},
                        std::function<void(const LoadProgress&)> progress = {})
    {
        return {[this, cancelled] { return failed_.load() || (cancelled && cancelled()); },
            [this, progress](const LoadProgress& value) {
                sample();
                bool firstPhase = false;
                {
                    QMutexLocker lock(&mutex_);
                    firstPhase = !phases_.contains(value.phase);
                    auto& item = phases_[value.phase];
                    item.insert(QStringLiteral("callbacks"), item.value(QStringLiteral("callbacks")).toInteger() + 1);
                    item.insert(QStringLiteral("last_bytes_completed"), static_cast<qint64>(value.bytesCompleted));
                    item.insert(QStringLiteral("last_bytes_total"), static_cast<qint64>(value.bytesTotal));
                }
                if (firstPhase) checkpoint(QStringLiteral("first_io_phase_") + value.phase);
                if (progress) progress(value);
            }};
    }

    void failSampling(const QString& error)
    {
        failed_ = true;
        const QMutexLocker lock(&mutex_);
        samplingError_ = error;
    }

    QJsonObject finish(const quint64 diskCeiling)
    {
        sample();
        checkpoint(QStringLiteral("after"));
        QMutexLocker lock(&mutex_);
        QJsonObject phases;
        for (auto it = phases_.cbegin(); it != phases_.cend(); ++it) phases.insert(it.key(), it.value());
        const quint64 extraWorking = Extra(latest_.peakWorkingSet, baseline_.workingSet);
        const quint64 extraPrivate = Extra(sampledPrivate_, baseline_.privateBytes);
        const bool memoryPass = extraWorking <= MaximumExtraMemory && extraPrivate <= MaximumExtraMemory;
        const bool heartbeatPass = runDuration_ < 100 || (heartbeats_ >= 3 && heartbeatGap_ <= MaximumHeartbeatGapMilliseconds);
        return {{QStringLiteral("baseline"), MemoryJson(baseline_)}, {QStringLiteral("finish"), MemoryJson(latest_)},
            {QStringLiteral("sampled_peak_working_set_bytes"), static_cast<qint64>(sampledWorkingSet_)},
            {QStringLiteral("sampled_peak_private_usage_bytes"), static_cast<qint64>(sampledPrivate_)},
            {QStringLiteral("extra_os_peak_working_set_bytes"), static_cast<qint64>(extraWorking)},
            {QStringLiteral("extra_sampled_private_usage_bytes"), static_cast<qint64>(extraPrivate)},
            {QStringLiteral("extra_os_peak_commit_bytes"), static_cast<qint64>(Extra(latest_.peakCommit, baseline_.privateBytes))},
            {QStringLiteral("sample_count"), static_cast<qint64>(samples_)},
            {QStringLiteral("elapsed_milliseconds"), runDuration_},
            {QStringLiteral("owner_event_loop_heartbeats"), heartbeats_},
            {QStringLiteral("maximum_heartbeat_gap_milliseconds"), heartbeatGap_},
            {QStringLiteral("memory_passed"), memoryPass}, {QStringLiteral("event_loop_passed"), heartbeatPass},
            {QStringLiteral("sampling_passed"), !failed_.load()}, {QStringLiteral("sampling_error"), samplingError_},
            {QStringLiteral("disk_snapshot_retries"), static_cast<qint64>(diskSnapshotRetries_)},
            {QStringLiteral("disk_sampler_diagnostics"), QJsonObject{
                {QStringLiteral("completed_snapshots"), static_cast<qint64>(diskSnapshots_)},
                {QStringLiteral("completed_periodic_snapshots"), static_cast<qint64>(periodicDiskSnapshots_)},
                {QStringLiteral("scan_nanoseconds"), diskNanoseconds_},
                {QStringLiteral("maximum_scan_nanoseconds"), maximumDiskNanoseconds_},
                {QStringLiteral("native_work"), DiskJson(diskWork_)},
                {QStringLiteral("thread_cpu"), threadCpu_},
                {QStringLiteral("acceptance_criteria_changed"), false}}},
            {QStringLiteral("cleanup_disk_sampling_pauses"), static_cast<qint64>(cleanupSamplingPauses_)},
            {QStringLiteral("mount_metadata_sampling_pauses"), static_cast<qint64>(metadataPublicationPauses_)},
            {QStringLiteral("cleanup_reentrant_checkpoints_skipped"), static_cast<qint64>(cleanupSkippedCheckpoints_)},
            {QStringLiteral("mount_cleanup_waits"), cleanupWaits_},
            {QStringLiteral("peak_sampled_workspace_disk"), DiskJson(peakDisk_)},
            {QStringLiteral("disk_passed"), peakDisk_.logical <= diskCeiling && peakDisk_.allocated <= diskCeiling},
            {QStringLiteral("disk_phases"), diskPhases_}, {QStringLiteral("io_phases"), phases},
            {QStringLiteral("definition"), QStringLiteral(
                "Fresh child process. OS lifetime peak WS minus baseline current WS. Private maximum sampled every 10 ms and each bounded I/O callback. "
                "OS peak commit is reported separately. A monitoring thread samples workspace file allocations approximately every 250 ms, with additional explicit boundaries. "
                "Directory metadata is excluded. Disk enumeration is serialized with known mount release and cancelled-read cleanup, with before/after boundaries; those phases create no payload. Memory and heartbeat sampling continue during cleanup. "
                "Owner-loop heartbeat covers the model operation until its queued completion. The completion timestamp precedes final monitor join/report I/O. "
                "Event-loop heartbeat measures the console model worker proxy. GUI paint acceptance requires the interactive workflow.")}};
    }

private:
    QString workspace_;
    MemorySample baseline_, latest_;
    QMutex mutex_;
    QRecursiveMutex diskMutex_;
    quint64 sampledPrivate_ = 0, sampledWorkingSet_ = 0, samples_ = 1, diskSnapshotRetries_ = 0, cleanupSamplingPauses_ = 0;
    quint64 metadataPublicationPauses_ = 0;
    quint64 cleanupSkippedCheckpoints_ = 0;
    int cleanupPauseDepth_ = 0;
    DiskUsage peakDisk_;
    DiskUsage diskWork_;
    quint64 diskSnapshots_ = 0, periodicDiskSnapshots_ = 0;
    qint64 diskNanoseconds_ = 0, maximumDiskNanoseconds_ = 0;
    QJsonObject threadCpu_;
    QJsonObject diskPhases_;
    QJsonArray cleanupWaits_;
    QMap<QString, QJsonObject> phases_;
    std::atomic_bool failed_{false};
    QString samplingError_;
    QElapsedTimer elapsed_;
    qint64 previousTick_ = 0, heartbeatGap_ = 0, heartbeats_ = 0, runDuration_ = 0;
};

QString DatasetId(const int frame)
{
    return frame == 0 ? QStringLiteral("state_eta") : QStringLiteral("eta_%1").arg(frame, 6, 10, QLatin1Char('0'));
}

quint64 Mix(quint64 value)
{
    value += 0x9e3779b97f4a7c15ULL;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}

QByteArray Token(const int frame, const int row, const int column)
{
    const quint64 seed = static_cast<quint64>(frame) * 1000000007ULL +
        static_cast<quint64>(row) * Columns + static_cast<quint64>(column);
    return QByteArray("1.") + QByteArray::number(Mix(seed) % 1000000000000000ULL).rightJustified(15, '0') + "e+00";
}

double Value(const int frame, const int row, const int column)
{
    bool ok = false;
    const double value = Token(frame, row, column).toDouble(&ok);
    Require(ok && std::isfinite(value), QStringLiteral("Fixture generator made an invalid number."));
    return value;
}

QJsonObject Artifact(const QString& id, const QString& path, const qint64 size,
                     const QString& sha, const QJsonArray& shape, const QString& dtype)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("path"), path},
        {QStringLiteral("media_type"), QStringLiteral("text/plain; charset=utf-8")},
        {QStringLiteral("required"), true}, {QStringLiteral("sha256"), sha},
        {QStringLiteral("shape"), shape}, {QStringLiteral("dtype"), dtype}, {QStringLiteral("size_bytes"), size}};
}

QJsonObject GenerateFixture(const QString& workspace, const int frames)
{
    const QString source = QDir(workspace).filePath(SourceName);
    const QString package = QDir(source).filePath(QStringLiteral("result-package"));
    Require(QDir().mkpath(QDir(package).filePath(QStringLiteral("results"))), QStringLiteral("Cannot create fixture directories."));
    QJsonArray artifacts, files;
    const auto addFile = [&](const QString& relative, const qint64 bytes, const QString& sha) {
        files.append(QJsonObject{{QStringLiteral("path"), relative}, {QStringLiteral("size_bytes"), bytes},
                                {QStringLiteral("sha256"), sha}});
    };
    const QString bed = QDir(source).filePath(QStringLiteral("grid.asc"));
    {
        QFile file(bed);
        Require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly), file.errorString());
        QCryptographicHash hash(QCryptographicHash::Sha256);
        const QByteArray header("ncols 1000\nnrows 1000\nxllcorner 0\nyllcorner 0\ncellsize 10\nNODATA_value -9999\n");
        Require(file.write(header) == header.size(), file.errorString());
        hash.addData(header);
        QByteArray row = QByteArray("-10.0 ").repeated(Columns);
        row[row.size() - 1] = '\n';
        for (int r = 0; r < Rows; ++r) {
            Require(file.write(row) == row.size(), file.errorString()); hash.addData(row);
        }
        Require(file.flush(), file.errorString());
        addFile(QStringLiteral("grid.asc"), file.size(), QString::fromLatin1(hash.result().toHex()));
    }
    QStringList index{QStringLiteral("NSKTSH-RESULT-INDEX-V1"), QStringLiteral("schema_version=1"),
        QStringLiteral("run_id=") + RunId, QStringLiteral("dataset_count=%1").arg(frames)};
    quint64 payload = 0;
    for (int frame = 0; frame < frames; ++frame) {
        const QString id = DatasetId(frame);
        const QString relative = QStringLiteral("results/%1.txt").arg(id);
        QFile file(QDir(package).filePath(relative));
        Require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly), file.errorString());
        QCryptographicHash hash(QCryptographicHash::Sha256);
        // One 22,000-byte row is the only raster text retained by generation.
        QByteArray row(Columns * TokenBytes, Qt::Uninitialized);
        for (int r = 0; r < Rows; ++r) {
            for (int c = 0; c < Columns; ++c) {
                const QByteArray token = Token(frame, r, c);
                Require(token.size() == TokenBytes - 1, QStringLiteral("Fixture token width changed."));
                std::copy(token.cbegin(), token.cend(), row.begin() + c * TokenBytes);
                row[c * TokenBytes + TokenBytes - 1] = c == Columns - 1 ? '\n' : ' ';
            }
            Require(file.write(row) == row.size(), file.errorString()); hash.addData(row);
        }
        Require(file.flush() && file.size() == static_cast<qint64>(Rows) * Columns * TokenBytes, file.errorString());
        const qint64 size = file.size();
        payload += static_cast<quint64>(size);
        const QString sha = QString::fromLatin1(hash.result().toHex());
        artifacts.append(Artifact(id, relative, size, sha, {Rows, Columns}, QStringLiteral("float64-text-matrix")));
        addFile(QStringLiteral("result-package/") + relative, size, sha);
        const QString prefix = QStringLiteral("dataset.%1.").arg(frame);
        index.append({prefix + QStringLiteral("id=") + id, prefix + QStringLiteral("artifact_id=") + id,
            prefix + QStringLiteral("dataset_type=water_surface_elevation"), prefix + QStringLiteral("timestep=%1").arg(frame * 10),
            prefix + QStringLiteral("time_seconds=%1").arg(frame * 0.25, 0, 'g', 17),
            prefix + QStringLiteral("rows=%1").arg(Rows), prefix + QStringLiteral("columns=%1").arg(Columns),
            prefix + QStringLiteral("orientation=x_rows_y_columns"), prefix + QStringLiteral("dtype=float64"),
            prefix + QStringLiteral("units=m"), prefix + QStringLiteral("horizontal_crs=local_cartesian_unspecified"),
            prefix + QStringLiteral("vertical_datum=simulation_input_unspecified"), prefix + QStringLiteral("sha256=") + sha});
    }
    const QByteArray indexBytes = (index.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    const QString indexSha = QString::fromLatin1(QCryptographicHash::hash(indexBytes, QCryptographicHash::Sha256).toHex());
    WriteNew(QDir(package).filePath(QStringLiteral("results/index.v1")), indexBytes);
    artifacts.append(Artifact(QStringLiteral("result_index"), QStringLiteral("results/index.v1"), indexBytes.size(),
        indexSha, {frames}, QStringLiteral("result-index-v1")));
    addFile(QStringLiteral("result-package/results/index.v1"), indexBytes.size(), indexSha);
    const QJsonObject manifest{{QStringLiteral("schema_version"), 1}, {QStringLiteral("run_id"), RunId},
        {QStringLiteral("artifacts"), artifacts}, {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("runtime"), QJsonObject{}}, {QStringLiteral("effective_config"), QJsonObject{}},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-10-29T00:00:00Z")},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-10-29T00:00:01Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{{QStringLiteral("status"), QStringLiteral("completed")},
            {QStringLiteral("code"), QStringLiteral("completed")}, {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("Streamed storage resource fixture; no solver executed")},
            {QStringLiteral("details"), QJsonArray{}}}}};
    const QByteArray manifestBytes = QJsonDocument(manifest).toJson(QJsonDocument::Compact);
    WriteNew(QDir(package).filePath(QStringLiteral("run_manifest.json")), manifestBytes);
    addFile(QStringLiteral("result-package/run_manifest.json"), manifestBytes.size(),
        QString::fromLatin1(QCryptographicHash::hash(manifestBytes, QCryptographicHash::Sha256).toHex()));
    const QJsonObject metadata{{QStringLiteral("frame_count"), frames}, {QStringLiteral("rows"), Rows},
        {QStringLiteral("columns"), Columns}, {QStringLiteral("result_text_bytes"), static_cast<qint64>(payload)},
        {QStringLiteral("decoded_frame_bytes"), static_cast<qint64>(FrameBytes)},
        {QStringLiteral("decoded_full_series_bytes"), static_cast<qint64>(FrameBytes * static_cast<quint64>(frames))},
        {QStringLiteral("maximum_generation_row_bytes"), Columns * TokenBytes},
        {QStringLiteral("input_dtype"), QStringLiteral("ASC finite float64 text")},
        {QStringLiteral("result_dtype"), QStringLiteral("float64-text-matrix, indexed float64")},
        {QStringLiteral("files"), files}};
    WriteJson(QDir(workspace).filePath(FixtureFilename), metadata);
    return metadata;
}

WorkspaceDocument Document(const QString& source)
{
    WorkspaceDocument document;
    document.setName(QStringLiteral("\u0411\u043e\u043b\u044c\u0448\u043e\u0439 \u043f\u0440\u043e\u0435\u043a\u0442 \u6d77 \u2014 \u0440\u0435\u0441\u0443\u0440\u0441\u043d\u0430\u044f \u043f\u0440\u043e\u0432\u0435\u0440\u043a\u0430"));
    document.execution().bathymetryFile = QDir(source).filePath(QStringLiteral("grid.asc"));
    document.execution().resultDirectory = QDir(source).filePath(QStringLiteral("result-package"));
    QString error;
    Require(document.upsertLayer({QStringLiteral("bathymetry"), {}, WorkspaceLayerKind::Bathymetry,
        QStringLiteral("Bathymetry"), document.execution().bathymetryFile, {}}, &error), error);
    Require(document.upsertLayer({QStringLiteral("eta"), {}, WorkspaceLayerKind::ResultField,
        QStringLiteral("Water surface elevation"), document.execution().resultDirectory, QStringLiteral("state_eta")}, &error), error);
    return document;
}

QString ProjectPath(const QString& workspace, const bool hdf5)
{
    return QDir(workspace).filePath(hdf5 ? QStringLiteral("HDF5_\u043f\u0440\u043e\u0435\u043a\u0442/\u043f\u0440\u043e\u0435\u043a\u0442.tsunamiproj")
                                      : QStringLiteral("ZIP64_\u043f\u0440\u043e\u0435\u043a\u0442/\u043f\u0440\u043e\u0435\u043a\u0442.tsunamiproj"));
}

QString CachePath(const QString& workspace, const QString& caseName)
{
    return QDir(workspace).filePath(QStringLiteral("mounts/") + caseName);
}

void VerifyFile(const QString& path, const QJsonObject& expected, const LoadControl& control)
{
    Require(QFileInfo(path).isFile() && QFileInfo(path).size() == expected.value(QStringLiteral("size_bytes")).toInteger(),
            QStringLiteral("Restored file size differs: %1").arg(path));
    Require(Hash(path, control) == expected.value(QStringLiteral("sha256")).toString(),
            QStringLiteral("Restored file SHA-256 differs: %1").arg(path));
}

QJsonObject VerifyData(const ProjectStorageDocument& document, const QJsonObject& fixture,
                       const LoadControl& control, const bool decode)
{
    const auto files = fixture.value(QStringLiteral("files")).toArray();
    const QString package = document.document.execution().resultDirectory;
    int verifiedFiles = 0;
    for (const auto& value : files) {
        const auto entry = value.toObject();
        const QString relative = entry.value(QStringLiteral("path")).toString();
        const QString path = relative == QStringLiteral("grid.asc") ? document.document.execution().bathymetryFile
            : QDir(package).filePath(relative.mid(QStringLiteral("result-package/").size()));
        VerifyFile(path, entry, control);
        ++verifiedFiles;
    }
    QJsonObject result{{QStringLiteral("sha256_verified_files"), verifiedFiles},
        {QStringLiteral("all_fixture_file_sizes_and_sha256_verified"), verifiedFiles == files.size()},
        {QStringLiteral("workspace_layer_paths_verified"),
            document.document.layer(QStringLiteral("bathymetry")) && document.document.layer(QStringLiteral("eta")) &&
            document.document.layer(QStringLiteral("bathymetry"))->sourcePath == document.document.execution().bathymetryFile &&
            document.document.layer(QStringLiteral("eta"))->sourcePath == package}};
    Require(result.value(QStringLiteral("workspace_layer_paths_verified")).toBool(), QStringLiteral("Restored layer paths differ."));
    if (!decode) return result;
    const int frames = fixture.value(QStringLiteral("frame_count")).toInt();
    ResultDataset dataset;
    dataset.setCacheCapacity(50);
    dataset.setCacheByteBudget(CacheBudget);
    dataset.setMaximumFrameBytes(MaximumFrameBytes);
    QString error;
    Require(dataset.loadRunPackage(package, RunId, &error, control), error);
    const auto stats = dataset.loadStatistics();
    Require(dataset.datasetCount() == frames && stats.decodedDatasets == static_cast<quint64>(frames) &&
        stats.peakFrameBytes == FrameBytes && stats.peakDecodedBytes <= CacheBudget &&
        stats.retainedCacheBytes <= CacheBudget && dataset.cachedBytes() <= CacheBudget,
        QStringLiteral("Result admission exceeded its predeclared decoded/cache bounds."));
    int verifiedFrames = 0, misses = 0;
    QJsonArray numericWitnesses;
    for (int pass = 0; pass < 2; ++pass) {
        for (int position = 0; position < frames; ++position) {
            const int frameIndex = pass == 0 ? position : (position * 13 + 7) % frames;
            const QString id = DatasetId(frameIndex);
            std::shared_ptr<FrameData> frame = dataset.cachedFrame(id);
            if (!frame) {
                ++misses;
                const auto request = dataset.frameReadRequest(id);
                Require(request.has_value(), QStringLiteral("An immutable frame reread request disappeared."));
                frame = ResultDataset::readFrame(*request, control);
                Require(frame && dataset.publishFrame(*request, frame, &error), error);
            }
            Require(frame && frame->rows == Rows && frame->cols == Columns &&
                frame->values.size() == static_cast<std::size_t>(Rows) * Columns &&
                frame->values.front() == Value(frameIndex, 0, 0) && frame->values.back() == Value(frameIndex, Rows - 1, Columns - 1) &&
                // The result index declares x-rows/y-columns. Admission
                // explicitly transposes it to UI row-major y-rows/x-columns.
                frame->value(123, 456) == Value(frameIndex, 456, 123) && std::isfinite(frame->minVal) &&
                std::isfinite(frame->maxVal) && frame->minVal >= 1 && frame->maxVal < 2 && dataset.cachedBytes() <= CacheBudget,
                QStringLiteral("Decoded fixture values, shape, orientation or cache budget differ."));
            if (pass == 0 && (frameIndex == 0 || frameIndex == frames / 2 || frameIndex == frames - 1)) {
                numericWitnesses.append(QJsonObject{{QStringLiteral("frame_index"), frameIndex},
                    {QStringLiteral("dataset_id"), id},
                    {QStringLiteral("observed_first_transposed_interior_last"), QJsonArray{
                        frame->values.front(), frame->value(123, 456), frame->values.back()}},
                    {QStringLiteral("expected_first_transposed_interior_last"), QJsonArray{
                        Value(frameIndex, 0, 0), Value(frameIndex, 456, 123), Value(frameIndex, Rows - 1, Columns - 1)}},
                    {QStringLiteral("minimum"), frame->minVal}, {QStringLiteral("maximum"), frame->maxVal}});
            }
            ++verifiedFrames;
            // frame goes out of scope before the next decode; never retain a series.
        }
    }
    Require(verifiedFrames == 2 * frames && misses > frames, QStringLiteral("Sequential/permuted reread coverage incomplete."));
    result.insert(QStringLiteral("result_admission"), QJsonObject{
        {QStringLiteral("decoded_datasets"), static_cast<qint64>(stats.decodedDatasets)},
        {QStringLiteral("bytes_read"), static_cast<qint64>(stats.bytesRead)},
        {QStringLiteral("peak_frame_bytes"), static_cast<qint64>(stats.peakFrameBytes)},
        {QStringLiteral("peak_decoded_bytes"), static_cast<qint64>(stats.peakDecodedBytes)},
        {QStringLiteral("retained_cache_bytes"), static_cast<qint64>(stats.retainedCacheBytes)},
        {QStringLiteral("verified_rereads"), verifiedFrames}, {QStringLiteral("cache_misses"), misses},
        {QStringLiteral("cache_bytes_at_finish"), static_cast<qint64>(dataset.cachedBytes())},
        {QStringLiteral("maximum_caller_retained_frames"), 1},
        {QStringLiteral("decoded_bound_cache_plus_one_frame"), static_cast<qint64>(CacheBudget + FrameBytes)},
        {QStringLiteral("numeric_witnesses_per_reread"), 3},
        {QStringLiteral("retained_numeric_witnesses"), numericWitnesses},
        {QStringLiteral("orientation_checked"), QStringLiteral("indexed x_rows_y_columns transposed to UI row-major")}});
    return result;
}

ProjectStoragePlan Prepare(const QString& source, const QString& destination, const ProjectStorageMode mode,
                           const LoadControl& control)
{
    Require(QDir().mkpath(QFileInfo(destination).absolutePath()), QStringLiteral("Cannot create project destination parent."));
    ProjectStoragePlan plan;
    QString error;
    Require(ProjectStorage::prepare(Document(source), {}, destination, mode, plan, &error, control), error);
    return plan;
}

QJsonObject ExternalCase(const QString& workspace, const QJsonObject& fixture, Measurement& measurement)
{
    const QString source = QDir(workspace).filePath(SourceName);
    const QString moved = QDir(workspace).filePath(MovedSourceName);
    const QString path = QDir(source).filePath(QStringLiteral("workspace.tsunamiproj"));
    const auto control = measurement.control();
    const auto plan = Prepare(source, path, ProjectStorageMode::ExternalLinks, control);
    QString error;
    ProjectFileRevision written;
    Require(plan.files.isEmpty() && ProjectStorage::write(plan, path, &error, control, {}, &written), error);
    ProjectStorageDocument original;
    Require(ProjectStorage::read(path, original, &error, control, CachePath(workspace, QStringLiteral("external"))), error);
    Require(original.mode == ProjectStorageMode::ExternalLinks && original.assetDirectory.isEmpty() &&
        original.revision.sha256 == written.sha256, QStringLiteral("External project revision or mode differs."));
    original = {};
    CheckPath(moved);
    Require(!QFileInfo::exists(moved), QStringLiteral("Relocated fixture destination already exists."));
    measurement.relocateFixture(source, moved);
    QJsonObject result;
    try {
        ProjectStorageDocument relocated;
        Require(!QFileInfo::exists(source) && ProjectStorage::read(QDir(moved).filePath(QStringLiteral("workspace.tsunamiproj")),
            relocated, &error, control, CachePath(workspace, QStringLiteral("external"))), error);
        Require(Below(relocated.document.execution().bathymetryFile, moved) &&
            Below(relocated.document.execution().resultDirectory, moved), QStringLiteral("External links did not relocate with the bundle."));
        result = VerifyData(relocated, fixture, control, true);
        result.insert(QStringLiteral("relocation_without_old_source_verified"), true);
    } catch (...) {
        try { measurement.relocateFixture(moved, source); } catch (...) { }
        throw;
    }
    measurement.relocateFixture(moved, source);
    result.insert(QStringLiteral("disk_sampling_serialized_with_fixture_rename"), true);
    measurement.checkpoint(QStringLiteral("external_relocated_and_restored"));
    return result;
}

QJsonObject SaveCase(const QString& workspace, const bool hdf5, Measurement& measurement)
{
    const QString path = ProjectPath(workspace, hdf5);
    const auto control = measurement.control();
    const auto mode = hdf5 ? ProjectStorageMode::Hdf5EmbeddedAll : ProjectStorageMode::EmbeddedAll;
    const auto plan = Prepare(QDir(workspace).filePath(SourceName), path, mode, control);
    QString error;
    ProjectFileRevision written;
    Require(ProjectStorage::write(plan, path, &error, control, {}, &written), error);
    Require(written.isValid() && written.sha256 == Hash(path, control), QStringLiteral("Published project revision differs from actual bytes."));
    Require(hdf5 ? Hdf5ProjectArchive::isArchive(path) : ProjectArchive::isArchive(path), QStringLiteral("Project container signature differs."));
    measurement.checkpoint(QStringLiteral("published_archive"));
    return {{QStringLiteral("project_size_bytes"), written.size}, {QStringLiteral("project_sha256"), written.sha256},
        {QStringLiteral("embedded_file_count"), plan.files.size()}, {QStringLiteral("guarded_atomic_publication"), true},
        {QStringLiteral("codec"), hdf5 ? QStringLiteral("HDF5") : QStringLiteral("legacy ZIP64")}};
}

QJsonObject CancelWriteCase(const QString& workspace, const bool hdf5, Measurement& measurement)
{
    const QString path = ProjectPath(workspace, hdf5);
    const auto normal = measurement.control();
    QString error;
    ProjectFileRevision before;
    Require(ProjectStorage::captureRevision(path, before, &error, normal), error);
    const auto plan = Prepare(QDir(workspace).filePath(SourceName), path,
        hdf5 ? ProjectStorageMode::Hdf5EmbeddedAll : ProjectStorageMode::EmbeddedAll, normal);
    const DiskUsage diskBefore = Disk(workspace);
    bool cancelled = false;
    quint64 consumed = 0;
    QMap<QString, quint64> previous;
    QElapsedTimer sinceCancel;
    const QString target = hdf5 ? QStringLiteral("hdf5_project_asset_write") : QStringLiteral("project_archive_pack");
    const auto control = measurement.control([&] { return cancelled; }, [&](const LoadProgress& value) {
        if (value.phase != target || cancelled) return;
        const quint64 last = previous.value(value.item);
        if (value.bytesCompleted >= last) consumed += value.bytesCompleted - last;
        previous.insert(value.item, value.bytesCompleted);
        if (consumed >= CancelAfterBytes) { cancelled = true; sinceCancel.start(); }
    });
    ProjectFileRevision written{QStringLiteral("unpublished"), 123, QString(64, QLatin1Char('a'))};
    Require(!ProjectStorage::write(plan, path, &error, control, before, &written), QStringLiteral("Cancelled large save unexpectedly succeeded."));
    const qint64 latency = sinceCancel.isValid() ? sinceCancel.elapsed() : -1;
    Require(cancelled && consumed >= CancelAfterBytes && latency >= 0 && latency <= MaximumCancelMilliseconds &&
        error.contains(QStringLiteral("cancel"), Qt::CaseInsensitive), QStringLiteral("Large save did not cancel in its declared I/O phase/time bound: %1").arg(error));
    Require(written.path == QStringLiteral("unpublished") && written.size == 123, QStringLiteral("Cancelled save published a revision."));
    ProjectFileRevision after;
    Require(ProjectStorage::captureRevision(path, after, &error, normal) && after.size == before.size &&
        after.sha256 == before.sha256, QStringLiteral("Cancellation changed the old project bytes."));
    const DiskUsage diskAfter = Disk(workspace);
    Require(diskAfter.logical == diskBefore.logical && diskAfter.files == diskBefore.files,
        QStringLiteral("Cancelled save left private staging/lock files behind."));
    return {{QStringLiteral("cancel_phase"), target}, {QStringLiteral("io_bytes_before_cancel"), static_cast<qint64>(consumed)},
        {QStringLiteral("cancel_to_return_milliseconds"), latency}, {QStringLiteral("old_project_sha256_preserved"), before.sha256},
        {QStringLiteral("old_destination_exact_bytes_preserved"), true}, {QStringLiteral("no_staging_disk_growth"), true}};
}

QJsonObject OpenCase(const QString& workspace, const bool hdf5, const QJsonObject& fixture,
                     Measurement& measurement, const QString& caseName)
{
    const QString cache = CachePath(workspace, caseName);
    const DiskUsage before = Disk(cache);
    const QString oldPath = ProjectPath(workspace, hdf5);
    const QString relocatedDirectory = QDir(workspace).filePath(hdf5 ? QStringLiteral("\u043e\u0442\u043a\u0440\u044b\u0442\u0438\u0435_\u6d77/HDF5")
                                                                   : QStringLiteral("\u043e\u0442\u043a\u0440\u044b\u0442\u0438\u0435_\u6d77/ZIP64"));
    Require(QDir().mkpath(relocatedDirectory), QStringLiteral("Cannot create relocated project parent."));
    const QString relocated = QDir(relocatedDirectory).filePath(QStringLiteral("\u043f\u0440\u043e\u0435\u043a\u0442_\u6ce2.tsunamiproj"));
    CheckPath(relocated);
    Require(!QFileInfo::exists(relocated) && QFile::rename(oldPath, relocated), QStringLiteral("Cannot relocate embedded project."));
    QString mounted;
    QJsonObject result;
    try {
        ProjectStorageDocument loaded;
        QString error;
        Require(!QFileInfo::exists(QDir(workspace).filePath(SourceName)) &&
            ProjectStorage::read(relocated, loaded, &error, measurement.control(), cache), error);
        mounted = loaded.assetDirectory;
        Require(!mounted.isEmpty() && Below(mounted, cache) &&
            Below(loaded.document.execution().bathymetryFile, mounted) &&
            Below(loaded.document.execution().resultDirectory, mounted), QStringLiteral("Embedded data escaped its private mounted directory."));
        result = VerifyData(loaded, fixture, measurement.control(), true);
        measurement.checkpoint(QStringLiteral("open_live_document_and_results"));
        result.insert(QStringLiteral("live_mount_disk"), DiskJson(Disk(cache)));
        // VerifyData's ResultDataset and caller frames are already destroyed.
        measurement.releaseDocument(loaded);
    } catch (...) {
        QFile::rename(relocated, oldPath);
        throw;
    }
    const DiskUsage closed = Disk(cache);
    Require(closed.logical <= before.logical + ClosedMountAllowance && closed.files <= before.files + 2 &&
        !QFileInfo::exists(mounted), QStringLiteral("Closing an unreferenced project retained its extracted payload."));
    Require(QFile::rename(relocated, oldPath), QStringLiteral("Cannot restore owned embedded project path."));
    result.insert(QStringLiteral("relocation_and_original_source_removal_verified"), true);
    result.insert(QStringLiteral("closed_mount_disk"), DiskJson(closed));
    result.insert(QStringLiteral("unreferenced_mount_reclaimed"), true);
    measurement.checkpoint(QStringLiteral("closed_document"));
    return result;
}

QJsonObject RepeatCase(const QString& workspace, const bool hdf5, Measurement& measurement, const QString& caseName)
{
    const QString cache = CachePath(workspace, caseName);
    const DiskUsage initial = Disk(cache);
    QJsonArray cycles;
    for (int repeat = 0; repeat < RepeatOpenCount; ++repeat) {
        ProjectStorageDocument loaded;
        QString error;
        Require(ProjectStorage::read(ProjectPath(workspace, hdf5), loaded, &error, measurement.control(), cache), error);
        const QString mounted = loaded.assetDirectory;
        Require(!mounted.isEmpty() && QFileInfo::exists(loaded.document.execution().bathymetryFile),
                QStringLiteral("Repeat open produced no usable input."));
        const DiskUsage live = Disk(cache);
        measurement.releaseDocument(loaded);
        const DiskUsage closed = Disk(cache);
        cycles.append(QJsonObject{{QStringLiteral("cycle"), repeat + 1}, {QStringLiteral("live_mount_disk"), DiskJson(live)},
            {QStringLiteral("closed_mount_disk"), DiskJson(closed)}, {QStringLiteral("released_path_exists"), QFileInfo::exists(mounted)}});
        Require(closed.logical <= initial.logical + ClosedMountAllowance && closed.files <= initial.files + 2 &&
            !QFileInfo::exists(mounted), QStringLiteral("Repeated open/close accumulated an unreferenced extracted project."));
        measurement.checkpoint(QStringLiteral("closed_cycle_%1").arg(repeat + 1));
    }
    return {{QStringLiteral("reopen_count"), RepeatOpenCount}, {QStringLiteral("cycles"), cycles},
        {QStringLiteral("steady_closed_mount_disk_verified"), true},
        {QStringLiteral("policy"), QStringLiteral("Opaque mount names; close every owner before checking reclamation; no test deletion of published mounts")}};
}

QJsonObject CancelReadCase(const QString& workspace, const bool hdf5, Measurement& measurement, const QString& caseName)
{
    const QString cache = CachePath(workspace, caseName);
    const DiskUsage before = Disk(cache);
    ProjectStorageDocument loaded;
    loaded.document.setName(QStringLiteral("unchanged output sentinel"));
    bool cancelled = false;
    quint64 consumed = 0;
    QMap<QString, quint64> previous;
    QElapsedTimer sinceCancel;
    std::optional<Measurement::CleanupPause> cleanupPause;
    const QString target = hdf5 ? QStringLiteral("hdf5_project_asset_read") : QStringLiteral("project_archive_extract");
    const auto control = measurement.control([&] { return cancelled; }, [&](const LoadProgress& value) {
        if (value.phase != target || cancelled) return;
        const quint64 last = previous.value(value.item);
        if (value.bytesCompleted >= last) consumed += value.bytesCompleted - last;
        previous.insert(value.item, value.bytesCompleted);
        if (consumed >= CancelAfterBytes) {
            sinceCancel.start();
            measurement.checkpoint(QStringLiteral("before_cancelled_read_cleanup"));
            cleanupPause.emplace(measurement);
            cancelled = true;
        }
    });
    QString error;
    Require(!ProjectStorage::read(ProjectPath(workspace, hdf5), loaded, &error, control, cache),
            QStringLiteral("Cancelled large project read unexpectedly succeeded."));
    const qint64 latency = sinceCancel.isValid() ? sinceCancel.elapsed() : -1;
    Require(cancelled && consumed >= CancelAfterBytes && latency >= 0 && latency <= MaximumCancelMilliseconds &&
        error.contains(QStringLiteral("cancel"), Qt::CaseInsensitive),
        QStringLiteral("Large project read did not cancel in its declared phase/time bound: %1").arg(error));
    Require(measurement.waitForMountCleanup(10000), QStringLiteral("Cancelled mount cleanup did not finish."));
    cleanupPause.reset();
    measurement.checkpoint(QStringLiteral("after_cancelled_read_cleanup"));
    const DiskUsage after = Disk(cache);
    Require(loaded.document.name() == QStringLiteral("unchanged output sentinel") && loaded.assetDirectory.isEmpty() &&
        after.logical <= before.logical + ClosedMountAllowance && after.files <= before.files + 2,
        QStringLiteral("Cancelled read changed the output document or left a partial mounted payload."));
    return {{QStringLiteral("cancel_phase"), target}, {QStringLiteral("io_bytes_before_cancel"), static_cast<qint64>(consumed)},
        {QStringLiteral("cancel_to_return_milliseconds"), latency}, {QStringLiteral("unchanged_output_document"), true},
        {QStringLiteral("no_partial_mount"), true}, {QStringLiteral("closed_mount_disk"), DiskJson(after)}};
}

QJsonObject Limits(const quint64 diskCeiling)
{
    return {{QStringLiteral("maximum_extra_os_peak_working_set_bytes"), static_cast<qint64>(MaximumExtraMemory)},
        {QStringLiteral("maximum_extra_sampled_private_usage_bytes"), static_cast<qint64>(MaximumExtraMemory)},
        {QStringLiteral("result_cache_bytes"), static_cast<qint64>(CacheBudget)},
        {QStringLiteral("maximum_decoded_frame_bytes"), static_cast<qint64>(MaximumFrameBytes)},
        {QStringLiteral("cancellation_after_actual_payload_bytes"), static_cast<qint64>(CancelAfterBytes)},
        {QStringLiteral("maximum_cancel_to_return_milliseconds"), MaximumCancelMilliseconds},
        {QStringLiteral("maximum_owner_event_loop_gap_milliseconds"), MaximumHeartbeatGapMilliseconds},
        {QStringLiteral("closed_mount_metadata_allowance_bytes"), static_cast<qint64>(ClosedMountAllowance)},
        {QStringLiteral("maximum_workspace_file_bytes"), static_cast<qint64>(diskCeiling)},
        {QStringLiteral("fixed_before_execution"), true}};
}

int Child(const QString& workspace, const QString& profile, const QString& caseName,
          const QString& token, const QString& output)
{
    QJsonObject report{{QStringLiteral("case"), caseName}, {QStringLiteral("passed"), false},
        {QStringLiteral("process_id"), QCoreApplication::applicationPid()}};
    bool mayWriteReport = false;
    try {
        CheckPath(workspace); CheckPath(output);
        Require(Below(output, workspace) && !QFileInfo::exists(output), QStringLiteral("Child report must be new and inside its owned workspace."));
        const auto owner = ReadJson(QDir(workspace).filePath(OwnerFilename));
        Require(owner.value(QStringLiteral("owner_token")).toString() == token &&
            owner.value(QStringLiteral("profile")).toString() == profile, QStringLiteral("Child workspace ownership does not match."));
        mayWriteReport = true;
        const auto fixture = ReadJson(QDir(workspace).filePath(FixtureFilename));
        const int expectedFrames = profile == QStringLiteral("nominal") ? 32 : profile == QStringLiteral("large") ? 112 : 0;
        Require(expectedFrames > 0 && fixture.value(QStringLiteral("frame_count")).toInt() == expectedFrames &&
            fixture.value(QStringLiteral("rows")).toInt() == Rows && fixture.value(QStringLiteral("columns")).toInt() == Columns &&
            fixture.value(QStringLiteral("result_text_bytes")).toInteger() == static_cast<qint64>(expectedFrames) * Rows * Columns * TokenBytes,
            QStringLiteral("Child fixture profile/shape/size is invalid."));
        const quint64 diskCeiling = 4 * (static_cast<quint64>(fixture.value(QStringLiteral("result_text_bytes")).toInteger()) +
            8 * MiB) + GiB;
        Measurement measurement(workspace);
        QJsonObject outcome;
        QString workerError;
        std::unique_ptr<QThread> worker(QThread::create([&] {
            const ThreadCpuSample cpuBefore = ThreadCpu();
            const auto recordCpu = qScopeGuard([&] { measurement.recordThreadCpu(QStringLiteral("worker"), cpuBefore, ThreadCpu()); });
            try {
                if (caseName == QStringLiteral("external-cycle")) outcome = ExternalCase(workspace, fixture, measurement);
                else if (caseName == QStringLiteral("hdf5-save")) outcome = SaveCase(workspace, true, measurement);
                else if (caseName == QStringLiteral("zip64-save")) outcome = SaveCase(workspace, false, measurement);
                else if (caseName == QStringLiteral("hdf5-cancel-write")) outcome = CancelWriteCase(workspace, true, measurement);
                else if (caseName == QStringLiteral("zip64-cancel-write")) outcome = CancelWriteCase(workspace, false, measurement);
                else if (caseName == QStringLiteral("hdf5-open")) outcome = OpenCase(workspace, true, fixture, measurement, caseName);
                else if (caseName == QStringLiteral("zip64-open")) outcome = OpenCase(workspace, false, fixture, measurement, caseName);
                else if (caseName == QStringLiteral("hdf5-repeat-open")) outcome = RepeatCase(workspace, true, measurement, caseName);
                else if (caseName == QStringLiteral("zip64-repeat-open")) outcome = RepeatCase(workspace, false, measurement, caseName);
                else if (caseName == QStringLiteral("hdf5-cancel-read")) outcome = CancelReadCase(workspace, true, measurement, caseName);
                else if (caseName == QStringLiteral("zip64-cancel-read")) outcome = CancelReadCase(workspace, false, measurement, caseName);
                else throw Failure{QStringLiteral("Unknown child case.")};
            } catch (const Failure& failure) { workerError = failure.message; }
            catch (const std::exception& failure) { workerError = QString::fromUtf8(failure.what()); }
            catch (...) { workerError = QStringLiteral("Unknown worker exception."); }
        }));
        QEventLoop loop;
        QTimer timer;
        std::atomic_bool stopDiskSampler{false};
        std::unique_ptr<QThread> diskSampler(QThread::create([&] {
            const ThreadCpuSample cpuBefore = ThreadCpu();
            const auto recordCpu = qScopeGuard([&] { measurement.recordThreadCpu(QStringLiteral("disk_sampler"), cpuBefore, ThreadCpu()); });
            while (!stopDiskSampler.load()) {
                try { measurement.checkpoint(QStringLiteral("periodic_latest")); }
                catch (const Failure& failure) { measurement.failSampling(failure.message); }
                QThread::msleep(250);
            }
        }));
        timer.setInterval(10);
        QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
            try { measurement.tick(); }
            catch (const Failure& failure) { measurement.failSampling(failure.message); }
        });
        QObject::connect(worker.get(), &QThread::finished, &loop, [&] {
            measurement.completeHeartbeat();
            timer.stop();
            loop.quit();
        });
        timer.start(); diskSampler->start(); worker->start(); loop.exec(); worker->wait();
        stopDiskSampler = true;
        diskSampler->wait();
        const auto metrics = measurement.finish(diskCeiling);
        report.insert(QStringLiteral("limits"), Limits(diskCeiling));
        report.insert(QStringLiteral("measurement"), metrics);
        report.insert(QStringLiteral("checks"), outcome);
        const bool passed = workerError.isEmpty() && metrics.value(QStringLiteral("memory_passed")).toBool() &&
            metrics.value(QStringLiteral("sampling_passed")).toBool() && metrics.value(QStringLiteral("event_loop_passed")).toBool() &&
            metrics.value(QStringLiteral("disk_passed")).toBool();
        report.insert(QStringLiteral("passed"), passed);
        if (!passed) report.insert(QStringLiteral("error"), workerError.isEmpty()
            ? QStringLiteral("A predeclared resource or sampling limit failed; see measurement.") : workerError);
    } catch (const Failure& failure) { report.insert(QStringLiteral("error"), failure.message); }
    catch (const std::exception& failure) { report.insert(QStringLiteral("error"), QString::fromUtf8(failure.what())); }
    if (!mayWriteReport) {
        std::fprintf(stderr, "%s\n", qPrintable(report.value(QStringLiteral("error")).toString())); return 2;
    }
    try { WriteJson(output, report); }
    catch (const Failure& failure) { std::fprintf(stderr, "%s\n", qPrintable(failure.message)); return 2; }
    return report.value(QStringLiteral("passed")).toBool() ? 0 : 1;
}

QJsonObject LaunchCase(const QString& workspace, const QString& profile, const QString& token, const QString& name)
{
    const QString reportPath = QDir(workspace).filePath(QStringLiteral("reports/") + name + QStringLiteral(".json"));
    QProcess process;
    process.setWorkingDirectory(workspace);
    process.setProgram(QCoreApplication::applicationFilePath());
    process.setArguments({QStringLiteral("--internal-case"), name, QStringLiteral("--profile"), profile,
        QStringLiteral("--workspace"), workspace, QStringLiteral("--owner-token"), token, QStringLiteral("--output"), reportPath});
    process.start();
    Require(process.waitForStarted(10000), QStringLiteral("Cannot start measured child: %1").arg(process.errorString()));
    const qint64 launchedProcessId = process.processId();
    QByteArray diagnostic;
    QElapsedTimer timeout;
    timeout.start();
    // Bounded diagnostics only; do not retain a complete process transcript.
    while (!process.waitForFinished(250)) {
        diagnostic += process.readAllStandardError(); diagnostic += process.readAllStandardOutput();
        if (diagnostic.size() > 16384) diagnostic = diagnostic.right(16384);
        if (timeout.elapsed() > 30 * 60 * 1000) {
            process.kill(); process.waitForFinished(10000);
            throw Failure{QStringLiteral("Measured child exceeded the fixed 30-minute timeout: %1").arg(name)};
        }
    }
    diagnostic += process.readAllStandardError(); diagnostic += process.readAllStandardOutput();
    if (diagnostic.size() > 16384) diagnostic = diagnostic.right(16384);
    Require(QFileInfo::exists(reportPath), QStringLiteral("Measured child produced no report: %1: %2").arg(name, QString::fromUtf8(diagnostic)));
    auto report = ReadJson(reportPath);
    Require(report.value(QStringLiteral("case")).toString() == name &&
        report.value(QStringLiteral("process_id")).toInteger() == launchedProcessId,
        QStringLiteral("Child report is not bound to the process/case just executed."));
    report.insert(QStringLiteral("child_exit_code"), process.exitCode());
    report.insert(QStringLiteral("child_normal_exit"), process.exitStatus() == QProcess::NormalExit);
    report.insert(QStringLiteral("fresh_process"), true);
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) report.insert(QStringLiteral("passed"), false);
    if (!diagnostic.isEmpty()) report.insert(QStringLiteral("bounded_child_diagnostic_tail"), QString::fromUtf8(diagnostic));
    return report;
}

void CleanupWorkspace(const QString& workspace, const QString& token)
{
    const auto owner = ReadJson(QDir(workspace).filePath(OwnerFilename));
    Require(owner.value(QStringLiteral("owner_token")).toString() == token, QStringLiteral("Refusing cleanup: workspace ownership changed."));
    Disk(workspace); // No links/secrets are traversed or passed to recursive removal.
    Require(QDir(workspace).removeRecursively() && !QFileInfo::exists(workspace), QStringLiteral("Owned fixture workspace could not be reclaimed."));
}

#ifdef Q_OS_WIN
// Fixture-only junction construction needs neither a shell nor symlink privilege.
// The junction is always removed with RemoveDirectoryW before restoring its own
// renamed directory; recursive fixture cleanup never sees a reparse point.
void SamplerJunction(const QString& path, const QString& target)
{
    Require(QDir().mkdir(path), QStringLiteral("Cannot create the isolated junction leaf."));
    auto removeOnFailure = qScopeGuard([&] { RemoveDirectoryW(reinterpret_cast<LPCWSTR>(path.utf16())); });
    DiskHandle handle(CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    Require(handle.valid(), QStringLiteral("Cannot open the isolated junction leaf."));
    struct MountPoint {
        ULONG tag;
        USHORT dataLength, reserved, substituteOffset, substituteLength, printOffset, printLength;
    };
    static_assert(sizeof(MountPoint) == 16);
    const QString printed = QDir::toNativeSeparators(Absolute(target));
    const QString substitute = QStringLiteral("\\??\\") + printed;
    const size_t namesBytes = static_cast<size_t>(substitute.size() + printed.size() + 2) * sizeof(wchar_t);
    const size_t bytes = sizeof(MountPoint) + namesBytes;
    Require(bytes <= MAXIMUM_REPARSE_DATA_BUFFER_SIZE && bytes - 8 <= std::numeric_limits<USHORT>::max(),
            QStringLiteral("Oversized isolated junction target."));
    std::vector<quint64> storage((bytes + sizeof(quint64) - 1) / sizeof(quint64), 0);
    auto* header = reinterpret_cast<MountPoint*>(storage.data());
    header->tag = IO_REPARSE_TAG_MOUNT_POINT;
    header->dataLength = static_cast<USHORT>(bytes - 8);
    header->substituteLength = static_cast<USHORT>(substitute.size() * sizeof(wchar_t));
    header->printOffset = static_cast<USHORT>((substitute.size() + 1) * sizeof(wchar_t));
    header->printLength = static_cast<USHORT>(printed.size() * sizeof(wchar_t));
    auto* names = reinterpret_cast<unsigned char*>(storage.data()) + sizeof(MountPoint);
    std::memcpy(names, substitute.utf16(), header->substituteLength);
    std::memcpy(names + header->printOffset, printed.utf16(), header->printLength);
    DWORD returned = 0;
    const bool established = DeviceIoControl(handle.get(), FSCTL_SET_REPARSE_POINT, storage.data(), static_cast<DWORD>(bytes),
        nullptr, 0, &returned, nullptr) != FALSE;
    const DWORD error = established ? ERROR_SUCCESS : GetLastError();
    Require(established, QStringLiteral("Cannot create the isolated junction (Win32 %1).").arg(error));
    // The caller owns the now-established junction and its restoration guard.
    removeOnFailure.dismiss();
}

void VerifySamplerNamespace(const QString& fixtureRoot)
{
    const QString outside = QDir(fixtureRoot).filePath(QStringLiteral("outside-target"));
    const QString sentinel = QDir(outside).filePath(QStringLiteral("outside-sentinel.dat"));
    WriteNew(sentinel, QByteArray(16384, 'o'));
    const QString sentinelHash = Hash(sentinel);
    for (const bool replaceRoot : {true, false}) {
        const QString sampled = QDir(fixtureRoot).filePath(replaceRoot ? QStringLiteral("root-junction-case") : QStringLiteral("child-junction-case"));
        const QString original = replaceRoot ? sampled : QDir(sampled).filePath(QStringLiteral("child"));
        const QString saved = QDir(fixtureRoot).filePath(replaceRoot ? QStringLiteral("saved-root") : QStringLiteral("saved-child"));
        const QString payload = QDir(original).filePath(QStringLiteral("inside.dat"));
        WriteNew(payload, QByteArray(4096, 'i'));
        bool moved = false, junction = false;
        const auto restore = qScopeGuard([&] {
            if (junction) RemoveDirectoryW(reinterpret_cast<LPCWSTR>(original.utf16()));
            if (moved) MoveFileExW(reinterpret_cast<LPCWSTR>(saved.utf16()), reinterpret_cast<LPCWSTR>(original.utf16()), 0);
        });
        DiskUsage interrupted;
        bool refused = false;
        try {
            ScanDisk(sampled, interrupted, [&](const QString& path) {
                if (moved || path != (replaceRoot ? payload : original)) return;
                Require(MoveFileExW(reinterpret_cast<LPCWSTR>(original.utf16()), reinterpret_cast<LPCWSTR>(saved.utf16()), 0) != FALSE,
                        QStringLiteral("Cannot move the isolated junction-replacement directory."));
                moved = true;
                SamplerJunction(original, outside);
                junction = true;
            });
        } catch (const Failure& failure) {
            refused = failure.namespaceChanged || failure.message.contains(QStringLiteral("Reparse"));
        }
        Require(moved && junction && refused && interrupted.files == 0 && interrupted.logical == 0,
                QStringLiteral("The sampler followed a replaced root/child or counted outside data."));
        bool refusedFresh = false;
        try { Disk(sampled); }
        catch (const Failure& failure) { refusedFresh = failure.message.contains(QStringLiteral("eparse")); }
        Require(refusedFresh && Hash(sentinel) == sentinelHash,
                QStringLiteral("The sampler accepted a replacement junction or changed its target."));
        Require(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(original.utf16())) != FALSE,
                QStringLiteral("Cannot remove the isolated replacement junction."));
        junction = false;
        Require(MoveFileExW(reinterpret_cast<LPCWSTR>(saved.utf16()), reinterpret_cast<LPCWSTR>(original.utf16()), 0) != FALSE,
                QStringLiteral("Cannot restore the isolated replaced directory."));
        moved = false;
        std::printf("PASS %s-junction-replacement rejected=true outside_untouched=true\n", replaceRoot ? "root" : "child");
    }

    const QString sampled = QDir(fixtureRoot).filePath(QStringLiteral("rename-case"));
    const QString parent = QDir(sampled).filePath(QStringLiteral("parent"));
    const QString renamed = QDir(sampled).filePath(QStringLiteral("renamed-parent"));
    const QString payload = QDir(parent).filePath(QStringLiteral("payload.dat"));
    WriteNew(payload, QByteArray(8192, 'r'));
    bool moved = false;
    const DiskUsage renamedUsage = Disk(sampled, [&](const QString& path) {
        if (moved || path != payload) return;
        Require(MoveFileExW(reinterpret_cast<LPCWSTR>(parent.utf16()), reinterpret_cast<LPCWSTR>(renamed.utf16()), 0) != FALSE,
                QStringLiteral("Cannot rename the sampled fixture parent."));
        moved = true;
    });
    Require(moved && renamedUsage.snapshotRetries >= 1 && renamedUsage.files == 1 && renamedUsage.logical == 8192,
            QStringLiteral("A parent rename was not retried or its file was counted twice."));

    const QString evacuated = QDir(fixtureRoot).filePath(QStringLiteral("evacuated-parent"));
    const auto restoreEvacuated = qScopeGuard([&] {
        if (QFileInfo::exists(evacuated)) MoveFileExW(reinterpret_cast<LPCWSTR>(evacuated.utf16()), reinterpret_cast<LPCWSTR>(renamed.utf16()), 0);
    });
    bool evacuatedParent = false, refusedOutside = false;
    DiskUsage outsideUsage;
    try {
        ScanDisk(sampled, outsideUsage, [&](const QString& path) {
            if (evacuatedParent || path != QDir(renamed).filePath(QStringLiteral("payload.dat"))) return;
            Require(MoveFileExW(reinterpret_cast<LPCWSTR>(renamed.utf16()), reinterpret_cast<LPCWSTR>(evacuated.utf16()), 0) != FALSE,
                    QStringLiteral("Cannot move the sampled parent outside its admitted root."));
            evacuatedParent = true;
        });
    } catch (const Failure& failure) { refusedOutside = failure.namespaceChanged; }
    Require(evacuatedParent && refusedOutside && outsideUsage.files == 0 && outsideUsage.logical == 0 && Disk(sampled).files == 0,
            QStringLiteral("The sampler counted a directory after it moved outside the admitted root."));
    Require(MoveFileExW(reinterpret_cast<LPCWSTR>(evacuated.utf16()), reinterpret_cast<LPCWSTR>(renamed.utf16()), 0) != FALSE,
            QStringLiteral("Cannot restore the evacuated fixture parent."));
    std::printf("PASS parent-renames within_root_retried=true moved_outside_rejected=true\n");

    const QString deletingRoot = QDir(fixtureRoot).filePath(QStringLiteral("delete-case"));
    const QString deletingParent = QDir(deletingRoot).filePath(QStringLiteral("parent"));
    const QString deletingFile = QDir(deletingParent).filePath(QStringLiteral("last.dat"));
    WriteNew(deletingFile, QByteArray(4096, 'd'));
    bool deleted = false;
    const DiskUsage deletedUsage = Disk(deletingRoot, [&](const QString& path) {
        if (deleted || path != deletingFile) return;
        Require(DeleteFileW(reinterpret_cast<LPCWSTR>(deletingFile.utf16())) != FALSE &&
            RemoveDirectoryW(reinterpret_cast<LPCWSTR>(deletingParent.utf16())) != FALSE,
            QStringLiteral("Cannot delete the sampled parent at beforeInspect."));
        deleted = true;
    });
    Require(deleted && deletedUsage.files == 0 && deletedUsage.logical == 0 && !QFileInfo::exists(deletingParent),
            QStringLiteral("A disappearing parent was counted or left held after the sample."));
    std::printf("PASS parent-delete-at-inspection files=0 handles_released=true\n");
}

void VerifySamplerAccounting(const QString& fixtureRoot)
{
    const QString sampled = QDir(fixtureRoot).filePath(QStringLiteral("accounting-case"));
    const QString sparse = QDir(sampled).filePath(QStringLiteral("allocation_\u6d77.dat"));
    WriteNew(sparse, QByteArray{});
    DiskHandle sparseHandle(CreateFileW(reinterpret_cast<LPCWSTR>(sparse.utf16()), GENERIC_WRITE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    Require(sparseHandle.valid(), QStringLiteral("Cannot open the isolated sparse accounting fixture."));
    DWORD returned = 0;
    Require(DeviceIoControl(sparseHandle.get(), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) != FALSE,
            QStringLiteral("Cannot establish native sparse-file allocation accounting."));
    LARGE_INTEGER end{};
    end.QuadPart = static_cast<LONGLONG>(8 * MiB);
    Require(SetFilePointerEx(sparseHandle.get(), end, nullptr, FILE_BEGIN) && SetEndOfFile(sparseHandle.get()),
            QStringLiteral("Cannot size the sparse accounting fixture."));
    quint64 expectedLogical = 0, expectedAllocated = 0;
    // Long Unicode leaves force more than one 64 KiB enumeration batch while
    // staying below the component/path limits of this isolated test workspace.
    for (int index = 0; index < 512; ++index) {
        const QString leaf = QStringLiteral("\u6d77_%1_").arg(index, 4, 10, QLatin1Char('0')) + QString(100, QLatin1Char('a')) + QStringLiteral(".dat");
        const QString path = QDir(sampled).filePath(leaf);
        WriteNew(path, QByteArray(1, 'a'));
        DiskHandle handle(CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        FILE_STANDARD_INFO standard{};
        Require(handle.valid() && GetFileInformationByHandleEx(handle.get(), FileStandardInfo, &standard, sizeof(standard)),
                QStringLiteral("Cannot independently query accounting fixture allocation."));
        expectedLogical += static_cast<quint64>(standard.EndOfFile.QuadPart);
        expectedAllocated += static_cast<quint64>(standard.AllocationSize.QuadPart);
    }
    bool resized = false;
    const DiskUsage measured = Disk(sampled, [&](const QString& path) {
        if (resized || path != sparse) return;
        end.QuadPart += 123;
        Require(SetFilePointerEx(sparseHandle.get(), end, nullptr, FILE_BEGIN) && SetEndOfFile(sparseHandle.get()),
                QStringLiteral("Cannot mutate the sparse file after enumeration and before its allocation query."));
        resized = true;
    });
    FILE_STANDARD_INFO sparseStandard{};
    Require(GetFileInformationByHandleEx(sparseHandle.get(), FileStandardInfo, &sparseStandard, sizeof(sparseStandard)) &&
        sparseStandard.AllocationSize.QuadPart < sparseStandard.EndOfFile.QuadPart,
        QStringLiteral("The allocation control did not establish different native logical/allocated sizes."));
    expectedLogical += static_cast<quint64>(sparseStandard.EndOfFile.QuadPart);
    expectedAllocated += static_cast<quint64>(sparseStandard.AllocationSize.QuadPart);
    Require(resized && measured.files == 513 && measured.logical == expectedLogical && measured.allocated == expectedAllocated &&
        measured.directoryBatches >= 3 && measured.allocationQueries >= measured.files && measured.snapshotRetries == 0,
        QStringLiteral("The sampler used stale enumeration sizes, lost a native batch, or miscounted sparse allocations."));
    std::printf("PASS native-allocation-accounting files=513 multiple_batches=true post_hook_size=true sparse=true\n");
}
#endif

int VerifyDiskSampler()
{
    try {
        CheckPath(QDir::currentPath());
        QTemporaryDir fixture(QDir::current().filePath(QStringLiteral("disk-sampler-regression-XXXXXX")));
        Require(fixture.isValid(), QStringLiteral("Cannot create the isolated sampler fixture."));
        const QString root = fixture.path();
        const auto preserveUnsafeFixture = qScopeGuard([&] {
            // If an unexpected fixture restoration failure leaves a junction,
            // retain the small owned fixture instead of asking Qt to recurse.
            try { Disk(root); } catch (...) { fixture.setAutoRemove(false); }
        });
        const QString stable = QDir(root).filePath(QStringLiteral("stable.dat"));
        const QByteArray stableBytes(4096, 's');
        WriteNew(stable, stableBytes);

#ifdef Q_OS_WIN
        const QString retiring = QDir(root).filePath(QStringLiteral("retiring"));
        QStringList retiringFiles;
        for (int index = 0; index < 64; ++index) {
            const QString path = QDir(retiring).filePath(QStringLiteral("file-%1.dat").arg(index, 3, 10, QLatin1Char('0')));
            WriteNew(path, QByteArray(4096, 't'));
            retiringFiles.append(path);
        }
        const DiskUsage before = Disk(root);
        bool removed = false;
        int inspectedChildren = 0;
        DWORD pendingError = ERROR_SUCCESS;
        const auto observed = Disk(root, [&](const QString& path) {
            if (removed || QFileInfo(path).absolutePath() != retiring) return;
            if (++inspectedChildren < 3) return;
            const HANDLE witness = CreateFileW(reinterpret_cast<LPCWSTR>(retiring.utf16()), DELETE | FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            Require(witness != INVALID_HANDLE_VALUE, QStringLiteral("Cannot retain the retiring directory witness."));
            const auto closeWitness = qScopeGuard([&] { CloseHandle(witness); });
            // Delete on another thread while the sampler retains its actual
            // native directory-enumeration handle.
            bool deleted = true;
            auto cleaner = std::unique_ptr<QThread>(QThread::create([&] {
                for (const auto& file : retiringFiles)
                    if (!DeleteFileW(reinterpret_cast<LPCWSTR>(file.utf16()))) deleted = false;
                FILE_DISPOSITION_INFO disposition{TRUE};
                if (!SetFileInformationByHandle(witness, FileDispositionInfo, &disposition, static_cast<DWORD>(sizeof(disposition)))) deleted = false;
            }));
            cleaner->start();
            cleaner->wait();
            Require(deleted, QStringLiteral("Cannot retire the known sampler fixture files."));
            FILE_STANDARD_INFO state{};
            Require(GetFileInformationByHandleEx(witness, FileStandardInfo, &state, sizeof(state)) && state.DeletePending,
                    QStringLiteral("The regression did not reach native delete-pending."));
            const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(retiring.utf16()));
            pendingError = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
            Require(pendingError == ERROR_ACCESS_DENIED || pendingError == ERROR_DELETE_PENDING,
                    QStringLiteral("Unexpected native delete-pending diagnostic: %1").arg(pendingError));
            removed = true;
        });
        Require(removed && observed.snapshotRetries >= 1 &&
            (observed.lastRetryNativeError == pendingError || observed.lastRetryNativeError == ERROR_DELETE_PENDING) &&
            observed.logical > static_cast<quint64>(stableBytes.size()) && observed.logical <= before.logical &&
            !QFileInfo::exists(retiring), QStringLiteral("The sampler did not release and retry the interrupted native directory walk."));
        Require(Hash(stable) == QString::fromLatin1(QCryptographicHash::hash(stableBytes, QCryptographicHash::Sha256).toHex()),
                QStringLiteral("Concurrent cleanup changed the retained file."));
        std::printf("PASS native-delete-pending win32=%lu retry_win32=%lu retries=%llu\n", static_cast<unsigned long>(pendingError),
            static_cast<unsigned long>(observed.lastRetryNativeError),
            static_cast<unsigned long long>(observed.snapshotRetries));

        const QString blocked = QDir(root).filePath(QStringLiteral("blocked.dat"));
        WriteNew(blocked, QByteArray(4096, 'b'));
        {
            const HANDLE securityHandle = CreateFileW(reinterpret_cast<LPCWSTR>(blocked.utf16()), READ_CONTROL | WRITE_DAC,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            Require(securityHandle != INVALID_HANDLE_VALUE, QStringLiteral("Cannot retain the ACL fixture security handle."));
            const auto closeSecurity = qScopeGuard([&] { CloseHandle(securityHandle); });
            PSECURITY_DESCRIPTOR original = nullptr;
            PACL originalDacl = nullptr;
            Require(GetSecurityInfo(securityHandle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                &originalDacl, nullptr, &original) == ERROR_SUCCESS, QStringLiteral("Cannot capture the fixture DACL."));
            const auto freeOriginal = qScopeGuard([&] { LocalFree(original); });
            const auto restoreDacl = qScopeGuard([&] {
                SetSecurityInfo(securityHandle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                    nullptr, nullptr, originalDacl, nullptr);
            });
            PSECURITY_DESCRIPTOR denied = nullptr;
            Require(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(D;;FA;;;WD)",
                SDDL_REVISION_1, &denied, nullptr), QStringLiteral("Cannot build the fixture deny-read-attributes DACL."));
            const auto freeDenied = qScopeGuard([&] { LocalFree(denied); });
            PACL deniedDacl = nullptr;
            BOOL present = FALSE, defaulted = FALSE;
            Require(GetSecurityDescriptorDacl(denied, &present, &deniedDacl, &defaulted) && present &&
                SetSecurityInfo(securityHandle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                    nullptr, nullptr, deniedDacl, nullptr) == ERROR_SUCCESS, QStringLiteral("Cannot apply the isolated fixture DACL."));
            const HANDLE deniedRead = CreateFileW(reinterpret_cast<LPCWSTR>(blocked.utf16()), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            const DWORD deniedError = deniedRead == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
            if (deniedRead != INVALID_HANDLE_VALUE) CloseHandle(deniedRead);
            Require(deniedError == ERROR_ACCESS_DENIED,
                QStringLiteral("The negative control did not establish a real native ACL denial (Win32 %1).").arg(deniedError));
            int attempts = 0;
            bool refused = false;
            try {
                Disk(root, [&](const QString& path) { if (path == blocked) ++attempts; });
            } catch (const Failure& failure) {
                refused = failure.nativeError == ERROR_ACCESS_DENIED && failure.message.contains(QStringLiteral("Win32 5"));
            }
            Require(refused && attempts == MaximumDiskSnapshotAttempts,
                    QStringLiteral("A persistent ACL failure was skipped or retried without a bound."));
            Require(SetSecurityInfo(securityHandle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                nullptr, nullptr, originalDacl, nullptr) == ERROR_SUCCESS, QStringLiteral("Cannot restore the fixture DACL."));
            std::printf("PASS persistent-acl-denied win32=5 attempts=%d\n", attempts);
        }
        VerifySamplerNamespace(root);
        VerifySamplerAccounting(root);
#endif
        {
            Measurement measurement(root);
            std::atomic_bool sampling{true};
            std::atomic_int samples{0};
            QString samplingError;
            auto monitor = std::unique_ptr<QThread>(QThread::create([&] {
                while (sampling.load()) {
                    try { measurement.checkpoint(QStringLiteral("concurrent_cleanup_regression")); }
                    catch (const Failure& failure) { samplingError = failure.message; break; }
                    ++samples;
                    QThread::msleep(1);
                }
            }));
            monitor->start();
            const auto stopMonitor = qScopeGuard([&] { sampling = false; monitor->wait(); });
            QElapsedTimer startup;
            startup.start();
            while (samples.load() == 0 && startup.elapsed() < 2000) QThread::msleep(1);
            Require(samples.load() > 0, QStringLiteral("The concurrent disk monitor did not start."));
            const QString cache = QDir(root).filePath(QStringLiteral("cleanup-cache"));
            for (int cycle = 0; cycle < 8; ++cycle) {
                ProjectMountLease lease;
                QString error;
                measurement.publishMountMetadata([&] {
                    Require(ProjectMountStore::beginPrivate(cache, QString(64, QLatin1Char('a')), 1, 32 * 4096,
                        QStringLiteral("hdf5"), lease, &error), error);
                });
                const QString mounted = lease->rootDirectory();
                for (int index = 0; index < 32; ++index)
                    WriteNew(QDir(mounted).filePath(QStringLiteral("data/file-%1.dat").arg(index)), QByteArray(4096, 'p'));
                measurement.publishMountMetadata([&] {
                    Require(ProjectMountStore::publishVerified(lease, &error), error);
                });
                ProjectStorageDocument document;
                document.assetDirectory = mounted;
                document.sourceLifetime.push_back(std::move(lease));
                measurement.releaseDocument(document);
                Require(!QFileInfo::exists(mounted), QStringLiteral("The sampler interfered with actual asynchronous mount reclamation."));
            }
            sampling = false;
            monitor->wait();
            Require(samplingError.isEmpty(), samplingError);
            {
                const Measurement::CleanupPause pause(measurement);
                measurement.checkpoint(QStringLiteral("reentrant_cleanup_control"));
            }
            const auto metrics = measurement.finish(GiB);
            Require(metrics.value(QStringLiteral("cleanup_reentrant_checkpoints_skipped")).toInteger() == 1,
                    QStringLiteral("A reentrant progress callback traversed the disk during cleanup."));
            Require(metrics.value(QStringLiteral("mount_metadata_sampling_pauses")).toInteger() == 16,
                    QStringLiteral("The sampler did not serialize every atomic mount metadata publication."));
            std::printf("PASS concurrent-mount-cleanup cycles=8 samples=%d metadata_publications=16\n", samples.load());
        }
        const DiskUsage final = Disk(root);
        Require(final.logical >= static_cast<quint64>(stableBytes.size()) && final.snapshotRetries == 0,
                QStringLiteral("An ordinary sample failed after ACL restoration."));
        for (const auto& path : {QStringLiteral("W:/forbidden-sampler-output"), QDir(root).filePath(QStringLiteral("secrets/blocked"))}) {
            bool refused = false;
            try { Disk(path); }
            catch (const Failure& failure) { refused = failure.nativeError == 0; }
            Require(refused, QStringLiteral("The sampler bypassed a forbidden path."));
        }
        std::printf("PASS strict-path-controls\n");
        Disk(root);
        Require(fixture.remove(), QStringLiteral("Cannot reclaim the isolated sampler regression fixture."));
        std::printf("DISK_SAMPLER_REGRESSION status=PASS cases=9 fixture_removed=true\n");
        return 0;
    } catch (const Failure& failure) {
        std::fprintf(stderr, "DISK_SAMPLER_REGRESSION status=FAIL %s\n", qPrintable(failure.message));
        return 1;
    }
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiProjectStorageResourceProbe"));
    const QStringList arguments = application.arguments();
    if (arguments.size() == 2 && arguments.at(1) == QStringLiteral("--verify-disk-sampler")) return VerifyDiskSampler();
    QMap<QString, QString> options;
    try {
        Require(arguments.size() >= 2 && (arguments.size() - 1) % 2 == 0,
            QStringLiteral("Usage: TsunamiUiProjectStorageResourceProbe --profile nominal|large --workspace NEW_ABSOLUTE_DIRECTORY --output NEW_ABSOLUTE_REPORT.json"));
        const QStringList allowed{QStringLiteral("--profile"), QStringLiteral("--workspace"), QStringLiteral("--output"),
            QStringLiteral("--internal-case"), QStringLiteral("--owner-token")};
        for (qsizetype i = 1; i < arguments.size(); i += 2) {
            Require(allowed.contains(arguments.at(i)) && !options.contains(arguments.at(i)) && !arguments.at(i + 1).isEmpty(),
                QStringLiteral("Unknown, duplicate or empty option."));
            options.insert(arguments.at(i), arguments.at(i + 1));
        }
        Require(options.contains(QStringLiteral("--profile")) && options.contains(QStringLiteral("--workspace")) &&
            options.contains(QStringLiteral("--output")), QStringLiteral("Profile, workspace and output are mandatory."));
        if (options.contains(QStringLiteral("--internal-case"))) {
            Require(options.contains(QStringLiteral("--owner-token")), QStringLiteral("Child owner token is mandatory."));
            return Child(options.value(QStringLiteral("--workspace")), options.value(QStringLiteral("--profile")),
                options.value(QStringLiteral("--internal-case")), options.value(QStringLiteral("--owner-token")), options.value(QStringLiteral("--output")));
        }
        Require(!options.contains(QStringLiteral("--owner-token")) && options.size() == 3, QStringLiteral("Internal options cannot be used for a normal probe."));
    } catch (const Failure& failure) {
        std::fprintf(stderr, "%s\n", qPrintable(failure.message)); return 2;
    }
    const QString profile = options.value(QStringLiteral("--profile"));
    const QString workspace = options.value(QStringLiteral("--workspace"));
    const QString output = options.value(QStringLiteral("--output"));
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool owned = false;
    QJsonObject report{{QStringLiteral("schema_version"), 1},
        {QStringLiteral("probe"), QStringLiteral("project-storage-resource-v1")}, {QStringLiteral("profile"), profile},
        {QStringLiteral("passed"), false}, {QStringLiteral("solver_dll_loaded"), false},
        {QStringLiteral("scope"), QStringLiteral("Opt-in Windows model/storage resource workload; actual external/HDF5/legacy ZIP64 project codecs and verified indexed rasters. No interactive GUI, solver or physical validation. Large is aggregate >2 GiB, not a single-entry >2 GiB claim.")}};
    try {
        const int frames = profile == QStringLiteral("nominal") ? 32 : profile == QStringLiteral("large") ? 112 : 0;
        Require(frames > 0, QStringLiteral("Profile must be nominal or large."));
        CheckPath(workspace); CheckPath(output);
        Require(!QFileInfo::exists(workspace) && !QFileInfo::exists(output) &&
            !Below(output, workspace) && Absolute(output) != Absolute(workspace) &&
            QFileInfo(QFileInfo(workspace).absolutePath()).isDir() && QFileInfo(QFileInfo(output).absolutePath()).isDir(),
            QStringLiteral("Workspace/report must be new, disjoint paths with existing parents; nothing is overwritten."));
        const quint64 payload = static_cast<quint64>(frames) * Rows * Columns * TokenBytes;
        const quint64 diskCeiling = 4 * (payload + 8 * MiB) + GiB;
        const quint64 requiredFree = profile == QStringLiteral("large") ? std::max(12 * GiB, diskCeiling + 512 * MiB)
                                                                         : diskCeiling + 512 * MiB;
        report.insert(QStringLiteral("limits"), Limits(diskCeiling));
        QStorageInfo storage(QFileInfo(workspace).absolutePath()); storage.refresh();
        report.insert(QStringLiteral("disk_preflight"), QJsonObject{{QStringLiteral("required_free_bytes"), static_cast<qint64>(requiredFree)},
            {QStringLiteral("available_free_bytes"), storage.bytesAvailable()}, {QStringLiteral("volume"), storage.rootPath()}});
        Require(storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0 &&
            static_cast<quint64>(storage.bytesAvailable()) >= requiredFree, QStringLiteral("Insufficient free disk for the declared workload; profile was not silently reduced."));
        // Atomic final-component creation refuses a concurrently created tree.
        Require(QDir(QFileInfo(workspace).absolutePath()).mkdir(QFileInfo(workspace).fileName()),
            QStringLiteral("Cannot reserve a new owned workspace directory."));
        WriteJson(QDir(workspace).filePath(OwnerFilename), {{QStringLiteral("owner_token"), token}, {QStringLiteral("profile"), profile}});
        owned = true;
        QElapsedTimer elapsed; elapsed.start();
        const auto fixture = GenerateFixture(workspace, frames);
        report.insert(QStringLiteral("fixture"), fixture);
        report.insert(QStringLiteral("generation_elapsed_milliseconds"), elapsed.elapsed());
        report.insert(QStringLiteral("initial_workspace_disk"), DiskJson(Disk(workspace)));
        QJsonArray cases;
        const auto run = [&](const QString& name) {
            std::fprintf(stderr, "Running %s (%s)\n", qPrintable(name), qPrintable(profile)); std::fflush(stderr);
            auto value = LaunchCase(workspace, profile, token, name);
            const bool passed = value.value(QStringLiteral("passed")).toBool();
            cases.append(value); report.insert(QStringLiteral("cases"), cases);
            Require(passed, QStringLiteral("Resource case failed: %1: %2").arg(name, value.value(QStringLiteral("error")).toString()));
        };
        run(QStringLiteral("external-cycle"));
        run(QStringLiteral("hdf5-save")); run(QStringLiteral("zip64-save"));
        run(QStringLiteral("hdf5-cancel-write")); run(QStringLiteral("zip64-cancel-write"));
        RemoveOwned(QDir(workspace).filePath(SourceName), workspace);
        report.insert(QStringLiteral("original_source_removed_before_embedded_open"), true);
        run(QStringLiteral("hdf5-open")); run(QStringLiteral("zip64-open"));
        run(QStringLiteral("hdf5-repeat-open")); run(QStringLiteral("zip64-repeat-open"));
        run(QStringLiteral("hdf5-cancel-read")); run(QStringLiteral("zip64-cancel-read"));
        Require(cases.size() == 11, QStringLiteral("The fixed resource case set was not completed."));
        report.insert(QStringLiteral("case_count"), cases.size());
        report.insert(QStringLiteral("elapsed_milliseconds_total"), elapsed.elapsed());
        report.insert(QStringLiteral("before_cleanup_disk"), DiskJson(Disk(workspace)));
        CleanupWorkspace(workspace, token); owned = false;
        report.insert(QStringLiteral("fixture_workspace_removed"), true);
        report.insert(QStringLiteral("retention"), QStringLiteral("Only this bounded JSON report with file hashes, sizes, metrics and numeric checks; no fixture/archive/mount payload retained"));
        report.insert(QStringLiteral("passed"), true);
    } catch (const Failure& failure) { report.insert(QStringLiteral("error"), failure.message); }
    catch (const std::exception& failure) { report.insert(QStringLiteral("error"), QString::fromUtf8(failure.what())); }
    if (owned) {
        try { CleanupWorkspace(workspace, token); report.insert(QStringLiteral("fixture_workspace_removed"), true); }
        catch (const Failure& failure) { report.insert(QStringLiteral("cleanup_error"), failure.message); report.insert(QStringLiteral("fixture_workspace_removed"), false); }
    }
    try {
        WriteJson(output, report);
        std::fprintf(stdout, "%s: %s\n", report.value(QStringLiteral("passed")).toBool() ? "PASS" : "FAIL", qPrintable(output));
    } catch (const Failure& failure) { std::fprintf(stderr, "%s\n", qPrintable(failure.message)); return 2; }
    return report.value(QStringLiteral("passed")).toBool() ? 0 : 1;
}
