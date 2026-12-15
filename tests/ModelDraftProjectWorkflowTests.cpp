#include "io/AsyncProjectStorage.h"
#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "model/Project.h"
#include "ui/BuildingEditor.h"
#include "ui/DomainBuilderWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "LegacyWorkspaceJson.h"
#include "ui/SimulationRunnerWidget.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>

namespace {
const QByteArray Terrain("ncols 4\nnrows 4\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n"
    "-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n");
bool Write(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
ModelDraft Draft(const QString& source = {}, const QString& manifest = {})
{
    DomainBuilderWidget builder;
    ModelDraft draft;
    draft.domainPreparation = builder.draftState();
    draft.domainPreparation.insert("source_path", source);
    draft.domainPreparation.insert("output_directory", "future-output-directory");
    draft.domainPreparation.insert("prepared_manifest_path", manifest);
    BuildingModel building;
    building.id = "coastal-building"; building.name = QString::fromUtf8("Береговое здание");
    building.horizontalCrs = "LOCAL_METRES"; building.verticalDatum = "MSL";
    building.footprint = {{100, 200}, {110, 200}, {110, 210}, {100, 210}};
    building.structuralReference = "engineering-model:unresolved-reference";
    draft.buildings = {building};
    draft.rfProfile.projectStage = "Prototype input data";
    draft.rfProfile.projectDate = "2026-11-06";
    draft.rfProfile.references[0].edition = "Frozen user selection";
    draft.rfProfile.references[0].clauses = {"5.4.9"};
    return draft;
}
}

class ModelDraftProjectWorkflowTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void sharedDocumentUndoRedoIsTransactional();
    void saveOpenAndRelocate_data();
    void saveOpenAndRelocate();
    void preparedDraftCollectsEntirePackage();
    void mountedDraftPromotesAndRetainsUndoSources();
    void failedEmbedPreservesDestinationAndDirtyDraft();
    void workerSnapshotDoesNotDiscardNewerDraft();
    void legacyFourMigratesAndMalformedFiveIsTransactional();
    void pendingEditorsSaveAndUndoAcrossWindows();
    void invalidPendingEditsVetoSaveAndHistory();
    void conflictingBuildingEditsVetoSave();
    void closingCommitsAndSavesPendingBuilding();
    void cancellingCloseKeepsInvalidPendingBuilding();
    void catalogBlocksBothSolverEngines_data();
    void catalogBlocksBothSolverEngines();
};

void ModelDraftProjectWorkflowTests::sharedDocumentUndoRedoIsTransactional()
{
    Project project;
    QString error;
    const auto original = project.modelDraft();
    const auto draft = Draft();
    QSignalSpy changed(&project, &Project::modelDraftChanged);
    QVERIFY2(project.setModelDraft(draft, &error), qPrintable(error));
    QVERIFY(project.isDirty());
    QVERIFY(project.canUndo());
    auto invalid = draft;
    invalid.buildings[0].height = -1;
    QVERIFY(!project.setModelDraft(invalid, &error));
    QVERIFY(project.modelDraft() == draft);
    QCOMPARE(changed.count(), 1);
    QVERIFY(project.undo());
    QVERIFY(project.modelDraft() == original);
    QVERIFY(project.redo());
    QVERIFY(project.modelDraft() == draft);
    QCOMPARE(changed.count(), 3);
}

void ModelDraftProjectWorkflowTests::saveOpenAndRelocate_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("external-json") << static_cast<int>(ProjectStorageMode::ExternalLinks);
    QTest::newRow("hdf5-inputs") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedInputs);
    QTest::newRow("legacy-zip-inputs") << static_cast<int>(ProjectStorageMode::EmbeddedInputs);
}

