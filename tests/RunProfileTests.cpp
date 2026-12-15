#include "model/RunProfile.h"
#include "model/RunRequest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <limits>

namespace {

bool WriteBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

RunRequest Request(const QTemporaryDir& temporary)
{
    RunRequest request;
    request.runId = QStringLiteral("new-run");
    request.requestDirectory = temporary.filePath(QStringLiteral("request"));
    request.packageDirectory = temporary.filePath(QStringLiteral("output"));
    QDir().mkpath(request.requestDirectory);
    const auto create = [&temporary](const QString& name) {
        const auto path = temporary.filePath(name);
        return WriteBytes(path, "fixture\n") ? path : QString();
    };
    request.legacyParametersPath = create(QStringLiteral("scenario.par"));
    request.bathymetryPath = create(QStringLiteral("bathymetry.asc"));
    request.toolchain.configExecutable = create(QStringLiteral("tsunami-cpu.exe"));
    request.toolchain.runnerExecutable = request.toolchain.configExecutable;
    request.toolchain.backendExecutable = request.toolchain.configExecutable;
    request.dispatcherExecutable = create(QStringLiteral("TsunamiSimUI.exe"));
    return request;
}

bool WriteParent(const QString& directory, const QString& checkpointId = QStringLiteral("final_checkpoint"))
{
    if (!QDir().mkpath(directory)) return false;
    QJsonArray artifacts;
    for (const auto& id : {QStringLiteral("simulation_identity"), QStringLiteral("grid_geometry"), checkpointId}) {
        const QByteArray content = id.toUtf8() + '\n';
        if (!WriteBytes(QDir(directory).filePath(id + QStringLiteral(".txt")), content)) return false;
        artifacts.append(QJsonObject{
            {QStringLiteral("id"), id},
            {QStringLiteral("path"), id + QStringLiteral(".txt")},
            {QStringLiteral("media_type"), QStringLiteral("text/plain; charset=utf-8")},
            {QStringLiteral("dtype"), QStringLiteral("fixture")},
            {QStringLiteral("required"), true},
            {QStringLiteral("shape"), QJsonArray{1}},
            {QStringLiteral("size_bytes"), content.size()},
            {QStringLiteral("sha256"), QString::fromLatin1(QCryptographicHash::hash(
                content, QCryptographicHash::Sha256).toHex())},
        });
    }
    const QJsonObject manifest{
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("run_id"), QStringLiteral("parent-run")},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-09-22T00:00:00Z")},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-09-22T00:00:01Z")},
        {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("effective_config"), QJsonObject{}},
        {QStringLiteral("artifacts"), artifacts},
        {QStringLiteral("terminal_outcome"), QJsonObject{
            {QStringLiteral("code"), QStringLiteral("completed")},
            {QStringLiteral("status"), QStringLiteral("completed")},
            {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("fixture")},
            {QStringLiteral("details"), QJsonArray{}},
        }},
    };
    return WriteBytes(QDir(directory).filePath(QStringLiteral("run_manifest.json")),
                      QJsonDocument(manifest).toJson());
}

} // namespace

class RunProfileTests : public QObject
{
    Q_OBJECT

private slots:
    void defaultViewerProfileIsValid();
    void libraryProfileRoundTripsWithoutCliProjection();
    void schemaOneProfileMigratesToCommandLine();
    void profileRoundTripsAllFields();
    void profileRejectsMalformedJsonTransactionally();
    void requestsPreserveProfilesAndGauges();
    void schemaSixRequestsMigrateToDefaults();
    void requestsRejectUnknownFieldsAndForgedLifecyclePaths();
    void argumentsMatchPublicBackendCli();
    void canonicalConfigStagesOnlyNewOutputIdentity();
    void malformedCanonicalConfigDoesNotCreateOutput();
    void canonicalSnapshotResolvesAgainstOriginalDirectory();
    void effectiveConfigUpdatesTruthfulHistoryWithoutChangingResourceLimits();
    void restartChecksPackageIntegrityAndNewIdentity();
};

void RunProfileTests::defaultViewerProfileIsValid()
{
    const RunProfile profile;
    QCOMPARE(profile.engine, RunEngine::SolverLibrary);
    QVERIFY(profile.solverLibraryPath.isEmpty());
    QVERIFY(profile.toolchain.configExecutable.isEmpty());
    QCOMPARE(profile.validate(), QString());
    RunProfile restored;
    QString error;
    QVERIFY2(RunProfile::fromJson(profile.toJson(), &restored, &error), qPrintable(error));
    QCOMPARE(restored.toJson(), profile.toJson());
    restored.snapshotIntervalSteps = 0; // Supported backend policy: disable time snapshots.
    QCOMPARE(restored.validate(), QString());
    restored.maximumMemoryBytes = 0;
    QVERIFY(!restored.validate().isEmpty());
}

