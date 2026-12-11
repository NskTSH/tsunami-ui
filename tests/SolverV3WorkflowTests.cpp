#include "model/ApplicationStateRepository.h"
#include "model/BuildingLoadSeries.h"
#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/ResultDataset.h"
#include "model/RunCatalog.h"
#include "model/RunSession.h"
#include "model/ScenarioDocument.h"
#include "model/SolverGridProvenance.h"
#include "model/SolverInputSnapshot.h"
#include "model/TerminalRunManifest.h"
#include "solver/PreparedBuildingGeometry.h"
#include "solver/PreparedSolverInput.h"
#include "solver/PreparedSolverPorts.h"
#include "solver/SolverLibrary.h"
#include "ui/BuildingEditor.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/SimulationRunnerWidget.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTextEdit>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>

#ifndef NSKTSH_TEST_SOLVER_V3
#error NSKTSH_TEST_SOLVER_V3 must identify the standalone ARTIFICIAL SDK v3 signal DLL
#endif
#ifndef NSKTSH_TEST_SOLVER_V2
#error NSKTSH_TEST_SOLVER_V2 must identify the SDK v2 DLL for missing-capability refusal
#endif
#ifndef NSKTSH_TEST_SOLVER_HOST
#error NSKTSH_TEST_SOLVER_HOST must identify the separately compiled application solver host
#endif

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{}; }
QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QString Text(nsktsh_solver_string_v1 value)
{ return QString::fromUtf8(value.data, static_cast<qsizetype>(value.size)); }
QByteArray Terrain()
{
    QByteArray bytes("ncols 8\nnrows 8\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n");
    for (int row = 0; row < 8; ++row) bytes += "-2 -2 -2 -2 -2 -2 -2 -2\n";
    return bytes;
}
struct Fixture {
    QString source, scenario;
    ModelDraft draft;
    RunProfile profile;
};
std::optional<Fixture> MakeFixture(const QString& root, quint64 interval, QString* error)
{
    Fixture fixture;
    fixture.source = QDir(root).filePath(QStringLiteral("source.asc"));
    fixture.scenario = QDir(root).filePath(QStringLiteral("sdk-v3-signal.json"));
    const auto bytes = Terrain();
    if (!Write(fixture.source, bytes)) return {};
    // A generic application-owned canonical scenario. No prepared-domain
    // builder, simulator executable, physical source or numerical DLL is used.
    auto configuration = ScenarioDocument::newCoastalConfiguration();
    configuration.insert("solver", QJsonObject{{"id", "sdk-example-v3"}, {"version", "1.0.0"}, {"options", QJsonObject{}}});
    configuration.insert("time", QJsonObject{{"step_seconds", .25}, {"steps", 5}, {"horizon_seconds", 1.25}});
    configuration.insert("grid", QJsonObject{{"rows", 8}, {"columns", 8}, {"generation_model", "input"},
        {"x", QJsonObject{{"spacing_model", "constant"}, {"step", 5}}},
        {"y", QJsonObject{{"spacing_model", "constant"}, {"step", 5}}},
        {"registration", QJsonObject{{"model", "axis_aligned_cell_center_v1"}, {"first_cell_center_x", 102.5}, {"first_cell_center_y", 202.5}}}});
    const QJsonObject asset{{"role", "topobathymetry"}, {"path", fixture.source}, {"sha256", Hash(bytes)}};
    configuration.insert("inputs", QJsonArray{asset});
    auto coastal = configuration.value("coastal_data").toObject();
    coastal.insert("horizontal_crs", "EPSG:32654"); coastal.insert("vertical_datum", "MSL");
    auto raster = coastal.value("topobathymetry").toObject();
    raster.insert("asset", asset); raster.insert("resolution_x", 5); raster.insert("resolution_y", 5);
    coastal.insert("topobathymetry", raster); configuration.insert("coastal_data", coastal);
    auto bathymetry = configuration.value("bathymetry").toObject();
    bathymetry.insert("minimum_calculation_depth", 0); configuration.insert("bathymetry", bathymetry);
    auto output = configuration.value("output").toObject();
    output.insert("snapshot_interval_steps", static_cast<qint64>(interval));
    output.insert("save_velocities", false); output.insert("save_bathymetry", true);
    output.insert("checkpoints_enabled", false); output.insert("checkpoint_interval_seconds", 0);
    output.insert("gauges", QJsonArray{}); configuration.insert("output", output);
    if (!Write(fixture.scenario, QJsonDocument(configuration).toJson())) return {};
    ScenarioDocument accepted;
    if (!accepted.load(fixture.scenario, error)) return {};
    BuildingModel first;
    first.id = "signal-a"; first.name = "ARTIFICIAL signal object A";
    first.horizontalCrs = "EPSG:32654"; first.verticalDatum = "MSL";
    first.baseElevation = -2; first.height = 12;
    first.footprint = {{115, 215}, {120, 215}, {120, 220}, {115, 220}};
    BuildingModel second = first;
    second.id = "signal-b"; second.name = "ARTIFICIAL signal object B";
    second.footprint = {{125, 215}, {130, 215}, {130, 220}, {125, 220}};
    fixture.draft.buildings = {first, second};
    fixture.draft.rfProfile.applicationBasis = "ARTIFICIAL SDK API conformance fixture; no physical or RF validation.";
    if (!fixture.draft.validate(error)) return {};
    fixture.profile.engine = RunEngine::SolverLibrary; fixture.profile.inputMode = RunInputMode::CanonicalConfig;
    fixture.profile.canonicalConfigPath = fixture.scenario; fixture.profile.solverLibraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V3);
    fixture.profile.solverId = "sdk-example-v3"; fixture.profile.solverVersion = "1.0.0";
    fixture.profile.executionMode = "developer"; fixture.profile.snapshotIntervalSteps = interval;
    fixture.profile.saveVelocities = false; fixture.profile.checkpointsEnabled = false;
    return fixture;
}
QString ResultPackage(const Project& project)
{
    for (const auto& layer : project.layers())
        if (layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) return layer.sourcePath;
    return {};
}
QListWidgetItem* HistoryItem(QListWidget* list, const QString& key)
{
    if (list) for (int row = 0; row < list->count(); ++row)
        if (list->item(row)->data(Qt::UserRole + 2).toString() == key) return list->item(row);
    return nullptr;
}
struct RestoreFile {
    QString path; QByteArray bytes;
    ~RestoreFile() { if (!path.isEmpty()) (void)Write(path, bytes); }
};
struct Signals {
    QList<quint64> rasterSteps, loadSteps;
    QList<QList<double>> loads;
    bool cancel = false;
    bool rejectLoad = false;
    QString log;
};
int32_t NSKTSH_SOLVER_CALL Cancel(void* user) { return static_cast<Signals*>(user)->cancel ? 1 : 0; }
int32_t NSKTSH_SOLVER_CALL Progress(void*, uint64_t, uint64_t, double) { return 1; }
int32_t NSKTSH_SOLVER_CALL Frame(void* user, const nsktsh_solver_frame_v1* frame)
{ static_cast<Signals*>(user)->rasterSteps.append(frame->timestep); return 1; }
int32_t NSKTSH_SOLVER_CALL Load(void* user, const nsktsh_solver_object_load_sample_v3* sample)
{
    auto& captured = *static_cast<Signals*>(user);
    if (captured.rejectLoad) return 0;
    captured.loadSteps.append(sample->completed_step);
    QList<double> values;
    for (quint64 index = 0; index < sample->object_count * 6; ++index) values.append(sample->values[index]);
    captured.loads.append(values); return 1;
}
void NSKTSH_SOLVER_CALL Log(void* user, nsktsh_solver_string_v1 message)
{ static_cast<Signals*>(user)->log += Text(message); }
nsktsh_solver_host_v3 Host(Signals& captured)
{
    nsktsh_solver_host_v3 host{}; host.abi_version = NSKTSH_SOLVER_ABI_V3; host.struct_size = sizeof(host);
    host.base.abi_version = NSKTSH_SOLVER_ABI_V2; host.base.struct_size = sizeof(host.base);
    host.base.common.abi_version = NSKTSH_SOLVER_ABI_V1; host.base.common.struct_size = sizeof(host.base.common);
    host.base.common.user = &captured; host.base.common.is_cancelled = Cancel; host.base.common.progress = Progress;
    host.base.common.frame = Frame; host.base.common.log = Log; host.object_load_sample = Load; return host;
}
}

