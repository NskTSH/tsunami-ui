#include "io/AsyncProjectStorage.h"
#include "model/GridDataset.h"
#include "model/Project.h"
#include "model/ParameterSet.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/GridViewerWidget.h"
#include "ui/HybridOverlay.h"
#include "ui/ProjectStorageDialog.h"
#include "ui/ScenarioEditor.h"
#include "ui/SimulationRunnerWidget.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsTextItem>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <functional>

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
const QByteArray Grid("ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-2 -1\n0 1\n");

class OnStorageShown final : public QObject
{
public:
    std::function<void()> edit;
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Show && watched->objectName() == QStringLiteral("projectStorageProgress") && edit) {
            auto once = std::move(edit);
            edit = {};
            once();
        }
        return false;
    }
};
}

class ProjectStorageWorkflowTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void storageChoiceOnlyExposesDataContents();
    void embeddedHybridOverlaySurvivesRelocation_data();
    void embeddedHybridOverlaySurvivesRelocation();
    void workerSaveAndOpenPublishOnOwnerThread_data();
    void workerSaveAndOpenPublishOnOwnerThread();
    void cancellationPreservesExistingFile();
    void invalidOpenPreservesCurrentWindow();
    void sharedWindowScenarioGuardSavesOrCancels();
    void conflictingScenarioDraftsRemainUnsaved();
    void closingDiscardedScenarioDoesNotAskTwice();
    void canonicalLaunchSettlesPendingScenarioEdits_data();
    void canonicalLaunchSettlesPendingScenarioEdits();
    void closingAfterSaveKeepsNewerWorkspaceEdits();
};

void ProjectStorageWorkflowTests::canonicalLaunchSettlesPendingScenarioEdits_data()
{
    QTest::addColumn<bool>("library");
    QTest::addColumn<bool>("invalid");
    QTest::addColumn<bool>("invalidDisk");
    QTest::newRow("dll-cancel") << true << false << false;
    QTest::newRow("cli-cancel") << false << false << false;
    QTest::newRow("dll-invalid") << true << true << false;
    QTest::newRow("cli-invalid") << false << true << false;
    QTest::newRow("dll-invalid-file") << true << false << true;
    QTest::newRow("cli-invalid-file") << false << false << true;
}

void ProjectStorageWorkflowTests::canonicalLaunchSettlesPendingScenarioEdits()
{
    QFETCH(bool, library);
    QFETCH(bool, invalid);
    QFETCH(bool, invalidDisk);
    QTemporaryDir root;
    const QString path = root.filePath("scenario.json");
    QVERIFY(Write(path, QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson()));
    auto project = QSharedPointer<Project>::create();
    MainWindow first(project, {}, nullptr, retirement_.coordinator()), second(project, {}, nullptr, retirement_.coordinator());
    QString error;
    QVERIFY(first.scenarioEditor_->openConfig(path, &error));
    QVERIFY(second.scenarioEditor_->openConfig(path, &error));
    auto profile = project->document().runProfile();
    profile.engine = library ? RunEngine::SolverLibrary : RunEngine::CommandLine;
    profile.solverLibraryPath = root.filePath("unavailable.dll");
    profile.toolchain = {root.filePath("backend.exe"), root.filePath("runner.exe"), root.filePath("config.exe")};
    QVERIFY(project->setRunProfile(profile, &error));
    auto* rows = second.scenarioEditor_->findChild<QLineEdit*>("grid.rows");
    QVERIFY(rows);
    const auto acceptedRows = [&project] {
        return project->document().scenarioDraft()->configuration.value("grid").toObject().value("rows");
    };
    const QJsonValue rowsBefore = acceptedRows();
    // Direct launch settles pending text of every view of the project into its
    // accepted scenario draft (no Save question: the imported file is only the
    // origin and is never rewritten); invalid text vetoes the launch and stays.
    if (invalidDisk) QVERIFY(Write(path, "{}"));
    else rows->setText(invalid ? "unfinished-number" : "7");
    const QByteArray original = Read(path);
    first.statusBar()->clearMessage();
    auto* runnerStatus = first.simRunner_->findChild<QLabel*>(QStringLiteral("simulationStatus"));
    QVERIFY(runnerStatus);
    const QString statusBefore = runnerStatus->text();
    // The external tool chain of the CLI rows is missing: its refusal is a message box.
    int messages = 0;
    QTimer respond;
    connect(&respond, &QTimer::timeout, &first, [&messages] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            ++messages;
            message->accept();
        }
    });
    respond.start(1);
    QSignalSpy completion(first.simRunner_, &SimulationRunnerWidget::simulationFinished);
    first.simRunner_->launch();
    respond.stop();
    if (invalid) {
        QVERIFY(second.scenarioEditor_->isDirty());
        QVERIFY(!second.scenarioEditor_->hasValidEdits());
        QCOMPARE(acceptedRows(), rowsBefore);
    } else {
        QVERIFY(!second.scenarioEditor_->isDirty());
        QVERIFY(second.scenarioEditor_->hasValidEdits());
        QCOMPARE(acceptedRows(), invalidDisk ? rowsBefore : QJsonValue(7));
    }
    // Nothing started here (no solver is installed), and the user is told why.
    QVERIFY(messages > 0 || !first.statusBar()->currentMessage().isEmpty() || runnerStatus->text() != statusBefore);
    QCOMPARE(Read(path), original);
    QCOMPARE(completion.count(), 0);
    QVERIFY(!first.simRunner_->hasActiveRun());
}

