#include "RunRequest.h"
#include "WorkspaceScenarioJson_p.h"
#include "TerminalRunManifest.h"
#include "ScenarioDocument.h"
#include "ProjectAssetPromotion.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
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

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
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

    QList<QPair<QString, QString>> files{
        {request.toolchain.configExecutable, QStringLiteral("configExecutable")},
        {request.toolchain.runnerExecutable, QStringLiteral("runnerExecutable")},
        {request.dispatcherExecutable, QStringLiteral("dispatcherExecutable")},
    };
    if (request.inputMode == RunInputMode::LegacyParameters) {
        files.append({request.legacyParametersPath, QStringLiteral("legacyParametersPath")});
        files.append({request.bathymetryPath, QStringLiteral("bathymetryPath")});
    } else {
        files.append({request.canonicalConfigPath, QStringLiteral("canonicalConfigPath")});
    }
    if (request.inputMode == RunInputMode::LegacyParameters ||
        !request.toolchain.backendExecutable.isEmpty()) {
        files.append({request.toolchain.backendExecutable, QStringLiteral("backendExecutable")});
    }
    for (const auto& [path, field] : files) {
        const QString error = AbsoluteRegularFileError(path, field);
        if (!error.isEmpty())
            return error;
    }
    const auto profileError = RunProfile::fromRequest(request).validate();
    if (!profileError.isEmpty()) return profileError;
    const auto gaugeError = GaugeDefinitions::validate(request.gauges);
    if (!gaugeError.isEmpty()) return gaugeError;
    if (!request.restartFromPackage.isEmpty()) {
        const QFileInfo parent(request.restartFromPackage);
        if (!parent.isAbsolute() || !parent.isDir() || parent.isSymLink())
            return QStringLiteral("restart parent must be an existing absolute regular directory");
        if (QDir::cleanPath(parent.absoluteFilePath()).compare(
                QDir::cleanPath(packageInfo.absoluteFilePath()), Qt::CaseInsensitive) == 0)
            return QStringLiteral("restart parent and new output package must differ");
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
    if (inputMode == RunInputMode::CanonicalConfig) return configDryRunArguments();
    QStringList arguments{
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
    if (!gauges.isEmpty()) {
        arguments.append({QStringLiteral("--gauge-sample-interval-steps"),
                          QString::number(gaugeSampleIntervalSteps)});
        for (const auto& gauge : gauges) {
            arguments.append({QStringLiteral("--gauge"), QStringLiteral("%1:%2:%3")
                .arg(gauge.id, QString::number(gauge.x, 'g', 17),
                     QString::number(gauge.y, 'g', 17))});
        }
    }
    return arguments;
}

QStringList RunRequest::configValidationArguments() const
{
    return {QStringLiteral("validate"), QStringLiteral("--config"), configPath()};
}

QStringList RunRequest::configDryRunArguments() const
{
    return {QStringLiteral("--dry-run"), QStringLiteral("--config"), configPath()};
}

QStringList RunRequest::runnerArguments() const
{
    QStringList arguments{
        QStringLiteral("run"),
        QStringLiteral("--config"), configPath(),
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
    if (!toolchain.backendExecutable.isEmpty())
        arguments.append({QStringLiteral("--backend-exe"), toolchain.backendExecutable});
    if (!restartFromPackage.isEmpty())
        arguments.append({QStringLiteral("--restart-from"), restartFromPackage});
    return arguments;
}

QJsonObject RunRequest::toJson() const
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
        {QStringLiteral("gauge_sample_interval_steps"),
            static_cast<qint64>(gaugeSampleIntervalSteps)},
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
        {QStringLiteral("input_mode"), inputMode == RunInputMode::CanonicalConfig
            ? QStringLiteral("canonical_config") : QStringLiteral("legacy_parameters")},
        {QStringLiteral("canonical_config"), canonicalConfigPath},
        {QStringLiteral("restart_from_package"), restartFromPackage},
        {QStringLiteral("gauges"), GaugeDefinitions::toJson(gauges)},
        {QStringLiteral("solver_id"), solverId},
        {QStringLiteral("solver_version"), solverVersion},
        {QStringLiteral("toolchain"), toolchainObject},
        {QStringLiteral("policy"), policyObject},
    };
    if (!modelId.isEmpty() || !modelName.isEmpty())
        root.insert(QStringLiteral("model"), QJsonObject{{"id", modelId}, {"name", modelName}});
    return root;
}

