#include "ProjectMountLease.h"
#include "NativeFilePath.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirListing>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSet>
#include <QStorageInfo>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#endif

namespace {
constexpr qint64 MetadataLimit = 16 * 1024;
constexpr qsizetype MaximumWorkspaces = 4096;
constexpr qsizetype MaximumLeases = 4096;
constexpr qsizetype MaximumTreeEntries = 100000;
constexpr quint64 MaximumDeletionPathBytes = 16ULL * 1024 * 1024;
constexpr int MaximumPathAncestors = 1024;
constexpr auto StoreName = ".nsktsh-project-mounts-v1";
constexpr auto MarkerName = "mount.json";
constexpr auto StoreMarker = "store.json";

bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }
QString File(const QString& directory, const QString& relative)
{ return QDir(directory).filePath(relative); }
QString Absolute(const QString& path)
{ return QDir::fromNativeSeparators(QDir::cleanPath(QFileInfo(path).absoluteFilePath())); }
QString Key(const QString& path)
{
#ifdef Q_OS_WIN
    return Absolute(path).toCaseFolded();
#else
    return Absolute(path);
#endif
}
bool SameComponent(const QString& component, QLatin1StringView expected)
{
#ifdef Q_OS_WIN
    return component.compare(expected, Qt::CaseInsensitive) == 0;
#else
    return component == expected;
#endif
}
QString Uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool IsUuid(const QString& id)
{ return QRegularExpression(QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$")).match(id).hasMatch(); }
bool IsWorkspace(const QString& id) { return id.startsWith(QStringLiteral("ws-")) && IsUuid(id.mid(3)); }
bool SecretPath(const QString& path)
{
    for (const auto& part : QDir::fromNativeSeparators(path).split('/')) {
        const auto lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower.startsWith(QStringLiteral(".env")) ||
            lower.endsWith(QStringLiteral(".key")) || lower.endsWith(QStringLiteral(".pem")) || lower.endsWith(QStringLiteral(".pfx"))) return true;
    }
    return false;
}
bool SafePath(const QString& path, bool writing = false)
{
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) return false;
    QString current = Absolute(path);
    if (SecretPath(current) || (writing && current.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive))) return false;
#ifdef Q_OS_WIN
    if (current.startsWith(QStringLiteral("//?/")) || current.startsWith(QStringLiteral("//./"))) return false;
#endif
    for (int depth = 0; depth < MaximumPathAncestors; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const auto parent = info.absolutePath();
        if (Key(parent) == Key(current)) return true;
        current = parent;
    }
    return false;
}
std::filesystem::path NativePath(const QString& path)
{
#ifdef Q_OS_WIN
    // Preserve Win32 long-path support for native metadata calls, including
    // MinGW builds without a longPathAware application manifest.
    const auto native = QDir::toNativeSeparators(path);
    if (native.startsWith(QStringLiteral("\\\\?\\")) || native.startsWith(QStringLiteral("\\\\.\\")))
        return std::filesystem::path(native.toStdWString());
    const QString extended = native.startsWith(QStringLiteral("\\\\"))
        ? QStringLiteral("\\\\?\\UNC\\") + native.mid(2)
        : QStringLiteral("\\\\?\\") + native;
    return std::filesystem::path(extended.toStdWString());
#else
    return QFileInfo(path).filesystemAbsoluteFilePath();
#endif
}
// QFileInfo::exists() also returns false on lookup errors. Ownership records
// may be absent on a fresh install, but an inaccessible record proves nothing.
bool DefinitelyMissing(const QString& path)
{
    std::error_code error;
    const auto status = std::filesystem::symlink_status(NativePath(path), error);
    return status.type() == std::filesystem::file_type::not_found &&
        (!error || error == std::errc::no_such_file_or_directory);
}
bool Decimal(const QJsonValue& value, quint64& result, bool nonzero = false)
{
    if (!value.isString()) return false;
    bool ok = false;
    const auto number = value.toString().toULongLong(&ok);
    if (!ok || QString::number(number) != value.toString() || (nonzero && !number)) return false;
    result = number; return true;
}
bool Keys(const QJsonObject& object, const QStringList& keys)
{
    if (object.size() != keys.size()) return false;
    for (const auto& key : keys) if (!object.contains(key)) return false;
    return true;
}
bool Digest(const QString& value)
{ return QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(value).hasMatch(); }
QByteArray Encode(const QJsonObject& value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
bool ReadObject(const QString& path, QJsonObject& output)
{
    const QFileInfo info(path);
    if (!SafePath(path) || !info.isFile() || info.size() <= 0 || info.size() > MetadataLimit) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const auto bytes = file.read(MetadataLimit + 1);
    if (bytes.size() != info.size() || file.error() != QFile::NoError) return false;
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() || document.toJson(QJsonDocument::Compact) != bytes) return false;
    output = document.object(); return true;
}
bool Space(const QString& path, quint64 bytes, QString* diagnostic = nullptr)
{
    QStorageInfo storage(QFileInfo(path).absolutePath()); storage.refresh();
    const bool valid = storage.isValid(), ready = storage.isReady();
    const qint64 available = storage.bytesAvailable();
    const bool fits = valid && ready && available >= 0 &&
        bytes <= std::numeric_limits<quint64>::max() - ProjectMountStore::DiskReserveBytes &&
        static_cast<quint64>(available) >= bytes + ProjectMountStore::DiskReserveBytes;
    if (!fits && diagnostic) {
        const QString needed = bytes <= std::numeric_limits<quint64>::max() - ProjectMountStore::DiskReserveBytes
            ? QString::number(bytes + ProjectMountStore::DiskReserveBytes) : QStringLiteral("overflow");
        *diagnostic = QStringLiteral("storage_valid=%1; storage_ready=%2; available_bytes=%3; required_bytes=%4; reserve_bytes=%5")
            .arg(valid ? 1 : 0).arg(ready ? 1 : 0).arg(available).arg(needed).arg(ProjectMountStore::DiskReserveBytes);
    }
    return fits;
}
bool WriteObject(const QString& path, const QJsonObject& object, bool newOnly, QString* error)
{
    const auto bytes = Encode(object);
    const auto format = object.value(QStringLiteral("format")).toString();
    const QString kind = format == QStringLiteral("nsktsh-private-mount") ? QStringLiteral("workspace")
        : format == QStringLiteral("nsktsh-private-mount-lease") ? QStringLiteral("lease")
        : format == QStringLiteral("nsktsh-private-mount-store") ? QStringLiteral("store") : QStringLiteral("unknown");
    const auto objectState = object.value(QStringLiteral("state")).toString();
    const QString state = objectState == QStringLiteral("pending") || objectState == QStringLiteral("verified") || objectState == QStringLiteral("trash")
        ? objectState : QStringLiteral("none");
    const auto reject = [&](const QString& reason, const QString& detail = {}) {
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount metadata admission failed [reason=%1; kind=%2; state=%3; new_only=%4; metadata_bytes=%5; metadata_limit_bytes=%6%7].")
            .arg(reason, kind, state).arg(newOnly ? 1 : 0).arg(bytes.size()).arg(MetadataLimit)
            .arg(detail.isEmpty() ? QString() : QStringLiteral("; ") + detail));
    };
    // Preserve the original admission order and limits. Error codes and the
    // exact failing storage sample expose no caller paths or metadata values.
    if (!SafePath(path, true)) return reject(QStringLiteral("unsafe_path"));
    if (newOnly && QFileInfo::exists(path)) return reject(QStringLiteral("destination_occupied"));
    if (bytes.size() > MetadataLimit) return reject(QStringLiteral("metadata_limit"));
    QString spaceDiagnostic;
    if (!Space(path, static_cast<quint64>(bytes.size()), &spaceDiagnostic))
        return reject(QStringLiteral("storage_reserve"), spaceDiagnostic);
    QSaveFile file(path); file.setDirectWriteFallback(false);
    return (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit()) ||
        Fail(error, QCoreApplication::translate("ProjectMountStore", "Cannot atomically write mount metadata: %1").arg(file.errorString()));
}