void ProjectStorageWorkflowTests::closingAfterSaveKeepsNewerWorkspaceEdits()
{
    QTemporaryDir root;
    const QString target = root.filePath("project.tsunamiproj");
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->saveProject(target));
    UiRetirementObservedWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    project->parameterSet()->setTimesteps(17);
    OnStorageShown change;
    change.edit = [&] { project->parameterSet()->setTimesteps(99); };
    qApp->installEventFilter(&change);
    int questions = 0;
    QTimer respond;
    connect(&respond, &QTimer::timeout, &window, [&] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            ++questions;
            if (auto* button = message->button(QMessageBox::Save)) button->click();
            else message->accept();
        }
    });
    respond.start(1);
    QVERIFY(!window.close());
    QCOMPARE(window.acceptedCloseCount(), 0);
    QVERIFY(project->ioRetirementGroup()->isAdmissionOpen());
    qApp->removeEventFilter(&change);
    QVERIFY(questions > 0);
    QVERIFY(!change.edit);
    QVERIFY(window.isVisible());
    QVERIFY(project->isDirty());
    QCOMPARE(project->parameterSet()->timesteps(), 99);
    Project saved;
    QString error;
    QVERIFY2(saved.loadProject(target, &error), qPrintable(error));
    QCOMPARE(saved.parameterSet()->timesteps(), 17);
}

