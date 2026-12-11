#include "model/SolverRunQueue.h"
#include "model/SolverInputSnapshot.h"
#include "model/SolverRunStore.h"
#include "model/ParameterSnapshot.h"
#include "model/ResultDataset.h"
#include "model/TerminalRunManifest.h"
#include "model/RunCatalog.h"
#include "model/ApplicationStateRepository.h"
#include "model/GaugeSeries.h"
#include "model/BuildingLoadSeries.h"
#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "model/ScenarioDocument.h"
#include "model/NativeResultAnalysis.h"
#include "model/ProjectMountLease.h"
#include "solver/SolverHostProtocol.h"
#include "solver/SolverDispatcher.h"
#include "ui/SimulationRunnerWidget.h"
#include "model/ParameterSet.h"
#include "model/RunSession.h"
#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSet>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QThreadPool>
#include <QThread>
#include <QProcessEnvironment>
#include <QUuid>
#include <QtTest>
#include <algorithm>
#include <thread>
#include <cmath>

#ifndef NSKTSH_TEST_SOLVER_VALID
#error Compiled example provider is required
#endif
#ifndef NSKTSH_TEST_SOLVER_HOST
#error Compiled isolated application host is required
#endif

namespace {
class QueueTestRoot final : public QTemporaryDir { public: ~QueueTestRoot(){ QThreadPool::globalInstance()->waitForDone(); } };
const QByteArray Terrain("ncols 3\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -4 -8\n-16 -32 -64\n");
bool Write(const QString& path,const QByteArray& bytes) {QFile file(path);return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size();}
QByteArray Read(const QString& path) {QFile file(path);return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray();}
SolverRunOptions Options(const QString& root,const QString& id) {
    SolverRunOptions options;options.applicationDataDirectory=root;options.runId=id;options.packageDirectory=QDir(root).filePath("runs/"+id);
    options.parameterSnapshot=DefaultParameterSnapshot();options.parameterSnapshot.insert("timesteps",4);options.parameterSnapshot.insert("delta_t",.25);
    options.bathymetryPath=QDir(root).filePath("terrain.asc");options.libraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID);options.requiredSolverId="sdk-example";options.requiredSolverVersion="1.0.0";
    options.hostExecutablePath=QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST);options.hardTimeoutSeconds=20;options.cancellationGraceMilliseconds=100;options.snapshotIntervalOverride=2;return options;
}
RunProfile WidgetProfile() {
    RunProfile profile;profile.solverLibraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID);
    profile.solverId="sdk-example";profile.solverVersion="1.0.0";profile.snapshotIntervalSteps=2;
    profile.saveVelocities=false;profile.saveBathymetry=false;profile.checkpointsEnabled=false;
    profile.maximumMemoryBytes=64ULL*1024*1024;profile.maximumStagingBytes=128ULL*1024*1024;profile.hardTimeoutSeconds=20;
    return profile;
}
QSet<QString> QueueIds(const QString& root) {
    QSet<QString> ids;for(const auto& record:SolverRunQueue::scan(root))ids.insert(record.runId);return ids;
}
QList<SolverQueuedRunRecord> AddedEntries(const QString& root,const QSet<QString>& before) {
    QList<SolverQueuedRunRecord> records;for(const auto& record:SolverRunQueue::scan(root))if(!before.contains(record.runId))records.append(record);return records;
}
void Hidden(QProcess& process) {
    auto environment=QProcessEnvironment::systemEnvironment();environment.insert("NSKTSH_QUEUE_TEST_APPLICATION",QCoreApplication::applicationName());process.setProcessEnvironment(environment);
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args){args->flags|=0x08000000;});
#else
    Q_UNUSED(process);
#endif
}
}

class SolverRunQueueTests final:public QObject {
    Q_OBJECT
private slots:
    void preparationDoesNotSolveAndDispatchUsesOwnedNativeInput();
    void fifoSingleDispatcherAndPendingCancellation();
    void modifiedProviderCannotDispatch();
    void modifiedNumericalPayloadCannotDispatch();
    void processDeathPreservesPendingAndReleasesGlobalClaim();
    void preparedInputsSurviveRestartAndTempChange();
    void cancellationAndDispatchHaveOneWinner();
    void prematureFinishKeepsTheDispatcherUntilTheAuthenticatedHostExits();
    void droppedCoordinatorRetainsItsLiveHostSlotWithoutTheThreadPool();
    void malformedMetadataAndUnsafeLocatorsAreRejected();
    void privateQueuedAdmissionRejectsUnboundTypedFields();
    void expiredCoordinatorCannotStartAnUnboundHost();
    void parentOwnedPreHostFallbackIsPreservedWhenCoordinatorIsReleased();
    void queuedV2NativeAndGaugePortsUseRecordedInput();
    void queuedV3BuildingsKeepRecordedGeometryAndLoads();
    void deadDispatchOwnerConsumesAttemptAndCanRestoreOwnedModel();
    void widgetPreparesTwoOwnedModelsAndDispatchesTheirRecordedOrder();
    void widgetCloseCancelsCurrentPreservesPendingAndReopensPaused();
    void restoredUiQueueStaysPausedUntilExplicitStart();
};

void SolverRunQueueTests::preparationDoesNotSolveAndDispatchUsesOwnedNativeInput() {
    QueueTestRoot root;QVERIFY(root.isValid());QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;
    auto options=Options(root.path(),"owned");SolverQueuedRunRecord record;
    QVERIFY2(SolverRunQueue::prepare(options,record,&error),qPrintable(error));
    QCOMPARE(record.state,QString("queued"));QVERIFY(record.valid);QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QVERIFY(!QFileInfo::exists(root.filePath("runs")));
    const auto readyBefore=Read(QDir(record.directory).filePath("ready.json"));
    auto snapshot=SolverInputSnapshot::load(QDir(record.directory).filePath("prepared-input"),&error);QVERIFY2(snapshot,qPrintable(error));
    QCOMPARE(snapshot->abi().steps,quint64(4));QCOMPARE(snapshot->abi().step_seconds,.25);QCOMPARE(snapshot->abi().grids[0].depth[0],2.0);
    QVERIFY(QFile::remove(options.bathymetryPath));options.parameterSnapshot.insert("timesteps",99);
    auto dispatch=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(dispatch,qPrintable(error));
    QCOMPARE(dispatch->record().runId,QString("owned"));QCOMPARE(dispatch->options().queuedPreparedManifestSha256,snapshot->manifestSha256());
    SolverRunJob job(dispatch->options());QSignalSpy logs(&job,&SolverRunJob::runLog);job.start();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),20000);job.wait();
    QVERIFY2(job.succeeded(),qPrintable(job.errorString()));QVERIFY2(dispatch->finish(&error),qPrintable(error));
    bool exactSnapshot=false;for(const auto& row:logs)if(row[0].toString().contains("exact owned queued numerical snapshot"))exactSnapshot=true;QVERIFY(exactSnapshot);
    ResultDataset results;QVERIFY2(results.loadRunPackage(job.packageDirectory(),"owned",&error),qPrintable(error));QCOMPARE(results.timesteps(),QList<int>({0,2,4}));
    QCOMPARE(results.frame(0)->values,(std::vector<double>{.02,.04,.08,.16,.32,.64}));QCOMPARE(results.frame(4)->values,std::vector<double>(6,0.0));
    QCOMPARE(Read(QDir(record.directory).filePath("ready.json")),readyBefore);QCOMPARE(SolverRunQueue::readSummary(record.directory).state,QString("completed"));
    const auto journal=SolverRunStore::readSummary(root.filePath("solver-jobs/owned"));QVERIFY(journal.valid);QCOMPARE(journal.state.value("prepared_manifest_sha256").toString(),snapshot->manifestSha256());
}

