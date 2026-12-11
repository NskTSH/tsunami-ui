#include "io/AsyncGridLoader.h"
#include "model/ApplicationStateRepository.h"
#include "model/GridDataset.h"
#include "model/LocalDomainPreparation.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/QtThreadRetirementGroup.h"
#include "model/RunCatalog.h"
#include "model/RunSession.h"
#include "model/RunnerProcessControl.h"
#include "model/ScenarioDocument.h"
#include "model/SolverRunStore.h"
#include "ui/AnalysisPanel.h"
#include "ui/BuildingEditor.h"
#include "ui/DataSourceInspector.h"
#include "ui/DomainBuilderWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/SimulationRunnerWidget.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDockWidget>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <memory>
#include <utility>

#ifndef NSKTSH_TEST_SOLVER_HOST
#error NSKTSH_TEST_SOLVER_HOST must identify the isolated application host
#endif

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{}; }
QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QByteArray DepthRows(int value)
{
    const auto cell = QByteArray::number(value);
    return ((cell + ' ').repeated(3) + cell + '\n').repeated(4);
}
QByteArray Asc()
{
    return QByteArray("ncols 8\nnrows 8\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n")
        + QByteArray("-2 -2 -2 -2 -2 -2 -2 -2\n").repeated(8);
}
RunProfile Profile(const QString& path = QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), const QString& id = QStringLiteral("sdk-example"))
{
    RunProfile profile;
    profile.solverLibraryPath = path; profile.solverId = id; profile.solverVersion = "1.0.0";
    profile.snapshotIntervalSteps = 1; profile.saveVelocities = false; profile.saveBathymetry = false;
    profile.checkpointsEnabled = false; profile.executionMode = "developer";
    profile.hardTimeoutSeconds = 30;
    return profile;
}
QStringList HistoryKeys()
{
    QStringList keys;
    for (const auto& entry : RunCatalog::scan(ApplicationStoragePaths::standard().durableRoot)) keys.append(entry.selectionKey());
    keys.sort(); return keys;
}
QString Stage(const QJsonObject& report, const QString& id)
{
    for (const auto& entry : report.value("stages").toArray())
        if (entry.toObject().value("id").toString() == id) return entry.toObject().value("status").toString();
    return {};
}
struct Fixture {
    QTemporaryDir root;
    QSharedPointer<Project> project = QSharedPointer<Project>::create();
    QString source, manifest;
    RasterImportOptions import;
    bool create(QString* error, bool registeredZ = false, bool prepared = false)
    {
        source = root.filePath(registeredZ ? "terrain.z" : "terrain.asc");
        if (!Write(source, registeredZ ? DepthRows(5) : Asc())) return false;
        if (registeredZ) {
            import.verticalConvention = "positive_down"; import.registrationEnabled = true;
            import.xllCorner = 100; import.yllCorner = 200; import.cellSize = 5;
            import.noDataEnabled = true; import.noDataValue = 9999;
        }
        DomainBuilderWidget defaults;
        auto draft = project->modelDraft(); draft.domainPreparation = defaults.draftState();
        draft.domainPreparation.insert("source_path", source);
        draft.domainPreparation.insert("output_directory", root.filePath("prepared"));
        draft.domainPreparation.insert("horizontal_crs", "LOCAL_METRES"); draft.domainPreparation.insert("vertical_datum", "MSL");
        draft.domainPreparation.insert("raster_import", import.toJson());
        if (prepared) {
            LocalDomainPreparationOptions options;
            options.inputPath = source; options.outputDirectory = root.filePath("prepared");
            options.horizontalCrs = "LOCAL_METRES"; options.verticalDatum = "MSL"; options.rasterImport = import;
            if (!LocalDomainPreparation::prepare(options, &manifest, error)) return false;
            draft.domainPreparation.insert("prepared_manifest_path", manifest);
        }
        project->setBathymetryPath(source);
        if (!project->gridDataset()->loadFile(source, error, {}, import) || !project->setModelDraft(draft, error)) return false;
        project->parameterSet()->setTimesteps(3); project->parameterSet()->setDeltaT(.25);
        project->parameterSet()->setDeltaXStep(registeredZ ? 5 : 1); project->parameterSet()->setDeltaYStep(registeredZ ? 5 : 1);
        return project->setRunProfile(Profile(), error);
    }
    bool canonical(const QString& library, const QString& id, bool buildings, QString* error)
    {
        auto configuration = ScenarioDocument::newCoastalConfiguration();
        configuration.insert("solver", QJsonObject{{"id", id}, {"version", "1.0.0"}, {"options", QJsonObject{}}});
        configuration.insert("time", QJsonObject{{"step_seconds", .25}, {"steps", 3}, {"horizon_seconds", .75}});
        configuration.insert("grid", QJsonObject{{"columns", 8}, {"rows", 8}, {"generation_model", "input"},
            {"x", QJsonObject{{"spacing_model", "constant"}, {"step", 1}}},
            {"y", QJsonObject{{"spacing_model", "constant"}, {"step", 1}}},
            {"registration", QJsonObject{{"model", "axis_aligned_cell_center_v1"}, {"first_cell_center_x", .5}, {"first_cell_center_y", .5}}}});
        const QJsonObject asset{{"role", "topobathymetry"}, {"path", source}, {"sha256", Hash(Read(source))}};
        configuration.insert("inputs", QJsonArray{asset});
        auto coastal = configuration.value("coastal_data").toObject();
        coastal.insert("horizontal_crs", "LOCAL_METRES"); coastal.insert("vertical_datum", "MSL");
        auto raster = coastal.value("topobathymetry").toObject(); raster.insert("asset", asset);
        raster.insert("resolution_x", 1); raster.insert("resolution_y", 1); coastal.insert("topobathymetry", raster);
        configuration.insert("coastal_data", coastal);
        auto bathymetry = configuration.value("bathymetry").toObject(); bathymetry.insert("minimum_calculation_depth", 0);
        configuration.insert("bathymetry", bathymetry);
        auto output = configuration.value("output").toObject();
        output.insert("save_velocities", false); output.insert("save_bathymetry", false); output.insert("snapshot_interval_steps", 1);
        output.insert("checkpoints_enabled", false); output.insert("checkpoint_interval_seconds", 0);
        configuration.insert("output", output);
        const auto path = root.filePath("scenario.json");
        if (!Write(path, QJsonDocument(configuration).toJson())) return false;
        ScenarioDocument accepted;
        if (!accepted.load(path, error)) return false;
        if (buildings) {
            auto draft = project->modelDraft();
            BuildingModel building;
            building.id = "preflight-building"; building.name = "ARTIFICIAL API test object";
            building.horizontalCrs = "LOCAL_METRES"; building.verticalDatum = "MSL";
            building.baseElevation = -2; building.height = 12;
            building.footprint = {{3, 3}, {5, 3}, {5, 5}, {3, 5}};
            draft.buildings = {building};
            if (!project->setModelDraft(draft, error)) return false;
        }
        auto profile = Profile(library, id); profile.inputMode = RunInputMode::CanonicalConfig; profile.canonicalConfigPath = path;
        return project->setRunProfile(profile, error);
    }
};
struct ModalReplies {
    QTimer timer;
    QElapsedTimer elapsed;
    QString replacement;
    int fileDialogs = 0, errors = 0;
    bool timedOut = false;
    explicit ModalReplies(QString path = {}) : replacement(std::move(path))
    {
        elapsed.start(); timer.setInterval(10);
        QObject::connect(&timer, &QTimer::timeout, &timer, [this] {
            auto* modal = QApplication::activeModalWidget();
            if (auto* dialog = qobject_cast<QFileDialog*>(modal); dialog && !replacement.isEmpty()) {
                ++fileDialogs; dialog->setDirectory(QFileInfo(replacement).absolutePath()); dialog->selectFile(replacement);
                QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
            } else if (auto* message = qobject_cast<QMessageBox*>(modal)) {
                ++errors; message->accept();
            }
            if (elapsed.elapsed() > 10000) {
                timedOut = true; if (auto* dialog = qobject_cast<QDialog*>(modal)) dialog->reject(); timer.stop();
            }
        });
        timer.start();
    }
};
}