void ModelDraftProjectWorkflowTests::saveOpenAndRelocate()
{
    QFETCH(int, mode);
    const auto storage = static_cast<ProjectStorageMode>(mode);
    QTemporaryDir root;
    const auto directory = root.filePath("original");
    const auto moved = root.filePath("moved");
    const auto source = directory + "/source.asc";
    QVERIFY(Write(source, Terrain));
    Project project;
    QString error;
    const auto draft = Draft(source);
    QVERIFY2(project.setModelDraft(draft, &error), qPrintable(error));
    const auto path = directory + "/project.tsunamiproj";
    QVERIFY2(project.saveProject(path, storage, &error), qPrintable(error));
    QVERIFY(!project.isDirty());
    if (storage == ProjectStorageMode::ExternalLinks) {
        const auto json = QJsonDocument::fromJson(Read(path)).object();
        const auto model = json.value("models").toArray().at(0).toObject();
        QCOMPARE(model.value("id"), json.value("current_model_id"));
        QCOMPARE(model.value("model_draft").toObject().value("domain_preparation").toObject().value("source_path").toString(),
                 QStringLiteral("source.asc"));
    } else QVERIFY(QFile::remove(source));
    QVERIFY(QDir().rename(directory, moved));
    Project reopened;
    QVERIFY2(reopened.loadProject(moved + "/project.tsunamiproj", &error), qPrintable(error));
    QVERIFY(!reopened.isDirty());
    const auto& restored = reopened.modelDraft();
    QCOMPARE(restored.buildings[0].toJson(), draft.buildings[0].toJson());
    QCOMPARE(restored.rfProfile.toJson(), draft.rfProfile.toJson());
    QCOMPARE(restored.domainPreparation.value("output_directory").toString(), QStringLiteral("future-output-directory"));
    QCOMPARE(Read(restored.domainPreparation.value("source_path").toString()), Terrain);
    // The normative URL and structural model identity remain plain metadata.
    QVERIFY(!restored.rfProfile.references[0].sourceUrl.isEmpty());
}

void ModelDraftProjectWorkflowTests::preparedDraftCollectsEntirePackage()
{
    QTemporaryDir root;
    const auto source = root.filePath("source.asc");
    QVERIFY(Write(source, Terrain));
    LocalDomainPreparationOptions options;
    options.inputPath = source; options.outputDirectory = root.filePath("prepared");
    options.horizontalCrs = "LOCAL_METRES"; options.verticalDatum = "MSL"; options.mesh = true;
    QString error, manifest;
    QVERIFY2(LocalDomainPreparation::prepare(options, &manifest, &error), qPrintable(error));
    const auto original = PreparedDomain::load(manifest, &error);
    QVERIFY2(original.has_value(), qPrintable(error));
    const auto gridBytes = Read(original->gridPath);
    Project project;
    QVERIFY2(project.setModelDraft(Draft(source, manifest), &error), qPrintable(error));
    const auto path = root.filePath("embedded.tsunamiproj");
    QVERIFY2(project.saveProject(path, ProjectStorageMode::Hdf5EmbeddedInputs, &error), qPrintable(error));
    QVERIFY(QFile::remove(source));
    QVERIFY(QFile::remove(manifest));
    QVERIFY(QFile::remove(original->gridPath));
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    const auto restored = PreparedDomain::load(reopened.modelDraft().domainPreparation.value("prepared_manifest_path").toString(), &error);
    QVERIFY2(restored.has_value(), qPrintable(error));
    QCOMPARE(Read(restored->gridPath), gridBytes);
    QVERIFY(!restored->meshPath.isEmpty());
    QVERIFY(QFileInfo::exists(restored->meshPath));
}