void SolverRunQueueTests::fifoSingleDispatcherAndPendingCancellation() {
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;SolverQueuedRunRecord a,b,c;
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"a"),a,&error),qPrintable(error));
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"b"),b,&error),qPrintable(error));
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"c"),c,&error),qPrintable(error));
    QVERIFY2(SolverRunQueue::cancelQueued(b.directory,&error),qPrintable(error));QCOMPARE(SolverRunQueue::readSummary(b.directory).state,QString("cancelled"));
    auto first=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(first,qPrintable(error));QCOMPARE(first->record().runId,QString("a"));
    QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY(error.contains("owns the DLL dispatcher"));
    QVERIFY(!SolverRunQueue::cancelQueued(a.directory,&error));QVERIFY(error.contains("dispatch already won"));
    SolverRunJob job(first->options());job.start();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),20000);job.wait();QVERIFY2(job.succeeded(),qPrintable(job.errorString()));QVERIFY(first->finish(&error));
    auto second=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(second,qPrintable(error));QCOMPARE(second->record().runId,QString("c"));
    SolverRunJob secondJob(second->options());secondJob.start();QTRY_VERIFY_WITH_TIMEOUT(secondJob.isFinished(),20000);secondJob.wait();QVERIFY2(secondJob.succeeded(),qPrintable(secondJob.errorString()));QVERIFY(second->finish(&error));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/b")));QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY(error.isEmpty());
}

void SolverRunQueueTests::modifiedProviderCannotDispatch() {
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;auto options=Options(root.path(),"provider-changed");
    const QString copy=root.filePath("owned-provider.dll");QVERIFY(QFile::copy(options.libraryPath,copy));options.libraryPath=copy;SolverQueuedRunRecord record;
    QVERIFY2(SolverRunQueue::prepare(options,record,&error),qPrintable(error));QFile file(copy);QVERIFY(file.open(QIODevice::Append));QVERIFY(file.write("changed")==7);file.close();
    QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY(!error.isEmpty());QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QCOMPARE(SolverRunQueue::readSummary(record.directory).state,QString("failed"));
}

void SolverRunQueueTests::modifiedNumericalPayloadCannotDispatch() {
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;SolverQueuedRunRecord record;
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"numeric-changed"),record,&error),qPrintable(error));
    const auto blobs=QDir(QDir(record.directory).filePath("prepared-input")).entryList({"*.bin"},QDir::Files);QVERIFY(!blobs.isEmpty());
    QFile blob(QDir(record.directory).filePath("prepared-input/"+blobs.first()));QVERIFY(blob.open(QIODevice::ReadWrite));const QByteArray first=blob.read(1);QCOMPARE(first.size(),1);QVERIFY(blob.seek(0));QCOMPARE(blob.write(QByteArray(1,static_cast<char>(first[0]^1))),qint64(1));blob.close();
    QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY(!error.isEmpty());QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QCOMPARE(SolverRunQueue::readSummary(record.directory).state,QString("failed"));
}

void SolverRunQueueTests::processDeathPreservesPendingAndReleasesGlobalClaim() {
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QProcess creator;Hidden(creator);
    creator.start(QCoreApplication::applicationFilePath(),{"--queue-prepare-child",root.path(),"survives"});QVERIFY(creator.waitForStarted(3000));
    QTRY_COMPARE_WITH_TIMEOUT(creator.state(),QProcess::NotRunning,15000);QCOMPARE(creator.exitStatus(),QProcess::NormalExit);QCOMPARE(creator.exitCode(),0);
    const QString directory=root.filePath("solver-queue/survives");const auto record=SolverRunQueue::readSummary(directory);QVERIFY2(record.valid,qPrintable(record.error));QCOMPARE(record.state,QString("queued"));QVERIFY(!record.needsRecovery);
    const QString ready=root.filePath("lock-ready.txt");QProcess owner;Hidden(owner);owner.start(QCoreApplication::applicationFilePath(),{"--queue-lock-child",root.path(),ready});QVERIFY(owner.waitForStarted(3000));QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(ready),3000);
    QString error;QVERIFY(!SolverRunQueue::acquireDispatcher(root.path(),&error));QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));
    owner.kill();QVERIFY(owner.waitForFinished(3000));auto dispatch=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(dispatch,qPrintable(error));QCOMPARE(dispatch->record().runId,QString("survives"));
    SolverRunJob job(dispatch->options());job.start();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),20000);job.wait();QVERIFY2(job.succeeded(),qPrintable(job.errorString()));QVERIFY(dispatch->finish(&error));
}

