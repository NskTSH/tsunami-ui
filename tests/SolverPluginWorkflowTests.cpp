#include "model/ApplicationStateRepository.h"
#include "model/CanonicalScenarioCapture.h"
#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/ResultDataset.h"
#include "model/RunSession.h"
#include "model/RunCatalog.h"
#include "model/SolverRunStore.h"
#include "model/TerminalRunManifest.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/RunProfileEditor.h"
#include "ui/ScenarioEditor.h"
#include "ui/SimulationRunnerWidget.h"

#include <QApplication>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QTextEdit>
#include <QUuid>
#include <QtTest>

#include <cmath>
#include <algorithm>
#include <memory>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

const QByteArray Grid("ncols 3\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-10 -20 -30\n-40 -50 -60\n");

QJsonObject CanonicalConfiguration(const QString& input)
{
    auto config = ScenarioDocument::newCoastalConfiguration();
    config.remove("coastal_data");
    config.insert("solver", QJsonObject{{"id", "sdk-example"}, {"version", "1.0.0"}, {"options", QJsonObject{}}});
    config.insert("inputs", QJsonArray{QJsonObject{{"role", "bathymetry"}, {"path", input},
        {"sha256", QString::fromLatin1(QCryptographicHash::hash(Grid, QCryptographicHash::Sha256).toHex())}}});
    auto bathymetry = config.value("bathymetry").toObject();
    bathymetry.insert("asset_role", "bathymetry");
    config.insert("bathymetry", bathymetry);
    auto grid = config.value("grid").toObject();
    grid.insert("rows", 2); grid.insert("columns", 3);
    for (const auto* axis : {"x", "y"}) grid.insert(axis, QJsonObject{{"spacing_model", "constant"}, {"step", 5.0}});
    config.insert("grid", grid);
    config.insert("time", QJsonObject{{"steps", 3}, {"step_seconds", 0.25}, {"horizon_seconds", 0.75}});
    auto output = config.value("output").toObject();
    output.insert("snapshot_interval_steps", 3);
    output.insert("save_velocities", false); // This fixture intentionally uses the v1 provider.
    config.insert("output", output);
    return config;
}

RunProfile ExampleProfile()
{
    RunProfile profile;
    profile.solverLibraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID);
    profile.solverId = QStringLiteral("sdk-example");
    profile.solverVersion = QStringLiteral("1.0.0");
    return profile;
}

bool ProcessesAreStopped(const SimulationRunnerWidget& runner)
{
    for (auto* process : runner.findChildren<QProcess*>())
        if (process->state() != QProcess::NotRunning) return false;
    return true;
}

std::optional<RunCatalogEntry> FindHistory(const QString& key)
{
    const auto entries = RunCatalog::scan(ApplicationStoragePaths::standard().durableRoot);
    const auto found = std::find_if(entries.cbegin(), entries.cend(), [&key](const auto& entry) { return entry.selectionKey() == key; });
    return found == entries.cend() ? std::nullopt : std::optional<RunCatalogEntry>(*found);
}

QListWidgetItem* HistoryItem(QListWidget* history, const QString& key)
{
    if (!history) return nullptr;
    for (int row = 0; row < history->count(); ++row)
        if (history->item(row)->data(Qt::UserRole + 2).toString() == key) return history->item(row);
    return nullptr;
}
}

class SolverPluginWorkflowTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void noLibraryLeavesPreparationAndViewingAvailable();
    void profileRestoreDoesNotInspectOrStartAnIncompatibleLibrary();
    void preparedHdf5RunsAndVisualizesThroughThePublicDll();
    void actualCancelButtonStopsTheLibraryWithoutPublishingResults();
    void librarySelectionPersistsAsMachineConfiguration();
    void canonicalLaunchRunsSnapshotOfTheAcceptedScenario();
    void siblingProfileChangeCannotStartCliWorkDuringADllRun();
    void completedHistoryRepeatsOwnedInputsIntoANewUnsavedProject();
    void historySelectionSeparatesCliAndLibraryIds();
    void closingAnActiveLibraryRunPreservesItsCancelledHistory();
    void abandonedOwnerRecoveryIsExplicitAndRunsInTheBackground();
    void libraryHistoryOpenPinsTheRecordedManifestThroughAdmission();
    void knownLibraryCompletionRequiresItsJournalEvenIfItDisappears();
};

void SolverPluginWorkflowTests::knownLibraryCompletionRequiresItsJournalEvenIfItDisappears()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    QVERIFY(Write(input, Grid));
    ParameterSet parameters;
    parameters.setTimesteps(1);
    SimulationRunnerWidget owner;
    owner.setParameterSet(&parameters);
    owner.setInputPaths({}, input);
    owner.setRunProfile(ExampleProfile());
    QSignalSpy completion(&owner, &SimulationRunnerWidget::simulationFinished);
    owner.launch();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 15000);
    QVERIFY2(completion.front().front().toBool(), qPrintable(owner.runSession()->log()));
    QCOMPARE(completion.front().at(3).value<RunEngine>(), RunEngine::SolverLibrary);
    const QString package = completion.front().at(1).toString();
    const QString id = completion.front().at(2).toString();
    const auto record = FindHistory(QStringLiteral("dll:") + id);
    QVERIFY(record && record->solverJob);
    const QString journal = record->solverJob->jobDirectory;
    const QString removed = journal + QStringLiteral("-removed");
    QVERIFY(QDir().rename(journal, removed));
    QVERIFY(!QFileInfo::exists(journal));
    auto project = QSharedPointer<Project>::create();
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    QSignalSpy admitted(project.data(), &Project::resultPackageFinished);
    window.onSimulationFinished(true, package, id, RunEngine::SolverLibrary);
    QVERIFY(!project->resultPackageLoading(package));
    QVERIFY(!project->cachedResultDatasetForPath(package));
    QCOMPARE(admitted.count(), 0);
    // The source flag selects policy. An explicit CLI completion retains its
    // existing generic package admission when no DLL journal is available.
    window.onSimulationFinished(true, package, id, RunEngine::CommandLine);
    QTRY_VERIFY_WITH_TIMEOUT(project->cachedResultDatasetForPath(package), 15000);
    QCOMPARE(project->cachedResultDatasetForPath(package)->runId(), id);
    QVERIFY(QDir().rename(removed, journal));
}