void ModelDraftProjectWorkflowTests::mountedDraftPromotesAndRetainsUndoSources()
{
    QTemporaryDir root;
    const auto source = root.filePath("source.asc");
    QVERIFY(Write(source, Terrain));
    QString error;
    const auto embedded = root.filePath("embedded.tsunamiproj");
    {
        Project owner;
        QVERIFY(owner.setModelDraft(Draft(source), &error));
        QVERIFY2(owner.saveProject(embedded, ProjectStorageMode::Hdf5EmbeddedInputs, &error), qPrintable(error));
    }
    Project project;
    QVERIFY2(project.loadProject(embedded, &error), qPrintable(error));
    const auto mounted = project.modelDraft().domainPreparation.value("source_path").toString();
    auto draft = project.modelDraft();
    draft.domainPreparation.insert("source_path", source);
    QVERIFY(project.setModelDraft(draft, &error));
    QVERIFY(project.undo());
    QCOMPARE(Read(project.modelDraft().domainPreparation.value("source_path").toString()), Terrain);
    QCOMPARE(project.modelDraft().domainPreparation.value("source_path").toString(), mounted);
    const auto external = root.filePath("external.tsunamiproj");
    QVERIFY2(project.saveProject(external, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    const auto promoted = project.modelDraft().domainPreparation.value("source_path").toString();
    QVERIFY(!ProjectStorage::sameFilePath(promoted, mounted));
    project.createNew();
    QVERIFY(QFile::remove(source));
    Project reopened;
    QVERIFY2(reopened.loadProject(external, &error), qPrintable(error));
    QCOMPARE(Read(reopened.modelDraft().domainPreparation.value("source_path").toString()), Terrain);
}

void ModelDraftProjectWorkflowTests::failedEmbedPreservesDestinationAndDirtyDraft()
{
    QTemporaryDir root;
    const auto path = root.filePath("project.tsunamiproj");
    Project project;
    QString error;
    QVERIFY(project.saveProject(path, &error));
    const auto previous = Read(path);
    QVERIFY(project.setModelDraft(Draft(root.filePath("missing.asc")), &error));
    QVERIFY(!project.saveProject(path, ProjectStorageMode::Hdf5EmbeddedInputs, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(Read(path), previous);
    QVERIFY(project.isDirty());
    QCOMPARE(project.modelDraft().buildings.size(), 1);
}

void ModelDraftProjectWorkflowTests::workerSnapshotDoesNotDiscardNewerDraft()
{
    QTemporaryDir root;
    Project project;
    QString error;
    QVERIFY(project.setModelDraft(Draft(), &error));
    WorkspaceDocument captured;
    QVERIFY(project.captureProjectSave(captured, &error));
    const auto path = root.filePath("project.tsunamiproj");
    AsyncProjectStorage worker(captured, {}, path, ProjectStorageMode::ExternalLinks);
    worker.start();
    auto newer = project.modelDraft();
    newer.buildings[0].height = 27;
    QVERIFY(project.setModelDraft(newer, &error));
    QVERIFY(worker.wait(30000));
    QVERIFY2(worker.succeeded(), qPrintable(worker.errorString()));
    QVERIFY2(project.publishProjectSave(captured, path, ProjectStorageMode::ExternalLinks, &error,
        worker.writtenRevision(), &worker.writtenDocument()), qPrintable(error));
    QCOMPARE(project.modelDraft().buildings[0].height, 27.0);
    QVERIFY(project.isDirty());
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QCOMPARE(reopened.modelDraft().buildings[0].height, 10.0);
}

void ModelDraftProjectWorkflowTests::legacyFourMigratesAndMalformedFiveIsTransactional()
{
    WorkspaceDocument current;
    auto json = QJsonDocument::fromJson(current.encode()).object();
    DropSchemaSevenFields(json);
    json.insert("schema_version", 4); json.remove("model_draft"); json.remove("scenario_draft");
    WorkspaceDocument decoded;
    bool migrated = false;
    QString error;
    QVERIFY2(WorkspaceDocument::decode(QJsonDocument(json).toJson(), &decoded, &migrated, &error), qPrintable(error));
    QVERIFY(migrated);
    QVERIFY(decoded.modelDraft() == ModelDraft());
    const auto original = decoded.encode();
    json.insert("schema_version", 5);
    json.insert("model_draft", QJsonObject{{"schema_version", 99}});
    QVERIFY(!WorkspaceDocument::decode(QJsonDocument(json).toJson(), &decoded, &migrated, &error));
    QCOMPARE(decoded.encode(), original);
    json = QJsonDocument::fromJson(current.encode()).object();
    json.insert("schema_version", WorkspaceDocument::CurrentSchemaVersion + 1);
    QVERIFY(!WorkspaceDocument::decode(QJsonDocument(json).toJson(), &decoded, &migrated, &error));
    QCOMPARE(decoded.encode(), original);
}

void ModelDraftProjectWorkflowTests::pendingEditorsSaveAndUndoAcrossWindows()
{
    QTemporaryDir root;
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY(project->setModelDraft(Draft(), &error));
    MainWindow first(project, {}, nullptr, retirement_.coordinator()), second(project, {}, nullptr, retirement_.coordinator());
    auto* name = second.buildingEditor_->findChild<QLineEdit*>("building_name");
    auto* crs = first.domainBuilder_->findChild<QLineEdit*>("domainHorizontalCrs");
    auto* basis = second.buildingEditor_->findChild<QPlainTextEdit*>("rfProfile_application_basis");
    QVERIFY(name && crs && basis);
    name->setText("Shared pending building");
    basis->setPlainText("Site-specific draft applicability rationale");
    crs->setText("Shared domain CRS");
    QVERIFY2(project->saveProject(root.filePath("model.tsunamiproj"), &error), qPrintable(error));
    QCOMPARE(project->modelDraft().buildings[0].name, QStringLiteral("Shared pending building"));
    QCOMPARE(project->modelDraft().domainPreparation.value("horizontal_crs").toString(), QStringLiteral("Shared domain CRS"));
    QVERIFY(!second.buildingEditor_->hasPendingEdits());
    auto* undo = first.findChild<QAction*>("workspaceUndoAction");
    auto* redo = second.findChild<QAction*>("workspaceRedoAction");
    QVERIFY(undo && redo);
    undo->trigger();
    QVERIFY(project->modelDraft().buildings[0].name != "Shared pending building");
    redo->trigger();
    QCOMPARE(project->modelDraft().buildings[0].name, QStringLiteral("Shared pending building"));
    Project reopened;
    QVERIFY2(reopened.loadProject(root.filePath("model.tsunamiproj"), &error), qPrintable(error));
    QCOMPARE(reopened.modelDraft().rfProfile.applicationBasis, QStringLiteral("Site-specific draft applicability rationale"));
}

void ModelDraftProjectWorkflowTests::invalidPendingEditsVetoSaveAndHistory()
{
    QTemporaryDir root;
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY(project->setModelDraft(Draft(), &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* footprint = window.buildingEditor_->findChild<QPlainTextEdit*>("building_footprint");
    QVERIFY(footprint);
    footprint->setPlainText("unfinished coordinates");
    const auto before = project->modelDraft().fingerprint();
    QVERIFY(!project->saveProject(root.filePath("blocked.tsunamiproj"), &error));
    QVERIFY(!QFileInfo::exists(root.filePath("blocked.tsunamiproj")));
    window.findChild<QAction*>("workspaceUndoAction")->trigger();
    QCOMPARE(project->modelDraft().fingerprint(), before);
    QCOMPARE(footprint->toPlainText(), QStringLiteral("unfinished coordinates"));
    QVERIFY(window.buildingEditor_->hasPendingEdits());
    window.buildingEditor_->discardPendingEdits();
    QVERIFY2(project->saveProject(root.filePath("accepted.tsunamiproj"), &error), qPrintable(error));
}

void ModelDraftProjectWorkflowTests::conflictingBuildingEditsVetoSave()
{
    QTemporaryDir root;
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY(project->setModelDraft(Draft(), &error));
    MainWindow first(project, {}, nullptr, retirement_.coordinator()), second(project, {}, nullptr, retirement_.coordinator());
    first.buildingEditor_->findChild<QLineEdit*>("building_name")->setText("First view draft");
    second.buildingEditor_->findChild<QLineEdit*>("building_name")->setText("Second view draft");
    QVERIFY(!project->saveProject(root.filePath("conflict.tsunamiproj"), &error));
    QVERIFY(!QFileInfo::exists(root.filePath("conflict.tsunamiproj")));
    QVERIFY(first.buildingEditor_->hasPendingEdits() || second.buildingEditor_->hasPendingEdits());
}

void ModelDraftProjectWorkflowTests::closingCommitsAndSavesPendingBuilding()
{
    QTemporaryDir root;
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY(project->setModelDraft(Draft(), &error));
    const auto path = root.filePath("close.tsunamiproj");
    QVERIFY(project->saveProject(path, &error));
    UiRetirementObservedWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    window.buildingEditor_->findChild<QLineEdit*>("building_name")->setText("Saved on close");
    int questions = 0;
    QTimer respond;
    connect(&respond, &QTimer::timeout, &window, [&] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            ++questions;
            if (auto* save = message->button(QMessageBox::Save)) save->click();
            else message->reject();
        }
    });
    respond.start(1);
    window.close();
    QTRY_COMPARE_WITH_TIMEOUT(window.acceptedCloseCount(), 1, 15000);
    QVERIFY(questions > 0);
    QVERIFY(!window.isVisible());
    QVERIFY(!project->isDirty());
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QCOMPARE(reopened.modelDraft().buildings[0].name, QStringLiteral("Saved on close"));
}

void ModelDraftProjectWorkflowTests::cancellingCloseKeepsInvalidPendingBuilding()
{
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY(project->setModelDraft(Draft(), &error));
    UiRetirementObservedWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    auto* footprint = window.buildingEditor_->findChild<QPlainTextEdit*>("building_footprint");
    footprint->setPlainText("unfinished footprint");
    QTimer respond;
    int questions = 0;
    connect(&respond, &QTimer::timeout, &window, [&] {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            ++questions;
            if (auto* cancel = message->button(QMessageBox::Cancel)) cancel->click();
            else message->reject();
        }
    });
    respond.start(1);
    QVERIFY(!window.close());
    QCOMPARE(window.acceptedCloseCount(), 0);
    QVERIFY(project->ioRetirementGroup()->isAdmissionOpen());
    QVERIFY(questions > 0);
    QVERIFY(window.isVisible());
    QCOMPARE(footprint->toPlainText(), QStringLiteral("unfinished footprint"));
    QVERIFY(window.buildingEditor_->hasPendingEdits());
}

void ModelDraftProjectWorkflowTests::catalogBlocksBothSolverEngines_data()
{
    QTest::addColumn<bool>("library");
    QTest::newRow("dll") << true;
    QTest::newRow("cli") << false;
}
void ModelDraftProjectWorkflowTests::catalogBlocksBothSolverEngines()
{
    QFETCH(bool, library);
    auto project = QSharedPointer<Project>::create();
    QString error;
    auto profile = project->runProfile();
    profile.engine = library ? RunEngine::SolverLibrary : RunEngine::CommandLine;
    QVERIFY(project->setRunProfile(profile, &error));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    QVERIFY(project->setModelDraft(Draft(), &error));
    auto* launch = window.simRunner_->findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(launch);
    QVERIFY(!launch->isEnabled());
    if (library) {
        // No installed DLL is configured here. Building capability admission
        // belongs to the run worker, rather than a blanket catalog veto.
        QVERIFY(!launch->toolTip().contains("cannot accept this catalog"));
        const auto* method = window.simRunner_->findChild<QLabel*>("buildingRunMethod");
        QVERIFY(method);
        QVERIFY(method->text().contains("hydrostatic pressure component"));
    } else QVERIFY(launch->toolTip().contains("cannot accept this catalog"));
    QSignalSpy finished(window.simRunner_, &SimulationRunnerWidget::simulationFinished);
    window.simRunner_->launch();
    QVERIFY(!window.simRunner_->hasActiveRun());
    QCOMPARE(finished.count(), 0);
    auto empty = project->modelDraft();
    empty.buildings.clear();
    QVERIFY(project->setModelDraft(empty, &error));
    QVERIFY(!launch->toolTip().contains("building"));
}

int main(int argc, char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("ModelDraftProjectWorkflow-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    ModelDraftProjectWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "ModelDraftProjectWorkflowTests.moc"