void SolverRunQueueTests::preparedInputsSurviveRestartAndTempChange()
{
    QueueTestRoot durable;
    QTemporaryDir preparationTemp;
    QVERIFY(durable.isValid());
    QVERIFY(preparationTemp.isValid());
    const QString runId = QStringLiteral("restart-with-owned-inputs");
    const QString terrain = durable.filePath(QStringLiteral("terrain.asc"));
    QVERIFY(Write(terrain, Terrain));

    QProcess preparation;
    Hidden(preparation);
    auto environment = preparation.processEnvironment();
    const QString oldTemp = QDir::toNativeSeparators(preparationTemp.path());
    environment.insert(QStringLiteral("TEMP"), oldTemp);
    environment.insert(QStringLiteral("TMP"), oldTemp);
    preparation.setProcessEnvironment(environment);
    preparation.start(QCoreApplication::applicationFilePath(),
                      {QStringLiteral("--queue-prepare-child"), durable.path(), runId, oldTemp});
    QVERIFY(preparation.waitForStarted(3000));
    QTRY_COMPARE_WITH_TIMEOUT(preparation.state(), QProcess::NotRunning, 15000);
    QCOMPARE(preparation.exitStatus(), QProcess::NormalExit);
    QCOMPARE(preparation.exitCode(), 0);

    const QString entry = durable.filePath(QStringLiteral("solver-queue/") + runId);
    const auto pending = SolverRunQueue::readSummary(entry);
    QVERIFY2(pending.valid, qPrintable(pending.error));
    QCOMPARE(pending.state, QStringLiteral("queued"));
    QVERIFY(!pending.needsRecovery);
    QVERIFY(QFileInfo::exists(QDir(entry).filePath(QStringLiteral("inputs.tsunamiproj"))));
    const QByteArray ready = Read(QDir(entry).filePath(QStringLiteral("ready.json")));
    QVERIFY(!ready.isEmpty());
    QVERIFY(preparationTemp.remove());
    QVERIFY(!QFileInfo::exists(oldTemp));
    QVERIFY(QFile::remove(terrain));

    QString error;
    auto dispatch = SolverRunQueue::claimNext(durable.path(), &error);
    QVERIFY2(dispatch, qPrintable(error));
    QCOMPARE(dispatch->record().runId, runId);
    QString payload;
    QVERIFY2(ProjectMountStore::managedRoot(dispatch->options().bathymetryPath, payload, &error),
             qPrintable(error));
    const QDir cache(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
    const QString base = cache.filePath(QStringLiteral("project-mounts/.nsktsh-project-mounts-v1"));
    const QString registry = cache.filePath(QStringLiteral("private-mount-registry-v1/stores.json"));
    QVERIFY(payload.startsWith(base + QStringLiteral("/workspaces/"), Qt::CaseInsensitive));
    QVERIFY(QFileInfo::exists(QDir(base).filePath(QStringLiteral("store.json"))));
    const auto stores = QJsonDocument::fromJson(Read(registry)).object().value("stores").toArray();
    QVERIFY(std::any_of(stores.begin(), stores.end(), [&base](const QJsonValue& store) {
        return store.toObject().value("root").toString().compare(base, Qt::CaseInsensitive) == 0;
    }));
    qInfo() << "Prepared in" << oldTemp << "; dispatch TEMP" << QDir::tempPath()
            << "; trusted registry" << registry << "; verified payload" << payload;

    SolverRunJob job(dispatch->options());
    job.start();
    QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 20000);
    job.wait();
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    QVERIFY2(dispatch->finish(&error), qPrintable(error));
    QCOMPARE(SolverRunQueue::readSummary(entry).state, QStringLiteral("completed"));
    QCOMPARE(Read(QDir(entry).filePath(QStringLiteral("ready.json"))), ready);
    const auto journal = SolverRunStore::readSummary(durable.filePath(QStringLiteral("solver-jobs/") + runId));
    QVERIFY2(journal.valid, qPrintable(journal.error));
    QCOMPARE(journal.state.value("prepared_manifest_sha256"), pending.ready.value("prepared_manifest_sha256"));
    ResultDataset results;
    QVERIFY2(results.loadRunPackage(job.packageDirectory(), runId, &error), qPrintable(error));
    QCOMPARE(results.timesteps(), QList<int>({0, 2, 4}));
}

void SolverRunQueueTests::cancellationAndDispatchHaveOneWinner() {
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;SolverQueuedRunRecord record;QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"race"),record,&error),qPrintable(error));
    std::atomic_bool start{false};bool cancelled=false;std::shared_ptr<SolverQueueDispatch> dispatch;QString cancelError,dispatchError;
    std::thread cancel([&]{while(!start.load())std::this_thread::yield();cancelled=SolverRunQueue::cancelQueued(record.directory,&cancelError);});
    std::thread claim([&]{while(!start.load())std::this_thread::yield();dispatch=SolverRunQueue::claimNext(root.path(),&dispatchError);});start.store(true);cancel.join();claim.join();
    const auto result=SolverRunQueue::readSummary(record.directory);QVERIFY2(result.valid,qPrintable(result.error));QVERIFY(cancelled!=static_cast<bool>(dispatch));
    if(cancelled){QCOMPARE(result.state,QString("cancelled"));QVERIFY(result.dispatch.isEmpty());QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));}
    else{QCOMPARE(result.state,QString("dispatched"));QVERIFY(!QFileInfo::exists(QDir(record.directory).filePath("cancel.json")));SolverRunJob job(dispatch->options());job.start();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),20000);job.wait();QVERIFY2(job.succeeded(),qPrintable(job.errorString()));QVERIFY(dispatch->finish(&error));}
}

void SolverRunQueueTests::malformedMetadataAndUnsafeLocatorsAreRejected() {
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;SolverQueuedRunRecord record;
    auto unsafe=Options(root.path(),"../escape");QVERIFY(!SolverRunQueue::prepare(unsafe,record,&error));QVERIFY(!QFileInfo::exists(root.filePath("solver-queue")));
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"metadata"),record,&error),qPrintable(error));
    const QString requestPath=QDir(record.directory).filePath("request.json");auto request=QJsonDocument::fromJson(Read(requestPath)).object();request.insert("schema_version",true);QVERIFY(Write(requestPath,QJsonDocument(request).toJson(QJsonDocument::Compact)));
    const auto rejected=SolverRunQueue::readSummary(record.directory);QVERIFY(!rejected.valid);QCOMPARE(rejected.state,QString("corrupt"));QVERIFY(!SolverRunQueue::cancelQueued(record.directory,&error));QVERIFY(!QFileInfo::exists(QDir(record.directory).filePath("cancel.json")));
}

void SolverRunQueueTests::prematureFinishKeepsTheDispatcherUntilTheAuthenticatedHostExits()
{
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;
    auto options=Options(root.path(),"finish-active");options.libraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE);options.requiredSolverId.clear();options.requiredSolverVersion.clear();
    SolverQueuedRunRecord active,pending;QVERIFY2(SolverRunQueue::prepare(options,active,&error),qPrintable(error));
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"finish-next"),pending,&error),qPrintable(error));
    auto dispatch=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(dispatch,qPrintable(error));
    QVERIFY(!dispatch->finish(&error));QVERIFY(error.contains("not been authenticated"));
    QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY(error.contains("owns the DLL dispatcher"));
    SolverRunJob job(dispatch->options());job.start();
    const QString journal=root.filePath("solver-jobs/finish-active");QTRY_COMPARE_WITH_TIMEOUT(SolverRunStore::readSummary(journal).phase,QString("running"),15000);
    const auto running=SolverRunStore::readSummary(journal);QVERIFY(running.owner);QVERIFY(RunnerProcessControl::isAlive(*running.owner));
    QVERIFY(!dispatch->finish(&error));QVERIFY(error.contains("not been proven exited"));
    QVERIFY(!dispatch->cancelBeforeStart(&error));QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY(error.contains("owns the DLL dispatcher"));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/finish-next")));QVERIFY(!QFileInfo::exists(QDir(active.directory).filePath("outcome.json")));
    job.cancel();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),10000);job.wait();QVERIFY(job.cancelled());QVERIFY(!RunnerProcessControl::isAlive(*running.owner));
    QVERIFY2(dispatch->finish(&error),qPrintable(error));QCOMPARE(SolverRunQueue::readSummary(active.directory).state,QString("cancelled"));
    auto next=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(next,qPrintable(error));QCOMPARE(next->record().runId,pending.runId);
    SolverRunJob successor(next->options());successor.start();QTRY_VERIFY_WITH_TIMEOUT(successor.isFinished(),20000);successor.wait();QVERIFY2(successor.succeeded(),qPrintable(successor.errorString()));QVERIFY2(next->finish(&error),qPrintable(error));
}

