#include "io/AsyncPackageLoader.h"
#include "model/Project.h"
#include "model/ProjectNode.h"
#include "ProjectRetirementTestOwner.h"
#include "model/ResultDataset.h"
#include "model/GridDataset.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

namespace {

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QString Hash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QJsonObject Artifact(const QString& id, const QString& path, const QByteArray& bytes,
                     const QJsonArray& shape, const QString& dtype)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("path"), path},
            {QStringLiteral("dtype"), dtype}, {QStringLiteral("shape"), shape},
            {QStringLiteral("media_type"), QStringLiteral("text/plain; charset=utf-8")},
            {QStringLiteral("required"), true}, {QStringLiteral("sha256"), Hash(bytes)},
            {QStringLiteral("size_bytes"), static_cast<double>(bytes.size())}};
}

QString Package(const QString& root, const QString& runId, const int rows = 2,
                const int columns = 2)
{
    const QString path = QDir(root).filePath(runId);
    if (!QDir().mkpath(QDir(path).filePath(QStringLiteral("results")))) return {};
    QByteArray matrix;
    QByteArray row;
    for (int column = 0; column < columns; ++column) row += "1 ";
    row += '\n';
    for (int index = 0; index < rows; ++index) matrix += row;
    const QByteArray resultIndex = QStringLiteral(
        "NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=1\n"
        "dataset.0.id=state_eta\ndataset.0.artifact_id=state_eta\n"
        "dataset.0.dataset_type=water_surface_elevation\ndataset.0.timestep=1\n"
        "dataset.0.time_seconds=0.5\ndataset.0.rows=%2\ndataset.0.columns=%3\n"
        "dataset.0.orientation=x_rows_y_columns\ndataset.0.dtype=float64\n"
        "dataset.0.units=m\ndataset.0.horizontal_crs=local_cartesian_unspecified\n"
        "dataset.0.vertical_datum=simulation_input_unspecified\ndataset.0.sha256=%4\n")
        .arg(runId).arg(rows).arg(columns).arg(Hash(matrix)).toUtf8();
    const QJsonArray artifacts{
        Artifact(QStringLiteral("state_eta"), QStringLiteral("results/eta.txt"), matrix,
                 QJsonArray{rows, columns}, QStringLiteral("float64-text-matrix")),
        Artifact(QStringLiteral("result_index"), QStringLiteral("results/index.v1"), resultIndex,
                 QJsonArray{1}, QStringLiteral("result-index-v1"))};
    const QJsonObject manifest{
        {QStringLiteral("schema_version"), 1}, {QStringLiteral("run_id"), runId},
        {QStringLiteral("artifacts"), artifacts}, {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("effective_config"), QJsonObject{}},
        {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-09-22T00:00:00Z")},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-09-22T00:00:01Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{
            {QStringLiteral("status"), QStringLiteral("completed")},
            {QStringLiteral("code"), QStringLiteral("completed")},
            {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("async package fixture")},
            {QStringLiteral("details"), QJsonArray{}}}}};
    if (!Write(QDir(path).filePath(QStringLiteral("results/eta.txt")), matrix) ||
        !Write(QDir(path).filePath(QStringLiteral("results/index.v1")), resultIndex) ||
        !Write(QDir(path).filePath(QStringLiteral("run_manifest.json")),
               QJsonDocument(manifest).toJson(QJsonDocument::Compact))) return {};
    return path;
}

} // namespace

class AsyncPackageLoaderTests final : public QObject
{
    Q_OBJECT

private:
    ProjectRetirementTestOwner retirement_;
    // Friendship observes the production pending maps and calls the production
    // scheduler. It changes no native state, stop proof or capacity counter.
    static AsyncPackageLoader* packageLoader(const Project& project)
    {
        if (project.pendingResultPackages_.size() != 1) return nullptr;
        auto* loader = project.pendingResultPackages_.cbegin()->loader;
        const auto group = project.ioRetirementGroup();
        return group && group->owns(loader) ? loader : nullptr;
    }
    static AsyncResultFrameLoader* frameLoader(const Project& project)
    {
        if (project.pendingResultFrames_.size() != 1) return nullptr;
        auto* loader = project.pendingResultFrames_.cbegin()->loader;
        const auto group = project.ioRetirementGroup();
        return group && group->owns(loader) ? loader : nullptr;
    }
    static QList<AsyncPackageLoader*> packageLoaders(const Project& project)
    {
        QList<AsyncPackageLoader*> result;
        for (const auto& pending : project.pendingResultPackages_) result.append(pending.loader);
        return result;
    }
    static QList<AsyncResultFrameLoader*> frameLoaders(const Project& project)
    {
        QList<AsyncResultFrameLoader*> result;
        for (const auto& pending : project.pendingResultFrames_) result.append(pending.loader);
        return result;
    }
    static bool startRegistered(Project& project, QThread* loader)
    {
        const auto group = project.ioRetirementGroup();
        if (!group || !loader || !group->owns(loader)) return false;
        group->poll(); // Issue actual queued work without dispatching owner publication.
        return group->hasStarted(loader);
    }
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }

