#include "solver/SolverModelPreflight.h"
#include "model/LocalDomainPreparation.h"
#include "model/ParameterSnapshot.h"
#include "model/PreparedDomain.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <atomic>
#include <chrono>
#include <thread>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifndef NSKTSH_TEST_SOLVER_VALID
#error NSKTSH_TEST_SOLVER_VALID must identify the compiled SDK provider
#endif
#ifndef NSKTSH_TEST_SOLVER_HOST
#error NSKTSH_TEST_SOLVER_HOST must identify the isolated host
#endif
#ifndef NSKTSH_TEST_SOLVER_HANG_QUERY
#error NSKTSH_TEST_SOLVER_HANG_QUERY must identify the hanging descriptor fixture
#endif
#ifndef NSKTSH_TEST_SOLVER_V3
#error NSKTSH_TEST_SOLVER_V3 must identify the pure ABI v3 SDK conformance fixture
#endif

namespace {
QByteArray terrain(bool absent = false)
{
    QByteArray bytes("ncols 8\nnrows 8\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n");
    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 8; ++column) bytes += absent && row == 0 && column == 0 ? "-9999 " : "-2 ";
        bytes += '\n';
    }
    return bytes;
}
bool write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
SolverRunOptions optionsFor(const QTemporaryDir& root)
{
    SolverRunOptions options;
    options.parameterSnapshot = DefaultParameterSnapshot();
    options.parameterSnapshot.insert("timesteps", 4);
    options.parameterSnapshot.insert("delta_t", 0.01);
    options.bathymetryPath = root.filePath("terrain.asc");
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID);
    options.requiredSolverId = "sdk-example";
    options.requiredSolverVersion = "1.0.0";
    options.hostExecutablePath = QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST);
    options.applicationDataDirectory = root.filePath("application-data");
    options.packageDirectory = root.filePath("results/must-not-exist");
    options.runId = "must-not-create-a-job";
    options.isolatedProcess = false; // Preflight must still query only in the isolated host.
    return options;
}
QString stageStatus(const SolverModelPreflightResult& result, const QString& id)
{
    for (const auto& value : result.report.value("stages").toArray())
        if (value.toObject().value("id").toString() == id) return value.toObject().value("status").toString();
    return {};
}
bool providerLoadedHere(const QString& path)
{
#ifdef Q_OS_WIN
    return GetModuleHandleW(reinterpret_cast<LPCWSTR>(path.utf16())) != nullptr;
#else
    Q_UNUSED(path)
    return false;
#endif
}
}

class SolverModelPreflightTests : public QObject
{
    Q_OBJECT
private slots:
    void v1ReadOnlyRequestAndNumericalIdentity();
    void highestV2AndTypedObservations();
    void providerAndPolicyFailuresAreStructured();
    void masksRegistrationAndImportAreAuthoritative();
    void v3EmptyAndBuildingGeometry();
    void cancelledAndHangingInspectionAreBounded();
};

