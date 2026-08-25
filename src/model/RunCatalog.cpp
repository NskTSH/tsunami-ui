#include "RunCatalog.h"

#include "TerminalRunManifest.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr qint64 MaximumRequestBytes = 1024LL * 1024LL;

std::optional<quint64> ExactUnsigned(const QJsonValue& value)
{
    if (!value.isDouble()) return std::nullopt;
    const double number = value.toDouble();
    constexpr double MaximumExactInteger = 9007199254740991.0;
    if (!std::isfinite(number) || number < 0.0 ||
        number > MaximumExactInteger || std::floor(number) != number) {
        return std::nullopt;
    }
    return static_cast<quint64>(number);
}

bool IsWithin(const QString& child, const QString& parent)
{
    const QString cleanChild = QDir::cleanPath(QFileInfo(child).absoluteFilePath());
    QString cleanParent = QDir::cleanPath(QFileInfo(parent).absoluteFilePath());
    if (!cleanParent.endsWith(QLatin1Char('/')))
        cleanParent += QLatin1Char('/');
#ifdef Q_OS_WIN
    return cleanChild.startsWith(cleanParent, Qt::CaseInsensitive);
#else
    return cleanChild.startsWith(cleanParent, Qt::CaseSensitive);
#endif
}

bool IsSamePath(const QString& left, const QString& right)
{
#ifdef Q_OS_WIN
    return QDir::cleanPath(QFileInfo(left).absoluteFilePath()).compare(
        QDir::cleanPath(QFileInfo(right).absoluteFilePath()),
        Qt::CaseInsensitive) == 0;
#else
    return QDir::cleanPath(QFileInfo(left).absoluteFilePath()) ==
        QDir::cleanPath(QFileInfo(right).absoluteFilePath());
#endif
}