// Ownership is registered outside all decoded payloads. An archive can contain
// arbitrary JSON, including copied mount/store markers; those bytes cannot
// enroll an unrelated directory into acquire/release/reclaim.
constexpr qint64 RegistryLimit = 1024 * 1024;
QString RegistryDirectory()
{
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return cache.isEmpty() ? QString() : File(Absolute(cache), QStringLiteral("private-mount-registry-v1"));
}
bool ReadRegistry(QJsonArray& stores, bool* missing = nullptr)
{
    if (missing) *missing = false;
    const QString directory = RegistryDirectory();
    if (directory.isEmpty() || !SafePath(directory)) return false;
    if (!QFileInfo(directory).isDir() && !DefinitelyMissing(directory)) return false;
    const QString path = File(directory, QStringLiteral("stores.json"));
    const QFileInfo info(path);
    if (!SafePath(path)) return false;
    if (DefinitelyMissing(path)) {
        stores = {};
        if (missing) *missing = true;
        return true;
    }
    if (!info.isFile() || info.size() <= 0 || info.size() > RegistryLimit) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const auto bytes = file.read(RegistryLimit + 1);
    if (bytes.size() != info.size() || file.error() != QFile::NoError) return false;
    QJsonParseError parse; const auto document = QJsonDocument::fromJson(bytes, &parse); const auto object = document.object();
    if (parse.error != QJsonParseError::NoError || !document.isObject() || document.toJson(QJsonDocument::Compact) != bytes ||
        !Keys(object, {QStringLiteral("format"), QStringLiteral("version"), QStringLiteral("stores")}) ||
        object.value(QStringLiteral("format")).toString() != QStringLiteral("nsktsh-private-mount-registry") ||
        object.value(QStringLiteral("version")) != QJsonValue(1) || !object.value(QStringLiteral("stores")).isArray()) return false;
    const auto values = object.value(QStringLiteral("stores")).toArray();
    if (values.size() > MaximumWorkspaces) return false;
    QSet<QString> roots;
    for (const auto& value : values) {
        const auto entry = value.toObject(); const auto root = entry.value(QStringLiteral("root")).toString();
        if (!value.isObject() || !Keys(entry, {QStringLiteral("root"), QStringLiteral("store_id")}) || !QFileInfo(root).isAbsolute() ||
            Absolute(root) != root || SecretPath(root) || !SameComponent(QFileInfo(root).fileName(), QLatin1String(StoreName)) ||
            !IsUuid(entry.value(QStringLiteral("store_id")).toString()) || roots.contains(Key(root))) return false;
        roots.insert(Key(root));
    }
    stores = values; return true;
}
enum class Registration { Unregistered, Registered, Invalid };
QJsonObject RegistrationEntry(const QJsonArray& stores, const QString& store)
{
    const QString key = Key(store);
    for (const auto& value : stores) {
        const auto entry = value.toObject();
        if (Key(entry.value(QStringLiteral("root")).toString()) == key) return entry;
    }
    return {};
}
Registration Registered(const QString& store, QString& identity)
{
    QJsonArray stores;
    if (!ReadRegistry(stores)) return Registration::Invalid;
    const auto entry = RegistrationEntry(stores, store);
    if (entry.isEmpty()) return Registration::Unregistered;
    identity = entry.value(QStringLiteral("store_id")).toString();
    return Registration::Registered;
}
bool Register(const QString& store, const QString& identity, QString* error, const LoadControl& control)
{
    const QString directory = RegistryDirectory();
    if (directory.isEmpty() || !SafePath(directory, true) || !QDir().mkpath(directory))
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Trusted mount-store registry is unavailable."));
    const QString lockPath = File(directory, QStringLiteral("registry.lock"));
    if (!SafePath(lockPath, true)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Trusted mount registry lock is unsafe."));
    QLockFile lock(NativeFilePath(lockPath)); lock.setStaleLockTime(0); QElapsedTimer timer; timer.start();
    while (!lock.tryLock(0)) {
        if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount registration cancelled."));
        if (timer.elapsed() >= 5000) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Trusted mount registry is busy."));
        QThread::msleep(5);
    }
    QJsonArray stores;
    if (!ReadRegistry(stores)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Trusted mount registry is invalid; unknown stores were preserved."));
    QJsonArray updated;
    const QString storeKey = Key(store);
    for (const auto& value : stores) {
        const auto entry = value.toObject();
        const QString root = entry.value(QStringLiteral("root")).toString(), rootKey = Key(root);
        if (rootKey == storeKey) {
            if (entry.value(QStringLiteral("store_id")).toString() != identity)
                return Fail(error, QCoreApplication::translate("ProjectMountStore", "Private mount store identity changed on disk."));
            return true;
        }
        if (storeKey.startsWith(rootKey + QLatin1Char('/')) || rootKey.startsWith(storeKey + QLatin1Char('/')))
            return Fail(error, QCoreApplication::translate("ProjectMountStore", "A private mount store cannot overlap another registered store."));
        if (!DefinitelyMissing(root)) updated.append(entry);
    }
    updated.append(QJsonObject{{QStringLiteral("root"), Absolute(store)}, {QStringLiteral("store_id"), identity}});
    if (updated.size() > MaximumWorkspaces) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Trusted mount registry exceeds its store limit."));
    const auto bytes = Encode({{QStringLiteral("format"), QStringLiteral("nsktsh-private-mount-registry")},
        {QStringLiteral("version"), 1}, {QStringLiteral("stores"), updated}});
    const QString target = File(directory, QStringLiteral("stores.json"));
    if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount registration cancelled."));
    if (bytes.size() > RegistryLimit || !SafePath(target, true) || !Space(target, static_cast<quint64>(bytes.size())))
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Trusted mount registry exceeds its byte or disk reserve limit."));
    QSaveFile output(target); output.setDirectWriteFallback(false);
    return (output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit()) ||
        Fail(error, QCoreApplication::translate("ProjectMountStore", "Cannot publish the trusted mount registry."));
}

struct Owner { quint64 pid = 0, token = 0; };
enum class Liveness { Alive, Dead, Unknown };
QJsonObject OwnerJson(const Owner& value)
{ return {{QStringLiteral("pid"), QString::number(value.pid)}, {QStringLiteral("creation_token"), QString::number(value.token)}}; }
bool ParseOwner(const QJsonValue& value, Owner& owner)
{
    const auto object = value.toObject();
    return value.isObject() && Keys(object, {QStringLiteral("pid"), QStringLiteral("creation_token")}) &&
        Decimal(object.value(QStringLiteral("pid")), owner.pid, true) && Decimal(object.value(QStringLiteral("creation_token")), owner.token, true);
}
#ifdef Q_OS_LINUX
std::optional<quint64> LinuxToken(quint64 pid)
{
    QFile file(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto bytes = file.read(64 * 1024 + 1);
    if (bytes.size() > 64 * 1024) return {};
    const auto close = bytes.lastIndexOf(')');
    if (close < 0) return {};
    const auto fields = bytes.mid(close + 2).simplified().split(' ');
    if (fields.size() <= 19) return {};
    bool ok = false; const auto token = fields[19].toULongLong(&ok);
    return ok && token ? std::optional<quint64>(token) : std::nullopt;
}
#endif
Liveness Inspect(const Owner& owner)
{
#ifdef Q_OS_WIN
    if (!owner.pid || owner.pid > std::numeric_limits<DWORD>::max()) return Liveness::Unknown;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, static_cast<DWORD>(owner.pid));
    if (!process) return GetLastError() == ERROR_INVALID_PARAMETER ? Liveness::Dead : Liveness::Unknown;
    const DWORD wait = WaitForSingleObject(process, 0);
    FILETIME created{}, ended{}, kernel{}, user{};
    const bool times = GetProcessTimes(process, &created, &ended, &kernel, &user) != FALSE;
    CloseHandle(process);
    if (wait == WAIT_OBJECT_0) return Liveness::Dead;
    if (wait != WAIT_TIMEOUT || !times) return Liveness::Unknown;
    const quint64 token = (static_cast<quint64>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    return token == owner.token ? Liveness::Alive : Liveness::Dead;
#elif defined(Q_OS_LINUX)
    if (!owner.pid || owner.pid > static_cast<quint64>(std::numeric_limits<pid_t>::max())) return Liveness::Unknown;
    if (::kill(static_cast<pid_t>(owner.pid), 0) < 0 && errno == ESRCH) return Liveness::Dead;
    const auto token = LinuxToken(owner.pid);
    return token ? (*token == owner.token ? Liveness::Alive : Liveness::Dead) : Liveness::Unknown;
#else
    (void)owner; return Liveness::Unknown;
#endif
}
std::optional<Owner> CurrentOwner()
{
    Owner owner; owner.pid = static_cast<quint64>(QCoreApplication::applicationPid());
#ifdef Q_OS_WIN
    FILETIME created{}, ended{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user)) return {};
    owner.token = (static_cast<quint64>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
#elif defined(Q_OS_LINUX)
    const auto token = LinuxToken(owner.pid); if (!token) return {}; owner.token = *token;
#else
    return {};
#endif
    return owner.pid && owner.token ? std::optional<Owner>(owner) : std::nullopt;
}

struct Configuration { QString id; quint64 quota = ProjectMountStore::DefaultQuotaBytes; };
QString Wrapper(const QString& store, const QString& id) { return File(File(store, QStringLiteral("workspaces")), id); }
QString Payload(const QString& store, const QString& id) { return File(Wrapper(store, id), QStringLiteral("payload")); }
QString LeasePath(const QString& wrapper, const QString& name) { return File(File(wrapper, QStringLiteral("leases")), name); }
bool ReadConfiguration(const QString& store, Configuration& result, const QString& registeredId)
{
    QJsonObject object;
    return SafePath(store) && QFileInfo(store).isDir() && ReadObject(File(store, QLatin1String(StoreMarker)), object) &&
        Keys(object, {QStringLiteral("format"), QStringLiteral("version"), QStringLiteral("store_id"), QStringLiteral("quota_bytes")}) &&
        object.value(QStringLiteral("format")).toString() == QStringLiteral("nsktsh-private-mount-store") &&
        object.value(QStringLiteral("version")) == QJsonValue(1) &&
        IsUuid(result.id = object.value(QStringLiteral("store_id")).toString()) &&
        result.id == registeredId &&
        Decimal(object.value(QStringLiteral("quota_bytes")), result.quota, true);
}
bool ReadConfiguration(const QString& store, Configuration& result)
{
    QString identity;
    return Registered(store, identity) == Registration::Registered && ReadConfiguration(store, result, identity);
}
QJsonObject ConfigurationJson(const Configuration& config)
{
    return {{QStringLiteral("format"), QStringLiteral("nsktsh-private-mount-store")}, {QStringLiteral("version"), 1},
        {QStringLiteral("store_id"), config.id}, {QStringLiteral("quota_bytes"), QString::number(config.quota)}};
}
bool Lock(QLockFile& lock, const QString& store, QString* error, const LoadControl& control)
{
    if (!SafePath(File(store, QStringLiteral("registry.lock")), true)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount registry lock path is unsafe."));
    lock.setStaleLockTime(0);
    QElapsedTimer timer; timer.start();
    while (!control.isCancelled()) {
        if (lock.tryLock(0)) return true;
        if (timer.elapsed() >= 5000) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount registry is busy; retry after the other operation finishes."));
        QThread::msleep(5);
    }
    return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount operation cancelled."));
}
bool Initialize(const QString& cacheBase, QString& store, QString* error, const LoadControl& control)
{
    if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount operation cancelled."));
    if (!SafePath(cacheBase, true) || !QDir().mkpath(cacheBase)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount cache base is unsafe or unavailable."));
    store = File(Absolute(cacheBase), QLatin1String(StoreName));
    if (!SafePath(store, true) || !QDir().mkpath(store)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Private mount store is unavailable."));
    QLockFile lock(NativeFilePath(File(store, QStringLiteral("registry.lock"))));
    if (!Lock(lock, store, error, control)) return false;
    Configuration config;
    QString registeredId;
    const Registration registration = Registered(store, registeredId);
    if (registration == Registration::Invalid)
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Trusted mount registry is invalid; existing data was preserved."));
    const QString marker = File(store, QLatin1String(StoreMarker));
    if (DefinitelyMissing(marker)) {
        for (const auto& entry : QDirListing(store, QDirListing::IteratorFlag::IncludeHidden))
            if (entry.fileName() != QStringLiteral("registry.lock")) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Unmarked mount store is preserved; choose another cache base."));
        config.id = registration == Registration::Registered ? registeredId : Uuid();
        if (registration == Registration::Unregistered && !Register(store, config.id, error, control)) return false;
        if (!WriteObject(marker, ConfigurationJson(config), true, error)) return false;
    } else if (registration == Registration::Unregistered || !ReadConfiguration(store, config, registeredId)) {
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount store marker is unregistered or invalid; existing data was preserved."));
    }
    for (const auto* name : {"workspaces", "trash"}) {
        const QString path = File(store, QLatin1String(name));
        if (!SafePath(path, true) || !QDir().mkpath(path)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount store subdirectory is unsafe or unavailable."));
    }
    return true;
}
struct Record {
    QString id, state, sourceSha, codec;
    quint64 sourceSize = 0, payloadBytes = 0;
    Owner creator;
    bool hadLease = false;
    QJsonObject object;
};
bool ReadRecord(const QString& wrapper, const Configuration& config, Record& record)
{
    if (!SafePath(wrapper) || !QFileInfo(wrapper).isDir() || !ReadObject(File(wrapper, QLatin1String(MarkerName)), record.object)) return false;
    const auto& object = record.object;
    record.id = object.value(QStringLiteral("workspace_id")).toString(); record.state = object.value(QStringLiteral("state")).toString();
    record.sourceSha = object.value(QStringLiteral("source_sha256")).toString(); record.codec = object.value(QStringLiteral("codec")).toString();
    record.hadLease = object.value(QStringLiteral("had_lease")).toBool();
    return Keys(object, {QStringLiteral("format"), QStringLiteral("version"), QStringLiteral("store_id"), QStringLiteral("workspace_id"),
        QStringLiteral("state"), QStringLiteral("source_sha256"), QStringLiteral("source_size"), QStringLiteral("payload_bytes"),
        QStringLiteral("codec"), QStringLiteral("creator"), QStringLiteral("had_lease")}) &&
        object.value(QStringLiteral("format")).toString() == QStringLiteral("nsktsh-private-mount") && object.value(QStringLiteral("version")) == QJsonValue(1) &&
        object.value(QStringLiteral("store_id")).toString() == config.id && IsWorkspace(record.id) &&
        (record.state == QStringLiteral("pending") || record.state == QStringLiteral("verified") || record.state == QStringLiteral("trash")) &&
        Digest(record.sourceSha) && Decimal(object.value(QStringLiteral("source_size")), record.sourceSize, true) &&
        record.sourceSize <= static_cast<quint64>(std::numeric_limits<qint64>::max()) &&
        Decimal(object.value(QStringLiteral("payload_bytes")), record.payloadBytes) && record.payloadBytes <= ProjectMountStore::MaximumPayloadBytes &&
        QRegularExpression(QStringLiteral("^[a-z][a-z0-9._-]{0,31}$")).match(record.codec).hasMatch() &&
        ParseOwner(object.value(QStringLiteral("creator")), record.creator) && object.value(QStringLiteral("had_lease")).isBool();
}
bool ReadLease(const QString& path, const Configuration& config, const QString& id, Owner& owner)
{
    QJsonObject object;
    const auto name = QFileInfo(path).fileName();
    return name.endsWith(QStringLiteral(".json")) && IsUuid(name.chopped(5)) && ReadObject(path, object) &&
        Keys(object, {QStringLiteral("format"), QStringLiteral("version"), QStringLiteral("store_id"), QStringLiteral("workspace_id"), QStringLiteral("lease_id"), QStringLiteral("owner")}) &&
        object.value(QStringLiteral("format")).toString() == QStringLiteral("nsktsh-private-mount-lease") && object.value(QStringLiteral("version")) == QJsonValue(1) &&
        object.value(QStringLiteral("store_id")).toString() == config.id && object.value(QStringLiteral("workspace_id")).toString() == id &&
        object.value(QStringLiteral("lease_id")).toString() == name.chopped(5) && ParseOwner(object.value(QStringLiteral("owner")), owner);
}
bool NewLease(const QString& wrapper, const Configuration& config, const QString& id, QString& name, QString* error)
{
    const auto owner = CurrentOwner();
    if (!owner) return Fail(error, QCoreApplication::translate("ProjectMountStore", "The operating system cannot establish this process creation identity."));
    const QString leaseId = Uuid(); name = leaseId + QStringLiteral(".json");
    const QJsonObject object{{QStringLiteral("format"), QStringLiteral("nsktsh-private-mount-lease")}, {QStringLiteral("version"), 1},
        {QStringLiteral("store_id"), config.id}, {QStringLiteral("workspace_id"), id}, {QStringLiteral("lease_id"), leaseId}, {QStringLiteral("owner"), OwnerJson(*owner)}};
    return WriteObject(LeasePath(wrapper, name), object, true, error);
}

// Destruction of a last shared_ptr does no filesystem work. At application
// shutdown the current task stops at its next cancellation checkpoint. Work
// left on disk keeps its ownership marker for the next process to recover.
thread_local bool cleanupWorker = false;
class CleanupQueue {
public:
    CleanupQueue() { worker_ = std::thread([this] { run(); }); }
    void push(std::function<void(const LoadControl&)> task, const QString& key = {},
              const QString& operation = QStringLiteral("release")) {
        std::lock_guard lock(mutex_);
        if (stopping_) return;
        if (!key.isEmpty() && keys_.contains(key)) return;
        tasks_.push_back({std::move(task), key, operation});
        if (!key.isEmpty()) keys_.insert(key);
        condition_.notify_all();
    }
    bool wait(int timeoutMs) {
        std::unique_lock lock(mutex_);
        const bool drained = condition_.wait_for(lock, std::chrono::milliseconds(std::max(0, timeoutMs)), [&] { return tasks_.empty() && active_ == 0; });
        if (!drained) ++timeouts_;
        return drained;
    }
    void stage(const QString& stage) {
        if (!cleanupWorker) return;
        const std::lock_guard lock(mutex_);
        stage_ = stage; stageStarted_ = std::chrono::steady_clock::now(); ++progress_;
    }
    void failure(const QString& error) {
        if (!cleanupWorker) return;
        const std::lock_guard lock(mutex_);
        taskFailed_ = true; lastError_ = error;
    }
    QJsonObject diagnostics() {
        const std::lock_guard lock(mutex_);
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = [now](auto start) { return static_cast<qint64>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count()); };
        return {{"format", "nsktsh-mount-cleanup-diagnostics"}, {"schema_version", 1},
            {"pending", static_cast<qint64>(tasks_.size())}, {"active", active_},
            {"operation", operation_}, {"stage", stage_}, {"task_elapsed_ms", active_ ? elapsed(taskStarted_) : 0},
            {"stage_elapsed_ms", active_ ? elapsed(stageStarted_) : 0}, {"progress_count", static_cast<qint64>(progress_)},
            {"completed_tasks", static_cast<qint64>(completed_)}, {"failed_tasks", static_cast<qint64>(failed_)},
            {"waits_timed_out", static_cast<qint64>(timeouts_)}, {"last_error", lastError_},
            {"last_completed_operation", lastOperation_}, {"last_completed_stage", lastStage_},
            {"last_completed_task_ms", lastDuration_}};
    }
    void stop() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            tasks_.clear();
            keys_.clear();
            condition_.notify_all();
        }
        worker_.join();
    }
private:
    void run() {
        cleanupWorker = true;
        const LoadControl control{[this] { return stopping_.load(); }, {}};
        for (;;) {
            Task task;
            {
                std::unique_lock lock(mutex_);
                condition_.wait(lock, [&] { return stopping_ || !tasks_.empty(); });
                if (stopping_) return;
                task = std::move(tasks_.front());
                tasks_.pop_front();
                ++active_;
                operation_ = task.operation; stage_ = QStringLiteral("starting");
                taskStarted_ = stageStarted_ = std::chrono::steady_clock::now(); taskFailed_ = false; ++progress_;
            }
            try { task.call(control); } catch (...) { failure(QStringLiteral("cleanup_task_exception")); }
            { std::lock_guard lock(mutex_); keys_.remove(task.key); --active_; ++completed_;
                if (taskFailed_) ++failed_;
                lastOperation_ = operation_; lastStage_ = stage_;
                lastDuration_ = static_cast<qint64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - taskStarted_).count());
                operation_.clear(); stage_ = QStringLiteral("idle"); condition_.notify_all(); }
        }
    }
    struct Task { std::function<void(const LoadControl&)> call; QString key, operation; };
    std::mutex mutex_; std::condition_variable condition_;
    std::deque<Task> tasks_; QSet<QString> keys_; int active_ = 0;
    std::atomic_bool stopping_{false};
    std::thread worker_;
    QString operation_, stage_ = QStringLiteral("idle"), lastError_, lastOperation_, lastStage_;
    std::chrono::steady_clock::time_point taskStarted_{}, stageStarted_{};
    quint64 progress_ = 0, completed_ = 0, failed_ = 0, timeouts_ = 0;
    qint64 lastDuration_ = 0;
    bool taskFailed_ = false;
};
CleanupQueue& Queue()
{
    // Keep the stopped queue address valid for handles destroyed by Qt or
    // application statics after the QCoreApplication post routines have run.
    static auto* value = [] {
        auto* queue = new CleanupQueue;
        qAddPostRoutine([] { Queue().stop(); });
        return queue;
    }();
    return *value;
}
void CleanupStage(const QString& stage) { if (cleanupWorker) Queue().stage(stage); }
void CleanupFailure(const QString& code) { if (cleanupWorker) Queue().failure(code); }

bool Tree(const QString& root, QStringList* files, QStringList* directories, quint64& bytes,
          QString* error, const LoadControl& control, quint64 maximumBytes = ProjectMountStore::MaximumPayloadBytes)
{
    if (!SafePath(root, true) || !QFileInfo(root).isDir()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed payload directory is unsafe or unavailable."));
    qsizetype count = 0; quint64 pathBytes = 0; bytes = 0;
    const auto flags = QDirListing::IteratorFlag::Recursive | QDirListing::IteratorFlag::IncludeHidden | QDirListing::IteratorFlag::IncludeBrokenSymlinks;
    for (const auto& entry : QDirListing(root, flags)) {
        CleanupStage(QStringLiteral("trash_preflight_entry"));
        if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount operation cancelled."));
        const auto info = entry.fileInfo();
        if (++count > MaximumTreeEntries || !SafePath(info.absoluteFilePath(), true) || info.isSymLink() || info.isJunction() || (!info.isFile() && !info.isDir()))
            return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed workspace contains unsafe entries or exceeds its traversal limit."));
        if (files || directories) {
            const quint64 amount = static_cast<quint64>(info.absoluteFilePath().size()) * sizeof(QChar);
            if (amount > MaximumDeletionPathBytes - pathBytes)
                return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed workspace cleanup exceeds its path-memory limit."));
            pathBytes += amount;
        }
        if (info.isDir()) { if (directories) directories->append(info.absoluteFilePath()); }
        else {
            if (info.size() < 0 || static_cast<quint64>(info.size()) > maximumBytes - std::min(bytes, maximumBytes))
                return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed workspace exceeds its payload byte limit."));
            bytes += static_cast<quint64>(info.size()); if (files) files->append(info.absoluteFilePath());
        }
    }
    return true;
}
bool TrashName(const QString& name, const QString& id)
{ return name.startsWith(id + QLatin1Char('-')) && IsUuid(name.mid(id.size() + 1)); }
void DeleteTrash(const QString& store, const QString& path, const LoadControl& control)
{
    CleanupStage(QStringLiteral("trash_registry_validate"));
    Configuration config; Record record;
    if (control.isCancelled() || !SafePath(path, true) || Key(QFileInfo(path).absolutePath()) != Key(File(store, QStringLiteral("trash"))) ||
        !ReadConfiguration(store, config) || !ReadRecord(path, config, record) ||
        !TrashName(QFileInfo(path).fileName(), record.id)) { if (!control.isCancelled()) CleanupFailure(QStringLiteral("trash_registry_validation_failed")); return; }
    QStringList files, directories; quint64 bytes = 0; QString error;
    CleanupStage(QStringLiteral("trash_preflight"));
    if (!Tree(path, &files, &directories, bytes, &error, control,
              ProjectMountStore::MaximumPayloadBytes + ProjectMountStore::WorkspaceOverheadBytes)) {
        if (!control.isCancelled()) CleanupFailure(QStringLiteral("trash_preflight_failed")); return;
    }
    // Preflight the complete bounded tree first. Never follow links or consume
    // an arbitrary directory supplied by a manifest as a deletion target.
    const QString marker = File(path, QLatin1String(MarkerName));
    for (const auto& file : files) {
        if (Key(file) == Key(marker)) continue;
        CleanupStage(QStringLiteral("trash_file_remove"));
        if (control.isCancelled() || !SafePath(file, true) || !QFile::remove(file)) {
            if (!control.isCancelled()) CleanupFailure(QStringLiteral("trash_file_remove_failed")); return;
        }
    }
    std::sort(directories.begin(), directories.end(), [](const auto& a, const auto& b) { return a.size() > b.size(); });
    for (const auto& directory : directories) {
        CleanupStage(QStringLiteral("trash_directory_remove"));
        if (control.isCancelled() || !SafePath(directory, true) || !QDir().rmdir(directory)) {
            if (!control.isCancelled()) CleanupFailure(QStringLiteral("trash_directory_remove_failed")); return;
        }
    }
    // Retain the ownership marker until all payload/lease files are gone, so
    // a crash during deletion can be resumed without adopting unknown data.
    CleanupStage(QStringLiteral("trash_marker_remove"));
    if (!control.isCancelled() && SafePath(marker, true) && QFile::remove(marker) && SafePath(path, true)) {
        CleanupStage(QStringLiteral("trash_root_remove"));
        if (!QDir().rmdir(path)) CleanupFailure(QStringLiteral("trash_root_remove_failed"));
        else CleanupStage(QStringLiteral("trash_complete"));
    } else if (!control.isCancelled()) CleanupFailure(QStringLiteral("trash_marker_remove_failed"));
}
void ScheduleTrash(const QString& store, const QString& path)
{
    Queue().push([store, path](const LoadControl& control) { DeleteTrash(store, path, control); },
                 QStringLiteral("trash:") + Key(path), QStringLiteral("delete_trash"));
}
bool Retire(const QString& store, const QString& wrapper, Record record, QString* error)
{
    CleanupStage(QStringLiteral("retire_validate"));
    if (!SafePath(wrapper, true) || Key(QFileInfo(wrapper).absolutePath()) != Key(File(store, QStringLiteral("workspaces"))) ||
        QFileInfo(wrapper).fileName() != record.id) { CleanupFailure(QStringLiteral("retire_validation_failed")); return Fail(error, QCoreApplication::translate("ProjectMountStore", "Refusing to retire an unconfined workspace.")); }
    // The atomic move is the retirement marker. No new metadata allocation is
    // needed here: reclamation must still work below the disk reserve.
    const QString trash = File(File(store, QStringLiteral("trash")), record.id + QLatin1Char('-') + Uuid());
    CleanupStage(QStringLiteral("retire_rename"));
    if (!SafePath(trash, true) || QFileInfo::exists(trash) || !QDir().rename(wrapper, trash))
        { CleanupFailure(QStringLiteral("retire_rename_failed")); return Fail(error, QCoreApplication::translate("ProjectMountStore", "Cannot atomically retire an unused mount workspace.")); }
    CleanupStage(QStringLiteral("retire_schedule_trash"));
    ScheduleTrash(store, trash); return true;
}
bool Holders(const QString& wrapper, const Configuration& config, const Record& record,
             bool& retained, QString* error, const LoadControl& control)
{
    retained = false;
    const QString directory = File(wrapper, QStringLiteral("leases"));
    if (!SafePath(directory, true)) { retained = true; return true; }
    if (DefinitelyMissing(directory)) {
        // Once a lease existed, disappearance of its directory has unknown
        // provenance. Preserve the workspace instead of assuming no owners.
        retained = record.hadLease;
        return true;
    }
    std::error_code iteratorError;
    std::filesystem::directory_iterator entry(NativePath(directory), iteratorError), end;
    qsizetype count = 0;
    for (; !iteratorError && entry != end; entry.increment(iteratorError)) {
        if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount operation cancelled."));
        if (++count > MaximumLeases) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount lease count exceeds its bounded registry limit."));
        const QString path = File(directory, QFileInfo(entry->path().filename()).fileName());
        Owner owner;
        if (!ReadLease(path, config, record.id, owner) || Inspect(owner) != Liveness::Dead) { retained = true; continue; }
        if (!SafePath(path, true) || !QFile::remove(path)) retained = true;
    }
    if (iteratorError) retained = true;
    return true;
}
bool ReclaimLocked(const QString& store, const Configuration& config, QString* error, const LoadControl& control)
{
    qsizetype count = 0;
    const auto flags = QDirListing::IteratorFlag::IncludeHidden | QDirListing::IteratorFlag::IncludeBrokenSymlinks;
    for (const auto& entry : QDirListing(File(store, QStringLiteral("workspaces")), flags)) {
        if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount operation cancelled."));
        if (++count > MaximumWorkspaces) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount workspace registry exceeds its bounded limit."));
        Record record;
        if (!IsWorkspace(entry.fileName()) || !ReadRecord(entry.absoluteFilePath(), config, record) || record.id != entry.fileName()) continue;
        bool retained = true;
        if (!Holders(entry.absoluteFilePath(), config, record, retained, error, control)) return false;
        if (!retained && (record.hadLease || Inspect(record.creator) == Liveness::Dead) && !Retire(store, entry.absoluteFilePath(), record, error)) return false;
    }
    count = 0;
    for (const auto& entry : QDirListing(File(store, QStringLiteral("trash")), flags)) {
        if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount operation cancelled."));
        if (++count > MaximumWorkspaces) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount trash registry exceeds its bounded limit."));
        Record record;
        if (ReadRecord(entry.absoluteFilePath(), config, record) && TrashName(entry.fileName(), record.id))
            ScheduleTrash(store, entry.absoluteFilePath());
    }
    return true;
}
void Release(const QString& store, const QString& id, const QString& leaseName, const LoadControl& control)
{
    CleanupStage(QStringLiteral("release_registry_validate"));
    Configuration config;
    if (control.isCancelled() || !SafePath(store, true) || !ReadConfiguration(store, config)) {
        if (!control.isCancelled()) CleanupFailure(QStringLiteral("release_registry_validation_failed")); return;
    }
    QLockFile lock(NativeFilePath(File(store, QStringLiteral("registry.lock")))); QString error;
    CleanupStage(QStringLiteral("release_registry_lock_wait"));
    if (!Lock(lock, store, &error, control)) { if (!control.isCancelled()) CleanupFailure(QStringLiteral("release_registry_lock_failed")); return; }
    CleanupStage(QStringLiteral("release_registry_locked"));
    if (!ReadConfiguration(store, config)) { CleanupFailure(QStringLiteral("release_locked_registry_validation_failed")); return; }
    const QString wrapper = Wrapper(store, id); Record record; Owner owner;
    const QString lease = LeasePath(wrapper, leaseName); const auto current = CurrentOwner();
    CleanupStage(QStringLiteral("release_lease_validate"));
    if (control.isCancelled() || !current || !ReadRecord(wrapper, config, record) || record.id != id || !ReadLease(lease, config, id, owner) ||
        owner.pid != current->pid || owner.token != current->token || !SafePath(lease, true)) {
        if (!control.isCancelled()) CleanupFailure(QStringLiteral("release_lease_validation_failed")); return;
    }
    CleanupStage(QStringLiteral("release_lease_remove"));
    if (!QFile::remove(lease)) { CleanupFailure(QStringLiteral("release_lease_remove_failed")); return; }
    bool retained = true;
    CleanupStage(QStringLiteral("release_holders"));
    if (Holders(wrapper, config, record, retained, &error, control) && !retained && !control.isCancelled())
        Retire(store, wrapper, record, &error);
    else if (!error.isEmpty()) CleanupFailure(QStringLiteral("release_holders_failed"));
    else CleanupStage(QStringLiteral("release_retained"));
}
bool LocateLexical(const QString& absolute, QString& store, QString& id, QString& root, QString* error)
{
    if (SecretPath(absolute)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount path is not a permitted input."));
    QJsonArray registrations;
    bool registryRead = false, registryMissing = false, hasUnregisteredMarker = false, reachedRoot = false;
    QString registeredAncestor;
    QJsonObject registration;
    QString current = absolute;
    for (int depth = 0; depth < MaximumPathAncestors; ++depth) {
        const QFileInfo info(current);
        if (SameComponent(info.fileName(), QLatin1String(StoreName))) {
            if (!registryRead) {
                if (!ReadRegistry(registrations, &registryMissing))
                    return Fail(error, QCoreApplication::translate("ProjectMountStore", "Trusted mount registry is unreadable or invalid."));
                registryRead = true;
            }
            const auto entry = RegistrationEntry(registrations, current);
            if (!entry.isEmpty()) {
                registeredAncestor = current;
                registration = entry;
            } else if (registryMissing && !DefinitelyMissing(File(current, QLatin1String(StoreMarker)))) {
                hasUnregisteredMarker = true;
            }
        }
        const QString parent = info.absolutePath();
        if (Key(parent) == Key(current)) { reachedRoot = true; break; }
        current = parent;
    }
    if (!reachedRoot) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount path exceeds its ancestor limit."));
    if (hasUnregisteredMarker)
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Trusted mount registry is missing for a marked store."));
    if (registeredAncestor.isEmpty()) { root.clear(); return true; }

    // Classify from the outer registered store. A nested marker or registry
    // from an archive cannot hide the administrative paths of that store.
    const auto relative = absolute.mid(registeredAncestor.size() + 1).split(QLatin1Char('/'));
    if (relative.size() < 3 || !SameComponent(relative[0], QLatin1String("workspaces")) ||
        !SameComponent(relative[2], QLatin1String("payload")))
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount administration paths are not payload inputs."));
    id = relative[1];
#ifdef Q_OS_WIN
    id = id.toLower();
#endif
    if (!IsWorkspace(id)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed workspace has an invalid identifier."));
    store = registration.value(QStringLiteral("root")).toString();
    root = Payload(store, id);
    Configuration config;
    Record record;
    if (!SafePath(absolute) || !ReadConfiguration(store, config, registration.value(QStringLiteral("store_id")).toString()) ||
        !ReadRecord(Wrapper(store, id), config, record) || record.id != id || record.state != QStringLiteral("verified") ||
        !SafePath(root) || !QFileInfo(root).isDir())
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed workspace is unsafe, expired, pending or has an invalid marker."));
    return true;
}
bool Locate(const QString& path, QString& store, QString& id, QString& root, QString* error)
{
    if (path.isEmpty()) { root.clear(); return true; }
    const QString absolute = Absolute(path);
    if (!LocateLexical(absolute, store, id, root, error)) return false;
    if (!root.isEmpty()) return true;

    // An outside junction or symbolic link can point into a managed payload.
    // Check the nearest existing ancestor as save targets can be new files.
    QString ancestor = absolute;
    for (int depth = 0; depth < MaximumPathAncestors; ++depth) {
        const QFileInfo info(ancestor);
        // The Qt Windows canonical path walker follows symlinks, while the
        // native canonical path also resolves directory junctions.
        std::error_code canonicalError;
        const auto nativeCanonical = std::filesystem::canonical(NativePath(ancestor), canonicalError);
        const QString canonical = canonicalError ? QString() : QFileInfo(nativeCanonical).filePath();
        if (!canonical.isEmpty()) {
            const auto suffix = absolute.mid(ancestor.size());
            const QString target = Absolute(QDir(canonical).filePath(suffix.startsWith(QLatin1Char('/')) ? suffix.mid(1) : suffix));
            if (Key(target) == Key(absolute)) return true;
            QString targetStore, targetId, targetRoot;
            if (!LocateLexical(target, targetStore, targetId, targetRoot, error)) return false;
            return targetRoot.isEmpty() || Fail(error, QCoreApplication::translate("ProjectMountStore", "An alias into a managed workspace is not a permitted path."));
        }
        const QString parent = info.absolutePath();
        if (Key(parent) == Key(ancestor)) return true;
        ancestor = parent;
    }
    return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount path exceeds its ancestor limit."));
}
bool Usage(const QString& store, const Configuration& config, quint64& bytes, QString* error, const LoadControl& control)
{
    bytes = 0; qsizetype count = 0;
    for (const auto& entry : QDirListing(File(store, QStringLiteral("workspaces")), QDirListing::IteratorFlag::IncludeHidden)) {
        if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount operation cancelled."));
        if (++count > MaximumWorkspaces) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount registry exceeds its workspace limit."));
        Record record;
        if (!ReadRecord(entry.absoluteFilePath(), config, record) || record.id != entry.fileName()) continue;
        quint64 actual = 0;
        if (!Tree(File(entry.absoluteFilePath(), QStringLiteral("payload")), nullptr, nullptr, actual, error, control)) return false;
        const quint64 charged = std::max(actual, record.payloadBytes) + ProjectMountStore::WorkspaceOverheadBytes;
        if (charged > std::numeric_limits<quint64>::max() - bytes) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount quota accounting overflows."));
        bytes += charged;
    }
    return true;
}
} // namespace

ProjectMountHandle::ProjectMountHandle(QString storeDirectory, QString workspaceId, QString leaseName)
    : storeDirectory_(std::move(storeDirectory)), workspaceId_(std::move(workspaceId)), leaseName_(std::move(leaseName)) {}
ProjectMountHandle::~ProjectMountHandle()
{
    try {
        const auto store = storeDirectory_, id = workspaceId_, lease = leaseName_;
        Queue().push([store, id, lease](const LoadControl& control) { Release(store, id, lease, control); });
    } catch (...) { /* Keep the durable lease; dead-owner recovery remains safe. */ }
}
QString ProjectMountHandle::rootDirectory() const { return Payload(storeDirectory_, workspaceId_); }
QString ProjectMountHandle::workspaceId() const { return workspaceId_; }

bool ProjectMountStore::beginPrivate(const QString& cacheBase, const QString& sourceSha256, qint64 sourceSize,
    quint64 payloadBytes, const QString& codec, ProjectMountLease& outLease, QString* error, const LoadControl& control)
try {
    if (error) error->clear();
    if (!Digest(sourceSha256) || sourceSize <= 0 || payloadBytes > MaximumPayloadBytes ||
        !QRegularExpression(QStringLiteral("^[a-z][a-z0-9._-]{0,31}$")).match(codec).hasMatch())
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Private mount source identity, codec or payload limit is invalid."));
    if (!control.isCancelled()) (void)Queue();
    QString store;
    if (!Initialize(cacheBase, store, error, control)) return false;
    QLockFile lock(NativeFilePath(File(store, QStringLiteral("registry.lock"))));
    Configuration config;
    if (!Lock(lock, store, error, control) || !ReadConfiguration(store, config)) return Fail(error, control.isCancelled() ? QCoreApplication::translate("ProjectMountStore", "Mount operation cancelled.") : QCoreApplication::translate("ProjectMountStore", "Mount registry is unavailable."));
    if (!ReclaimLocked(store, config, error, control)) return false;
    quint64 used = 0;
    const quint64 charged = payloadBytes + WorkspaceOverheadBytes;
    if (!Usage(store, config, used, error, control)) return false;
    if (used > config.quota || charged > config.quota - used) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Private mount cache quota is exhausted; close unused projects or increase its budget."));
    if (!Space(File(store, QStringLiteral("reservation")), charged)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Private mount requires payload space and a 64 MiB disk reserve."));
    const auto owner = CurrentOwner();
    if (!owner) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Cannot establish a safe process creation identity for this mount."));
    const QString id = QStringLiteral("ws-") + Uuid(); const QString wrapper = Wrapper(store, id);
    if (!SafePath(wrapper, true) || !QDir().mkdir(wrapper)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Cannot create an independent private mount directory."));
    QString leaseName;
    bool handedOff = false;
    const auto rollback = qScopeGuard([&] {
        if (handedOff) return;
        Record created;
        if (ReadRecord(wrapper, config, created) && created.id == id) {
            if (!leaseName.isEmpty()) {
                const QString leasePath = LeasePath(wrapper, leaseName); Owner leaseOwner;
                if (ReadLease(leasePath, config, id, leaseOwner) && leaseOwner.pid == owner->pid &&
                    leaseOwner.token == owner->token && SafePath(leasePath, true)) QFile::remove(leasePath);
            }
            bool retained = true; QString ignored;
            if (Holders(wrapper, config, created, retained, &ignored, {}) && !retained)
                Retire(store, wrapper, created, &ignored);
        } else if (SafePath(wrapper, true)) QDir().rmdir(wrapper); // Only succeeds for this fresh empty directory.
    });
    QJsonObject record{{QStringLiteral("format"), QStringLiteral("nsktsh-private-mount")}, {QStringLiteral("version"), 1},
        {QStringLiteral("store_id"), config.id}, {QStringLiteral("workspace_id"), id}, {QStringLiteral("state"), QStringLiteral("pending")},
        {QStringLiteral("source_sha256"), sourceSha256}, {QStringLiteral("source_size"), QString::number(sourceSize)},
        {QStringLiteral("payload_bytes"), QString::number(payloadBytes)}, {QStringLiteral("codec"), codec},
        {QStringLiteral("creator"), OwnerJson(*owner)}, {QStringLiteral("had_lease"), false}};
    if (!WriteObject(File(wrapper, QLatin1String(MarkerName)), record, true, error)) return false;
    if (!QDir().mkdir(File(wrapper, QStringLiteral("payload"))) || !QDir().mkdir(File(wrapper, QStringLiteral("leases"))))
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Cannot create the private payload and lease directories."));
    if (!NewLease(wrapper, config, id, leaseName, error)) return false;
    record.insert(QStringLiteral("had_lease"), true);
    if (!WriteObject(File(wrapper, QLatin1String(MarkerName)), record, false, error)) return false;
    auto candidate = ProjectMountLease(new ProjectMountHandle(store, id, leaseName));
    if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount operation cancelled."));
    outLease = std::move(candidate); handedOff = true; return true;
} catch (...) { return Fail(error, QCoreApplication::translate("ProjectMountStore", "Private mount creation failed; existing workspaces were preserved.")); }

bool ProjectMountStore::publishVerified(const ProjectMountLease& lease, QString* error, const LoadControl& control)
try {
    if (error) error->clear();
    if (!lease || control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount publication cancelled or has no lease."));
    const QString store = lease->storeDirectory_; Configuration config;
    QLockFile lock(NativeFilePath(File(store, QStringLiteral("registry.lock"))));
    if (!Lock(lock, store, error, control)) return false;
    if (!ReadConfiguration(store, config)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount registry marker changed or is invalid."));
    const QString wrapper = Wrapper(store, lease->workspaceId_); Record record; Owner owner;
    const auto current = CurrentOwner();
    if (!current || !ReadRecord(wrapper, config, record) || record.id != lease->workspaceId_ ||
        !ReadLease(LeasePath(wrapper, lease->leaseName_), config, record.id, owner) || owner.pid != current->pid || owner.token != current->token ||
        (record.state != QStringLiteral("pending") && record.state != QStringLiteral("verified")))
        return Fail(error, QCoreApplication::translate("ProjectMountStore", "Private mount publication has an invalid owner or marker."));
    quint64 actual = 0;
    if (!Tree(lease->rootDirectory(), nullptr, nullptr, actual, error, control)) return false;
    if (actual > record.payloadBytes) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Private mount payload exceeded its reserved byte count."));
    if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount publication cancelled."));
    record.object.insert(QStringLiteral("state"), QStringLiteral("verified"));
    return WriteObject(File(wrapper, QLatin1String(MarkerName)), record.object, false, error);
} catch (...) { return Fail(error, QCoreApplication::translate("ProjectMountStore", "Private mount publication failed.")); }

bool ProjectMountStore::managedRoot(const QString& path, QString& outRoot, QString* error)
try {
    if (error) error->clear(); QString store, id, root;
    if (!Locate(path, store, id, root, error)) return false;
    outRoot = root; return true;
} catch (...) { return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed path classification failed.")); }

bool ProjectMountStore::retainPaths(const QStringList& paths, ProjectMountLeaseSet& outSet,
    QString* error, const LoadControl& control)
try {
    if (error) error->clear(); ProjectMountLeaseSet candidate; QSet<QString> roots;
    for (const auto& path : paths) {
        if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount retain operation cancelled."));
        QString store, id, root;
        if (!Locate(path, store, id, root, error)) return false;
        if (root.isEmpty() || roots.contains(Key(root))) continue;
        if (!SafePath(store, true)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed mount lease storage is read-only or unsafe."));
        QLockFile lock(NativeFilePath(File(store, QStringLiteral("registry.lock")))); Configuration config;
        if (!Lock(lock, store, error, control)) return false;
        if (!ReadConfiguration(store, config)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount registry marker changed or is invalid."));
        Record record; const QString wrapper = Wrapper(store, id);
        if (!ReadRecord(wrapper, config, record) || record.id != id || record.state != QStringLiteral("verified") || !SafePath(root, true) || !QFileInfo(root).isDir())
            return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed workspace expired before its lease could be retained."));
        qsizetype count = 0;
        for (const auto& entry : QDirListing(File(wrapper, QStringLiteral("leases")), QDirListing::IteratorFlag::IncludeHidden)) {
            (void)entry;
            if (++count >= MaximumLeases) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed workspace has too many lease records."));
        }
        QString name; if (!NewLease(wrapper, config, id, name, error)) return false;
        candidate.push_back(ProjectMountLease(new ProjectMountHandle(store, id, name))); roots.insert(Key(root));
    }
    if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount retain operation cancelled."));
    outSet = std::move(candidate); return true;
} catch (...) { return Fail(error, QCoreApplication::translate("ProjectMountStore", "Managed workspace retain failed.")); }

bool ProjectMountStore::reclaim(const QString& cacheBase, QString* error, const LoadControl& control)
try {
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount cleanup cancelled."));
    const QString store = File(Absolute(cacheBase), QLatin1String(StoreName));
    if (!SafePath(cacheBase, true) || !SafePath(store, true)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount cleanup base is unsafe."));
    if (!QFileInfo::exists(store)) return true;
    Configuration config;
    if (!ReadConfiguration(store, config)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Unmarked or invalid mount store was preserved."));
    (void)Queue();
    QLockFile lock(NativeFilePath(File(store, QStringLiteral("registry.lock"))));
    if (!Lock(lock, store, error, control)) return false;
    if (!ReadConfiguration(store, config)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount registry marker changed or is invalid."));
    return ReclaimLocked(store, config, error, control);
} catch (...) { return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount cleanup failed; unverified data was preserved.")); }

bool ProjectMountStore::setQuotaBytes(const QString& cacheBase, quint64 quotaBytes, QString* error, const LoadControl& control)
try {
    if (error) error->clear();
    if (quotaBytes < WorkspaceOverheadBytes) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount quota is smaller than one workspace's metadata reserve."));
    QString store; if (!Initialize(cacheBase, store, error, control)) return false;
    QLockFile lock(NativeFilePath(File(store, QStringLiteral("registry.lock")))); Configuration config;
    if (!Lock(lock, store, error, control)) return false;
    if (!ReadConfiguration(store, config)) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount registry marker changed or is invalid."));
    if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount quota change cancelled."));
    config.quota = quotaBytes;
    return WriteObject(File(store, QLatin1String(StoreMarker)), ConfigurationJson(config), false, error);
} catch (...) { return Fail(error, QCoreApplication::translate("ProjectMountStore", "Mount quota update failed.")); }

bool ProjectMountStore::waitForCleanup(int timeoutMs) { return Queue().wait(timeoutMs); }
QJsonObject ProjectMountStore::cleanupDiagnostics() { return Queue().diagnostics(); }