void ProjectStorageWorkflowTests::storageChoiceOnlyExposesDataContents()
{
    ProjectStorageDialog dialog(ProjectStorageMode::EmbeddedInputs);
    auto* mode = dialog.findChild<QComboBox*>("projectStorageMode");
    auto* description = dialog.findChild<QLabel*>("projectStorageDescription");
    QVERIFY(mode && description);
    QCOMPARE(mode->count(), 3);
    QCOMPARE(dialog.selectedMode(), ProjectStorageMode::Hdf5EmbeddedInputs);
    QVERIFY(description->text().contains("remain external"));
    mode->setCurrentIndex(mode->findData(static_cast<int>(ProjectStorageMode::Hdf5EmbeddedAll)));
    QCOMPARE(dialog.selectedMode(), ProjectStorageMode::Hdf5EmbeddedAll);
    QVERIFY(description->text().contains("original files are removed"));
    mode->setCurrentIndex(mode->findData(static_cast<int>(ProjectStorageMode::ExternalLinks)));
    QVERIFY(description->text().contains("relative links"));
    mode->setCurrentIndex(mode->findData(static_cast<int>(ProjectStorageMode::Hdf5EmbeddedInputs)));
    QCOMPARE(dialog.selectedMode(), ProjectStorageMode::Hdf5EmbeddedInputs);
    QVERIFY(description->text().contains("remain external"));
    mode->setCurrentIndex(mode->findData(static_cast<int>(ProjectStorageMode::Hdf5EmbeddedAll)));
    QCOMPARE(dialog.selectedMode(), ProjectStorageMode::Hdf5EmbeddedAll);
    QVERIFY(description->text().contains("original files are removed"));
    for (int index = 0; index < mode->count(); ++index) {
        QVERIFY(!mode->itemText(index).contains("HDF5", Qt::CaseInsensitive));
        QVERIFY(!mode->itemText(index).contains("ZIP", Qt::CaseInsensitive));
        mode->setCurrentIndex(index);
        QVERIFY(!description->text().contains("HDF5", Qt::CaseInsensitive));
        QVERIFY(!description->text().contains("ZIP", Qt::CaseInsensitive));
    }
    ProjectStorageDialog legacy(ProjectStorageMode::EmbeddedAll);
    QCOMPARE(legacy.selectedMode(), ProjectStorageMode::Hdf5EmbeddedAll);
    for (auto* label : dialog.findChildren<QLabel*>()) {
        QVERIFY(!label->text().contains("HDF5", Qt::CaseInsensitive));
        QVERIFY(!label->text().contains("ZIP", Qt::CaseInsensitive));
    }
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
    QCOMPARE(accepted.count(), 1);
}

void ProjectStorageWorkflowTests::embeddedHybridOverlaySurvivesRelocation_data()
{
    QTest::addColumn<ProjectStorageMode>("storageMode");
    QTest::newRow("hdf5-all") << ProjectStorageMode::Hdf5EmbeddedAll;
    QTest::newRow("zip-inputs") << ProjectStorageMode::EmbeddedInputs;
}