bool RunRequest::fromJson(const QJsonObject& object, RunRequest* result, QString* error)
{
    if (!result) return Fail(error, QStringLiteral("run request destination is missing"));
    const auto version = object.value(QStringLiteral("schema_version"));
    if (!version.isDouble() ||
        (version.toDouble() != OldestSupportedSchemaVersion && version.toDouble() != SchemaVersion))
        return Fail(error, QStringLiteral("run request schema version is unsupported"));
    const bool legacy = version.toDouble() == OldestSupportedSchemaVersion;
    RunRequest candidate;
    QJsonObject prototype = candidate.toJson();
    auto expectedPolicy = prototype.value(QStringLiteral("policy")).toObject();
    if (legacy) {
        for (const auto& key : {"input_mode", "canonical_config", "restart_from_package", "gauges"})
            prototype.remove(QLatin1String(key));
        expectedPolicy.remove(QStringLiteral("gauge_sample_interval_steps"));
    }
    if (!legacy && object.contains(QStringLiteral("model"))) {
        const auto model = object.value(QStringLiteral("model")).toObject();
        candidate.modelId = model.value(QStringLiteral("id")).toString();
        candidate.modelName = model.value(QStringLiteral("name")).toString();
        if (!WorkspaceScenarioJson::Keys(model, {"id", "name"}) ||
            !WorkspaceScenarioJson::Identifier(candidate.modelId) ||
            !WorkspaceScenarioJson::Text(candidate.modelName, 256, false))
            return Fail(error, QCoreApplication::translate("RunRequest", "run request model identity is invalid"));
        prototype.insert(QStringLiteral("model"), model);
    }
    if (object.keys() != prototype.keys() ||
        !object.value(QStringLiteral("policy")).isObject() ||
        object.value(QStringLiteral("policy")).toObject().keys() != expectedPolicy.keys())
        return Fail(error, QStringLiteral("run request fields do not match its schema"));
    for (auto iterator = prototype.constBegin(); iterator != prototype.constEnd(); ++iterator) {
        if (iterator.value().isString() && !object.value(iterator.key()).isString())
            return Fail(error, QStringLiteral("run request text field is invalid: %1").arg(iterator.key()));
    }
    QJsonObject profileObject = object.value(QStringLiteral("policy")).toObject();
    // Request schemas 6/7 contain the CLI-only profile projection, not the
    // current UI profile's engine/library fields. Migrate that v1 projection
    // through RunProfile::fromJson without changing the durable request wire.
    profileObject.insert(QStringLiteral("schema_version"), 1);
    for (const auto& key : {"solver_id", "solver_version", "toolchain"})
        profileObject.insert(QLatin1String(key), object.value(QLatin1String(key)));
    profileObject.insert(QStringLiteral("input_mode"), legacy
        ? QJsonValue(QStringLiteral("legacy_parameters")) : object.value(QStringLiteral("input_mode")));
    profileObject.insert(QStringLiteral("canonical_config"), legacy
        ? QJsonValue(QString()) : object.value(QStringLiteral("canonical_config")));
    if (legacy) profileObject.insert(QStringLiteral("gauge_sample_interval_steps"), 1);
    RunProfile profile;
    if (!RunProfile::fromJson(profileObject, &profile, error)) return false;
    profile.applyTo(candidate);
    candidate.runId = object.value(QStringLiteral("run_id")).toString();
    candidate.requestDirectory = object.value(QStringLiteral("request_directory")).toString();
    candidate.packageDirectory = object.value(QStringLiteral("package_directory")).toString();
    candidate.legacyParametersPath = object.value(QStringLiteral("legacy_parameters")).toString();
    candidate.bathymetryPath = object.value(QStringLiteral("bathymetry")).toString();
    candidate.dispatcherExecutable = object.value(QStringLiteral("dispatcher_executable")).toString();
    if (!legacy) {
        candidate.restartFromPackage = object.value(QStringLiteral("restart_from_package")).toString();
        if (!GaugeDefinitions::fromJson(object.value(QStringLiteral("gauges")), candidate.gauges, error))
            return false;
    }
    static const QRegularExpression runIdPattern(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,47}$"));
    if (!runIdPattern.match(candidate.runId).hasMatch() ||
        !QFileInfo(candidate.requestDirectory).isAbsolute() ||
        !QFileInfo(candidate.packageDirectory).isAbsolute())
        return Fail(error, QStringLiteral("run request identity is invalid"));
    const auto derived = candidate.toJson();
    for (const auto& key : {"cancellation_file", "host_lock_file", "runner_control_file",
            "dispatcher_control_file", "dispatch_lease_file", "dispatch_outcome_file", "telemetry_file"}) {
        if (object.value(QLatin1String(key)) != derived.value(QLatin1String(key)))
            return Fail(error, QStringLiteral("run request lifecycle path does not match its directory: %1")
                .arg(QLatin1String(key)));
    }
    *result = candidate;
    if (error) error->clear();
    return true;
}

