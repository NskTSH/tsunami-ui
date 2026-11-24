#include "SolverRunStore.h"
#include "NativeFilePath.h"

#include "ResultDataset.h"
#include "SolverInputSnapshot.h"
#include "TerminalRunManifest.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QLockFile>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStorageInfo>
#include <QStandardPaths>
#include <QUuid>

#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <cerrno>
#include <csignal>
#endif

namespace {
constexpr quint64 ReserveBytes = 64ULL * 1024 * 1024;
const QString RequestFile = QStringLiteral("request.json");
const QString StateFile = QStringLiteral("state.json");
const QString OutcomeFile = QStringLiteral("outcome.json");
const QString InputsFile = QStringLiteral("inputs.tsunamiproj");
const QString PreparedFile = QStringLiteral("prepared-input/manifest.json");
const QString BindingFile = QStringLiteral("execution-binding.json");
const QString LogFile = QStringLiteral("run.log");
const QString CancelFile = QStringLiteral("cancel.request");

bool Fail(QString* error, const QString& text)
{ if (error) *error = text; return false; }

QString Sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }

QByteArray Encode(const QJsonObject& object)
{ return QJsonDocument(object).toJson(QJsonDocument::Compact); }

bool Id(const QString& value)
{
    static const QRegularExpression expression(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,47}$"));
    return expression.match(value).hasMatch();
}

bool Code(const QString& value)
{
    static const QRegularExpression expression(QStringLiteral("^[a-z][a-z0-9_]{0,63}$"));
    return expression.match(value).hasMatch();
}

bool Digest(const QString& value, bool empty = false)
{
    static const QRegularExpression expression(QStringLiteral("^[0-9a-f]{64}$"));
    return (empty && value.isEmpty()) || expression.match(value).hasMatch();
}

bool Text(const QString& value, qsizetype maximum, bool empty = false)
{
    return (empty || !value.isEmpty()) && !value.contains(QChar(0)) &&
        value.toUtf8().size() <= maximum && QString::fromUtf8(value.toUtf8()) == value;
}

bool Decimal(const QJsonValue& value, quint64& output, bool nonzero = false)
{
    if (!value.isString()) return false;
    const QString text = value.toString();
    bool ok = false;
    const quint64 number = text.toULongLong(&ok, 10);
    if (!ok || QString::number(number) != text || (nonzero && number == 0)) return false;
    output = number;
    return true;
}

bool Keys(const QJsonObject& object, const QStringList& keys)
{
    if (object.size() != keys.size()) return false;
    for (const auto& key : keys) if (!object.contains(key)) return false;
    return true;
}

bool SafePath(const QString& path, bool write = false)
{
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) return false;
    const QString absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (write && absolute.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive)) return false;
    for (const auto& part : absolute.split('/')) {
        const QString lower = part.toLower();
        if (lower == QStringLiteral("secrets") || lower.startsWith(QStringLiteral(".env")) ||
            lower.endsWith(QStringLiteral(".key")) || lower.endsWith(QStringLiteral(".pem")) ||
            lower.endsWith(QStringLiteral(".pfx"))) return false;
    }
    QString current = absolute;
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const QString parent = info.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}

bool JobPath(const QString& path, bool write = false)
{
    const QFileInfo info(path);
    return SafePath(path, write) && info.isDir() && Id(info.fileName()) &&
        QFileInfo(info.absolutePath()).fileName() == QStringLiteral("solver-jobs");
}

QString File(const QString& directory, const QString& relative)
{ return QDir(directory).filePath(relative); }

QString PackagePath(const QString& job)
{
    const QDir catalog(QFileInfo(job).absolutePath());
    return QDir::cleanPath(File(catalog.absoluteFilePath(QStringLiteral("..")), QStringLiteral("runs/") + QFileInfo(job).fileName()));
}

bool DiskReserve(const QString& path, quint64 extra = 0)
{
    QStorageInfo storage(QFileInfo(path).absolutePath());
    storage.refresh();
    return storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0 &&
        extra <= std::numeric_limits<quint64>::max() - ReserveBytes &&
        static_cast<quint64>(storage.bytesAvailable()) >= ReserveBytes + extra;
}

bool ReadBytes(const QString& path, qint64 maximum, QByteArray& bytes, QString* error)
{
    const QFileInfo info(path);
    if (!SafePath(path) || !info.isFile() || info.size() < 0 || info.size() > maximum)
        return Fail(error, QStringLiteral("Solver journal file is missing, unsafe or oversized: %1").arg(info.fileName()));
#ifdef Q_OS_WIN
    // QFile's ordinary Windows reader shares read/write, but not delete access.
    // A monitor holding that handle prevents atomic replacement of state.json.
    // Share delete/rename and read the opened generation:
    // an atomic replacement leaves this old snapshot valid until CloseHandle.
    struct ReadHandle {
        HANDLE value = INVALID_HANDLE_VALUE;
        ~ReadHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    };
    const QString native = NativeFilePath(path);
    ReadHandle input{CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (input.value == INVALID_HANDLE_VALUE)
        return Fail(error, QStringLiteral("Cannot open solver journal %1 (Windows error %2).")
            .arg(info.fileName()).arg(static_cast<quint64>(GetLastError())));
    LARGE_INTEGER openedSize{};
    BY_HANDLE_FILE_INFORMATION openedInfo{};
    if (GetFileType(input.value) != FILE_TYPE_DISK || !GetFileInformationByHandle(input.value, &openedInfo) ||
        (openedInfo.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
        !GetFileSizeEx(input.value, &openedSize) || openedSize.QuadPart < 0 || openedSize.QuadPart > maximum)
        return Fail(error, QStringLiteral("Opened solver journal is unsafe or oversized: %1").arg(info.fileName()));
    QByteArray candidate(static_cast<qsizetype>(openedSize.QuadPart + 1), Qt::Uninitialized);
    qint64 completed = 0;
    while (completed <= openedSize.QuadPart) {
        const DWORD wanted = static_cast<DWORD>(qMin(qint64{64 * 1024}, openedSize.QuadPart + 1 - completed));
        DWORD received = 0;
        if (!ReadFile(input.value, candidate.data() + completed, wanted, &received, nullptr))
            return Fail(error, QStringLiteral("Cannot read solver journal %1 (Windows error %2).")
                .arg(info.fileName()).arg(static_cast<quint64>(GetLastError())));
        if (received == 0) break;
        completed += received;
    }
    LARGE_INTEGER finalSize{};
    if (completed != openedSize.QuadPart || !GetFileSizeEx(input.value, &finalSize) || finalSize.QuadPart != openedSize.QuadPart)
        return Fail(error, QStringLiteral("Solver journal file changed while reading."));
    candidate.resize(static_cast<qsizetype>(completed));
#else
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly)) return Fail(error, input.errorString());
    // Metadata gathered by pathname can describe a different generation if an
    // atomic writer replaced it before open. The open handle fixes the version.
    const qint64 openedSize = input.size();
    if (openedSize < 0 || openedSize > maximum)
        return Fail(error, QStringLiteral("Opened solver journal is oversized."));
    const QByteArray candidate = input.read(maximum + 1);
    if (candidate.size() > maximum || input.error() != QFile::NoError || candidate.size() != openedSize || input.size() != openedSize)
        return Fail(error, QStringLiteral("Solver journal file changed while reading."));
#endif
    bytes = candidate;
    return true;
}

bool ReadObject(const QString& path, const QString& format, QJsonObject& object,
                QByteArray& bytes, QString* error, bool* unsupported = nullptr)
{
    if (!ReadBytes(path, SolverRunStore::MaximumMetadataBytes, bytes, error)) return false;
    QJsonParseError parse;
    const QJsonDocument json = QJsonDocument::fromJson(bytes, &parse);
    if (parse.error != QJsonParseError::NoError || !json.isObject() || json.toJson(QJsonDocument::Compact) != bytes)
        return Fail(error, QStringLiteral("Solver journal JSON is invalid or ambiguous."));
    object = json.object();
    if (object.value(QStringLiteral("format")).toString() != format)
        return Fail(error, QStringLiteral("Solver journal format is unsupported."));
    const QJsonValue version = object.value(QStringLiteral("schema_version"));
    if (!version.isDouble() || version.toDouble() < 1 || !std::isfinite(version.toDouble()) ||
        std::floor(version.toDouble()) != version.toDouble())
        return Fail(error, QStringLiteral("Solver journal version is invalid."));
    if (version.toDouble() != 1) {
        if (unsupported) *unsupported = true;
        return Fail(error, QStringLiteral("Solver journal schema version is unsupported."));
    }
    return true;
}

