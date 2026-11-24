#include "solver/SolverRunJob.h"
#include "model/GaugeSeries.h"
#include "model/LocalDomainPreparation.h"
#include "model/NativeResultIndex.h"
#include "model/ParameterSnapshot.h"
#include "model/PreparedDomain.h"
#include "model/PreparedResultGeometry.h"
#include "model/ResultDataset.h"
#include "model/RunProfile.h"
#include "model/ScenarioDocument.h"
#include "model/SolverInputSnapshot.h"
#include "model/SolverRunStore.h"
#include "model/TerminalResultIndex.h"
#include "model/TerminalRunManifest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLibrary>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

#ifndef NSKTSH_TEST_SOLVER_V2
#error NSKTSH_TEST_SOLVER_V2 must name the independently compiled v2 example DLL
#endif
#ifndef NSKTSH_TEST_SOLVER_VALID
#error NSKTSH_TEST_SOLVER_VALID must name the unchanged v1 example DLL
#endif

namespace {
const QByteArray Terrain("ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-10 -10\n-10 -10\n");
const QByteArray NativeTerrain("ncols 4\nnrows 4\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n"
    "-10 -10 -10 -10\n-10 -10 -10 -10\n-10 -10 -10 -10\n-10 -10 -10 -10\n");

bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QJsonObject Object(const QString& path)
{ return QJsonDocument::fromJson(Read(path)).object(); }

SolverRunOptions Options(const QTemporaryDir& root, const QString& id)
{
    SolverRunOptions options;
    options.isolatedProcess = false; // Direct callback contract fixture; process isolation has its own suite.
    options.applicationDataDirectory = root.path();
    options.runId = id;
    options.packageDirectory = root.filePath("runs/" + id);
    options.parameterSnapshot = DefaultParameterSnapshot();
    options.parameterSnapshot.insert("timesteps", 5);
    options.parameterSnapshot.insert("delta_t", 0.25);
    options.bathymetryPath = root.filePath("terrain.asc");
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2);
    options.requiredSolverId = QStringLiteral("sdk-example-v2");
    options.requiredSolverVersion = QStringLiteral("1.0.0");
    options.snapshotIntervalOverride = 2;
    RunProfile profile;
    profile.engine = RunEngine::SolverLibrary;
    profile.solverId = options.requiredSolverId;
    profile.solverVersion = options.requiredSolverVersion;
    profile.solverLibraryPath = options.libraryPath;
    profile.snapshotIntervalSteps = 2;
    profile.gaugeSampleIntervalSteps = 2;
    options.requestedProfileJson = profile.toJson();
    return options;
}

QJsonObject Canonical(const QString& path, const QByteArray& bytes, quint64 snapshotInterval = 2,
                      const QList<GaugeDefinition>& points = {}, quint64 gaugeInterval = 2,
                      bool velocities = false, const QString& fault = {},
                      bool dynamic = false, double dx = 1, double dy = 1)
{
    auto config = ScenarioDocument::newCoastalConfiguration();
    const QJsonObject asset{{"role", "topobathymetry"}, {"path", path}, {"sha256", Hash(bytes)}};
    config.insert("inputs", QJsonArray{asset});
    auto solver = config.value("solver").toObject();
    solver.insert("id", "sdk-example-v2"); solver.insert("version", "1.0.0");
    QJsonObject settings;
    if (!fault.isEmpty()) settings.insert("sdk_fault", fault);
    if (dynamic) settings.insert("adaptation", "dynamic");
    if (!settings.isEmpty()) solver.insert("options", settings);
    config.insert("solver", solver);
    config.insert("time", QJsonObject{{"step_seconds", 0.25}, {"steps", 5}, {"horizon_seconds", 1.25}});
    auto grid = config.value("grid").toObject();
    grid.insert("rows", 2); grid.insert("columns", 2);
    grid.insert("x", QJsonObject{{"spacing_model", "constant"}, {"step", dx}});
    grid.insert("y", QJsonObject{{"spacing_model", "constant"}, {"step", dy}});
    grid.insert("registration", QJsonObject{{"model", "axis_aligned_cell_center_v1"},
        {"first_cell_center_x", dx / 2}, {"first_cell_center_y", dy / 2}});
    config.insert("grid", grid);
    auto coastal = config.value("coastal_data").toObject();
    auto raster = coastal.value("topobathymetry").toObject(); raster.insert("asset", asset);
    coastal.insert("topobathymetry", raster); config.insert("coastal_data", coastal);
    auto output = config.value("output").toObject();
    output.insert("snapshot_interval_steps", static_cast<qint64>(snapshotInterval));
    output.insert("save_velocities", velocities); output.insert("save_bathymetry", false);
    output.insert("checkpoints_enabled", false);
    output.insert("gauges", GaugeDefinitions::toJson(points));
    output.insert("gauge_sample_interval_steps", static_cast<qint64>(gaugeInterval));
    config.insert("output", output);
    return config;
}

