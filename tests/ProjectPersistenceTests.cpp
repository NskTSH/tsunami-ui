#include "LegacyWorkspaceJson.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/GridDataset.h"
#include "model/Hdf5ProjectArchive.h"
#include "io/AsyncProjectStorage.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QScopeGuard>
#include <QSemaphore>
#include <QtTest>
#include <atomic>

class ProjectPersistenceTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void projectSavePreservesEditedParameters();
    void embeddedParametersDoNotDependOnOriginalPar();
    void failedSaveKeepsDirtyStateAndOriginalFile();
    void invalidDocumentDoesNotReplaceLiveProject();
    void versionOneMigratesRelativeInputs();
    void versionTwoMigratesEmbeddedParameters();
    void resultSelectionPersistsAndOnlyChangesItsView();
    void versionThreeMigratesWithoutLosingSelection();
    void workspaceToolsPersistWithIndependentProfiles();
    void workspaceToolsRejectMalformedStateTransactionally();
    void unavailableLegacyParametersRequireRepair();
    void missingBathymetryDoesNotReusePreviousGrid();
    void newProjectResetsOwnedData();
    void embeddedDataSurvivesRelocationAndOriginalRemoval_data();
    void embeddedDataSurvivesRelocationAndOriginalRemoval();
    void hdf5RasterInsideProjectSurvivesRelocation();
    void failedEmbeddedSavePreservesLiveProjectAndDestination();
    void workerSavePublicationKeepsNewerEditsDirty();
    void saveGuardCancelsBeforeWriting();
    void staleIndependentProjectsCannotOverwriteEachOther_data();
    void staleIndependentProjectsCannotOverwriteEachOther();
    void removedProjectIsNotSilentlyRecreated();
    void simultaneousWorkersPreserveTheWinningSave();
    void publicationCannotAdoptAnExternalWritersRevision_data();
    void publicationCannotAdoptAnExternalWritersRevision();
};

void ProjectPersistenceTests::staleIndependentProjectsCannotOverwriteEachOther_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("external") << static_cast<int>(ProjectStorageMode::ExternalLinks);
    QTest::newRow("zip64") << static_cast<int>(ProjectStorageMode::EmbeddedAll);
    QTest::newRow("hdf5") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedAll);
}

void ProjectPersistenceTests::publicationCannotAdoptAnExternalWritersRevision_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("external") << static_cast<int>(ProjectStorageMode::ExternalLinks);
    QTest::newRow("zip64") << static_cast<int>(ProjectStorageMode::EmbeddedAll);
    QTest::newRow("hdf5") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedAll);
}

void ProjectPersistenceTests::publicationCannotAdoptAnExternalWritersRevision()
{
    QFETCH(int, mode);
    QTemporaryDir root;
    const QString path = root.filePath("publication-race.tsunamiproj");
    const auto storageMode = static_cast<ProjectStorageMode>(mode);
    Project project;
    project.setName("Writer A draft");
    project.parameterSet()->setTimesteps(123);
    WorkspaceDocument snapshot;
    QString error;
    QVERIFY(project.captureProjectSave(snapshot, &error));
    ProjectStoragePlan firstPlan;
    QVERIFY(ProjectStorage::prepare(snapshot, {}, path, storageMode, firstPlan, &error));
    ProjectFileRevision firstWritten;
    QVERIFY(ProjectStorage::write(firstPlan, path, &error, {}, {}, &firstWritten));
    QVERIFY(firstWritten.isValid());

    WorkspaceDocument external;
    external.setName("External writer B");
    ProjectStoragePlan externalPlan;
    QVERIFY(ProjectStorage::prepare(external, {}, path, storageMode, externalPlan, &error));
    QVERIFY(ProjectStorage::write(externalPlan, path, &error));
    ProjectFileRevision externalRevision;
    QVERIFY(ProjectStorage::captureRevision(path, externalRevision, &error));
    QVERIFY(externalRevision.sha256 != firstWritten.sha256);

    // Missing tokens must fail, never recapture B and label it as A's save.
    QVERIFY(!project.publishProjectSave(snapshot, path, storageMode, &error));
    QVERIFY2(error.contains("exact revision"), qPrintable(error));
    QVERIFY(project.isDirty());
    QVERIFY(project.projectFilePath().isEmpty());
    QVERIFY(!project.sourceRevision().isValid());
    QCOMPARE(project.name(), QStringLiteral("Writer A draft"));
    QCOMPARE(project.parameterSet()->timesteps(), 123);

    // Supplying A's genuine write token may publish A's completed operation,
    // but it must retain A's baseline rather than silently adopting B's bytes.
    QVERIFY(project.publishProjectSave(snapshot, path, storageMode, &error, firstWritten));
    QCOMPARE(project.sourceRevision().sha256, firstWritten.sha256);
    project.setName("Retained A edits after conflict");
    QVERIFY(!project.saveProject({}, &error));
    QVERIFY2(error.contains("changed on disk"), qPrintable(error));
    QVERIFY(project.isDirty());
    QCOMPARE(project.name(), QStringLiteral("Retained A edits after conflict"));
    ProjectFileRevision after;
    QVERIFY(ProjectStorage::captureRevision(path, after, &error));
    QCOMPARE(after.sha256, externalRevision.sha256);
    Project reopened;
    QVERIFY(reopened.loadProject(path, &error));
    QCOMPARE(reopened.name(), QStringLiteral("External writer B"));
}