void RunProfileTests::profileRoundTripsAllFields()
{
    RunProfile profile;
    profile.engine = RunEngine::CommandLine;
    profile.inputMode = RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = QStringLiteral("D:/scenarios/coastal.json");
    profile.solverId = QStringLiteral("coastal-fv");
    profile.solverVersion = QStringLiteral("2.0.0");
    profile.toolchain = {QStringLiteral("C:/tool/config.exe"), QStringLiteral("C:/tool/run.exe"), QString()};
    profile.executionMode = QStringLiteral("developer");
    profile.maxCfl = 0.12345678901234566;
    profile.snapshotIntervalSteps = 19;
    profile.saveVelocities = false;
    profile.saveBathymetry = false;
    profile.checkpointsEnabled = false;
    profile.checkpointIntervalSeconds = 12.25;
    profile.minimumFreeBytes = 8;
    profile.maximumStagingBytes = 1234567891234ULL;
    profile.maximumMemoryBytes = 987654321;
    profile.hardTimeoutSeconds = 58;
    profile.gaugeSampleIntervalSteps = 7;
    RunProfile decoded;
    QString error;
    const auto wire = QJsonDocument::fromJson(QJsonDocument(profile.toJson()).toJson()).object();
    QVERIFY2(RunProfile::fromJson(wire, &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.toJson(), profile.toJson());
    RunRequest request;
    decoded.applyTo(request);
    QCOMPARE(RunProfile::fromRequest(request).toJson(), profile.toJson());
}

void RunProfileTests::libraryProfileRoundTripsWithoutCliProjection()
{
    RunProfile profile;
    profile.solverLibraryPath = QStringLiteral("C:/Solvers/custom-solver.dll");
    profile.solverId = QStringLiteral("custom-solver");
    profile.solverVersion = QStringLiteral("1.2.3");
    RunProfile decoded;
    QString error;
    QVERIFY2(RunProfile::fromJson(profile.toJson(), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.toJson(), profile.toJson());
    QCOMPARE(decoded.engine, RunEngine::SolverLibrary);
    QCOMPARE(decoded.solverLibraryPath, profile.solverLibraryPath);
}

void RunProfileTests::schemaOneProfileMigratesToCommandLine()
{
    RunProfile profile;
    auto old = profile.toJson();
    old.insert(QStringLiteral("schema_version"), 1);
    old.remove(QStringLiteral("execution_engine"));
    old.remove(QStringLiteral("solver_library"));
    RunProfile decoded;
    QString error;
    QVERIFY2(RunProfile::fromJson(old, &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.engine, RunEngine::CommandLine);
    QVERIFY(decoded.solverLibraryPath.isEmpty());
    QCOMPARE(decoded.toJson().value(QStringLiteral("schema_version")).toInt(), 2);
    old.insert(QStringLiteral("solver_library"), QStringLiteral("injected.dll"));
    const auto previous = decoded.toJson();
    QVERIFY(!RunProfile::fromJson(old, &decoded, &error));
    QCOMPARE(decoded.toJson(), previous);
}

void RunProfileTests::profileRejectsMalformedJsonTransactionally()
{
    const RunProfile original;
    QList<QJsonObject> invalid;
    auto changed = original.toJson();
    changed.insert(QStringLiteral("unknown"), true); invalid.append(changed);
    changed = original.toJson(); changed.remove(QStringLiteral("max_cfl")); invalid.append(changed);
    changed = original.toJson(); changed.insert(QStringLiteral("schema_version"), 1.5); invalid.append(changed);
    changed = original.toJson(); changed.insert(QStringLiteral("save_velocities"), 1); invalid.append(changed);
    changed = original.toJson(); changed.insert(QStringLiteral("snapshot_interval_steps"), 1.5); invalid.append(changed);
    changed = original.toJson(); changed.insert(QStringLiteral("maximum_memory_bytes"), -1); invalid.append(changed);
    changed = original.toJson(); changed.insert(QStringLiteral("gauge_sample_interval_steps"), 0); invalid.append(changed);
    changed = original.toJson(); changed.insert(QStringLiteral("max_cfl"), std::numeric_limits<double>::infinity()); invalid.append(changed);
    changed = original.toJson(); changed.insert(QStringLiteral("maximum_staging_bytes"), 9007199254740992.0); invalid.append(changed);
    changed = original.toJson(); changed.insert(QStringLiteral("execution_engine"), QStringLiteral("unrecognized")); invalid.append(changed);
    changed = original.toJson(); changed.insert(QStringLiteral("solver_library"), 42); invalid.append(changed);
    for (const auto& object : invalid) {
        RunProfile decoded = original;
        QString error;
        QVERIFY(!RunProfile::fromJson(object, &decoded, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(decoded.toJson(), original.toJson());
    }
}

void RunProfileTests::requestsPreserveProfilesAndGauges()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    auto request = Request(temporary);
    request.gauges = {{QStringLiteral("gauge-1"), 1.25, -3.5}, {QStringLiteral("gauge-2"), 4.0, 5.0}};
    request.gaugeSampleIntervalSteps = 9;
    request.restartFromPackage = temporary.filePath(QStringLiteral("parent"));
    const auto solverArguments = request.configArguments();
    request.modelId = QStringLiteral("workspace-model-alternative");
    request.modelName = QStringLiteral("Harbor alternative");
    RunRequest decoded;
    QString error;
    QVERIFY2(RunRequest::fromJson(request.toJson(), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.toJson(), request.toJson());
    QCOMPARE(decoded.gauges, request.gauges);
    QCOMPARE(decoded.gaugeSampleIntervalSteps, quint64{9});
    QCOMPARE(decoded.modelId, request.modelId);
    QCOMPARE(decoded.modelName, request.modelName);
    QCOMPARE(decoded.configArguments(), solverArguments);
}

void RunProfileTests::schemaSixRequestsMigrateToDefaults()
{
    QTemporaryDir temporary;
    auto request = Request(temporary);
    auto old = request.toJson();
    old.insert(QStringLiteral("schema_version"), 6);
    for (const auto& key : {"input_mode", "canonical_config", "restart_from_package", "gauges"})
        old.remove(QLatin1String(key));
    auto policy = old.value(QStringLiteral("policy")).toObject();
    policy.remove(QStringLiteral("gauge_sample_interval_steps"));
    old.insert(QStringLiteral("policy"), policy);
    RunRequest decoded;
    QString error;
    QVERIFY2(RunRequest::fromJson(old, &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.inputMode, RunInputMode::LegacyParameters);
    QVERIFY(decoded.gauges.isEmpty());
    QVERIFY(decoded.restartFromPackage.isEmpty());
    QCOMPARE(decoded.gaugeSampleIntervalSteps, quint64{1});
    QCOMPARE(decoded.toJson(), request.toJson());
}

void RunProfileTests::requestsRejectUnknownFieldsAndForgedLifecyclePaths()
{
    QTemporaryDir temporary;
    const auto request = Request(temporary);
    QList<QJsonObject> invalid;
    auto changed = request.toJson(); changed.insert(QStringLiteral("unknown"), 1); invalid.append(changed);
    changed = request.toJson(); changed.insert(QStringLiteral("cancellation_file"), QStringLiteral("C:/elsewhere")); invalid.append(changed);
    changed = request.toJson(); changed.insert(QStringLiteral("gauges"), QStringLiteral("not an array")); invalid.append(changed);
    changed = request.toJson(); changed.insert(QStringLiteral("model"), QJsonObject{{"id", "path/to/model"}, {"name", "Example"}}); invalid.append(changed);
    changed = request.toJson(); changed.insert(QStringLiteral("schema_version"), 6.5); invalid.append(changed);
    for (const auto& object : invalid) {
        RunRequest decoded = request;
        QString error;
        QVERIFY(!RunRequest::fromJson(object, &decoded, &error));
        QCOMPARE(decoded.toJson(), request.toJson());
    }
}

void RunProfileTests::argumentsMatchPublicBackendCli()
{
    QTemporaryDir temporary;
    auto request = Request(temporary);
    request.gauges = {{QStringLiteral("point-1"), 1.25, -3.5}};
    request.gaugeSampleIntervalSteps = 4;
    const auto arguments = request.configArguments();
    QCOMPARE(arguments.first(), QStringLiteral("import-par"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("--gauge")) + 1), QStringLiteral("point-1:1.25:-3.5"));
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("--gauge-sample-interval-steps")) + 1), QStringLiteral("4"));
    QCOMPARE(request.configValidationArguments(), QStringList({QStringLiteral("validate"), QStringLiteral("--config"), request.configPath()}));
    QCOMPARE(request.configDryRunArguments(), QStringList({QStringLiteral("--dry-run"), QStringLiteral("--config"), request.configPath()}));
    request.restartFromPackage = temporary.filePath(QStringLiteral("parent"));
    const auto runner = request.runnerArguments();
    QCOMPARE(runner.first(), QStringLiteral("run"));
    QCOMPARE(runner.at(runner.indexOf(QStringLiteral("--restart-from")) + 1), request.restartFromPackage);
    request.inputMode = RunInputMode::CanonicalConfig;
    QCOMPARE(request.configArguments(), request.configDryRunArguments());
    request.toolchain.backendExecutable.clear();
    QVERIFY(!request.runnerArguments().contains(QStringLiteral("--backend-exe")));
}

void RunProfileTests::canonicalConfigStagesOnlyNewOutputIdentity()
{
    QTemporaryDir temporary;
    auto request = Request(temporary);
    request.inputMode = RunInputMode::CanonicalConfig;
    request.canonicalConfigPath = temporary.filePath(QStringLiteral("source.json"));
    const QJsonObject original{
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("solver"), QJsonObject{{QStringLiteral("id"), QStringLiteral("coastal-fv")}}},
        {QStringLiteral("output"), QJsonObject{
            {QStringLiteral("run_id"), QStringLiteral("old")},
            {QStringLiteral("directory"), QStringLiteral("C:/old")},
            {QStringLiteral("save_velocities"), false}}},
    };
    const auto bytes = QJsonDocument(original).toJson();
    QVERIFY(WriteBytes(request.canonicalConfigPath, bytes));
    QString error;
    QVERIFY2(request.stageCanonicalConfig(&error), qPrintable(error));
    QFile stagedFile(request.configPath());
    QVERIFY(stagedFile.open(QIODevice::ReadOnly));
    const auto staged = QJsonDocument::fromJson(stagedFile.readAll()).object();
    QCOMPARE(staged.value(QStringLiteral("solver")), original.value(QStringLiteral("solver")));
    auto expectedOutput = original.value(QStringLiteral("output")).toObject();
    expectedOutput.insert(QStringLiteral("run_id"), request.runId);
    expectedOutput.insert(QStringLiteral("directory"), request.packageDirectory);
    QCOMPARE(staged.value(QStringLiteral("output")).toObject(), expectedOutput);
    QFile source(request.canonicalConfigPath);
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), bytes);
    QVERIFY(!request.stageCanonicalConfig(&error));
}