bool CanonicalOptions(SolverRunOptions& options, const QTemporaryDir& root,
                      const QJsonObject& config)
{
    options.canonicalConfigPath = root.filePath("scenario.json");
    options.bathymetryPath.clear();
    options.snapshotIntervalOverride.reset();
    auto profile = options.requestedProfileJson;
    profile.insert("input_mode", "canonical_config");
    profile.insert("canonical_config", options.canonicalConfigPath);
    options.requestedProfileJson = profile;
    return Write(options.canonicalConfigPath, QJsonDocument(config).toJson());
}

QString JobDirectory(const SolverRunOptions& options)
{ return QDir(options.applicationDataDirectory).filePath("solver-jobs/" + options.runId); }

bool NoResultStaging(const QTemporaryDir& root)
{
    return QDir(root.filePath("runs")).entryList({".solver-run-*"},
        QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty();
}

bool PermittedEvidencePath(const QString& path, bool writable)
{
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) return false;
    const QString absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    QString drivePath = absolute;
    if (drivePath.startsWith(QStringLiteral("//?/"))) drivePath.remove(0, 4);
    if (writable && drivePath.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive)) return false;
    for (const auto& part : absolute.split('/')) {
        const QString lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower.startsWith(QStringLiteral(".env")) ||
            lower.endsWith(QStringLiteral(".pem")) || lower.endsWith(QStringLiteral(".key")) ||
            lower.endsWith(QStringLiteral(".pfx")) || lower.endsWith(QStringLiteral(".p12"))) return false;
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

bool CopyEvidenceTree(const QString& source, const QString& destination)
{
    if (!PermittedEvidencePath(source, false) || !PermittedEvidencePath(destination, true)) return false;
    const QFileInfo origin(source), target(destination);
    if (!origin.isDir() || target.exists() || !target.absoluteDir().exists() || !QDir().mkdir(destination)) return false;
    for (const auto& entry : QDir(source).entryInfoList(
            QDir::Files | QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) {
        const QString output = QDir(destination).filePath(entry.fileName());
        if (!PermittedEvidencePath(entry.absoluteFilePath(), false) || !PermittedEvidencePath(output, true)) return false;
        if (entry.isDir()) {
            if (!CopyEvidenceTree(entry.absoluteFilePath(), output)) return false;
        } else if (!entry.isFile() || entry.size() < 0 || !QFile::copy(entry.absoluteFilePath(), output)) return false;
    }
    return true;
}

struct NativeFixture {
    QString sourceDirectory;
    QString configPath;
    QJsonObject config;
    qsizetype initialTriangleCount = 0;
    bool create(const QTemporaryDir& root, QString* error, const QString& fault = {}, bool velocities = false)
    {
        sourceDirectory = root.filePath("original-inputs");
        if (!QDir().mkpath(sourceDirectory)) return false;
        const QString source = QDir(sourceDirectory).filePath("source.asc");
        if (!Write(source, NativeTerrain)) return false;
        LocalDomainPreparationOptions preparation;
        preparation.inputPath = source;
        preparation.outputDirectory = QDir(sourceDirectory).filePath("prepared");
        preparation.horizontalCrs = QStringLiteral("LOCAL_METRES"); preparation.verticalDatum = QStringLiteral("MSL");
        preparation.mesh = true;
        preparation.definition = QJsonObject{{"schema_version", 1}, {"levels", QJsonArray{}},
            {"adaptation", QJsonObject{{"enabled", false}}}};
        QString domainPath;
        if (!LocalDomainPreparation::prepare(preparation, &domainPath, error)) return false;
        const auto domain = PreparedDomain::load(domainPath, error);
        if (!domain) return false;
        initialTriangleCount = domain->meshTriangles.size();
        RunupScenarioOptions run;
        run.solverId = QStringLiteral("prepared-mesh-dg-cpu"); run.steps = 5; run.stepSeconds = 0.25;
        run.maxCfl = 0.1;
        run.applicationOwnedOutput = true;
        const auto created = domain->buildRunupConfiguration(run, error);
        if (!created) return false;
        config = *created;
        auto solver = config.value("solver").toObject(); solver.insert("id", "sdk-example-v2"); solver.insert("version", "1.0.0");
        auto solverOptions = solver.value("options").toObject();
        if (!fault.isEmpty()) solverOptions.insert("sdk_fault", fault);
        solver.insert("options", solverOptions); config.insert("solver", solver);
        auto output = config.value("output").toObject();
        output.insert("snapshot_interval_steps", 2); output.insert("save_velocities", velocities);
        output.insert("save_bathymetry", false); output.insert("checkpoints_enabled", false);
        output.insert("gauges", GaugeDefinitions::toJson({{QStringLiteral("native-point"), 0.15, 0.2}}));
        output.insert("gauge_sample_interval_steps", 2);
        config.insert("output", output);
        configPath = QDir(sourceDirectory).filePath("scenario.json");
        return Write(configPath, QJsonDocument(config).toJson());
    }
    void apply(SolverRunOptions& options) const
    {
        options.canonicalConfigPath = configPath; options.bathymetryPath.clear(); options.snapshotIntervalOverride.reset();
        auto profile = options.requestedProfileJson;
        profile.insert("input_mode", "canonical_config"); profile.insert("canonical_config", configPath);
        options.requestedProfileJson = profile;
    }
    bool removeSources(const QTemporaryDir& root) const
    {
        const QString resolved = QFileInfo(sourceDirectory).canonicalFilePath();
        const QString allowed = QFileInfo(root.path()).canonicalFilePath();
        return !resolved.isEmpty() && !allowed.isEmpty() && resolved.startsWith(allowed + '/') &&
            QFileInfo(resolved).fileName() == QStringLiteral("original-inputs") && QDir(resolved).removeRecursively();
    }
};
} // namespace

