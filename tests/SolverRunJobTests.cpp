#include "solver/SolverRunJob.h"
#include "solver/SolverResultPackage.h"
#include "model/GridDataset.h"
#include "model/ParameterSnapshot.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/ResultDataset.h"
#include "model/TerminalRunManifest.h"
#include "model/ScenarioDocument.h"
#include "model/SolverInputSnapshot.h"
#include "model/SolverRunStore.h"

#include <QDir>
#include <QDirIterator>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <array>
#include <atomic>
#include <limits>

#ifndef NSKTSH_TEST_SOLVER_VALID
#error NSKTSH_TEST_SOLVER_VALID must name the compiled example DLL
#endif
#ifndef NSKTSH_TEST_SOLVER_INVALID_FRAME
#error NSKTSH_TEST_SOLVER_INVALID_FRAME must name the invalid callback DLL
#endif
#ifndef NSKTSH_TEST_SOLVER_WRONG_THREAD
#error NSKTSH_TEST_SOLVER_WRONG_THREAD must name the wrong callback thread DLL
#endif

namespace {
const QByteArray Terrain("ncols 3\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -4 -8\n-16 -32 -64\n");

bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }

QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }

bool CopyOwnedTree(const QString& source, const QString& destination)
{
    const QFileInfo target(destination);
    const QFileInfo origin(source);
    if (!origin.isDir() || origin.isSymLink() || origin.isJunction() || destination.isEmpty() || target.exists()) return false;
    const QString absolute = QDir::fromNativeSeparators(target.absoluteFilePath());
    if (absolute.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive)) return false;
    for (const auto& part : absolute.split('/')) {
        const auto lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower.startsWith(QStringLiteral(".env")) ||
            lower.endsWith(QStringLiteral(".pem")) || lower.endsWith(QStringLiteral(".pfx")) || lower.endsWith(QStringLiteral(".key"))) return false;
    }
    QString parent = absolute;
    for (;;) {
        const QFileInfo info(parent);
        if (info.isSymLink() || info.isJunction()) return false;
        if (info.absolutePath() == parent) break;
        parent = info.absolutePath();
    }
    if (!QDir().mkpath(destination)) return false;
    for (const auto& entry : QDir(source).entryInfoList(QDir::Dirs | QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot)) {
        if (entry.isSymLink() || entry.isJunction()) return false;
        const QString copy = QDir(destination).filePath(entry.fileName());
        if (entry.isDir()) { if (!CopyOwnedTree(entry.absoluteFilePath(), copy)) return false; }
        else if (!entry.isFile() || !QFile::copy(entry.absoluteFilePath(), copy)) return false;
    }
    return true;
}

QJsonObject CanonicalConfig(const QString& terrainPath, quint64 interval)
{
    auto result = ScenarioDocument::newCoastalConfiguration();
    const QString sha = QString::fromLatin1(QCryptographicHash::hash(Terrain, QCryptographicHash::Sha256).toHex());
    result.insert("inputs", QJsonArray{QJsonObject{{"role", "topobathymetry"},
        {"path", terrainPath}, {"sha256", sha}}});
    result.insert("solver", QJsonObject{{"id", "sdk-example"}, {"version", "1.0.0"}});
    result.insert("time", QJsonObject{{"step_seconds", 0.25}, {"steps", 6}, {"horizon_seconds", 1.5}});
    auto grid = result.value("grid").toObject();
    grid.insert("rows", 2); grid.insert("columns", 3);
    for (const auto* axis : {"x", "y"})
        grid.insert(axis, QJsonObject{{"spacing_model", "constant"}, {"step", 5.0}});
    grid.insert("registration", QJsonObject{{"model", "axis_aligned_cell_center_v1"},
        {"first_cell_center_x", 102.5}, {"first_cell_center_y", 202.5}});
    result.insert("grid", grid);
    auto coastal = result.value("coastal_data").toObject();
    auto raster = coastal.value("topobathymetry").toObject();
    raster.insert("asset", QJsonObject{{"role", "topobathymetry"}, {"path", terrainPath}, {"sha256", sha}});
    coastal.insert("topobathymetry", raster); result.insert("coastal_data", coastal);
    auto output = result.value("output").toObject();
    output.insert("snapshot_interval_steps", static_cast<qint64>(interval));
    // This fixture deliberately selects the unchanged v1 provider. Additional
    // vector raster quantities are exercised by the v2 workflow instead.
    output.insert("save_velocities", false);
    output.insert("save_bathymetry", false);
    result.insert("output", output);
    return result;
}

SolverRunOptions Options(const QTemporaryDir& root, const QString& id)
{
    SolverRunOptions result;
    result.isolatedProcess = false; // Direct callback contract fixture; process isolation has its own suite.
    result.applicationDataDirectory = root.path();
    result.parameterSnapshot = DefaultParameterSnapshot();
    result.parameterSnapshot.insert("timesteps", 4);
    result.parameterSnapshot.insert("delta_t", 0.25);
    result.bathymetryPath = root.filePath("terrain.asc");
    result.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID);
    result.requiredSolverId = QStringLiteral("sdk-example");
    result.requiredSolverVersion = QStringLiteral("1.0.0");
    result.runId = id;
    result.packageDirectory = root.filePath("runs/" + id);
    result.snapshotIntervalOverride = 2;
    return result;
}