void SolverModelPreflightTests::v1ReadOnlyRequestAndNumericalIdentity()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto options = optionsFor(root);
    QVERIFY(write(options.bathymetryPath, terrain()));
    QVERIFY(!providerLoadedHere(options.libraryPath));
    const auto first = SolverModelPreflight::check(options);
    QVERIFY2(first.ready, qPrintable(first.error));
    QVERIFY(!first.cancelled);
    QCOMPARE(first.report.value("provider").toObject().value("abi_version").toInt(), 1);
    QVERIFY(first.report.value("provider").toObject().value("isolated_inspection").toBool());
    QCOMPARE(first.report.value("request_sha256").toString().size(), 64);
    const auto numerical = first.report.value("numerical").toObject();
    QCOMPARE(numerical.value("root_numeric_sha256").toString().size(), 64);
    QCOMPARE(numerical.value("grid_cells").toString(), QStringLiteral("64"));
    QCOMPARE(stageStatus(first, "capabilities"), QStringLiteral("passed"));
    QVERIFY(!providerLoadedHere(options.libraryPath));
    QVERIFY(!QFile::exists(options.applicationDataDirectory));
    QVERIFY(!QFile::exists(options.packageDirectory));
    QCOMPARE(QDir(root.path()).entryList(QDir::Files | QDir::NoDotAndDotDot), QStringList{"terrain.asc"});
    const auto repeated = SolverModelPreflight::check(options);
    QVERIFY2(repeated.ready, qPrintable(repeated.error));
    QCOMPARE(repeated.report.value("request_sha256"), first.report.value("request_sha256"));
    options.snapshotIntervalOverride = 0;
    const auto finalOnly = SolverModelPreflight::check(options);
    QVERIFY2(finalOnly.ready, qPrintable(finalOnly.error));
    QCOMPARE(finalOnly.report.value("effective_output").toObject().value("snapshot_interval_steps").toString(), QStringLiteral("0"));
    QVERIFY(finalOnly.report.value("request_sha256") != first.report.value("request_sha256"));
    QCOMPARE(finalOnly.report.value("numerical").toObject().value("root_numeric_sha256"), numerical.value("root_numeric_sha256"));
    auto bytes = terrain();
    bytes.replace("-2 -2", "-3 -2");
    QVERIFY(write(options.bathymetryPath, bytes));
    const auto changed = SolverModelPreflight::check(options);
    QVERIFY2(changed.ready, qPrintable(changed.error));
    QVERIFY(changed.report.value("numerical").toObject().value("root_numeric_sha256") != numerical.value("root_numeric_sha256"));
}

void SolverModelPreflightTests::highestV2AndTypedObservations()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto options = optionsFor(root);
    QVERIFY(write(options.bathymetryPath, terrain()));
    options.gauges = {{"pier", 2.5, 2.5}};
    const auto refused = SolverModelPreflight::check(options);
    QVERIFY(!refused.ready);
    QCOMPARE(stageStatus(refused, "capabilities"), QStringLiteral("failed"));
    QVERIFY(refused.error.contains("ABI v2"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2_ONLY);
    options.requiredSolverId = "sdk-example-v2";
    const auto accepted = SolverModelPreflight::check(options);
    QVERIFY2(accepted.ready, qPrintable(accepted.error));
    QCOMPARE(accepted.report.value("provider").toObject().value("abi_version").toInt(), 2);
    const auto output = accepted.report.value("effective_output").toObject();
    QCOMPARE(output.value("gauge_request").toObject().value("points").toArray().size(), 1);
    QVERIFY(output.value("gauge_request").toObject().value("evaluation_method").toInt() > 0);
    QVERIFY(!providerLoadedHere(options.libraryPath));
    options.gauges[0].x = 99;
    const auto outside = SolverModelPreflight::check(options);
    QVERIFY(!outside.ready);
    QCOMPARE(stageStatus(outside, "output_ports"), QStringLiteral("failed"));
    QVERIFY(outside.error.contains("outside"));
    QVERIFY(!QFile::exists(options.applicationDataDirectory));
}

void SolverModelPreflightTests::providerAndPolicyFailuresAreStructured()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto options = optionsFor(root);
    QVERIFY(write(options.bathymetryPath, terrain()));
    for (const auto& path : {root.filePath("missing.dll"), QString::fromUtf8(NSKTSH_TEST_SOLVER_MISSING_EXPORT),
             QString::fromUtf8(NSKTSH_TEST_SOLVER_ABI_MISMATCH), QString::fromUtf8(NSKTSH_TEST_SOLVER_MALFORMED_V3)}) {
        options.libraryPath = path;
        const auto result = SolverModelPreflight::check(options);
        QVERIFY(!result.ready);
        QVERIFY2(!result.error.isEmpty(), qPrintable(path));
        QCOMPARE(stageStatus(result, "provider"), QStringLiteral("failed"));
        QCOMPARE(stageStatus(result, "numerical_input"), QStringLiteral("passed"));
        QVERIFY(!providerLoadedHere(path));
    }
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID);
    options.requiredSolverVersion = "9.9.9";
    const auto version = SolverModelPreflight::check(options);
    QVERIFY(!version.ready);
    QVERIFY(version.error.contains("version"));
    options.requiredSolverVersion = "1.0.0";
    options.maximumMemoryBytes = 32;
    const auto budget = SolverModelPreflight::check(options);
    QVERIFY(!budget.ready);
    QVERIFY(!budget.error.isEmpty());
    options.maximumMemoryBytes = 512ULL * 1024 * 1024;
    options.canonicalConfigPath = root.filePath("missing.json");
    options.snapshotIntervalOverride = 1;
    const auto output = SolverModelPreflight::check(options);
    QVERIFY(!output.ready);
    QCOMPARE(stageStatus(output, "request"), QStringLiteral("failed"));
    QVERIFY(output.error.contains("owns the snapshot interval"));
    QVERIFY(!QFile::exists(options.applicationDataDirectory));
    QVERIFY(!QFile::exists(options.packageDirectory));
}