void ProjectPersistenceTests::staleIndependentProjectsCannotOverwriteEachOther()
{
    QFETCH(int, mode);
    QTemporaryDir root;
    const QString path = root.filePath("shared.tsunamiproj");
    const auto storageMode = static_cast<ProjectStorageMode>(mode);
    QString error;
    Project seed;
    QVERIFY2(seed.saveProject(path, storageMode, &error), qPrintable(error));
    Project first, second;
    QVERIFY(first.loadProject(path, &error));
    QVERIFY(second.loadProject(path, &error));
    const auto stale = second.sourceRevision();
    QVERIFY(stale.isValid());
    first.setName("First saved version");
    first.parameterSet()->setTimesteps(777);
    QVERIFY2(first.saveProject({}, &error), qPrintable(error));
    second.setName("Second unsaved draft");
    second.parameterSet()->setTimesteps(888);
    QVERIFY(!second.saveProject({}, &error));
    QVERIFY2(error.contains("changed on disk"), qPrintable(error));
    QVERIFY(second.isDirty());
    QCOMPARE(second.name(), QStringLiteral("Second unsaved draft"));
    QCOMPARE(second.parameterSet()->timesteps(), 888);
    QCOMPARE(second.projectFilePath(), path);
    QCOMPARE(second.storageMode(), storageMode);
    QCOMPARE(second.sourceRevision().sha256, stale.sha256);
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QCOMPARE(reopened.name(), QStringLiteral("First saved version"));
    QCOMPARE(reopened.parameterSet()->timesteps(), 777);
    QCOMPARE(reopened.sourceRevision().sha256, first.sourceRevision().sha256);
    const QString alternate = root.filePath("recovered.tsunamiproj");
    QVERIFY2(second.saveProject(alternate, &error), qPrintable(error));
    QVERIFY(!second.isDirty());
    QVERIFY(reopened.loadProject(path, &error));
    QCOMPARE(reopened.name(), QStringLiteral("First saved version"));
    first.setName("Next first version");
    QVERIFY2(first.saveProject({}, &error), qPrintable(error));
}

void ProjectPersistenceTests::removedProjectIsNotSilentlyRecreated()
{
    QTemporaryDir root;
    const QString path = root.filePath("removed.tsunamiproj");
    Project project;
    QString error;
    QVERIFY(project.saveProject(path, &error));
    project.setName("Unsaved after removal");
    QVERIFY(QFile::remove(path));
    QVERIFY(!project.saveProject({}, &error));
    QVERIFY2(error.contains("changed on disk"), qPrintable(error));
    QVERIFY(!QFileInfo::exists(path));
    QVERIFY(project.isDirty());
    QCOMPARE(project.name(), QStringLiteral("Unsaved after removal"));
}

void ProjectPersistenceTests::simultaneousWorkersPreserveTheWinningSave()
{
    QTemporaryDir root;
    const QString path = root.filePath("concurrent.tsunamiproj");
    Project seed, firstProject, secondProject;
    QString error;
    QVERIFY(seed.saveProject(path, &error));
    QVERIFY(firstProject.loadProject(path, &error));
    QVERIFY(secondProject.loadProject(path, &error));
    firstProject.setName("Worker winner");
    secondProject.setName("Retained second draft");
    WorkspaceDocument firstSnapshot, secondSnapshot;
    QVERIFY(firstProject.captureProjectSave(firstSnapshot, &error));
    QVERIFY(secondProject.captureProjectSave(secondSnapshot, &error));
    AsyncProjectStorage missingRevision(secondSnapshot, path, path, ProjectStorageMode::ExternalLinks);
    missingRevision.start();
    QVERIFY(missingRevision.wait(10000));
    QVERIFY(!missingRevision.succeeded());
    QVERIFY(missingRevision.errorString().contains("loaded source revision"));
    AsyncProjectStorage first(firstSnapshot, path, path, ProjectStorageMode::ExternalLinks);
    first.setExpectedRevision(firstProject.sourceRevision());
    AsyncProjectStorage second(secondSnapshot, path, path, ProjectStorageMode::ExternalLinks);
    second.setExpectedRevision(secondProject.sourceRevision());
    QSemaphore entered, resume;
    std::atomic_bool held{false};
    connect(&first, &AsyncProjectStorage::storageProgress, &first, [&](quint64, quint64, quint64, quint64) {
        if (!held.exchange(true)) { entered.release(); resume.acquire(); }
    }, Qt::DirectConnection);
    const auto cleanup = qScopeGuard([&] { resume.release(); first.cancel(); first.wait(); second.cancel(); second.wait(); });
    first.start();
    QVERIFY(entered.tryAcquire(1, 10000));
    second.start();
    QVERIFY(second.wait(10000));
    QVERIFY(!second.succeeded());
    QVERIFY2(second.errorString().contains("save is active"), qPrintable(second.errorString()));
    resume.release();
    QVERIFY(first.wait(10000));
    QVERIFY2(first.succeeded(), qPrintable(first.errorString()));
    QVERIFY(first.writtenRevision().isValid());
    QVERIFY(firstProject.publishProjectSave(firstSnapshot, path, ProjectStorageMode::ExternalLinks,
        &error, first.writtenRevision()));
    QVERIFY(secondProject.isDirty());
    QCOMPARE(secondProject.name(), QStringLiteral("Retained second draft"));
    // Once the other worker finishes, retrying with the old revision also fails.
    QVERIFY(!secondProject.saveProject({}, &error));
    QVERIFY(error.contains("changed on disk"));
    Project reopened;
    QVERIFY(reopened.loadProject(path, &error));
    QCOMPARE(reopened.name(), QStringLiteral("Worker winner"));
}