void RunProfileTests::malformedCanonicalConfigDoesNotCreateOutput()
{
    QTemporaryDir temporary;
    auto request = Request(temporary);
    request.inputMode = RunInputMode::CanonicalConfig;
    request.canonicalConfigPath = temporary.filePath(QStringLiteral("bad.json"));
    QVERIFY(WriteBytes(request.canonicalConfigPath, "{broken"));
    QString error;
    QVERIFY(!request.stageCanonicalConfig(&error));
    QVERIFY(!QFileInfo::exists(request.configPath()));
    QVERIFY(WriteBytes(request.canonicalConfigPath, "{}"));
    QVERIFY(!request.stageCanonicalConfig(&error));
    QVERIFY(!QFileInfo::exists(request.configPath()));
}

void RunProfileTests::canonicalSnapshotResolvesAgainstOriginalDirectory()
{
    QTemporaryDir temporary;
    auto request = Request(temporary);
    request.inputMode = RunInputMode::CanonicalConfig;
    request.canonicalConfigPath = QDir(request.requestDirectory).filePath(QStringLiteral("source-config.json"));
    const QString originalDirectory = temporary.filePath(QStringLiteral("scenarios"));
    QVERIFY(QDir().mkpath(originalDirectory));
    const QJsonObject original{
        {QStringLiteral("inputs"), QJsonArray{QJsonObject{{QStringLiteral("path"), QStringLiteral("rasters/input.asc")}}}},
        {QStringLiteral("coastal_data"), QJsonObject{{QStringLiteral("topobathymetry"),
            QJsonObject{{QStringLiteral("asset"), QJsonObject{{QStringLiteral("path"), QStringLiteral("rasters/input.asc")}}}}}}},
        {QStringLiteral("output"), QJsonObject{{QStringLiteral("directory"), QStringLiteral("results")}}},
    };
    const QByteArray raw = QJsonDocument(original).toJson();
    QVERIFY(WriteBytes(request.canonicalConfigPath, raw));
    QString error;
    QVERIFY2(request.stageCanonicalConfig(&error, originalDirectory), qPrintable(error));
    QFile file(request.configPath());
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto staged = QJsonDocument::fromJson(file.readAll()).object();
    const QString expected = QDir(originalDirectory).filePath(QStringLiteral("rasters/input.asc"));
    QCOMPARE(staged.value(QStringLiteral("inputs")).toArray().first().toObject().value(QStringLiteral("path")).toString(), expected);
    QCOMPARE(staged.value(QStringLiteral("coastal_data")).toObject().value(QStringLiteral("topobathymetry")).toObject()
        .value(QStringLiteral("asset")).toObject().value(QStringLiteral("path")).toString(), expected);
    QCOMPARE(staged.value(QStringLiteral("output")).toObject().value(QStringLiteral("directory")).toString(), request.packageDirectory);
    QFile source(request.canonicalConfigPath);
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), raw);
}