void SolverPluginWorkflowTests::libraryHistoryOpenPinsTheRecordedManifestThroughAdmission()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    const QString library = root.filePath("selected-solver.dll");
    QVERIFY(Write(input, Grid));
    QVERIFY(QFile::copy(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), library));
    ParameterSet parameters;
    parameters.setTimesteps(1);
    auto profile = ExampleProfile();
    profile.solverLibraryPath = library;
    SimulationRunnerWidget owner;
    owner.setParameterSet(&parameters);
    owner.setInputPaths({}, input);
    owner.setRunProfile(profile);
    QSignalSpy completion(&owner, &SimulationRunnerWidget::simulationFinished);
    owner.launch();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 15000);
    QVERIFY2(completion.front().front().toBool(), qPrintable(owner.runSession()->log()));
    const QString package = completion.front().at(1).toString();
    const QString id = completion.front().at(2).toString();
    const QString key = QStringLiteral("dll:") + id;
    const auto record = FindHistory(key);
    QVERIFY(record && record->solverJob);
    const QString expectedSha = record->solverJob->outcome.value("package_manifest_sha256").toString();
    QCOMPARE(expectedSha.size(), 64);
    QVERIFY(QFile::remove(input));
    QVERIFY(QFile::remove(library));
    auto project = QSharedPointer<Project>::create();
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* runner = window.simRunner_;
    auto* history = runner->findChild<QListWidget*>("runHistoryList");
    auto* open = runner->findChild<QPushButton*>("openHistoryResultButton");
    QVERIFY(history && open);QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(history,key),10000);
    history->setCurrentItem(HistoryItem(history, key));
    QVERIFY(open->isEnabled());
    QSignalSpy verified(runner, &SimulationRunnerWidget::openVerifiedSolverResultRequested);
    QSignalSpy generic(runner, &SimulationRunnerWidget::openResultRequested);
    QSignalSpy operation(runner, &SimulationRunnerWidget::historyOperationFinished);
    open->click();
    QVERIFY(runner->hasActiveRun());
    QCOMPARE(verified.count(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(operation.count(), 1, 15000);
    QVERIFY2(operation.front().front().toBool(), qPrintable(runner->findChild<QTextEdit*>("runPreflightDiagnostics")->toPlainText()));
    QCOMPARE(verified.count(), 1);
    QCOMPARE(verified.front().at(2).toString(), expectedSha);
    QCOMPARE(generic.count(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(project->cachedResultDatasetForPath(package), 15000);
    QCOMPARE(project->cachedResultDatasetForPath(package)->manifestSha256(), expectedSha);

    open->click();
    runner->findChild<QPushButton*>("cancelHistoryOperationButton")->click();
    QTRY_COMPARE_WITH_TIMEOUT(operation.count(), 2, 15000);
    QVERIFY(!operation.at(1).front().toBool());
    QCOMPARE(verified.count(), 1);
    open->click();
    history->setCurrentItem(nullptr);
    QTRY_COMPARE_WITH_TIMEOUT(operation.count(), 3, 15000);
    QVERIFY(!operation.at(2).front().toBool());
    QCOMPARE(verified.count(), 1);
    history->setCurrentItem(HistoryItem(history, key));

    // This replacement keeps the same id and a self-consistent artifact
    // ledger. General explicit-open admission accepts it; DLL history must
    // remain bound to the exact bytes recorded by its completed outcome.
    const QString manifestPath = QDir(package).filePath("run_manifest.json");
    const QByteArray original = Read(manifestPath);
    auto manifest = QJsonDocument::fromJson(original).object();
    auto runtime = manifest.value("runtime").toObject();
    runtime.insert("replacement", true);
    manifest.insert("runtime", runtime);
    QVERIFY(Write(manifestPath, QJsonDocument(manifest).toJson(QJsonDocument::Compact)));
    ResultDataset replacement;
    QString error;
    QVERIFY2(replacement.loadRunPackage(package, id, &error), qPrintable(error));
    QVERIFY(replacement.manifestSha256() != expectedSha);
    open->click();
    QTRY_COMPARE_WITH_TIMEOUT(operation.count(), 4, 15000);
    QVERIFY(!operation.at(3).front().toBool());
    QCOMPARE(verified.count(), 1);
    QCOMPARE(generic.count(), 0);
    QVERIFY(!runner->findChild<QTextEdit*>("runPreflightDiagnostics")->toPlainText().isEmpty());
    QCOMPARE(project->cachedResultDatasetForPath(package)->manifestSha256(), expectedSha);
    QVERIFY(Write(manifestPath, original));
}

void SolverPluginWorkflowTests::completedHistoryRepeatsOwnedInputsIntoANewUnsavedProject()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    const QString scenarioPath = root.filePath("scenario.json");
    const QString library = root.filePath("selected-solver.dll");
    const QString projectPath = root.filePath("original.tsunamiproj");
    QVERIFY(Write(input, Grid));
    QVERIFY(Write(scenarioPath, QJsonDocument(CanonicalConfiguration(input)).toJson()));
    QVERIFY(QFile::copy(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), library));
    Project source;
    source.setBathymetryPath(input);
    source.parameterSet()->setTimesteps(3);
    auto profile = ExampleProfile();
    profile.solverLibraryPath = library;
    profile.inputMode = RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = scenarioPath;
    QVERIFY(source.setRunProfile(profile));
    QVERIFY(source.setGauges({GaugeDefinition{QStringLiteral("port"), 102.5, 207.5}}));
    QString error;
    QVERIFY2(source.saveProject(projectPath, ProjectStorageMode::Hdf5EmbeddedInputs, &error), qPrintable(error));
    const QByteArray originalFile = Read(projectPath);
    auto project = QSharedPointer<Project>::create();
    QVERIFY2(project->loadProject(projectPath, &error), qPrintable(error));
    const QString originalMount = project->embeddedAssetDirectory();
    auto window = std::make_unique<MainWindow>(project, QString(), nullptr, retirement_.coordinator());
    auto* runner = window->findChild<SimulationRunnerWidget*>();
    QVERIFY(runner);
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    runner->launch();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 15000);
    QVERIFY2(completion.front().front().toBool(), qPrintable(runner->runSession()->log()));
    const QString runId = completion.front().at(2).toString();
    const QString key = QStringLiteral("dll:") + runId;
    const auto completed = FindHistory(key);
    QVERIFY(completed && completed->solverJob);
    QCOMPARE(completed->state, RunCatalogState::Completed);
    QVERIFY(completed->solverJob->inputsAvailable);
    QVERIFY(completed->solverJob->preparedAvailable);
    project->setName(QStringLiteral("Keep these unsaved original edits"));
    project->parameterSet()->setTimesteps(77);
    const auto profileBefore = project->runProfile().toJson();
    const auto revisionBefore = project->sourceRevision();
    QVERIFY(QFile::remove(input));
    QVERIFY(QFile::remove(scenarioPath));
    QVERIFY(QFile::remove(library));
    QVERIFY(!originalMount.isEmpty());
    const QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QVERIFY(QDir::cleanPath(originalMount).startsWith(QDir::cleanPath(cacheRoot) + '/'));
    QVERIFY(QFileInfo::exists(originalMount));

    // A recreated runner admits the durable record without any installed DLL
    // with its own owned input archive. The original editor keeps its lease.
    SimulationRunnerWidget cold;
    auto* coldHistory = cold.findChild<QListWidget*>("runHistoryList");
    QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(coldHistory,key),10000);
    coldHistory->setCurrentItem(HistoryItem(coldHistory, key));
    auto* coldRepeat = cold.findChild<QPushButton*>("repeatRunButton");
    QVERIFY(coldRepeat && coldRepeat->isEnabled());
    int closedDrafts = 0;
    connect(&cold, &SimulationRunnerWidget::solverRunDraftRequested, &cold,
        [&](const ProjectStorageDocument&, const QString&) { ++closedDrafts; });
    QSignalSpy coldOperation(&cold, &SimulationRunnerWidget::historyOperationFinished);
    QSignalSpy closeReady(&cold, &SimulationRunnerWidget::closeReady);
    coldRepeat->click();
    QVERIFY(cold.hasActiveRun());
    QTimer closeResponse;
    connect(&closeResponse, &QTimer::timeout, &cold, [] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
            for (auto* button : message->buttons())
                if (button->text() == QStringLiteral("Cancel Run and Close")) { button->click(); break; }
    });
    closeResponse.start(1);
    QVERIFY(!cold.prepareForClose());
    QTRY_COMPARE_WITH_TIMEOUT(coldOperation.count(), 1, 15000);
    QTRY_COMPARE_WITH_TIMEOUT(closeReady.count(), 1, 5000);
    QCOMPARE(closedDrafts, 0);
    QVERIFY(!coldOperation.front().front().toBool());
    closeResponse.stop();

    auto* history = runner->findChild<QListWidget*>("runHistoryList");
    QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(history,key),10000);
    history->setCurrentItem(HistoryItem(history, key));
    auto* inspect = runner->findChild<QPushButton*>("inspectRunButton");
    auto* repeat = runner->findChild<QPushButton*>("repeatRunButton");
    auto* restart = runner->findChild<QPushButton*>("restartRunButton");
    QVERIFY(inspect && repeat && restart && inspect->isEnabled() && repeat->isEnabled());
    QVERIFY(!restart->isEnabled());
    QSignalSpy operation(runner, &SimulationRunnerWidget::historyOperationFinished);
    inspect->click();
    QTRY_COMPARE_WITH_TIMEOUT(operation.count(), 1, 15000);
    QVERIFY2(operation.front().front().toBool(), qPrintable(runner->findChild<QTextEdit*>("runPreflightDiagnostics")->toPlainText()));
    QVERIFY(runner->findChild<QTextEdit*>("runPreflightDiagnostics")->toPlainText().contains("prepared_input"));
    std::unique_ptr<MainWindow> draftWindow;
    int draftRequests = 0;
    connect(runner, &SimulationRunnerWidget::solverRunDraftRequested, window.get(),
        [&](const ProjectStorageDocument&, const QString& repeatedFrom) {
        ++draftRequests;
        if (repeatedFrom != key) return;
        for (auto* widget : QApplication::topLevelWidgets()) {
            auto* candidate = qobject_cast<MainWindow*>(widget);
            if (candidate && candidate != window.get() && candidate->project_ != project) draftWindow.reset(candidate);
        }
    });
    repeat->click();
    runner->findChild<QPushButton*>("cancelHistoryOperationButton")->click();
    QTRY_COMPARE_WITH_TIMEOUT(operation.count(), 2, 15000);
    QVERIFY(!operation.at(1).front().toBool());
    QCOMPARE(draftRequests, 0);
    repeat->click();
    QTRY_COMPARE_WITH_TIMEOUT(operation.count(), 3, 15000);
    QVERIFY2(operation.at(2).front().toBool(), qPrintable(runner->findChild<QTextEdit*>("runPreflightDiagnostics")->toPlainText()));
    QCOMPARE(draftRequests, 1);
    QVERIFY(draftWindow);
    const auto draft = draftWindow->project_;
    QVERIFY(draft != project);
    QVERIFY(draft->projectFilePath().isEmpty());
    QVERIFY(!draft->sourceRevision().isValid());
    QVERIFY(draft->isDirty());
    QCOMPARE(draft->parameterSet()->timesteps(), 3);
    QCOMPARE(draft->gauges(), project->gauges());
    QCOMPARE(draft->runProfile().solverLibraryPath, library);
    QCOMPARE(draft->runProfile().inputMode, RunInputMode::CanonicalConfig);
    QVERIFY(QFileInfo::exists(draft->runProfile().canonicalConfigPath));
    QVERIFY(draft->runProfile().canonicalConfigPath != profileBefore.value("canonical_config").toString());
    ScenarioDocument restoredScenario;
    QVERIFY2(restoredScenario.load(draft->runProfile().canonicalConfigPath, &error), qPrintable(error));
    const auto resolved = ScenarioDocument::resolveInputPaths(restoredScenario.configuration(),
        QFileInfo(draft->runProfile().canonicalConfigPath).absolutePath());
    const QString restoredInput = resolved.value("inputs").toArray().first().toObject().value("path").toString();
    GridDataset restoredGrid;
    QVERIFY2(restoredGrid.loadFile(restoredInput, &error), qPrintable(error));
    QCOMPARE(restoredGrid.value(1, 2), 60.0);
    QCOMPARE(project->name(), QStringLiteral("Keep these unsaved original edits"));
    QCOMPARE(project->parameterSet()->timesteps(), 77);
    QCOMPARE(project->projectFilePath(), QFileInfo(projectPath).absoluteFilePath());
    QCOMPARE(project->sourceRevision().sha256, revisionBefore.sha256);
    QCOMPARE(project->runProfile().toJson(), profileBefore);
    QVERIFY(project->isDirty());
    QCOMPARE(Read(projectPath), originalFile);
    QVERIFY(ProcessesAreStopped(*draftWindow->simRunner_));
    QCOMPARE(draftWindow->simRunner_->runSession()->state(), RunSession::State::Idle);
    // Installing the explicitly selected module later permits a new run. The
    // restored project itself never inspected or executed the missing library.
    QVERIFY(QFile::copy(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), library));
    draftWindow->simRunner_->setRunProfile(draft->runProfile());
    QSignalSpy repeated(draftWindow->simRunner_, &SimulationRunnerWidget::simulationFinished);
    draftWindow->simRunner_->launch();
    QTRY_COMPARE_WITH_TIMEOUT(repeated.count(), 1, 15000);
    QVERIFY2(repeated.front().front().toBool(), qPrintable(draftWindow->simRunner_->runSession()->log()));
    const QString nextId = repeated.front().at(2).toString();
    QVERIFY(nextId != runId);
    const auto next = FindHistory(QStringLiteral("dll:") + nextId);
    QVERIFY(next && next->solverJob);
    QCOMPARE(next->solverJob->request.value("repeated_from").toString(), key);
    QCOMPARE(Read(projectPath), originalFile);
    window.reset();
    project.clear();
    QVERIFY2(retirement_.drainRetired(&error), qPrintable(error));
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(originalMount));
    ProjectStorageDocument reopenedInputs;
    QVERIFY2(SolverRunStore::restoreInputs(completed->solverJob->jobDirectory, reopenedInputs, &error), qPrintable(error));
    const auto reopenedConfig = reopenedInputs.document.runProfile().canonicalConfigPath;
    QVERIFY(QFileInfo::exists(reopenedConfig));
    QVERIFY(reopenedConfig != profileBefore.value("canonical_config").toString());
}

