#include "RunProfile.h"

#include "RunRequest.h"

#include <QSet>

#include <cmath>

namespace {

constexpr quint64 MaximumExactJsonInteger = 9007199254740991ULL;

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool Unsigned(const QJsonObject& object, const QString& key, quint64* result)
{
    const auto value = object.value(key);
    const double number = value.toDouble(-1.0);
    if (!value.isDouble() || !std::isfinite(number) || number < 0.0 ||
        number > static_cast<double>(MaximumExactJsonInteger) ||
        std::floor(number) != number) return false;
    *result = static_cast<quint64>(number);
    return true;
}

bool ExactKeys(const QJsonObject& object, const QJsonObject& prototype)
{
    return object.keys() == prototype.keys();
}

} // namespace

QString RunProfile::validate() const
{
    if (engine != RunEngine::SolverLibrary && engine != RunEngine::CommandLine)
        return QStringLiteral("run execution engine is unsupported");
    if (inputMode != RunInputMode::LegacyParameters &&
        inputMode != RunInputMode::CanonicalConfig)
        return QStringLiteral("run input mode is unsupported");
    if (solverId.trimmed().isEmpty() || solverVersion.trimmed().isEmpty())
        return QStringLiteral("solver identity must not be empty");
    if (engine == RunEngine::CommandLine && inputMode == RunInputMode::LegacyParameters &&
        solverId != QStringLiteral("maccormack"))
        return QStringLiteral("legacy parameter import requires maccormack");
    if (executionMode != QStringLiteral("production") &&
        executionMode != QStringLiteral("developer"))
        return QStringLiteral("executionMode is unsupported");
    if (!std::isfinite(maxCfl) || maxCfl <= 0.0 ||
        !std::isfinite(checkpointIntervalSeconds) || checkpointIntervalSeconds < 0.0 ||
        (checkpointsEnabled && checkpointIntervalSeconds == 0.0) ||
        maximumStagingBytes == 0 || maximumMemoryBytes == 0 ||
        hardTimeoutSeconds == 0 || gaugeSampleIntervalSteps == 0 ||
        snapshotIntervalSteps > MaximumExactJsonInteger ||
        minimumFreeBytes > MaximumExactJsonInteger ||
        maximumStagingBytes > MaximumExactJsonInteger ||
        maximumMemoryBytes > MaximumExactJsonInteger ||
        hardTimeoutSeconds > MaximumExactJsonInteger ||
        gaugeSampleIntervalSteps > MaximumExactJsonInteger)
        return QStringLiteral("run resource/output policy is invalid");
    return {};
}

QJsonObject RunProfile::toJson() const
{
    return {
        {QStringLiteral("schema_version"), SchemaVersion},
        {QStringLiteral("execution_engine"), engine == RunEngine::SolverLibrary
            ? QStringLiteral("solver_library") : QStringLiteral("command_line")},
        {QStringLiteral("solver_library"), solverLibraryPath},
        {QStringLiteral("input_mode"), inputMode == RunInputMode::CanonicalConfig
            ? QStringLiteral("canonical_config") : QStringLiteral("legacy_parameters")},
        {QStringLiteral("canonical_config"), canonicalConfigPath},
        {QStringLiteral("solver_id"), solverId},
        {QStringLiteral("solver_version"), solverVersion},
        {QStringLiteral("toolchain"), QJsonObject{
            {QStringLiteral("config_executable"), toolchain.configExecutable},
            {QStringLiteral("runner_executable"), toolchain.runnerExecutable},
            {QStringLiteral("backend_executable"), toolchain.backendExecutable}}},
        {QStringLiteral("execution_mode"), executionMode},
        {QStringLiteral("max_cfl"), maxCfl},
        {QStringLiteral("snapshot_interval_steps"), static_cast<qint64>(snapshotIntervalSteps)},
        {QStringLiteral("save_velocities"), saveVelocities},
        {QStringLiteral("save_bathymetry"), saveBathymetry},
        {QStringLiteral("checkpoints_enabled"), checkpointsEnabled},
        {QStringLiteral("checkpoint_interval_seconds"), checkpointIntervalSeconds},
        {QStringLiteral("minimum_free_bytes"), static_cast<qint64>(minimumFreeBytes)},
        {QStringLiteral("maximum_staging_bytes"), static_cast<qint64>(maximumStagingBytes)},
        {QStringLiteral("maximum_memory_bytes"), static_cast<qint64>(maximumMemoryBytes)},
        {QStringLiteral("hard_timeout_seconds"), static_cast<qint64>(hardTimeoutSeconds)},
        {QStringLiteral("gauge_sample_interval_steps"), static_cast<qint64>(gaugeSampleIntervalSteps)},
    };
}