class SolverV3WorkflowTests final : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void independentDescriptorAndArtificialCadences_data();
    void independentDescriptorAndArtificialCadences();
    void mainWindowRunOwnsV3InputsSavesAndRepeats();
    void missingLibraryAndCapabilitiesAreVisible_data();
    void missingLibraryAndCapabilitiesAreVisible();
};

void SolverV3WorkflowTests::independentDescriptorAndArtificialCadences_data()
{
    QTest::addColumn<quint64>("rasterInterval"); QTest::addColumn<quint64>("loadInterval");
    QTest::newRow("independent-intervals") << quint64{2} << quint64{3};
    QTest::newRow("final-only") << quint64{0} << quint64{0};
}
void SolverV3WorkflowTests::independentDescriptorAndArtificialCadences()
{
    QFETCH(quint64, rasterInterval); QFETCH(quint64, loadInterval);
    QTemporaryDir root; QString error;
    const auto fixture = MakeFixture(root.path(), rasterInterval, &error); QVERIFY2(fixture, qPrintable(error));
    const auto prepared = PreparedSolverInput::prepare({}, fixture->source, fixture->scenario, &error); QVERIFY2(prepared, qPrintable(error));
    const auto ports = PreparedSolverPorts::prepare(*prepared, {}, fixture->profile, &error); QVERIFY2(ports, qPrintable(error));
    const auto geometry = PreparedBuildingGeometry::prepare(fixture->draft, *prepared, &error); QVERIFY2(geometry, qPrintable(error));
    nsktsh_solver_input_v3 input{}; input.abi_version = NSKTSH_SOLVER_ABI_V3; input.struct_size = sizeof(input);
    input.base = ports->abi(); input.structures = geometry->abi(); input.structures.sample_interval_steps = loadInterval;
    const auto library = SolverLibrary::load(QString::fromUtf8(NSKTSH_TEST_SOLVER_V3), &error, "sdk-example-v3"); QVERIFY2(library, qPrintable(error));
    QVERIFY(library->supportsV3()); QVERIFY(!library->supportsV2());
    QVERIFY(library->displayName().contains("ARTIFICIAL TEST SIGNAL"));
    QVERIFY(library->displayName().contains("no physical model"));
    QVERIFY2(library->validateCapabilities(input, &error), qPrintable(error));
    Signals captured; const auto host = Host(captured);
    QCOMPARE(library->solve(input, host, &error), NSKTSH_SOLVER_OK);
    QCOMPARE(captured.rasterSteps, rasterInterval ? QList<quint64>({0, 2, 4, 5}) : QList<quint64>({5}));
    QCOMPARE(captured.loadSteps, loadInterval ? QList<quint64>({0, 3, 5}) : QList<quint64>({5}));
    QVERIFY(captured.log.contains("NO PHYSICAL MODEL"));
    for (qsizetype sample = 0; sample < captured.loadSteps.size(); ++sample) {
        const auto step = captured.loadSteps[sample]; QCOMPARE(captured.loads[sample].size(), qsizetype{12});
        QCOMPARE(captured.loads[sample][0], 1000.125 + static_cast<double>(step));
        QCOMPARE(captured.loads[sample][6], 2000.125 + static_cast<double>(step));
        QCOMPARE(captured.loads[sample][2], 0.0); QCOMPARE(captured.loads[sample][8], 0.0);
    }
    captured.cancel = true;
    QCOMPARE(library->solve(input, host, &error), NSKTSH_SOLVER_CANCELLED);
    captured.cancel = false; captured.rejectLoad = true;
    QCOMPARE(library->solve(input, host, &error), NSKTSH_SOLVER_CANCELLED);
}