void ProjectStorageWorkflowTests::embeddedHybridOverlaySurvivesRelocation()
{
    QFETCH(ProjectStorageMode, storageMode);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QDir directory(root.path());
    QVERIFY(directory.mkpath(QStringLiteral("source/overlay/mesh")));
    QVERIFY(directory.mkdir(QStringLiteral("project")));
    const QString bathymetry = root.filePath(QStringLiteral("source/grid.asc"));
    const QString description = root.filePath(QStringLiteral("source/overlay/mcdg.json"));
    const auto nodeFile = QStringLiteral("mesh/nodes.txt");
    const auto triangleFile = QStringLiteral("mesh/triangles.txt");
    const auto valueFile = QStringLiteral("../description");
    const QDir overlayDir = QFileInfo(description).absoluteDir();
    const QStringList dependencies{nodeFile, triangleFile, valueFile};
    QVERIFY(Write(bathymetry, Grid));
    QVERIFY(Write(overlayDir.filePath(nodeFile), "1 0\n1 1\n0 0\n"));
    QVERIFY(Write(overlayDir.filePath(triangleFile), "0 1 2\n"));
    QVERIFY(Write(overlayDir.filePath(valueFile), "3.25\n"));
    QVERIFY(Write(description, R"json({
        "format": "nsktsh-hybrid-overlay", "version": 1,
        "grid": {"rows": 2, "columns": 2, "dx_m": 1, "dy_m": 1},
        "strips": [{"begin": 0, "end": 1, "method": "MC"},
                   {"begin": 1, "end": 2, "method": "DG"}],
        "mesh": {"node_registration": "cell_center_y_from_south",
                 "nodes": "mesh/nodes.txt", "triangles": "mesh/triangles.txt",
                 "element_values": "../description"}
    })json"));

    QString error;
    const auto originalOverlay = LoadHybridOverlay(description, &error);
    QVERIFY2(originalOverlay, qPrintable(error));
    Project project;
    project.setBathymetryPath(bathymetry);
    QVERIFY2(project.gridDataset()->loadFile(bathymetry, &error), qPrintable(error));
    const QString group = project.addMapOverlayLayers(description, QStringLiteral("MC/DG"), &error);
    QVERIFY2(!group.isEmpty(), qPrintable(error));
    QCOMPARE(ProjectStorage::externalHybridOverlayLinks(project.document(), {}, ProjectStorageMode::ExternalLinks),
             QStringList{description});
    QVERIFY(ProjectStorage::externalHybridOverlayLinks(project.document(), {}, storageMode).isEmpty());
    const auto checkSources = [&group](const WorkspaceDocument& document, const QString& expected) {
        qsizetype hybridLayers = 0;
        qsizetype derivedLayers = 0;
        for (const auto& layer : document.layers()) {
            if (layer.kind != WorkspaceLayerKind::MapOverlay) continue;
            if (MapOverlayRole::IsHybrid(layer.datasetId)) {
                QCOMPARE(layer.parentId, group);
                QCOMPARE(layer.sourcePath, expected);
                ++hybridLayers;
            } else {
                QVERIFY(layer.sourcePath.isEmpty());
                ++derivedLayers;
            }
        }
        QCOMPARE(hybridLayers, qsizetype(4));
        QVERIFY(derivedLayers > 0);
    };
    {
        const QString linked = root.filePath(QStringLiteral("external.tsunamiproj"));
        QVERIFY2(project.saveProject(linked, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
        ProjectStorageDocument external;
        QVERIFY2(ProjectStorage::read(linked, external, &error), qPrintable(error));
        checkSources(external.document, description);
    }
    const QString target = root.filePath(QStringLiteral("project/embedded.tsunamiproj"));
    QVERIFY2(project.saveProject(target, storageMode, &error), qPrintable(error));
    QVERIFY(directory.rename(QStringLiteral("project"), QStringLiteral("moved")));
    QVERIFY(directory.rename(QStringLiteral("source"), QStringLiteral("originals")));
    QVERIFY(!QFileInfo::exists(description));

    const QString moved = root.filePath(QStringLiteral("moved/embedded.tsunamiproj"));
    ProjectStorageDocument opened;
    QVERIFY2(ProjectStorage::read(moved, opened, &error, {}, root.filePath(QStringLiteral("cache"))), qPrintable(error));
    const auto layers = opened.document.layers();
    const auto firstPart = std::find_if(layers.cbegin(), layers.cend(), [&group](const WorkspaceLayerData& layer) {
        return layer.parentId == group && layer.kind == WorkspaceLayerKind::MapOverlay;
    });
    QVERIFY(firstPart != layers.cend());
    const QString embedded = firstPart->sourcePath;
    QVERIFY2(embedded.startsWith(opened.assetDirectory + QLatin1Char('/')), qPrintable(embedded));
    checkSources(opened.document, embedded);
    QCOMPARE(Read(embedded), Read(root.filePath(QStringLiteral("originals/overlay/mcdg.json"))));
    for (const auto& dependency : dependencies) {
        const auto original = QDir(root.filePath(QStringLiteral("originals/overlay"))).absoluteFilePath(dependency);
        const auto copy = QFileInfo(embedded).absoluteDir().absoluteFilePath(dependency);
        QVERIFY(QFileInfo(copy).isFile());
        QCOMPARE(Read(copy), Read(original));
    }
    {
        const QString tamperedPath = root.filePath(QStringLiteral("changed-table.tsunamiproj"));
        ProjectStoragePlan plan;
        QVERIFY2(ProjectStorage::prepare(opened.document, moved, tamperedPath, storageMode, plan, &error),
                 qPrintable(error));
        const auto table = QDir::cleanPath(QFileInfo(embedded).absoluteDir().absoluteFilePath(valueFile));
        const auto asset = std::find_if(plan.files.cbegin(), plan.files.cend(), [&table](const ProjectArchiveFile& file) {
            return ProjectStorage::sameFilePath(file.sourcePath, table);
        });
        QVERIFY(asset != plan.files.cend());
        QCOMPARE(asset->expectedSha256.size(), qsizetype(64));
        const QByteArray originalValues = Read(table);
        QVERIFY(Write(table, "4.25\n"));
        QVERIFY(!ProjectStorage::write(plan, tamperedPath, &error));
        QVERIFY2(error.contains(QStringLiteral("SHA-256")), qPrintable(error));
        QVERIFY(!QFileInfo::exists(tamperedPath));
        QVERIFY(Write(table, originalValues));

        const QString incompletePath = root.filePath(QStringLiteral("missing-table.tsunamiproj"));
        QVERIFY2(ProjectStorage::prepare(opened.document, moved, incompletePath, storageMode, plan, &error),
                 qPrintable(error));
        QCOMPARE(plan.files.removeIf([&table](const ProjectArchiveFile& file) {
            return ProjectStorage::sameFilePath(file.sourcePath, table);
        }), qsizetype(1));
        QVERIFY2(ProjectStorage::write(plan, incompletePath, &error), qPrintable(error));
        ProjectStorageDocument incomplete;
        QVERIFY(!ProjectStorage::read(incompletePath, incomplete, &error, {}, root.filePath(QStringLiteral("cache"))));
        QVERIFY2(error.contains(QFileInfo(valueFile).fileName()), qPrintable(error));
    }
    auto reopened = QSharedPointer<Project>::create();
    MainWindow window(reopened, {}, nullptr, retirement_.coordinator());
    auto* tiles = window.findChild<TileProvider*>();
    QVERIFY(tiles);
    tiles->setDownloadsEnabled(false);
    tiles->setCacheDir(root.filePath(QStringLiteral("tiles")));
    QVERIFY2(reopened->adoptProjectStorage(moved, std::move(opened), &error), qPrintable(error));
    QVERIFY(reopened->gridDataset()->isLoaded());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    QTRY_COMPARE(viewer->hybridOverlayPath(), embedded);
    const auto overlay = viewer->scene()->hybridOverlay();
    QVERIFY(overlay);
    QCOMPARE(overlay->strips.size(), originalOverlay->strips.size());
    QCOMPARE(overlay->nodes.size(), originalOverlay->nodes.size());
    QCOMPARE(overlay->triangles.size(), originalOverlay->triangles.size());
    QCOMPARE(overlay->elementValues, originalOverlay->elementValues);
    const auto sceneItems = viewer->scene()->items();
    QVERIFY(std::any_of(sceneItems.cbegin(), sceneItems.cend(), [](QGraphicsItem* item) {
        const auto* label = qgraphicsitem_cast<QGraphicsTextItem*>(item);
        return label && label->toPlainText().contains(QStringLiteral("DG"));
    }));
    {
        const QString linked = root.filePath(QStringLiteral("exported-links.tsunamiproj"));
        QVERIFY2(reopened->saveProject(linked, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
        ProjectStorageDocument exported;
        QVERIFY2(ProjectStorage::read(linked, exported, &error), qPrintable(error));
        const auto links = ProjectStorage::externalHybridOverlayLinks(exported.document, linked, exported.mode);
        QCOMPARE(links.size(), qsizetype(1));
        QVERIFY(!ProjectStorage::sameFilePath(links.front(), embedded));
        const auto copiedOverlay = LoadHybridOverlay(links.front(), &error);
        QVERIFY2(copiedOverlay, qPrintable(error));
        QCOMPARE(copiedOverlay->elementValues, originalOverlay->elementValues);
    }
}

void ProjectStorageWorkflowTests::workerSaveAndOpenPublishOnOwnerThread_data()
{
    QTest::addColumn<bool>("hdf5");
    QTest::newRow("zip64") << false;
    QTest::newRow("hdf5") << true;
}

void ProjectStorageWorkflowTests::workerSaveAndOpenPublishOnOwnerThread()
{
    QFETCH(bool, hdf5);
    QTemporaryDir root;
    const QString source = root.filePath("terrain.asc");
    const QString target = root.filePath("portable.tsunamiproj");
    QVERIFY(Write(source, Grid));
    Project project;
    project.setBathymetryPath(source);
    project.parameterSet()->setTimesteps(321);
    WorkspaceDocument snapshot;
    QString error;
    QVERIFY(project.captureProjectSave(snapshot, &error));
    const auto mode = hdf5 ? ProjectStorageMode::Hdf5EmbeddedInputs : ProjectStorageMode::EmbeddedInputs;
    AsyncProjectStorage save(snapshot, {}, target, mode);
    QSignalSpy progress(&save, &AsyncProjectStorage::storageProgress);
    save.start();
    QTRY_VERIFY_WITH_TIMEOUT(save.isFinished(), 15000);
    save.wait();
    QVERIFY2(save.succeeded(), qPrintable(save.errorString()));
    QVERIFY(progress.count() > 0);
    QVERIFY(project.publishProjectSave(snapshot, target, mode, &error, save.writtenRevision()));
    QVERIFY(QFile::remove(source));
    AsyncProjectStorage open(target);
    open.start();
    QTRY_VERIFY_WITH_TIMEOUT(open.isFinished(), 15000);
    open.wait();
    QVERIFY2(open.succeeded(), qPrintable(open.errorString()));
    Project reopened;
    QVERIFY2(reopened.adoptProjectStorage(target, open.takeDocument(), &error), qPrintable(error));
    QCOMPARE(reopened.thread(), QThread::currentThread());
    QCOMPARE(reopened.parameterSet()->timesteps(), 321);
    QCOMPARE(reopened.storageMode(), mode);
    QVERIFY(QFileInfo::exists(reopened.bathymetryPath()));
}

void ProjectStorageWorkflowTests::cancellationPreservesExistingFile()
{
    QTemporaryDir root;
    const QString target = root.filePath("preserved.tsunamiproj");
    QVERIFY(Write(target, "existing destination"));
    WorkspaceDocument snapshot;
    AsyncProjectStorage worker(snapshot, {}, target, ProjectStorageMode::EmbeddedAll);
    worker.cancel();
    worker.start();
    QTRY_VERIFY_WITH_TIMEOUT(worker.isFinished(), 5000);
    worker.wait();
    QVERIFY(!worker.succeeded());
    QCOMPARE(Read(target), QByteArray("existing destination"));
}

void ProjectStorageWorkflowTests::invalidOpenPreservesCurrentWindow()
{
    QTemporaryDir root;
    const QString bad = root.filePath("broken.tsunamiproj");
    QVERIFY(Write(bad, QByteArray("PK\x03\x04truncated")));
    auto project = QSharedPointer<Project>::create();
    project->setName("Current unsaved project");
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    QTimer dismiss;
    connect(&dismiss, &QTimer::timeout, &window, [] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) message->accept();
    });
    dismiss.start(10);
    QVERIFY(!window.openProjectPath(bad));
    QCOMPARE(window.project_, project);
    QCOMPARE(project->name(), QStringLiteral("Current unsaved project"));
    QVERIFY(project->isDirty());
    QVERIFY(!window.projectFileWork_);
}

void ProjectStorageWorkflowTests::sharedWindowScenarioGuardSavesOrCancels()
{
    QTemporaryDir root;
    const QString scenario = root.filePath("scenario.json");
    const QString destination = root.filePath("project.tsunamiproj");
    QVERIFY(Write(scenario, QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson()));
    const QByteArray externalBefore = Read(scenario);
    auto project = QSharedPointer<Project>::create();
    MainWindow first(project, {}, nullptr, retirement_.coordinator()), second(project, {}, nullptr, retirement_.coordinator());
    QString error;
    QVERIFY2(first.scenarioEditor_->openConfig(scenario, &error), qPrintable(error));
    QVERIFY(project->document().scenarioDraft());
    const auto acceptedBefore = project->document().scenarioDraft()->configuration;
    const auto documentBefore = project->document().encode();
    auto* rows = second.scenarioEditor_->findChild<QLineEdit*>("grid.rows");
    QVERIFY(rows);
    rows->setText("7");
    QVERIFY(QMetaObject::invokeMethod(rows, "editingFinished", Qt::DirectConnection));
    QVERIFY(second.scenarioEditor_->isDirty());
    QSignalSpy history(project.data(), &Project::historyChanged);

    // The shared Save operation has no fictitious independent-file question.
    // Exercise real Cancel on the actual owner close decision before saving.
    int pendingQuestions = 0;
    QStringList unexpectedDialogs;
    QTimer respond;
    connect(&respond, &QTimer::timeout, &second, [&] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            if (message->windowTitle() == QStringLiteral("Pending project scenario")) {
                ++pendingQuestions;
                if (auto* cancel = message->button(QMessageBox::Cancel)) cancel->click();
                else message->reject();
            } else {
                unexpectedDialogs.append(message->windowTitle());
                message->reject();
            }
        }
    });
    respond.start(1);
    QVERIFY(!second.scenarioEditor_->prepareForClose());
    respond.stop();
    QCOMPARE(pendingQuestions, 1);
    QVERIFY2(unexpectedDialogs.isEmpty(), qPrintable(unexpectedDialogs.join('\n')));
    QCOMPARE(history.count(), 0);
    QCOMPARE(project->document().encode(), documentBefore);
    QVERIFY(!QFileInfo::exists(destination));
    QCOMPARE(Read(scenario), externalBefore);
    QCOMPARE(rows->text(), QStringLiteral("7"));
    QVERIFY(second.scenarioEditor_->isDirty());
    QVERIFY(project->ioRetirementGroup()->isAdmissionOpen());

    // Invalid pending text vetoes the whole Save capture without publishing a
    // peer first. Repairing that exact text then permits the same real Save.
    rows->setText("unfinished-number");
    QVERIFY(!project->saveProject(destination, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(project->document().encode(), documentBefore);
    QCOMPARE(history.count(), 0);
    QVERIFY(!QFileInfo::exists(destination));
    QCOMPARE(rows->text(), QStringLiteral("unfinished-number"));
    QCOMPARE(Read(scenario), externalBefore);
    rows->setText("7");
    QVERIFY(QMetaObject::invokeMethod(rows, "editingFinished", Qt::DirectConnection));
    QVERIFY2(project->saveProject(destination, &error), qPrintable(error));
    QCOMPARE(history.count(), 1); // One aggregate authoring publication.
    QVERIFY(!first.scenarioEditor_->isDirty());
    QVERIFY(!second.scenarioEditor_->isDirty());
    QVERIFY(!project->isDirty());
    QCOMPARE(project->document().scenarioDraft()->configuration.value("grid").toObject().value("rows").toInt(), 7);
    QCOMPARE(Read(scenario), externalBefore); // Only explicit Export may write it.
    Project reopened;
    QVERIFY2(reopened.loadProject(destination, &error), qPrintable(error));
    QVERIFY(reopened.document().scenarioDraft());
    QCOMPARE(reopened.document().scenarioDraft()->configuration.value("grid").toObject().value("rows").toInt(), 7);
    QVERIFY(project->undo());
    QCOMPARE(project->document().scenarioDraft()->configuration, acceptedBefore);
    QVERIFY(project->redo());
    QCOMPARE(project->document().scenarioDraft()->configuration.value("grid").toObject().value("rows").toInt(), 7);
    QCOMPARE(Read(scenario), externalBefore);
}

void ProjectStorageWorkflowTests::closingDiscardedScenarioDoesNotAskTwice()
{
    QTemporaryDir root;
    const QString scenario = root.filePath("scenario.json");
    const QString destination = root.filePath("project.tsunamiproj");
    QVERIFY(Write(scenario, QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson()));
    const QByteArray externalBefore = Read(scenario);
    auto project = QSharedPointer<Project>::create();
    UiRetirementObservedWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    QString error;
    QVERIFY2(window.scenarioEditor_->openConfig(scenario, &error), qPrintable(error));
    QVERIFY(project->document().scenarioDraft());
    const auto acceptedBefore = project->document().scenarioDraft()->configuration;
    QVERIFY2(project->saveProject(destination, &error), qPrintable(error));
    auto* rows = window.scenarioEditor_->findChild<QLineEdit*>("grid.rows");
    QVERIFY(rows);
    rows->setText("unfinished-number");
    QVERIFY(window.scenarioEditor_->isDirty());
    QSignalSpy history(project.data(), &Project::historyChanged);
    int pendingQuestions = 0;
    int projectQuestions = 0;
    QStringList unexpectedDialogs;
    QTimer respond;
    connect(&respond, &QTimer::timeout, &window, [&] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            if (message->windowTitle() == QStringLiteral("Unapplied model edits")) {
                ++pendingQuestions;
                if (auto* discard = message->button(QMessageBox::Discard)) discard->click();
                else message->reject();
            } else if (message->windowTitle() == QStringLiteral("Unsaved Project")) {
                ++projectQuestions; // Ordinary changed view layout may need Save.
                if (auto* save = message->button(QMessageBox::Save)) save->click();
                else message->reject();
            } else {
                unexpectedDialogs.append(message->windowTitle());
                message->reject();
            }
        }
    });
    respond.start(1);
    window.close();
    QTRY_COMPARE_WITH_TIMEOUT(window.acceptedCloseCount(), 1, 15000);
    respond.stop();
    QVERIFY(!window.isVisible());
    QCOMPARE(pendingQuestions, 1);
    QVERIFY(projectQuestions <= 1);
    QVERIFY2(unexpectedDialogs.isEmpty(), qPrintable(unexpectedDialogs.join('\n')));
    QCOMPARE(Read(scenario), externalBefore);
    QCOMPARE(history.count(), 0); // Discard did not publish an authoring edit.
    QVERIFY(!project->isDirty());
    QVERIFY(!window.scenarioEditor_->isDirty());
    QCOMPARE(project->document().scenarioDraft()->configuration, acceptedBefore);
    Project reopened;
    QVERIFY2(reopened.loadProject(destination, &error), qPrintable(error));
    QVERIFY(reopened.document().scenarioDraft());
    QCOMPARE(reopened.document().scenarioDraft()->configuration, acceptedBefore);
}