bool RunProfile::fromJson(const QJsonObject& wire, RunProfile* result, QString* error)
{
    if (!result) return Fail(error, QStringLiteral("run profile destination is missing"));
    quint64 version = 0;
    if (!Unsigned(wire, QStringLiteral("schema_version"), &version) ||
        (version != 1 && version != SchemaVersion))
        return Fail(error, QStringLiteral("run profile schema version is unsupported"));
    QJsonObject object = wire;
    if (version == 1) {
        // Schema 1 described only the CLI toolchain. Preserve that choice;
        // opening an old project must never reinterpret an executable as DLL.
        if (object.contains(QStringLiteral("execution_engine")) || object.contains(QStringLiteral("solver_library")))
            return Fail(error, QStringLiteral("run profile fields do not match schema 1"));
        object.insert(QStringLiteral("schema_version"), SchemaVersion);
        object.insert(QStringLiteral("execution_engine"), QStringLiteral("command_line"));
        object.insert(QStringLiteral("solver_library"), QString());
    }
    const RunProfile defaults;
    const auto prototype = defaults.toJson();
    if (!ExactKeys(object, prototype))
        return Fail(error, QStringLiteral("run profile fields do not match schema 2"));
    for (const auto& key : {"execution_engine", "solver_library", "input_mode", "canonical_config", "solver_id", "solver_version", "execution_mode"}) {
        if (!object.value(QLatin1String(key)).isString())
            return Fail(error, QStringLiteral("run profile text field is invalid: %1").arg(QLatin1String(key)));
    }
    if (!object.value(QStringLiteral("toolchain")).isObject())
        return Fail(error, QStringLiteral("run profile toolchain is invalid"));
    const auto tools = object.value(QStringLiteral("toolchain")).toObject();
    if (!ExactKeys(tools, prototype.value(QStringLiteral("toolchain")).toObject()))
        return Fail(error, QStringLiteral("run profile toolchain fields are invalid"));
    for (const auto& key : tools.keys()) {
        if (!tools.value(key).isString())
            return Fail(error, QStringLiteral("run profile tool path must be text"));
    }
    for (const auto& key : {"save_velocities", "save_bathymetry", "checkpoints_enabled"}) {
        if (!object.value(QLatin1String(key)).isBool())
            return Fail(error, QStringLiteral("run profile boolean field is invalid: %1").arg(QLatin1String(key)));
    }
    for (const auto& key : {"max_cfl", "checkpoint_interval_seconds"}) {
        if (!object.value(QLatin1String(key)).isDouble())
            return Fail(error, QStringLiteral("run profile numeric field is invalid: %1").arg(QLatin1String(key)));
    }
    RunProfile candidate;
    const QString engine = object.value(QStringLiteral("execution_engine")).toString();
    if (engine == QStringLiteral("command_line")) candidate.engine = RunEngine::CommandLine;
    else if (engine != QStringLiteral("solver_library"))
        return Fail(error, QStringLiteral("run execution engine is unsupported"));
    candidate.solverLibraryPath = object.value(QStringLiteral("solver_library")).toString();
    const auto mode = object.value(QStringLiteral("input_mode")).toString();
    if (mode == QStringLiteral("canonical_config")) candidate.inputMode = RunInputMode::CanonicalConfig;
    else if (mode != QStringLiteral("legacy_parameters"))
        return Fail(error, QStringLiteral("run input mode is unsupported"));
    candidate.canonicalConfigPath = object.value(QStringLiteral("canonical_config")).toString();
    candidate.solverId = object.value(QStringLiteral("solver_id")).toString();
    candidate.solverVersion = object.value(QStringLiteral("solver_version")).toString();
    candidate.executionMode = object.value(QStringLiteral("execution_mode")).toString();
    candidate.toolchain.configExecutable = tools.value(QStringLiteral("config_executable")).toString();
    candidate.toolchain.runnerExecutable = tools.value(QStringLiteral("runner_executable")).toString();
    candidate.toolchain.backendExecutable = tools.value(QStringLiteral("backend_executable")).toString();
    candidate.maxCfl = object.value(QStringLiteral("max_cfl")).toDouble();
    candidate.checkpointIntervalSeconds = object.value(QStringLiteral("checkpoint_interval_seconds")).toDouble();
    candidate.saveVelocities = object.value(QStringLiteral("save_velocities")).toBool();
    candidate.saveBathymetry = object.value(QStringLiteral("save_bathymetry")).toBool();
    candidate.checkpointsEnabled = object.value(QStringLiteral("checkpoints_enabled")).toBool();
    if (!Unsigned(object, QStringLiteral("snapshot_interval_steps"), &candidate.snapshotIntervalSteps) ||
        !Unsigned(object, QStringLiteral("minimum_free_bytes"), &candidate.minimumFreeBytes) ||
        !Unsigned(object, QStringLiteral("maximum_staging_bytes"), &candidate.maximumStagingBytes) ||
        !Unsigned(object, QStringLiteral("maximum_memory_bytes"), &candidate.maximumMemoryBytes) ||
        !Unsigned(object, QStringLiteral("hard_timeout_seconds"), &candidate.hardTimeoutSeconds) ||
        !Unsigned(object, QStringLiteral("gauge_sample_interval_steps"), &candidate.gaugeSampleIntervalSteps))
        return Fail(error, QStringLiteral("run profile integer field is invalid"));
    const auto validation = candidate.validate();
    if (!validation.isEmpty()) return Fail(error, validation);
    *result = candidate;
    if (error) error->clear();
    return true;
}