bool RunRequest::stageCanonicalConfig(QString* error, const QString& sourceDirectory) const
{
    if (inputMode != RunInputMode::CanonicalConfig)
        return Fail(error, QStringLiteral("request does not use a canonical RunConfig"));
    if (!ProjectAssetPromotion::validatePath(configPath(), true, error) ||
        !ProjectAssetPromotion::validatePath(packageDirectory, true, error) ||
        !ProjectAssetPromotion::validatePath(canonicalConfigPath, false, error)) return false;
    const auto pathError = AbsoluteRegularFileError(canonicalConfigPath, QStringLiteral("canonicalConfigPath"));
    if (!pathError.isEmpty()) return Fail(error, pathError);
    const QFileInfo directory(requestDirectory);
    if (!directory.isAbsolute() || !directory.isDir() || directory.isSymLink())
        return Fail(error, QStringLiteral("request directory is unavailable"));
    if (QFileInfo::exists(configPath()))
        return Fail(error, QStringLiteral("staged RunConfig already exists"));
    constexpr qint64 MaximumConfigBytes = 4LL * 1024LL * 1024LL;
    QFile source(canonicalConfigPath);
    if (!source.open(QIODevice::ReadOnly)) return Fail(error, source.errorString());
    const auto bytes = source.read(MaximumConfigBytes + 1);
    if (bytes.size() > MaximumConfigBytes || source.error() != QFileDevice::NoError)
        return Fail(error, QStringLiteral("canonical RunConfig is unreadable or exceeds 4 MiB"));
    QJsonParseError parseError;
    auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return Fail(error, QStringLiteral("canonical RunConfig must be a JSON object"));
    auto root = ScenarioDocument::resolveInputPaths(document.object(), sourceDirectory.isEmpty()
        ? QFileInfo(canonicalConfigPath).absolutePath() : sourceDirectory);
    if (!root.value(QStringLiteral("output")).isObject())
        return Fail(error, QStringLiteral("canonical RunConfig has no output object"));
    auto output = root.value(QStringLiteral("output")).toObject();
    output.insert(QStringLiteral("run_id"), runId);
    output.insert(QStringLiteral("directory"), packageDirectory);
    root.insert(QStringLiteral("output"), output);
    const auto stagedBytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (stagedBytes.size() > MaximumConfigBytes)
        return Fail(error, QStringLiteral("staged RunConfig exceeds 4 MiB"));
    QSaveFile destination(configPath());
    destination.setDirectWriteFallback(false);
    if (!destination.open(QIODevice::WriteOnly) ||
        destination.write(stagedBytes) != stagedBytes.size() || !destination.commit())
        return Fail(error, destination.errorString());
    if (error) error->clear();
    return true;
}

bool RunRequest::applyEffectiveConfiguration(const QJsonObject& configuration, QString* error)
{
    const auto solver = configuration.value(QStringLiteral("solver")).toObject();
    const auto output = configuration.value(QStringLiteral("output")).toObject();
    const auto safety = configuration.value(QStringLiteral("safety")).toObject();
    if (!solver.value(QStringLiteral("id")).isString() ||
        !solver.value(QStringLiteral("version")).isString() ||
        !configuration.value(QStringLiteral("execution_mode")).isString() ||
        !safety.value(QStringLiteral("max_cfl")).isDouble() ||
        output.value(QStringLiteral("run_id")).toString() != runId ||
        QDir::cleanPath(output.value(QStringLiteral("directory")).toString()) != QDir::cleanPath(packageDirectory))
        return Fail(error, QStringLiteral("effective config identity does not match the pending request"));
    for (const auto& field : {QStringLiteral("save_velocities"), QStringLiteral("save_bathymetry"),
                               QStringLiteral("checkpoints_enabled")}) {
        if (!output.value(field).isBool())
            return Fail(error, QStringLiteral("effective config output field is missing: %1").arg(field));
    }
    auto candidate = *this;
    candidate.solverId = solver.value(QStringLiteral("id")).toString();
    candidate.solverVersion = solver.value(QStringLiteral("version")).toString();
    candidate.executionMode = configuration.value(QStringLiteral("execution_mode")).toString();
    candidate.maxCfl = safety.value(QStringLiteral("max_cfl")).toDouble();
    candidate.saveVelocities = output.value(QStringLiteral("save_velocities")).toBool();
    candidate.saveBathymetry = output.value(QStringLiteral("save_bathymetry")).toBool();
    candidate.checkpointsEnabled = output.value(QStringLiteral("checkpoints_enabled")).toBool();
    if (!output.value(QStringLiteral("checkpoint_interval_seconds")).isDouble())
        return Fail(error, QStringLiteral("effective checkpoint interval is missing"));
    candidate.checkpointIntervalSeconds = output.value(QStringLiteral("checkpoint_interval_seconds")).toDouble();
    const auto integer = [&output](const QString& key, quint64& target) {
        const auto value = output.value(key);
        const double number = value.toDouble(-1.0);
        if (!value.isDouble() || !std::isfinite(number) || number < 0.0 ||
            number > 9007199254740991.0 || std::floor(number) != number) return false;
        target = static_cast<quint64>(number);
        return true;
    };
    if (!integer(QStringLiteral("snapshot_interval_steps"), candidate.snapshotIntervalSteps))
        return Fail(error, QStringLiteral("effective snapshot interval is not an exact supported integer"));
    candidate.gauges.clear();
    candidate.gaugeSampleIntervalSteps = 1;
    if (output.contains(QStringLiteral("gauges"))) {
        if (!GaugeDefinitions::fromJson(output.value(QStringLiteral("gauges")), candidate.gauges, error)) return false;
        if (!candidate.gauges.isEmpty() &&
            !integer(QStringLiteral("gauge_sample_interval_steps"), candidate.gaugeSampleIntervalSteps))
            return Fail(error, QStringLiteral("effective gauge interval is not an exact supported integer"));
    }
    const auto profileError = RunProfile::fromRequest(candidate).validate();
    if (!profileError.isEmpty()) return Fail(error, profileError);
    *this = std::move(candidate);
    if (error) error->clear();
    return true;
}