void ProjectStorageWorkflowTests::conflictingScenarioDraftsRemainUnsaved()
{
    QTemporaryDir root;
    const QString scenario = root.filePath("shared.json");
    const QString destination = root.filePath("not-published.tsunamiproj");
    QVERIFY(Write(scenario, QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson()));
    const QByteArray externalBefore = Read(scenario);
    auto project = QSharedPointer<Project>::create();
    MainWindow first(project, {}, nullptr, retirement_.coordinator()), second(project, {}, nullptr, retirement_.coordinator());
    QString error;
    QVERIFY2(first.scenarioEditor_->openConfig(scenario, &error), qPrintable(error));
    QVERIFY(project->document().scenarioDraft());
    const auto acceptedBefore = project->document().encode();
    auto* firstRows = first.scenarioEditor_->findChild<QLineEdit*>("grid.rows");
    auto* secondRows = second.scenarioEditor_->findChild<QLineEdit*>("grid.rows");
    QVERIFY(firstRows && secondRows);
    firstRows->setText("8");
    secondRows->setText("7");
    QVERIFY(QMetaObject::invokeMethod(firstRows, "editingFinished", Qt::DirectConnection));
    QVERIFY(QMetaObject::invokeMethod(secondRows, "editingFinished", Qt::DirectConnection));
    QVERIFY(first.scenarioEditor_->isDirty() && second.scenarioEditor_->isDirty());
    QSignalSpy history(project.data(), &Project::historyChanged);
    QVERIFY(!project->saveProject(destination, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(history.count(), 0);
    QCOMPARE(project->document().encode(), acceptedBefore);
    QVERIFY(!QFileInfo::exists(destination));
    QCOMPARE(Read(scenario), externalBefore);
    QVERIFY(first.scenarioEditor_->isDirty());
    QVERIFY(second.scenarioEditor_->isDirty());
    QCOMPARE(firstRows->text(), QStringLiteral("8"));
    QCOMPARE(secondRows->text(), QStringLiteral("7"));
    QCOMPARE(first.scenarioEditor_->document().value("grid.rows").toInt(), 8);
    QCOMPARE(second.scenarioEditor_->document().value("grid.rows").toInt(), 7);
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName("ProjectStorageWorkflow-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    ProjectStorageWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "ProjectStorageWorkflowTests.moc"