class UiProductionWorkflowTests final : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void initTestCase();
    void sourceRepairUsesWindowActionAndPersistsBinding();
    void failedRepairPreservesPublicSourceAndRows();
    void siblingFormChangeRejectsQueuedRepairPublication();
    void isolatedLibraryChecksKeepUiResponsive_data();
    void isolatedLibraryChecksKeepUiResponsive();
    void modelCheckReportsActualInputWithoutHistory_data();
    void modelCheckReportsActualInputWithoutHistory();
    void knownCapabilityFailureBlocksRunBeforeHistory();
    void cancelledAndObsoleteModelChecksCannotAuthorizeRun();
    void closingHungSolverPreservesUnsavedProject();
    void workflowNavigationFitsDesktopAndRendersReviewableScreenshots();
};

void UiProductionWorkflowTests::initTestCase()
{
    for (const auto* path : {NSKTSH_TEST_SOLVER_HOST, NSKTSH_TEST_SOLVER_VALID, NSKTSH_TEST_SOLVER_V3,
            NSKTSH_TEST_SOLVER_HANG_QUERY, NSKTSH_TEST_SOLVER_CRASH_QUERY, NSKTSH_TEST_SOLVER_HANG_SOLVE})
        QVERIFY2(QFileInfo(QString::fromUtf8(path)).isFile(), path);
}