private slots:
    void admissionLeavesEventLoopResponsiveAndPublishesOnOwnerThread();
    void pathAliasesShareOneAdmissionAndCanRequestLayers();
    void cancellationAfterWorkerExitPreventsPublication();
    void newProjectDiscardsQueuedAdmission();
    void failedAdmissionRequiresExplicitRetry();
    void deduplicatedAdmissionStillChecksExpectedRunId();
    void closingProjectRetainsWorkerUntilNativeExitAndModelDestruction();
    void frameCacheMissIsAsyncAndOversizedFrameIsHandedToView();
    void cancelledFrameDoesNotPublishOrPoisonOtherFrames();
    void changedGridRejectsOldFrameAndAllowsFreshRequest();
    void frameIntegrityFailureNeedsExplicitRetry();
    void replacingProjectDropsPendingFrame();
    void packageAdmissionsAreQueuedAndQueuedCancellationIsImmediate();
    void frameWorkersRespectCombinedConcurrencyLimit();
    void manifestBindingRejectsReplacementBeforeAsyncAdmission();
    void pendingAndCachedTokensCannotWeakenBoundAdmission();
    void packagesKeepTheirOwnPendingFolderTargets();
};

void AsyncPackageLoaderTests::packagesKeepTheirOwnPendingFolderTargets()
{
    QTemporaryDir directory;
    const QString northPath = Package(directory.path(), QStringLiteral("north-run"));
    const QString southPath = Package(directory.path(), QStringLiteral("south-run"));
    const QString deletedPath = Package(directory.path(), QStringLiteral("deleted-folder-run"));
    QVERIFY(!northPath.isEmpty() && !southPath.isEmpty() && !deletedPath.isEmpty());
    auto owner = QSharedPointer<Project>::create();
    Project& project = *owner;
    QString error;
    QVERIFY2(retirement_.installProject(owner, &error), qPrintable(error));
    const auto root = ProjectNode::TypeRootId(ProjectObjectType::Results);
    const auto north = project.createObjectFolder(root, QStringLiteral("North"));
    const auto south = project.createObjectFolder(root, QStringLiteral("South"));
    const auto deleted = project.createObjectFolder(south, QStringLiteral("Temporary"));
    QVERIFY(!north.isEmpty() && !south.isEmpty() && !deleted.isEmpty());
    QSignalSpy finished(&project, &Project::resultPackageFinished);
    {
        const auto target = project.targetObjectLoad(north);
        QVERIFY(project.requestResultPackage(northPath, {}, true));
    }
    {
        const auto target = project.targetObjectLoad(south);
        QVERIFY(project.requestResultPackage(southPath, {}, true));
    }
    {
        const auto target = project.targetObjectLoad(deleted);
        QVERIFY(project.requestResultPackage(deletedPath, {}, true));
    }
    QVERIFY(project.renameObjectFolder(north, QStringLiteral("North shore")));
    QVERIFY(project.deleteObjectFolder(deleted));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{3}, 10000);
    for (const auto& result : finished) QVERIFY(result.at(1).toBool());
    const auto package = [&project](const QString& name) -> const WorkspaceLayerData* {
        for (const auto& layer : project.layers())
            if (layer.kind == WorkspaceLayerKind::Group && layer.name == name) return project.document().layer(layer.id);
        return nullptr;
    };
    QVERIFY(package(QStringLiteral("north-run")));
    QCOMPARE(package(QStringLiteral("north-run"))->parentId, north);
    QVERIFY(package(QStringLiteral("south-run")));
    QCOMPARE(package(QStringLiteral("south-run"))->parentId, south);
    QVERIFY(package(QStringLiteral("deleted-folder-run")));
    QVERIFY(package(QStringLiteral("deleted-folder-run"))->parentId.isEmpty());

    // The cached path uses the same placement rules, with a single undo step.
    {
        const auto target = project.targetObjectLoad(south);
        QVERIFY(project.requestResultPackage(northPath, {}, true));
    }
    QCOMPARE(package(QStringLiteral("north-run"))->parentId, south);
    QVERIFY(project.undo());
    QCOMPARE(package(QStringLiteral("north-run"))->parentId, north);
}