bool AtomicBytes(const QString& path, const QByteArray& bytes, bool createOnly, QString* error)
{
    const QFileInfo destination(path);
    if (!SafePath(path, true) || !QFileInfo(path).absoluteDir().exists() ||
        (QFileInfo::exists(path) && (createOnly || !QFileInfo(path).isFile())) ||
        (destination.exists() && !destination.isWritable()) ||
        !DiskReserve(path, static_cast<quint64>(bytes.size())))
        return Fail(error, QStringLiteral("Solver journal destination is unavailable or its disk reserve is exhausted."));
#ifdef Q_OS_WIN
    // Legacy FileRenameInfo/MoveFileEx refuse open destinations. ReplaceFileW
    // permits them but exposes a missing-name window to concurrent monitors.
    // Use one Windows 10+ POSIX rename operation: the target name remains
    // present, old readers keep their generation, and new readers see the new
    // generation. Unsupported filesystems fail without retry or overwrite.
    struct TemporaryJournal {
        QString nativePath;
        HANDLE handle = INVALID_HANDLE_VALUE;
        bool created = false, published = false;
        ~TemporaryJournal()
        {
            if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
            if (created && !published) DeleteFileW(reinterpret_cast<LPCWSTR>(nativePath.utf16()));
        }
    };
    const QString temporaryPath = destination.absoluteDir().filePath(
        QStringLiteral(".journal-%1.tmp").arg(QUuid::createUuid().toString(QUuid::Id128)));
    if (!SafePath(temporaryPath, true)) return Fail(error, QStringLiteral("Solver journal staging path is unsafe."));
    TemporaryJournal temporary;
    temporary.nativePath = NativeFilePath(temporaryPath);
    const auto nativeError = [&](const QString& operation, DWORD code) {
        return Fail(error, QStringLiteral("Cannot atomically publish solver journal %1 (%2, Windows error %3).")
            .arg(destination.fileName(), operation).arg(static_cast<quint64>(code)));
    };
    temporary.handle = CreateFileW(reinterpret_cast<LPCWSTR>(temporary.nativePath.utf16()), GENERIC_WRITE | DELETE,
        FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (temporary.handle == INVALID_HANDLE_VALUE) return nativeError(QStringLiteral("create staging file"), GetLastError());
    temporary.created = true;
    qint64 completed = 0;
    while (completed < bytes.size()) {
        const DWORD wanted = static_cast<DWORD>(qMin(qint64{64 * 1024}, static_cast<qint64>(bytes.size()) - completed));
        DWORD written = 0;
        if (!WriteFile(temporary.handle, bytes.constData() + completed, wanted, &written, nullptr))
            return nativeError(QStringLiteral("write staging file"), GetLastError());
        if (written == 0) return nativeError(QStringLiteral("write staging file"), ERROR_WRITE_FAULT);
        completed += written;
    }
    if (!FlushFileBuffers(temporary.handle)) return nativeError(QStringLiteral("flush staging file"), GetLastError());
    if (!SafePath(path, true) || !SafePath(temporaryPath, true))
        return Fail(error, QStringLiteral("Solver journal paths changed before publication."));
    const QString nativeDestination = NativeFilePath(path);
    const quint64 nameBytes = static_cast<quint64>(nativeDestination.size()) * sizeof(WCHAR);
    if (nameBytes > std::numeric_limits<DWORD>::max() - sizeof(FILE_RENAME_INFO))
        return Fail(error, QStringLiteral("Solver journal rename path exceeds the native buffer bound."));
    const std::size_t bufferBytes = sizeof(FILE_RENAME_INFO) + static_cast<std::size_t>(nameBytes);
    auto buffer = std::make_unique<std::byte[]>(bufferBytes);
    auto* rename = std::construct_at(reinterpret_cast<FILE_RENAME_INFO*>(buffer.get()));
    // Flags occupy the first DWORD, including in SDKs whose target-version
    // guards expose only the legacy BOOLEAN member at that location.
    constexpr DWORD ReplaceIfExists = 0x00000001, PosixSemantics = 0x00000002;
    const DWORD flags = createOnly ? 0 : ReplaceIfExists | PosixSemantics;
    std::memcpy(buffer.get(), &flags, sizeof(flags));
    rename->RootDirectory = nullptr;
    rename->FileNameLength = static_cast<DWORD>(nameBytes);
    std::memcpy(rename->FileName, nativeDestination.utf16(), static_cast<std::size_t>(nameBytes));
    // FileRenameInfoEx is class 22, available since Windows 10 1607. Use its
    // documented value when compiling with an older SDK target-version guard.
    constexpr auto RenameInfoEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(22);
    if (!SetFileInformationByHandle(temporary.handle, RenameInfoEx, rename, static_cast<DWORD>(bufferBytes))) {
        const DWORD code = GetLastError();
        if (code == ERROR_INVALID_PARAMETER || code == ERROR_INVALID_FUNCTION || code == ERROR_NOT_SUPPORTED)
            return Fail(error, QStringLiteral("Atomic solver journal publication requires Windows 10 1607+ and filesystem support for POSIX rename (Windows error %1).")
                .arg(static_cast<quint64>(code)));
        return nativeError(QStringLiteral("POSIX rename journal"), code);
    }
    // The handle now denotes the published path. Never delete it on cleanup;
    // its sharing mode allows a monitor to open it before RAII closes it.
    temporary.published = true;
    return true;
#else
    QSaveFile output(path);
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
        return Fail(error, QStringLiteral("Cannot atomically publish solver journal %1: %2").arg(QFileInfo(path).fileName(), output.errorString()));
    return true;
#endif
}

bool AtomicObject(const QString& path, const QJsonObject& object, bool createOnly, QString* error)
{
    const QByteArray bytes = Encode(object);
    if (bytes.size() > SolverRunStore::MaximumMetadataBytes)
        return Fail(error, QStringLiteral("Solver journal metadata exceeds 1 MiB."));
    return AtomicBytes(path, bytes, createOnly, error);
}

bool Lock(QLockFile& lock, const QString& path, QString* error)
{
    if (!SafePath(path, true)) return Fail(error, QStringLiteral("Solver journal lock path is unsafe."));
    lock.setStaleLockTime(0);
    return lock.tryLock(0) || Fail(error, QStringLiteral("Another operation owns this solver journal; retry after it finishes."));
}

bool Timestamp(const QJsonValue& value, QDateTime& result)
{
    if (!value.isString() || !value.toString().endsWith(QLatin1Char('Z'))) return false;
    result = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    return result.isValid();
}

QString Now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }

QJsonObject OwnerJson(const RunnerProcessIdentity& owner)
{
    return {{QStringLiteral("process_id"), QString::number(owner.processId)},
        {QStringLiteral("process_start_token"), QString::number(owner.processStartToken)},
        {QStringLiteral("executable_path"), owner.executablePath}};
}

std::optional<RunnerProcessIdentity> Owner(const QJsonObject& object)
{
    RunnerProcessIdentity result;
    if (!Keys(object, {QStringLiteral("process_id"), QStringLiteral("process_start_token"), QStringLiteral("executable_path")}) ||
        !Decimal(object.value(QStringLiteral("process_id")), result.processId, true) ||
        !Decimal(object.value(QStringLiteral("process_start_token")), result.processStartToken, true) ||
        !object.value(QStringLiteral("executable_path")).isString()) return {};
    result.executablePath = object.value(QStringLiteral("executable_path")).toString();
    if (!SafePath(result.executablePath)) return {};
    return result;
}

enum class OwnerState { Alive, Dead, Unknown };
OwnerState InspectOwner(const RunnerProcessIdentity& expected)
{
    const auto current = RunnerProcessControl::inspectProcess(expected.processId, expected.executablePath);
    if (current) return current->processStartToken == expected.processStartToken ? OwnerState::Alive : OwnerState::Dead;
#ifdef Q_OS_WIN
    if (expected.processId > std::numeric_limits<DWORD>::max()) return OwnerState::Unknown;
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, static_cast<DWORD>(expected.processId));
    if (!handle) return GetLastError() == ERROR_INVALID_PARAMETER ? OwnerState::Dead : OwnerState::Unknown;
    const DWORD wait = WaitForSingleObject(handle, 0);
    FILETIME created{}, ended{}, kernel{}, user{};
    const bool times = GetProcessTimes(handle, &created, &ended, &kernel, &user) != FALSE;
    ULARGE_INTEGER token{}; token.LowPart = created.dwLowDateTime; token.HighPart = created.dwHighDateTime;
    CloseHandle(handle);
    if (wait == WAIT_OBJECT_0 || (wait == WAIT_TIMEOUT && times && token.QuadPart != expected.processStartToken)) return OwnerState::Dead;