void SolverRunQueueTests::droppedCoordinatorRetainsItsLiveHostSlotWithoutTheThreadPool()
{
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;
    auto options=Options(root.path(),"dropped-active");options.libraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE);options.requiredSolverId.clear();options.requiredSolverVersion.clear();
    SolverQueuedRunRecord active,pending;QVERIFY2(SolverRunQueue::prepare(options,active,&error),qPrintable(error));
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"dropped-next"),pending,&error),qPrintable(error));
    auto dispatch=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(dispatch,qPrintable(error));SolverRunJob job(dispatch->options());job.start();
    const QString journal=root.filePath("solver-jobs/dropped-active");QTRY_COMPARE_WITH_TIMEOUT(SolverRunStore::readSummary(journal).phase,QString("running"),15000);
    const auto running=SolverRunStore::readSummary(journal);QVERIFY(running.owner);QVERIFY(RunnerProcessControl::isAlive(*running.owner));
    const QString receipt=QDir(active.directory).filePath("host.json");const auto originalReceipt=Read(receipt);auto changed=QJsonDocument::fromJson(originalReceipt).object();auto owner=changed.value("owner").toObject();
    owner.insert("birth",QString::number(running.owner->processStartToken+1));changed.insert("owner",owner);QVERIFY(Write(receipt,QJsonDocument(changed).toJson(QJsonDocument::Compact)));
    dispatch.reset();
    // The old destructor queued native unlock in this pool. Drain it while
    // the real host remains hung, so a transient delayed unlock cannot pass.
    QThreadPool::globalInstance()->waitForDone();QVERIFY(RunnerProcessControl::isAlive(*running.owner));
    QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY(error.contains("owns the DLL dispatcher"));
    QVERIFY(Write(receipt,originalReceipt));job.cancel();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),10000);job.wait();QVERIFY(job.cancelled());
    std::shared_ptr<SolverQueueDispatch> next;
    QTRY_VERIFY_WITH_TIMEOUT(next||(next=SolverRunQueue::claimNext(root.path(),&error)),5000);QCOMPARE(next->record().runId,pending.runId);
    QVERIFY(!RunnerProcessControl::isAlive(*running.owner));QVERIFY(!SolverRunQueue::readSummary(active.directory).dispatch.isEmpty());
    SolverRunJob successor(next->options());successor.start();QTRY_VERIFY_WITH_TIMEOUT(successor.isFinished(),20000);successor.wait();QVERIFY2(successor.succeeded(),qPrintable(successor.errorString()));QVERIFY2(next->finish(&error),qPrintable(error));
}

void SolverRunQueueTests::privateQueuedAdmissionRejectsUnboundTypedFields()
{
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;SolverQueuedRunRecord record;
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"private-admission"),record,&error),qPrintable(error));
    auto dispatch=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(dispatch,qPrintable(error));
    for(int mutation=0;mutation<4;++mutation){
        auto options=dispatch->options();
        if(mutation==0)options.queuedPreparedManifestSha256="not-a-digest";
        if(mutation==1)options.queuedAbiVersion=99;
        if(mutation==2)options.queuedPreparedInputDirectory=root.filePath("outside/prepared-input");
        if(mutation==3)options.queuedProviderSha256=QString(64,'0');
        const auto result=SolverHostProtocol::execute(options,{}, {}, {}, {});
        QVERIFY(result.started);QVERIFY(!result.error.isEmpty());QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/private-admission")));
    }
    QVERIFY2(dispatch->cancelBeforeStart(&error),qPrintable(error));
}

void SolverRunQueueTests::expiredCoordinatorCannotStartAnUnboundHost()
{
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;SolverQueuedRunRecord record;
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"expired"),record,&error),qPrintable(error));
    SolverQueuedRunRecord pending;QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"expired-next"),pending,&error),qPrintable(error));
    auto dispatch=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(dispatch,qPrintable(error));
    const auto options=dispatch->options();dispatch.reset();
    QThreadPool::globalInstance()->waitForDone();
    const auto abandoned=SolverRunQueue::readSummary(record.directory);QVERIFY2(abandoned.valid,qPrintable(abandoned.error));QCOMPARE(abandoned.state,QString("interrupted"));QVERIFY(!abandoned.needsRecovery);
    QCOMPARE(abandoned.outcome.value("error").toString(),QString("coordinator released before host startup"));
    SolverRunJob job(options);job.start();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),10000);job.wait();QVERIFY(!job.succeeded());
    QVERIFY2(job.errorString().contains("expired"),qPrintable(job.errorString()));QVERIFY(!QFileInfo::exists(root.filePath("runs/expired/run_manifest.json")));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-queue/expired/host.json")));
    const auto fallback=SolverRunStore::readSummary(root.filePath("solver-jobs/expired"));QVERIFY2(fallback.valid,qPrintable(fallback.error));QVERIFY(fallback.owner&&abandoned.dispatcher);
    QCOMPARE(fallback.owner->processId,abandoned.dispatcher->processId);QCOMPARE(fallback.owner->processStartToken,abandoned.dispatcher->processStartToken);QCOMPARE(fallback.owner->executablePath,abandoned.dispatcher->executablePath);
    QVERIFY((fallback.status=="failed"&&fallback.code=="host_start_failed")||(fallback.status=="cancelled"&&fallback.code=="cancelled")||(fallback.status=="timeout"&&fallback.code=="hard_timeout"));
    QVERIFY(!fallback.preparedAvailable);QVERIFY(fallback.state.value("prepared_manifest_sha256").toString().isEmpty());QVERIFY(fallback.state.value("binding_sha256").toString().isEmpty());
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/expired/prepared-input")));QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/expired/execution-binding.json")));
    auto next=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(next,qPrintable(error));QCOMPARE(next->record().runId,pending.runId);
    SolverRunJob successor(next->options());successor.start();QTRY_VERIFY_WITH_TIMEOUT(successor.isFinished(),20000);successor.wait();QVERIFY2(successor.succeeded(),qPrintable(successor.errorString()));QVERIFY2(next->finish(&error),qPrintable(error));
}

void SolverRunQueueTests::parentOwnedPreHostFallbackIsPreservedWhenCoordinatorIsReleased()
{
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;SolverQueuedRunRecord record,pending;
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"prehost-cancel"),record,&error),qPrintable(error));
    QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"prehost-next"),pending,&error),qPrintable(error));
    auto dispatch=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(dispatch,qPrintable(error));
    SolverRunJob job(dispatch->options());job.cancel();job.start();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),10000);job.wait();QVERIFY(job.cancelled());
    const QString journal=root.filePath("solver-jobs/prehost-cancel");const auto before=Read(QDir(journal).filePath("outcome.json"));
    const auto fallback=SolverRunStore::readSummary(journal);QVERIFY2(fallback.valid,qPrintable(fallback.error));QVERIFY(fallback.owner&&dispatch->record().dispatcher);
    QCOMPARE(fallback.owner->processId,dispatch->record().dispatcher->processId);QCOMPARE(fallback.owner->processStartToken,dispatch->record().dispatcher->processStartToken);
    QCOMPARE(fallback.status,QString("cancelled"));QCOMPARE(fallback.code,QString("cancelled"));QVERIFY(!fallback.preparedAvailable);
    dispatch.reset();QThreadPool::globalInstance()->waitForDone();
    QCOMPARE(Read(QDir(journal).filePath("outcome.json")),before);QCOMPARE(SolverRunQueue::readSummary(record.directory).state,QString("interrupted"));
    QVERIFY(!QFileInfo::exists(QDir(journal).filePath("prepared-input")));QVERIFY(!QFileInfo::exists(QDir(journal).filePath("execution-binding.json")));QVERIFY(!QFileInfo::exists(root.filePath("runs/prehost-cancel")));
    auto next=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(next,qPrintable(error));QCOMPARE(next->record().runId,pending.runId);
    SolverRunJob successor(next->options());successor.start();QTRY_VERIFY_WITH_TIMEOUT(successor.isFinished(),20000);successor.wait();QVERIFY2(successor.succeeded(),qPrintable(successor.errorString()));QVERIFY2(next->finish(&error),qPrintable(error));
}