class SolverRunJobV2Tests final : public QObject
{
    Q_OBJECT
private slots:
    void finalOnlyRasterKeepsIndependentGaugeCadence();
    void canonicalRequestsOwnPointsCadenceAndVelocityOutput();
    void nativeEpochsRawFieldsAndPointValuesSurviveSourceRemovalAndRepeat();
    void nonSquareRootSupportsNativeEpochProjection();
    void nativeBasisIsNegotiatedAndUnadvertisedOutputIsRejected();
    void v1CannotSilentlyDropRequiredPorts_data();
    void v1CannotSilentlyDropRequiredPorts();
    void protocolFailuresNeverPublish_data();
    void protocolFailuresNeverPublish();
    void cancellationKeepsTypedInputHistoryWithoutPublishing();
    void preparationCancellationHasAnOutcome_data();
    void preparationCancellationHasAnOutcome();
    void earlyTimeToleranceDoesNotScaleWithTheHorizon_data();
    void earlyTimeToleranceDoesNotScaleWithTheHorizon();
};

void SolverRunJobV2Tests::finalOnlyRasterKeepsIndependentGaugeCadence()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("v2-final-only"));
    options.snapshotIntervalOverride = 0;
    options.gauges = {{QStringLiteral("off-centre"), 0.15, 0.2}};
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(results.timesteps(), QList<int>{5});
    QCOMPARE(results.datasetCount(), 1);
    GaugeSeries gauges;
    QVERIFY2(gauges.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(gauges.gaugeIds(), QStringList{QStringLiteral("off-centre")});
    QCOMPARE(gauges.completedSteps(), QList<quint64>({0, 2, 4, 5}));
    QCOMPARE(gauges.timeSeconds(), QList<double>({0, 0.5, 1, 1.25}));
    const auto values = gauges.etaValues(QStringLiteral("off-centre"));
    QCOMPARE(values.size(), 4);
    for (qsizetype index = 0; index < values.size(); ++index)
        QVERIFY(std::abs(values[index] - (100.55 + static_cast<double>(gauges.completedSteps()[index]))) < 1e-10);
    const auto raster = results.frame(5);
    QVERIFY(raster);
    QVERIFY(std::none_of(raster->values.cbegin(), raster->values.cend(),
        [&](double value) { return std::abs(value - values.back()) < 1e-8; }));
    const auto saved = SolverInputSnapshot::load(QDir(JobDirectory(options)).filePath("prepared-input"), &error);
    QVERIFY2(saved && saved->abiV2(), qPrintable(error));
    QCOMPARE(saved->abiV2()->gauges.point_count, uint64_t{1});
    QCOMPARE(saved->abiV2()->gauges.sample_interval_steps, uint64_t{2});
    QCOMPARE(saved->abiV2()->base.snapshot_interval_steps, uint64_t{0});
    const auto binding = Object(QDir(JobDirectory(options)).filePath("execution-binding.json"));
    QCOMPARE(binding.value("abi_version").toInt(), 2);
    QVERIFY2(SolverRunStore::verifyResult(JobDirectory(options), &error), qPrintable(error));
    const QString csv = root.filePath("gauges.csv");
    QVERIFY2(gauges.exportCsv(csv, gauges.gaugeIds(), &error), qPrintable(error));
    QVERIFY(Read(csv).contains("off-centre"));
}