#elif defined(Q_OS_LINUX)
    if (expected.processId <= static_cast<quint64>(std::numeric_limits<pid_t>::max()) &&
        ::kill(static_cast<pid_t>(expected.processId), 0) < 0 && errno == ESRCH) return OwnerState::Dead;
#endif
    return OwnerState::Unknown;
}

bool Nonce(const QString& value)
{
    const QUuid parsed(value);
    return !parsed.isNull() && parsed.toString(QUuid::WithoutBraces) == value;
}

bool LiveStatus(const QString& value)
{ return value == QStringLiteral("preparing") || value == QStringLiteral("running") || value == QStringLiteral("cancelling"); }

bool TerminalStatus(const QString& value)
{ return value == QStringLiteral("completed") || value == QStringLiteral("failed") || value == QStringLiteral("cancelled") || value == QStringLiteral("interrupted") || value == QStringLiteral("timeout"); }

bool ExpectedOwner(const SolverRunRecord& record, const std::optional<RunnerProcessIdentity>& expected)
{
    return !expected || (record.owner && expected->isValid() &&
        record.owner->processId == expected->processId && record.owner->processStartToken == expected->processStartToken &&
        ProjectStorage::sameFilePath(record.owner->executablePath, expected->executablePath));
}

bool Cancellation(const QString& directory, const QString& requestSha, const QString& nonce, QString* reason = nullptr)
{
    QJsonObject marker; QByteArray bytes; QString ignored;
    if (!ReadObject(File(directory, CancelFile), QStringLiteral("nsktsh-solver-cancel"), marker, bytes, &ignored)) return false;
    QString selected = QStringLiteral("cancelled");
    if (marker.contains(QStringLiteral("reason"))) {
        if (!marker.value(QStringLiteral("reason")).isString()) return false;
        selected = marker.take(QStringLiteral("reason")).toString();
        if (selected != QStringLiteral("cancelled") && selected != QStringLiteral("timeout")) return false;
    }
    const bool valid = Keys(marker, {QStringLiteral("format"), QStringLiteral("schema_version"), QStringLiteral("run_id"),
            QStringLiteral("request_sha256"), QStringLiteral("owner_nonce")}) &&
        marker.value(QStringLiteral("run_id")).toString() == QFileInfo(directory).fileName() &&
        marker.value(QStringLiteral("request_sha256")).toString() == requestSha &&
        marker.value(QStringLiteral("owner_nonce")).toString() == nonce;
    if (valid && reason) *reason = selected;
    return valid;
}

quint64 MaximumPreparedBytes(const QJsonObject& request)
{
    const auto workspace = request.value(QStringLiteral("workspace")).toObject();
    WorkspaceDocument document;
    if (!WorkspaceDocument::decode(Encode(workspace), &document)) return SolverInputSnapshot::DefaultMaximumBytes;
    return qMin(document.runProfile().maximumMemoryBytes, SolverInputSnapshot::DefaultMaximumBytes);
}

bool ValidateState(const QJsonObject& state, const QString& runId, const QString& requestSha, const QString& nonce)
{
    quint64 sequence = 0, step = 0, total = 0, inputsSize = 0, preparedSize = 0;
    QDateTime updated;
    for (const auto* key : {"inputs_sha256", "prepared_manifest_sha256", "binding_sha256"})
        if (!state.value(QLatin1String(key)).isString()) return false;
    return Keys(state, {QStringLiteral("format"), QStringLiteral("schema_version"), QStringLiteral("run_id"),
        QStringLiteral("request_sha256"), QStringLiteral("owner_nonce"), QStringLiteral("sequence"),
        QStringLiteral("status"), QStringLiteral("phase"), QStringLiteral("step"), QStringLiteral("total"),
        QStringLiteral("physical_seconds"), QStringLiteral("updated_at_utc"), QStringLiteral("inputs_sha256"),
        QStringLiteral("inputs_size_bytes"), QStringLiteral("prepared_manifest_sha256"), QStringLiteral("prepared_manifest_size_bytes"),
        QStringLiteral("binding_sha256"), QStringLiteral("log_truncated")}) &&
        state.value(QStringLiteral("run_id")).toString() == runId &&
        state.value(QStringLiteral("request_sha256")).toString() == requestSha &&
        state.value(QStringLiteral("owner_nonce")).toString() == nonce &&
        Decimal(state.value(QStringLiteral("sequence")), sequence, true) &&
        LiveStatus(state.value(QStringLiteral("status")).toString()) && Code(state.value(QStringLiteral("phase")).toString()) &&
        Decimal(state.value(QStringLiteral("step")), step) && Decimal(state.value(QStringLiteral("total")), total) && step <= total &&
        state.value(QStringLiteral("physical_seconds")).isDouble() &&
        std::isfinite(state.value(QStringLiteral("physical_seconds")).toDouble()) && state.value(QStringLiteral("physical_seconds")).toDouble() >= 0 &&
        Timestamp(state.value(QStringLiteral("updated_at_utc")), updated) &&
        Digest(state.value(QStringLiteral("inputs_sha256")).toString(), true) &&
        Decimal(state.value(QStringLiteral("inputs_size_bytes")), inputsSize) &&
        Digest(state.value(QStringLiteral("prepared_manifest_sha256")).toString(), true) &&
        Decimal(state.value(QStringLiteral("prepared_manifest_size_bytes")), preparedSize) &&
        Digest(state.value(QStringLiteral("binding_sha256")).toString(), true) && state.value(QStringLiteral("log_truncated")).isBool() &&
        (state.value(QStringLiteral("inputs_sha256")).toString().isEmpty() ? inputsSize == 0 : inputsSize > 0) &&
        (state.value(QStringLiteral("prepared_manifest_sha256")).toString().isEmpty() ? preparedSize == 0 : preparedSize > 0);
}

bool ReadBinding(const SolverRunRecord& record, QJsonObject& binding, QString* error)
{
    QByteArray bytes;
    if (!ReadObject(File(record.jobDirectory, BindingFile), QStringLiteral("nsktsh-solver-binding"), binding, bytes, error) ||
        Sha(bytes) != record.state.value(QStringLiteral("binding_sha256")).toString()) return Fail(error, QStringLiteral("Solver execution binding checksum is invalid."));
    quint64 moduleSize = 0;
    return (Keys(binding, {QStringLiteral("format"), QStringLiteral("schema_version"), QStringLiteral("run_id"),
        QStringLiteral("request_sha256"), QStringLiteral("inputs_sha256"), QStringLiteral("prepared_manifest_sha256"),
        QStringLiteral("solver_id"), QStringLiteral("solver_version"), QStringLiteral("abi_version"),
        QStringLiteral("library_path"), QStringLiteral("library_sha256"), QStringLiteral("library_size_bytes")}) &&
        binding.value(QStringLiteral("run_id")).toString() == record.runId &&
        binding.value(QStringLiteral("request_sha256")) == record.state.value(QStringLiteral("request_sha256")) &&
        binding.value(QStringLiteral("inputs_sha256")) == record.state.value(QStringLiteral("inputs_sha256")) &&
        binding.value(QStringLiteral("prepared_manifest_sha256")) == record.state.value(QStringLiteral("prepared_manifest_sha256")) &&
        Digest(binding.value(QStringLiteral("inputs_sha256")).toString()) && Digest(binding.value(QStringLiteral("prepared_manifest_sha256")).toString()) &&
        Text(binding.value(QStringLiteral("solver_id")).toString(), 128) && Text(binding.value(QStringLiteral("solver_version")).toString(), 128) &&
        (binding.value(QStringLiteral("abi_version")).toDouble() == NSKTSH_SOLVER_ABI_V1 ||
         binding.value(QStringLiteral("abi_version")).toDouble() == NSKTSH_SOLVER_ABI_V2 ||
         binding.value(QStringLiteral("abi_version")).toDouble() == NSKTSH_SOLVER_ABI_V3) &&
        SafePath(binding.value(QStringLiteral("library_path")).toString()) && Digest(binding.value(QStringLiteral("library_sha256")).toString()) &&
        Decimal(binding.value(QStringLiteral("library_size_bytes")), moduleSize, true)) ||
        Fail(error, QStringLiteral("Solver execution binding does not match its job."));
}

bool BoundFile(const QString& path, const QString& digest, const QJsonValue& declaredSize)
{
    quint64 size = 0;
    const QFileInfo info(path);
    return Digest(digest) && Decimal(declaredSize, size, true) && SafePath(path) && info.isFile() &&
        info.size() >= 0 && static_cast<quint64>(info.size()) == size;
}