void AsyncPackageLoaderTests::manifestBindingRejectsReplacementBeforeAsyncAdmission()
{
    QTemporaryDir directory;
    const QString id = QStringLiteral("same-id-replacement");
    const QString path = Package(directory.path(), id);
    const QString manifestPath = QDir(path).filePath(QStringLiteral("run_manifest.json"));
    QFile originalFile(manifestPath);
    QVERIFY(originalFile.open(QIODevice::ReadOnly));
    const QByteArray original = originalFile.readAll();
    originalFile.close();
    const QString expected = Hash(original);
    ResultDataset target;
    QString error;
    QVERIFY2(target.loadRunPackage(path, id, &error, {}, expected), qPrintable(error));
    QCOMPARE(target.manifestSha256(), expected);

    auto document = QJsonDocument::fromJson(original).object();
    document.insert(QStringLiteral("runtime"), QJsonObject{{QStringLiteral("replacement"), true}});
    const QByteArray replacement = QJsonDocument(document).toJson(QJsonDocument::Compact);
    const QString changed = Hash(replacement);
    QVERIFY(changed != expected);
    QVERIFY(Write(manifestPath, replacement));
    ResultDataset positiveControl;
    QVERIFY2(positiveControl.loadRunPackage(path, id, &error), qPrintable(error));
    QCOMPARE(positiveControl.manifestSha256(), changed);
    QVERIFY(!target.loadRunPackage(path, id, &error, {}, expected));
    QVERIFY(error.contains(QStringLiteral("checksum")));
    QCOMPARE(target.manifestSha256(), expected);
    QVERIFY(target.isLoaded());

    AsyncPackageLoader rejected(path, id, 0, 0, nullptr, expected);
    QSignalSpy rejectedFinished(&rejected, &AsyncPackageLoader::loadFinished);
    rejected.start();
    QTRY_COMPARE_WITH_TIMEOUT(rejectedFinished.size(), qsizetype{1}, 10000);
    QVERIFY(!rejectedFinished.front().front().toBool());
    QVERIFY(!rejected.adoptInto(target, &error));
    QCOMPARE(target.manifestSha256(), expected);

    AsyncPackageLoader accepted(path, id, 0, 0, nullptr, changed);
    QSignalSpy acceptedFinished(&accepted, &AsyncPackageLoader::loadFinished);
    accepted.start();
    QTRY_COMPARE_WITH_TIMEOUT(acceptedFinished.size(), qsizetype{1}, 10000);
    QVERIFY2(acceptedFinished.front().front().toBool(), qPrintable(acceptedFinished.front().at(1).toString()));
    QVERIFY2(accepted.adoptInto(target, &error), qPrintable(error));
    QCOMPARE(target.manifestSha256(), changed);
    target.clear();
    QVERIFY(target.manifestSha256().isEmpty());
}