void ProjectPersistenceTests::embeddedDataSurvivesRelocationAndOriginalRemoval_data()
{
    QTest::addColumn<bool>("hdf5");
    QTest::newRow("zip64") << false;
    QTest::newRow("hdf5") << true;
}

void ProjectPersistenceTests::embeddedDataSurvivesRelocationAndOriginalRemoval()
{
    QFETCH(bool, hdf5);
    QTemporaryDir root;
    QVERIFY(QDir().mkpath(root.filePath("input")));
    QVERIFY(QDir().mkpath(root.filePath("moved")));
    const QString grid = root.filePath("input/terrain.asc");
    const QByteArray bytes("ncols 2\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -1\n0 1\n");
    QFile input(grid);
    QVERIFY(input.open(QIODevice::WriteOnly));
    QCOMPARE(input.write(bytes), bytes.size());
    input.close();
    Project project;
    project.setName("Portable terrain example");
    project.setBathymetryPath(grid);
    project.setParFilePath(root.filePath("already-missing-original.par"));
    project.parameterSet()->setTimesteps(654);
    const QString original = root.filePath("portable.tsunamiproj");
    QString error;
    const auto mode = hdf5 ? ProjectStorageMode::Hdf5EmbeddedAll : ProjectStorageMode::EmbeddedAll;
    QVERIFY2(project.saveProject(original, mode, &error), qPrintable(error));
    QVERIFY(hdf5 ? Hdf5ProjectArchive::isArchive(original) : ProjectArchive::isArchive(original));
    QVERIFY(!project.isDirty());
    const QString moved = root.filePath("moved/portable.tsunamiproj");
    QVERIFY(QFile::rename(original, moved));
    QVERIFY(QFile::remove(grid));
    QString mountedGrid;
    {
        Project reopened;
        QVERIFY2(reopened.loadProject(moved, &error), qPrintable(error));
        QCOMPARE(reopened.storageMode(), mode);
        QVERIFY(reopened.gridDataset()->isLoaded());
        // ASC elevations are converted to depths by the existing viewer loader.
        QCOMPARE(reopened.gridDataset()->value(1, 1), -1.0);
        QCOMPARE(reopened.gridDataset()->value(0, 0), 2.0);
        QCOMPARE(reopened.gridDataset()->worldX(1), 107.5);
        QCOMPARE(reopened.gridDataset()->worldY(1), 202.5);
        QCOMPARE(reopened.parameterSet()->timesteps(), 654);
        mountedGrid = reopened.bathymetryPath();
        QVERIFY(mountedGrid != grid);
        QVERIFY(QFileInfo::exists(mountedGrid));
        QFile mountedFile(mountedGrid);
        QVERIFY(mountedFile.open(QIODevice::ReadOnly));
        QCOMPARE(mountedFile.readAll(), bytes);
        mountedFile.close();
        QVERIFY(!reopened.embeddedAssetDirectory().isEmpty());
        QVERIFY2(reopened.saveProject({}, &error), qPrintable(error));
        QVERIFY(hdf5 ? Hdf5ProjectArchive::isArchive(moved) : ProjectArchive::isArchive(moved));
    }
    // A durable queued request may still use this path after Project closes.
    QVERIFY(QFileInfo::exists(mountedGrid));
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_PROJECT_STORAGE_EVIDENCE_DIR");
    if (!evidence.isEmpty() && !hdf5) {
        QVERIFY(QDir(evidence).exists());
        const QString retained = QDir(evidence).filePath("example-embedded-terrain.tsunamiproj");
        QVERIFY(!QFileInfo::exists(retained));
        QVERIFY(QFile::copy(moved, retained));
    }
}