void RunProfileTests::effectiveConfigUpdatesTruthfulHistoryWithoutChangingResourceLimits()
{
    QTemporaryDir temporary;
    auto request = Request(temporary);
    request.inputMode = RunInputMode::CanonicalConfig;
    request.maximumMemoryBytes = 7654321;
    request.hardTimeoutSeconds = 321;
    QJsonObject effective{
        {QStringLiteral("solver"), QJsonObject{{QStringLiteral("id"), QStringLiteral("coastal-legacy-fv-cpu")},
            {QStringLiteral("version"), QStringLiteral("0.1.0-gated")}}},
        {QStringLiteral("execution_mode"), QStringLiteral("developer")},
        {QStringLiteral("safety"), QJsonObject{{QStringLiteral("max_cfl"), 0.45}}},
        {QStringLiteral("output"), QJsonObject{{QStringLiteral("run_id"), request.runId},
            {QStringLiteral("directory"), request.packageDirectory},
            {QStringLiteral("snapshot_interval_steps"), 0}, {QStringLiteral("save_velocities"), false},
            {QStringLiteral("save_bathymetry"), true}, {QStringLiteral("checkpoints_enabled"), false},
            {QStringLiteral("checkpoint_interval_seconds"), 0.0},
            {QStringLiteral("gauges"), QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("coast")},
                {QStringLiteral("x"), 1.25}, {QStringLiteral("y"), 2.5}}}},
            {QStringLiteral("gauge_sample_interval_steps"), 8}}},
    };
    QString error;
    QVERIFY2(request.applyEffectiveConfiguration(effective, &error), qPrintable(error));
    QCOMPARE(request.solverId, QStringLiteral("coastal-legacy-fv-cpu"));
    QCOMPARE(request.solverVersion, QStringLiteral("0.1.0-gated"));
    QCOMPARE(request.executionMode, QStringLiteral("developer"));
    QCOMPARE(request.maxCfl, 0.45);
    QCOMPARE(request.snapshotIntervalSteps, quint64{0});
    QVERIFY(!request.saveVelocities);
    QVERIFY(!request.checkpointsEnabled);
    QCOMPARE(request.checkpointIntervalSeconds, 0.0);
    QCOMPARE(request.gauges.size(), qsizetype{1});
    QCOMPARE(request.gaugeSampleIntervalSteps, quint64{8});
    QCOMPARE(request.maximumMemoryBytes, quint64{7654321});
    QCOMPARE(request.hardTimeoutSeconds, quint64{321});
    RunRequest decoded;
    QVERIFY2(RunRequest::fromJson(request.toJson(), &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.toJson(), request.toJson());
    const auto previous = request.toJson();
    auto output = effective.value(QStringLiteral("output")).toObject();
    output.insert(QStringLiteral("run_id"), QStringLiteral("another-run"));
    effective.insert(QStringLiteral("output"), output);
    QVERIFY(!request.applyEffectiveConfiguration(effective, &error));
    QCOMPARE(request.toJson(), previous);
}

void RunProfileTests::restartChecksPackageIntegrityAndNewIdentity()
{
    QTemporaryDir temporary;
    auto request = Request(temporary);
    request.restartFromPackage = temporary.filePath(QStringLiteral("parent"));
    QString error;
    QVERIFY(!request.validateRestartParent(&error));
    QVERIFY(WriteParent(request.restartFromPackage));
    QVERIFY2(request.validateRestartParent(&error), qPrintable(error));
    request.runId = QStringLiteral("parent-run");
    QVERIFY(!request.validateRestartParent(&error));
    request.runId = QStringLiteral("new-run");
    QVERIFY(WriteBytes(QDir(request.restartFromPackage).filePath(QStringLiteral("final_checkpoint.txt")), "corrupt\n"));
    QVERIFY(!request.validateRestartParent(&error));
    QVERIFY(WriteParent(request.restartFromPackage, QStringLiteral("not-a-checkpoint")));
    QVERIFY(!request.validateRestartParent(&error));
}

QTEST_GUILESS_MAIN(RunProfileTests)
#include "RunProfileTests.moc"