void UiProductionWorkflowTests::sourceRepairUsesWindowActionAndPersistsBinding()
{
    Fixture fixture; QString error;
    QVERIFY2(fixture.create(&error, true, true), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource(), 15000);
    const auto replacement = fixture.root.filePath("replacement.z");
    QVERIFY(Write(replacement, DepthRows(8)));
    ModalReplies replies(replacement);
    window.dataSourceInspector_->findChild<QPushButton*>("dataSourceRepair")->click();
    QVERIFY(replies.fileDialogs > 0); QVERIFY(!replies.timedOut);
    QTRY_VERIFY_WITH_TIMEOUT(!window.gridLoader_, 15000);
    QCOMPARE(replies.errors, 0);
    QCOMPARE(fixture.project->bathymetryPath(), replacement);
    QCOMPARE(fixture.project->modelDraft().domainPreparation.value("source_path").toString(), replacement);
    QVERIFY(fixture.project->modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
    QVERIFY(fixture.project->gridDataset()->rasterImportOptions() == fixture.import);
    QCOMPARE(fixture.project->gridDataset()->value(0, 0), 8.0);
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource(), 15000);
    QVERIFY(QFile::remove(fixture.manifest));
    const auto saved = fixture.root.filePath("repaired.tsunamiproj");
    QVERIFY2(fixture.project->saveProject(saved, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    Project restored;
    QVERIFY2(restored.loadProject(saved, &error), qPrintable(error));
    QCOMPARE(restored.bathymetryPath(), replacement);
    QVERIFY(restored.gridDataset()->rasterImportOptions() == fixture.import);
    QCOMPARE(restored.gridDataset()->value(0, 0), 8.0);
    QVERIFY(restored.modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
}

void UiProductionWorkflowTests::failedRepairPreservesPublicSourceAndRows()
{
    Fixture fixture; QString error;
    QVERIFY2(fixture.create(&error, true, true), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource(), 15000);
    const auto oldRows = fixture.project->gridDataset()->sharedData();
    const auto oldDraft = fixture.project->modelDraft().toJson();
    const auto invalid = fixture.root.filePath("invalid.z"); QVERIFY(Write(invalid, "invalid grid text\n"));
    ModalReplies replies;
    window.loadBathymetry(invalid, false, fixture.import, true);
    QTRY_VERIFY_WITH_TIMEOUT(!window.gridLoader_, 15000);
    QVERIFY(!replies.timedOut); QCOMPARE(replies.errors, 1);
    QCOMPARE(fixture.project->bathymetryPath(), fixture.source);
    QCOMPARE(fixture.project->modelDraft().toJson(), oldDraft);
    QVERIFY(fixture.project->gridDataset()->sharedData() == oldRows);
    QCOMPARE(fixture.project->gridDataset()->value(0, 0), 5.0);
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource(), 15000);
}

void UiProductionWorkflowTests::siblingFormChangeRejectsQueuedRepairPublication()
{
    Fixture fixture; QString error;
    QVERIFY2(fixture.create(&error, true, true), qPrintable(error));
    MainWindow first(fixture.project, {}, nullptr, retirement_.coordinator()), second(fixture.project, {}, nullptr, retirement_.coordinator());
    QTRY_VERIFY_WITH_TIMEOUT(first.dataSourceInspector_->verifiedDisplayedSource(), 15000);
    const auto originalRows = fixture.project->gridDataset()->sharedData();
    const auto replacement = fixture.root.filePath("replacement.z"); QVERIFY(Write(replacement, DepthRows(8)));
    ModalReplies replies;
    first.loadBathymetry(replacement, false, fixture.import, true);
    auto* loader = first.gridLoader_.data(); QVERIFY(loader);
    QSignalSpy loaded(loader, &AsyncGridLoader::loadFinished);
    // The Project I/O owner starts queued readers itself: issue the actual read
    // now and hold its real queued UI publication until after the competing edit.
    const auto io = fixture.project->ioRetirementGroup(); QVERIFY(io);
    io->poll(); QVERIFY(io->hasStarted(loader));
    QVERIFY(loader->wait(10000));
    QCOMPARE(loaded.count(), 0);
    QVERIFY(fixture.project->gridDataset()->sharedData() == originalRows);
    second.domainBuilder_->findChild<QLineEdit*>("domainHorizontalCrs")->setText("EPSG:32654");
    // A CRS change is a source interpretation change: it settles on the
    // authoring worker under an owner event loop, where the older queued repair
    // is delivered and must be refused instead of overtaking the newer edit.
    QVERIFY2(second.domainBuilder_->commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(fixture.project->modelDraft().domainPreparation.value("horizontal_crs").toString(), QStringLiteral("EPSG:32654"));
    const auto peerPublishedDomain = fixture.project->modelDraft().domainPreparation;
    QVERIFY(peerPublishedDomain.value("prepared_manifest_path").toString().isEmpty());
    // A real owner-thread event loop for anything still queued. The expected
    // warning opens a nested modal loop; manual sendPostedEvents at loop level
    // zero can deleteLater the emitter before later observers run.
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
    QVERIFY(!loaded.first().first().toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!first.gridLoader_, 10000);
    QVERIFY(!first.gridLoader_); QVERIFY(!replies.timedOut);
    QCOMPARE(fixture.project->bathymetryPath(), fixture.source);
    QCOMPARE(fixture.project->modelDraft().domainPreparation.value("source_path").toString(), fixture.source);
    QCOMPARE(fixture.project->modelDraft().domainPreparation.value("horizontal_crs").toString(), QStringLiteral("EPSG:32654"));
    QCOMPARE(fixture.project->modelDraft().domainPreparation, peerPublishedDomain);
    QVERIFY(fixture.project->gridDataset()->sharedData() == originalRows);
    QCOMPARE(fixture.project->gridDataset()->value(0, 0), 5.0);
}

void UiProductionWorkflowTests::isolatedLibraryChecksKeepUiResponsive_data()
{
    QTest::addColumn<QString>("library"); QTest::addColumn<bool>("cancel");
    QTest::newRow("fatal-query") << QString::fromUtf8(NSKTSH_TEST_SOLVER_CRASH_QUERY) << false;
    QTest::newRow("unresponsive-query-cancel") << QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_QUERY) << true;
}
void UiProductionWorkflowTests::isolatedLibraryChecksKeepUiResponsive()
{
    QFETCH(QString, library); QFETCH(bool, cancel);
    Fixture fixture; QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource() && !window.dataSourceInspector_->isBusy(), 15000);
    auto* runner = window.simRunner_;
    const auto history = HistoryKeys();
    int heartbeats = 0; QTimer heartbeat; heartbeat.setInterval(10);
    connect(&heartbeat, &QTimer::timeout, &window, [&] { ++heartbeats; }); heartbeat.start();
    QSignalSpy inspected(runner, &SimulationRunnerWidget::solverInspectionFinished);
    QVERIFY2(runner->setSolverLibraryPath(library, true, &error), qPrintable(error));
    QVERIFY(runner->hasActiveRun());
    if (cancel) {
        QTRY_VERIFY_WITH_TIMEOUT(heartbeats >= 10, 3000);
        QVERIFY(runner->hasActiveRun());
        runner->findChild<QPushButton*>("cancelSimulationButton")->click();
    }
    QTRY_COMPARE_WITH_TIMEOUT(inspected.count(), 1, 10000);
    QVERIFY(!inspected.first().first().toBool()); QVERIFY(!inspected.first().at(1).toString().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(heartbeats >= 5, 3000);
    QVERIFY(!runner->hasActiveRun()); QCOMPARE(HistoryKeys(), history);
    QVERIFY2(runner->setSolverLibraryPath(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), true, &error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(inspected.count(), 2, 10000);
    QVERIFY2(inspected.last().first().toBool(), qPrintable(inspected.last().at(1).toString()));
    QCOMPARE(runner->runProfile().solverId, QStringLiteral("sdk-example"));
    QSignalSpy finished(runner, &SimulationRunnerWidget::simulationFinished);
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton"); QVERIFY(launch->isEnabled());
    launch->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
    QVERIFY2(finished.first().first().toBool(), qPrintable(runner->runSession()->log()));
    QVERIFY(heartbeats >= 10);
    const auto key = "dll:" + finished.first().at(2).toString();
    QVERIFY(HistoryKeys().contains(key));
}

void UiProductionWorkflowTests::modelCheckReportsActualInputWithoutHistory_data()
{
    QTest::addColumn<bool>("v3");
    QTest::newRow("sdk-v1-grid") << false;
    QTest::newRow("sdk-v3-building") << true;
}
void UiProductionWorkflowTests::modelCheckReportsActualInputWithoutHistory()
{
    QFETCH(bool, v3);
    Fixture fixture; QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    if (v3) QVERIFY2(fixture.canonical(QString::fromUtf8(NSKTSH_TEST_SOLVER_V3), "sdk-example-v3", true, &error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource() && !window.dataSourceInspector_->isBusy(), 15000);
    auto* runner = window.simRunner_;
    const auto history = HistoryKeys();
    QSignalSpy checked(runner, &SimulationRunnerWidget::modelCheckFinished);
    auto* check = runner->findChild<QPushButton*>("checkModelSolverButton"); QVERIFY(check && check->isEnabled());
    check->click(); QVERIFY(runner->isModelCheckBusy());
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 15000);
    QVERIFY2(checked.first().first().toBool(), qPrintable(checked.first().at(1).toString()));
    const auto report = runner->modelCheckReport();
    QVERIFY(report.value("ready").toBool()); QVERIFY(report.value("advisory").toBool());
    QVERIFY(!report.value("writes_history_or_results").toBool(true));
    QCOMPARE(report.value("request_sha256").toString().size(), 64);
    const auto numerical = report.value("numerical").toObject();
    QCOMPARE(numerical.value("grid_cells").toString(), QStringLiteral("64"));
    QCOMPARE(numerical.value("root_numeric_sha256").toString().size(), 64);
    QCOMPARE(numerical.value("numeric_sha256").toString().size(), 64);
    QCOMPARE(report.value("provider").toObject().value("abi_version").toInt(), v3 ? 3 : 1);
    QVERIFY(report.value("provider").toObject().value("isolated_inspection").toBool());
    QCOMPARE(Stage(report, "numerical_input"), QStringLiteral("passed"));
    QCOMPARE(Stage(report, "buildings"), QStringLiteral("passed"));
    QCOMPARE(Stage(report, "capabilities"), QStringLiteral("passed"));
    auto* tree = runner->findChild<QTreeWidget*>("modelSolverPreflightReport");
    QVERIFY(tree && tree->topLevelItemCount() == 6);
    if (v3) {
        QCOMPARE(report.value("buildings").toObject().value("geometry_sha256").toString().size(), 64);
        QCOMPARE(numerical.value("root_binding_sha256").toString().size(), 64);
    }
    QCOMPARE(HistoryKeys(), history);
    auto profile = fixture.project->runProfile(); profile.maximumMemoryBytes /= 2;
    QVERIFY(fixture.project->setRunProfile(profile, &error));
    QVERIFY(runner->modelCheckReport().isEmpty());
    check->click(); QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 2, 15000);
    QVERIFY2(checked.last().first().toBool(), qPrintable(checked.last().at(1).toString()));
    QVERIFY(runner->modelCheckReport().value("request_sha256") != report.value("request_sha256"));
    fixture.project->parameterSet()->setDeltaT(.125);
    QVERIFY(runner->modelCheckReport().isEmpty());
    check->click(); QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 3, 15000);
    QVERIFY2(checked.last().first().toBool(), qPrintable(checked.last().at(1).toString()));
    auto draft = fixture.project->modelDraft(); draft.rfProfile.notes = "New authoring revision invalidates advisory admission";
    QVERIFY(fixture.project->setModelDraft(draft, &error));
    QVERIFY(runner->modelCheckReport().isEmpty()); QCOMPARE(HistoryKeys(), history);
}

void UiProductionWorkflowTests::knownCapabilityFailureBlocksRunBeforeHistory()
{
    Fixture fixture; QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    QVERIFY2(fixture.canonical(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), "sdk-example", true, &error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource() && !window.dataSourceInspector_->isBusy(), 15000);
    const auto history = HistoryKeys();
    auto* runner = window.simRunner_;
    QSignalSpy checked(runner, &SimulationRunnerWidget::modelCheckFinished);
    runner->findChild<QPushButton*>("checkModelSolverButton")->click();
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 15000);
    QVERIFY(!checked.first().first().toBool());
    QCOMPARE(Stage(runner->modelCheckReport(), "buildings"), QStringLiteral("passed"));
    QCOMPARE(Stage(runner->modelCheckReport(), "capabilities"), QStringLiteral("failed"));
    QVERIFY(runner->modelCheckReport().value("error").toString().contains("ABI v3"));
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton"); QVERIFY(!launch->isEnabled());
    QVERIFY(launch->toolTip().contains("ABI v3"));
    QSignalSpy finished(runner, &SimulationRunnerWidget::simulationFinished);
    runner->launch();
    QVERIFY(!runner->hasActiveRun()); QCOMPARE(finished.count(), 0); QCOMPARE(HistoryKeys(), history);
}