void SolverRunJobV2Tests::canonicalRequestsOwnPointsCadenceAndVelocityOutput()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("v2-canonical-authority"));
    options.gauges = {{QStringLiteral("ignored-project-point"), 999, 999}};
    auto profile = options.requestedProfileJson; profile.insert("gauge_sample_interval_steps", 1); options.requestedProfileJson = profile;
    const QList<GaugeDefinition> requested{{QStringLiteral("canonical-point"), 1.25, 0.25}};
    auto config = Canonical(root.filePath("terrain.asc"), Terrain, 2, requested, 3, true);
    auto output = config.value("output").toObject(); output.insert("save_bathymetry", true); config.insert("output", output);
    QVERIFY(CanonicalOptions(options, root, config));
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    QString error;
    GaugeSeries gauges;
    QVERIFY2(gauges.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(gauges.gaugeIds(), QStringList{QStringLiteral("canonical-point")});
    QCOMPARE(gauges.completedSteps(), QList<quint64>({0, 3, 5}));
    const auto manifest = TerminalRunManifest::load(options.packageDirectory, options.runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    const auto index = TerminalResultIndex::load(manifest);
    QVERIFY2(index.isValid(), qPrintable(index.error()));
    int eta = 0, u = 0, v = 0, bed = 0;
    QString bedId;
    for (const auto& dataset : index.datasets()) {
        if (dataset.datasetType == QStringLiteral("water_surface_elevation")) ++eta;
        if (dataset.datasetType == QStringLiteral("velocity_u")) ++u;
        if (dataset.datasetType == QStringLiteral("velocity_v")) ++v;
        if (dataset.datasetType == QStringLiteral("bathymetry_depth")) { ++bed; bedId = dataset.id; }
    }
    QCOMPARE(eta, 4); QCOMPARE(u, 4); QCOMPARE(v, 4); QCOMPARE(bed, 1);
    ResultDataset results;
    QVERIFY2(results.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    const auto bathymetry = results.frame(bedId);
    QVERIFY(bathymetry); QCOMPARE(bathymetry->values, std::vector<double>(4, 10));
    const auto saved = SolverInputSnapshot::load(QDir(JobDirectory(options)).filePath("prepared-input"), &error);
    QVERIFY2(saved && saved->abiV2(), qPrintable(error));
    QCOMPARE(saved->abiV2()->gauges.sample_interval_steps, uint64_t{3});
    QCOMPARE(QByteArray(saved->abiV2()->gauges.points[0].id.data,
        static_cast<qsizetype>(saved->abiV2()->gauges.points[0].id.size)), QByteArray("canonical-point"));
    QVERIFY(saved->abiV2()->raster_quantity_mask & NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X));
    QVERIFY(saved->abiV2()->raster_quantity_mask & NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y));
}