RunCatalogEntry ReadRequest(const QFileInfo& directory, const QString& runsRoot)
{
    RunCatalogEntry entry;
    entry.runId = directory.fileName();
    entry.requestDirectory = directory.absoluteFilePath();
    const QFileInfo requestInfo(
        QDir(entry.requestDirectory).filePath(QStringLiteral("run-request.json")));
    entry.updatedAtUtc = requestInfo.lastModified().toUTC();
    if (!requestInfo.exists() || !requestInfo.isFile() || requestInfo.isSymLink() ||
        requestInfo.size() <= 0 || requestInfo.size() > MaximumRequestBytes) {
        entry.state = RunCatalogState::Corrupt;
        entry.error = QStringLiteral("run-request.json is missing, unsafe, or oversized");
        return entry;
    }
    QFile requestFile(requestInfo.absoluteFilePath());
    if (!requestFile.open(QIODevice::ReadOnly)) {
        entry.state = RunCatalogState::Corrupt;
        entry.error = requestFile.errorString();
        return entry;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        requestFile.read(MaximumRequestBytes + 1), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        entry.state = RunCatalogState::Corrupt;
        entry.error = QStringLiteral("run request JSON is invalid");
        return entry;
    }
    const QJsonObject root = document.object();
    const auto schemaVersion = ExactUnsigned(
        root.value(QStringLiteral("schema_version")));
    if (!schemaVersion ||
        *schemaVersion > static_cast<quint64>(std::numeric_limits<qint64>::max())) {
        entry.state = RunCatalogState::Corrupt;
        entry.error = QStringLiteral("run request schema version is invalid");
        return entry;
    }
    const VersionedDocumentAdmission requestAdmission = ClassifySchemaVersion(
        static_cast<qint64>(*schemaVersion), RunRequest::SchemaVersion);
    if (IsUnsupportedVersion(requestAdmission)) {
        entry.state = RunCatalogState::UnsupportedVersion;
        entry.error = QStringLiteral(
            "run request schema version %1 is %2 than supported version %3")
            .arg(*schemaVersion)
            .arg(*schemaVersion > static_cast<quint64>(RunRequest::SchemaVersion)
                     ? QStringLiteral("newer") : QStringLiteral("older"))
            .arg(RunRequest::SchemaVersion);
        return entry;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[a-z0-9][a-z0-9._-]{0,47}$"));
    const QJsonObject toolchain = root.value(QStringLiteral("toolchain")).toObject();
    const QJsonObject policy = root.value(QStringLiteral("policy")).toObject();
    if (!root.value(QStringLiteral("run_id")).isString() ||
        !root.value(QStringLiteral("request_directory")).isString() ||
        !root.value(QStringLiteral("package_directory")).isString() ||
        !root.value(QStringLiteral("cancellation_file")).isString() ||
        !root.value(QStringLiteral("host_lock_file")).isString() ||
        !root.value(QStringLiteral("runner_control_file")).isString() ||
        !root.value(QStringLiteral("dispatcher_control_file")).isString() ||
        !root.value(QStringLiteral("dispatch_lease_file")).isString() ||
        !root.value(QStringLiteral("dispatch_outcome_file")).isString() ||
        !root.value(QStringLiteral("telemetry_file")).isString() ||
        !root.value(QStringLiteral("dispatcher_executable")).isString() ||
        !root.value(QStringLiteral("legacy_parameters")).isString() ||
        !root.value(QStringLiteral("bathymetry")).isString() ||
        !root.value(QStringLiteral("solver_id")).isString() ||
        !root.value(QStringLiteral("solver_version")).isString() ||
        !toolchain.value(QStringLiteral("config_executable")).isString() ||
        !toolchain.value(QStringLiteral("runner_executable")).isString() ||
        !toolchain.value(QStringLiteral("backend_executable")).isString() ||
        !policy.value(QStringLiteral("execution_mode")).isString() ||
        !policy.value(QStringLiteral("max_cfl")).isDouble() ||
        !policy.value(QStringLiteral("save_velocities")).isBool() ||
        !policy.value(QStringLiteral("save_bathymetry")).isBool() ||
        !policy.value(QStringLiteral("checkpoints_enabled")).isBool() ||
        !policy.value(QStringLiteral("checkpoint_interval_seconds")).isDouble()) {
        entry.state = RunCatalogState::Corrupt;
        entry.error = QStringLiteral("run request identity fields are invalid");
        return entry;
    }
    entry.runId = root.value(QStringLiteral("run_id")).toString();
    entry.packageDirectory =
        root.value(QStringLiteral("package_directory")).toString();
    const QString declaredRequest =
        root.value(QStringLiteral("request_directory")).toString();
    const QString cancellationFile =
        root.value(QStringLiteral("cancellation_file")).toString();
    const QString hostLockFile =
        root.value(QStringLiteral("host_lock_file")).toString();
    const QString controlFile =
        root.value(QStringLiteral("runner_control_file")).toString();
    const QString dispatcherControlFile =
        root.value(QStringLiteral("dispatcher_control_file")).toString();
    const QString dispatchLeaseFile =
        root.value(QStringLiteral("dispatch_lease_file")).toString();
    const QString dispatchOutcomeFile =
        root.value(QStringLiteral("dispatch_outcome_file")).toString();
    const QString telemetryFile =
        root.value(QStringLiteral("telemetry_file")).toString();
    const QString dispatcherExecutable =
        root.value(QStringLiteral("dispatcher_executable")).toString();
    const QString runnerExecutable =
        toolchain.value(QStringLiteral("runner_executable")).toString();
    const QString expectedCancellation = QDir(entry.requestDirectory).filePath(
        QStringLiteral("cancel.request"));
    const QString expectedControl = QDir(entry.requestDirectory).filePath(
        QStringLiteral("runner-control.v1"));
    const QString expectedDispatcherControl = QDir(entry.requestDirectory).filePath(
        QStringLiteral("dispatcher-control.v1"));
    const QString expectedHostLock = QDir(QFileInfo(entry.requestDirectory).absolutePath())
        .filePath(QStringLiteral("host-heavy-run.lock"));
    const QString expectedDispatchLease = QDir(QFileInfo(entry.requestDirectory).absolutePath())
        .filePath(QStringLiteral("queue-dispatch.lock"));
    const QString expectedDispatchOutcome = QDir(entry.requestDirectory).filePath(
        QStringLiteral("dispatch-outcome.v1"));
    const QString expectedTelemetry = QDir(entry.requestDirectory).filePath(
        QStringLiteral("run-telemetry.v1"));
    if (!idPattern.match(entry.runId).hasMatch() ||
        !IsSamePath(declaredRequest, entry.requestDirectory) ||
        !IsSamePath(cancellationFile, expectedCancellation) ||
        !IsSamePath(controlFile, expectedControl) ||
        !IsSamePath(dispatcherControlFile, expectedDispatcherControl) ||
        !IsSamePath(hostLockFile, expectedHostLock) ||
        !IsSamePath(dispatchLeaseFile, expectedDispatchLease) ||
        !IsSamePath(dispatchOutcomeFile, expectedDispatchOutcome) ||
        !IsSamePath(telemetryFile, expectedTelemetry) ||
        !QFileInfo(entry.packageDirectory).isAbsolute() ||
        !QFileInfo(runnerExecutable).isAbsolute() ||
        !QFileInfo(dispatcherExecutable).isAbsolute() ||
        !IsWithin(entry.packageDirectory, runsRoot)) {
        entry.state = RunCatalogState::Corrupt;
        entry.error = QStringLiteral("run request paths escape their catalog roots");
        return entry;
    }

    const auto snapshotInterval = ExactUnsigned(
        policy.value(QStringLiteral("snapshot_interval_steps")));
    const auto minimumFree = ExactUnsigned(
        policy.value(QStringLiteral("minimum_free_bytes")));
    const auto maximumStaging = ExactUnsigned(
        policy.value(QStringLiteral("maximum_staging_bytes")));
    const auto maximumMemory = ExactUnsigned(
        policy.value(QStringLiteral("maximum_memory_bytes")));
    const auto hardTimeout = ExactUnsigned(
        policy.value(QStringLiteral("hard_timeout_seconds")));
    const double maxCfl = policy.value(QStringLiteral("max_cfl")).toDouble();
    const double checkpointInterval =
        policy.value(QStringLiteral("checkpoint_interval_seconds")).toDouble();
    if (!snapshotInterval || !minimumFree || !maximumStaging || !maximumMemory ||
        !hardTimeout || *maximumMemory == 0U ||
        !std::isfinite(maxCfl) || !std::isfinite(checkpointInterval)) {
        entry.state = RunCatalogState::Corrupt;
        entry.error = QStringLiteral("run request policy fields are invalid");
        return entry;
    }
    RunRequest request;
    request.runId = entry.runId;
    request.requestDirectory = entry.requestDirectory;
    request.packageDirectory = entry.packageDirectory;
    request.legacyParametersPath =
        root.value(QStringLiteral("legacy_parameters")).toString();
    request.bathymetryPath = root.value(QStringLiteral("bathymetry")).toString();
    request.solverId = root.value(QStringLiteral("solver_id")).toString();
    request.solverVersion = root.value(QStringLiteral("solver_version")).toString();
    request.toolchain.configExecutable =
        toolchain.value(QStringLiteral("config_executable")).toString();
    request.toolchain.runnerExecutable = runnerExecutable;
    request.toolchain.backendExecutable =
        toolchain.value(QStringLiteral("backend_executable")).toString();
    request.dispatcherExecutable = dispatcherExecutable;
    request.executionMode = policy.value(QStringLiteral("execution_mode")).toString();
    request.maxCfl = maxCfl;
    request.snapshotIntervalSteps = *snapshotInterval;
    request.saveVelocities = policy.value(QStringLiteral("save_velocities")).toBool();
    request.saveBathymetry = policy.value(QStringLiteral("save_bathymetry")).toBool();
    request.checkpointsEnabled =
        policy.value(QStringLiteral("checkpoints_enabled")).toBool();
    request.checkpointIntervalSeconds = checkpointInterval;
    request.minimumFreeBytes = *minimumFree;
    request.maximumStagingBytes = *maximumStaging;
    request.maximumMemoryBytes = *maximumMemory;
    request.hardTimeoutSeconds = *hardTimeout;
    entry.request = request;

    VersionedDocumentAdmission telemetryAdmission =
        VersionedDocumentAdmission::Missing;
    if (QFileInfo::exists(telemetryFile)) {
        RunTelemetry telemetry = RunTelemetry::load(telemetryFile, entry.runId);
        telemetryAdmission = telemetry.admission();
        if (telemetry.isValid())
            entry.telemetry = std::move(telemetry);
        else
            entry.telemetryError = telemetry.error();
    }

    const QFileInfo manifestInfo(
        QDir(entry.packageDirectory).filePath(QStringLiteral("run_manifest.json")));
    if (manifestInfo.exists()) {
        const TerminalRunManifest manifest = TerminalRunManifest::load(
            entry.packageDirectory, entry.runId, ManifestVerification::ContractOnly);
        if (!manifest.isValid()) {
            entry.state = IsUnsupportedVersion(manifest.admission())
                ? RunCatalogState::UnsupportedVersion
                : RunCatalogState::Corrupt;
            entry.error = manifest.error();
            return entry;
        }
        entry.terminalStatus = manifest.status();
        entry.terminalCode = manifest.code();
        entry.updatedAtUtc = manifestInfo.lastModified().toUTC();
        if (manifest.status() == QStringLiteral("completed"))
            entry.state = RunCatalogState::Completed;
        else if (manifest.status() == QStringLiteral("cancelled"))
            entry.state = RunCatalogState::Cancelled;
        else
            entry.state = RunCatalogState::Failed;
        return entry;
    }
    if (IsUnsupportedVersion(telemetryAdmission)) {
        entry.state = RunCatalogState::UnsupportedVersion;
        entry.error = entry.telemetryError;
        return entry;
    }
    const QFileInfo dispatchOutcomeInfo(dispatchOutcomeFile);
    if (dispatchOutcomeInfo.exists()) {
        if (!dispatchOutcomeInfo.isFile() || dispatchOutcomeInfo.isSymLink() ||
            dispatchOutcomeInfo.size() <= 0 || dispatchOutcomeInfo.size() > 4096) {
            entry.state = RunCatalogState::Corrupt;
            entry.error = QStringLiteral("dispatch outcome is unsafe or oversized");
            return entry;
        }
        QFile outcomeFile(dispatchOutcomeFile);
        if (!outcomeFile.open(QIODevice::ReadOnly)) {
            entry.state = RunCatalogState::Corrupt;
            entry.error = outcomeFile.errorString();
            return entry;
        }
        const QByteArray bytes = outcomeFile.read(4097);
        const QList<QByteArray> lines = bytes.split('\n');
        if (bytes.contains('\r') || lines.size() != 6 ||
            !lines.back().isEmpty() ||
            lines.at(0) != "NSKTSH-DISPATCH-OUTCOME-V1" ||
            lines.at(1) != "schema_version=1" ||
            lines.at(2) != QByteArray("run_id=") + entry.runId.toLatin1() ||
            (lines.at(3) != "status=failed" && lines.at(3) != "status=cancelled") ||
            !lines.at(4).startsWith("code=") || lines.at(4).size() <= 5) {
            entry.state = RunCatalogState::Corrupt;
            entry.error = QStringLiteral("dispatch outcome contract is invalid");
            return entry;
        }
        static const QRegularExpression codePattern(
            QStringLiteral("^[a-z][a-z0-9_]{0,63}$"));
        entry.terminalCode = QString::fromLatin1(lines.at(4).mid(5));
        if (!codePattern.match(entry.terminalCode).hasMatch()) {
            entry.state = RunCatalogState::Corrupt;
            entry.error = QStringLiteral("dispatch outcome code is invalid");
            return entry;
        }
        entry.terminalStatus = QString::fromLatin1(lines.at(3).mid(7));
        entry.state = entry.terminalStatus == QStringLiteral("cancelled")
            ? RunCatalogState::Cancelled : RunCatalogState::Failed;
        entry.updatedAtUtc = dispatchOutcomeInfo.lastModified().toUTC();
        return entry;
    }
    const QFileInfo controlInfo(controlFile);
    if (controlInfo.exists()) {
        const RunnerControlLoadResult control =
            RunnerProcessControl::loadAndVerify(
                controlFile, entry.runId, runnerExecutable);
        entry.updatedAtUtc = controlInfo.lastModified().toUTC();
        if (!control.isValid()) {
            entry.state = RunCatalogState::Interrupted;
            entry.error = QStringLiteral("stale or invalid runner control: %1")
                .arg(control.error);
            return entry;
        }
        entry.runnerProcess = control.identity;
        const QFileInfo dispatcherInfo(dispatcherControlFile);
        if (dispatcherInfo.exists()) {
            const RunnerControlLoadResult dispatcher =
                RunnerProcessControl::loadAndVerify(
                    dispatcherControlFile, entry.runId, dispatcherExecutable,
                    QStringLiteral("dispatcher"));
            if (dispatcher.isValid())
                entry.dispatcherProcess = dispatcher.identity;
        }
        const QFileInfo cancellationInfo(cancellationFile);
        const bool cancelling = cancellationInfo.exists() &&
            cancellationInfo.isFile() && !cancellationInfo.isSymLink();
        entry.state = cancelling ? RunCatalogState::Cancelling
                                 : RunCatalogState::Active;
        return entry;
    }
    if (QFileInfo(entry.packageDirectory).exists()) {
        entry.state = RunCatalogState::Interrupted;
        return entry;
    }
    const QFileInfo dispatcherInfo(dispatcherControlFile);
    if (dispatcherInfo.exists()) {
        const RunnerControlLoadResult dispatcher =
            RunnerProcessControl::loadAndVerify(
                dispatcherControlFile, entry.runId, dispatcherExecutable,
                QStringLiteral("dispatcher"));
        entry.updatedAtUtc = dispatcherInfo.lastModified().toUTC();
        if (!dispatcher.isValid()) {
            entry.state = RunCatalogState::Queued;
            entry.error = QStringLiteral("stale dispatcher claim will be recovered: %1")
                .arg(dispatcher.error);
            return entry;
        }
        entry.dispatcherProcess = dispatcher.identity;
        entry.state = RunCatalogState::Preparing;
        return entry;
    }
    return entry;
}

} // namespace