void DiscardUnpublishedMount(ProjectStorageDocument& document)
{
    // A failed admission releases only this consumer's handles. The store
    // serializes final release with other readers and crash recovery.
    document.sourceLifetime.clear();
    document.assetDirectory.clear();
}

bool SaveState(const QString& directory, QJsonObject& state, QString* error)
{
    quint64 sequence = 0;
    if (!Decimal(state.value(QStringLiteral("sequence")), sequence) || sequence == std::numeric_limits<quint64>::max())
        return Fail(error, QStringLiteral("Solver journal sequence is invalid."));
    state.insert(QStringLiteral("sequence"), QString::number(sequence + 1));
    state.insert(QStringLiteral("updated_at_utc"), Now());
    return AtomicObject(File(directory, StateFile), state, false, error);
}

bool LoadMutable(const QString& directory, const QString& expectedSha, const QString& nonce,
                  SolverRunRecord& record, QString* error)
{
    record = SolverRunStore::readSummary(directory);
    if (!record.valid || !record.outcome.isEmpty() || record.state.value(QStringLiteral("request_sha256")).toString() != expectedSha ||
        record.request.value(QStringLiteral("owner_nonce")).toString() != nonce)
        return Fail(error, record.error.isEmpty() ? QStringLiteral("Solver journal is terminal or changed on disk.") : record.error);
    return true;
}

bool VerifyOwnedEvidence(const SolverRunRecord& record, QString* error, const LoadControl& control)
{
    ProjectFileRevision inputs;
    quint64 declaredSize = 0;
    if (!Decimal(record.state.value(QStringLiteral("inputs_size_bytes")), declaredSize, true) ||
        !ProjectStorage::captureRevision(File(record.jobDirectory, InputsFile), inputs, error, control) ||
        inputs.sha256 != record.state.value(QStringLiteral("inputs_sha256")).toString() ||
        static_cast<quint64>(inputs.size) != declaredSize)
        return Fail(error, QStringLiteral("Owned solver input bundle is unavailable or changed."));
    QJsonObject prepared;
    return SolverRunStore::verifyPrepared(record.jobDirectory, prepared, error, control);
}

bool VerifyResultPackage(const SolverRunRecord& record, QString& manifestSha,
                         const QString& expectedManifestSha, QString* error, const LoadControl& control)
{
    if (control.isCancelled()) return Fail(error, QStringLiteral("Solver result verification cancelled."));
    QJsonObject expected;
    if (!ReadBinding(record, expected, error) || !SafePath(record.packageDirectory)) return false;
    const QString manifestPath = File(record.packageDirectory, QStringLiteral("run_manifest.json"));
    QByteArray before;
    if (!ReadBytes(manifestPath, TerminalRunManifest::MaximumDocumentBytes, before, error)) return false;
    const QString beforeSha = Sha(before);
    if (!expectedManifestSha.isEmpty() && beforeSha != expectedManifestSha)
        return Fail(error, QStringLiteral("Solver result manifest differs from the immutable outcome."));
    ResultDataset admitted;
    admitted.setCacheCapacity(1);
    admitted.setCacheByteBudget(8ULL * 1024 * 1024);
    admitted.setMaximumFrameBytes(MaximumPreparedBytes(record.request));
    if (!admitted.loadRunPackage(record.packageDirectory, record.runId, error, control, beforeSha)) return false;
    const auto terminal = TerminalRunManifest::load(record.packageDirectory, record.runId, ManifestVerification::ContractOnly, control);
    if (!terminal.isValid() || !terminal.succeeded()) return Fail(error, terminal.error());
    if (terminal.manifestSha256() != beforeSha)
        return Fail(error, QStringLiteral("Solver manifest changed during result binding verification."));
    const TerminalArtifact* selected = nullptr;
    for (const auto& artifact : terminal.artifacts()) if (artifact.id == QStringLiteral("host_run_binding")) selected = &artifact;
    if (!selected || selected->relativePath != QStringLiteral("host_run_binding.json") || !selected->required ||
        selected->dtype != QStringLiteral("json") || selected->shape != QList<quint64>{1})
        return Fail(error, QStringLiteral("Completed solver package is missing its required host binding."));
    QByteArray bindingBytes;
    if (!ReadBytes(File(record.packageDirectory, selected->relativePath), SolverRunStore::MaximumMetadataBytes, bindingBytes, error) ||
        bindingBytes.size() != selected->sizeBytes || Sha(bindingBytes) != selected->sha256)
        return Fail(error, QStringLiteral("Completed package host binding checksum is invalid."));
    QJsonParseError parse;
    const QJsonDocument binding = QJsonDocument::fromJson(bindingBytes, &parse);
    if (parse.error != QJsonParseError::NoError || !binding.isObject() || binding.object() != expected)
        return Fail(error, QStringLiteral("Completed package belongs to different solver inputs or module."));
    QByteArray after;
    if (!ReadBytes(manifestPath, TerminalRunManifest::MaximumDocumentBytes, after, error)) return false;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Solver result verification cancelled."));
    if (after.size() != before.size() || Sha(after) != beforeSha)
        return Fail(error, QStringLiteral("Solver result manifest changed during verification."));
    manifestSha = beforeSha;
    return true;
}

bool VerifyPackage(const SolverRunRecord& record, QString& manifestSha, QString* error, const LoadControl& control)
{
    // Creating a new terminal claim requires all owned source/numeric evidence.
    // Opening an already completed historical result has a separate admission.
    return VerifyOwnedEvidence(record, error, control) &&
        VerifyResultPackage(record, manifestSha, {}, error, control);
}

bool WriteOutcome(const SolverRunRecord& record, const QString& status, const QString& code,
                   const QString& message, int nativeStatus, const QString& packageSha,
                   bool recovered, QString* error)
{
    if (!TerminalStatus(status) || !Code(code) || !Text(message, 16384, true) ||
        (status == QStringLiteral("timeout") && code != QStringLiteral("hard_timeout")))
        return Fail(error, QStringLiteral("Solver terminal outcome is invalid."));
    QByteArray log;
    if (!ReadBytes(File(record.jobDirectory, LogFile), static_cast<qint64>(SolverRunStore::MaximumLogBytes), log, error)) return false;
    const QJsonObject outcome{{QStringLiteral("format"), QStringLiteral("nsktsh-solver-outcome")}, {QStringLiteral("schema_version"), 1},
        {QStringLiteral("run_id"), record.runId}, {QStringLiteral("request_sha256"), record.state.value(QStringLiteral("request_sha256"))},
        {QStringLiteral("owner_nonce"), record.request.value(QStringLiteral("owner_nonce"))}, {QStringLiteral("status"), status},
        {QStringLiteral("code"), code}, {QStringLiteral("message"), message}, {QStringLiteral("native_status"), nativeStatus},
        {QStringLiteral("phase"), record.phase}, {QStringLiteral("step"), record.state.value(QStringLiteral("step"))},
        {QStringLiteral("total"), record.state.value(QStringLiteral("total"))}, {QStringLiteral("physical_seconds"), record.state.value(QStringLiteral("physical_seconds"))},
        {QStringLiteral("finished_at_utc"), Now()}, {QStringLiteral("inputs_sha256"), record.state.value(QStringLiteral("inputs_sha256"))},
        {QStringLiteral("prepared_manifest_sha256"), record.state.value(QStringLiteral("prepared_manifest_sha256"))},
        {QStringLiteral("binding_sha256"), record.state.value(QStringLiteral("binding_sha256"))},
        {QStringLiteral("package_manifest_sha256"), packageSha}, {QStringLiteral("log_sha256"), Sha(log)},
        {QStringLiteral("log_size_bytes"), QString::number(log.size())}, {QStringLiteral("log_truncated"), record.state.value(QStringLiteral("log_truncated"))},
        {QStringLiteral("recovered"), recovered}};
    return AtomicObject(File(record.jobDirectory, OutcomeFile), outcome, true, error);
}