void SolverPluginWorkflowTests::historySelectionSeparatesCliAndLibraryIds()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    QVERIFY(Write(input, Grid));
    ParameterSet parameters;
    parameters.setTimesteps(1);
    SimulationRunnerWidget runner;
    runner.setParameterSet(&parameters);
    runner.setInputPaths({}, input);
    runner.setRunProfile(ExampleProfile());
    QSignalSpy completion(&runner, &SimulationRunnerWidget::simulationFinished);
    runner.launch();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 15000);
    QVERIFY2(completion.front().front().toBool(), qPrintable(runner.runSession()->log()));
    const QString id = completion.front().at(2).toString();
    const QString cliDirectory = QDir(ApplicationStoragePaths::standard().requestsRoot).filePath(id);
    QVERIFY(QDir().mkpath(cliDirectory));
    QVERIFY(Write(QDir(cliDirectory).filePath("run-request.json"), "{\"schema_version\":999}"));
    SimulationRunnerWidget cold;
    auto* history = cold.findChild<QListWidget*>("runHistoryList");
    auto* refresh = cold.findChild<QPushButton*>("refreshRunHistoryButton");
    auto* repeat = cold.findChild<QPushButton*>("repeatRunButton");
    QVERIFY(history && refresh && repeat);
    QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(history,QStringLiteral("cli:")+id),10000);
    QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(history,QStringLiteral("dll:")+id),10000);
    history->setCurrentItem(HistoryItem(history, QStringLiteral("cli:") + id));
    QVERIFY(!repeat->isEnabled());
    refresh->click();
    QTRY_VERIFY_WITH_TIMEOUT(!cold.isHistoryRefreshBusy(),10000);
    QCOMPARE(history->currentItem()->data(Qt::UserRole + 2).toString(), QStringLiteral("cli:") + id);
    history->setCurrentItem(HistoryItem(history, QStringLiteral("dll:") + id));
    QVERIFY(!repeat->isEnabled());
    refresh->click();
    QTRY_VERIFY_WITH_TIMEOUT(!cold.isHistoryRefreshBusy(),10000);
    QCOMPARE(history->currentItem()->data(Qt::UserRole + 2).toString(), QStringLiteral("dll:") + id);
    QCOMPARE(history->currentItem()->data(Qt::UserRole).toString(), id);
    QSignalSpy opened(&cold, &SimulationRunnerWidget::openResultRequested);
    QSignalSpy verified(&cold, &SimulationRunnerWidget::openVerifiedSolverResultRequested);
    cold.findChild<QPushButton*>("openHistoryResultButton")->click();
    QCOMPARE(opened.count(), 0);
    QCOMPARE(verified.count(), 0);
    const auto cli = FindHistory(QStringLiteral("cli:") + id);
    const auto dll = FindHistory(QStringLiteral("dll:") + id);
    QVERIFY(cli && dll && cli->ownershipConflict && dll->ownershipConflict);
    QCOMPARE(cli->state, RunCatalogState::Corrupt);
    QCOMPARE(dll->state, RunCatalogState::Corrupt);
    QVERIFY(ProcessesAreStopped(cold));
}