QStringList StagingDirectories(const QTemporaryDir& root)
{
    return QDir(root.filePath("runs")).entryList({QStringLiteral(".solver-run-*")},
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
}

struct DirectInput
{
    std::array<double, 6> values{1, 2, 3, 4, 5, 6};
    std::array<uint8_t, 6> valid{1, 1, 1, 1, 1, 1};
    nsktsh_solver_grid_v1 grid{};
    nsktsh_solver_input_v1 input{};
    DirectInput()
    {
        grid.struct_size = static_cast<uint32_t>(sizeof(grid)); grid.parent_index = -1;
        grid.id = {"root", 4}; grid.rows = 2; grid.columns = 3;
        grid.spacing_x = 5; grid.spacing_y = 5; grid.depth = values.data();
        grid.valid = valid.data(); grid.value_count = values.size();
        input.abi_version = NSKTSH_SOLVER_ABI_V1; input.struct_size = static_cast<uint32_t>(sizeof(input));
        input.grids = &grid; input.grid_count = 1;
        input.settings_json = {"{}", 2}; input.steps = 4; input.step_seconds = 0.25;
        input.snapshot_interval_steps = 1;
    }
    nsktsh_solver_frame_v1 frame() const
    {
        nsktsh_solver_frame_v1 result{};
        result.struct_size = static_cast<uint32_t>(sizeof(result)); result.quantity = {"water_surface_elevation", 23};
        result.units = {"m", 1}; result.rows = 2; result.columns = 3;
        result.values = values.data(); result.value_count = values.size();
        return result;
    }
};
}

class SolverRunJobTests : public QObject
{
    Q_OBJECT
private slots:
    void preparedHdf5SnapshotBecomesAnAdmittedResultPackage();
    void repeatedRunsHaveIndependentPackages();
    void legacyFinalOnlyPublishesOnlyTheFinalFrame();
    void legacyDefaultIntervalRemainsEveryStep();
    void canonicalSnapshotIntervalIsAuthoritative_data();
    void canonicalSnapshotIntervalIsAuthoritative();
    void canonicalProfileOverrideIsRejectedBeforeCallingTheDll();
    void absentLibraryPublishesNothing();
    void selectedLibraryIdentityIsHonoured_data();
    void selectedLibraryIdentityIsHonoured();
    void cancellationBeforeStartPublishesNothing();
    void cancellationDuringTheNativeCallbackPublishesNothing();
    void existingDestinationIsPreserved();
    void pluginSuccessCannotOverrideAnInvalidFrame();
    void repeatedFinalProgressCannotFloodTheHost();
    void wrongThreadCallbackPublishesNothing();
    void stagingBudgetFailureIsNotSuccessOrCancellation();
    void resultWriterEnforcesItsOwnByteBudget();
    void packageRejectsInvalidFramesTransactionally_data();
    void packageRejectsInvalidFramesTransactionally();
    void packageCannotPublishEarlierFramesAfterRejection();
    void immutableSourcesSurviveDeletionBeforeNumericalPreparation();
    void completedHistoryCanBeRestoredAndRepeatedAfterColdAdmission();
    void packageBindingAndPreparedInputAreVerified();
    void corruptedPreparedInputIsNotAdmitted();
    void invalidResourcePolicyStillHasAnOutcome();
    void externalDurableCancellationStopsTheNativeRun();
    void outcomeWriteFailureCannotReportSuccess();
    void lateCancellationCannotRewriteCompletedOutcome();
    void missingDurableRootHasNoTemporaryFallback();
    void finalLogWriteFailurePreservesCompletedPublication();
};

