#include "RunRequest.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

#include <cmath>

namespace {

QString BooleanArgument(const bool value)
{
    return value ? QStringLiteral("true") : QStringLiteral("false");
}

QString AbsoluteRegularFileError(const QString& path, const QString& field)
{
    const QFileInfo info(path);
    if (path.isEmpty() || !info.isAbsolute())
        return QStringLiteral("%1 must be an absolute path").arg(field);
    if (!info.exists() || !info.isFile() || info.isSymLink())
        return QStringLiteral("%1 must be a regular non-symlink file").arg(field);
    return {};
}

QString CommonValidationError(const RunRequest& request)
{
    static const QRegularExpression runIdPattern(
        QStringLiteral("^[a-z0-9][a-z0-9._-]{0,47}$"));
    if (!runIdPattern.match(request.runId).hasMatch())
        return QStringLiteral("runId must use 1-48 lowercase ASCII id characters");

    const QFileInfo requestInfo(request.requestDirectory);
    const QFileInfo packageInfo(request.packageDirectory);
    if (!requestInfo.isAbsolute() || !requestInfo.exists() ||
        !requestInfo.isDir() || requestInfo.isSymLink()) {
        return QStringLiteral("requestDirectory must be an existing absolute regular directory");
    }
    if (!packageInfo.isAbsolute())
        return QStringLiteral("packageDirectory must be absolute");
    if (packageInfo.exists())
        return QStringLiteral("packageDirectory must not exist before dispatch");
    if (QDir::cleanPath(requestInfo.absoluteFilePath()) ==
        QDir::cleanPath(packageInfo.absoluteFilePath())) {
        return QStringLiteral("requestDirectory and packageDirectory must differ");
    }

    const QList<QPair<QString, QString>> files{
        {request.legacyParametersPath, QStringLiteral("legacyParametersPath")},
        {request.bathymetryPath, QStringLiteral("bathymetryPath")},
        {request.toolchain.configExecutable, QStringLiteral("configExecutable")},
        {request.toolchain.runnerExecutable, QStringLiteral("runnerExecutable")},
        {request.toolchain.backendExecutable, QStringLiteral("backendExecutable")},
        {request.dispatcherExecutable, QStringLiteral("dispatcherExecutable")},
    };
    for (const auto& [path, field] : files) {
        const QString error = AbsoluteRegularFileError(path, field);
        if (!error.isEmpty())
            return error;
    }
    if (request.solverId != QStringLiteral("maccormack") ||
        request.solverVersion.isEmpty()) {
        return QStringLiteral("only the declared maccormack toolchain profile is supported");
    }
    if (request.executionMode != QStringLiteral("production") &&
        request.executionMode != QStringLiteral("developer")) {
        return QStringLiteral("executionMode is unsupported");
    }
    constexpr quint64 MaximumExactJsonInteger = 9007199254740991ULL;
    if (!std::isfinite(request.maxCfl) || !(request.maxCfl > 0.0) ||
        !std::isfinite(request.checkpointIntervalSeconds) ||
        request.snapshotIntervalSteps == 0 ||
        (request.checkpointsEnabled && !(request.checkpointIntervalSeconds > 0.0)) ||
        request.maximumStagingBytes == 0 || request.hardTimeoutSeconds == 0 ||
        request.maximumMemoryBytes == 0 ||
        request.snapshotIntervalSteps > MaximumExactJsonInteger ||
        request.minimumFreeBytes > MaximumExactJsonInteger ||
        request.maximumStagingBytes > MaximumExactJsonInteger ||
        request.maximumMemoryBytes > MaximumExactJsonInteger ||
        request.hardTimeoutSeconds > MaximumExactJsonInteger) {
        return QStringLiteral("run resource/output policy is invalid");
    }
    return {};
}

} // namespace

QString RunRequest::configPath() const
{
    return QDir(requestDirectory).filePath(QStringLiteral("run-config.json"));
}

QString RunRequest::cancellationPath() const
{
    return QDir(requestDirectory).filePath(QStringLiteral("cancel.request"));
}

QString RunRequest::hostLockPath() const
{
    return QDir(QFileInfo(requestDirectory).absolutePath())
        .filePath(QStringLiteral("host-heavy-run.lock"));
}

QString RunRequest::runnerControlPath() const
{
    return QDir(requestDirectory).filePath(QStringLiteral("runner-control.v1"));
}

QString RunRequest::dispatcherControlPath() const
{
    return QDir(requestDirectory).filePath(QStringLiteral("dispatcher-control.v1"));
}

QString RunRequest::dispatchLeasePath() const
{
    return QDir(QFileInfo(requestDirectory).absolutePath())
        .filePath(QStringLiteral("queue-dispatch.lock"));
}

QString RunRequest::dispatchOutcomePath() const
{
    return QDir(requestDirectory).filePath(QStringLiteral("dispatch-outcome.v1"));
}

QString RunRequest::telemetryPath() const
{
    return QDir(requestDirectory).filePath(QStringLiteral("run-telemetry.v1"));
}

QString RunRequest::requestDocumentPath() const
{
    return QDir(requestDirectory).filePath(QStringLiteral("run-request.json"));
}

QString RunRequest::terminalManifestPath() const
{
    return QDir(packageDirectory).filePath(QStringLiteral("run_manifest.json"));
}

QString RunRequest::validate() const
{
    const QString commonError = CommonValidationError(*this);
    if (!commonError.isEmpty()) return commonError;
    if (QFileInfo::exists(configPath()) ||
        QFileInfo::exists(cancellationPath()) ||
        QFileInfo::exists(runnerControlPath()) ||
        QFileInfo::exists(dispatcherControlPath()) ||
        QFileInfo::exists(dispatchOutcomePath()) ||
        QFileInfo::exists(telemetryPath()) ||
        QFileInfo::exists(requestDocumentPath())) {
        return QStringLiteral("request artifacts must not exist before launch");
    }
    return {};
}