void SolverModelPreflightTests::masksRegistrationAndImportAreAuthoritative()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto options = optionsFor(root);
    QVERIFY(write(options.bathymetryPath, terrain(true)));
    const auto masked = SolverModelPreflight::check(options);
    QVERIFY2(masked.ready, qPrintable(masked.error));
    QCOMPARE(masked.report.value("numerical").toObject().value("grids").toArray().first().toObject().value("absent_cells").toString(), QStringLiteral("1"));
    options.gauges = {{"absent", .5, 7.5}};
    const auto absentGauge = SolverModelPreflight::check(options);
    QVERIFY(!absentGauge.ready);
    QCOMPARE(stageStatus(absentGauge, "output_ports"), QStringLiteral("failed"));
    options.gauges.clear();
    options.rasterImport.verticalConvention = "positive_down";
    const auto unbound = SolverModelPreflight::check(options);
    QVERIFY(!unbound.ready);
    QCOMPARE(stageStatus(unbound, "request"), QStringLiteral("failed"));
    QVERIFY(unbound.error.contains("matching complete model draft"));
    options.rasterImport = {};
    auto malformed = terrain();
    malformed.replace("cellsize 1", "cellsize 0");
    QVERIFY(write(options.bathymetryPath, malformed));
    const auto registration = SolverModelPreflight::check(options);
    QVERIFY(!registration.ready);
    QCOMPARE(stageStatus(registration, "numerical_input"), QStringLiteral("failed"));
    QVERIFY(!QFile::exists(options.applicationDataDirectory));
}