void SolverRunJobTests::preparedHdf5SnapshotBecomesAnAdmittedResultPackage()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString asc = root.filePath("terrain.asc");
    QVERIFY(Write(asc, Terrain));
    GridDataset grid;
    QString error;
    QVERIFY2(grid.loadASC(asc, &error), qPrintable(error));
    const QString hdf5 = root.filePath(QString::fromUtf8("\xD1\x80\xD0\xB5\xD0\xBB\xD1\x8C\xD0\xB5\xD1\x84.h5"));
    QVERIFY2(grid.saveHdf5(hdf5, &error), qPrintable(error));
    QVERIFY(QFile::remove(asc));
    auto options = Options(root, QStringLiteral("sdk-host-roundtrip"));
    options.bathymetryPath = hdf5;
    SolverRunJob job(options);
    std::atomic_bool removed{false};
    connect(&job, &SolverRunJob::runProgress, &job, [&](quint64 step, quint64, double) {
        if (step == 0) removed.store(QFile::remove(hdf5));
    }, Qt::DirectConnection);
    job.start();
    QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 15000);
    job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    QVERIFY(!job.cancelled()); QVERIFY(removed.load());
    QVERIFY(!QFileInfo::exists(hdf5));
    ResultDataset results;
    results.setExpectedGridDims(2, 3);
    QVERIFY2(results.loadRunPackage(job.packageDirectory(), options.runId, &error), qPrintable(error));
    QCOMPARE(results.timesteps(), QList<int>({0, 2, 4}));
    QCOMPARE(results.datasetCount(), 3);
    const auto first = results.frame(0);
    QVERIFY(first);
    QCOMPARE(first->rows, 2); QCOMPARE(first->cols, 3);
    QCOMPARE(first->values, (std::vector<double>{0.02, 0.04, 0.08, 0.16, 0.32, 0.64}));
    const auto middle = results.frame(2);
    QVERIFY(middle);
    QCOMPARE(middle->values, (std::vector<double>{0.01, 0.02, 0.04, 0.08, 0.16, 0.32}));
    const auto last = results.frame(4);
    QVERIFY(last);
    QCOMPARE(last->values, std::vector<double>(6, 0.0));
    const auto manifest = TerminalRunManifest::load(job.packageDirectory(), options.runId);
    QVERIFY2(manifest.isValid() && manifest.succeeded(), qPrintable(manifest.error()));
    const auto json = QJsonDocument::fromJson(Read(QDir(job.packageDirectory()).filePath("run_manifest.json"))).object();
    QCOMPARE(json.value("build").toObject().value("solver_id").toString(), QStringLiteral("sdk-example"));
    const auto history = SolverRunStore::readSummary(root.filePath("solver-jobs/" + options.runId));
    QVERIFY2(history.valid, qPrintable(history.error));
    QCOMPARE(history.status, QStringLiteral("completed"));
    QVERIFY(history.inputsAvailable); QVERIFY(history.preparedAvailable);
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_SOLVER_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        const QString retained = QDir(evidence).filePath("example-plugin-run");
        QVERIFY(QDir(evidence).exists());
        QVERIFY(CopyOwnedTree(job.packageDirectory(), retained));
        QVERIFY(CopyOwnedTree(root.filePath("solver-jobs/" + options.runId), QDir(evidence).filePath("job-history")));
    }
    QVERIFY(StagingDirectories(root).isEmpty());
}

void SolverRunJobTests::repeatedRunsHaveIndependentPackages()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    for (const QString& id : {QStringLiteral("first-run"), QStringLiteral("second-run")}) {
        const auto options = Options(root, id);
        SolverRunJob job(options);
        job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
        QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
        ResultDataset results;
        QString error;
        QVERIFY2(results.loadRunPackage(options.packageDirectory, id, &error), qPrintable(error));
        QCOMPARE(results.runId(), id);
    }
    QVERIFY(QFileInfo::exists(root.filePath("runs/first-run/run_manifest.json")));
    QVERIFY(QFileInfo::exists(root.filePath("runs/second-run/run_manifest.json")));
}

void SolverRunJobTests::legacyFinalOnlyPublishesOnlyTheFinalFrame()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("legacy-final-only"));
    options.snapshotIntervalOverride = 0;
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(results.timesteps(), QList<int>({4}));
    QCOMPARE(results.datasetCount(), 1);
    const auto frame = results.frame(4);
    QVERIFY(frame);
    QCOMPARE(frame->values, std::vector<double>(6, 0.0));
    QVERIFY(!results.frame(0));
    const auto manifest = TerminalRunManifest::load(options.packageDirectory, options.runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    int physicalRasters = 0;
    for (const auto& artifact : manifest.artifacts())
        if (artifact.dtype == QStringLiteral("float64-text-matrix")) ++physicalRasters;
    QCOMPARE(physicalRasters, 1); // Metadata can grow without creating an initial raster.
}

void SolverRunJobTests::legacyDefaultIntervalRemainsEveryStep()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("legacy-default-interval"));
    options.snapshotIntervalOverride.reset();
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(results.timesteps(), QList<int>({0, 1, 2, 3, 4}));
    QCOMPARE(results.datasetCount(), 5);
}

void SolverRunJobTests::canonicalSnapshotIntervalIsAuthoritative_data()
{
    QTest::addColumn<quint64>("interval");
    QTest::addColumn<QList<int>>("expectedSteps");
    QTest::newRow("canonical-final-only") << quint64{0} << QList<int>({6});
    QTest::newRow("canonical-every-three") << quint64{3} << QList<int>({0, 3, 6});
}