void UiProductionWorkflowTests::cancelledAndObsoleteModelChecksCannotAuthorizeRun()
{
    Fixture fixture; QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    QVERIFY(fixture.project->setRunProfile(Profile(QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_QUERY)), &error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource() && !window.dataSourceInspector_->isBusy(), 15000);
    auto* runner = window.simRunner_;
    const auto history = HistoryKeys();
    QSignalSpy checked(runner, &SimulationRunnerWidget::modelCheckFinished);
    int beats = 0; QTimer heartbeat; heartbeat.setInterval(10);
    connect(&heartbeat, &QTimer::timeout, &window, [&] { ++beats; }); heartbeat.start();
    runner->checkModel(); QTRY_VERIFY_WITH_TIMEOUT(beats >= 10, 3000);
    QVERIFY(runner->isModelCheckBusy());
    fixture.project->parameterSet()->setTimesteps(4);
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 10000);
    QVERIFY(!checked.first().first().toBool()); QVERIFY(checked.first().at(1).toString().contains("obsolete"));
    QVERIFY(runner->modelCheckReport().isEmpty());
    runner->checkModel(); QVERIFY(runner->isModelCheckBusy());
    runner->findChild<QPushButton*>("cancelSimulationButton")->click();
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 2, 10000);
    QVERIFY(!checked.last().first().toBool()); QVERIFY(runner->modelCheckReport().value("cancelled").toBool());
    QVERIFY(fixture.project->setRunProfile(Profile(), &error));
    runner->checkModel(); QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 3, 15000);
    QVERIFY2(checked.last().first().toBool(), qPrintable(checked.last().at(1).toString()));
    QCOMPARE(HistoryKeys(), history); QVERIFY(beats >= 10);
}