void SolverPluginWorkflowTests::closingAnActiveLibraryRunPreservesItsCancelledHistory()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    QVERIFY(Write(input, Grid));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->gridDataset()->loadFile(input));
    project->setBathymetryPath(input);
    project->parameterSet()->setTimesteps(10000000);
    auto profile = ExampleProfile();
    profile.snapshotIntervalSteps = 10000000;
    QVERIFY(project->setRunProfile(profile));
    UiRetirementObservedWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    QVERIFY(runner);
    QTimer respond;
    connect(&respond, &QTimer::timeout, &window, [] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            if (auto* discard = message->button(QMessageBox::Discard)) discard->click();
            else for (auto* button : message->buttons())
                if (button->text() == QStringLiteral("Cancel Run and Close")) { button->click(); break; }
        }
    });
    respond.start(1);
    bool requested = false;
    bool closeDeferred = false;
    connect(runner->runSession(), &RunSession::stateChanged, &window, [&](RunSession::State state) {
        if (state == RunSession::State::Running && !requested) {
            requested = true;
            closeDeferred = !window.close();
        }
    });
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    runner->launch();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 5000);
    QCOMPARE(window.acceptedCloseCount(), 1);
    QVERIFY(requested && closeDeferred);
    QVERIFY(!completion.front().front().toBool());
    const auto record = FindHistory(QStringLiteral("dll:") + completion.front().at(2).toString());
    QVERIFY(record && record->solverJob);
    QCOMPARE(record->state, RunCatalogState::Cancelled);
    QVERIFY(ProcessesAreStopped(*runner));
}