void SolverV3WorkflowTests::mainWindowRunOwnsV3InputsSavesAndRepeats()
{
    QTemporaryDir root; QString error;
    QVERIFY(QFileInfo::exists(QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST)));
    const auto fixture = MakeFixture(root.path(), 2, &error); QVERIFY2(fixture, qPrintable(error));
    auto project = QSharedPointer<Project>::create();
    project->setBathymetryPath(fixture->source);
    QVERIFY2(project->gridDataset()->loadASC(fixture->source, &error), qPrintable(error));
    QVERIFY2(project->setModelDraft(fixture->draft, &error), qPrintable(error));
    QVERIFY2(project->setRunProfile(fixture->profile, &error), qPrintable(error));
    auto window = std::make_unique<MainWindow>(project, QString(), nullptr, retirement_.coordinator());
    auto* runner = window->findChild<SimulationRunnerWidget*>(); auto* editor = window->findChild<BuildingEditor*>();
    QVERIFY(runner && editor);
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton"); QVERIFY(launch);
    QTRY_VERIFY_WITH_TIMEOUT(launch->isEnabled(), 15000);
    editor->findChild<QLineEdit*>("building_name")->setText("Recorded ARTIFICIAL SDK v3 object");
    QVERIFY(editor->hasPendingEdits());
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    launch->click(); QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 30000);
    QVERIFY2(completion.first().first().toBool(), qPrintable(runner->runSession()->log()));
    QVERIFY(runner->runSession()->log().contains("ARTIFICIAL TEST SIGNAL"));
    QVERIFY(!editor->hasPendingEdits());
    const QString runId = completion.first().at(2).toString(), package = completion.first().at(1).toString();
    const auto recorded = project->modelDraft().toJson();
    ResultDataset result; QVERIFY2(result.loadRunPackage(package, runId, &error), qPrintable(error));
    const auto loads = result.buildingLoads(); QVERIFY(loads && loads->isLoaded());
    QCOMPARE(loads->objectIds(), QStringList({"signal-a", "signal-b"}));
    QCOMPARE(loads->method(), QStringLiteral("hydrostatic_exterior_pressure_v1")); // Typed API label only, artificial fixture values.
    QCOMPARE(loads->completedSteps(), QList<quint64>({0, 2, 4, 5}));
    QCOMPARE(loads->timeSeconds(), QList<double>({0, .5, 1, 1.25}));
    const auto fx = loads->values("signal-a", BuildingLoadComponent::ForceX);
    QCOMPARE(fx, QList<double>({1000.125, 1002.125, 1004.125, 1005.125}));
    QCOMPARE(loads->values("signal-b", BuildingLoadComponent::ForceX), QList<double>({2000.125, 2002.125, 2004.125, 2005.125}));
    QCOMPARE(loads->values("signal-a", BuildingLoadComponent::ForceZ), QList<double>({0, 0, 0, 0}));
    QCOMPARE(loads->values("signal-a", BuildingLoadComponent::MomentZ), QList<double>({5001, 5011, 5021, 5026}));
    QCOMPARE(result.frame(0)->value(0, 0), .125); QCOMPARE(result.frame(5)->value(0, 0), 5.125);
    const auto originalGeometry = loads->objectMetadata("signal-a");
    QVERIFY(result.gridProvenance() && result.gridProvenance()->validMask());

    const auto entries = RunCatalog::scan(ApplicationStoragePaths::standard().durableRoot);
    const auto found = std::find_if(entries.cbegin(), entries.cend(), [&](const auto& entry) { return entry.selectionKey() == "dll:" + runId; });
    QVERIFY(found != entries.cend() && found->solverJob && found->state == RunCatalogState::Completed);
    const auto jobDirectory = found->solverJob->jobDirectory;
    const auto snapshot = SolverInputSnapshot::load(QDir(jobDirectory).filePath("prepared-input"), &error); QVERIFY2(snapshot, qPrintable(error));
    const auto request = SolverInputSnapshot::load(QDir(jobDirectory).filePath("prepared-request"), &error); QVERIFY2(request, qPrintable(error));
    QVERIFY(snapshot->abiV3() && request->abiV3());
    QCOMPARE(snapshot->abiV3()->structures.object_count, uint64_t{2});
    QCOMPARE(snapshot->abi().grids[0].depth[0], 2.0);
    QCOMPARE(snapshot->abiV3()->structures.objects[0].top_elevation, 10.0);
    const auto geometryHash = Text(snapshot->abiV3()->structures.geometry_sha256);
    QCOMPARE(geometryHash, originalGeometry.value("geometry_sha256").toString());
    QCOMPARE(Text(request->abiV3()->structures.geometry_sha256), geometryHash);
    QCOMPARE(SolverStructuresGeometrySha256(snapshot->abi().grids[0], snapshot->abiV3()->structures, "EPSG:32654", "MSL", &error), geometryHash);
    const auto* viewer = window->findChild<GridViewerWidget*>(); QVERIFY(viewer);
    QTRY_VERIFY_WITH_TIMEOUT(viewer->activeResultDataset() && viewer->activeResultDataset()->runId() == runId, 15000);
    const QString portablePath = root.filePath("sdk-v3-portable.tsunamiproj");
    QVERIFY2(project->saveProject(portablePath, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    editor->findChild<QLineEdit*>("building_height")->setText("20");
    QVERIFY2(editor->commitPendingEdits(&error), qPrintable(error));
    QCOMPARE(loads->objectMetadata("signal-a"), originalGeometry);
    QCOMPARE(snapshot->abiV3()->structures.objects[0].top_elevation, 10.0);
    // The live inspector may still hold the original terrain open on Windows.
    window.reset();
    project.reset();
    QVERIFY2(retirement_.drainRetired(&error), qPrintable(error));
    QFile source(fixture->source);
    QFile scenario(fixture->scenario);
    QVERIFY2(source.remove(), qPrintable(source.errorString()));
    QVERIFY2(scenario.remove(), qPrintable(scenario.errorString()));

    SimulationRunnerWidget cold;
    auto* history = cold.findChild<QListWidget*>("runHistoryList");QVERIFY(history);
    QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(history,"dll:"+runId),10000);auto* item=HistoryItem(history,"dll:"+runId);
    QVERIFY(item); history->setCurrentItem(item);
    auto* repeatButton = cold.findChild<QPushButton*>("repeatRunButton"); QVERIFY(repeatButton && repeatButton->isEnabled());
    auto repeated = QSharedPointer<Project>::create(); bool adopted = false; QString lineage;
    connect(&cold, &SimulationRunnerWidget::solverRunDraftRequested, &cold, [&](ProjectStorageDocument storage, const QString& source) {
        lineage = source; adopted = repeated->adoptProjectDraft(std::move(storage), &error);
    });
    QSignalSpy restoration(&cold, &SimulationRunnerWidget::historyOperationFinished);
    repeatButton->click(); QTRY_COMPARE_WITH_TIMEOUT(restoration.count(), 1, 30000);
    QVERIFY2(restoration.first().first().toBool(), qPrintable(cold.findChild<QTextEdit*>("runPreflightDiagnostics")->toPlainText()));
    QVERIFY2(adopted, qPrintable(error)); QCOMPARE(lineage, "dll:" + runId);
    QCOMPARE(repeated->modelDraft().toJson().value("buildings"), recorded.value("buildings"));
    QCOMPARE(repeated->modelDraft().toJson().value("rf_profile"), recorded.value("rf_profile"));
    QVERIFY(repeated->isDirty() && repeated->projectFilePath().isEmpty());
    MainWindow repeatedWindow(repeated, {}, nullptr, retirement_.coordinator());
    auto* repeatedRunner = repeatedWindow.findChild<SimulationRunnerWidget*>(); QVERIFY(repeatedRunner);
    repeatedRunner->setRepeatedFrom(lineage);
    auto* repeatedLaunch = repeatedRunner->findChild<QPushButton*>("launchSimulationButton"); QVERIFY(repeatedLaunch);
    QTRY_VERIFY_WITH_TIMEOUT(repeatedLaunch->isEnabled(), 15000);
    QSignalSpy repeatedCompletion(repeatedRunner, &SimulationRunnerWidget::simulationFinished);
    repeatedLaunch->click(); QTRY_COMPARE_WITH_TIMEOUT(repeatedCompletion.count(), 1, 30000);
    QVERIFY2(repeatedCompletion.first().first().toBool(), qPrintable(repeatedRunner->runSession()->log()));
    ResultDataset repeatedResult;
    QVERIFY2(repeatedResult.loadRunPackage(repeatedCompletion.first().at(1).toString(), repeatedCompletion.first().at(2).toString(), &error), qPrintable(error));
    QVERIFY(repeatedResult.buildingLoads());
    QCOMPARE(repeatedResult.buildingLoads()->values("signal-a", BuildingLoadComponent::ForceX), fx);
    QCOMPARE(repeatedResult.buildingLoads()->objectMetadata("signal-a"), originalGeometry);
    QCOMPARE(repeatedResult.gridProvenance()->gridIdentity(), result.gridProvenance()->gridIdentity());

    const auto manifest = TerminalRunManifest::load(package, runId); QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    const auto csv = manifest.artifactPath("building_load_timeseries"); QVERIFY(!csv.isEmpty());
    RestoreFile restore{csv, Read(csv)}; QVERIFY(!restore.bytes.isEmpty()); QVERIFY(QFile::remove(csv));
    ResultDataset unavailable; QVERIFY(!unavailable.loadRunPackage(package, runId, &error));
    Project portable; QVERIFY2(portable.loadProject(portablePath, &error), qPrintable(error));
    const auto portablePackage = ResultPackage(portable); QVERIFY(!portablePackage.isEmpty() && portablePackage != package);
    QVERIFY(portablePackage.startsWith(portable.embeddedAssetDirectory() + '/'));
    ResultDataset reopened; QVERIFY2(reopened.loadRunPackage(portablePackage, runId, &error), qPrintable(error));
    QVERIFY(reopened.buildingLoads());
    QCOMPARE(reopened.buildingLoads()->values("signal-a", BuildingLoadComponent::ForceX), fx);
    QCOMPARE(reopened.buildingLoads()->objectMetadata("signal-a"), originalGeometry);
    QCOMPARE(portable.modelDraft().toJson().value("buildings"), recorded.value("buildings"));
    QCOMPARE(portable.modelDraft().toJson().value("rf_profile"), recorded.value("rf_profile"));
}