void SolverModelPreflightTests::v3EmptyAndBuildingGeometry()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto options = optionsFor(root);
    QVERIFY(write(options.bathymetryPath, terrain()));
    LocalDomainPreparationOptions preparation;
    preparation.inputPath = options.bathymetryPath;
    preparation.outputDirectory = root.filePath("prepared");
    preparation.horizontalCrs = "LOCAL_METRES";
    preparation.verticalDatum = "MSL";
    QString manifest, error;
    QVERIFY2(LocalDomainPreparation::prepare(preparation, &manifest, &error), qPrintable(error));
    const auto domain = PreparedDomain::load(manifest, &error);
    QVERIFY2(domain, qPrintable(error));
    RunupScenarioOptions runup;
    runup.solverId = "coastal-structures-reference-cpu";
    runup.applicationOwnedOutput = true;
    runup.stepSeconds = .01; runup.steps = 4;
    auto scenario = domain->buildRunupConfiguration(runup, &error);
    QVERIFY2(scenario, qPrintable(error));
    auto solver = scenario->value("solver").toObject();
    solver.insert("id", "sdk-example-v3");
    solver.insert("version", "1.0.0");
    scenario->insert("solver", solver);
    options.canonicalConfigPath = root.filePath("scenario.json");
    QVERIFY(write(options.canonicalConfigPath, QJsonDocument(*scenario).toJson()));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V3);
    options.requiredSolverId = "sdk-example-v3";
    const auto empty = SolverModelPreflight::check(options);
    QVERIFY2(empty.ready, qPrintable(empty.error));
    QCOMPARE(empty.report.value("provider").toObject().value("abi_version").toInt(), 3);
    QCOMPARE(stageStatus(empty, "capabilities"), QStringLiteral("passed"));
    ModelDraft model;
    BuildingModel building;
    building.id = "house"; building.name = "House";
    building.horizontalCrs = "LOCAL_METRES"; building.verticalDatum = "MSL";
    building.baseElevation = -2; building.height = 10;
    building.footprint = {{3, 3}, {4, 3}, {4, 4}, {3, 4}};
    model.buildings = {building};
    options.modelDraft = model;
    const auto withBuilding = SolverModelPreflight::check(options);
    QVERIFY2(withBuilding.ready, qPrintable(withBuilding.error));
    const auto geometry = withBuilding.report.value("buildings").toObject();
    QCOMPARE(geometry.value("object_count").toInt(), 1);
    QCOMPARE(geometry.value("occupied_cells").toInt(), 1);
    QCOMPARE(geometry.value("face_count").toInt(), 4);
    QCOMPARE(geometry.value("geometry_sha256").toString().size(), 64);
    QCOMPARE(geometry.value("root_binding_sha256"), withBuilding.report.value("numerical").toObject().value("root_binding_sha256"));
    QVERIFY(!geometry.contains("objects"));
    QVERIFY(withBuilding.report.value("request_sha256") != empty.report.value("request_sha256"));
    options.modelDraft->buildings[0].horizontalCrs = "EPSG:4326";
    const auto mismatch = SolverModelPreflight::check(options);
    QVERIFY(!mismatch.ready);
    QCOMPARE(stageStatus(mismatch, "buildings"), QStringLiteral("failed"));
    options.modelDraft = model;
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2_ONLY);
    options.requiredSolverId = "sdk-example-v2";
    const auto v2 = SolverModelPreflight::check(options);
    QVERIFY(!v2.ready);
    QCOMPARE(stageStatus(v2, "capabilities"), QStringLiteral("failed"));
    QVERIFY(v2.error.contains("ABI v3"));
    QVERIFY(!providerLoadedHere(QString::fromUtf8(NSKTSH_TEST_SOLVER_V3)));
    QVERIFY(!QFile::exists(options.applicationDataDirectory));
    QVERIFY(!QFile::exists(options.packageDirectory));
}

void SolverModelPreflightTests::cancelledAndHangingInspectionAreBounded()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto options = optionsFor(root);
    QVERIFY(write(options.bathymetryPath, terrain()));
    LoadControl cancelled;
    cancelled.cancelled = [] { return true; };
    const auto before = SolverModelPreflight::check(options, cancelled);
    QVERIFY(before.cancelled);
    QVERIFY(!before.ready);
    QCOMPARE(stageStatus(before, "request"), QStringLiteral("cancelled"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_QUERY);
    options.requiredSolverId.clear();
    std::atomic_bool stop{false};
    LoadControl control;
    control.cancelled = [&] { return stop.load(); };
    std::thread requestCancel([&] { std::this_thread::sleep_for(std::chrono::milliseconds(250)); stop.store(true); });
    QElapsedTimer timer;
    timer.start();
    const auto during = SolverModelPreflight::check(options, control);
    requestCancel.join();
    QVERIFY(during.cancelled);
    QVERIFY(!during.ready);
    QVERIFY2(timer.elapsed() < 4000, qPrintable(QString::number(timer.elapsed())));
    QCOMPARE(stageStatus(during, "provider"), QStringLiteral("cancelled"));
    timer.restart();
    const auto deadline = SolverModelPreflight::check(options);
    QVERIFY(!deadline.ready);
    QVERIFY(!deadline.cancelled);
    QVERIFY2(deadline.error.contains("time", Qt::CaseInsensitive), qPrintable(deadline.error));
    QVERIFY2(timer.elapsed() >= 4500 && timer.elapsed() < 10000, qPrintable(QString::number(timer.elapsed())));
    QCOMPARE(stageStatus(deadline, "provider"), QStringLiteral("failed"));
    QVERIFY(!providerLoadedHere(options.libraryPath));
    QVERIFY(!QFile::exists(options.applicationDataDirectory));
    QVERIFY(!QFile::exists(options.packageDirectory));
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("SolverModelPreflight-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    SolverModelPreflightTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "SolverModelPreflightTests.moc"