void SolverPluginWorkflowTests::abandonedOwnerRecoveryIsExplicitAndRunsInTheBackground()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    QVERIFY(Write(input, Grid));
    const QString id = QStringLiteral("abandoned-") + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    QProcess owner;
    owner.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--make-abandoned-history"),
        ApplicationStoragePaths::standard().durableRoot, id, input});
    QVERIFY(owner.waitForStarted(5000));
    QVERIFY(owner.waitForFinished(15000));
    QCOMPARE(owner.exitStatus(), QProcess::NormalExit);
    QCOMPARE(owner.exitCode(), 0);
    const QString key = QStringLiteral("dll:") + id;
    const auto before = FindHistory(key);
    QVERIFY(before && before->solverJob && before->solverJob->needsRecovery);
    SimulationRunnerWidget cold;
    auto* history = cold.findChild<QListWidget*>("runHistoryList");
    QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(history,key),10000);
    history->setCurrentItem(HistoryItem(history, key));
    auto* recover = cold.findChild<QPushButton*>("recoverRunButton");
    QVERIFY(recover && recover->isEnabled());
    QVERIFY(!cold.hasActiveRun());
    // Catalog construction is read-only; only this explicit action reconciles.
    QVERIFY(FindHistory(key)->solverJob->needsRecovery);
    QSignalSpy operation(&cold, &SimulationRunnerWidget::historyOperationFinished);
    recover->click();
    QVERIFY(cold.hasActiveRun());
    QTRY_COMPARE_WITH_TIMEOUT(operation.count(), 1, 15000);
    QVERIFY2(operation.front().front().toBool(), qPrintable(cold.findChild<QTextEdit*>("runPreflightDiagnostics")->toPlainText()));
    const auto after = FindHistory(key);
    QVERIFY(after && after->solverJob);
    QCOMPARE(after->state, RunCatalogState::Interrupted);
    QVERIFY(!after->solverJob->needsRecovery);
    QVERIFY(!cold.hasActiveRun());
    QVERIFY(ProcessesAreStopped(cold));
}

void SolverPluginWorkflowTests::siblingProfileChangeCannotStartCliWorkDuringADllRun()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    const QString cli = root.filePath("never-executed.exe");
    QVERIFY(Write(input, Grid));
    // File presence satisfies the CLI availability check. If the guard ever
    // regresses, this harmless non-executable cannot start another test run.
    QVERIFY(Write(cli, "not an executable"));
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY2(project->gridDataset()->loadFile(input, &error), qPrintable(error));
    project->setBathymetryPath(input);
    project->parameterSet()->setTimesteps(10000000);
    auto profile = ExampleProfile();
    profile.snapshotIntervalSteps = 10000000;
    profile.toolchain = {cli, cli, cli};
    QVERIFY(project->setRunProfile(profile, &error));
    MainWindow first(project, {}, nullptr, retirement_.coordinator()), sibling(project, {}, nullptr, retirement_.coordinator());
    auto* runner = first.findChild<SimulationRunnerWidget*>();
    auto* siblingRunner = sibling.findChild<SimulationRunnerWidget*>();
    QVERIFY(runner && siblingRunner);
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton");
    auto* engine = siblingRunner->findChild<QComboBox*>("runProfile_execution_engine");
    auto* solverId = siblingRunner->findChild<QLineEdit*>("runProfile_solver_id");
    auto* status = runner->findChild<QLabel*>("simulationStatus");
    QVERIFY(launch && engine && solverId && status);
    const QString requestsRoot = ApplicationStoragePaths::standard().requestsRoot;
    const QStringList requestsBefore = QDir(requestsRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    bool switched = false;
    bool buttonBlocked = false;
    bool noProcesses = false;
    bool noNewRequest = false;
    bool sessionPreserved = false;
    bool statusPreserved = false;
    QTimer dismissUnexpectedDialog;
    connect(&dismissUnexpectedDialog, &QTimer::timeout, &first, [] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) message->accept();
    });
    dismissUnexpectedDialog.start(1);
    connect(runner->runSession(), &RunSession::stateChanged, &first, [&](RunSession::State state) {
        if (state != RunSession::State::Running || switched) return;
        switched = true;
        const QString output = runner->runSession()->outputDirectory();
        const QString nativeStatus = status->text();
        engine->setCurrentIndex(engine->findData(QStringLiteral("command_line")));
        solverId->setText(QStringLiteral("maccormack"));
        buttonBlocked = !launch->isEnabled();
        runner->launch(); // A direct invocation must enforce the same guard.
        noProcesses = ProcessesAreStopped(*runner);
        noNewRequest = QDir(requestsRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot) == requestsBefore;
        sessionPreserved = runner->runSession()->state() == RunSession::State::Running &&
            runner->runSession()->outputDirectory() == output;
        statusPreserved = status->text() == nativeStatus;
        runner->cancel();
    });
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    runner->launch();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 10000);
    QVERIFY(switched);
    QCOMPARE(runner->runProfile().engine, RunEngine::CommandLine);
    QVERIFY(buttonBlocked);
    QVERIFY(noProcesses);
    QVERIFY(noNewRequest);
    QVERIFY(sessionPreserved);
    QVERIFY(statusPreserved);
    QVERIFY(!completion.front().front().toBool());
    QCOMPARE(runner->runSession()->state(), RunSession::State::Cancelled);
    QVERIFY(!runner->hasActiveRun());
    QVERIFY(ProcessesAreStopped(*runner));
}