bool ValidateOutcome(const QJsonObject& object, const SolverRunRecord& record)
{
    QDateTime finished;
    quint64 step = 0, total = 0, logSize = 0;
    const auto native = object.value(QStringLiteral("native_status"));
    const double nativeNumber = native.toDouble(std::numeric_limits<double>::quiet_NaN());
    if (!object.value(QStringLiteral("message")).isString() || !object.value(QStringLiteral("package_manifest_sha256")).isString()) return false;
    return Keys(object, {QStringLiteral("format"), QStringLiteral("schema_version"), QStringLiteral("run_id"), QStringLiteral("request_sha256"),
        QStringLiteral("owner_nonce"), QStringLiteral("status"), QStringLiteral("code"), QStringLiteral("message"), QStringLiteral("native_status"),
        QStringLiteral("phase"), QStringLiteral("step"), QStringLiteral("total"), QStringLiteral("physical_seconds"), QStringLiteral("finished_at_utc"),
        QStringLiteral("inputs_sha256"), QStringLiteral("prepared_manifest_sha256"), QStringLiteral("binding_sha256"),
        QStringLiteral("package_manifest_sha256"), QStringLiteral("log_sha256"), QStringLiteral("log_size_bytes"), QStringLiteral("log_truncated"), QStringLiteral("recovered")}) &&
        object.value(QStringLiteral("run_id")).toString() == record.runId &&
        object.value(QStringLiteral("request_sha256")) == record.state.value(QStringLiteral("request_sha256")) &&
        object.value(QStringLiteral("owner_nonce")) == record.request.value(QStringLiteral("owner_nonce")) &&
        TerminalStatus(object.value(QStringLiteral("status")).toString()) && Code(object.value(QStringLiteral("code")).toString()) &&
        (object.value(QStringLiteral("status")).toString() != QStringLiteral("timeout") || object.value(QStringLiteral("code")).toString() == QStringLiteral("hard_timeout")) &&
        Text(object.value(QStringLiteral("message")).toString(), 16384, true) && native.isDouble() && std::isfinite(nativeNumber) &&
        std::floor(nativeNumber) == nativeNumber && nativeNumber >= std::numeric_limits<int>::min() && nativeNumber <= std::numeric_limits<int>::max() &&
        Code(object.value(QStringLiteral("phase")).toString()) && Decimal(object.value(QStringLiteral("step")), step) &&
        Decimal(object.value(QStringLiteral("total")), total) && step <= total &&
        object.value(QStringLiteral("physical_seconds")).isDouble() && std::isfinite(object.value(QStringLiteral("physical_seconds")).toDouble()) &&
        object.value(QStringLiteral("physical_seconds")).toDouble() >= 0 && Timestamp(object.value(QStringLiteral("finished_at_utc")), finished) &&
        object.value(QStringLiteral("inputs_sha256")) == record.state.value(QStringLiteral("inputs_sha256")) &&
        object.value(QStringLiteral("prepared_manifest_sha256")) == record.state.value(QStringLiteral("prepared_manifest_sha256")) &&
        object.value(QStringLiteral("binding_sha256")) == record.state.value(QStringLiteral("binding_sha256")) &&
        Digest(object.value(QStringLiteral("package_manifest_sha256")).toString(), object.value(QStringLiteral("status")).toString() != QStringLiteral("completed")) &&
        Digest(object.value(QStringLiteral("log_sha256")).toString()) && Decimal(object.value(QStringLiteral("log_size_bytes")), logSize) &&
        logSize <= SolverRunStore::MaximumLogBytes && object.value(QStringLiteral("log_truncated")).isBool() && object.value(QStringLiteral("recovered")).isBool();
}
} // namespace

struct SolverRunStore::State
{
    QString directory;
    QString requestSha;
    QString nonce;
    WorkspaceDocument workspace;
    QJsonObject binding;
    QMutex mutex;
};

QString SolverRunRecord::selectionKey() const { return QStringLiteral("dll:") + runId; }
SolverRunStore::SolverRunStore() : state_(std::make_unique<State>()) {}
SolverRunStore::~SolverRunStore() = default;
QString SolverRunStore::jobDirectory() const { return state_->directory; }
QString SolverRunStore::packageDirectory() const { return PackagePath(state_->directory); }

std::unique_ptr<SolverRunStore> SolverRunStore::begin(const QString& applicationRoot, const QString& runId,
    const WorkspaceDocument& workspace, const QString& repeatedFrom, QString* error)
{
    if (error) error->clear();
    QString lineage = repeatedFrom;
    if (!lineage.isEmpty() && Id(lineage)) lineage.prepend(QStringLiteral("dll:"));
    if (!SafePath(applicationRoot, true) || !Id(runId) ||
        (!lineage.isEmpty() && (!lineage.startsWith(QStringLiteral("dll:")) || !Id(lineage.mid(4)))) ||
        workspace.runProfile().engine != RunEngine::SolverLibrary || !workspace.validate(error)) {
        Fail(error, QStringLiteral("Choose an absolute durable root, valid DLL run identity and input snapshot.")); return {};
    }
    for (const auto& path : {workspace.execution().parameterFile, workspace.execution().bathymetryFile,
            workspace.execution().resultDirectory, workspace.runProfile().canonicalConfigPath, workspace.runProfile().solverLibraryPath}) {
        if (!path.isEmpty() && !QFileInfo(path).isAbsolute()) { Fail(error, QStringLiteral("Solver job source locators must be absolute.")); return {}; }
    }
    for (const auto& layer : workspace.layers())
        if (!layer.sourcePath.isEmpty() && !QFileInfo(layer.sourcePath).isAbsolute()) { Fail(error, QStringLiteral("Solver job layer locators must be absolute.")); return {}; }
    const auto owner = RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()), QCoreApplication::applicationFilePath(), error);
    if (!owner) return {};
    const QString directory = QDir::cleanPath(File(applicationRoot, QStringLiteral("solver-jobs/") + runId));
    const QString package = QDir::cleanPath(File(applicationRoot, QStringLiteral("runs/") + runId));
    if (!SafePath(directory, true) || !SafePath(package, true) || QFileInfo::exists(directory) || QFileInfo::exists(package) ||
        QFileInfo::exists(File(applicationRoot, QStringLiteral("requests/") + runId)) ||
        !QDir().mkpath(File(applicationRoot, QStringLiteral("solver-jobs"))) || !SafePath(directory, true) || !QDir().mkdir(directory)) {
        Fail(error, QStringLiteral("Solver job identity already exists or durable storage is unavailable.")); return {};
    }
    const QByteArray workspaceBytes = workspace.encode(error);
    if (workspaceBytes.isEmpty()) return {};
    const QString nonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QJsonObject request{{QStringLiteral("format"), QStringLiteral("nsktsh-solver-job")}, {QStringLiteral("schema_version"), 1},
        {QStringLiteral("run_id"), runId}, {QStringLiteral("created_at_utc"), Now()}, {QStringLiteral("owner"), OwnerJson(*owner)},
        {QStringLiteral("owner_nonce"), nonce}, {QStringLiteral("workspace"), QJsonDocument::fromJson(workspaceBytes).object()},
        {QStringLiteral("repeated_from"), lineage}, {QStringLiteral("package_relative_path"), QStringLiteral("runs/") + runId}};
    const QByteArray requestBytes = Encode(request);
    if (requestBytes.size() > MaximumMetadataBytes) { Fail(error, QStringLiteral("Solver job request exceeds 1 MiB.")); return {}; }
    const QString requestSha = Sha(requestBytes);
    QJsonObject state{{QStringLiteral("format"), QStringLiteral("nsktsh-solver-state")}, {QStringLiteral("schema_version"), 1},
        {QStringLiteral("run_id"), runId}, {QStringLiteral("request_sha256"), requestSha}, {QStringLiteral("owner_nonce"), nonce},
        {QStringLiteral("sequence"), QStringLiteral("0")}, {QStringLiteral("status"), QStringLiteral("preparing")},
        {QStringLiteral("phase"), QStringLiteral("preparing_inputs")}, {QStringLiteral("step"), QStringLiteral("0")},
        {QStringLiteral("total"), QStringLiteral("0")}, {QStringLiteral("physical_seconds"), 0.0}, {QStringLiteral("updated_at_utc"), Now()},
        {QStringLiteral("inputs_sha256"), QString()}, {QStringLiteral("inputs_size_bytes"), QStringLiteral("0")},
        {QStringLiteral("prepared_manifest_sha256"), QString()}, {QStringLiteral("prepared_manifest_size_bytes"), QStringLiteral("0")},
        {QStringLiteral("binding_sha256"), QString()}, {QStringLiteral("log_truncated"), false}};
    // Intent is the final small creation barrier; no decoding or native code
    // has run. An incomplete directory stays inspectable rather than erased.
    if (!AtomicBytes(File(directory, LogFile), {}, true, error) || !SaveState(directory, state, error) ||
        !AtomicBytes(File(directory, RequestFile), requestBytes, true, error)) return {};
    auto result = std::unique_ptr<SolverRunStore>(new SolverRunStore);
    result->state_->directory = directory; result->state_->requestSha = requestSha;
    result->state_->nonce = nonce; result->state_->workspace = workspace;
    return result;
}