void ProjectPersistenceTests::hdf5RasterInsideProjectSurvivesRelocation()
{
    QTemporaryDir root;
    const QString asc = root.filePath("original.asc");
    const QByteArray bytes("ncols 2\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -1\n0 1\n");
    QFile source(asc);
    QVERIFY(source.open(QIODevice::WriteOnly));
    QCOMPARE(source.write(bytes), bytes.size());
    source.close();
    GridDataset grid;
    QString error;
    QVERIFY2(grid.loadASC(asc, &error), qPrintable(error));
    const QString raster = root.filePath("terrain.h5");
    QVERIFY2(grid.saveHdf5(raster, &error), qPrintable(error));
    Project project;
    project.setName("HDF5 terrain and project");
    project.setBathymetryPath(raster);
    const QString original = root.filePath("original.tsunamiproj");
    QVERIFY2(project.saveProject(original, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_HDF5_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QVERIFY(QDir(evidence).exists());
        const QString retainedRaster = QDir(evidence).filePath("example-terrain.h5");
        QVERIFY(!QFileInfo::exists(retainedRaster));
        QVERIFY(QFile::copy(raster, retainedRaster));
    }
    QVERIFY(QFile::remove(asc));
    QVERIFY(QFile::remove(raster));
    QVERIFY(QDir().mkpath(root.filePath("moved")));
    const QString moved = root.filePath("moved/portable.tsunamiproj");
    QVERIFY(QFile::rename(original, moved));
    Project reopened;
    QVERIFY2(reopened.loadProject(moved, &error), qPrintable(error));
    QCOMPARE(reopened.storageMode(), ProjectStorageMode::Hdf5EmbeddedAll);
    QVERIFY(reopened.gridDataset()->isLoaded());
    QCOMPARE(reopened.gridDataset()->data(), grid.data());
    QCOMPARE(reopened.gridDataset()->worldX(1), 107.5);
    QCOMPARE(reopened.gridDataset()->worldY(1), 202.5);
    QVERIFY2(reopened.saveProject({}, &error), qPrintable(error));
    if (!evidence.isEmpty()) {
        const QString retained = QDir(evidence).filePath("example-hdf5-project.tsunamiproj");
        QVERIFY(!QFileInfo::exists(retained));
        QVERIFY(QFile::copy(moved, retained));
    }
}

void ProjectPersistenceTests::failedEmbeddedSavePreservesLiveProjectAndDestination()
{
    QTemporaryDir root;
    Project project;
    const QString path = root.filePath("kept.tsunamiproj");
    QVERIFY(project.saveProject(path));
    QFile beforeFile(path);
    QVERIFY(beforeFile.open(QIODevice::ReadOnly));
    const QByteArray before = beforeFile.readAll();
    beforeFile.close();
    project.setBathymetryPath(root.filePath("missing.asc"));
    QString error;
    QVERIFY(!project.saveProject(path, ProjectStorageMode::EmbeddedInputs, &error));
    QVERIFY(project.isDirty());
    QCOMPARE(project.storageMode(), ProjectStorageMode::ExternalLinks);
    QCOMPARE(project.projectFilePath(), path);
    QFile afterFile(path);
    QVERIFY(afterFile.open(QIODevice::ReadOnly));
    QCOMPARE(afterFile.readAll(), before);
}

void ProjectPersistenceTests::workerSavePublicationKeepsNewerEditsDirty()
{
    QTemporaryDir root;
    Project project;
    project.setName("Captured name");
    WorkspaceDocument snapshot;
    QString error;
    QVERIFY(project.captureProjectSave(snapshot, &error));
    const QString path = root.filePath("snapshot.tsunamiproj");
    ProjectStoragePlan plan;
    QVERIFY(ProjectStorage::prepare(snapshot, {}, path, ProjectStorageMode::ExternalLinks, plan, &error));
    ProjectFileRevision written;
    QVERIFY(ProjectStorage::write(plan, path, &error, {}, {}, &written));
    project.setName("Newer edit");
    project.parameterSet()->setTimesteps(4321);
    QVERIFY(project.publishProjectSave(snapshot, path, ProjectStorageMode::ExternalLinks, &error, written));
    QCOMPARE(project.name(), QStringLiteral("Newer edit"));
    QCOMPARE(project.parameterSet()->timesteps(), 4321);
    QVERIFY(project.isDirty());
    Project reopened;
    QVERIFY(reopened.loadProject(path, &error));
    QCOMPARE(reopened.name(), QStringLiteral("Captured name"));
    QVERIFY(reopened.parameterSet()->timesteps() != 4321);
}

void ProjectPersistenceTests::saveGuardCancelsBeforeWriting()
{
    QTemporaryDir root;
    Project project;
    project.setName("Unsaved");
    connect(&project, &Project::prepareProjectSave, &project, [](bool* allowed) { *allowed = false; }, Qt::DirectConnection);
    const QString path = root.filePath("cancelled.tsunamiproj");
    QString error;
    QVERIFY(!project.saveProject(path, ProjectStorageMode::EmbeddedAll, &error));
    QVERIFY(!QFileInfo::exists(path));
    QVERIFY(project.projectFilePath().isEmpty());
    QVERIFY(project.isDirty());
}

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

QJsonObject VersionOne(const QString& parameters, const QString& bathymetry = {})
{
    WorkspaceDocument document;
    document.execution().parameterFile = parameters;
    document.execution().bathymetryFile = bathymetry;
    QJsonObject object = QJsonDocument::fromJson(document.encode()).object();
    DropSchemaEightFields(object);
    object.insert(QStringLiteral("schema_version"), 1);
    object.remove(QStringLiteral("scenario_draft"));
    object.remove(QStringLiteral("model_draft"));
    object.remove(QStringLiteral("parameter_snapshot"));
    object.remove(QStringLiteral("run_profile"));
    object.remove(QStringLiteral("gauges"));
    object.remove(QStringLiteral("annotations_grid"));
    QJsonArray views = object.value(QStringLiteral("views")).toArray();
    for (qsizetype index = 0; index < views.size(); ++index) {
        QJsonObject view = views.at(index).toObject();
        view.remove(QStringLiteral("result_selection"));
        view.remove(QStringLiteral("profile_polyline_grid"));
        views[index] = view;
    }
    object.insert(QStringLiteral("views"), views);
    return object;
}
}