void SolverPluginWorkflowTests::canonicalLaunchRunsSnapshotOfTheAcceptedScenario()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    const QString path = root.filePath("scenario.json");
    QVERIFY(Write(input, Grid));
    auto config = ScenarioDocument::newCoastalConfiguration();
    config.remove("coastal_data");
    config.insert("solver", QJsonObject{{"id", "sdk-example"}, {"version", "1.0.0"}, {"options", QJsonObject{}}});
    config.insert("inputs", QJsonArray{QJsonObject{{"role", "bathymetry"}, {"path", input},
        {"sha256", QString::fromLatin1(QCryptographicHash::hash(Grid, QCryptographicHash::Sha256).toHex())}}});
    auto bathymetry = config.value("bathymetry").toObject();
    bathymetry.insert("asset_role", "bathymetry");
    config.insert("bathymetry", bathymetry);
    auto grid = config.value("grid").toObject();
    grid.insert("rows", 2); grid.insert("columns", 3);
    for (const auto* axis : {"x", "y"}) grid.insert(axis, QJsonObject{{"spacing_model", "constant"}, {"step", 5.0}});
    config.insert("grid", grid);
    config.insert("time", QJsonObject{{"steps", 3}, {"step_seconds", 0.25}, {"horizon_seconds", 0.75}});
    auto output = config.value("output").toObject();
    output.insert("snapshot_interval_steps", 3);
    output.insert("save_velocities", false); // Preserve the canonical-draft regression on v1.
    output.insert("save_bathymetry", true);
    config.insert("output", output);
    const QByteArray original = QJsonDocument(config).toJson();
    QVERIFY(Write(path, original));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->setRunProfile(ExampleProfile()));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* scenario = window.findChild<ScenarioEditor*>();
    QVERIFY(scenario && scenario->isShared());
    QString error;
    QVERIFY2(scenario->openConfig(path, &error), qPrintable(error));
    auto* steps = scenario->findChild<QLineEdit*>("time.steps");
    auto* horizon = scenario->findChild<QLineEdit*>("time.horizon_seconds");
    QVERIFY(steps && horizon);
    steps->setText("5"); horizon->setText("1.25");
    QVERIFY(scenario->prepareForRun());
    QVERIFY(!scenario->isDirty());
    QVERIFY(project->runProfile().canonicalConfigPath.isEmpty());
    QCOMPARE(Read(path), original);

    // Launch runs an immutable snapshot of the accepted scenario through the DLL;
    // the imported file is only the scenario's origin and stays as it was.
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    QVERIFY(runner);
    QTRY_VERIFY(runner->findChild<QPushButton*>(QStringLiteral("launchSimulationButton"))->isEnabled());
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    runner->launch();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 10000);
    QVERIFY2(completion.front().front().toBool(), qPrintable(runner->runSession()->log()));
    QCOMPARE(Read(path), original);
    const auto capture = CanonicalScenarioCapture::capture(*project, &error);
    QVERIFY2(capture, qPrintable(error));
    const QString snapshot = QDir(ApplicationStoragePaths::standard().durableRoot).filePath(
        QStringLiteral("scenario-snapshots/%1.json").arg(QString::fromLatin1(
            QCryptographicHash::hash(capture->canonicalBytes(), QCryptographicHash::Sha256).toHex())));
    QCOMPARE(Read(snapshot), capture->canonicalBytes());
    // The same accepted scenario can be queued; the entry owns its own copy.
    auto* enqueue = runner->findChild<QPushButton*>(QStringLiteral("enqueueSolverRunButton"));
    QVERIFY(enqueue);
    QTRY_VERIFY(enqueue->isEnabled());
    enqueue->click();
    QTRY_VERIFY_WITH_TIMEOUT(!runner->hasActiveRun(), 15000);
    auto* queueStatus = runner->findChild<QLabel*>(QStringLiteral("solverQueueStatus"));
    QVERIFY(queueStatus);
    QVERIFY2(queueStatus->text().contains(QStringLiteral("Queued ")), qPrintable(queueStatus->text()));
    const QString package = completion.front().at(1).toString();
    QFile manifest(QDir(package).filePath("run_manifest.json"));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    const auto effective = QJsonDocument::fromJson(manifest.readAll()).object().value("effective_config").toObject();
    QCOMPARE(effective.value("time").toObject().value("steps").toInt(), 5);
    QCOMPARE(effective.value("time").toObject().value("horizon_seconds").toDouble(), 1.25);
    ResultDataset result;
    QVERIFY2(result.loadRunPackage(package, completion.front().at(2).toString(), &error), qPrintable(error));
    // Canonical interval 3 remains authoritative over the profile default 1;
    // the independently requested static bathymetry is an additional layer.
    QList<quint64> etaSteps;
    QString bathymetryId;
    for (const auto& datasetId : result.datasetIds()) {
        const auto metadata = result.datasetMetadata(datasetId);
        QVERIFY(metadata);
        if (metadata->datasetType == QStringLiteral("water_surface_elevation")) etaSteps.append(metadata->timestep);
        else if (metadata->datasetType == QStringLiteral("bathymetry_depth")) {
            QVERIFY(bathymetryId.isEmpty());
            bathymetryId = datasetId;
            QCOMPARE(metadata->units, QStringLiteral("m"));
            QCOMPARE(metadata->timestep, quint64{5});
            QCOMPARE(metadata->timeSeconds, 1.25);
        }
    }
    std::sort(etaSteps.begin(), etaSteps.end());
    QCOMPARE(etaSteps, QList<quint64>({0, 3, 5}));
    QVERIFY(!bathymetryId.isEmpty());
    QCOMPARE(result.datasetIds().size(), qsizetype{4});
    const auto savedDepth = result.frame(bathymetryId);
    QVERIFY(savedDepth);
    QCOMPARE(savedDepth->rows, 2); QCOMPARE(savedDepth->cols, 3);
    QVERIFY(savedDepth->values == std::vector<double>({10, 20, 30, 40, 50, 60}));
}