void SolverRunJobTests::canonicalSnapshotIntervalIsAuthoritative()
{
    QFETCH(quint64, interval);
    QFETCH(QList<int>, expectedSteps);
    QTemporaryDir root;
    const QString terrain = root.filePath("terrain.asc");
    QVERIFY(Write(terrain, Terrain));
    const QString configPath = root.filePath("scenario.json");
    QVERIFY(Write(configPath, QJsonDocument(CanonicalConfig(terrain, interval)).toJson()));
    auto options = Options(root, QStringLiteral("canonical-snapshot"));
    // The legacy helper's editor preference is 2 and its step count is 4.
    // Canonical preparation must keep its own interval and six-step horizon.
    options.snapshotIntervalOverride.reset();
    options.canonicalConfigPath = configPath;
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(results.timesteps(), expectedSteps);
    QCOMPARE(results.datasetCount(), expectedSteps.size());
    const auto final = results.frame(6);
    QVERIFY(final);
    QCOMPARE(final->values, std::vector<double>(6, 0.0));
}

void SolverRunJobTests::canonicalProfileOverrideIsRejectedBeforeCallingTheDll()
{
    QTemporaryDir root;
    const QString terrain = root.filePath("terrain.asc");
    QVERIFY(Write(terrain, Terrain));
    const QString configPath = root.filePath("scenario.json");
    QVERIFY(Write(configPath, QJsonDocument(CanonicalConfig(terrain, 3)).toJson()));
    auto options = Options(root, QStringLiteral("canonical-override"));
    options.canonicalConfigPath = configPath;
    options.snapshotIntervalOverride = 1;
    // A missing DLL makes the diagnostic ordering observable: the host must
    // refuse the conflicting policy without attempting a library load.
    options.libraryPath = root.filePath("must-not-load.dll");
    SolverRunJob job(options);
    QSignalSpy progress(&job, &SolverRunJob::runProgress);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY2(job.errorString().contains("override"), qPrintable(job.errorString()));
    QCOMPARE(progress.count(), 0);
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

void SolverRunJobTests::absentLibraryPublishesNothing()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("missing-library"));
    options.libraryPath = root.filePath("absent.dll");
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY(!job.errorString().isEmpty());
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
    QVERIFY(StagingDirectories(root).isEmpty());
    const auto history = SolverRunStore::readSummary(root.filePath("solver-jobs/" + options.runId));
    QVERIFY2(history.valid, qPrintable(history.error));
    QCOMPARE(history.status, QStringLiteral("failed"));
    QVERIFY(history.inputsAvailable); QVERIFY(!history.preparedAvailable);
    const QString jobDirectory = root.filePath("solver-jobs/" + options.runId);
    QString error;
    const auto requested = SolverInputSnapshot::load(QDir(jobDirectory).filePath("prepared-request"), &error);
    QVERIFY2(requested && requested->abiV2(), qPrintable(error));
    QCOMPARE(requested->abi().grid_count, uint64_t{1});
    QCOMPARE(requested->abi().grids[0].rows, uint64_t{2});
    QCOMPARE(requested->abi().grids[0].columns, uint64_t{3});
    QCOMPARE(requested->abi().grids[0].depth[0], 2.0);
    QCOMPARE(requested->abi().grids[0].depth[5], 64.0);
    QCOMPARE(requested->abi().snapshot_interval_steps, uint64_t{2});
    QVERIFY(!QFileInfo::exists(QDir(jobDirectory).filePath("prepared-input/manifest.json")));
    QVERIFY(!QFileInfo::exists(QDir(jobDirectory).filePath("execution-binding.json")));
    QVERIFY(history.state.value(QStringLiteral("binding_sha256")).toString().isEmpty());
}

void SolverRunJobTests::selectedLibraryIdentityIsHonoured_data()
{
    QTest::addColumn<QString>("id"); QTest::addColumn<QString>("version");
    QTest::newRow("wrong-id") << QStringLiteral("another-solver") << QStringLiteral("1.0.0");
    QTest::newRow("wrong-version") << QStringLiteral("sdk-example") << QStringLiteral("9.9.9");
}

void SolverRunJobTests::selectedLibraryIdentityIsHonoured()
{
    QFETCH(QString, id); QFETCH(QString, version);
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("wrong-identity"));
    options.requiredSolverId = id; options.requiredSolverVersion = version;
    SolverRunJob job(options);
    QSignalSpy progress(&job, &SolverRunJob::runProgress);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY(!job.errorString().isEmpty()); QCOMPARE(progress.count(), 0);
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

void SolverRunJobTests::cancellationBeforeStartPublishesNothing()
{
    QTemporaryDir root;
    SolverRunJob job(Options(root, QStringLiteral("pre-cancelled")));
    job.cancel(); job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(job.cancelled());
    QVERIFY(!QFileInfo::exists(job.packageDirectory()));
    const auto history = SolverRunStore::readSummary(root.filePath("solver-jobs/pre-cancelled"));
    QVERIFY2(history.valid, qPrintable(history.error));
    QCOMPARE(history.status, QStringLiteral("cancelled"));
    QVERIFY(!history.inputsAvailable); QVERIFY(!history.preparedAvailable);
    QVERIFY(QFileInfo::exists(root.filePath("solver-jobs/pre-cancelled/cancel.request")));
}