void ProjectPersistenceTests::projectSavePreservesEditedParameters()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString projectPath = QDir(directory.path()).filePath(QStringLiteral("edited.tsunamiproj"));
    Project project;
    project.parameterSet()->setDeltaT(0.12345678901234566);
    SourceParams source;
    source.name = QStringLiteral("Edited_source");
    source.centerX = 42.123456789012344;
    source.centerY = 31.5;
    source.radius1 = 4.0;
    source.radius2 = 2.0;
    source.angle = 15.0;
    project.parameterSet()->addSource(source);
    QVERIFY(project.isDirty());
    QString error;
    QVERIFY2(project.saveProject(projectPath, &error), qPrintable(error));
    QVERIFY(!project.isDirty());

    Project reopened;
    QVERIFY2(reopened.loadProject(projectPath, &error), qPrintable(error));
    QCOMPARE(reopened.parameterSet()->deltaT(), project.parameterSet()->deltaT());
    QCOMPARE(reopened.parameterSet()->sources().size(), size_t{1});
    QCOMPARE(reopened.parameterSet()->sources().front().name, source.name);
    QCOMPARE(reopened.parameterSet()->sources().front().centerX, source.centerX);
    QVERIFY(!reopened.isDirty());
}

void ProjectPersistenceTests::embeddedParametersDoNotDependOnOriginalPar()
{
    QTemporaryDir root;
    const QString path = root.filePath(QStringLiteral("snapshot.tsunamiproj"));
    Project project;
    project.setParFilePath(root.filePath(QStringLiteral("unavailable.par")));
    project.parameterSet()->setTimesteps(9876);
    QVERIFY(project.saveProject(path));
    Project reopened;
    QString error;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QVERIFY(reopened.parametersAvailable());
    QVERIFY(reopened.loadWarnings().isEmpty());
    QCOMPARE(reopened.parameterSet()->timesteps(), 9876);
    QVERIFY(!reopened.isDirty());
}