void SolverRunQueueTests::queuedV2NativeAndGaugePortsUseRecordedInput()
{
    QueueTestRoot root;QString error;
    const QString source=root.filePath("native-source.asc");
    QVERIFY(Write(source,"ncols 4\nnrows 4\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-10 -10 -10 -10\n-10 -10 -10 -10\n-10 -10 -10 -10\n-10 -10 -10 -10\n"));
    LocalDomainPreparationOptions builder;builder.inputPath=source;builder.outputDirectory=root.filePath("prepared");
    builder.horizontalCrs="LOCAL_METRES";builder.verticalDatum="MSL";builder.mesh=true;
    builder.definition={{"schema_version",1},{"levels",QJsonArray{}},{"adaptation",QJsonObject{{"enabled",false}}}};
    QString manifest;QVERIFY2(LocalDomainPreparation::prepare(builder,&manifest,&error),qPrintable(error));
    const auto domain=PreparedDomain::load(manifest,&error);QVERIFY2(domain,qPrintable(error));
    RunupScenarioOptions run;run.solverId="prepared-mesh-dg-cpu";run.steps=5;run.stepSeconds=.25;run.maxCfl=.1;run.applicationOwnedOutput=true;
    const auto configuration=domain->buildRunupConfiguration(run,&error);QVERIFY2(configuration,qPrintable(error));auto config=*configuration;
    auto solver=config.value("solver").toObject();solver.insert("id","sdk-example-v2");solver.insert("version","1.0.0");config.insert("solver",solver);
    auto output=config.value("output").toObject();output.insert("snapshot_interval_steps",2);output.insert("save_velocities",false);output.insert("save_bathymetry",false);output.insert("checkpoints_enabled",false);
    output.insert("gauges",GaugeDefinitions::toJson({{QStringLiteral("native-point"),.15,.2}}));output.insert("gauge_sample_interval_steps",2);config.insert("output",output);
    const QString scenario=root.filePath("native.json");QVERIFY(Write(scenario,QJsonDocument(config).toJson()));
    auto options=Options(root.path(),"v2-native-queue");options.libraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_V2);options.requiredSolverId="sdk-example-v2";options.canonicalConfigPath=scenario;options.bathymetryPath.clear();options.snapshotIntervalOverride.reset();
    SolverQueuedRunRecord record;QVERIFY2(SolverRunQueue::prepare(options,record,&error),qPrintable(error));
    auto saved=SolverInputSnapshot::load(QDir(record.directory).filePath("prepared-input"),&error);QVERIFY2(saved&&saved->abiV2(),qPrintable(error));
    QCOMPARE(saved->abiV2()->gauges.point_count,quint64(1));QVERIFY(saved->abiV2()->native_output.quantity_mask!=0);
    QVERIFY(QFile::remove(source));QVERIFY(QFile::remove(scenario));QVERIFY(QFile::remove(domain->meshPath));
    auto dispatch=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(dispatch,qPrintable(error));SolverRunJob job(dispatch->options());job.start();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),20000);job.wait();QVERIFY2(job.succeeded(),qPrintable(job.errorString()));QVERIFY2(dispatch->finish(&error),qPrintable(error));
    GaugeSeries gauges;QVERIFY2(gauges.loadRunPackage(job.packageDirectory(),job.runId(),&error),qPrintable(error));QCOMPARE(gauges.completedSteps(),QList<quint64>({0,2,4,5}));
    const auto values=gauges.etaValues("native-point");QCOMPARE(values.size(),4);QVERIFY(std::abs(values.first()-.55)<1e-10);
    std::shared_ptr<const NativeResultAnalysis> native;QVERIFY2(NativeResultAnalysis::loadRunPackage(job.packageDirectory(),job.runId(),native,&error),qPrintable(error));QVERIFY(!native->fields().isEmpty());
    std::shared_ptr<const NativeAnalysisFrame> frame;QVERIFY2(native->frame(0,frame,&error),qPrintable(error));NativePointQuery point;point.point={.15,.2};NativeAnalysisSample sample;QVERIFY2(frame->evaluate(point,sample,&error),qPrintable(error));QVERIFY(sample.isValid());QVERIFY(std::abs(sample.value-values.first())<1e-10);
}