bool SolverRunStore::stageSources(ProjectStorageDocument& staged, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    QMutexLocker local(&state_->mutex);
    SolverRunRecord record;
    if (!LoadMutable(state_->directory, state_->requestSha, state_->nonce, record, error)) return false;
    const QString destination = File(state_->directory, InputsFile);
    if (!record.state.value(QStringLiteral("inputs_sha256")).toString().isEmpty() || QFileInfo::exists(destination))
        return Fail(error, QStringLiteral("Solver job inputs have already been staged."));
    ProjectStoragePlan plan;
    ProjectFileRevision revision;
    if (!ProjectStorage::prepare(state_->workspace, {}, destination, ProjectStorageMode::Hdf5EmbeddedInputs, plan, error, control) ||
        !ProjectStorage::write(plan, destination, error, control, {}, &revision)) return false;
    QLockFile lock(NativeFilePath(File(state_->directory, QStringLiteral(".journal.lock"))));
    if (!Lock(lock, File(state_->directory, QStringLiteral(".journal.lock")), error) || !LoadMutable(state_->directory, state_->requestSha, state_->nonce, record, error)) return false;
    record.state.insert(QStringLiteral("inputs_sha256"), revision.sha256);
    record.state.insert(QStringLiteral("inputs_size_bytes"), QString::number(revision.size));
    record.state.insert(QStringLiteral("phase"), QStringLiteral("preparing_numeric"));
    if (!SaveState(state_->directory, record.state, error)) return false;
    control.report({QStringLiteral("solver_job_inputs_staged"), destination,
        static_cast<quint64>(revision.size), static_cast<quint64>(revision.size), 1, 1});
    ProjectStorageDocument candidate;
    if (!ProjectStorage::read(destination, candidate, error, control)) return false;
    if (candidate.revision.sha256 != revision.sha256 || candidate.revision.size != revision.size) {
        DiscardUnpublishedMount(candidate);
        return Fail(error, QStringLiteral("Owned solver inputs changed before preparation admission."));
    }
    staged = std::move(candidate);
    return true;
}

bool SolverRunStore::recordPrepared(const QString& manifestPath, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    QMutexLocker local(&state_->mutex);
    if (!ProjectStorage::sameFilePath(manifestPath, File(state_->directory, PreparedFile)))
        return Fail(error, QStringLiteral("Prepared solver input must belong to this job."));
    SolverRunRecord record;
    if (!LoadMutable(state_->directory, state_->requestSha, state_->nonce, record, error) || !record.inputsAvailable) return false;
    QJsonObject manifest;
    if (!SolverInputSnapshot::verify(QFileInfo(manifestPath).absolutePath(), manifest, error, control, MaximumPreparedBytes(record.request))) return false;
    const QByteArray verifiedBytes = Encode(manifest);
    control.report({QStringLiteral("solver_job_prepared_verified"), manifestPath,
        static_cast<quint64>(verifiedBytes.size()), static_cast<quint64>(verifiedBytes.size()), 1, 1});
    ProjectFileRevision revision;
    if (!ProjectStorage::captureRevision(manifestPath, revision, error, control) || revision.size > MaximumMetadataBytes) return false;
    if (revision.sha256 != Sha(verifiedBytes) || revision.size != verifiedBytes.size())
        return Fail(error, QStringLiteral("Prepared solver manifest changed after verification."));
    QLockFile lock(NativeFilePath(File(state_->directory, QStringLiteral(".journal.lock"))));
    if (!Lock(lock, File(state_->directory, QStringLiteral(".journal.lock")), error) || !LoadMutable(state_->directory, state_->requestSha, state_->nonce, record, error)) return false;
    if (!record.state.value(QStringLiteral("prepared_manifest_sha256")).toString().isEmpty())
        return Fail(error, QStringLiteral("Prepared solver snapshot is already bound."));
    record.state.insert(QStringLiteral("prepared_manifest_sha256"), revision.sha256);
    record.state.insert(QStringLiteral("prepared_manifest_size_bytes"), QString::number(revision.size));
    record.state.insert(QStringLiteral("phase"), QStringLiteral("prepared"));
    return SaveState(state_->directory, record.state, error);
}

bool SolverRunStore::bindExecution(const QString& solverId, const QString& solverVersion,
    const QString& libraryPath, quint32 abiVersion, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    QMutexLocker local(&state_->mutex);
    SolverRunRecord record;
    if (!LoadMutable(state_->directory, state_->requestSha, state_->nonce, record, error)) return false;
    const QFileInfo module(libraryPath);
    if (!record.inputsAvailable || !record.preparedAvailable || !Text(solverId, 128) || !Text(solverVersion, 128) ||
        !SafePath(libraryPath) || !module.isFile() || module.size() <= 0 || module.size() > 1024LL * 1024 * 1024 ||
        (abiVersion != NSKTSH_SOLVER_ABI_V1 && abiVersion != NSKTSH_SOLVER_ABI_V2 && abiVersion != NSKTSH_SOLVER_ABI_V3))
        return Fail(error, QStringLiteral("Solver execution identity or prepared inputs are unavailable."));
    QJsonObject prepared;
    if (!verifyPrepared(state_->directory, prepared, error, control)) return false;
    if (prepared.value(QStringLiteral("abi_version")) != QJsonValue(static_cast<int>(abiVersion)))
        return Fail(error, QStringLiteral("Solver execution ABI differs from its prepared numeric snapshot."));
    ProjectFileRevision library;
    if (!ProjectStorage::captureRevision(libraryPath, library, error, control)) return false;
    QJsonObject binding{{QStringLiteral("format"), QStringLiteral("nsktsh-solver-binding")}, {QStringLiteral("schema_version"), 1},
        {QStringLiteral("run_id"), record.runId}, {QStringLiteral("request_sha256"), state_->requestSha},
        {QStringLiteral("inputs_sha256"), record.state.value(QStringLiteral("inputs_sha256"))},
        {QStringLiteral("prepared_manifest_sha256"), record.state.value(QStringLiteral("prepared_manifest_sha256"))},
        {QStringLiteral("solver_id"), solverId}, {QStringLiteral("solver_version"), solverVersion},
        {QStringLiteral("abi_version"), static_cast<int>(abiVersion)}, {QStringLiteral("library_path"), QFileInfo(libraryPath).absoluteFilePath()},
        {QStringLiteral("library_sha256"), library.sha256}, {QStringLiteral("library_size_bytes"), QString::number(library.size)}};
    QLockFile lock(NativeFilePath(File(state_->directory, QStringLiteral(".journal.lock"))));
    if (!Lock(lock, File(state_->directory, QStringLiteral(".journal.lock")), error) || !LoadMutable(state_->directory, state_->requestSha, state_->nonce, record, error) ||
        !AtomicObject(File(state_->directory, BindingFile), binding, true, error)) return false;
    record.state.insert(QStringLiteral("binding_sha256"), Sha(Encode(binding)));
    record.state.insert(QStringLiteral("phase"), QStringLiteral("loading_solver"));
    if (!SaveState(state_->directory, record.state, error)) return false;
    state_->binding = std::move(binding);
    return true;
}

QJsonObject SolverRunStore::resultBinding() const
{ QMutexLocker lock(&state_->mutex); return state_->binding; }

bool SolverRunStore::updateState(const QString& phase, quint64 step, quint64 total, double physicalSeconds, QString* error)
{
    if (error) error->clear();
    if (!Code(phase) || step > total || !std::isfinite(physicalSeconds) || physicalSeconds < 0)
        return Fail(error, QStringLiteral("Solver progress is invalid."));
    QMutexLocker local(&state_->mutex);
    QLockFile lock(NativeFilePath(File(state_->directory, QStringLiteral(".journal.lock"))));
    SolverRunRecord record;
    if (!Lock(lock, File(state_->directory, QStringLiteral(".journal.lock")), error) || !LoadMutable(state_->directory, state_->requestSha, state_->nonce, record, error)) return false;
    quint64 previous = 0;
    Decimal(record.state.value(QStringLiteral("step")), previous);
    if (step < previous || physicalSeconds < record.state.value(QStringLiteral("physical_seconds")).toDouble())
        return Fail(error, QStringLiteral("Solver progress decreased."));
    record.state.insert(QStringLiteral("phase"), phase);
    record.state.insert(QStringLiteral("step"), QString::number(step));
    record.state.insert(QStringLiteral("total"), QString::number(total));
    record.state.insert(QStringLiteral("physical_seconds"), physicalSeconds);
    record.state.insert(QStringLiteral("status"), cancellationRequested() ? QStringLiteral("cancelling")
        : phase == QStringLiteral("running") || phase == QStringLiteral("publishing") ? QStringLiteral("running") : QStringLiteral("preparing"));
    return SaveState(state_->directory, record.state, error);
}