void SolverRunJobV2Tests::nativeEpochsRawFieldsAndPointValuesSurviveSourceRemovalAndRepeat()
{
    QTemporaryDir root;
    QString error;
    NativeFixture fixture;
    QVERIFY2(fixture.create(root, &error), qPrintable(error));
    QCOMPARE(fixture.initialTriangleCount, qsizetype{32});
    auto options = Options(root, QStringLiteral("v2-native-first")); fixture.apply(options);
    const QString selected = root.filePath("selected-provider.dll");
    QVERIFY(QFile::copy(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2), selected)); options.libraryPath = selected;
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    QVERIFY(fixture.removeSources(root));
    QVERIFY(QFile::remove(selected));

    ResultDataset results;
    QVERIFY2(results.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(results.timesteps(), QList<int>({0, 2, 4, 5}));
    const auto timeline = results.preparedGeometryTimeline();
    QVERIFY(timeline); QCOMPARE(timeline->epochs().size(), qsizetype{2});
    QCOMPARE(timeline->epochs()[0].firstStep, quint64{0}); QCOMPARE(timeline->epochs()[1].firstStep, quint64{2});
    QCOMPARE(timeline->atStep(1)->triangleCount(), fixture.initialTriangleCount);
    QCOMPARE(timeline->atStep(2)->triangleCount(), fixture.initialTriangleCount * 4);
    const auto manifest = TerminalRunManifest::load(options.packageDirectory, options.runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    std::shared_ptr<const NativeResultIndex> native;
    QVERIFY2(NativeResultIndex::load(manifest, native, &error), qPrintable(error));
    QVERIFY(native); QCOMPARE(native->epochs().size(), qsizetype{2});
    qsizetype finalEta = -1;
    for (qsizetype index = 0; index < native->fields().size(); ++index)
        if (native->fields()[index].step == 5 && native->fields()[index].quantity == NSKTSH_SOLVER_QUANTITY_ETA) finalEta = index;
    QVERIFY(finalEta >= 0);
    const auto& field = native->fields()[finalEta];
    QCOMPARE(field.epochId, quint64{1});
    QCOMPARE(field.elementCount, static_cast<quint64>(fixture.initialTriangleCount) * 4);
    QCOMPARE(field.basis, quint32{NSKTSH_SOLVER_BASIS_TRIANGLE_P1}); QCOMPARE(field.dofsPerElement, quint64{3});
    std::vector<double> raw;
    QVERIFY2(native->readField(finalEta, raw, &error), qPrintable(error));
    QCOMPARE(raw.size(), static_cast<std::size_t>(fixture.initialTriangleCount) * 4 * 3);
    QVERIFY(std::abs(raw.front() - 5.0) < 1e-10); // Plugin scratch was overwritten after callback.
    std::vector<double> projected;
    QVERIFY2(native->projectField(finalEta, projected, &error), qPrintable(error));
    const auto frame = results.frame(5); QVERIFY(frame); QCOMPARE(projected.size(), frame->values.size());
    for (std::size_t cell = 0; cell < projected.size(); ++cell)
        QVERIFY(std::abs(projected[cell] - frame->values[cell]) < 1e-10);
    GaugeSeries gauges;
    QVERIFY2(gauges.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(gauges.completedSteps(), QList<quint64>({0, 2, 4, 5}));
    const auto samples = gauges.etaValues(QStringLiteral("native-point"));
    QCOMPARE(samples.size(), qsizetype{4});
    for (qsizetype index = 0; index < samples.size(); ++index)
        QVERIFY(std::abs(samples[index] - (0.55 + static_cast<double>(gauges.completedSteps()[index]))) < 1e-10);
    QVERIFY(std::none_of(frame->values.cbegin(), frame->values.cend(),
        [&](double value) { return std::abs(value - samples.back()) < 1e-8; }));
    QVERIFY2(SolverRunStore::verifyResult(JobDirectory(options), &error), qPrintable(error));
    ProjectStorageDocument restored;
    QVERIFY2(SolverRunStore::restoreInputs(JobDirectory(options), restored, &error), qPrintable(error));
    QVERIFY(QFileInfo::exists(restored.document.runProfile().canonicalConfigPath));
    QVERIFY(QFile::copy(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2), selected));
    auto repeated = Options(root, QStringLiteral("v2-native-repeat"));
    repeated.libraryPath = selected; repeated.canonicalConfigPath = restored.document.runProfile().canonicalConfigPath;
    repeated.bathymetryPath.clear(); repeated.snapshotIntervalOverride.reset();
    repeated.parameterSnapshot = restored.document.parameterSnapshot();
    repeated.gauges = restored.document.gauges(); repeated.requestedProfileJson = restored.document.runProfile().toJson();
    repeated.repeatedFrom = QStringLiteral("dll:") + options.runId;
    SolverRunJob repeat(repeated);
    repeat.start(); QTRY_VERIFY_WITH_TIMEOUT(repeat.isFinished(), 20000); repeat.wait();
    QVERIFY2(repeat.succeeded(), qPrintable(repeat.errorString()));
    const auto record = SolverRunStore::readSummary(JobDirectory(repeated));
    QVERIFY2(record.valid, qPrintable(record.error)); QCOMPARE(record.status, QStringLiteral("completed"));
    QCOMPARE(record.request.value("repeated_from").toString(), QStringLiteral("dll:") + options.runId);
    ResultDataset repeatedResults;
    QVERIFY2(repeatedResults.loadRunPackage(repeated.packageDirectory, repeated.runId, &error), qPrintable(error));
    QCOMPARE(repeatedResults.frame(5)->values, frame->values);
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_SOLVER_V2_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QVERIFY2(PermittedEvidencePath(evidence, true) && QFileInfo(evidence).isDir(),
            "The optional evidence root must be an existing absolute regular directory.");
        const QString historyRoot = QDir(evidence).filePath(QStringLiteral("host-history"));
        QVERIFY(!QFileInfo::exists(historyRoot));
        QVERIFY(QDir().mkdir(historyRoot));
        const QString jobs = QDir(historyRoot).filePath(QStringLiteral("solver-jobs"));
        const QString runs = QDir(historyRoot).filePath(QStringLiteral("runs"));
        QVERIFY(QDir().mkdir(jobs)); QVERIFY(QDir().mkdir(runs));
        // Copy the original completed run only after the source-removal,
        // independent read and repeat assertions. Its execution paths and
        // immutable journal/package bytes remain unchanged.
        QVERIFY(CopyEvidenceTree(JobDirectory(options), QDir(jobs).filePath(options.runId)));
        QVERIFY(CopyEvidenceTree(options.packageDirectory, QDir(runs).filePath(options.runId)));
    }
}