void SolverRunQueueTests::queuedV3BuildingsKeepRecordedGeometryAndLoads()
{
    QueueTestRoot root;QString error;QByteArray terrain="ncols 8\nnrows 8\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n";
    for(int row=0;row<8;++row)terrain+="-10 -10 -10 -10 -10 -10 -10 -10\n";
    const QString source=root.filePath("buildings.asc");QVERIFY(Write(source,terrain));auto config=ScenarioDocument::newCoastalConfiguration();
    config.insert("solver",QJsonObject{{"id","sdk-example-v3"},{"version","1.0.0"},{"options",QJsonObject{}}});config.insert("time",QJsonObject{{"step_seconds",.25},{"steps",5},{"horizon_seconds",1.25}});
    config.insert("grid",QJsonObject{{"rows",8},{"columns",8},{"generation_model","input"},{"x",QJsonObject{{"spacing_model","constant"},{"step",5}}},{"y",QJsonObject{{"spacing_model","constant"},{"step",5}}},{"registration",QJsonObject{{"model","axis_aligned_cell_center_v1"},{"first_cell_center_x",102.5},{"first_cell_center_y",202.5}}}});
    const QJsonObject asset{{"role","topobathymetry"},{"path",source},{"sha256",QString::fromLatin1(QCryptographicHash::hash(terrain,QCryptographicHash::Sha256).toHex())}};config.insert("inputs",QJsonArray{asset});
    auto coastal=config.value("coastal_data").toObject();coastal.insert("horizontal_crs","EPSG:32654");coastal.insert("vertical_datum","MSL");auto raster=coastal.value("topobathymetry").toObject();raster.insert("asset",asset);raster.insert("resolution_x",5);raster.insert("resolution_y",5);coastal.insert("topobathymetry",raster);config.insert("coastal_data",coastal);
    auto bathymetry=config.value("bathymetry").toObject();bathymetry.insert("minimum_calculation_depth",0);config.insert("bathymetry",bathymetry);
    auto output=config.value("output").toObject();output.insert("snapshot_interval_steps",2);output.insert("save_velocities",false);output.insert("save_bathymetry",false);output.insert("checkpoints_enabled",false);config.insert("output",output);
    const QString scenario=root.filePath("buildings.json");QVERIFY(Write(scenario,QJsonDocument(config).toJson()));
    BuildingModel building;building.id="signal-a";building.name="ARTIFICIAL queue geometry";building.horizontalCrs="EPSG:32654";building.verticalDatum="MSL";building.baseElevation=-10;building.height=12;building.footprint={{115,215},{120,215},{120,220},{115,220}};
    ModelDraft draft;draft.buildings={building};draft.rfProfile.applicationBasis="ARTIFICIAL SDK queue conformance; no physical or RF validation.";
    auto options=Options(root.path(),"v3-buildings-queue");options.libraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_V3);options.requiredSolverId="sdk-example-v3";options.canonicalConfigPath=scenario;options.bathymetryPath.clear();options.snapshotIntervalOverride.reset();options.modelDraft=draft;
    SolverQueuedRunRecord record;QVERIFY2(SolverRunQueue::prepare(options,record,&error),qPrintable(error));
    auto saved=SolverInputSnapshot::load(QDir(record.directory).filePath("prepared-input"),&error);QVERIFY2(saved&&saved->abiV3(),qPrintable(error));QCOMPARE(saved->abiV3()->structures.object_count,quint64(1));
    options.modelDraft->buildings[0].footprint={{125,215},{130,215},{130,220},{125,220}};QVERIFY(QFile::remove(source));QVERIFY(QFile::remove(scenario));
    auto dispatch=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(dispatch,qPrintable(error));SolverRunJob job(dispatch->options());job.start();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),20000);job.wait();QVERIFY2(job.succeeded(),qPrintable(job.errorString()));QVERIFY2(dispatch->finish(&error),qPrintable(error));
    ResultDataset results;QVERIFY2(results.loadRunPackage(job.packageDirectory(),job.runId(),&error),qPrintable(error));const auto loads=results.buildingLoads();QVERIFY(loads);QCOMPARE(loads->completedSteps(),QList<quint64>({0,2,4,5}));
    QCOMPARE(loads->values("signal-a",BuildingLoadComponent::ForceX),QList<double>({1000.125,1002.125,1004.125,1005.125}));
    QCOMPARE(loads->objectMetadata("signal-a").value("footprint_xy").toArray(),(QJsonArray{115,215,120,215,120,220,115,220}));
}

void SolverRunQueueTests::deadDispatchOwnerConsumesAttemptAndCanRestoreOwnedModel()
{
    QueueTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QProcess parent;Hidden(parent);
    parent.start(QCoreApplication::applicationFilePath(),{"--queue-run-child",root.path(),"abandoned"});QVERIFY(parent.waitForStarted(3000));
    const QString jobDirectory=root.filePath("solver-jobs/abandoned");
    QTRY_COMPARE_WITH_TIMEOUT(SolverRunStore::readSummary(jobDirectory).phase,QString("running"),15000);
    const auto running=SolverRunStore::readSummary(jobDirectory);QVERIFY(running.owner);QVERIFY(RunnerProcessControl::isAlive(*running.owner));
    parent.kill();QVERIFY(parent.waitForFinished(3000));QVERIFY(RunnerProcessControl::waitForFinished(*running.owner,5000));
    const QString directory=root.filePath("solver-queue/abandoned");const auto abandoned=SolverRunQueue::readSummary(directory);QVERIFY2(abandoned.valid,qPrintable(abandoned.error));QVERIFY(abandoned.needsRecovery);QCOMPARE(abandoned.state,QString("interrupted"));
    QString error;QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY(error.isEmpty());
    QVERIFY2(SolverRunStore::recoverAbandoned(jobDirectory,&error),qPrintable(error));QVERIFY2(SolverRunQueue::recoverAbandoned(directory,&error),qPrintable(error));
    QCOMPARE(SolverRunQueue::readSummary(directory).state,QString("interrupted"));QVERIFY(!SolverRunQueue::readSummary(directory).needsRecovery);
    QVERIFY(QFile::remove(root.filePath("terrain.asc")));ProjectStorageDocument restored;QVERIFY2(SolverRunQueue::restoreInputs(directory,restored,&error),qPrintable(error));
    QCOMPARE(restored.document.parameterSnapshot().value("timesteps"),QJsonValue(4));QVERIFY(QFileInfo::exists(restored.document.execution().bathymetryFile));
    QVERIFY(!QFileInfo::exists(root.filePath("runs/abandoned/run_manifest.json")));
}

void SolverRunQueueTests::widgetPreparesTwoOwnedModelsAndDispatchesTheirRecordedOrder()
{
    const auto appRoot=ApplicationStoragePaths::standard().durableRoot;
    QueueTestRoot source;QVERIFY(source.isValid());const QString input=source.filePath("terrain.asc");QVERIFY(Write(input,Terrain));
    ParameterSet parameters;QString error;QVERIFY(parameters.applySnapshot(Options(appRoot,"unused").parameterSnapshot,&error));
    SimulationRunnerWidget runner;runner.setParameterSet(&parameters);runner.setInputPaths({},input);runner.setRunProfile(WidgetProfile());
    auto* add=runner.findChild<QPushButton*>("enqueueSolverRunButton");QVERIFY(add&&add->isEnabled());
    int preparationGuards=0;
    connect(&runner,&SimulationRunnerWidget::prepareLaunch,&runner,[&](bool* allowed,ProjectMountLeaseSet*) {
        QCOMPARE(QThread::currentThread(),runner.thread());QVERIFY(*allowed);++preparationGuards;
        if(preparationGuards==1)parameters.setTimesteps(6);
    },Qt::DirectConnection);
    QSignalSpy finished(&runner,&SimulationRunnerWidget::simulationFinished);
    QSignalSpy inspected(&runner,&SimulationRunnerWidget::solverInspectionFinished);
    const auto before=QueueIds(appRoot);
    add->click();QVERIFY(runner.hasActiveRun());QTRY_VERIFY_WITH_TIMEOUT(!runner.hasActiveRun(),15000);
    auto added=AddedEntries(appRoot,before);QCOMPARE(added.size(),1);QVERIFY2(added[0].valid,qPrintable(added[0].error));QCOMPARE(added[0].state,QString("queued"));
    const QString firstId=added[0].runId;const QString firstDirectory=added[0].directory;
    auto first=SolverInputSnapshot::load(QDir(firstDirectory).filePath("prepared-input"),&error);QVERIFY2(first,qPrintable(error));QCOMPARE(first->abi().steps,quint64(6));
    parameters.setTimesteps(8);QVERIFY(add->isEnabled());add->click();QTRY_VERIFY_WITH_TIMEOUT(!runner.hasActiveRun(),15000);
    added=AddedEntries(appRoot,before);QCOMPARE(added.size(),2);QCOMPARE(preparationGuards,2);QCOMPARE(finished.count(),0);QCOMPARE(inspected.count(),0);QVERIFY(!runner.solverQueueRunning());
    QCOMPARE(added[0].runId,firstId);QCOMPARE(added[1].state,QString("queued"));const QString secondId=added[1].runId;
    auto second=SolverInputSnapshot::load(QDir(added[1].directory).filePath("prepared-input"),&error);QVERIFY2(second,qPrintable(error));QCOMPARE(second->abi().steps,quint64(8));
    for(const auto& record:added){QVERIFY(!QFileInfo::exists(QDir(appRoot).filePath("solver-jobs/"+record.runId)));QVERIFY(!QFileInfo::exists(QDir(appRoot).filePath("runs/"+record.runId)));}
    parameters.setTimesteps(99);QVERIFY(QFile::remove(input));
    runner.startSolverQueue();QTRY_COMPARE_WITH_TIMEOUT(finished.count(),2,30000);
    QVERIFY2(finished[0][0].toBool(),qPrintable(runner.runSession()->log()));QVERIFY2(finished[1][0].toBool(),qPrintable(runner.runSession()->log()));
    QCOMPARE(finished[0][2].toString(),firstId);QCOMPARE(finished[1][2].toString(),secondId);
    for(qsizetype index=0;index<added.size();++index){
        const auto record=SolverRunQueue::readSummary(added[index].directory);QVERIFY2(record.valid,qPrintable(record.error));QCOMPARE(record.state,QString("completed"));
        ResultDataset results;QVERIFY2(results.loadRunPackage(finished[index][1].toString(),record.runId,&error),qPrintable(error));
        QVERIFY(!results.timesteps().isEmpty());
        QCOMPARE(results.timesteps().back(),index==0?6:8);
    }
    QTRY_VERIFY_WITH_TIMEOUT(!runner.hasActiveRun()&&!runner.solverQueueRunning(),5000);
}