void SolverRunJobTests::cancellationDuringTheNativeCallbackPublishesNothing()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    SolverRunJob job(Options(root, QStringLiteral("native-cancelled")));
    std::atomic_bool entered{false};
    connect(&job, &SolverRunJob::runProgress, &job, [&](quint64, quint64, double) {
        entered.store(true); job.cancel();
    }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(entered.load()); QVERIFY(!job.succeeded()); QVERIFY(job.cancelled());
    QVERIFY(!QFileInfo::exists(job.packageDirectory()));
    QVERIFY(StagingDirectories(root).isEmpty());
}

void SolverRunJobTests::existingDestinationIsPreserved()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    const auto options = Options(root, QStringLiteral("already-exists"));
    QVERIFY(QDir().mkpath(options.packageDirectory));
    const QString marker = QDir(options.packageDirectory).filePath("operator-file.txt");
    QVERIFY(Write(marker, "preserve me"));
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QCOMPARE(Read(marker), QByteArray("preserve me"));
    QVERIFY(!QFileInfo::exists(QDir(options.packageDirectory).filePath("run_manifest.json")));
    QVERIFY(StagingDirectories(root).isEmpty());
}

void SolverRunJobTests::pluginSuccessCannotOverrideAnInvalidFrame()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("invalid-frame"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_INVALID_FRAME);
    options.requiredSolverId = QStringLiteral("invalid-frame");
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY2(job.errorString().contains("frame"), qPrintable(job.errorString()));
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
    QVERIFY(StagingDirectories(root).isEmpty());
    const auto history = SolverRunStore::readSummary(root.filePath("solver-jobs/" + options.runId));
    QVERIFY2(history.valid, qPrintable(history.error));
    QCOMPARE(history.status, QStringLiteral("failed"));
}

void SolverRunJobTests::repeatedFinalProgressCannotFloodTheHost()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("repeated-progress"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_INVALID_FRAME);
    options.requiredSolverId = QStringLiteral("invalid-frame"); options.snapshotIntervalOverride = 999;
    SolverRunJob job(options);
    std::atomic_int reports{0};
    connect(&job, &SolverRunJob::runProgress, &job, [&](quint64, quint64, double) { ++reports; }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QCOMPARE(reports.load(), 1); // Fixture calls identical final progress 100001 times.
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

void SolverRunJobTests::wrongThreadCallbackPublishesNothing()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("wrong-thread"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_WRONG_THREAD);
    options.requiredSolverId = QStringLiteral("wrong-thread");
    SolverRunJob job(options);
    QSignalSpy progress(&job, &SolverRunJob::runProgress);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY2(job.errorString().contains("thread"), qPrintable(job.errorString()));
    QCOMPARE(progress.count(), 0);
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
    QVERIFY(StagingDirectories(root).isEmpty());
    const auto history = SolverRunStore::readSummary(root.filePath("solver-jobs/" + options.runId));
    QVERIFY2(history.valid, qPrintable(history.error));
    QCOMPARE(history.status, QStringLiteral("failed"));
}

void SolverRunJobTests::stagingBudgetFailureIsNotSuccessOrCancellation()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("byte-budget"));
    options.maximumStagingBytes = 1;
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY(!job.errorString().isEmpty());
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
    QVERIFY(StagingDirectories(root).isEmpty());
    const auto record = SolverRunStore::readSummary(root.filePath("solver-jobs/" + options.runId));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("failed"));
}

void SolverRunJobTests::resultWriterEnforcesItsOwnByteBudget()
{
    QTemporaryDir root;
    DirectInput input;
    const QString destination = root.filePath("runs/result-byte-budget");
    {
        SolverResultPackage package(destination, "result-byte-budget", "fixture", "1.0.0",
            "local_cartesian_unspecified", "simulation_input_unspecified", input.input, 1024, 4, {});
        QString error;
        QVERIFY2(package.begin(&error), qPrintable(error));
        QVERIFY(!package.appendFrame(input.frame(), &error));
        QVERIFY2(error.contains(QStringLiteral("staging byte limit")), qPrintable(error));
        QVERIFY(!package.finish({}, &error));
    }
    QVERIFY(!QFileInfo::exists(destination));
    QVERIFY(StagingDirectories(root).isEmpty());
}