void SolverRunJobV2Tests::nonSquareRootSupportsNativeEpochProjection()
{
    QTemporaryDir root;
    const QByteArray matrix("-10 -10\n-10 -10\n");
    const QString source = root.filePath("terrain.z");
    QVERIFY(Write(source, matrix));
    auto options = Options(root, QStringLiteral("v2-native-nonsquare"));
    QVERIFY(CanonicalOptions(options, root, Canonical(source, matrix, 2,
        {{QStringLiteral("physical-point"), 0.3, 0.5}}, 2, false, {}, true, 3, 4)));
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    const auto geometry = results.preparedGeometry();
    QVERIFY(geometry); QCOMPARE(geometry->spacingX(), 3.0); QCOMPARE(geometry->spacingY(), 4.0);
    QCOMPARE(geometry->scenePoint(6, 8), QPointF(2, 0));
    const auto timeline = results.preparedGeometryTimeline();
    QVERIFY(timeline); QCOMPARE(timeline->epochs().size(), qsizetype{2});
    QCOMPARE(timeline->atStep(0)->triangleCount(), qsizetype{2});
    QCOMPARE(timeline->atStep(5)->triangleCount(), qsizetype{8});
    GaugeSeries gauges;
    QVERIFY2(gauges.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(gauges.completedSteps(), QList<quint64>({0, 2, 4, 5}));
    QVERIFY(std::abs(gauges.etaValues(QStringLiteral("physical-point")).front() - 101.3) < 1e-10);
}

void SolverRunJobV2Tests::nativeBasisIsNegotiatedAndUnadvertisedOutputIsRejected()
{
    QLibrary fixture(QString::fromUtf8(NSKTSH_TEST_SOLVER_V2));
    QVERIFY2(fixture.load(), qPrintable(fixture.errorString()));
    using SelectVariant = void (NSKTSH_SOLVER_CALL *)(uint32_t);
    const auto symbol = fixture.resolve("nsktsh_solver_fixture_v2_variant");
    QVERIFY(symbol);
    SelectVariant select = nullptr;
    static_assert(sizeof(select) == sizeof(symbol));
    std::memcpy(&select, &symbol, sizeof(select));
    struct Reset { SelectVariant select; ~Reset() { select(0); } } reset{select};
    select(15); // Valid descriptor supporting only the P1 native basis.

    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("v2-negotiated-basis"));
    QVERIFY(CanonicalOptions(options, root, Canonical(root.filePath("terrain.asc"), Terrain, 2, {}, 2, false, {}, true)));
    SolverRunJob accepted(options);
    accepted.start(); QTRY_VERIFY_WITH_TIMEOUT(accepted.isFinished(), 20000); accepted.wait();
    QVERIFY2(accepted.succeeded(), qPrintable(accepted.errorString()));
    QString error;
    const auto request = SolverInputSnapshot::load(QDir(JobDirectory(options)).filePath("prepared-request"), &error);
    const auto effective = SolverInputSnapshot::load(QDir(JobDirectory(options)).filePath("prepared-input"), &error);
    QVERIFY2(request && effective && request->abiV2() && effective->abiV2(), qPrintable(error));
    QCOMPARE(request->abiV2()->native_output.basis_mask, uint64_t{7});
    QCOMPARE(effective->abiV2()->native_output.basis_mask,
        uint64_t{NSKTSH_SOLVER_BASIS_BIT(NSKTSH_SOLVER_BASIS_TRIANGLE_P1)});

    auto bad = Options(root, QStringLiteral("v2-unadvertised-basis"));
    const QString badConfig = root.filePath("bad-scenario.json");
    const auto config = Canonical(root.filePath("terrain.asc"), Terrain, 2, {}, 2, false,
        QStringLiteral("unadvertised_basis"), true);
    QVERIFY(Write(badConfig, QJsonDocument(config).toJson()));
    bad.canonicalConfigPath = badConfig; bad.bathymetryPath.clear(); bad.snapshotIntervalOverride.reset();
    SolverRunJob rejected(bad);
    rejected.start(); QTRY_VERIFY_WITH_TIMEOUT(rejected.isFinished(), 20000); rejected.wait();
    QVERIFY(!rejected.succeeded()); QVERIFY(!rejected.cancelled());
    QVERIFY(!QFileInfo::exists(bad.packageDirectory)); QVERIFY(NoResultStaging(root));
    const auto history = SolverRunStore::readSummary(JobDirectory(bad));
    QVERIFY2(history.valid, qPrintable(history.error)); QCOMPARE(history.status, QStringLiteral("failed"));
}

void SolverRunJobV2Tests::v1CannotSilentlyDropRequiredPorts_data()
{
    QTest::addColumn<QString>("request");
    for (const auto* request : {"project-gauges", "canonical-gauges", "canonical-velocity", "native-mesh", "dynamic-geometry"})
        QTest::newRow(request) << QString::fromLatin1(request);
}