void SolverPluginWorkflowTests::noLibraryLeavesPreparationAndViewingAvailable()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    QVERIFY(Write(input, Grid));
    ParameterSet parameters;
    SimulationRunnerWidget runner;
    runner.setParameterSet(&parameters);
    runner.setInputPaths({}, input);
    auto profile = runner.runProfile();
    QCOMPARE(profile.engine, RunEngine::SolverLibrary);
    // A usable legacy toolchain must not become an implicit fallback.
    const QString executable = QCoreApplication::applicationFilePath();
    profile.toolchain = {executable, executable, executable};
    profile.solverLibraryPath = root.filePath("not-installed.dll");
    runner.setRunProfile(profile);
    auto* launch = runner.findChild<QPushButton*>("launchSimulationButton");
    auto* status = runner.findChild<QLabel*>("simulationStatus");
    QVERIFY(launch && status);
    QVERIFY(!launch->isEnabled());
    QVERIFY(status->text().contains("No compatible solver"));
    QVERIFY(status->text().contains("Preparation and viewing"));
    QSignalSpy completion(&runner, &SimulationRunnerWidget::simulationFinished);
    runner.launch();
    QVERIFY(!runner.hasActiveRun());
    QVERIFY(ProcessesAreStopped(runner));
    QCOMPARE(completion.count(), 0);
    GridDataset independentlyPrepared;
    QVERIFY(independentlyPrepared.loadFile(input));
    QCOMPARE(independentlyPrepared.value(1, 2), 60.0);
}

void SolverPluginWorkflowTests::profileRestoreDoesNotInspectOrStartAnIncompatibleLibrary()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    QVERIFY(Write(input, Grid));
    ParameterSet parameters;
    parameters.setTimesteps(2);
    SimulationRunnerWidget runner;
    runner.setParameterSet(&parameters);
    runner.setInputPaths({}, input);
    auto profile = ExampleProfile();
    profile.solverLibraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_ABI_MISMATCH);
    QSignalSpy completion(&runner, &SimulationRunnerWidget::simulationFinished);
    runner.setRunProfile(profile);
    QVERIFY(!runner.hasActiveRun());
    QCOMPARE(runner.runSession()->state(), RunSession::State::Idle);
    QCOMPARE(completion.count(), 0);
    auto* status = runner.findChild<QLabel*>("simulationStatus");
    auto* launch = runner.findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(status && launch && launch->isEnabled());
    QVERIFY(status->text().contains("checked at start"));
    launch->click();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 10000);
    QVERIFY(!completion.front().front().toBool());
    QCOMPARE(runner.runSession()->state(), RunSession::State::Failed);
    QVERIFY2(runner.runSession()->log().contains("ABI", Qt::CaseInsensitive), qPrintable(runner.runSession()->log()));
    QVERIFY(!runner.hasActiveRun());
    QVERIFY(ProcessesAreStopped(runner));
    QVERIFY(!QFileInfo::exists(completion.front().at(1).toString()));
    const QString key = QStringLiteral("dll:") + completion.front().at(2).toString();
    const auto failed = FindHistory(key);
    QVERIFY(failed && failed->solverJob);
    QCOMPARE(failed->state, RunCatalogState::Failed);
    SimulationRunnerWidget cold;
    QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(cold.findChild<QListWidget*>("runHistoryList"),key),10000);
    QVERIFY(!cold.hasActiveRun());
    QVERIFY(ProcessesAreStopped(cold));
}