void ProjectPersistenceTests::failedSaveKeepsDirtyStateAndOriginalFile()
{
    QTemporaryDir root;
    Project project;
    const QString path = root.filePath(QStringLiteral("original.tsunamiproj"));
    QVERIFY(project.saveProject(path));
    const QByteArray original = Read(path);
    project.parameterSet()->setTimesteps(444);
    QString error;
    QVERIFY(!project.saveProject(root.filePath(QStringLiteral("absent/new.tsunamiproj")), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(project.isDirty());
    QCOMPARE(project.projectFilePath(), path);
    QCOMPARE(project.parameterSet()->timesteps(), 444);
    QCOMPARE(Read(path), original);

    project.parameterSet()->setDeltaT(-1.0);
    QVERIFY(!project.saveProject(path, &error));
    QCOMPARE(Read(path), original);
    QVERIFY(project.isDirty());
}

void ProjectPersistenceTests::invalidDocumentDoesNotReplaceLiveProject()
{
    QTemporaryDir root;
    Project project;
    project.setName(QStringLiteral("Live"));
    project.parameterSet()->setTimesteps(321);
    auto* const parameters = project.parameterSet();
    const QString path = root.filePath(QStringLiteral("invalid.tsunamiproj"));
    auto invalid = QJsonDocument::fromJson(WorkspaceDocument().encode()).object();
    invalid.insert(QStringLiteral("parameter_snapshot"), QJsonObject{});
    QVERIFY(Write(path, QJsonDocument(invalid).toJson()));
    QString error;
    QVERIFY(!project.loadProject(path, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(project.name(), QStringLiteral("Live"));
    QCOMPARE(project.parameterSet(), parameters);
    QCOMPARE(parameters->timesteps(), 321);
    QVERIFY(project.isDirty());
}

void ProjectPersistenceTests::versionOneMigratesRelativeInputs()
{
    QTemporaryDir root;
    ParameterSet parameters;
    parameters.setDeltaT(0.375);
    QVERIFY(parameters.saveToFile(root.filePath(QStringLiteral("input.par"))));
    QVERIFY(Write(root.filePath(QStringLiteral("grid.z")), "1 2\n3 4\n"));
    const QString path = root.filePath(QStringLiteral("legacy.tsunamiproj"));
    QVERIFY(Write(path, QJsonDocument(VersionOne(QStringLiteral("input.par"), QStringLiteral("grid.z"))).toJson()));
    Project project;
    QString error;
    QVERIFY2(project.loadProject(path, &error), qPrintable(error));
    QVERIFY2(project.parametersAvailable(), qPrintable(project.loadWarnings().join(';')));
    QVERIFY(project.loadWarnings().isEmpty());
    QCOMPARE(project.parameterSet()->deltaT(), 0.375);
    QVERIFY(project.gridDataset()->isLoaded());
    QCOMPARE(project.gridDataset()->value(1, 1), 4.0);
    QCOMPARE(project.bathymetryPath(), QDir::cleanPath(root.filePath(QStringLiteral("grid.z"))));
    QVERIFY(project.isDirty());
    QVERIFY(project.saveProject(path, &error));
    QCOMPARE(QJsonDocument::fromJson(Read(path)).object().value(QStringLiteral("schema_version")).toInt(),
             WorkspaceDocument::CurrentSchemaVersion);
    QVERIFY(!project.isDirty());
}

void ProjectPersistenceTests::versionTwoMigratesEmbeddedParameters()
{
    QTemporaryDir root;
    const QString path = root.filePath(QStringLiteral("version-two.tsunamiproj"));
    QJsonObject object = VersionOne(QStringLiteral("unavailable.par"));
    object.insert(QStringLiteral("schema_version"), 2);
    ParameterSet parameters;
    parameters.setTimesteps(765);
    object.insert(QStringLiteral("parameter_snapshot"), parameters.toSnapshot());
    QVERIFY(Write(path, QJsonDocument(object).toJson()));
    Project project;
    QString error;
    QVERIFY2(project.loadProject(path, &error), qPrintable(error));
    QVERIFY(project.parametersAvailable());
    QVERIFY(project.loadWarnings().isEmpty());
    QCOMPARE(project.parameterSet()->timesteps(), 765);
    QVERIFY(project.isDirty());
    QVERIFY(project.views().front().resultSelection.layerId.isEmpty());
    QVERIFY(project.saveProject({}, &error));
    QVERIFY(!project.isDirty());
    QCOMPARE(QJsonDocument::fromJson(Read(path)).object().value(QStringLiteral("schema_version")).toInt(),
             WorkspaceDocument::CurrentSchemaVersion);
}

void ProjectPersistenceTests::resultSelectionPersistsAndOnlyChangesItsView()
{
    QTemporaryDir root;
    const QString path = root.filePath(QStringLiteral("selection.tsunamiproj"));
    Project project;
    WorkspaceLayerData eta{QStringLiteral("eta"), {}, WorkspaceLayerKind::TimeFrame,
                           QStringLiteral("Elevation"), {}, QStringLiteral("eta-step-10")};
    QVERIFY(project.upsertLayer(eta));
    const QString firstView = project.views().front().id;
    const QString secondView = project.addView();
    QVERIFY(project.saveProject(path));
    QSignalSpy changes(&project, &Project::viewChanged);
    QString error;
    const WorkspaceResultSelection selection{eta.id, QStringLiteral("eta-step-20")};
    QVERIFY(project.setResultSelection(firstView, selection, &error));
    QVERIFY(project.isDirty());
    QCOMPARE(changes.count(), 1);
    QCOMPARE(changes.first().first().toString(), firstView);
    QVERIFY(project.view(secondView)->resultSelection.layerId.isEmpty());
    QVERIFY(project.saveProject({}, &error));
    QVERIFY(!project.isDirty());
    QVERIFY(project.setResultSelection(firstView, selection, &error));
    QVERIFY(!project.isDirty());
    QCOMPARE(changes.count(), 1);
    QVERIFY(!project.setResultSelection(secondView, {eta.id, {}}, &error));
    QVERIFY(!project.isDirty());
    QCOMPARE(changes.count(), 1);

    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QCOMPARE(reopened.view(firstView)->resultSelection.layerId, eta.id);
    QCOMPARE(reopened.view(firstView)->resultSelection.datasetId, selection.datasetId);
    QVERIFY(reopened.view(secondView)->resultSelection.layerId.isEmpty());
    QVERIFY(!reopened.isDirty());
    QVERIFY(reopened.removeLayer(eta.id));
    QVERIFY(reopened.view(firstView)->resultSelection.layerId.isEmpty());
    QVERIFY(reopened.view(firstView)->resultSelection.datasetId.isEmpty());
}

void ProjectPersistenceTests::versionThreeMigratesWithoutLosingSelection()
{
    QTemporaryDir root;
    WorkspaceDocument document;
    QVERIFY(document.upsertLayer({QStringLiteral("eta"), {}, WorkspaceLayerKind::TimeFrame,
        QStringLiteral("Elevation"), {}, QStringLiteral("eta-1")}));
    const QString view = document.views().front().id;
    QVERIFY(document.setResultSelection(view, {QStringLiteral("eta"), QStringLiteral("eta-9")}));
    auto versionThree = QJsonDocument::fromJson(document.encode()).object();
    DropSchemaSevenFields(versionThree);
    versionThree.insert(QStringLiteral("schema_version"), 3);
    versionThree.remove(QStringLiteral("scenario_draft"));
    versionThree.remove(QStringLiteral("model_draft"));
    for (const auto& key : {"run_profile", "gauges", "annotations_grid"})
        versionThree.remove(QLatin1String(key));
    auto oldLayers = versionThree.value(QStringLiteral("layers")).toArray();
    for (qsizetype index = 0; index < oldLayers.size(); ++index) {
        auto layer = oldLayers.at(index).toObject();
        layer.remove(QStringLiteral("raster_source"));
        oldLayers[index] = layer;
    }
    versionThree.insert(QStringLiteral("layers"), oldLayers);
    auto views = versionThree.value(QStringLiteral("views")).toArray();
    for (qsizetype index = 0; index < views.size(); ++index) {
        auto object = views.at(index).toObject();
        object.remove(QStringLiteral("profile_polyline_grid"));
        views[index] = object;
    }
    versionThree.insert(QStringLiteral("views"), views);
    const auto path = root.filePath(QStringLiteral("version-three.tsunamiproj"));
    QVERIFY(Write(path, QJsonDocument(versionThree).toJson()));
    Project project;
    QString error;
    QVERIFY2(project.loadProject(path, &error), qPrintable(error));
    QVERIFY(project.isDirty());
    QCOMPARE(project.view(view)->resultSelection.datasetId, QStringLiteral("eta-9"));
    RunProfile legacyProfile;
    legacyProfile.engine = RunEngine::CommandLine;
    QCOMPARE(project.document().runProfile().toJson(), legacyProfile.toJson());
    QVERIFY(project.document().gauges().isEmpty());
    QVERIFY(project.document().annotations().isEmpty());
    QVERIFY(project.view(view)->profilePolyline.isEmpty());
    QVERIFY(project.saveProject({}, &error));
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QVERIFY(!reopened.isDirty());
    QCOMPARE(reopened.view(view)->resultSelection.datasetId, QStringLiteral("eta-9"));
    QCOMPARE(reopened.runProfile().engine, RunEngine::CommandLine);
}

void ProjectPersistenceTests::workspaceToolsPersistWithIndependentProfiles()
{
    QTemporaryDir root;
    WorkspaceDocument document;
    RunProfile profile;
    profile.snapshotIntervalSteps = 37;
    profile.gaugeSampleIntervalSteps = 11;
    profile.maximumMemoryBytes = 123456789;
    profile.toolchain.configExecutable = QStringLiteral("C:/tools/tsunami-cpu.exe");
    QVERIFY(document.setRunProfile(profile));
    const QList<GaugeDefinition> gauges{{QStringLiteral("g1"), 125.75, -8.25},
                                      {QStringLiteral("g2"), 131.5, -6.0}};
    QVERIFY(document.setGauges(gauges));
    const QList<WorkspaceAnnotation> annotations{{QStringLiteral("a1"), QStringLiteral("Shore point"), 4.25, 8.0}};
    QVERIFY(document.setAnnotations(annotations));
    const QString first = document.views().front().id;
    const QString second = document.addView();
    const QList<QPointF> polyline{QPointF(0.0, 1.0), QPointF(2.0, 3.0), QPointF(4.0, 2.0)};
    QVERIFY(document.setProfilePolyline(first, polyline));
    QVERIFY(document.view(second)->profilePolyline.isEmpty());
    QCOMPARE(document.layer(QStringLiteral("gauges"))->kind, WorkspaceLayerKind::VectorGauges);
    QCOMPARE(document.layer(QStringLiteral("annotations"))->kind, WorkspaceLayerKind::Annotation);
    const auto path = root.filePath(QStringLiteral("tools.tsunamiproj"));
    QVERIFY(Write(path, document.encode()));
    Project project;
    QString error;
    QVERIFY2(project.loadProject(path, &error), qPrintable(error));
    QVERIFY(!project.isDirty());
    QCOMPARE(project.document().runProfile().toJson(), profile.toJson());
    QCOMPARE(project.document().gauges(), gauges);
    QCOMPARE(project.document().annotations(), annotations);
    QCOMPARE(project.view(first)->profilePolyline, polyline);
    QVERIFY(project.view(second)->profilePolyline.isEmpty());
    QVERIFY(project.saveProject({}, &error));
    WorkspaceDocument decoded;
    QVERIFY2(WorkspaceDocument::decode(Read(path), &decoded, nullptr, &error), qPrintable(error));
    QCOMPARE(decoded.gauges(), gauges);
    QCOMPARE(decoded.annotations(), annotations);
    QCOMPARE(decoded.runProfile().toJson(), profile.toJson());
    QVERIFY(decoded.removeLayer(QStringLiteral("gauges")));
    QVERIFY(decoded.gauges().isEmpty());
    QVERIFY(decoded.removeLayer(QStringLiteral("annotations")));
    QVERIFY(decoded.annotations().isEmpty());
}

void ProjectPersistenceTests::workspaceToolsRejectMalformedStateTransactionally()
{
    WorkspaceDocument document;
    QVERIFY(document.setGauges({{QStringLiteral("g1"), 1.0, 2.0}}));
    QVERIFY(document.setAnnotations({{QStringLiteral("a1"), QStringLiteral("Point"), 1.0, 2.0}}));
    const auto baseline = document.encode();
    QString error;
    RunProfile badProfile;
    badProfile.hardTimeoutSeconds = 0;
    QVERIFY(!document.setRunProfile(badProfile, &error));
    QVERIFY(!document.setGauges({{QStringLiteral("g1"), 1.0, 2.0}, {QStringLiteral("g1"), 3.0, 4.0}}, &error));
    QVERIFY(!document.setAnnotations({{QStringLiteral("a1"), QString(), 1.0, 2.0}}, &error));
    QVERIFY(!document.setProfilePolyline(document.views().front().id, {QPointF(1.0, 2.0)}, &error));
    QCOMPARE(document.encode(), baseline);

    const auto original = QJsonDocument::fromJson(baseline).object();
    QList<QJsonObject> corrupt;
    auto invalid = original;
    auto profile = invalid.value(QStringLiteral("run_profile")).toObject();
    profile.insert(QStringLiteral("hard_timeout_seconds"), 0);
    invalid.insert(QStringLiteral("run_profile"), profile); corrupt.append(invalid);
    invalid = original; invalid.insert(QStringLiteral("gauges"), QJsonArray{QJsonObject{}}); corrupt.append(invalid);
    invalid = original; invalid.insert(QStringLiteral("annotations_grid"), QJsonArray{QJsonObject{}}); corrupt.append(invalid);
    invalid = original;
    auto views = invalid.value(QStringLiteral("views")).toArray();
    auto view = views.first().toObject();
    view.insert(QStringLiteral("profile_polyline_grid"), QJsonArray{QJsonObject{{QStringLiteral("x"), 1}, {QStringLiteral("y"), 2}}});
    views[0] = view; invalid.insert(QStringLiteral("views"), views); corrupt.append(invalid);
    for (const auto& object : corrupt) {
        WorkspaceDocument target = document;
        QVERIFY(!WorkspaceDocument::decode(QJsonDocument(object).toJson(), &target, nullptr, &error));
        QCOMPARE(target.encode(), baseline);
    }
}

void ProjectPersistenceTests::unavailableLegacyParametersRequireRepair()
{
    QTemporaryDir root;
    const QString par = root.filePath(QStringLiteral("missing.par"));
    const QString path = root.filePath(QStringLiteral("legacy.tsunamiproj"));
    const QByteArray original = QJsonDocument(VersionOne(par)).toJson();
    QVERIFY(Write(path, original));
    Project project;
    QString error;
    QVERIFY(project.loadProject(path, &error));
    QVERIFY(!project.parametersAvailable());
    QVERIFY(!project.loadWarnings().isEmpty());
    QVERIFY(project.isDirty());
    QVERIFY(!project.saveProject(path, &error));
    QCOMPARE(Read(path), original);

    ParameterSet replacement;
    replacement.setTimesteps(777);
    QVERIFY(replacement.saveToFile(par));
    QVERIFY(project.parameterSet()->loadFromFile(par, &error));
    project.setParFilePath(par); // Repair at the same path must clear the failure.
    QVERIFY(project.parametersAvailable());
    QVERIFY(project.loadWarnings().isEmpty());
    QVERIFY(project.saveProject(path, &error));
    Project reopened;
    QVERIFY(reopened.loadProject(path, &error));
    QCOMPARE(reopened.parameterSet()->timesteps(), 777);
}

void ProjectPersistenceTests::missingBathymetryDoesNotReusePreviousGrid()
{
    QTemporaryDir root;
    const QString grid = root.filePath(QStringLiteral("grid.z"));
    QVERIFY(Write(grid, "1 2\n3 4\n"));
    Project project;
    QVERIFY(project.gridDataset()->loadZ(grid));
    project.setBathymetryPath(grid);
    auto* const gridObject = project.gridDataset();
    auto document = WorkspaceDocument();
    document.execution().bathymetryFile = root.filePath(QStringLiteral("missing.z"));
    const QString path = root.filePath(QStringLiteral("missing-grid.tsunamiproj"));
    QVERIFY(Write(path, document.encode()));
    QVERIFY(project.loadProject(path));
    QCOMPARE(project.gridDataset(), gridObject);
    QVERIFY(!gridObject->isLoaded());
    QVERIFY(!project.loadWarnings().isEmpty());
    QVERIFY(project.parametersAvailable());
    QVERIFY(project.gridDataset()->loadZ(grid));
    project.setBathymetryPath(grid);
    QVERIFY(project.loadWarnings().isEmpty());
}

void ProjectPersistenceTests::newProjectResetsOwnedData()
{
    QTemporaryDir root;
    const QString grid = root.filePath(QStringLiteral("grid.z"));
    QVERIFY(Write(grid, "1 2\n3 4\n"));
    Project project;
    auto* const parameters = project.parameterSet();
    QVERIFY(project.gridDataset()->loadZ(grid));
    parameters->setTimesteps(987);
    project.createNew(QStringLiteral("Fresh"));
    QCOMPARE(project.parameterSet(), parameters);
    QCOMPARE(parameters->timesteps(), ParameterSet().timesteps());
    QVERIFY(!project.gridDataset()->isLoaded());
    QVERIFY(!project.isDirty());
    QVERIFY(project.parametersAvailable());
}

QTEST_GUILESS_MAIN(ProjectPersistenceTests)
#include "ProjectPersistenceTests.moc"