bool RunRequest::validateRestartParent(QString* error, const LoadControl& control) const
{
    if (restartFromPackage.isEmpty()) {
        if (error) error->clear();
        return true;
    }
    const QFileInfo directory(restartFromPackage);
    if (!directory.isAbsolute() || !directory.isDir() || directory.isSymLink())
        return Fail(error, QStringLiteral("restart parent must be an existing absolute regular directory"));
    if (QDir::cleanPath(directory.absoluteFilePath()).compare(
            QDir::cleanPath(QFileInfo(packageDirectory).absoluteFilePath()), Qt::CaseInsensitive) == 0)
        return Fail(error, QStringLiteral("restart must publish into a new package"));
    const auto parent = TerminalRunManifest::load(restartFromPackage, {}, ManifestVerification::VerifyArtifacts, control);
    if (!parent.isValid() || !parent.artifactsVerified())
        return Fail(error, QStringLiteral("restart package verification failed: %1").arg(parent.error()));
    if (parent.runId() == runId)
        return Fail(error, QStringLiteral("restart must use a new run id"));
    const auto checkpointId = parent.succeeded() ? QStringLiteral("final_checkpoint")
                                                : QStringLiteral("recovery_checkpoint");
    const bool structured = !parent.artifactPath(checkpointId).isEmpty() &&
        !parent.artifactPath(QStringLiteral("simulation_identity")).isEmpty() &&
        !parent.artifactPath(QStringLiteral("grid_geometry")).isEmpty();
    const bool coastal = !parent.artifactPath(QStringLiteral("coastal_checkpoint_index_v1")).isEmpty();
    if (!structured && !coastal)
        return Fail(error, QStringLiteral("verified restart package contains no supported checkpoint descriptor"));
    // This proves durable package integrity only. The runner checks checkpoint
    // schema, simulation identity, numerical settings and continuation support.
    if (error) error->clear();
    return true;
}

bool RunRequest::prepareDurableInputs(QString* error, const LoadControl& control,
                                     const QString& canonicalSourceDirectory)
{
    RunRequest candidate = *this;
    std::shared_ptr<ProjectAssetPromotion> promotion;
    if (!ProjectAssetPromotion::prepareRequest(candidate, promotion, error, control, canonicalSourceDirectory)) return false;
    if (promotion) candidate.durablePromotions_.push_back(std::move(promotion));
    *this = std::move(candidate);
    return true;
}

bool RunRequest::persist(QString* error) const
{
    bool managed = false;
    if (!ProjectAssetPromotion::requestContainsManagedReferences(*this, managed, error)) return false;
    if (managed) return Fail(error, QStringLiteral("Run request still references a private project workspace; prepare durable inputs before preflight."));
    QSaveFile file(requestDocumentPath());
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QByteArray document = QJsonDocument(toJson()).toJson(QJsonDocument::Indented);
    if (file.write(document) != document.size()) {
        if (error) *error = file.errorString();
        return false;
    }
    // An attempted atomic replacement may have succeeded even when the caller
    // observes an error. Retain that generation conservatively in this case.
    for (const auto& promotion : durablePromotions_) promotion->beginPublication();
    if (!file.commit()) return Fail(error, file.errorString());
    for (const auto& promotion : durablePromotions_) promotion->commit();
    if (error) error->clear();
    return true;
}