void AsyncPackageLoaderTests::pendingAndCachedTokensCannotWeakenBoundAdmission()
{
    QTemporaryDir directory;
    const QString id = QStringLiteral("bound-project");
    const QString path = Package(directory.path(), id);
    QFile manifest(QDir(path).filePath(QStringLiteral("run_manifest.json")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    const QString expected = Hash(manifest.readAll());
    manifest.close();
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    QString error;
    QSignalSpy finished(&project, &Project::resultPackageFinished);
    QVERIFY(project.requestResultPackage(path, id));
    QVERIFY(!project.requestResultPackage(path, id, true, &error, expected));
    QVERIFY(!error.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY(finished.front().at(1).toBool());
    auto* cached = project.cachedResultDatasetForPath(path);
    QVERIFY(cached);
    QCOMPARE(cached->manifestSha256(), expected);
    const QString wrong(64, QLatin1Char('f'));
    QVERIFY(wrong != expected);
    QVERIFY(!project.requestResultPackage(path, id, true, &error, wrong));
    QVERIFY(project.layers().isEmpty());
    QVERIFY(!project.requestResultPackage(path, id, true, &error, QStringLiteral("invalid")));
    QVERIFY(project.requestResultPackage(path, id, true, &error, expected));
    QCOMPARE(project.layers().size(), qsizetype{2});

    auto pendingOwner = QSharedPointer<Project>::create();
    Project& pending = *pendingOwner;
    QVERIFY2(retirement_.installProject(pendingOwner, &runtimeError), qPrintable(runtimeError));
    QVERIFY(pending.requestResultPackage(path, id, false, &error, expected));
    QVERIFY(!pending.requestResultPackage(path, id, false, &error, wrong));
    QVERIFY(pending.requestResultPackage(path, id));
    QVERIFY(pending.requestResultPackage(path, id, true, &error, expected));
    QSignalSpy pendingFinished(&pending, &Project::resultPackageFinished);
    QTRY_COMPARE_WITH_TIMEOUT(pendingFinished.size(), qsizetype{1}, 10000);
    QVERIFY2(pendingFinished.front().at(1).toBool(), qPrintable(pendingFinished.front().at(2).toString()));
    QCOMPARE(pending.cachedResultDatasetForPath(path)->manifestSha256(), expected);
}

void AsyncPackageLoaderTests::admissionLeavesEventLoopResponsiveAndPublishesOnOwnerThread()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("async-large"), 1024, 256);
    QVERIFY(!path.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    QSignalSpy finished(&project, &Project::resultPackageFinished);
    QSignalSpy progress(&project, &Project::resultPackageProgress);
    bool timerFired = false;
    bool wrongThread = false;
    QObject publicationContext; // Disconnect before captured stack values leave scope.
    connect(&project, &Project::resultPackageFinished, &publicationContext,
        [&]() { wrongThread = QThread::currentThread() != project.thread(); });
    QTimer::singleShot(0, &publicationContext, [&]() { timerFired = true; });
    QVERIFY(project.requestResultPackage(path));
    QVERIFY(project.resultPackageLoading(path));
    QVERIFY(!project.cachedResultDatasetForPath(path));
    QVERIFY(project.layers().isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 15000);
    QVERIFY2(finished.front().at(1).toBool(), qPrintable(finished.front().at(2).toString()));
    QVERIFY(timerFired);
    QVERIFY(!wrongThread);
    QVERIFY(!progress.isEmpty());
    QVERIFY(!project.resultPackageLoading(path));
    ResultDataset* dataset = project.cachedResultDatasetForPath(path);
    QVERIFY(dataset);
    QCOMPARE(dataset->thread(), project.thread());
    QCOMPARE(dataset->runId(), QStringLiteral("async-large"));
    QCOMPARE(dataset->frame(QStringLiteral("state_eta"))->rows, 256);
    QCOMPARE(dataset->frame(QStringLiteral("state_eta"))->cols, 1024);
    QVERIFY(!project.isDirty());
}

void AsyncPackageLoaderTests::pathAliasesShareOneAdmissionAndCanRequestLayers()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("deduplicated"));
    QVERIFY(!path.isEmpty());
    const QString alias = QDir(path).filePath(QStringLiteral("../deduplicated/."));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    QSignalSpy finished(&project, &Project::resultPackageFinished);
    QVERIFY(project.requestResultPackage(path));
    QVERIFY(project.requestResultPackage(alias, QStringLiteral("deduplicated"), true));
    QCOMPARE(packageLoaders(project).size(), qsizetype{1});
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY(finished.front().at(1).toBool());
    QCOMPARE(project.cachedResultDatasetCount(), 1);
    QCOMPARE(project.cachedResultDatasetForPath(alias), project.cachedResultDatasetForPath(path));
    QCOMPARE(project.layers().size(), qsizetype{2});
    QVERIFY(project.isDirty());
    QString error;
    QVERIFY(!project.requestResultPackage(alias, QStringLiteral("wrong-id"), false, &error));
    QVERIFY(error.contains(QStringLiteral("run id")));
    QCOMPARE(project.cachedResultDatasetCount(), 1);
}

