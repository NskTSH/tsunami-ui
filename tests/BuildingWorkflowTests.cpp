#include "model/ApplicationStateRepository.h"
#include "model/BuildingLoadSeries.h"
#include "model/GridDataset.h"
#include "model/LocalDomainPreparation.h"
#include "model/ParameterSet.h"
#include "model/PreparedDomain.h"
#include "model/Project.h"
#include "model/ResultDataset.h"
#include "model/RunCatalog.h"
#include "model/RunSession.h"
#include "model/ScenarioDocument.h"
#include "model/TerminalRunManifest.h"
#include "ui/AnalysisPanel.h"
#include "ui/BuildingEditor.h"
#include "ui/BuildingLoadPanel.h"
#include "ui/BuildingMapController.h"
#include "ui/BuildingMapTools.h"
#include "solver/PreparedBuildingGeometry.h"
#include "solver/PreparedSolverInput.h"
#include "ui/DomainBuilderWidget.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/SimulationRunnerWidget.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <optional>

#ifndef NSKTSH_TEST_STRUCTURES_SOLVER
#error NSKTSH_TEST_STRUCTURES_SOLVER must identify the real separately compiled structures provider
#endif

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
QByteArray Terrain()
{
    QByteArray result("ncols 16\nnrows 16\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n");
    for (int row = 0; row < 16; ++row) result += "-2 -2 -2 -2 -2 -2 -2 -2 -2 -2 -2 -2 -2 -2 -2 -2\n";
    return result;
}
struct Fixture {
    QString input, scenario, preparedManifest, preparedGrid;
    ModelDraft draft;
    RunProfile profile;
};
std::optional<Fixture> MakeFixture(const QString& root, QString* error)
{
    Fixture fixture;
    fixture.input = QDir(root).filePath(QStringLiteral("terrain.asc"));
    fixture.scenario = QDir(root).filePath(QStringLiteral("building-wave.json"));
    if (!Write(fixture.input, Terrain())) { if (error) *error = "Cannot write fixture terrain."; return {}; }
    LocalDomainPreparationOptions preparation;
    preparation.inputPath = fixture.input; preparation.outputDirectory = QDir(root).filePath("prepared");
    preparation.horizontalCrs = "LOCAL_METRES"; preparation.verticalDatum = "MSL";
    if (!LocalDomainPreparation::prepare(preparation, &fixture.preparedManifest, error)) return {};
    const auto domain = PreparedDomain::load(fixture.preparedManifest, error);
    if (!domain) return {};
    fixture.preparedGrid = domain->gridPath;
    RunupScenarioOptions settings;
    settings.solverId = QStringLiteral("coastal-structures-reference-cpu");
    settings.applicationOwnedOutput = true;
    settings.stepSeconds = 0.01; settings.steps = 20; settings.stillWaterLevel = 0;
    settings.waveEnabled = true; settings.waveAmplitude = 0.5;
    settings.waveCenterX = 6; settings.waveCenterY = 8;
    settings.waveSemiAxisX = 3; settings.waveSemiAxisY = 3;
    auto configuration = domain->buildRunupConfiguration(settings, error);
    if (!configuration) return {};
    if (!Write(fixture.scenario, QJsonDocument(*configuration).toJson())) {
        if (error) *error = "Cannot write fixture scenario."; return {};
    }
    DomainBuilderWidget defaults;
    fixture.draft.domainPreparation = defaults.draftState();
    auto runup = fixture.draft.domainPreparation.value("runup").toObject();
    runup.insert("solver_id", settings.solverId);
    runup.insert("step_seconds", settings.stepSeconds); runup.insert("steps", settings.steps);
    runup.insert("still_water_level", settings.stillWaterLevel);
    runup.insert("wave_enabled", settings.waveEnabled); runup.insert("center_x", settings.waveCenterX);
    runup.insert("center_y", settings.waveCenterY); runup.insert("semi_axis_x", settings.waveSemiAxisX);
    runup.insert("semi_axis_y", settings.waveSemiAxisY); runup.insert("amplitude", settings.waveAmplitude);
    fixture.draft.domainPreparation.insert("runup", runup);
    fixture.draft.domainPreparation.insert("source_path", fixture.input);
    fixture.draft.domainPreparation.insert("output_directory", preparation.outputDirectory);
    fixture.draft.domainPreparation.insert("prepared_manifest_path", fixture.preparedManifest);
    fixture.draft.domainPreparation.insert("horizontal_crs", "LOCAL_METRES");
    fixture.draft.domainPreparation.insert("vertical_datum", "MSL");
    BuildingModel building;
    building.id = "building-a"; building.name = QString::fromUtf8("Береговое здание A");
    building.horizontalCrs = "LOCAL_METRES"; building.verticalDatum = "MSL";
    building.baseElevation = -2; building.height = 12;
    building.footprint = {{8, 7}, {10, 7}, {10, 9}, {8, 9}};
    building.material = "Reinforced concrete; authoring metadata";
    fixture.draft.buildings = {building};
    fixture.draft.rfProfile.applicationBasis = "Draft project basis; no strength result.";
    if (!fixture.draft.validate(error)) return {};
    fixture.profile.engine = RunEngine::SolverLibrary;
    fixture.profile.inputMode = RunInputMode::CanonicalConfig;
    fixture.profile.canonicalConfigPath = fixture.scenario;
    fixture.profile.solverLibraryPath = QString::fromUtf8(NSKTSH_TEST_STRUCTURES_SOLVER);
    fixture.profile.solverId = "coastal-structures-reference-cpu";
    fixture.profile.solverVersion = "1.0.0";
    fixture.profile.snapshotIntervalSteps = 1;
    return fixture;
}
QListWidgetItem* HistoryItem(QListWidget* list, const QString& key)
{
    if (list) for (int row = 0; row < list->count(); ++row)
        if (list->item(row)->data(Qt::UserRole + 2).toString() == key) return list->item(row);
    return nullptr;
}
QString ResultPackage(const Project& project)
{
    for (const auto& layer : project.layers())
        if (layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) return layer.sourcePath;
    return {};
}
struct RestoreFile {
    QString path;
    QByteArray bytes;
    ~RestoreFile() { if (!path.isEmpty()) Write(path, bytes); }
};
}

