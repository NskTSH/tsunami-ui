#include "SolverDispatcherIndex.h"
#include "SolverRunQueueStorage_p.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <system_error>
#include <utility>

using namespace NskTshSolverQueueStorage;

namespace {
constexpr qsizetype MaximumFileEntries = SolverDispatcherIndex::MaximumEntries * 16;

bool Timestamp(const QJsonValue& value, QDateTime* output = nullptr)
{
    if (!value.isString()) return false;
    const auto time = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    if (!time.isValid()) return false;
    if (output) *output = time;
    return true;
}

bool NewerSchema(const QJsonObject& object, const QString& format)
{
    const auto version = object.value(QStringLiteral("schema_version"));
    return object.value(QStringLiteral("format")) == QJsonValue(format) && version.isDouble() &&
        std::floor(version.toDouble()) == version.toDouble() && version.toDouble() > 1;
}

bool Marker(const QJsonObject& object, const SolverDispatcherRecord& record,
            const QString& state, const QString& extra)
{
    return Keys(object, {QStringLiteral("format"), QStringLiteral("schema_version"),
        QStringLiteral("run_id"), QStringLiteral("intent_sha256"), QStringLiteral("state"),
        QStringLiteral("time_utc"), extra}) &&
        object.value(QStringLiteral("format")) == QJsonValue(QStringLiteral("nsktsh-solver-dispatch-marker")) &&
        object.value(QStringLiteral("schema_version")) == QJsonValue(1) &&
        object.value(QStringLiteral("run_id")) == QJsonValue(record.runId) &&
        object.value(QStringLiteral("intent_sha256")) == QJsonValue(record.intentSha256) &&
        object.value(QStringLiteral("state")) == QJsonValue(state) &&
        Timestamp(object.value(QStringLiteral("time_utc")));
}

void Sort(QList<SolverDispatcherRecord>& records)
{
    std::sort(records.begin(), records.end(), [](const auto& left, const auto& right) {
        return left.createdAtUtc == right.createdAtUtc ? left.runId < right.runId
                                                     : left.createdAtUtc < right.createdAtUtc;
    });
}

std::filesystem::path NativeDirectory(const QString& path)
{
#ifdef Q_OS_WIN
    return std::filesystem::path(NativeFilePath(path).toStdWString());
#else
    return std::filesystem::path(QFile::encodeName(path).constData());
#endif
}

std::optional<bool> Present(const QString& path, QString& error)
{
    std::error_code nativeError;
    const auto status = std::filesystem::symlink_status(NativeDirectory(path), nativeError);
    if (nativeError == std::errc::no_such_file_or_directory) return false;
    if (nativeError) {
        error = QStringLiteral("Cannot establish dispatcher metadata presence (OS error %1).")
            .arg(nativeError.value());
        return std::nullopt;
    }
    return status.type() != std::filesystem::file_type::not_found;
}

QString EntryName(const std::filesystem::path& path)
{
#ifdef Q_OS_WIN
    return QString::fromStdWString(path.filename().native());
#else
    const auto name = path.filename().native();
    return QFile::decodeName(QByteArray(name.data(), static_cast<qsizetype>(name.size())));
#endif
}

// The iterator must expose OS enumeration failures: an unreadable registry is
// not evidence that no consumed dispatch exists. No recursion is performed.
template<class Visitor>
bool Visit(const QString& directory, Visitor visitor, QString& error)
{
    std::error_code nativeError;
    auto iterator = std::filesystem::directory_iterator(NativeDirectory(directory),
        std::filesystem::directory_options::none, nativeError);
    if (nativeError) {
        error = QStringLiteral("Cannot enumerate dispatcher metadata directory (OS error %1).")
            .arg(nativeError.value());
        return false;
    }
    const std::filesystem::directory_iterator end;
    while (iterator != end) {
        const QString name = EntryName(iterator->path());
        if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..") ||
            name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))) {
            error = QStringLiteral("Dispatcher metadata enumeration returned an invalid entry name.");
            return false;
        }
        if (!visitor(QFileInfo(File(directory, name)))) return false;
        iterator.increment(nativeError);
        if (nativeError) {
            error = QStringLiteral("Dispatcher metadata enumeration did not complete (OS error %1).")
                .arg(nativeError.value());
            return false;
        }
    }
    return true;
}
}

bool SolverDispatcherIndex::entryPath(const QString& directory)
{
    return Safe(directory, true) &&
        QFileInfo(QFileInfo(directory).absolutePath()).fileName() == QStringLiteral("dispatcher-attempts") &&
        Id(QFileInfo(directory).fileName());
}