void SolverRunJobV2Tests::v1CannotSilentlyDropRequiredPorts()
{
    QFETCH(QString, request);
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("v1-no-silent-loss"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID); options.requiredSolverId = QStringLiteral("sdk-example");
    if (request == QStringLiteral("project-gauges")) options.gauges = {{QStringLiteral("requested"), 0.15, 0.2}};
    else if (request == QStringLiteral("native-mesh")) {
        NativeFixture fixture; QString error;
        QVERIFY2(fixture.create(root, &error), qPrintable(error)); fixture.apply(options);
    } else {
        QVERIFY(CanonicalOptions(options, root, Canonical(root.filePath("terrain.asc"), Terrain, 2,
            request == QStringLiteral("canonical-gauges") ? QList<GaugeDefinition>{{QStringLiteral("requested"), 0.15, 0.2}} : QList<GaugeDefinition>{},
            2, request == QStringLiteral("canonical-velocity"), {}, request == QStringLiteral("dynamic-geometry"))));
    }
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY2(job.errorString().contains(QStringLiteral("ABI v1 only")), qPrintable(job.errorString()));
    QVERIFY(!QFileInfo::exists(options.packageDirectory)); QVERIFY(NoResultStaging(root));
    const auto record = SolverRunStore::readSummary(JobDirectory(options));
    QVERIFY2(record.valid, qPrintable(record.error)); QCOMPARE(record.status, QStringLiteral("failed"));
    QVERIFY(QFileInfo::exists(QDir(JobDirectory(options)).filePath("prepared-request/manifest.json")));
    QVERIFY(!QFileInfo::exists(QDir(JobDirectory(options)).filePath("prepared-input/manifest.json")));
}

void SolverRunJobV2Tests::protocolFailuresNeverPublish_data()
{
    QTest::addColumn<QString>("fault");
    QTest::addColumn<bool>("native");
    for (const auto* fault : {"missing_gauge", "duplicate_gauge", "off_cadence_gauge", "wrong_gauge_count",
            "nonfinite_gauge", "wrong_gauge_time", "incomplete_raster", "missing_initial_raster", "extra_raster",
            "nonfinite_frame", "missing_final", "missing_quantity", "duplicate_gauge,ignore_callback_rejection"})
        QTest::newRow(fault) << QString::fromLatin1(fault) << false;
    for (const auto* fault : {"missing_native", "wrong_epoch", "wrong_basis", "wrong_native_count", "native_nan",
            "duplicate_native", "wrong_connectivity", "wrong_boundary_tag", "duplicate_epoch", "late_epoch",
            "missing_final", "missing_quantity", "wrong_epoch,ignore_callback_rejection"})
        QTest::newRow((QStringLiteral("native-") + QLatin1String(fault)).toLatin1().constData()) << QString::fromLatin1(fault) << true;
}

void SolverRunJobV2Tests::protocolFailuresNeverPublish()
{
    QFETCH(QString, fault); QFETCH(bool, native);
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("v2-protocol-failure"));
    if (native) {
        NativeFixture fixture; QString error;
        QVERIFY2(fixture.create(root, &error, fault, fault == QStringLiteral("missing_quantity")), qPrintable(error));
        fixture.apply(options);
    } else {
        QVERIFY(CanonicalOptions(options, root, Canonical(root.filePath("terrain.asc"), Terrain, 2,
            {{QStringLiteral("requested"), 0.15, 0.2}}, 2, fault == QStringLiteral("missing_quantity"), fault)));
    }
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY2(!job.succeeded(), qPrintable(fault));
    QVERIFY2(!job.cancelled(), qPrintable(job.errorString()));
    QVERIFY2(!job.errorString().isEmpty(), qPrintable(fault));
    QVERIFY(!QFileInfo::exists(options.packageDirectory)); QVERIFY(NoResultStaging(root));
    const auto history = SolverRunStore::readSummary(JobDirectory(options));
    QVERIFY2(history.valid, qPrintable(history.error)); QCOMPARE(history.status, QStringLiteral("failed"));
    QVERIFY(history.preparedAvailable);
}