class BuildingWorkflowTests final : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void editedCatalogPersistsAndUndoesAcrossViews_data();
    void editedCatalogPersistsAndUndoesAcrossViews();
    void actualRunPublishesImmutableLoadsAndRepeatsOwnedInputs();
    void mapDrawIsCommittedByActualRunAndMatchesNumericalGeometry();
    void incompatibleLibrariesRejectCatalog_data();
    void incompatibleLibrariesRejectCatalog();
    void cliRejectsCatalogWithoutDroppingObjects();
    void staleSourceInterpretationBlocksLibraryWithBuildings();
};

void BuildingWorkflowTests::editedCatalogPersistsAndUndoesAcrossViews_data()
{
    QTest::addColumn<bool>("embedded");
    QTest::newRow("external") << false; QTest::newRow("embedded-hdf5") << true;
}
void BuildingWorkflowTests::editedCatalogPersistsAndUndoesAcrossViews()
{
    QFETCH(bool, embedded);
    QTemporaryDir root;
    QString error;
    const auto fixture = MakeFixture(root.path(), &error);
    QVERIFY2(fixture.has_value(), qPrintable(error));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->setModelDraft(fixture->draft, &error));
    QVERIFY(project->setRunProfile(fixture->profile, &error));
    MainWindow first(project, {}, nullptr, retirement_.coordinator()), second(project, {}, nullptr, retirement_.coordinator());
    auto* editor = first.findChild<BuildingEditor*>();
    auto* peer = second.findChild<BuildingEditor*>();
    QVERIFY(editor && peer);
    const auto original = project->modelDraft().buildings.first();
    editor->findChild<QPlainTextEdit*>("building_footprint")->setPlainText("8 7\n11 7\n11 9\n8 9");
    editor->findChild<QLineEdit*>("building_height")->setText("14");
    QVERIFY(editor->hasPendingEdits());
    editor->findChild<QPushButton*>("buildingApply")->click();
    QVERIFY(!editor->hasPendingEdits());
    const auto edited = project->modelDraft().buildings.first();
    QCOMPARE(edited.footprint[1], QPointF(11, 7));
    QCOMPARE(edited.height, 14.0);
    QCOMPARE(peer->findChild<QLineEdit*>("building_height")->text(), QStringLiteral("14"));
    QVERIFY(project->undo());
    QCOMPARE(project->modelDraft().buildings.first().toJson(), original.toJson());
    QVERIFY(project->redo());
    QCOMPARE(project->modelDraft().buildings.first().toJson(), edited.toJson());
    QCOMPARE(peer->findChild<QPlainTextEdit*>("building_footprint")->toPlainText(), QStringLiteral("8 7\n11 7\n11 9\n8 9"));
    const auto path = root.filePath("building-project.tsunamiproj");
    QVERIFY2(project->saveProject(path, embedded ? ProjectStorageMode::Hdf5EmbeddedInputs : ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    if (embedded) {
        QVERIFY(QFile::remove(fixture->input)); QVERIFY(QFile::remove(fixture->scenario));
        QVERIFY(QFile::remove(fixture->preparedManifest)); QVERIFY(QFile::remove(fixture->preparedGrid));
    }
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QCOMPARE(reopened.modelDraft().buildings.first().toJson(), edited.toJson());
    QCOMPARE(reopened.modelDraft().rfProfile.toJson(), project->modelDraft().rfProfile.toJson());
    QVERIFY(QFileInfo::exists(reopened.runProfile().canonicalConfigPath));
    const auto restoredDomain = PreparedDomain::load(reopened.modelDraft().domainPreparation.value("prepared_manifest_path").toString(), &error);
    QVERIFY2(restoredDomain.has_value(), qPrintable(error));
    QCOMPARE(Read(restoredDomain->gridPath), Terrain());
}

void BuildingWorkflowTests::actualRunPublishesImmutableLoadsAndRepeatsOwnedInputs()
{
    QTemporaryDir root;
    QString error;
    const auto fixture = MakeFixture(root.path(), &error);
    QVERIFY2(fixture.has_value(), qPrintable(error));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->setModelDraft(fixture->draft, &error));
    QVERIFY(project->setRunProfile(fixture->profile, &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    auto* editor = window.findChild<BuildingEditor*>();
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(launch && launch->isEnabled());
    // The real Run guard publishes this pending edit before copying the full
    // authoring model into the worker's immutable input snapshot.
    editor->findChild<QLineEdit*>("building_name")->setText("Frozen run building");
    QVERIFY(editor->hasPendingEdits());
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    launch->click();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 30000);
    QVERIFY2(completion.first().first().toBool(), qPrintable(runner->runSession()->log()));
    QVERIFY(!editor->hasPendingEdits());
    const auto runId = completion.first().at(2).toString();
    const auto package = completion.first().at(1).toString();
    const auto recordedBuilding = project->modelDraft().buildings.first().toJson();
    ResultDataset result;
    QVERIFY2(result.loadRunPackage(package, runId, &error), qPrintable(error));
    const auto loads = result.buildingLoads();
    QVERIFY(loads && loads->isLoaded());
    QCOMPARE(loads->objectIds(), QStringList{"building-a"});
    QCOMPARE(loads->method(), QStringLiteral("hydrostatic_exterior_pressure_v1"));
    QCOMPARE(loads->timeUnits(), QStringLiteral("s"));
    QCOMPARE(loads->forceUnits(), QStringLiteral("N"));
    QCOMPARE(loads->momentUnits(), QStringLiteral("N*m"));
    QVERIFY(loads->timeSeconds().size() >= 2);
    const auto fx = loads->values("building-a", BuildingLoadComponent::ForceX);
    QVERIFY(std::any_of(fx.cbegin(), fx.cend(), [](double value) { return std::isfinite(value) && value > 1.0; }));
    const auto originalMetadata = loads->objectMetadata("building-a");
    QVERIFY(!originalMetadata.isEmpty());
    AnalysisPanel analysis(project.data(), "load-view");
    analysis.setActiveResult(&result, result.defaultDatasetId(), result.frame(result.defaultDatasetId()), nullptr, {});
    auto* panel = analysis.findChild<BuildingLoadPanel*>();
    QVERIFY(panel && panel->selectObject("building-a"));
    QCOMPARE(panel->selectedObjectId(), QStringLiteral("building-a"));
    QCOMPARE(panel->forceCurves().size(), 3); QCOMPARE(panel->momentCurves().size(), 3);
    QCOMPARE(panel->forceCurves().first().points.first().x(), loads->timeSeconds().first());
    QCOMPARE(panel->forceCurves().first().points.last().y(), fx.last());
    QVERIFY(panel->findChild<QLabel*>("buildingLoadStatus")->text().contains("RF compliance were not evaluated"));
    const auto csv = root.filePath("building-loads.csv");
    QVERIFY2(panel->exportCsv(csv, &error), qPrintable(error));
    QVERIFY(Read(csv).contains("building-a"));
    QVERIFY2(panel->exportGraph(root.filePath("forces.svg"), false, &error), qPrintable(error));
    QVERIFY2(panel->exportGraph(root.filePath("moments.svg"), true, &error), qPrintable(error));
    QVERIFY(Read(root.filePath("forces.svg")).contains("building-a"));
    QVERIFY(Read(root.filePath("moments.svg")).contains("N*m"));
    const auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    QTRY_VERIFY_WITH_TIMEOUT(viewer->activeResultDataset() && viewer->activeResultDataset()->runId() == runId, 15000);
    const auto externalProject = root.filePath("run-external.tsunamiproj");
    const auto embeddedProject = root.filePath("run-embedded.tsunamiproj");
    QVERIFY2(project->saveProject(externalProject, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    Project reopenedExternal;
    QVERIFY2(reopenedExternal.loadProject(externalProject, &error), qPrintable(error));
    ResultDataset externalResult;
    QVERIFY2(externalResult.loadRunPackage(ResultPackage(reopenedExternal), runId, &error), qPrintable(error));
    QVERIFY(externalResult.buildingLoads());
    QCOMPARE(externalResult.buildingLoads()->values("building-a", BuildingLoadComponent::ForceX), fx);
    QVERIFY2(project->saveProject(embeddedProject, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    // Editing today's model cannot redefine the object stored by yesterday's run.
    editor->findChild<QLineEdit*>("building_name")->setText("Edited after run");
    editor->findChild<QPlainTextEdit*>("building_footprint")->setPlainText("7 7\n10 7\n10 9\n7 9");
    QVERIFY(editor->commitPendingEdits(&error));
    QCOMPARE(loads->objectMetadata("building-a"), originalMetadata);
    QVERIFY(panel->series() == loads);
    const auto entries = RunCatalog::scan(ApplicationStoragePaths::standard().durableRoot);
    const auto entry = std::find_if(entries.cbegin(), entries.cend(), [&](const auto& value) { return value.selectionKey() == "dll:" + runId; });
    QVERIFY(entry != entries.cend() && entry->solverJob && entry->state == RunCatalogState::Completed);
    QVERIFY(entry->solverJob->inputsAvailable && entry->solverJob->preparedAvailable);
    QVERIFY(QFile::remove(fixture->input)); QVERIFY(QFile::remove(fixture->scenario));
    // Repeat is driven by the actual history action in a recreated widget.
    SimulationRunnerWidget cold;
    auto* history = cold.findChild<QListWidget*>("runHistoryList");
    QVERIFY(history);
    // The history list is filled by a background scan after control returns
    // to the event loop (SimulationRunnerWidget::requestHistoryRefresh).
    QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(history, "dll:" + runId) != nullptr, 10000);
    auto* item = HistoryItem(history, "dll:" + runId);
    QVERIFY(item); history->setCurrentItem(item);
    auto* repeat = cold.findChild<QPushButton*>("repeatRunButton");
    QVERIFY(repeat && repeat->isEnabled());
    Project repeated;
    int drafts = 0;
    bool adopted = false;
    connect(&cold, &SimulationRunnerWidget::solverRunDraftRequested, &cold,
        [&](ProjectStorageDocument storage, const QString& source) {
            ++drafts;
            if (source == "dll:" + runId) adopted = repeated.adoptProjectDraft(std::move(storage), &error);
        });
    QSignalSpy operation(&cold, &SimulationRunnerWidget::historyOperationFinished);
    repeat->click();
    QTRY_COMPARE_WITH_TIMEOUT(operation.count(), 1, 30000);
    QVERIFY2(operation.first().first().toBool(), qPrintable(cold.findChild<QTextEdit*>("runPreflightDiagnostics")->toPlainText()));
    QCOMPARE(drafts, 1); QVERIFY2(adopted, qPrintable(error));
    QVERIFY(repeated.projectFilePath().isEmpty() && repeated.isDirty());
    QCOMPARE(repeated.modelDraft().buildings.first().toJson(), recordedBuilding);
    QVERIFY(QFileInfo::exists(repeated.runProfile().canonicalConfigPath));
    SimulationRunnerWidget rerun;
    rerun.setParameterSet(repeated.parameterSet()); rerun.setRunProfile(repeated.runProfile());
    rerun.setInputPaths({}, repeated.bathymetryPath()); rerun.setModelDraft(repeated.modelDraft());
    QSignalSpy repeatedCompletion(&rerun, &SimulationRunnerWidget::simulationFinished);
    rerun.findChild<QPushButton*>("launchSimulationButton")->click();
    QTRY_COMPARE_WITH_TIMEOUT(repeatedCompletion.count(), 1, 30000);
    QVERIFY2(repeatedCompletion.first().first().toBool(), qPrintable(rerun.runSession()->log()));
    ResultDataset repeatedResult;
    QVERIFY2(repeatedResult.loadRunPackage(repeatedCompletion.first().at(1).toString(), repeatedCompletion.first().at(2).toString(), &error), qPrintable(error));
    QVERIFY(repeatedResult.buildingLoads());
    QCOMPARE(repeatedResult.buildingLoads()->values("building-a", BuildingLoadComponent::ForceX), fx);
    QCOMPARE(repeatedResult.buildingLoads()->objectMetadata("building-a"), originalMetadata);
    // Withhold the original load artifact: the portable project must reopen
    // its own embedded result rather than falling back to the original package.
    const auto manifest = TerminalRunManifest::load(package, runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    const auto originalCsv = manifest.artifactPath("building_load_timeseries");
    QVERIFY(!originalCsv.isEmpty());
    RestoreFile restore{originalCsv, Read(originalCsv)};
    QVERIFY(!restore.bytes.isEmpty());
    QVERIFY(QFile::remove(originalCsv));
    ResultDataset missingOriginal;
    QVERIFY(!missingOriginal.loadRunPackage(package, runId, &error));
    Project portable;
    QVERIFY2(portable.loadProject(embeddedProject, &error), qPrintable(error));
    const auto portablePackage = ResultPackage(portable);
    QVERIFY(!portablePackage.isEmpty() && portablePackage != package);
    QVERIFY(portablePackage.startsWith(portable.embeddedAssetDirectory() + '/'));
    ResultDataset portableResult;
    QVERIFY2(portableResult.loadRunPackage(portablePackage, runId, &error), qPrintable(error));
    QVERIFY(portableResult.buildingLoads());
    QCOMPARE(portableResult.buildingLoads()->values("building-a", BuildingLoadComponent::ForceX), fx);
    QCOMPARE(portableResult.buildingLoads()->objectMetadata("building-a"), originalMetadata);
    QCOMPARE(portable.modelDraft().buildings.first().toJson(), recordedBuilding);
}

void BuildingWorkflowTests::mapDrawIsCommittedByActualRunAndMatchesNumericalGeometry()
{
    QTemporaryDir root;
    QString error;
    auto fixture = MakeFixture(root.path(), &error);
    QVERIFY2(fixture.has_value(), qPrintable(error));
    fixture->draft.buildings.clear();
    auto project = QSharedPointer<Project>::create();
    project->setBathymetryPath(fixture->input);
    QVERIFY2(project->gridDataset()->loadASC(fixture->input, &error), qPrintable(error));
    QVERIFY2(project->setModelDraft(fixture->draft, &error), qPrintable(error));
    QVERIFY(project->setRunProfile(fixture->profile, &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* controller = window.findChild<BuildingMapController*>();
    auto* viewer = window.findChild<GridViewerWidget*>();
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    QVERIFY(controller && viewer && runner);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    auto* tools = viewer->buildingMapTools();
    QVERIFY(tools && tools->setMode(BuildingMapTools::Mode::Draw, &error));
    for (const QPointF& point : QVector<QPointF>{{8, 9}, {10, 9}, {10, 7}, {8, 7}})
        QVERIFY2(tools->addPolygonPoint(point, &error), qPrintable(error));
    QVERIFY(controller->hasPendingEdits());
    QVERIFY(project->modelDraft().buildings.isEmpty());
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(launch && launch->isEnabled());
    launch->click();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 30000);
    QVERIFY2(completion.first().first().toBool(), qPrintable(runner->runSession()->log()));
    QVERIFY(!controller->hasPendingEdits());
    QCOMPARE(project->modelDraft().buildings.size(), 1);
    const auto building = project->modelDraft().buildings.first();
    QCOMPARE(building.footprint, (QVector<QPointF>{{8, 7}, {10, 7}, {10, 9}, {8, 9}}));
    ResultDataset result;
    QVERIFY2(result.loadRunPackage(completion.first().at(1).toString(), completion.first().at(2).toString(), &error), qPrintable(error));
    const auto loads = result.buildingLoads();
    QVERIFY(loads && loads->isLoaded());
    QCOMPARE(loads->objectIds(), QStringList{building.id});
    const auto metadata = loads->objectMetadata(building.id);
    QCOMPARE(metadata.value("footprint_xy").toArray(), (QJsonArray{8, 7, 10, 7, 10, 9, 8, 9}));
    const auto input = PreparedSolverInput::prepare({}, fixture->input, fixture->scenario, &error);
    QVERIFY2(input, qPrintable(error));
    const auto geometry = PreparedBuildingGeometry::prepare(project->modelDraft(), *input, &error);
    QVERIFY2(geometry, qPrintable(error));
    QCOMPARE(metadata.value("geometry_sha256").toString(), geometry->geometrySha256());
    QCOMPARE(metadata.value("root_binding_sha256").toString(), geometry->rootBindingSha256());
    const auto fx = loads->values(building.id, BuildingLoadComponent::ForceX);
    QVERIFY(std::any_of(fx.cbegin(), fx.cend(), [](double value) { return std::isfinite(value) && value > 1; }));
    QTRY_VERIFY_WITH_TIMEOUT(viewer->activeResultDataset() && viewer->activeResultDataset()->runId() == result.runId(), 15000);
    const auto path = root.filePath("map-run.tsunamiproj");
    QVERIFY2(project->saveProject(path, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QCOMPARE(reopened.modelDraft().buildings.first().toJson(), building.toJson());
    ResultDataset saved;
    QVERIFY2(saved.loadRunPackage(ResultPackage(reopened), result.runId(), &error), qPrintable(error));
    QCOMPARE(saved.buildingLoads()->objectMetadata(building.id), metadata);
    QCOMPARE(saved.buildingLoads()->values(building.id, BuildingLoadComponent::ForceX), fx);
}

void BuildingWorkflowTests::incompatibleLibrariesRejectCatalog_data()
{
    QTest::addColumn<QString>("library"); QTest::addColumn<QString>("solverId");
    QTest::newRow("v1") << QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID) << QStringLiteral("sdk-example");
    QTest::newRow("v2") << QString::fromUtf8(NSKTSH_TEST_SOLVER_V2) << QStringLiteral("sdk-example-v2");
}
void BuildingWorkflowTests::incompatibleLibrariesRejectCatalog()
{
    QFETCH(QString, library); QFETCH(QString, solverId);
    QTemporaryDir root;
    QString error;
    const auto fixture = MakeFixture(root.path(), &error);
    QVERIFY2(fixture.has_value(), qPrintable(error));
    auto config = QJsonDocument::fromJson(Read(fixture->scenario)).object();
    config.insert("solver", QJsonObject{{"id", solverId}, {"version", "1.0.0"}, {"options", QJsonObject{}}});
    QVERIFY(Write(fixture->scenario, QJsonDocument(config).toJson()));
    auto profile = fixture->profile; profile.solverLibraryPath = library; profile.solverId = solverId;
    SimulationRunnerWidget runner;
    runner.setRunProfile(profile); runner.setModelDraft(fixture->draft);
    const auto* launch = runner.findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(launch && launch->isEnabled());
    QSignalSpy completion(&runner, &SimulationRunnerWidget::simulationFinished);
    runner.launch();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 30000);
    QVERIFY(!completion.first().first().toBool());
    const auto log = runner.runSession()->log();
    QVERIFY2(log.contains("v3", Qt::CaseInsensitive) || log.contains("building", Qt::CaseInsensitive), qPrintable(log));
    QVERIFY(!QFileInfo::exists(QDir(completion.first().at(1).toString()).filePath("run_manifest.json")));
}

void BuildingWorkflowTests::cliRejectsCatalogWithoutDroppingObjects()
{
    QTemporaryDir root;
    QString error;
    const auto fixture = MakeFixture(root.path(), &error);
    QVERIFY2(fixture.has_value(), qPrintable(error));
    SimulationRunnerWidget runner;
    auto profile = fixture->profile; profile.engine = RunEngine::CommandLine;
    runner.setRunProfile(profile); runner.setModelDraft(fixture->draft);
    auto* launch = runner.findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(launch && !launch->isEnabled());
    QVERIFY(launch->toolTip().contains("cannot accept this catalog"));
    QSignalSpy completion(&runner, &SimulationRunnerWidget::simulationFinished);
    runner.launch();
    QVERIFY(!runner.hasActiveRun()); QCOMPARE(completion.count(), 0);
    QVERIFY(runner.findChild<QLabel*>("buildingRunMethod")->text().contains("sealed rigid"));
    auto empty = fixture->draft; empty.buildings.clear(); runner.setModelDraft(empty);
    QVERIFY(!launch->toolTip().contains("cannot accept this catalog"));
    QCOMPARE(fixture->draft.buildings.first().id, QStringLiteral("building-a"));
}

void BuildingWorkflowTests::staleSourceInterpretationBlocksLibraryWithBuildings()
{
    QTemporaryDir root;
    QString error;
    const auto fixture = MakeFixture(root.path(), &error);
    QVERIFY2(fixture.has_value(), qPrintable(error));
    auto project = QSharedPointer<Project>::create();
    project->setBathymetryPath(fixture->input);
    QVERIFY2(project->gridDataset()->loadFile(fixture->input, &error), qPrintable(error));
    auto draft = fixture->draft;
    RasterImportOptions changed;
    changed.verticalConvention = QStringLiteral("positive_up");
    draft.domainPreparation.insert("raster_import", changed.toJson());
    QVERIFY2(project->setModelDraft(draft, &error), qPrintable(error));
    auto profile = fixture->profile;
    profile.inputMode = RunInputMode::LegacyParameters; profile.canonicalConfigPath.clear();
    QVERIFY(project->setRunProfile(profile, &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(launch && !launch->isEnabled());
    QVERIFY(launch->toolTip().contains("Source interpretation changed"));
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    runner->launch();
    QVERIFY(!runner->hasActiveRun()); QCOMPARE(completion.count(), 0);
    QCOMPARE(project->modelDraft().buildings.size(), 1);
    project->beginSharedDataChange();
    QVERIFY2(project->gridDataset()->loadFile(fixture->input, &error, {}, changed), qPrintable(error));
    project->finishSharedDataChange();
    QVERIFY(launch->isEnabled());
    QVERIFY(!launch->toolTip().contains("Source interpretation changed"));
}

int main(int argc, char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc, argv); application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("BuildingWorkflow-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    BuildingWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "BuildingWorkflowTests.moc"