void AsyncPackageLoaderTests::cancellationAfterWorkerExitPreventsPublication()
{
    QTemporaryDir directory;
    const QString oldPath = Package(directory.path(), QStringLiteral("kept"));
    const QString newPath = Package(directory.path(), QStringLiteral("cancelled"));
    QVERIFY(!oldPath.isEmpty() && !newPath.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    ResultDataset* retained = project.resultDatasetForPath(oldPath);
    QVERIFY(retained);
    const auto retainedFrame = retained->frame(QStringLiteral("state_eta"));
    QSignalSpy finished(&project, &Project::resultPackageFinished);
    QVERIFY(project.requestResultPackage(newPath, {}, true));
    auto* loader = packageLoader(project);
    QVERIFY(loader);
    // Controlled test barrier only: the real scheduler starts this native
    // worker; owner completion is not dispatched before cancellation.
    QVERIFY(startRegistered(project, loader));
    QVERIFY(loader->wait(10000));
    project.cancelResultPackage(newPath);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY(!finished.front().at(1).toBool());
    QVERIFY(finished.front().at(2).toString().contains(QStringLiteral("cancelled")));
    QVERIFY(!project.cachedResultDatasetForPath(newPath));
    QCOMPARE(project.cachedResultDatasetCount(), 1);
    QCOMPARE(project.cachedResultDatasetForPath(oldPath), retained);
    QCOMPARE(retained->frame(QStringLiteral("state_eta")), retainedFrame);
    QVERIFY(project.layers().isEmpty());
    QVERIFY(!project.isDirty());
}

void AsyncPackageLoaderTests::newProjectDiscardsQueuedAdmission()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("old-project"));
    QVERIFY(!path.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    QSignalSpy finished(&project, &Project::resultPackageFinished);
    QVERIFY(project.requestResultPackage(path, {}, true));
    const QPointer<AsyncPackageLoader> loader = packageLoader(project);
    QVERIFY(loader);
    QVERIFY(startRegistered(project, loader));
    QVERIFY(loader->wait(10000));
    project.createNew(QStringLiteral("New document"));
    QTRY_VERIFY_WITH_TIMEOUT(loader.isNull(), 10000);
    QCOMPARE(finished.size(), qsizetype{0});
    QCOMPARE(project.cachedResultDatasetCount(), 0);
    QVERIFY(!project.resultPackageLoading(path));
    QVERIFY(project.layers().isEmpty());
    QCOMPARE(project.name(), QStringLiteral("New document"));
    QVERIFY(!project.isDirty());
}

void AsyncPackageLoaderTests::failedAdmissionRequiresExplicitRetry()
{
    QTemporaryDir directory;
    const QString path = QDir(directory.path()).filePath(QStringLiteral("repaired"));
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    QSignalSpy finished(&project, &Project::resultPackageFinished);
    QVERIFY(project.requestResultPackage(path));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY(!finished.front().at(1).toBool());
    QVERIFY(!project.resultPackageError(path).isEmpty());
    QCOMPARE(Package(directory.path(), QStringLiteral("repaired")), path);
    QString error;
    QVERIFY(!project.requestResultPackage(path, {}, false, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(finished.size(), qsizetype{1});
    project.clearResultPackageError(path);
    QVERIFY(project.requestResultPackage(path));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{2}, 10000);
    QVERIFY2(finished.back().at(1).toBool(), qPrintable(finished.back().at(2).toString()));
    QVERIFY(project.cachedResultDatasetForPath(path));
    QVERIFY(project.resultPackageError(path).isEmpty());
}

void AsyncPackageLoaderTests::deduplicatedAdmissionStillChecksExpectedRunId()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("actual-id"));
    QVERIFY(!path.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    QSignalSpy finished(&project, &Project::resultPackageFinished);
    QVERIFY(project.requestResultPackage(path));
    QVERIFY(project.requestResultPackage(path, QStringLiteral("different-id"), true));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY(!finished.front().at(1).toBool());
    QVERIFY(finished.front().at(2).toString().contains(QStringLiteral("run id")));
    QVERIFY(!project.cachedResultDatasetForPath(path));
    QVERIFY(project.layers().isEmpty());
    QVERIFY(!project.isDirty());
}