void SolverRunQueueTests::widgetCloseCancelsCurrentPreservesPendingAndReopensPaused()
{
    const auto appRoot=ApplicationStoragePaths::standard().durableRoot;
    QueueTestRoot source;QVERIFY(source.isValid());const QString input=source.filePath("terrain.asc");QVERIFY(Write(input,Terrain));QString error;
    auto hanging=Options(appRoot,"ui-close-active");hanging.bathymetryPath=input;hanging.libraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE);hanging.requiredSolverId.clear();hanging.requiredSolverVersion.clear();
    SolverQueuedRunRecord active,pending;QVERIFY2(SolverRunQueue::prepare(hanging,active,&error),qPrintable(error));
    auto successor=Options(appRoot,"ui-close-preserved");successor.bathymetryPath=input;QVERIFY2(SolverRunQueue::prepare(successor,pending,&error),qPrintable(error));
    const auto pendingReady=Read(QDir(pending.directory).filePath("ready.json"));
    ParameterSet parameters;QVERIFY(parameters.applySnapshot(successor.parameterSnapshot,&error));
    {
        SimulationRunnerWidget owner;owner.setParameterSet(&parameters);owner.setInputPaths({},input);owner.setRunProfile(WidgetProfile());
        QSignalSpy completion(&owner,&SimulationRunnerWidget::simulationFinished);QSignalSpy closeReady(&owner,&SimulationRunnerWidget::closeReady);
        owner.startSolverQueue();const QString jobDirectory=QDir(appRoot).filePath("solver-jobs/"+active.runId);
        QTRY_COMPARE_WITH_TIMEOUT(SolverRunStore::readSummary(jobDirectory).phase,QString("running"),15000);
        const auto running=SolverRunStore::readSummary(jobDirectory);QVERIFY(running.owner);QVERIFY(RunnerProcessControl::isAlive(*running.owner));
        auto* status=owner.findChild<QLabel*>("simulationStatus");auto* queueStatus=owner.findChild<QLabel*>("solverQueueStatus");
        auto* add=owner.findChild<QPushButton*>("enqueueSolverRunButton");QVERIFY(status&&queueStatus&&add&&add->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(owner.runSession()->state()==RunSession::State::Running&&status->text().startsWith("Status: Calculating"),5000);
        const QString calculationStatus=status->text();const auto before=QueueIds(appRoot);add->click();
        QTRY_VERIFY_WITH_TIMEOUT(!AddedEntries(appRoot,before).isEmpty()&&AddedEntries(appRoot,before).first().state==QString("queued")&&add->isEnabled(),15000);
        QCOMPARE(status->text(),calculationStatus);QVERIFY(queueStatus->text().contains("Queued "));
        const auto third=AddedEntries(appRoot,before).first();auto* history=owner.findChild<QListWidget*>("runHistoryList");QVERIFY(history);
        const auto findThird=[&]()->QListWidgetItem*{for(int row=0;row<history->count();++row)if(history->item(row)->data(Qt::UserRole+2).toString()=="dll:"+third.runId)return history->item(row);return nullptr;};
        auto* cancelPending=owner.findChild<QPushButton*>("cancelSelectedQueuedButton");QVERIFY(cancelPending);
        const QString thirdKey=QStringLiteral("dll:")+third.runId;
        const auto cancellationDiagnostic=[&]{const auto* row=findThird();const auto* snapshot=owner.findChild<QLabel*>("historySnapshotStatus");
            return QStringLiteral("run=%1 cachedState=%2 selected=%3 enabled=%4 snapshot=%5 queue=%6")
                .arg(third.runId,row?RunCatalog::stateText(static_cast<RunCatalogState>(row->data(Qt::UserRole+1).toInt())):QStringLiteral("missing"),
                    history->currentItem()?history->currentItem()->data(Qt::UserRole+2).toString():QString(),cancelPending->isEnabled()?QStringLiteral("true"):QStringLiteral("false"),
                    snapshot?snapshot->text():QStringLiteral("missing"),queueStatus->text());};
        const auto thirdCanBeCancelled=[&]{auto* row=findThird();if(!row)return false;if(history->currentItem()!=row)history->setCurrentItem(row);
            return row->data(Qt::UserRole+1).toInt()==static_cast<int>(RunCatalogState::Queued)&&
                history->currentItem()->data(Qt::UserRole+2).toString()==thirdKey&&cancelPending->isEnabled();};
        if(!thirdCanBeCancelled())qInfo().noquote()<<"Awaiting the exact queued history action:"<<cancellationDiagnostic();
        QTRY_VERIFY2_WITH_TIMEOUT(thirdCanBeCancelled(),qPrintable(cancellationDiagnostic()),10000);
        QSignalSpy cancelled(&owner,&SimulationRunnerWidget::historyOperationFinished);cancelPending->click();QTRY_COMPARE_WITH_TIMEOUT(cancelled.count(),1,10000);
        QVERIFY(cancelled[0][0].toBool());QCOMPARE(SolverRunQueue::readSummary(third.directory).state,QString("cancelled"));QCOMPARE(status->text(),calculationStatus);QVERIFY(queueStatus->text().contains("cancelled before dispatch"));
        QTimer respond;connect(&respond,&QTimer::timeout,&owner,[] {
            if(auto* message=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                for(auto* button:message->buttons())if(button->text()==QStringLiteral("Cancel Run and Close")){button->click();break;}
        });respond.start(1);
        QVERIFY(!owner.prepareForClose());QTRY_COMPARE_WITH_TIMEOUT(closeReady.count(),1,15000);respond.stop();
        QCOMPARE(completion.count(),1);QVERIFY(!completion[0][0].toBool());QCOMPARE(completion[0][2].toString(),active.runId);
        QVERIFY(!owner.hasActiveRun());QVERIFY(!owner.solverQueueRunning());QVERIFY(!RunnerProcessControl::isAlive(*running.owner));
        QCOMPARE(SolverRunQueue::readSummary(active.directory).state,QString("cancelled"));QVERIFY(owner.prepareForClose());
        const auto preserved=SolverRunQueue::readSummary(pending.directory);QVERIFY2(preserved.valid,qPrintable(preserved.error));QCOMPARE(preserved.state,QString("queued"));QVERIFY(preserved.dispatch.isEmpty());
        QCOMPARE(Read(QDir(pending.directory).filePath("ready.json")),pendingReady);QVERIFY(!QFileInfo::exists(QDir(appRoot).filePath("solver-jobs/"+pending.runId)));
    }
    QVERIFY(QFile::remove(input));
    SimulationRunnerWidget reopened;QSignalSpy inspection(&reopened,&SimulationRunnerWidget::solverInspectionFinished);QSignalSpy completion(&reopened,&SimulationRunnerWidget::simulationFinished);
    QTest::qWait(2200);QVERIFY(!reopened.solverQueueRunning());QCOMPARE(inspection.count(),0);QCOMPARE(completion.count(),0);QCOMPARE(SolverRunQueue::readSummary(pending.directory).state,QString("queued"));
    reopened.startSolverQueue();QTRY_COMPARE_WITH_TIMEOUT(completion.count(),1,20000);QVERIFY2(completion[0][0].toBool(),qPrintable(reopened.runSession()->log()));QCOMPARE(completion[0][2].toString(),pending.runId);
    QCOMPARE(SolverRunQueue::readSummary(pending.directory).state,QString("completed"));QCOMPARE(Read(QDir(pending.directory).filePath("ready.json")),pendingReady);reopened.pauseSolverQueue();
}

void SolverRunQueueTests::restoredUiQueueStaysPausedUntilExplicitStart() {
    const auto appRoot=ApplicationStoragePaths::standard().durableRoot;QVERIFY(!appRoot.isEmpty());QTemporaryDir source;QVERIFY(Write(source.filePath("terrain.asc"),Terrain));QString error;
    auto options=Options(appRoot,"ui-paused");options.bathymetryPath=source.filePath("terrain.asc");SolverQueuedRunRecord record;QVERIFY2(SolverRunQueue::prepare(options,record,&error),qPrintable(error));
    {
        SimulationRunnerWidget first;QVERIFY(!first.solverQueueRunning());QSignalSpy inspection(&first,&SimulationRunnerWidget::solverInspectionFinished);QSignalSpy finished(&first,&SimulationRunnerWidget::simulationFinished);
        QTest::qWait(2200);QCOMPARE(inspection.count(),0);QCOMPARE(finished.count(),0);QVERIFY(!QFileInfo::exists(QDir(appRoot).filePath("solver-jobs/ui-paused")));QCOMPARE(SolverRunQueue::readSummary(record.directory).state,QString("queued"));
    }
    SimulationRunnerWidget restored;QVERIFY(!restored.solverQueueRunning());QSignalSpy done(&restored,&SimulationRunnerWidget::simulationFinished);restored.startSolverQueue();QTRY_COMPARE_WITH_TIMEOUT(done.count(),1,20000);QVERIFY(done.first().at(0).toBool());QCOMPARE(done.first().at(2).toString(),record.runId);QCOMPARE(SolverRunQueue::readSummary(record.directory).state,QString("completed"));restored.pauseSolverQueue();QVERIFY(!restored.solverQueueRunning());
}

int main(int argc,char** argv) {
    const auto configureChild=[] {QCoreApplication::setOrganizationName("NskTshQueueTests");QCoreApplication::setApplicationName(qEnvironmentVariable("NSKTSH_QUEUE_TEST_APPLICATION"));QStandardPaths::setTestModeEnabled(true);};
    if(argc==4&&QString::fromLocal8Bit(argv[1])==QStringLiteral("--queue-lock-child")) {QCoreApplication app(argc,argv);configureChild();QString error;auto lease=SolverRunQueue::acquireDispatcher(QString::fromLocal8Bit(argv[2]),&error);if(!lease||!Write(QString::fromLocal8Bit(argv[3]),"ready"))return 2;QTimer::singleShot(30000,&app,&QCoreApplication::quit);return app.exec();}
    if ((argc == 4 || argc == 5) && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--queue-prepare-child")) {
        QCoreApplication app(argc, argv);
        configureChild();
        if (argc == 5 && !ProjectStorage::sameFilePath(QDir::tempPath(), QString::fromLocal8Bit(argv[4])))
            return 3;
        SolverQueuedRunRecord record;
        QString error;
        return SolverRunQueue::prepare(Options(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3])),
                                       record, &error) ? 0 : 2;
    }
    if(argc==4&&QString::fromLocal8Bit(argv[1])==QStringLiteral("--queue-run-child")) {QCoreApplication app(argc,argv);configureChild();const QString root=QString::fromLocal8Bit(argv[2]);auto options=Options(root,QString::fromLocal8Bit(argv[3]));options.libraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE);options.requiredSolverId.clear();options.requiredSolverVersion.clear();SolverQueuedRunRecord record;QString error;if(!SolverRunQueue::prepare(options,record,&error))return 2;auto dispatch=SolverRunQueue::claimNext(root,&error);if(!dispatch)return 3;SolverRunJob job(dispatch->options());job.start();while(!job.isFinished()){QCoreApplication::processEvents();QThread::msleep(10);}job.wait();return job.succeeded()?0:4;}
    QApplication app(argc,argv);QCoreApplication::setOrganizationName(QStringLiteral("NskTshQueueTests"));QCoreApplication::setApplicationName(QStringLiteral("Queue-")+QUuid::createUuid().toString(QUuid::Id128));QStandardPaths::setTestModeEnabled(true);QSettings::setDefaultFormat(QSettings::IniFormat);
    SolverRunQueueTests tests;const int result=QTest::qExec(&tests,argc,argv);const auto path=ApplicationStoragePaths::standard().durableRoot;
    const QString cache=QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    ProjectMountStore::waitForCleanup(5000);
    QThreadPool::globalInstance()->waitForDone();
    if(!cache.isEmpty()&&QFileInfo(cache).fileName()==QStringLiteral("cache")&&QFileInfo(QFileInfo(cache).absolutePath()).fileName()==QCoreApplication::applicationName()&&!QFileInfo(cache).isSymLink()&&!QFileInfo(cache).isJunction())QDir(cache).removeRecursively();
    if(!path.isEmpty()&&QFileInfo(path).fileName()==QCoreApplication::applicationName()&&!QFileInfo(path).isSymLink()&&!QFileInfo(path).isJunction())QDir(path).removeRecursively();return result;
}
#include "SolverRunQueueTests.moc"