void SolverRunJobTests::packageRejectsInvalidFramesTransactionally_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"child-grid", "wrong-shape", "wrong-count", "non-finite", "wrong-time", "bad-text"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void SolverRunJobTests::packageRejectsInvalidFramesTransactionally()
{
    QFETCH(QString, fault);
    QTemporaryDir root;
    DirectInput input;
    auto frame = input.frame();
    if (fault == "child-grid") frame.grid_index = 1;
    else if (fault == "wrong-shape") ++frame.rows;
    else if (fault == "wrong-count") --frame.value_count;
    else if (fault == "non-finite") input.values[2] = std::numeric_limits<double>::quiet_NaN();
    else if (fault == "wrong-time") frame.time_seconds = 0.1;
    else frame.quantity = {"invalid\nquantity", 16};
    const QString destination = root.filePath("runs/rejected-frame");
    {
        SolverResultPackage package(destination, "rejected-frame", "fixture", "1.0.0",
            "local_cartesian_unspecified", "simulation_input_unspecified", input.input, 1024, 65536, {});
        QString error;
        QVERIFY2(package.begin(&error), qPrintable(error));
        QVERIFY(!package.appendFrame(frame, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!package.finish({}, &error));
    }
    QVERIFY(!QFileInfo::exists(destination));
    QVERIFY(StagingDirectories(root).isEmpty());
}

void SolverRunJobTests::packageCannotPublishEarlierFramesAfterRejection()
{
    QTemporaryDir root;
    DirectInput input;
    const QString destination = root.filePath("runs/duplicate-frame");
    {
        SolverResultPackage package(destination, "duplicate-frame", "fixture", "1.0.0",
            "local_cartesian_unspecified", "simulation_input_unspecified", input.input, 1024, 65536, {});
        QString error;
        QVERIFY(package.begin(&error));
        const auto frame = input.frame();
        QVERIFY(package.appendFrame(frame, &error));
        QVERIFY(!package.appendFrame(frame, &error));
        QVERIFY(error.contains("duplicate"));
        QVERIFY(!package.finish({}, &error));
    }
    QVERIFY(!QFileInfo::exists(destination));
    QVERIFY(StagingDirectories(root).isEmpty());
}

void SolverRunJobTests::immutableSourcesSurviveDeletionBeforeNumericalPreparation()
{
    QTemporaryDir root;
    const QString terrain = root.filePath("terrain.asc");
    const QString config = root.filePath("scenario.json");
    QVERIFY(Write(terrain, Terrain));
    QVERIFY(Write(config, QJsonDocument(CanonicalConfig(terrain, 3)).toJson()));
    auto options = Options(root, QStringLiteral("staged-sources"));
    options.canonicalConfigPath = config;
    options.snapshotIntervalOverride.reset();
    SolverRunJob job(options);
    std::atomic_bool removed{false};
    connect(&job, &SolverRunJob::runLog, &job, [&](const QString& text) {
        if (text.startsWith(QStringLiteral("Preparing numerical input")))
            removed.store(QFile::remove(config) && QFile::remove(terrain));
    }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(removed.load());
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(results.timesteps(), QList<int>({0, 3, 6}));
    ProjectStorageDocument restored;
    QVERIFY2(SolverRunStore::restoreInputs(root.filePath("solver-jobs/" + options.runId), restored, &error), qPrintable(error));
    QVERIFY(QFileInfo::exists(restored.document.runProfile().canonicalConfigPath));
    QVERIFY(QFileInfo::exists(restored.document.execution().bathymetryFile));
    // A repeated canonical scenario must never become the legacy PAR save target.
    QVERIFY(restored.document.execution().parameterFile.isEmpty());
    const QString mountedConfig = restored.document.runProfile().canonicalConfigPath;
    const QByteArray configBefore = Read(mountedConfig);
    Project draft;
    QVERIFY2(draft.adoptProjectDraft(restored, &error), qPrintable(error));
    QVERIFY(draft.parFilePath().isEmpty());
    QVERIFY2(draft.parameterSet()->saveToFile(root.filePath("draft-export.par"), &error), qPrintable(error));
    QCOMPARE(Read(mountedConfig), configBefore);
    QVERIFY(QJsonDocument::fromJson(configBefore).isObject());
}

void SolverRunJobTests::completedHistoryCanBeRestoredAndRepeatedAfterColdAdmission()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    const auto original = Options(root, QStringLiteral("history-original"));
    {
        SolverRunJob job(original);
        job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
        QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    }
    QVERIFY(QFile::remove(original.bathymetryPath));
    const QString originalJob = root.filePath("solver-jobs/" + original.runId);
    const auto cold = SolverRunStore::readSummary(originalJob);
    QVERIFY2(cold.valid, qPrintable(cold.error));
    QCOMPARE(cold.status, QStringLiteral("completed"));
    QCOMPARE(cold.runId, original.runId);
    ProjectStorageDocument restored;
    QString error;
    QVERIFY2(SolverRunStore::restoreInputs(originalJob, restored, &error), qPrintable(error));
    auto repeat = Options(root, QStringLiteral("history-repeat"));
    repeat.bathymetryPath = restored.document.execution().bathymetryFile;
    repeat.parameterSnapshot = restored.document.parameterSnapshot();
    repeat.requestedProfileJson = restored.document.runProfile().toJson();
    repeat.repeatedFrom = cold.selectionKey();
    SolverRunJob job(repeat);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    const auto repeated = SolverRunStore::readSummary(root.filePath("solver-jobs/" + repeat.runId));
    QVERIFY2(repeated.valid, qPrintable(repeated.error));
    QCOMPARE(repeated.status, QStringLiteral("completed"));
    QCOMPARE(repeated.request.value("repeated_from").toString(), cold.selectionKey());
    QVERIFY(QFileInfo::exists(original.packageDirectory));
    QVERIFY(QFileInfo::exists(repeat.packageDirectory));
}

void SolverRunJobTests::packageBindingAndPreparedInputAreVerified()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    const auto options = Options(root, QStringLiteral("bound-input"));
    SolverRunJob job(options);
    std::atomic_bool durableBeforeSignal{false};
    connect(&job, &SolverRunJob::runProgress, &job, [&](quint64 step, quint64, double) {
        if (step == 0) {
            const auto state = QJsonDocument::fromJson(Read(root.filePath("solver-jobs/bound-input/state.json"))).object();
            durableBeforeSignal.store(state.value("phase").toString() == QStringLiteral("running"));
        }
    }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    QVERIFY(durableBeforeSignal.load());
    const QString directory = root.filePath("solver-jobs/" + options.runId);
    QString error;
    const auto prepared = SolverInputSnapshot::load(QDir(directory).filePath("prepared-input"), &error);
    QVERIFY2(prepared, qPrintable(error));
    QCOMPARE(prepared->abi().snapshot_interval_steps, uint64_t{2});
    QCOMPARE(prepared->abi().grid_count, uint64_t{1});
    QCOMPARE(prepared->abi().grids[0].rows, uint64_t{2});
    QCOMPARE(prepared->abi().grids[0].columns, uint64_t{3});
    const auto expected = QJsonDocument::fromJson(Read(QDir(directory).filePath("execution-binding.json"))).object();
    const auto actual = QJsonDocument::fromJson(Read(QDir(options.packageDirectory).filePath("host_run_binding.json"))).object();
    QVERIFY(!expected.isEmpty()); QCOMPARE(actual, expected);
    QCOMPARE(actual.value("solver_id").toString(), QStringLiteral("sdk-example"));
    QCOMPARE(actual.value("solver_version").toString(), QStringLiteral("1.0.0"));
    QCOMPARE(actual.value("prepared_manifest_sha256").toString(), prepared->manifestSha256());
    const auto manifest = TerminalRunManifest::load(options.packageDirectory, options.runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    bool foundBinding = false;
    for (const auto& artifact : manifest.artifacts()) {
        if (artifact.id == QStringLiteral("host_run_binding")) {
            foundBinding = true;
            QVERIFY(artifact.required);
            QCOMPARE(artifact.relativePath, QStringLiteral("host_run_binding.json"));
            QCOMPARE(artifact.dtype, QStringLiteral("json"));
            QCOMPARE(artifact.shape, QList<quint64>({1}));
        }
    }
    QVERIFY(foundBinding);
    auto changedBinding = actual;
    changedBinding.insert(QStringLiteral("solver_id"), QStringLiteral("changed-after-publication"));
    QVERIFY(Write(QDir(options.packageDirectory).filePath("host_run_binding.json"),
        QJsonDocument(changedBinding).toJson(QJsonDocument::Compact)));
    const auto corrupted = TerminalRunManifest::load(options.packageDirectory, options.runId);
    QVERIFY(!corrupted.isValid());
}

void SolverRunJobTests::corruptedPreparedInputIsNotAdmitted()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    const auto options = Options(root, QStringLiteral("corrupted-preparation"));
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    const QString directory = root.filePath("solver-jobs/" + options.runId);
    QJsonObject manifest;
    QString error;
    QVERIFY2(SolverRunStore::verifyPrepared(directory, manifest, &error), qPrintable(error));
    QDirIterator blobs(QDir(directory).filePath("prepared-input"), {QStringLiteral("*.bin")}, QDir::Files, QDirIterator::Subdirectories);
    QVERIFY(blobs.hasNext());
    const QString blob = blobs.next();
    QByteArray bytes = Read(blob);
    QVERIFY(!bytes.isEmpty()); bytes[0] = static_cast<char>(bytes[0] ^ 1);
    QVERIFY(Write(blob, bytes));
    QVERIFY(!SolverRunStore::verifyPrepared(directory, manifest, &error));
    QVERIFY(!error.isEmpty());
}

void SolverRunJobTests::invalidResourcePolicyStillHasAnOutcome()
{
    QTemporaryDir root;
    auto options = Options(root, QStringLiteral("invalid-resources"));
    options.maximumMemoryBytes = 0;
    SolverRunJob job(options);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    const auto record = SolverRunStore::readSummary(root.filePath("solver-jobs/" + options.runId));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("failed"));
    QVERIFY(!record.inputsAvailable); QVERIFY(!record.preparedAvailable);
    QVERIFY(job.errorString().contains(QStringLiteral("resource")));
}