bool SolverRunStore::appendLog(const QString& text, QString* error)
{
    if (error) error->clear();
    if (!Text(text, 16384, true)) return Fail(error, QStringLiteral("Solver log message is invalid or oversized."));
    const QByteArray bytes = text.toUtf8() + '\n';
    QMutexLocker local(&state_->mutex);
    QLockFile lock(NativeFilePath(File(state_->directory, QStringLiteral(".journal.lock"))));
    SolverRunRecord record;
    if (!Lock(lock, File(state_->directory, QStringLiteral(".journal.lock")), error) || !LoadMutable(state_->directory, state_->requestSha, state_->nonce, record, error)) return false;
    const QString path = File(state_->directory, LogFile);
    const QFileInfo info(path);
    if (!SafePath(path, true) || !info.isFile() || info.size() < 0 || static_cast<quint64>(info.size()) > MaximumLogBytes)
        return Fail(error, QStringLiteral("Solver run log is unsafe or oversized."));
    if (static_cast<quint64>(bytes.size()) > MaximumLogBytes - static_cast<quint64>(info.size())) {
        if (!record.state.value(QStringLiteral("log_truncated")).toBool()) {
            record.state.insert(QStringLiteral("log_truncated"), true);
            return SaveState(state_->directory, record.state, error);
        }
        return true;
    }
    if (!DiskReserve(path, static_cast<quint64>(bytes.size()))) return Fail(error, QStringLiteral("Solver log cannot consume the disk reserve."));
    QFile output(path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Unbuffered) || output.write(bytes) != bytes.size() || !output.flush())
        return Fail(error, QStringLiteral("Cannot persist the solver log."));
    return true;
}

bool SolverRunStore::cancellationRequested() const
{ return Cancellation(state_->directory, state_->requestSha, state_->nonce); }
QString SolverRunStore::cancellationReason() const
{ QString reason; Cancellation(state_->directory, state_->requestSha, state_->nonce, &reason); return reason; }

bool SolverRunStore::finish(const QString& status, const QString& code, const QString& message,
    int nativeStatus, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    QMutexLocker local(&state_->mutex);
    QLockFile lock(NativeFilePath(File(state_->directory, QStringLiteral(".journal.lock"))));
    SolverRunRecord record;
    if (!Lock(lock, File(state_->directory, QStringLiteral(".journal.lock")), error) || !LoadMutable(state_->directory, state_->requestSha, state_->nonce, record, error)) return false;
    QString finalStatus = status, finalCode = code, finalMessage = message, packageSha;
    // Publication is the commit point. Cancellation cannot turn an already
    // admitted, bound package into a failed/cancelled run.
    if (QFileInfo::exists(record.packageDirectory)) {
        const LoadControl finalization{{}, control.progress};
        QString validationError;
        if (VerifyPackage(record, packageSha, &validationError, finalization)) {
            finalStatus = QStringLiteral("completed"); finalCode = QStringLiteral("completed"); nativeStatus = 0;
            if (status != finalStatus) finalMessage = QStringLiteral("Result package was published before cancellation or failure was reported.");
        } else if (status == QStringLiteral("completed")) return Fail(error, validationError);
    } else if (status == QStringLiteral("completed")) return Fail(error, QStringLiteral("Solver completed without its published result package."));
    return WriteOutcome(record, finalStatus, finalCode, finalMessage, nativeStatus, packageSha, false, error);
}

SolverRunRecord SolverRunStore::readSummary(const QString& directory)
{
    SolverRunRecord result;
    result.runId = QFileInfo(directory).fileName(); result.jobDirectory = QFileInfo(directory).absoluteFilePath();
    result.packageDirectory = PackagePath(result.jobDirectory);
    result.status = QStringLiteral("corrupt");
    if (!JobPath(directory)) { result.error = QStringLiteral("Solver job directory is unsafe or outside its catalog."); return result; }
    const QString root = QDir(QFileInfo(directory).absolutePath()).absoluteFilePath(QStringLiteral(".."));
    if (QFileInfo::exists(File(root, QStringLiteral("requests/") + result.runId))) {
        result.error = QStringLiteral("CLI and DLL jobs claim the same run identity and result directory."); return result;
    }
    QByteArray requestBytes;
    if (!ReadObject(File(directory, RequestFile), QStringLiteral("nsktsh-solver-job"), result.request, requestBytes, &result.error, &result.unsupportedVersion)) return result;
    QDateTime created;
    const QString nonce = result.request.value(QStringLiteral("owner_nonce")).toString();
    const QString lineage = result.request.value(QStringLiteral("repeated_from")).toString();
    WorkspaceDocument workspace;
    if (!Keys(result.request, {QStringLiteral("format"), QStringLiteral("schema_version"), QStringLiteral("run_id"), QStringLiteral("created_at_utc"),
        QStringLiteral("owner"), QStringLiteral("owner_nonce"), QStringLiteral("workspace"), QStringLiteral("repeated_from"), QStringLiteral("package_relative_path")}) ||
        result.request.value(QStringLiteral("run_id")).toString() != result.runId || !Nonce(nonce) ||
        !Timestamp(result.request.value(QStringLiteral("created_at_utc")), created) ||
        !result.request.value(QStringLiteral("owner")).isObject() || !(result.owner = Owner(result.request.value(QStringLiteral("owner")).toObject())) ||
        !result.request.value(QStringLiteral("workspace")).isObject() || !WorkspaceDocument::decode(Encode(result.request.value(QStringLiteral("workspace")).toObject()), &workspace) ||
        workspace.runProfile().engine != RunEngine::SolverLibrary ||
        !result.request.value(QStringLiteral("repeated_from")).isString() ||
        (!lineage.isEmpty() && (!lineage.startsWith(QStringLiteral("dll:")) || !Id(lineage.mid(4)))) ||
        result.request.value(QStringLiteral("package_relative_path")).toString() != QStringLiteral("runs/") + result.runId) {
        result.error = QStringLiteral("Solver job request identity or snapshot is invalid."); return result;
    }
    QByteArray stateBytes;
    if (!ReadObject(File(directory, StateFile), QStringLiteral("nsktsh-solver-state"), result.state, stateBytes, &result.error, &result.unsupportedVersion) ||
        !ValidateState(result.state, result.runId, Sha(requestBytes), nonce)) {
        if (result.error.isEmpty()) result.error = QStringLiteral("Solver journal state identity or progress is invalid."); return result;
    }
    result.phase = result.state.value(QStringLiteral("phase")).toString();
    result.status = result.state.value(QStringLiteral("status")).toString();
    Timestamp(result.state.value(QStringLiteral("updated_at_utc")), result.updatedAtUtc);
    result.inputsAvailable = BoundFile(File(directory, InputsFile), result.state.value(QStringLiteral("inputs_sha256")).toString(), result.state.value(QStringLiteral("inputs_size_bytes")));
    result.preparedAvailable = BoundFile(File(directory, PreparedFile), result.state.value(QStringLiteral("prepared_manifest_sha256")).toString(), result.state.value(QStringLiteral("prepared_manifest_size_bytes")));
    if (!result.state.value(QStringLiteral("binding_sha256")).toString().isEmpty()) {
        QJsonObject binding;
        if (!ReadBinding(result, binding, &result.error)) return result;
    }
    if (QFileInfo::exists(File(directory, OutcomeFile))) {
        QByteArray outcomeBytes;
        if (!ReadObject(File(directory, OutcomeFile), QStringLiteral("nsktsh-solver-outcome"), result.outcome, outcomeBytes, &result.error, &result.unsupportedVersion) ||
            !ValidateOutcome(result.outcome, result)) {
            if (result.error.isEmpty()) result.error = QStringLiteral("Solver terminal outcome identity is invalid."); return result;
        }
        result.status = result.outcome.value(QStringLiteral("status")).toString();
        result.code = result.outcome.value(QStringLiteral("code")).toString();
        result.error = result.status == QStringLiteral("completed") ? QString() : result.outcome.value(QStringLiteral("message")).toString();
        Timestamp(result.outcome.value(QStringLiteral("finished_at_utc")), result.updatedAtUtc);
    } else if (InspectOwner(*result.owner) == OwnerState::Dead) {
        result.status = QStringLiteral("interrupted"); result.code = QStringLiteral("owner_exited"); result.needsRecovery = true;
        result.error = QStringLiteral("Solver host exited without a durable outcome; explicit recovery is required.");
    } else if (Cancellation(directory, Sha(requestBytes), nonce)) result.status = QStringLiteral("cancelling");
    result.valid = true;
    return result;
}