void AsyncPackageLoaderTests::closingProjectRetainsWorkerUntilNativeExitAndModelDestruction()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("closing"), 1024, 1024);
    QVERIFY(!path.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString runtimeError;
    QVERIFY2(retirement_.installProject(project, &runtimeError), qPrintable(runtimeError));
    QVERIFY(project->requestResultPackage(path));
    const QPointer<AsyncPackageLoader> loader = packageLoader(*project);
    QVERIFY(loader);
    QVERIFY(startRegistered(*project, loader));
    const QPointer<Project> retainedProject(project.data());
    QVERIFY(retirement_.releaseProject(project.data()));
    project.clear();
    QVERIFY(retainedProject && loader); // Strong owners outlive the caller.
    QTRY_VERIFY_WITH_TIMEOUT(retainedProject.isNull() && loader.isNull(), 10000);
}

void AsyncPackageLoaderTests::frameCacheMissIsAsyncAndOversizedFrameIsHandedToView()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("frame-large"), 512, 256);
    QVERIFY(!path.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    ResultDataset* dataset = project.resultDatasetForPath(path);
    QVERIFY(dataset);
    dataset->setCacheByteBudget(0);
    const QString id = QStringLiteral("state_eta");
    QVERIFY(!project.cachedResultFrame(path, id));
    QSignalSpy finished(&project, &Project::resultFrameFinished);
    bool timerFired = false;
    bool wrongThread = false;
    std::shared_ptr<FrameData> selectedFrame;
    QObject publicationContext; // Disconnect before captured stack values leave scope.
    connect(&project, &Project::resultFrameFinished, &publicationContext,
        [&](const QString& completedPath, const QString& completedId, const bool success,
            const QString&) {
            wrongThread = QThread::currentThread() != project.thread();
            if (success) selectedFrame = project.cachedResultFrame(completedPath, completedId);
        });
    QTimer::singleShot(0, &publicationContext, [&]() { timerFired = true; });
    QVERIFY(project.requestResultFrame(path, id));
    QVERIFY(project.requestResultFrame(QDir(path).filePath(QStringLiteral(".")), id));
    QCOMPARE(frameLoaders(project).size(), qsizetype{1});
    QVERIFY(project.resultFrameLoading(path, id));
    QVERIFY(!project.cachedResultFrame(path, id));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY2(finished.front().at(2).toBool(), qPrintable(finished.front().at(3).toString()));
    QVERIFY(timerFired && !wrongThread);
    QVERIFY(selectedFrame);
    QCOMPARE(selectedFrame->rows, 256);
    QCOMPARE(selectedFrame->cols, 512);
    QCOMPARE(dataset->cachedBytes(), quint64{0});
    QVERIFY(!dataset->cachedFrame(id));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(project.cachedResultFrame(path, id), selectedFrame);
    selectedFrame.reset();
    QVERIFY(!project.cachedResultFrame(path, id));
    QVERIFY(!project.isDirty());
}

void AsyncPackageLoaderTests::cancelledFrameDoesNotPublishOrPoisonOtherFrames()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("cancel-frame"));
    QVERIFY(!path.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    ResultDataset* dataset = project.resultDatasetForPath(path);
    QVERIFY(dataset);
    dataset->setCacheByteBudget(0);
    const QString id = QStringLiteral("state_eta");
    QSignalSpy finished(&project, &Project::resultFrameFinished);
    QVERIFY(project.requestResultFrame(path, id));
    auto* loader = frameLoader(project);
    QVERIFY(loader);
    QVERIFY(startRegistered(project, loader));
    QVERIFY(loader->wait(10000));
    project.cancelResultFrame(path, id);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY(!finished.front().at(2).toBool());
    QVERIFY(finished.front().at(3).toString().contains(QStringLiteral("cancelled")));
    QVERIFY(!project.cachedResultFrame(path, id));
    QCOMPARE(project.cachedResultDatasetForPath(path), dataset);
    QCOMPARE(dataset->runId(), QStringLiteral("cancel-frame"));
    QVERIFY(!project.isDirty());
}