QString RunRequest::validateForDispatch() const
{
    const QString commonError = CommonValidationError(*this);
    if (!commonError.isEmpty()) return commonError;
    const QFileInfo document(requestDocumentPath());
    if (!document.exists() || !document.isFile() || document.isSymLink())
        return QStringLiteral("immutable run request document is unavailable");
    if (QFileInfo::exists(cancellationPath()) ||
        QFileInfo::exists(runnerControlPath()) ||
        QFileInfo::exists(dispatchOutcomePath()) ||
        QFileInfo::exists(telemetryPath())) {
        return QStringLiteral("queued request has conflicting lifecycle artifacts");
    }
    return {};
}

QStringList RunRequest::configArguments() const
{
    return {
        QStringLiteral("import-par"),
        QStringLiteral("--par"), legacyParametersPath,
        QStringLiteral("--bathymetry"), bathymetryPath,
        QStringLiteral("--output-dir"), packageDirectory,
        QStringLiteral("--run-id"), runId,
        QStringLiteral("--solver-id"), solverId,
        QStringLiteral("--solver-version"), solverVersion,
        QStringLiteral("--execution-mode"), executionMode,
        QStringLiteral("--product-scope"), QStringLiteral("propagation_only"),
        QStringLiteral("--precision"), QStringLiteral("float64"),
        QStringLiteral("--max-cfl"), QString::number(maxCfl, 'g', 17),
        QStringLiteral("--snapshot-interval-steps"),
            QString::number(snapshotIntervalSteps),
        QStringLiteral("--save-velocities"), BooleanArgument(saveVelocities),
        QStringLiteral("--save-bathymetry"), BooleanArgument(saveBathymetry),
        QStringLiteral("--checkpoints-enabled"),
            BooleanArgument(checkpointsEnabled),
        QStringLiteral("--checkpoint-interval-seconds"),
            QString::number(checkpointIntervalSeconds, 'g', 17),
        QStringLiteral("--output-config"), configPath(),
    };
}

QStringList RunRequest::runnerArguments() const
{
    return {
        QStringLiteral("run"),
        QStringLiteral("--config"), configPath(),
        QStringLiteral("--backend-exe"), toolchain.backendExecutable,
        QStringLiteral("--minimum-free-bytes"),
            QString::number(minimumFreeBytes),
        QStringLiteral("--maximum-staging-bytes"),
            QString::number(maximumStagingBytes),
        QStringLiteral("--maximum-memory-bytes"),
            QString::number(maximumMemoryBytes),
        QStringLiteral("--timeout-seconds"),
            QString::number(hardTimeoutSeconds),
        QStringLiteral("--cancel-file"), cancellationPath(),
        QStringLiteral("--host-lock-file"), hostLockPath(),
        QStringLiteral("--runner-control-file"), runnerControlPath(),
        QStringLiteral("--telemetry-file"), telemetryPath(),
    };
}

bool RunRequest::persist(QString* error) const
{
    QJsonObject toolchainObject{
        {QStringLiteral("config_executable"), toolchain.configExecutable},
        {QStringLiteral("runner_executable"), toolchain.runnerExecutable},
        {QStringLiteral("backend_executable"), toolchain.backendExecutable},
    };
    QJsonObject policyObject{
        {QStringLiteral("execution_mode"), executionMode},
        {QStringLiteral("max_cfl"), maxCfl},
        {QStringLiteral("snapshot_interval_steps"),
            static_cast<qint64>(snapshotIntervalSteps)},
        {QStringLiteral("save_velocities"), saveVelocities},
        {QStringLiteral("save_bathymetry"), saveBathymetry},
        {QStringLiteral("checkpoints_enabled"), checkpointsEnabled},
        {QStringLiteral("checkpoint_interval_seconds"),
            checkpointIntervalSeconds},
        {QStringLiteral("minimum_free_bytes"),
            static_cast<qint64>(minimumFreeBytes)},
        {QStringLiteral("maximum_staging_bytes"),
            static_cast<qint64>(maximumStagingBytes)},
        {QStringLiteral("maximum_memory_bytes"),
            static_cast<qint64>(maximumMemoryBytes)},
        {QStringLiteral("hard_timeout_seconds"),
            static_cast<qint64>(hardTimeoutSeconds)},
    };
    QJsonObject root{
        {QStringLiteral("schema_version"), SchemaVersion},
        {QStringLiteral("run_id"), runId},
        {QStringLiteral("request_directory"), requestDirectory},
        {QStringLiteral("package_directory"), packageDirectory},
        {QStringLiteral("cancellation_file"), cancellationPath()},
        {QStringLiteral("host_lock_file"), hostLockPath()},
        {QStringLiteral("runner_control_file"), runnerControlPath()},
        {QStringLiteral("dispatcher_control_file"), dispatcherControlPath()},
        {QStringLiteral("dispatch_lease_file"), dispatchLeasePath()},
        {QStringLiteral("dispatch_outcome_file"), dispatchOutcomePath()},
        {QStringLiteral("telemetry_file"), telemetryPath()},
        {QStringLiteral("dispatcher_executable"), dispatcherExecutable},
        {QStringLiteral("legacy_parameters"), legacyParametersPath},
        {QStringLiteral("bathymetry"), bathymetryPath},
        {QStringLiteral("solver_id"), solverId},
        {QStringLiteral("solver_version"), solverVersion},
        {QStringLiteral("toolchain"), toolchainObject},
        {QStringLiteral("policy"), policyObject},
    };

    QSaveFile file(requestDocumentPath());
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QByteArray document = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(document) != document.size() || !file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}