void UiProductionWorkflowTests::closingHungSolverPreservesUnsavedProject()
{
    Fixture fixture; QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    QVERIFY(fixture.project->setRunProfile(Profile(QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE), "hang-solve"), &error));
    fixture.project->setName("Unsaved edits must survive host cancellation");
    UiRetirementObservedWindow window(fixture.project, {}, nullptr, retirement_.coordinator()); window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource() && !window.dataSourceInspector_->isBusy(), 15000);
    const auto draft = fixture.project->modelDraft().toJson();
    const auto parameters = fixture.project->parameterSet()->toSnapshot();
    auto* runner = window.simRunner_;
    QSignalSpy finished(runner, &SimulationRunnerWidget::simulationFinished);
    runner->findChild<QPushButton*>("launchSimulationButton")->click();
    QTRY_COMPARE_WITH_TIMEOUT(runner->runSession()->state(), RunSession::State::Running, 20000);
    int stopQuestions = 0, saveQuestions = 0;
    bool modalTimeout = false;
    QElapsedTimer closeClock; closeClock.start();
    QTimer respond; respond.setInterval(10);
    connect(&respond, &QTimer::timeout, &window, [&] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            if (closeClock.elapsed() > 10000) { modalTimeout = true; message->reject(); respond.stop(); return; }
            for (auto* button : message->buttons()) if (button->text() == "Cancel Run and Close") { ++stopQuestions; button->click(); return; }
            if (auto* cancel = message->button(QMessageBox::Cancel)) { ++saveQuestions; cancel->click(); }
        }
    });
    respond.start();
    QVERIFY(!window.close());
    QCOMPARE(window.acceptedCloseCount(), 0);
    QVERIFY(fixture.project->ioRetirementGroup()->isAdmissionOpen());
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(saveQuestions > 0, 5000);
    respond.stop();
    QVERIFY(!modalTimeout);
    QVERIFY(stopQuestions > 0); QVERIFY(window.isVisible());
    QVERIFY(!finished.first().first().toBool());
    QCOMPARE(runner->runSession()->state(), RunSession::State::Cancelled);
    QVERIFY(!runner->hasActiveRun());
    QCOMPARE(fixture.project->modelDraft().toJson(), draft);
    QCOMPARE(fixture.project->parameterSet()->toSnapshot(), parameters);
    QCOMPARE(fixture.project->bathymetryPath(), fixture.source);
    QVERIFY(fixture.project->isDirty()); QVERIFY(fixture.project->projectFilePath().isEmpty());
    const auto job = QDir(ApplicationStoragePaths::standard().durableRoot).filePath("solver-jobs/" + finished.first().at(2).toString());
    const auto record = SolverRunStore::readSummary(job);
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("cancelled"));
    QVERIFY(record.owner); QVERIFY(record.owner->processId != static_cast<quint64>(QCoreApplication::applicationPid()));
    QVERIFY(!RunnerProcessControl::isAlive(*record.owner));
    QVERIFY(!QFileInfo::exists(QDir(finished.first().at(1).toString()).filePath("run_manifest.json")));
}