void SolverRunJobV2Tests::cancellationKeepsTypedInputHistoryWithoutPublishing()
{
    QTemporaryDir root;
    NativeFixture fixture;
    QString error;
    QVERIFY2(fixture.create(root, &error), qPrintable(error));
    auto options = Options(root, QStringLiteral("v2-native-cancel")); fixture.apply(options);
    SolverRunJob job(options);
    std::atomic_bool requested{false};
    connect(&job, &SolverRunJob::runProgress, &job, [&](quint64 step, quint64, double) {
        if (step >= 2) { requested.store(true); job.cancel(); }
    }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY(requested.load()); QVERIFY(!job.succeeded()); QVERIFY2(job.cancelled(), qPrintable(job.errorString()));
    QVERIFY(!QFileInfo::exists(options.packageDirectory)); QVERIFY(NoResultStaging(root));
    const auto record = SolverRunStore::readSummary(JobDirectory(options));
    QVERIFY2(record.valid, qPrintable(record.error)); QCOMPARE(record.status, QStringLiteral("cancelled"));
    const auto saved = SolverInputSnapshot::load(QDir(JobDirectory(options)).filePath("prepared-input"), &error);
    QVERIFY2(saved && saved->abiV2(), qPrintable(error));
    QVERIFY(saved->abiV2()->native_output.quantity_mask != 0); QCOMPARE(saved->abiV2()->gauges.point_count, uint64_t{1});
    ProjectStorageDocument restored;
    QVERIFY2(SolverRunStore::restoreInputs(JobDirectory(options), restored, &error), qPrintable(error));
    QVERIFY(QFileInfo::exists(restored.document.runProfile().canonicalConfigPath));
}

void SolverRunJobV2Tests::preparationCancellationHasAnOutcome_data()
{
    QTest::addColumn<QString>("phase");
    QTest::addColumn<bool>("preparedAvailable");
    QTest::newRow("before-descriptor-query") << QStringLiteral("Prepared numerical request saved") << false;
    QTest::newRow("before-result-staging") << QStringLiteral("Preparing result package for solver output") << true;
}

void SolverRunJobV2Tests::preparationCancellationHasAnOutcome()
{
    QFETCH(QString, phase); QFETCH(bool, preparedAvailable);
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    const auto options = Options(root, QStringLiteral("v2-preparation-cancel"));
    SolverRunJob job(options);
    std::atomic_bool requested{false};
    std::atomic_int progress{0};
    connect(&job, &SolverRunJob::runLog, &job, [&](const QString& message) {
        if (message.startsWith(phase)) { requested.store(true); job.cancel(); }
    }, Qt::DirectConnection);
    connect(&job, &SolverRunJob::runProgress, &job,
        [&](quint64, quint64, double) { ++progress; }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QVERIFY(requested.load()); QCOMPARE(progress.load(), 0);
    QVERIFY(!job.succeeded()); QVERIFY2(job.cancelled(), qPrintable(job.errorString()));
    QVERIFY(!QFileInfo::exists(options.packageDirectory)); QVERIFY(NoResultStaging(root));
    const auto record = SolverRunStore::readSummary(JobDirectory(options));
    QVERIFY2(record.valid, qPrintable(record.error)); QCOMPARE(record.status, QStringLiteral("cancelled"));
    QCOMPARE(record.preparedAvailable, preparedAvailable);
    QVERIFY(QFileInfo::exists(QDir(JobDirectory(options)).filePath("prepared-request/manifest.json")));
}

void SolverRunJobV2Tests::earlyTimeToleranceDoesNotScaleWithTheHorizon_data()
{
    QTest::addColumn<QString>("fault");
    QTest::addColumn<bool>("success");
    QTest::newRow("valid-large-time-scale") << QString() << true;
    QTest::newRow("wrong-initial-raster-time") << QStringLiteral("wrong_initial_raster_time") << false;
    QTest::newRow("wrong-initial-progress-time") << QStringLiteral("wrong_initial_progress_time") << false;
}

void SolverRunJobV2Tests::earlyTimeToleranceDoesNotScaleWithTheHorizon()
{
    QFETCH(QString, fault); QFETCH(bool, success);
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("v2-early-time-scale"));
    auto config = Canonical(root.filePath("terrain.asc"), Terrain, 1, {}, 2, false, fault);
    // Two calls exercise the numerical contract without a long calculation.
    // A duration-scaled epsilon would wrongly admit 0.25 at the initial step.
    config.insert("time", QJsonObject{{"step_seconds", 1e100}, {"steps", 2}, {"horizon_seconds", 2e100}});
    QVERIFY(CanonicalOptions(options, root, config));
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000); job.wait();
    QCOMPARE(job.succeeded(), success);
    QVERIFY(!job.cancelled());
    const auto history = SolverRunStore::readSummary(JobDirectory(options));
    QVERIFY2(history.valid, qPrintable(history.error));
    QCOMPARE(history.status, success ? QStringLiteral("completed") : QStringLiteral("failed"));
    if (success) {
        ResultDataset results;
        QString error;
        QVERIFY2(results.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
        QCOMPARE(results.timesteps(), QList<int>({0, 1, 2}));
        for (const auto& id : results.datasetIds()) {
            const auto metadata = results.datasetMetadata(id);
            QVERIFY(metadata);
            QVERIFY(std::isfinite(metadata->timeSeconds));
            QCOMPARE(metadata->timeSeconds, static_cast<double>(metadata->timestep) * 1e100);
        }
    } else {
        QVERIFY2(job.errorString().contains(QStringLiteral("time")) || job.errorString().contains(QStringLiteral("progress")),
            qPrintable(job.errorString()));
        QVERIFY(!QFileInfo::exists(options.packageDirectory));
        QVERIFY(NoResultStaging(root));
    }
}

QTEST_GUILESS_MAIN(SolverRunJobV2Tests)
#include "SolverRunJobV2Tests.moc"