void SolverRunJobTests::externalDurableCancellationStopsTheNativeRun()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("external-cancelled"));
    options.parameterSnapshot.insert("timesteps", 10000000);
    options.snapshotIntervalOverride = 10000000;
    SolverRunJob job(options);
    std::atomic_bool requested{false};
    connect(&job, &SolverRunJob::runProgress, &job, [&](quint64 step, quint64, double) {
        if (step == 0) {
            QString error;
            requested.store(SolverRunStore::requestCancellation(root.filePath("solver-jobs/" + options.runId), &error));
            QTest::qSleep(60); // Make the next worker poll cross its bounded 50 ms interval.
        }
    }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(requested.load()); QVERIFY(!job.succeeded()); QVERIFY(job.cancelled());
    const auto record = SolverRunStore::readSummary(root.filePath("solver-jobs/" + options.runId));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("cancelled"));
    QVERIFY(record.inputsAvailable); QVERIFY(record.preparedAvailable);
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

void SolverRunJobTests::outcomeWriteFailureCannotReportSuccess()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    const auto options = Options(root, QStringLiteral("blocked-outcome"));
    SolverRunJob job(options);
    std::atomic_bool blocked{false};
    connect(&job, &SolverRunJob::runLog, &job, [&](const QString& text) {
        if (text.startsWith(QStringLiteral("Solver results validated and published")))
            blocked.store(QDir().mkdir(root.filePath("solver-jobs/blocked-outcome/outcome.json")));
    }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(blocked.load()); QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY2(job.errorString().contains(QStringLiteral("outcome")), qPrintable(job.errorString()));
    const auto manifest = TerminalRunManifest::load(options.packageDirectory, options.runId);
    QVERIFY2(manifest.isValid() && manifest.succeeded(), qPrintable(manifest.error()));
    QVERIFY(QFileInfo(root.filePath("solver-jobs/blocked-outcome/outcome.json")).isDir());
}