SolverDispatcherRecord SolverDispatcherIndex::readSummary(const QString& directory)
{
    SolverDispatcherRecord record;
    record.directory = QDir::cleanPath(QFileInfo(directory).absoluteFilePath());
    record.runId = QFileInfo(record.directory).fileName();
    record.state = QStringLiteral("corrupt");
    const auto invalid = [&](const QString& message, bool unsupported = false) {
        record.valid = false;
        record.unsupportedVersion = unsupported;
        record.state = unsupported ? QStringLiteral("unsupported_version") : QStringLiteral("corrupt");
        record.error = message;
        record.needsRecovery = false;
        return record;
    };
    if (!entryPath(record.directory) || !QFileInfo(record.directory).isDir() ||
        !Read(File(record.directory, QStringLiteral("intent.json")), record.intent, &record.intentSha256))
        return invalid(QStringLiteral("Dispatcher intent is missing, unsafe, oversized or malformed."));
    if (NewerSchema(record.intent, QStringLiteral("nsktsh-solver-dispatch")))
        return invalid(QStringLiteral("Dispatcher intent uses an unsupported newer schema."), true);
    const auto& intent = record.intent;
    if (!Keys(intent, {QStringLiteral("format"), QStringLiteral("schema_version"), QStringLiteral("run_id"),
            QStringLiteral("created_at_utc"), QStringLiteral("dispatcher"), QStringLiteral("host_executable"),
            QStringLiteral("workspace_intent_sha256"), QStringLiteral("queue_origin")}) ||
        intent.value(QStringLiteral("format")) != QJsonValue(QStringLiteral("nsktsh-solver-dispatch")) ||
        intent.value(QStringLiteral("schema_version")) != QJsonValue(1) ||
        intent.value(QStringLiteral("run_id")) != QJsonValue(record.runId) ||
        !Timestamp(intent.value(QStringLiteral("created_at_utc")), &record.createdAtUtc) ||
        !intent.value(QStringLiteral("dispatcher")).isObject() ||
        !(record.dispatcher = Owner(intent.value(QStringLiteral("dispatcher")).toObject())) ||
        !intent.value(QStringLiteral("host_executable")).isString() ||
        !Safe(intent.value(QStringLiteral("host_executable")).toString()) ||
        !Digest(intent.value(QStringLiteral("workspace_intent_sha256")).toString()) ||
        !intent.value(QStringLiteral("queue_origin")).isObject())
        return invalid(QStringLiteral("Dispatcher intent identity, owner, host path or workspace binding is invalid."));
    const auto queue = intent.value(QStringLiteral("queue_origin")).toObject();
    if (!queue.isEmpty() && (!Keys(queue, {QStringLiteral("request_sha256"), QStringLiteral("ready_sha256")}) ||
        !Digest(queue.value(QStringLiteral("request_sha256")).toString()) ||
        !Digest(queue.value(QStringLiteral("ready_sha256")).toString())))
        return invalid(QStringLiteral("Dispatcher queued origin is invalid."));

    const auto receipt = [&](const QString& name, const QString& state, const QString& extra,
                             QJsonObject& value) {
        if (!Read(File(record.directory, name), value)) return false;
        if (NewerSchema(value, QStringLiteral("nsktsh-solver-dispatch-marker"))) {
            record.unsupportedVersion = true;
            return false;
        }
        return Marker(value, record, state, extra);
    };
    const QString hostPath = File(record.directory, QStringLiteral("host.json"));
    const QString admissionPath = File(record.directory, QStringLiteral("admission.json"));
    const QString revokedPath = File(record.directory, QStringLiteral("revoked.json"));
    QString presenceError;
    const auto hasHost = Present(hostPath, presenceError);
    const auto hasAdmission = Present(admissionPath, presenceError);
    const auto hasRevocation = Present(revokedPath, presenceError);
    if (!hasHost || !hasAdmission || !hasRevocation) return invalid(presenceError);
    if (*hasHost) {
        if (!receipt(QStringLiteral("host.json"), QStringLiteral("host_started"), QStringLiteral("host"), record.hostReceipt) ||
            !record.hostReceipt.value(QStringLiteral("host")).isObject() ||
            !(record.host = Owner(record.hostReceipt.value(QStringLiteral("host")).toObject())) ||
            !ProjectStorage::sameFilePath(record.host->executablePath, intent.value(QStringLiteral("host_executable")).toString()))
            return invalid(QStringLiteral("Dispatcher host-start receipt is unsafe, malformed or unbound."), record.unsupportedVersion);
    }
    if (*hasAdmission) {
        if (!receipt(QStringLiteral("admission.json"), QStringLiteral("host_admitted"), QStringLiteral("host"), record.admission) ||
            !record.admission.value(QStringLiteral("host")).isObject())
            return invalid(QStringLiteral("Dispatcher child-admission receipt is malformed or unbound."), record.unsupportedVersion);
        const auto admitted = Owner(record.admission.value(QStringLiteral("host")).toObject());
        if (!admitted || !ProjectStorage::sameFilePath(admitted->executablePath, intent.value(QStringLiteral("host_executable")).toString()) ||
            (record.host && !SameOwner(*record.host, *admitted)))
            return invalid(QStringLiteral("Dispatcher host and child-admission process identities differ."));
        if (!record.host) {
            record.host = admitted;
            record.error = QStringLiteral("Child admission is bound, but the parent host-start receipt is missing.");
        }
    }
    if (*hasRevocation) {
        if (!receipt(QStringLiteral("revoked.json"), QStringLiteral("startup_revoked"), QStringLiteral("reason"), record.revocation) ||
            !record.revocation.value(QStringLiteral("reason")).isString())
            return invalid(QStringLiteral("Dispatcher startup-revocation receipt is malformed or unbound."), record.unsupportedVersion);
        if (record.host || !record.admission.isEmpty() || !record.hostReceipt.isEmpty())
            return invalid(QStringLiteral("Dispatcher startup revocation contradicts a host-start or child-admission receipt."));
    }

    record.valid = true;
    if (!record.revocation.isEmpty()) {
        record.state = QStringLiteral("interrupted");
        record.error = record.revocation.value(QStringLiteral("reason")).toString();
    } else if (record.host) {
        if (ProvenDead(*record.host)) record.state = QStringLiteral("host_exited");
        else if (ProvenDead(*record.dispatcher)) {
            record.state = QStringLiteral("orphaned_host");
            record.needsRecovery = true;
            if (record.error.isEmpty()) record.error = QStringLiteral("Dispatcher parent exited; the authenticated host has not been proven exited.");
        } else record.state = QStringLiteral("host_bound");
    } else if (ProvenDead(*record.dispatcher)) {
        record.state = QStringLiteral("interrupted");
        record.needsRecovery = true;
        record.error = QStringLiteral("Dispatcher parent exited before authenticated host startup; explicit startup revocation is required.");
    } else record.state = QStringLiteral("starting");
    return record;
}