QList<RunCatalogEntry> RunCatalog::scan(const QString& applicationDataDirectory)
{
    QList<RunCatalogEntry> entries;
    const QString requestsRoot =
        QDir(applicationDataDirectory).filePath(QStringLiteral("requests"));
    const QString runsRoot =
        QDir(applicationDataDirectory).filePath(QStringLiteral("runs"));
    const QDir requests(requestsRoot);
    for (const QFileInfo& directory : requests.entryInfoList(
             QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time)) {
        if (directory.isSymLink())
            continue;
        entries.append(ReadRequest(directory, runsRoot));
    }
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        return left.updatedAtUtc > right.updatedAtUtc;
    });

    return entries;
}

QString RunCatalog::stateText(const RunCatalogState state)
{
    switch (state) {
    case RunCatalogState::Queued: return QStringLiteral("queued");
    case RunCatalogState::Preparing: return QStringLiteral("preparing");
    case RunCatalogState::Active: return QStringLiteral("active");
    case RunCatalogState::Cancelling: return QStringLiteral("cancelling");
    case RunCatalogState::Completed: return QStringLiteral("completed");
    case RunCatalogState::Failed: return QStringLiteral("failed");
    case RunCatalogState::Cancelled: return QStringLiteral("cancelled");
    case RunCatalogState::Interrupted: return QStringLiteral("interrupted");
    case RunCatalogState::UnsupportedVersion:
        return QStringLiteral("unsupported_version");
    case RunCatalogState::Corrupt: return QStringLiteral("corrupt");
    }
    return QStringLiteral("corrupt");
}