void AsyncPackageLoaderTests::changedGridRejectsOldFrameAndAllowsFreshRequest()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("transpose-frame"), 2, 3);
    QVERIFY(!path.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    ResultDataset* dataset = project.resultDatasetForPath(path);
    QVERIFY(dataset);
    dataset->setCacheByteBudget(0);
    const QString id = QStringLiteral("state_eta");
    QSignalSpy finished(&project, &Project::resultFrameFinished);
    QVERIFY(project.requestResultFrame(path, id));
    auto* loader = frameLoader(project);
    QVERIFY(loader);
    QVERIFY(startRegistered(project, loader));
    QVERIFY(loader->wait(10000));
    GridDataset::ParsedGrid grid;
    grid.rows = 3;
    grid.cols = 2;
    grid.data = {{1, 1}, {1, 1}, {1, 1}};
    project.gridDataset()->applyParsedData(std::move(grid));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY(!finished.front().at(2).toBool());
    QVERIFY(!project.cachedResultFrame(path, id));
    // Failure belongs to the old generation and must not block the new grid.
    QVERIFY(project.resultFrameError(path, id).isEmpty());
    std::shared_ptr<FrameData> selected;
    QObject publicationContext; // Disconnect before captured stack values leave scope.
    connect(&project, &Project::resultFrameFinished, &publicationContext,
        [&](const QString& completedPath, const QString& completedId, bool success, const QString&) {
            if (success) selected = project.cachedResultFrame(completedPath, completedId);
        });
    QVERIFY(project.requestResultFrame(path, id));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{2}, 10000);
    QVERIFY2(finished.back().at(2).toBool(), qPrintable(finished.back().at(3).toString()));
    QVERIFY(selected);
    QCOMPARE(selected->rows, 3);
    QCOMPARE(selected->cols, 2);
}

void AsyncPackageLoaderTests::frameIntegrityFailureNeedsExplicitRetry()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("frame-corruption"));
    QVERIFY(!path.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    ResultDataset* dataset = project.resultDatasetForPath(path);
    QVERIFY(dataset);
    dataset->setCacheByteBudget(0);
    const QString id = QStringLiteral("state_eta");
    QVERIFY(Write(QDir(path).filePath(QStringLiteral("results/eta.txt")), "9 9 \n9 9 \n"));
    QSignalSpy finished(&project, &Project::resultFrameFinished);
    QVERIFY(project.requestResultFrame(path, id));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY(!finished.front().at(2).toBool());
    QVERIFY(!project.cachedResultFrame(path, id));
    QVERIFY(!project.resultFrameError(path, id).isEmpty());
    QVERIFY(!project.requestResultFrame(path, id));
    QCOMPARE(Package(directory.path(), QStringLiteral("frame-corruption")), path);
    project.clearResultFrameError(path, id);
    QVERIFY(project.requestResultFrame(path, id));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{2}, 10000);
    QVERIFY2(finished.back().at(2).toBool(), qPrintable(finished.back().at(3).toString()));
    QVERIFY(project.resultFrameError(path, id).isEmpty());
}