void UiProductionWorkflowTests::workflowNavigationFitsDesktopAndRendersReviewableScreenshots()
{
    Fixture fixture; QString error;
    QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator());
    window.resize(1400, 900); window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.dataSourceInspector_->verifiedDisplayedSource() && !window.dataSourceInspector_->isBusy(), 15000);
    auto* toolbar = window.findChild<QToolBar*>("workflowToolbar");
    QVERIFY(toolbar); QCOMPARE(toolbar->actions().size(), 5);
    const auto reports = QDir(QCoreApplication::applicationDirPath()).filePath("test-reports/ui-production");
    QVERIFY(QDir().mkpath(reports));
    // Each step shows its object in the Properties panel or opens its tool at the bottom.
    const std::pair<const char*, QWidget*> steps[]{
        {"workflowData", window.dataSourceInspector_}, {"workflowBuild", window.domainBuilder_},
        {"workflowEdit", window.buildingEditor_}, {"workflowRun", window.simRunner_},
        {"workflowAnalyze", window.analysisPanel_}};
    QStringList layoutProblems;
    for (const auto& [name, panel] : steps) {
        auto* action = window.findChild<QAction*>(QString::fromLatin1(name));
        QVERIFY(action && panel);
        window.showProperties(MainWindow::PropertiesPage::Empty);
        window.simulationDock_->hide();
        window.analysisDock_->hide();
        QTRY_VERIFY(!panel->isVisible());
        action->trigger();
        QTRY_VERIFY(panel->isVisible() && !panel->visibleRegion().isEmpty());
        window.resize(1400, 900);
        QCoreApplication::processEvents();
        const auto screenshot = window.grab();
        QVERIFY(!screenshot.isNull());
        const auto path = QDir(reports).filePath(QString::fromLatin1(name) + ".png");
        QVERIFY2(screenshot.save(path, "PNG"), qPrintable(path));
        const auto minimum = window.minimumSizeHint();
        const auto diagnostic = QStringLiteral("%1: minimum %2x%3, actual %4x%5; screenshot %6")
            .arg(QString::fromLatin1(name)).arg(minimum.width()).arg(minimum.height())
            .arg(window.width()).arg(window.height()).arg(path);
        if (minimum.width() > 1400 || minimum.height() > 900) layoutProblems.append(diagnostic + QStringLiteral("; minimum exceeds desktop"));
        if (window.width() > 1400 || window.height() > 900) layoutProblems.append(diagnostic + QStringLiteral("; actual size exceeds desktop"));
        if (window.centralWidget()->width() < 120 || window.centralWidget()->height() < 120)
            layoutProblems.append(diagnostic + QStringLiteral("; central workspace is clipped"));
        auto* canvas = window.centralWidget()->findChild<QGraphicsView*>();
        QVERIFY(canvas);
        if (canvas->viewport()->width() < 120 || canvas->viewport()->height() < 120)
            layoutProblems.append(diagnostic + QStringLiteral("; map viewport %1x%2").arg(canvas->viewport()->width()).arg(canvas->viewport()->height()));
        auto* stepButton = toolbar->widgetForAction(action);
        QVERIFY(stepButton && stepButton->isVisible() && !stepButton->visibleRegion().isEmpty());
    }
    // Retain all five panel screenshots even if one layout violates the same
    // desktop/viewport bounds; the aggregate assertion is equally strict.
    QVERIFY2(layoutProblems.isEmpty(), qPrintable(layoutProblems.join(QLatin1Char('\n'))));
}

int main(int argc, char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc, argv); application.setQuitOnLastWindowClosed(false);
#ifdef Q_OS_WIN
    QApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
#endif
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("UiProductionWorkflow-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    UiProductionWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "UiProductionWorkflowTests.moc"