void SolverPluginWorkflowTests::preparedHdf5RunsAndVisualizesThroughThePublicDll()
{
    QTemporaryDir root;
    const QString asc = root.filePath("source.asc");
    const QString hdf5 = root.filePath("prepared.h5");
    QVERIFY(Write(asc, Grid));
    GridDataset original;
    QString error;
    QVERIFY2(original.loadASC(asc, &error), qPrintable(error));
    QVERIFY2(original.saveHdf5(hdf5, &error), qPrintable(error));
    QVERIFY(QFile::remove(asc));
    auto project = QSharedPointer<Project>::create();
    QVERIFY2(project->gridDataset()->loadFile(hdf5, &error), qPrintable(error));
    project->setBathymetryPath(hdf5);
    project->parameterSet()->setTimesteps(3);
    project->parameterSet()->setDeltaT(0.125);
    QVERIFY(project->setRunProfile(ExampleProfile(), &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(runner && viewer);
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(launch && launch->isEnabled());
    QSignalSpy completion(runner, &SimulationRunnerWidget::simulationFinished);
    launch->click();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 10000);
    QVERIFY2(completion.front().front().toBool(), qPrintable(runner->runSession()->log()));
    QCOMPARE(runner->runSession()->state(), RunSession::State::Finished);
    QCOMPARE(completion.front().at(3).value<RunEngine>(), RunEngine::SolverLibrary);
    QVERIFY(ProcessesAreStopped(*runner));
    const QString package = completion.front().at(1).toString();
    const QString runId = completion.front().at(2).toString();
    const auto manifest = TerminalRunManifest::load(package, runId);
    QVERIFY2(manifest.isValid() && manifest.succeeded(), qPrintable(manifest.error()));
    QTRY_VERIFY_WITH_TIMEOUT(viewer->activeResultDataset() && viewer->activeFrame(), 10000);
    const auto journal = FindHistory(QStringLiteral("dll:") + runId);
    QVERIFY(journal && journal->solverJob);
    QCOMPARE(viewer->activeResultDataset()->manifestSha256(),
        journal->solverJob->outcome.value("package_manifest_sha256").toString());
    QCOMPARE(viewer->activeResultDataset()->runId(), runId);
    QCOMPARE(viewer->activeFrame()->rows, 2);
    QCOMPARE(viewer->activeFrame()->cols, 3);
    auto* results = viewer->activeResultDataset();
    bool initialChecked = false;
    bool finalChecked = false;
    for (const QString& id : results->datasetIds()) {
        const auto metadata = results->datasetMetadata(id);
        QVERIFY(metadata.has_value());
        if (metadata->datasetType != QStringLiteral("water_surface_elevation")) continue;
        if (metadata->timestep == 0) {
            const auto frame = results->frame(id);
            QVERIFY(frame);
            QCOMPARE(frame->value(0, 0), 0.1);
            QCOMPARE(frame->value(1, 2), 0.6);
            initialChecked = true;
        }
        if (metadata->timestep == 3) {
            QCOMPARE(metadata->timeSeconds, 0.375);
            finalChecked = true;
        }
    }
    QVERIFY(initialChecked && finalChecked);
    // The complete calculation remains usable as a portable project after
    // its original grid disappears; the DLL remains a machine setting.
    const QString savedProject = root.filePath("calculated.tsunamiproj");
    QVERIFY2(project->saveProject(savedProject, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    QVERIFY(QFile::remove(hdf5));
    Project reopened;
    QVERIFY2(reopened.loadProject(savedProject, &error), qPrintable(error));
    QCOMPARE(reopened.runProfile().engine, RunEngine::SolverLibrary);
    QCOMPARE(reopened.runProfile().solverLibraryPath, ExampleProfile().solverLibraryPath);
    QVERIFY(reopened.gridDataset()->isLoaded());
    QCOMPARE(reopened.gridDataset()->value(1, 2), 60.0);
    // Workspace result layers carry each admitted package. The legacy single
    // resultDirectory field is not the source of multi-run layer state.
    QString restoredPackage;
    for (const auto& layer : reopened.layers()) {
        if (layer.kind != WorkspaceLayerKind::ResultField &&
            layer.kind != WorkspaceLayerKind::TimeFrame) continue;
        QVERIFY(layer.sourcePath.startsWith(reopened.embeddedAssetDirectory() + '/'));
        if (restoredPackage.isEmpty()) restoredPackage = layer.sourcePath;
        else QCOMPARE(layer.sourcePath, restoredPackage);
    }
    QVERIFY(!restoredPackage.isEmpty());
    ResultDataset retainedResults;
    QVERIFY2(retainedResults.loadRunPackage(restoredPackage, runId, &error), qPrintable(error));
    QCOMPARE(retainedResults.timesteps(), QList<int>({0, 1, 2, 3}));
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_SOLVER_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        const QString retainedProject = QDir(evidence).filePath("ui-calculated-project.tsunamiproj");
        QVERIFY(!QFileInfo::exists(retainedProject));
        QVERIFY(QFile::copy(savedProject, retainedProject));
        const QString retained = QDir(evidence).filePath("ui-plugin-run");
        QVERIFY(!QFileInfo::exists(retained));
        QVERIFY(QDir().mkpath(retained));
        QVERIFY(QFile::copy(QDir(package).filePath("run_manifest.json"), QDir(retained).filePath("run_manifest.json")));
        for (const auto& artifact : manifest.artifacts()) {
            const QString destination = QDir(retained).filePath(artifact.relativePath);
            QVERIFY(QDir().mkpath(QFileInfo(destination).absolutePath()));
            QVERIFY(QFile::copy(manifest.artifactPath(artifact.id), destination));
        }
    }
}

void SolverPluginWorkflowTests::actualCancelButtonStopsTheLibraryWithoutPublishingResults()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    QVERIFY(Write(input, Grid));
    ParameterSet parameters;
    parameters.setTimesteps(10000000);
    auto profile = ExampleProfile();
    profile.snapshotIntervalSteps = 10000000;
    SimulationRunnerWidget runner;
    runner.setParameterSet(&parameters);
    runner.setInputPaths({}, input);
    runner.setRunProfile(profile);
    auto* launch = runner.findChild<QPushButton*>("launchSimulationButton");
    auto* cancel = runner.findChild<QPushButton*>("cancelSimulationButton");
    QVERIFY(launch && cancel && launch->isEnabled());
    bool clicked = false;
    connect(runner.runSession(), &RunSession::stateChanged, &runner, [&](RunSession::State state) {
        if (state == RunSession::State::Running && !clicked) {
            clicked = true;
            cancel->click();
        }
    });
    QSignalSpy completion(&runner, &SimulationRunnerWidget::simulationFinished);
    launch->click();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(), 1, 10000);
    QVERIFY(clicked);
    QVERIFY(!completion.front().front().toBool());
    QCOMPARE(runner.runSession()->state(), RunSession::State::Cancelled);
    QVERIFY(!QFileInfo::exists(completion.front().at(1).toString()));
    QVERIFY(!runner.hasActiveRun());
    QVERIFY(ProcessesAreStopped(runner));
    const QString key = QStringLiteral("dll:") + completion.front().at(2).toString();
    const auto cancelled = FindHistory(key);
    QVERIFY(cancelled && cancelled->solverJob);
    QCOMPARE(cancelled->state, RunCatalogState::Cancelled);
    SimulationRunnerWidget cold;
    QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(cold.findChild<QListWidget*>("runHistoryList"),key),10000);
    QVERIFY(!cold.hasActiveRun());
    QVERIFY(ProcessesAreStopped(cold));
}

void SolverPluginWorkflowTests::librarySelectionPersistsAsMachineConfiguration()
{
    QTemporaryDir root;
    const QString input = root.filePath("terrain.asc");
    QVERIFY(Write(input, Grid));
    Project project;
    project.setBathymetryPath(input);
    const auto profile = ExampleProfile();
    QVERIFY(project.setRunProfile(profile));
    const QString destination = root.filePath("portable.tsunamiproj");
    ProjectStoragePlan plan;
    QString error;
    QVERIFY2(ProjectStorage::prepare(project.document(), {}, destination,
        ProjectStorageMode::Hdf5EmbeddedAll, plan, &error), qPrintable(error));
    QCOMPARE(plan.files.size(), qsizetype{1});
    for (const auto& entry : plan.files) QVERIFY(entry.sourcePath != profile.solverLibraryPath);
    QVERIFY2(ProjectStorage::write(plan, destination, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(destination, &error), qPrintable(error));
    QCOMPARE(reopened.runProfile().engine, RunEngine::SolverLibrary);
    QCOMPARE(reopened.runProfile().solverLibraryPath, profile.solverLibraryPath);
    QCOMPARE(reopened.runProfile().solverId, QStringLiteral("sdk-example"));
}

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiSolverPluginWorkflow-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto arguments = QCoreApplication::arguments();
    if (arguments.size() == 5 && arguments.at(1) == QStringLiteral("--make-abandoned-history")) {
        Project source;
        source.setBathymetryPath(arguments.at(4));
        source.setRunProfile(ExampleProfile());
        auto snapshot = source.document();
        snapshot.setParameterSnapshot(source.parameterSet()->toSnapshot());
        QString error;
        auto journal = SolverRunStore::begin(arguments.at(2), arguments.at(3), snapshot, {}, &error);
        if (!journal) return 3;
        // Simulate a process ending before any terminal publication without
        // terminating another PID or loading a numerical module.
        journal.release();
        return 0;
    }
    SolverPluginWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "SolverPluginWorkflowTests.moc"