bool SolverRunStore::requestCancellation(const QString& directory, QString* error, const QString& reason,
    const std::optional<RunnerProcessIdentity>& expectedOwner)
{
    if (error) error->clear();
    if (reason != QStringLiteral("cancelled") && reason != QStringLiteral("timeout")) return Fail(error, QStringLiteral("Unknown solver stop reason."));
    if (!JobPath(directory, true)) return Fail(error, QStringLiteral("Solver job cancellation directory is unsafe."));
    QLockFile lock(NativeFilePath(File(directory, QStringLiteral(".cancel.lock"))));
    if (!Lock(lock, File(directory, QStringLiteral(".cancel.lock")), error)) return false;
    const auto record = readSummary(directory);
    if (!ExpectedOwner(record, expectedOwner)) return Fail(error, QStringLiteral("Solver journal owner differs from the expected process identity."));
    if (!record.valid || !record.outcome.isEmpty()) return Fail(error, QStringLiteral("Solver job is invalid or already terminal."));
    const QString path = File(directory, CancelFile);
    if (QFileInfo::exists(path)) return Cancellation(directory, record.state.value(QStringLiteral("request_sha256")).toString(),
        record.request.value(QStringLiteral("owner_nonce")).toString()) || Fail(error, QStringLiteral("Solver cancellation marker is invalid."));
    const QJsonObject marker{{QStringLiteral("format"), QStringLiteral("nsktsh-solver-cancel")}, {QStringLiteral("schema_version"), 1},
        {QStringLiteral("run_id"), record.runId}, {QStringLiteral("request_sha256"), record.state.value(QStringLiteral("request_sha256"))},
        {QStringLiteral("owner_nonce"), record.request.value(QStringLiteral("owner_nonce"))}, {QStringLiteral("reason"), reason}};
    return AtomicObject(path, marker, true, error);
}

bool SolverRunStore::restoreInputs(const QString& directory, ProjectStorageDocument& output, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    const auto record = readSummary(directory);
    if (!record.valid || !record.inputsAvailable) return Fail(error, QStringLiteral("Owned solver input snapshot is unavailable."));
    const QString path = File(directory, InputsFile);
    ProjectFileRevision current;
    if (!ProjectStorage::captureRevision(path, current, error, control) || current.sha256 != record.state.value(QStringLiteral("inputs_sha256")).toString())
        return Fail(error, control.isCancelled() ? QStringLiteral("Solver input restoration cancelled.") : QStringLiteral("Owned solver input snapshot checksum mismatch."));
    ProjectStorageDocument candidate;
    if (!ProjectStorage::read(path, candidate, error, control)) return false;
    if (candidate.revision.sha256 != current.sha256 || candidate.revision.size != current.size) {
        DiscardUnpublishedMount(candidate);
        return Fail(error, QStringLiteral("Owned solver input snapshot changed during restoration."));
    }
    output = std::move(candidate);
    return true;
}

bool SolverRunStore::verifyPrepared(const QString& directory, QJsonObject& manifest, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    const auto record = readSummary(directory);
    if (!record.valid || !record.preparedAvailable) return Fail(error, QStringLiteral("Prepared solver input snapshot is unavailable."));
    const QString path = File(directory, PreparedFile);
    ProjectFileRevision before, after;
    if (!ProjectStorage::captureRevision(path, before, error, control) || before.sha256 != record.state.value(QStringLiteral("prepared_manifest_sha256")).toString())
        return Fail(error, QStringLiteral("Prepared solver manifest checksum mismatch."));
    QJsonObject candidate;
    if (!SolverInputSnapshot::verify(QFileInfo(path).absolutePath(), candidate, error, control, MaximumPreparedBytes(record.request)) ||
        !ProjectStorage::captureRevision(path, after, error, control)) return false;
    if (before.sha256 != after.sha256 || before.size != after.size || Sha(Encode(candidate)) != before.sha256)
        return Fail(error, QStringLiteral("Prepared solver manifest changed during verification."));
    if (!record.state.value(QStringLiteral("binding_sha256")).toString().isEmpty()) {
        QJsonObject binding;
        if (!ReadBinding(record, binding, error)) return false;
        if (candidate.value(QStringLiteral("abi_version")) != binding.value(QStringLiteral("abi_version")))
            return Fail(error, QStringLiteral("Prepared numeric snapshot ABI differs from its solver execution binding."));
    }
    manifest = std::move(candidate);
    return true;
}

bool SolverRunStore::verifyResult(const QString& directory, QString* error, const LoadControl& control,
    const std::optional<RunnerProcessIdentity>& expectedOwner)
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("Solver result verification cancelled."));
    const auto record = readSummary(directory);
    if (!ExpectedOwner(record, expectedOwner)) return Fail(error, QStringLiteral("Solver journal owner differs from the expected process identity."));
    if (!record.valid || record.status != QStringLiteral("completed") || record.outcome.isEmpty())
        return Fail(error, QStringLiteral("Solver job has no admitted completed outcome."));
    const QString expected = record.outcome.value(QStringLiteral("package_manifest_sha256")).toString();
    if (!Digest(expected)) return Fail(error, QStringLiteral("Completed solver outcome has no result manifest binding."));
    QString admitted;
    if (!VerifyResultPackage(record, admitted, expected, error, control)) return false;
    const auto current = readSummary(directory);
    if (!current.valid || current.status != QStringLiteral("completed") ||
        Encode(current.request) != Encode(record.request) || Encode(current.outcome) != Encode(record.outcome) ||
        current.state.value(QStringLiteral("binding_sha256")) != record.state.value(QStringLiteral("binding_sha256")))
        return Fail(error, QStringLiteral("Solver history changed during result verification."));
    return !control.isCancelled() || Fail(error, QStringLiteral("Solver result verification cancelled."));
}

bool SolverRunStore::recoverAbandoned(const QString& directory, QString* error, const LoadControl& control,
    const QString& disposition, const QString& code, const QString& message,
    const std::optional<RunnerProcessIdentity>& expectedOwner)
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("Solver recovery cancelled."));
    if (!JobPath(directory, true)) return Fail(error, QStringLiteral("Solver recovery directory is unsafe."));
    QLockFile lock(NativeFilePath(File(directory, QStringLiteral(".journal.lock"))));
    if (!Lock(lock, File(directory, QStringLiteral(".journal.lock")), error)) return false;
    const auto record = readSummary(directory);
    if (!ExpectedOwner(record, expectedOwner)) return Fail(error, QStringLiteral("Solver journal owner differs from the expected process identity."));
    if (!record.valid || !record.outcome.isEmpty() || !record.owner || InspectOwner(*record.owner) != OwnerState::Dead)
        return Fail(error, QStringLiteral("Solver owner is not proven exited, or this job is already terminal."));
    QString packageSha, validationError;
    const bool published = QFileInfo::exists(record.packageDirectory);
    const bool completed = published && VerifyPackage(record, packageSha, &validationError, control);
    if (control.isCancelled()) return Fail(error, QStringLiteral("Solver recovery cancelled."));
    if (disposition != QStringLiteral("interrupted") && disposition != QStringLiteral("cancelled") && disposition != QStringLiteral("timeout"))
        return Fail(error, QStringLiteral("Unsupported solver recovery disposition."));
    QString stopped;
    Cancellation(directory, record.state.value(QStringLiteral("request_sha256")).toString(), record.request.value(QStringLiteral("owner_nonce")).toString(), &stopped);
    const QString status = completed ? QStringLiteral("completed") : published ? QStringLiteral("interrupted") : stopped.isEmpty() ? disposition : stopped;
    const QString terminalCode = completed ? QStringLiteral("recovered_completed") : published ? QStringLiteral("abandoned_invalid_result")
        : status == QStringLiteral("timeout") ? QStringLiteral("hard_timeout") : status == QStringLiteral("cancelled") ? QStringLiteral("cancelled")
        : code.isEmpty() ? QStringLiteral("owner_exited") : code;
    return WriteOutcome(record, status, terminalCode,
        completed ? QStringLiteral("Recovered the verified result published before the host exited.")
            : published ? QStringLiteral("Host exited with an unadmitted result: %1").arg(validationError)
            : status == QStringLiteral("timeout") ? QStringLiteral("Solver host exceeded its hard timeout.")
            : status == QStringLiteral("cancelled") ? QStringLiteral("Solver run cancelled.")
                        : message.isEmpty() ? QStringLiteral("Host exited without publishing a completed result.") : message,
        completed ? 0 : -1, packageSha, true, error);
}