void RunProfile::applyTo(RunRequest& request) const
{
    request.toolchain = toolchain;
    request.inputMode = inputMode;
    request.canonicalConfigPath = canonicalConfigPath;
    request.solverId = solverId;
    request.solverVersion = solverVersion;
    request.executionMode = executionMode;
    request.maxCfl = maxCfl;
    request.snapshotIntervalSteps = snapshotIntervalSteps;
    request.saveVelocities = saveVelocities;
    request.saveBathymetry = saveBathymetry;
    request.checkpointsEnabled = checkpointsEnabled;
    request.checkpointIntervalSeconds = checkpointIntervalSeconds;
    request.minimumFreeBytes = minimumFreeBytes;
    request.maximumStagingBytes = maximumStagingBytes;
    request.maximumMemoryBytes = maximumMemoryBytes;
    request.hardTimeoutSeconds = hardTimeoutSeconds;
    request.gaugeSampleIntervalSteps = gaugeSampleIntervalSteps;
}

RunProfile RunProfile::fromRequest(const RunRequest& request)
{
    RunProfile profile;
    profile.engine = RunEngine::CommandLine;
    profile.toolchain = request.toolchain;
    profile.inputMode = request.inputMode;
    profile.canonicalConfigPath = request.canonicalConfigPath;
    profile.solverId = request.solverId;
    profile.solverVersion = request.solverVersion;
    profile.executionMode = request.executionMode;
    profile.maxCfl = request.maxCfl;
    profile.snapshotIntervalSteps = request.snapshotIntervalSteps;
    profile.saveVelocities = request.saveVelocities;
    profile.saveBathymetry = request.saveBathymetry;
    profile.checkpointsEnabled = request.checkpointsEnabled;
    profile.checkpointIntervalSeconds = request.checkpointIntervalSeconds;
    profile.minimumFreeBytes = request.minimumFreeBytes;
    profile.maximumStagingBytes = request.maximumStagingBytes;
    profile.maximumMemoryBytes = request.maximumMemoryBytes;
    profile.hardTimeoutSeconds = request.hardTimeoutSeconds;
    profile.gaugeSampleIntervalSteps = request.gaugeSampleIntervalSteps;
    return profile;
}