void SolverV3WorkflowTests::missingLibraryAndCapabilitiesAreVisible_data()
{
    QTest::addColumn<bool>("missing"); QTest::newRow("missing-dll") << true; QTest::newRow("v2-missing-structures-capabilities") << false;
}
void SolverV3WorkflowTests::missingLibraryAndCapabilitiesAreVisible()
{
    QFETCH(bool, missing);
    QTemporaryDir root; QString error;
    auto fixture = MakeFixture(root.path(), 2, &error); QVERIFY2(fixture, qPrintable(error));
    if (missing) fixture->profile.solverLibraryPath = root.filePath("missing-sdk-v3.dll");
    else {
        fixture->profile.solverLibraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_V2); fixture->profile.solverId = "sdk-example-v2";
        auto configuration = QJsonDocument::fromJson(Read(fixture->scenario)).object();
        configuration.insert("solver", QJsonObject{{"id", "sdk-example-v2"}, {"version", "1.0.0"}, {"options", QJsonObject{}}});
        QVERIFY(Write(fixture->scenario, QJsonDocument(configuration).toJson()));
    }
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->setModelDraft(fixture->draft, &error)); QVERIFY(project->setRunProfile(fixture->profile, &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator()); auto* runner = window.findChild<SimulationRunnerWidget*>(); QVERIFY(runner);
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton"); QVERIFY(launch);
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    if (missing) {
        QVERIFY(!launch->isEnabled());
        QVERIFY2(launch->toolTip().contains("No compatible solver", Qt::CaseInsensitive), qPrintable(launch->toolTip()));
        const auto* status = runner->findChild<QLabel*>("simulationStatus"); QVERIFY(status);
        QVERIFY2(status->text().contains("No compatible solver", Qt::CaseInsensitive), qPrintable(status->text()));
        const auto historyKeys = [] {
            QStringList keys;
            for (const auto& entry : RunCatalog::scan(ApplicationStoragePaths::standard().durableRoot)) keys.append(entry.selectionKey());
            keys.sort(); return keys;
        };
        const auto previousHistory = historyKeys();
        const QDir packages(QDir(ApplicationStoragePaths::standard().durableRoot).filePath("runs"));
        const auto previousPackages = packages.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        launch->click();
        QCoreApplication::processEvents();
        QCOMPARE(completion.count(), 0);
        QVERIFY(!runner->hasActiveRun());
        QCOMPARE(runner->runSession()->state(), RunSession::State::Idle);
        QVERIFY(runner->runSession()->outputDirectory().isEmpty());
        QCOMPARE(historyKeys(), previousHistory);
        QCOMPARE(QDir(packages.absolutePath()).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name), previousPackages);
        QCOMPARE(project->modelDraft().buildings.size(), 2);
        return;
    }
    QVERIFY(launch->isEnabled());
    launch->click(); QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 30000);
    QVERIFY(!completion.first().first().toBool());
    const auto log = runner->runSession()->log();
    QVERIFY2(log.contains("v3", Qt::CaseInsensitive) || log.contains("building", Qt::CaseInsensitive) || log.contains("capabil", Qt::CaseInsensitive), qPrintable(log));
    QVERIFY(!QFileInfo::exists(QDir(completion.first().at(1).toString()).filePath("run_manifest.json")));
    QCOMPARE(project->modelDraft().buildings.size(), 2);
}

int main(int argc, char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc, argv); application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings; if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("SolverV3Workflow-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    SolverV3WorkflowTests tests; return QTest::qExec(&tests, argc, argv);
}
#include "SolverV3WorkflowTests.moc"