void SolverRunJobTests::lateCancellationCannotRewriteCompletedOutcome()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    const auto options = Options(root, QStringLiteral("late-cancelled"));
    SolverRunJob job(options);
    connect(&job, &SolverRunJob::runLog, &job, [&](const QString& text) {
        if (text.startsWith(QStringLiteral("Solver results validated and published"))) job.cancel();
    }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString())); QVERIFY(!job.cancelled());
    const QString directory = root.filePath("solver-jobs/" + options.runId);
    const QByteArray outcome = Read(QDir(directory).filePath("outcome.json"));
    const auto record = SolverRunStore::readSummary(directory);
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("completed"));
    QString error;
    (void)SolverRunStore::requestCancellation(directory, &error);
    QCOMPARE(Read(QDir(directory).filePath("outcome.json")), outcome);
}

void SolverRunJobTests::missingDurableRootHasNoTemporaryFallback()
{
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    auto options = Options(root, QStringLiteral("missing-durable-root"));
    options.applicationDataDirectory.clear();
    SolverRunJob job(options);
    QSignalSpy progress(&job, &SolverRunJob::runProgress);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    QVERIFY(!job.errorString().isEmpty()); QCOMPARE(progress.count(), 0);
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));
}

void SolverRunJobTests::finalLogWriteFailurePreservesCompletedPublication()
{
#ifndef Q_OS_WIN
    QSKIP("This fault injection uses Windows read-only file enforcement.");
#else
    QTemporaryDir root;
    QVERIFY(Write(root.filePath("terrain.asc"), Terrain));
    const auto options = Options(root, QStringLiteral("final-log-unwritable"));
    const QString directory = root.filePath("solver-jobs/" + options.runId);
    const QString logPath = QDir(directory).filePath("run.log");
    SolverRunJob job(options);
    std::atomic_bool blocked{false};
    QFileDevice::Permissions originalPermissions{};
    connect(&job, &SolverRunJob::runProgress, &job, [&](quint64 step, quint64 total, double) {
        if (step != total) return;
        originalPermissions = QFile::permissions(logPath);
        if (!QFile::setPermissions(logPath, QFileDevice::ReadOwner | QFileDevice::ReadUser |
                QFileDevice::ReadGroup | QFileDevice::ReadOther)) return;
        QFile probe(logPath);
        blocked.store(!probe.open(QIODevice::WriteOnly | QIODevice::Append));
    }, Qt::DirectConnection);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 10000); job.wait();
    const bool restoredPermissions = QFile::setPermissions(logPath, originalPermissions);
    QVERIFY(restoredPermissions);
    QVERIFY2(blocked.load(), "The fixture must reject append while leaving the existing log readable.");
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    QVERIFY(!job.cancelled()); QVERIFY(job.errorString().isEmpty());
    const auto record = SolverRunStore::readSummary(directory);
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("completed"));
    QVERIFY(record.outcome.value(QStringLiteral("message")).toString().contains(QStringLiteral("log"), Qt::CaseInsensitive));
    const auto manifest = TerminalRunManifest::load(options.packageDirectory, options.runId);
    QVERIFY2(manifest.isValid() && manifest.succeeded(), qPrintable(manifest.error()));
#endif
}

QTEST_GUILESS_MAIN(SolverRunJobTests)
#include "SolverRunJobTests.moc"