SolverDispatcherScan SolverDispatcherIndex::scan(const QString& applicationRoot, ScanPurpose purpose)
{
    SolverDispatcherScan result;
    const auto incomplete = [&](const QString& message) {
        result.complete = false;
        result.error = message;
        Sort(result.records);
        return result;
    };
    const QString directory = File(applicationRoot, QStringLiteral("dispatcher-attempts"));
    if (!Safe(applicationRoot) || !Safe(directory, true))
        return incomplete(QStringLiteral("Dispatcher registry path is unsafe or not absolute."));
    QString presenceError;
    const auto present = Present(directory, presenceError);
    if (!present) return incomplete(presenceError);
    if (!*present) return result;
    const QFileInfo registry(directory);
    if (!registry.isDir()) return incomplete(QStringLiteral("Dispatcher registry is not a directory."));
    const bool needsSpace = purpose == ScanPurpose::NewAttempt;
    const auto maximumDirectories = MaximumEntries - (needsSpace ? 1 : 0);
    const auto budgetError = needsSpace
        ? QStringLiteral("Run-start registry reached 4096 records; archive verified old history before another calculation.")
        : QStringLiteral("Dispatcher registry exceeds its 4096-directory metadata budget.");
    QString error;
    if (purpose != ScanPurpose::History) {
        // An over-budget registry cannot admit work. Count its top level before
        // opening receipts. Acceptable counts still need the complete scan below.
        qsizetype entries = 0;
        if (!Visit(directory, [&](const QFileInfo&) {
            if (++entries <= maximumDirectories) return true;
            error = budgetError;
            return false;
        }, error)) return incomplete(error);
    }
    qsizetype directories = 0;
    const bool complete = Visit(directory, [&](const QFileInfo& entry) {
        if (!entry.isDir() || entry.isSymLink() || entry.isJunction() || !entryPath(entry.absoluteFilePath())) {
            error = QStringLiteral("Dispatcher registry contains an unsafe or unknown entry: %1").arg(entry.fileName());
            return false;
        }
        if (++directories > maximumDirectories) {
            error = budgetError;
            return false;
        }
        if (!Visit(entry.absoluteFilePath(), [&](const QFileInfo& file) {
            if (file.isDir() || file.isSymLink() || file.isJunction() || !Safe(file.absoluteFilePath()) || !file.isFile()) {
                error = QStringLiteral("Dispatcher metadata entry contains a nested directory or unsafe file: %1").arg(entry.fileName());
                return false;
            }
            ++result.fileEntries;
            const qint64 size = file.size();
            if (size >= 0) {
                if (size > std::numeric_limits<qint64>::max() - result.metadataBytes) {
                    result.metadataBytes = std::numeric_limits<qint64>::max();
                    error = QStringLiteral("Dispatcher metadata byte accounting exceeds its representable range.");
                    return false;
                }
                result.metadataBytes += size;
            }
            if (result.fileEntries > MaximumFileEntries) {
                error = QStringLiteral("Dispatcher registry exceeds its 65536-file metadata entry budget.");
                return false;
            }
            if (size < 0 || size > MaximumMetadataBytes || result.metadataBytes > MaximumScanBytes) {
                error = QStringLiteral("Dispatcher registry exceeds its 1 MiB per-file or 64 MiB aggregate metadata byte budget.");
                return false;
            }
            return true;
        }, error)) return false;
        auto record = readSummary(entry.absoluteFilePath());
        const bool valid = record.valid;
        const QString diagnostic = record.error;
        result.records.append(std::move(record));
        if (!valid) {
            error = QStringLiteral("Dispatcher registry contains an invalid ownership record: %1. %2")
                .arg(entry.fileName(), diagnostic);
            return false;
        }
        return true;
    }, error);
    if (!complete) return incomplete(error);
    Sort(result.records);
    return result;
}