void AsyncPackageLoaderTests::replacingProjectDropsPendingFrame()
{
    QTemporaryDir directory;
    const QString path = Package(directory.path(), QStringLiteral("frame-project"));
    QVERIFY(!path.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    ResultDataset* dataset = project.resultDatasetForPath(path);
    QVERIFY(dataset);
    dataset->setCacheByteBudget(0);
    QSignalSpy finished(&project, &Project::resultFrameFinished);
    QVERIFY(project.requestResultFrame(path, QStringLiteral("state_eta")));
    const QPointer<AsyncResultFrameLoader> loader = frameLoader(project);
    QVERIFY(loader);
    QVERIFY(startRegistered(project, loader));
    QVERIFY(loader->wait(10000));
    project.createNew();
    QTRY_VERIFY_WITH_TIMEOUT(loader.isNull(), 10000);
    QCOMPARE(finished.size(), qsizetype{0});
    QCOMPARE(project.cachedResultDatasetCount(), 0);
    QVERIFY(!project.resultFrameLoading(path, QStringLiteral("state_eta")));
}

void AsyncPackageLoaderTests::packageAdmissionsAreQueuedAndQueuedCancellationIsImmediate()
{
    QTemporaryDir directory;
    const QString first = Package(directory.path(), QStringLiteral("queue-first"));
    const QString cancelled = Package(directory.path(), QStringLiteral("queue-cancelled"));
    const QString last = Package(directory.path(), QStringLiteral("queue-last"));
    QVERIFY(!first.isEmpty() && !cancelled.isEmpty() && !last.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    QSignalSpy finished(&project, &Project::resultPackageFinished);
    QVERIFY(project.requestResultPackage(first));
    auto* firstWorker = packageLoader(project);
    QVERIFY(firstWorker);
    QVERIFY(startRegistered(project, firstWorker));
    QVERIFY(firstWorker->wait(10000));
    // Native completion alone does not release a slot before owner publication.
    QVERIFY(project.requestResultPackage(cancelled));
    QVERIFY(project.requestResultPackage(last));
    int started = 0;
    const auto loaders = packageLoaders(project);
    QCOMPARE(loaders.size(), qsizetype{3});
    for (auto* loader : loaders) {
        QVERIFY(project.ioRetirementGroup()->owns(loader));
        if (project.ioRetirementGroup()->hasStarted(loader)) ++started;
    }
    QCOMPARE(started, 1);
    QCOMPARE(project.ioRetirementGroup()->activeReaders(QtThreadRetirementGroup::Kind::Package), 1);
    QCOMPARE(project.ioRetirementGroup()->retainedJobs(), 3);
    project.cancelResultPackage(cancelled);
    QVERIFY(!project.resultPackageLoading(cancelled));
    QVERIFY(project.resultPackageLoading(last));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{3}, 10000);
    QVERIFY(project.cachedResultDatasetForPath(first));
    QVERIFY(project.cachedResultDatasetForPath(last));
    QVERIFY(!project.cachedResultDatasetForPath(cancelled));
    QCOMPARE(project.cachedResultDatasetCount(), 2);
}

void AsyncPackageLoaderTests::frameWorkersRespectCombinedConcurrencyLimit()
{
    QTemporaryDir directory;
    const QString frameA = Package(directory.path(), QStringLiteral("parallel-frame-a"));
    const QString frameB = Package(directory.path(), QStringLiteral("parallel-frame-b"));
    const QString package = Package(directory.path(), QStringLiteral("parallel-package"));
    QVERIFY(!frameA.isEmpty() && !frameB.isEmpty() && !package.isEmpty());
    auto projectOwner = QSharedPointer<Project>::create();
    Project& project = *projectOwner;
    QString runtimeError;
    QVERIFY2(retirement_.installProject(projectOwner, &runtimeError), qPrintable(runtimeError));
    const QString id = QStringLiteral("state_eta");
    QVERIFY(project.resultDatasetForPath(frameA));
    QVERIFY(project.resultDatasetForPath(frameB));
    project.cachedResultDatasetForPath(frameA)->setCacheByteBudget(0);
    project.cachedResultDatasetForPath(frameB)->setCacheByteBudget(0);
    QSignalSpy frames(&project, &Project::resultFrameFinished);
    QSignalSpy packages(&project, &Project::resultPackageFinished);
    QVERIFY(project.requestResultPackage(package));
    auto* packageWorker = packageLoader(project);
    QVERIFY(packageWorker);
    QVERIFY(startRegistered(project, packageWorker));
    QVERIFY(packageWorker->wait(10000));
    QVERIFY(project.requestResultFrame(frameA, id));
    auto* frameWorker = frameLoader(project);
    QVERIFY(frameWorker);
    QVERIFY(startRegistered(project, frameWorker));
    QVERIFY(frameWorker->wait(10000));
    QVERIFY(project.requestResultFrame(frameB, id));
    int started = 0;
    for (auto* loader : frameLoaders(project)) {
        QVERIFY(project.ioRetirementGroup()->owns(loader));
        if (project.ioRetirementGroup()->hasStarted(loader)) ++started;
    }
    QCOMPARE(started, 1); // One package + one frame owns the two available slots.
    QCOMPARE(project.ioRetirementGroup()->activeReaders(QtThreadRetirementGroup::Kind::Package) +
             project.ioRetirementGroup()->activeReaders(QtThreadRetirementGroup::Kind::Frame), 2);
    project.cancelResultFrame(frameB, id);
    QVERIFY(!project.resultFrameLoading(frameB, id));
    QTRY_COMPARE_WITH_TIMEOUT(frames.size(), qsizetype{2}, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(packages.size(), qsizetype{1}, 10000);
    QVERIFY(project.cachedResultDatasetForPath(package));
    QVERIFY(!project.cachedResultFrame(frameB, id));
}

QTEST_GUILESS_MAIN(AsyncPackageLoaderTests)
#include "AsyncPackageLoaderTests.moc"
