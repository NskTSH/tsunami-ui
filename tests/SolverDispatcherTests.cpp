#include "model/ApplicationStateRepository.h"
#include "model/NativeFilePath.h"
#include "model/ParameterSnapshot.h"
#include "model/ProjectStorage.h"
#include "model/ResultDataset.h"
#include "model/RunCatalog.h"
#include "model/RunSession.h"
#include "model/SolverDispatcherIndex.h"
#include "model/SolverRunQueue.h"
#include "model/SolverRunStore.h"
#include "solver/SolverDispatcher.h"
#include "solver/SolverHostProtocol.h"
#include "solver/SolverRunJob.h"
#include "ui/SimulationRunnerWidget.h"
#include "SolverHostProcessFixture_p.h"
#include "SolverDispatcherWindowsAcl_p.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QListWidget>
#include <QLockFile>
#include <QMetaMethod>
#include <QMessageBox>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSettings>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QThreadPool>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QVariant>
#include <QtTest>

#include <memory>
#include <optional>
#include <algorithm>
#include <utility>
#include <atomic>

#ifndef NSKTSH_TEST_SOLVER_VALID
#error The real SDK example provider is required
#endif
#ifndef NSKTSH_TEST_SOLVER_HANG_SOLVE
#error The noncooperative solve fixture is required
#endif
#if defined(NSKTSH_TEST_DISPATCHER_CAPACITY_ONLY) && defined(NSKTSH_TEST_DISPATCHER_LIFECYCLE_ONLY)
#error The dispatcher capacity and lifecycle test groups are mutually exclusive
#endif

namespace {
const QByteArray Terrain("ncols 3\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -4 -8\n-16 -32 -64\n");
const QString ChildApplicationVariable=QStringLiteral("NSKTSH_DISPATCHER_TEST_APPLICATION");

class DispatcherTestRoot final : public QTemporaryDir
{
public:
    void reportCleanupTiming() { reportCleanupTiming_=true; }
    ~DispatcherTestRoot()
    {
        QElapsedTimer elapsed;elapsed.start();
        if(reportCleanupTiming_)qInfo().noquote()<<"dispatcher-stage cleanup.pool-wait.start utc="<<QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)<<"root="<<path();
        QThreadPool::globalInstance()->waitForDone();
        if(reportCleanupTiming_)qInfo().noquote()<<"dispatcher-stage cleanup.pool-wait.finished elapsed_ms="<<elapsed.elapsed()<<"utc="<<QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)<<"; QTemporaryDir base cleanup follows";
    }
private:
    bool reportCleanupTiming_=false;
};

bool Write(const QString& path,const QByteArray& bytes)
{
    QFile file(path);return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size();
}
QByteArray Read(const QString& path)
{
    QFile file(path);return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray();
}
QString File(const QString& directory,const QString& name) { return QDir(directory).filePath(name); }
QString FixtureJournalPhase(const QString& journal)
{
    const QString statePath = File(journal, QStringLiteral("state.json"));
#ifdef Q_OS_WIN
    // The writer atomically replaces this file. A QFile reader would deny
    // delete sharing and make the test's own observation interfere with it.
    const QString native = NativeFilePath(statePath);
    const HANDLE input = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (input == INVALID_HANDLE_VALUE) return {};
    char buffer[16 * 1024];
    DWORD size = 0;
    const BOOL read = ReadFile(input, buffer, static_cast<DWORD>(sizeof(buffer)), &size, nullptr);
    CloseHandle(input);
    if (!read) return {};
    const QByteArray bytes(buffer, static_cast<qsizetype>(size));
#else
    const QByteArray bytes = Read(statePath);
#endif
    return QJsonDocument::fromJson(bytes).object().value("phase").toString();
}
QString Digest(const QByteArray& bytes) { return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()); }
QJsonObject Owner(const RunnerProcessIdentity& owner)
{
    return {{"pid",QString::number(owner.processId)},{"birth",QString::number(owner.processStartToken)},{"executable",owner.executablePath}};
}
bool SameOwner(const RunnerProcessIdentity& left,const RunnerProcessIdentity& right)
{
    return left.processId==right.processId&&left.processStartToken==right.processStartToken&&ProjectStorage::sameFilePath(left.executablePath,right.executablePath);
}
SolverRunOptions Options(const QString& root,const QString& id)
{
    SolverRunOptions options;options.applicationDataDirectory=root;options.runId=id;options.packageDirectory=File(root,"runs/"+id);
    options.parameterSnapshot=DefaultParameterSnapshot();options.parameterSnapshot.insert("timesteps",4);options.parameterSnapshot.insert("delta_t",.25);
    options.bathymetryPath=File(root,"terrain.asc");options.libraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID);
    options.requiredSolverId="sdk-example";options.requiredSolverVersion="1.0.0";options.snapshotIntervalOverride=2;
    options.hostExecutablePath=QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST);options.maximumMemoryBytes=64ULL*1024*1024;
    options.maximumStagingBytes=128ULL*1024*1024;options.hardTimeoutSeconds=20;options.cancellationGraceMilliseconds=100;
    return options;
}
SolverRunOptions HangingOptions(const QString& root, const QString& id)
{
    auto options = Options(root, id);
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE);
    options.requiredSolverId.clear();
    options.requiredSolverVersion.clear();
    return options;
}
void Hidden(QProcess& process)
{
    auto environment=QProcessEnvironment::systemEnvironment();environment.insert(ChildApplicationVariable,QCoreApplication::applicationName());process.setProcessEnvironment(environment);
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments){arguments->flags|=0x08000000;});
#endif
}
bool FinishJob(SolverRunJob& job,QString* error)
{
    job.start();QElapsedTimer time;time.start();
    while(!job.isFinished()&&time.elapsed()<20000)QTest::qWait(10);
    if(!job.isFinished()){job.cancel();job.wait(5000);if(error)*error=QStringLiteral("Fixture job exceeded its existing 20 s deadline.");return false;}
    job.wait();if(!job.succeeded()){if(error)*error=job.errorString();return false;}return true;
}
bool RunSuccessor(const QString& root,const QString& id,bool queued,QString* error)
{
    auto options=Options(root,id);std::shared_ptr<SolverQueueDispatch> queue;std::shared_ptr<SolverDispatchAttempt> immediate;
    if(queued){SolverQueuedRunRecord record;if(!SolverRunQueue::prepare(options,record,error))return false;queue=SolverRunQueue::claimNext(root,error);if(!queue)return false;options=queue->options();}
    else{immediate=SolverDispatcher::claimImmediate(options,error);if(!immediate)return false;}
    SolverRunJob job(options);if(!FinishJob(job,error))return false;
    if(!(queued?queue->finish(error):immediate->finish(error)))return false;
    ResultDataset result;if(!result.loadRunPackage(options.packageDirectory,id,error))return false;
    return result.timesteps()==QList<int>({0,2,4});
}

// Failure cleanup is deliberately tied to an observed host creation identity.
// It resumes all owned suspensions before stopping the parent or waiting.
class OwnedRunCleanup final
{
public:
    OwnedRunCleanup(QProcess& parent,SuspendedSolverHostFixture& suspension,QString directory)
        :parent_(parent),suspension_(suspension),directory_(std::move(directory)){}
    void setHost(const RunnerProcessIdentity& host) { host_=host; }
    ~OwnedRunCleanup()
    {
        suspension_.resume();
        if(parent_.state()!=QProcess::NotRunning){parent_.kill();parent_.waitForFinished(3000);}
        if(!host_){const auto record=SolverDispatcherIndex::readSummary(directory_);if(record.host)host_=record.host;}
        if(!host_||!ProjectStorage::sameFilePath(host_->executablePath,QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST)))return;
        if(!RunnerProcessControl::waitForFinished(*host_,5000)){
            QTest::qFail("Owned solver host did not stop after parent death; cleaning up the authenticated fixture.",__FILE__,__LINE__);
            QString ignored;RunnerProcessControl::terminate(*host_,72U,&ignored);RunnerProcessControl::waitForFinished(*host_,3000);
        }
        if(RunnerProcessControl::isAlive(*host_))QTest::qFail("Authenticated fixture host remains alive after cleanup.",__FILE__,__LINE__);
    }
private:
    QProcess& parent_;
    SuspendedSolverHostFixture& suspension_;
    QString directory_;
    std::optional<RunnerProcessIdentity> host_;
};

QJsonObject Marker(const QJsonObject& intent,const QByteArray& intentBytes,const QString& state,const QString& extra,const QJsonValue& value)
{
    return {{"format","nsktsh-solver-dispatch-marker"},{"schema_version",1},{"run_id",intent.value("run_id")},
        {"intent_sha256",Digest(intentBytes)},{"state",state},{"time_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{extra,value}};
}
bool RawRevokedClone(const QString& root,const QJsonObject& prototype,const QString& id)
{
    const QString directory=File(root,"dispatcher-attempts/"+id);if(!QDir().mkdir(directory))return false;
    auto intent=prototype;intent.insert("run_id",id);const auto bytes=QJsonDocument(intent).toJson(QJsonDocument::Compact);
    return Write(File(directory,"intent.json"),bytes)&&Write(File(directory,"revoked.json"),QJsonDocument(Marker(intent,bytes,"startup_revoked","reason","ARTIFICIAL metadata budget fixture; no solver launched")).toJson(QJsonDocument::Compact));
}
QJsonObject WireOptions(const SolverRunOptions& options)
{
    // A private wire fixture: readRequest is exercised without invoking solve.
    return {{"application_data_directory",options.applicationDataDirectory},{"requested_profile",options.requestedProfileJson},
        {"gauges",GaugeDefinitions::toJson(options.gauges)},{"repeated_from",options.repeatedFrom},{"parameters",options.parameterSnapshot},
        {"bathymetry_path",options.bathymetryPath},{"raster_import",options.rasterImport.toJson()},{"model_draft",QJsonValue(QJsonValue::Null)},
        {"canonical_config_path",options.canonicalConfigPath},{"library_path",options.libraryPath},{"required_solver_id",options.requiredSolverId},
        {"required_solver_version",options.requiredSolverVersion},{"run_id",options.runId},{"package_directory",options.packageDirectory},
        {"snapshot_interval",QString::number(*options.snapshotIntervalOverride)},{"maximum_memory_bytes",QString::number(options.maximumMemoryBytes)},
        {"maximum_staging_bytes",QString::number(options.maximumStagingBytes)},{"hard_timeout_seconds",QString::number(options.hardTimeoutSeconds)},
        {"cancellation_grace_ms",options.cancellationGraceMilliseconds}};
}
bool SafeOwnedDirectory(const QString& path,const QString& expectedLeaf)
{
    if(path.isEmpty()||!QFileInfo(path).isAbsolute()||QFileInfo(path).fileName()!=expectedLeaf)return false;
    QString current=QDir::cleanPath(path);
    for(int depth=0;depth<1024;++depth){const QFileInfo info(current);if(info.isSymLink()||info.isJunction())return false;const QString parent=info.absolutePath();if(parent==current)return true;current=parent;}
    return false;
}
QListWidgetItem* HistoryItem(QListWidget* history,const QString& key)
{
    if(!history)return nullptr;
    for(int row=0;row<history->count();++row)if(history->item(row)->data(Qt::UserRole+2).toString()==key)return history->item(row);
    return nullptr;
}
QByteArray RegistryFingerprint(const QString& root,const QStringList& ids)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for(const auto& id:ids){
        hash.addData(id.toUtf8());
        for(const auto* name:{"intent.json","host.json","admission.json","revoked.json"}){
            hash.addData(QByteArray(name));hash.addData(Read(File(root,"dispatcher-attempts/"+id+"/"+QString::fromLatin1(name))));
        }
    }
    return hash.result();
}
}

class SolverDispatcherTests final:public QObject
{
    Q_OBJECT
    QElapsedTimer functionTime_;
private slots:
    void initTestCase();
    void cleanupTestCase();
    void init() { functionTime_.start(); }
    void cleanup()
    {
        qInfo().noquote() << "dispatcher-function" << QTest::currentTestFunction()
                          << QTest::currentDataTag() << "elapsed_ms=" << functionTime_.elapsed();
    }
    void parentCrashCannotReleaseALiveSolverHost_data();
    void parentCrashCannotReleaseALiveSolverHost();
    void parentCrashBeforeHostRequiresExplicitStartupRevocation_data();
    void parentCrashBeforeHostRequiresExplicitStartupRevocation();
    void legacyLookupDenialCannotHideALiveOwnedHost();
    void revokedStartupRejectsLateChildAndPreservesFallback();
    void privateDispatcherFieldsAreStrictlyTyped();
    void contradictoryAndUnknownLineageFailsClosed();
    void registryDirectoryBudgetNeverAdmitsAPartialScan();
    void registryFileAndAggregateByteBudgetsAreEnforced();
    void oneLeaseCannotCreateTwoStartCoordinators();
    void retainedSourceSnapshotRejectsChangedLocatorBeforeHostStartup();
    void failedImmediateCreateDoesNotLeaveOwnershipEvidence();
    void intentPublicationFailureRollsBackOnlyItsNewEmptyDirectory();
    void observedHostReceiptFailureReconcilesBeforeAnotherRun_data();
    void observedHostReceiptFailureReconcilesBeforeAnotherRun();
    void bareManualHistoryInspectsAndRecoversWithoutSolverCode();
    void idleClosePausesSuccessorAcrossTheUnsavedProjectDecision();
    void largeHistoryScanKeepsHeartbeatCancelAndCloseOperable();
};

void SolverDispatcherTests::initTestCase()
{
    for(const auto* path:{NSKTSH_TEST_SOLVER_VALID,NSKTSH_TEST_SOLVER_HOST,NSKTSH_TEST_SOLVER_HANG_SOLVE})QVERIFY2(QFileInfo(QString::fromUtf8(path)).isFile(),path);
    if(property("dispatcher_test_group").isValid()){
        const QJsonObject selection{{"group",property("dispatcher_test_group").toString()},
            {"all_methods",QJsonArray::fromStringList(property("dispatcher_all_tests").toStringList())},
            {"selected_methods",QJsonArray::fromStringList(property("dispatcher_selected_tests").toStringList())},
            {"capacity_case",property("dispatcher_capacity_case").toString()}};
        qInfo().noquote()<<"DISPATCHER_TEST_GROUP"<<QString::fromUtf8(QJsonDocument(selection).toJson(QJsonDocument::Compact));
    }
}
void SolverDispatcherTests::cleanupTestCase()
{
    QElapsedTimer elapsed;
    elapsed.start();
    ProjectMountStore::waitForCleanup(5000);
    QThreadPool::globalInstance()->waitForDone();
    qInfo().noquote() << "dispatcher-cleanup workers elapsed_ms=" << elapsed.restart();
    const auto root=ApplicationStoragePaths::standard().durableRoot;const auto cache=QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if(SafeOwnedDirectory(cache,QStringLiteral("cache"))&&QFileInfo(QFileInfo(cache).absolutePath()).fileName()==QCoreApplication::applicationName())QDir(cache).removeRecursively();
    if(SafeOwnedDirectory(root,QCoreApplication::applicationName()))QDir(root).removeRecursively();
    qInfo().noquote() << "dispatcher-cleanup test-data elapsed_ms=" << elapsed.elapsed();
}
void SolverDispatcherTests::parentCrashCannotReleaseALiveSolverHost_data()
{
    QTest::addColumn<bool>("queued");QTest::newRow("queued")<<true;QTest::newRow("run-now")<<false;
}
void SolverDispatcherTests::parentCrashCannotReleaseALiveSolverHost()
{
    QFETCH(bool,queued);DispatcherTestRoot root;QVERIFY(root.isValid());QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;
    const QString id=queued?QStringLiteral("crash-queue"):QStringLiteral("crash-now");const QString attemptDirectory=root.filePath("dispatcher-attempts/"+id);
    if (queued) {
        QElapsedTimer prepareTime;
        prepareTime.start();
        SolverQueuedRunRecord prepared;
        QVERIFY2(SolverRunQueue::prepare(HangingOptions(root.path(), id), prepared, &error), qPrintable(error));
        qInfo().noquote() << "dispatcher-crash queue-prepared elapsed_ms=" << prepareTime.elapsed();
    }
    QProcess parent;Hidden(parent);SuspendedSolverHostFixture suspension;OwnedRunCleanup cleanup(parent,suspension,attemptDirectory);
    QElapsedTimer startupTime;
    startupTime.start();
    parent.start(QCoreApplication::applicationFilePath(),{"--dispatcher-run-child",root.path(),id,queued?"prepared-queue":"immediate"});QVERIFY(parent.waitForStarted(3000));
    const QString journal = root.filePath("solver-jobs/" + id);
    QTRY_VERIFY2_WITH_TIMEOUT(FixtureJournalPhase(journal) == QStringLiteral("running") ||
                                 parent.state() == QProcess::NotRunning,
        qPrintable(QStringLiteral("Child did not reach running: %1").arg(FixtureJournalPhase(journal))), 15000);
    const auto running = SolverRunStore::readSummary(journal);
    qInfo().noquote() << "dispatcher-crash host-start elapsed_ms=" << startupTime.elapsed()
                      << "phase=" << running.phase << "diagnostic=" << running.error;
    QCOMPARE(running.phase, QStringLiteral("running"));
    QVERIFY2(running.valid, qPrintable(running.error));
    QVERIFY(running.owner);cleanup.setHost(*running.owner);
    const auto attempt=SolverDispatcherIndex::readSummary(attemptDirectory);QVERIFY2(attempt.valid,qPrintable(attempt.error));QVERIFY(attempt.host&&attempt.dispatcher);QVERIFY(!attempt.admission.isEmpty());QVERIFY(SameOwner(*attempt.host,*running.owner));
    QVERIFY2(suspension.suspend(*running.owner,QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST),&error),qPrintable(error));QVERIFY(suspension.count()>=2);
    parent.kill();QVERIFY(parent.waitForFinished(3000));QVERIFY(RunnerProcessControl::isAlive(*running.owner));
    QVERIFY(!SolverDispatcher::acquire(root.path(),&error));QVERIFY2(!error.isEmpty(),"Live-host refusal must explain why dispatch is blocked.");
    auto nextOptions=Options(root.path(),"blocked-now");QVERIFY(!SolverDispatcher::claimImmediate(nextOptions,&error));QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));
    QVERIFY(!SolverDispatcher::recoverAbandoned(attemptDirectory,&error));QVERIFY(RunnerProcessControl::isAlive(*running.owner));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/blocked-now")));QVERIFY(!QFileInfo::exists(root.filePath("runs/blocked-now")));
    suspension.resume();QVERIFY(RunnerProcessControl::waitForFinished(*running.owner,5000));QVERIFY(!RunnerProcessControl::isAlive(*running.owner));
    QVERIFY2(SolverRunStore::recoverAbandoned(journal,&error),qPrintable(error));
    if(queued)QVERIFY2(SolverRunQueue::recoverAbandoned(root.filePath("solver-queue/"+id),&error),qPrintable(error));
    else QVERIFY2(SolverDispatcher::recoverAbandoned(attemptDirectory,&error),qPrintable(error));
    QVERIFY2(RunSuccessor(root.path(),"after-crash",!queued,&error),qPrintable(error));
}
void SolverDispatcherTests::parentCrashBeforeHostRequiresExplicitStartupRevocation_data()
{
    QTest::addColumn<bool>("queued");QTest::newRow("queued")<<true;QTest::newRow("run-now")<<false;
}
void SolverDispatcherTests::parentCrashBeforeHostRequiresExplicitStartupRevocation()
{
    QFETCH(bool,queued);DispatcherTestRoot root;QVERIFY(root.isValid());QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;
    const QString id=queued?QStringLiteral("unstarted-queue"):QStringLiteral("unstarted-now");const QString directory=root.filePath("dispatcher-attempts/"+id);
    QProcess parent;Hidden(parent);SuspendedSolverHostFixture suspension;OwnedRunCleanup cleanup(parent,suspension,directory);
    parent.start(QCoreApplication::applicationFilePath(),{"--dispatcher-claim-child",root.path(),id,queued?"queue":"immediate"});QVERIFY(parent.waitForStarted(3000));
    QTRY_VERIFY_WITH_TIMEOUT(SolverDispatcherIndex::readSummary(directory).valid,15000);parent.kill();QVERIFY(parent.waitForFinished(3000));
    const auto abandoned=SolverDispatcherIndex::readSummary(directory);QVERIFY2(abandoned.valid,qPrintable(abandoned.error));QVERIFY(abandoned.needsRecovery);QVERIFY(!abandoned.host);QVERIFY(abandoned.admission.isEmpty());QVERIFY(abandoned.revocation.isEmpty());
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/"+id)));QVERIFY(!SolverDispatcher::acquire(root.path(),&error));QVERIFY(!error.isEmpty());
    if(queued)QVERIFY2(SolverRunQueue::recoverAbandoned(root.filePath("solver-queue/"+id),&error),qPrintable(error));
    else QVERIFY2(SolverDispatcher::recoverAbandoned(directory,&error),qPrintable(error));
    const auto revoked=SolverDispatcherIndex::readSummary(directory);QVERIFY2(revoked.valid,qPrintable(revoked.error));QVERIFY(!revoked.revocation.isEmpty());QVERIFY(!revoked.needsRecovery);
    QVERIFY(!QFileInfo::exists(root.filePath("runs/"+id)));QVERIFY2(RunSuccessor(root.path(),"after-unstarted",!queued,&error),qPrintable(error));
}
void SolverDispatcherTests::legacyLookupDenialCannotHideALiveOwnedHost()
{
    DispatcherTestRoot root;QVERIFY(root.isValid());QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;
    const QString id=QStringLiteral("acl-legacy-gap");const QString original=root.filePath("dispatcher-attempts/"+id);const QString parked=root.filePath("parked-"+id);
    QProcess parent;Hidden(parent);SuspendedSolverHostFixture suspension;OwnedRunCleanup cleanup(parent,suspension,original);
    parent.start(QCoreApplication::applicationFilePath(),{"--dispatcher-run-child",root.path(),id,"queue"});QVERIFY(parent.waitForStarted(3000));
    const QString journal=root.filePath("solver-jobs/"+id);QTRY_COMPARE_WITH_TIMEOUT(SolverRunStore::readSummary(journal).phase,QString("running"),15000);
    const auto running=SolverRunStore::readSummary(journal);QVERIFY(running.owner);cleanup.setHost(*running.owner);
    const auto attempt=SolverDispatcherIndex::readSummary(original);QVERIFY2(attempt.valid,qPrintable(attempt.error));QVERIFY(attempt.host&&!attempt.admission.isEmpty());QVERIFY(SameOwner(*attempt.host,*running.owner));
    QVERIFY2(suspension.suspend(*running.owner,QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST),&error),qPrintable(error));parent.kill();QVERIFY(parent.waitForFinished(3000));QVERIFY(RunnerProcessControl::isAlive(*running.owner));
    LegacyDispatchLookupDenial acl;bool moved=false;
    const auto restore=qScopeGuard([&]{
        QString cleanupError;if(!acl.restore(&cleanupError))QTest::qFail(qPrintable(cleanupError),__FILE__,__LINE__);
        if(moved&&!QDir().rename(parked,original))QTest::qFail("Cannot restore the exact parked dispatcher fixture directory.",__FILE__,__LINE__);
    });
    const QString resolvedRoot=QFileInfo(root.path()).canonicalFilePath();const QString resolvedOriginal=QFileInfo(original).canonicalFilePath();const QString absoluteParked=QFileInfo(parked).absoluteFilePath();
    QVERIFY(!resolvedRoot.isEmpty());QVERIFY(resolvedOriginal.startsWith(resolvedRoot+QLatin1Char('/'),Qt::CaseInsensitive));QVERIFY(absoluteParked.startsWith(resolvedRoot+QLatin1Char('/'),Qt::CaseInsensitive));
    QVERIFY(SafeOwnedDirectory(original,id));QVERIFY(SafeOwnedDirectory(parked,QStringLiteral("parked-")+id));QVERIFY(!QFileInfo::exists(parked));
    QVERIFY(QDir().rename(original,parked));moved=true;const auto noRegistry=SolverDispatcherIndex::scan(root.path());QVERIFY2(noRegistry.complete,qPrintable(noRegistry.error));QVERIFY(noRegistry.records.isEmpty());
    const QString dispatch=root.filePath("solver-queue/"+id+"/dispatch.json");QVERIFY(QFileInfo::exists(dispatch));QVERIFY2(acl.apply(root.path(),id,&error),qPrintable(error));
    QVERIFY2(!QFileInfo::exists(dispatch),"ACL baseline did not make QFileInfo dispatch presence unknown/false; do not weaken this negative control.");
    QVERIFY(!SolverDispatcher::acquire(root.path(),&error));QVERIFY2(error.contains("Ownership metadata presence is unknown"),qPrintable(error));QVERIFY(!SolverRunQueue::acquireDispatcher(root.path(),&error));
    auto blocked=Options(root.path(),"acl-blocked-now");QVERIFY(!SolverDispatcher::claimImmediate(blocked,&error));QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY(RunnerProcessControl::isAlive(*running.owner));
    QVERIFY(!QFileInfo::exists(root.filePath("dispatcher-attempts/acl-blocked-now")));QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/acl-blocked-now")));QVERIFY(!QFileInfo::exists(root.filePath("runs/acl-blocked-now")));
    QVERIFY2(acl.restore(&error),qPrintable(error));QVERIFY(QFileInfo::exists(dispatch));QVERIFY(QDir().rename(parked,original));moved=false;
    QVERIFY(!SolverDispatcher::acquire(root.path(),&error));QVERIFY(RunnerProcessControl::isAlive(*running.owner));
    suspension.resume();QVERIFY(RunnerProcessControl::waitForFinished(*running.owner,5000));QVERIFY(!RunnerProcessControl::isAlive(*running.owner));
    QVERIFY2(SolverRunStore::recoverAbandoned(journal,&error),qPrintable(error));QVERIFY2(SolverRunQueue::recoverAbandoned(root.filePath("solver-queue/"+id),&error),qPrintable(error));
    QVERIFY2(RunSuccessor(root.path(),"after-acl-restoration",false,&error),qPrintable(error));
}
void SolverDispatcherTests::revokedStartupRejectsLateChildAndPreservesFallback()
{
    DispatcherTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;auto options=Options(root.path(),"late-child");
    auto attempt=SolverDispatcher::claimImmediate(options,&error);QVERIFY2(attempt,qPrintable(error));const auto original=attempt->record();
    QVERIFY2(attempt->revokeBeforeStart(&error),qPrintable(error));const auto revocation=Read(File(original.directory,"revoked.json"));QVERIFY(!revocation.isEmpty());
    SolverRunJob late(options);QSignalSpy logs(&late,&SolverRunJob::runLog);late.start();QTRY_VERIFY_WITH_TIMEOUT(late.isFinished(),10000);late.wait();QVERIFY(!late.succeeded());
    const auto fallback=SolverRunStore::readSummary(root.filePath("solver-jobs/late-child"));QVERIFY2(fallback.valid,qPrintable(fallback.error));QVERIFY(fallback.owner&&original.dispatcher);QVERIFY(SameOwner(*fallback.owner,*original.dispatcher));
    QVERIFY((fallback.status=="failed"&&fallback.code=="host_start_failed")||(fallback.status=="cancelled"&&fallback.code=="cancelled")||(fallback.status=="timeout"&&fallback.code=="hard_timeout"));
    QVERIFY(!fallback.preparedAvailable);QVERIFY(fallback.state.value("prepared_manifest_sha256").toString().isEmpty());QVERIFY(fallback.state.value("binding_sha256").toString().isEmpty());
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/late-child/prepared-input")));QVERIFY(!QFileInfo::exists(root.filePath("runs/late-child")));QVERIFY(!QFileInfo::exists(File(original.directory,"admission.json")));
    QCOMPARE(Read(File(original.directory,"revoked.json")),revocation);for(const auto& row:logs)QVERIFY(!row[0].toString().contains("Starting solver"));
    const auto outcome=Read(root.filePath("solver-jobs/late-child/outcome.json"));attempt.reset();QThreadPool::globalInstance()->waitForDone();QCOMPARE(Read(root.filePath("solver-jobs/late-child/outcome.json")),outcome);
    QVERIFY2(RunSuccessor(root.path(),"after-revoke",true,&error),qPrintable(error));
}
void SolverDispatcherTests::privateDispatcherFieldsAreStrictlyTyped()
{
    DispatcherTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;auto options=Options(root.path(),"wire");
    const auto parent=RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),QCoreApplication::applicationFilePath(),&error);QVERIFY2(parent,qPrintable(error));
    const QString token(64,'a');const QString wireDirectory=root.filePath("nsktsh-solver-host-wire");QVERIFY(QDir().mkdir(wireDirectory));const QString path=File(wireDirectory,"request.json");
    const QJsonObject owner{{"process_id",QString::number(parent->processId)},{"start_token",QString::number(parent->processStartToken)},{"executable",parent->executablePath}};
    QJsonObject request{{"format","nsktsh-solver-host-request"},{"schema_version",1},{"token",token},{"parent",owner},{"operation","run"},{"options",WireOptions(options)},{"library_path",QString()}};
    QVERIFY(Write(path,QJsonDocument(request).toJson(QJsonDocument::Compact)));SolverHostRequest accepted;QVERIFY2(SolverHostProtocol::readRequest(path,token,accepted,&error),qPrintable(error));
    QCOMPARE(accepted.options.runId,QString("wire"));QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QVERIFY(!QFileInfo::exists(root.filePath("runs")));
    const QJsonObject valid{{"directory",root.filePath("dispatcher-attempts/wire")},{"intent_sha256",QString(64,'a')}};
    for(int mutation=0;mutation<6;++mutation){
        auto wire=WireOptions(options);QJsonObject dispatch=valid;
        if(mutation==0)wire.insert("dispatcher",true);
        else{
            if(mutation==1)dispatch.insert("intent_sha256",true);
            if(mutation==2)dispatch.insert("directory",42);
            if(mutation==3)dispatch.insert("intent_sha256",QString(64,'A'));
            if(mutation==4)dispatch.insert("directory",root.filePath("outside/wire"));
            if(mutation==5)dispatch.insert("unknown",QStringLiteral("must reject"));
            wire.insert("dispatcher",dispatch);
        }
        request.insert("options",wire);QVERIFY(Write(path,QJsonDocument(request).toJson(QJsonDocument::Compact)));SolverHostRequest rejected;error.clear();
        QVERIFY(!SolverHostProtocol::readRequest(path,token,rejected,&error));QVERIFY2(error.contains("dispatcher",Qt::CaseInsensitive),qPrintable(error));
        QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QVERIFY(!QFileInfo::exists(root.filePath("runs")));
    }
    auto manual=Options(root.path(),"manual-workspace-changed");auto attempt=SolverDispatcher::claimImmediate(manual,&error);QVERIFY2(attempt,qPrintable(error));
    const auto original=attempt->record();QVERIFY(original.dispatcher);const auto intent=Read(File(original.directory,"intent.json"));QVERIFY(!intent.isEmpty());
    manual.parameterSnapshot.insert("timesteps",8);QVERIFY2(SolverRunJob::retainSourcesForDispatch(manual,&error),qPrintable(error));
    QVERIFY(!SolverDispatcher::verifyAdmission(manual,*original.dispatcher,&error));QCOMPARE(error,QString("Manual solver options differ from the immutable run-start workspace intent."));
    QVERIFY(!QFileInfo::exists(File(original.directory,"admission.json")));QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/manual-workspace-changed")));
    SolverRunJob changed(manual);QSignalSpy progress(&changed,&SolverRunJob::runProgress);QSignalSpy logs(&changed,&SolverRunJob::runLog);
    const auto cleanup=qScopeGuard([&]{if(!changed.isFinished()){changed.cancel();changed.wait(10000);}QString ignored;attempt->finish(&ignored);});
    changed.start();QTRY_VERIFY_WITH_TIMEOUT(changed.isFinished(),10000);changed.wait();QVERIFY(!changed.succeeded());QVERIFY(!changed.errorString().isEmpty());QVERIFY(progress.isEmpty());QVERIFY(logs.isEmpty());
    const auto rejected=SolverDispatcherIndex::readSummary(original.directory);QVERIFY2(rejected.valid,qPrintable(rejected.error));QVERIFY(rejected.host);QVERIFY(!rejected.hostReceipt.isEmpty());QVERIFY(rejected.admission.isEmpty());
    QVERIFY(RunnerProcessControl::waitForFinished(*rejected.host,5000));QVERIFY(!RunnerProcessControl::isAlive(*rejected.host));QCOMPARE(Read(File(original.directory,"intent.json")),intent);
    const QString journal=root.filePath("solver-jobs/manual-workspace-changed");const auto fallback=SolverRunStore::readSummary(journal);QVERIFY2(fallback.valid,qPrintable(fallback.error));
    QCOMPARE(fallback.status,QString("failed"));QCOMPARE(fallback.code,QString("host_start_failed"));QVERIFY(fallback.owner);QVERIFY(SameOwner(*fallback.owner,*original.dispatcher));QCOMPARE(fallback.outcome.value("native_status"),QJsonValue(-1));
    QVERIFY(!fallback.preparedAvailable);QVERIFY(fallback.state.value("inputs_sha256").toString().isEmpty());QVERIFY(!QFileInfo::exists(File(journal,"inputs.tsunamiproj")));
    QVERIFY(!QFileInfo::exists(File(journal,"prepared-input")));QVERIFY(!QFileInfo::exists(File(journal,"execution-binding.json")));QVERIFY(!QFileInfo::exists(root.filePath("runs/manual-workspace-changed")));
    const auto outcome=Read(File(journal,"outcome.json"));QVERIFY2(attempt->finish(&error),qPrintable(error));QCOMPARE(Read(File(journal,"outcome.json")),outcome);
    QVERIFY2(RunSuccessor(root.path(),"after-manual-workspace-rejection",true,&error),qPrintable(error));
}
void SolverDispatcherTests::contradictoryAndUnknownLineageFailsClosed()
{
    DispatcherTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;auto options=Options(root.path(),"lineage");
    auto attempt=SolverDispatcher::claimImmediate(options,&error);QVERIFY2(attempt,qPrintable(error));QVERIFY2(attempt->revokeBeforeStart(&error),qPrintable(error));
    const auto prototype=attempt->record().intent;attempt.reset();QThreadPool::globalInstance()->waitForDone();
    const QString directory=root.filePath("dispatcher-attempts/raw-host");QVERIFY(QDir().mkdir(directory));auto intent=prototype;intent.insert("run_id","raw-host");intent.insert("host_executable",QCoreApplication::applicationFilePath());
    const auto bytes=QJsonDocument(intent).toJson(QJsonDocument::Compact);QVERIFY(Write(File(directory,"intent.json"),bytes));
    const auto self=RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),QCoreApplication::applicationFilePath(),&error);QVERIFY2(self,qPrintable(error));
    const auto host=Marker(intent,bytes,"host_started","host",Owner(*self));const auto admission=Marker(intent,bytes,"host_admitted","host",Owner(*self));
    QVERIFY(Write(File(directory,"host.json"),QJsonDocument(host).toJson(QJsonDocument::Compact)));QVERIFY(Write(File(directory,"admission.json"),QJsonDocument(admission).toJson(QJsonDocument::Compact)));
    QVERIFY(SolverDispatcherIndex::readSummary(directory).valid);
    QLockFile activeDecision(File(directory,".decision.lock"));activeDecision.setStaleLockTime(0);QVERIFY(activeDecision.tryLock(0));
    QVERIFY(!SolverDispatcher::acquire(root.path(),&error));QVERIFY2(error.contains("Another worker owns this run-start record"),qPrintable(error));activeDecision.unlock();
    QVERIFY(!SolverDispatcher::acquire(root.path(),&error));QVERIFY2(error.contains("authenticated solver host"),qPrintable(error));
    const auto revocation=Marker(intent,bytes,"startup_revoked","reason","ARTIFICIAL contradictory history");QVERIFY(Write(File(directory,"revoked.json"),QJsonDocument(revocation).toJson(QJsonDocument::Compact)));
    const auto contradictory=SolverDispatcherIndex::readSummary(directory);QVERIFY(!contradictory.valid);QVERIFY(contradictory.error.contains("contradict"));QVERIFY(!SolverDispatcherIndex::scan(root.path()).complete);QVERIFY(!SolverDispatcher::acquire(root.path(),&error));
    QVERIFY(QFile::remove(File(directory,"revoked.json")));auto unknown=admission;unknown.insert("schema_version",2);QVERIFY(Write(File(directory,"admission.json"),QJsonDocument(unknown).toJson(QJsonDocument::Compact)));
    const auto newer=SolverDispatcherIndex::readSummary(directory);QVERIFY(!newer.valid);QVERIFY(newer.unsupportedVersion);QVERIFY(!SolverDispatcher::acquire(root.path(),&error));
    QCOMPARE(Read(File(directory,"intent.json")),bytes);QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QVERIFY(!QFileInfo::exists(root.filePath("runs")));
}
void SolverDispatcherTests::registryDirectoryBudgetNeverAdmitsAPartialScan()
{
    DispatcherTestRoot root;root.reportCleanupTiming();QElapsedTimer elapsed;elapsed.start();
    const auto stage=[&](const char* name){qInfo().noquote()<<"dispatcher-stage"<<name<<"elapsed_ms="<<elapsed.elapsed()<<"utc="<<QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)<<"root="<<root.path();};
    stage("registry4096.body.start");QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;auto options=Options(root.path(),"budget-template");
    stage("registry4096.prototype.start");
    auto attempt=SolverDispatcher::claimImmediate(options,&error);QVERIFY2(attempt,qPrintable(error));const auto prototype=attempt->record().intent;QVERIFY(attempt->revokeBeforeStart(&error));attempt.reset();QThreadPool::globalInstance()->waitForDone();
    stage("registry4096.prototype.finished");stage("registry4096.create.start");
    for(qsizetype index=1;index<SolverDispatcherIndex::MaximumEntries;++index)QVERIFY(RawRevokedClone(root.path(),prototype,QStringLiteral("budget-%1").arg(index,4,10,QLatin1Char('0'))));
    stage("registry4096.create.finished");stage("registry4096.positive-scan.start");
    const auto control=SolverDispatcherIndex::scan(root.path());QVERIFY2(control.complete,qPrintable(control.error));QCOMPARE(control.records.size(),SolverDispatcherIndex::MaximumEntries);
    stage("registry4096.positive-scan.finished");stage("registry4096.fingerprint-before.start");
    QStringList controlIds;for(const auto& record:control.records)controlIds.append(record.runId);const auto beforeAcquire=RegistryFingerprint(root.path(),controlIds);
    stage("registry4096.fingerprint-before.finished");stage("registry4096.positive-acquire.start");
    {auto held=SolverDispatcher::acquire(root.path(),&error);QVERIFY2(held,qPrintable(error));}QThreadPool::globalInstance()->waitForDone();
    stage("registry4096.positive-acquire.finished");stage("registry4096.fingerprint-after.start");QCOMPARE(RegistryFingerprint(root.path(),controlIds),beforeAcquire);
    stage("registry4096.fingerprint-after.finished");stage("registry4096.native-lock-residue-check.start");
    for(const auto& record:control.records)QVERIFY2(!QFileInfo::exists(File(record.directory,".decision.lock")),qPrintable(record.directory));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-queue/.dispatcher.lock")));
    stage("registry4096.native-lock-residue-check.finished");stage("registry4096.queue-prepare.start");
    SolverQueuedRunRecord atCapacity;QVERIFY2(SolverRunQueue::prepare(Options(root.path(),"queued-at-capacity"),atCapacity,&error),qPrintable(error));
    stage("registry4096.queue-prepare.finished");stage("registry4096.capacity-claim.start");
    QVERIFY(!SolverRunQueue::claimNext(root.path(),&error));QVERIFY2(error.contains("4096"),qPrintable(error));QThreadPool::globalInstance()->waitForDone();
    stage("registry4096.capacity-claim.finished");
    const auto failed=SolverRunQueue::readSummary(atCapacity.directory);QVERIFY2(failed.valid,qPrintable(failed.error));QCOMPARE(failed.state,QString("failed"));
    QVERIFY(QFileInfo::exists(File(atCapacity.directory,"startup-revoked.json")));QVERIFY(!QFileInfo::exists(root.filePath("dispatcher-attempts/queued-at-capacity")));QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/queued-at-capacity")));
    stage("registry4096.over-limit-scan.start");
    QVERIFY(RawRevokedClone(root.path(),prototype,"over-directory-budget"));const auto over=SolverDispatcherIndex::scan(root.path());QVERIFY(!over.complete);QVERIFY(over.error.contains("4096"));
    stage("registry4096.over-limit-scan.finished");stage("registry4096.over-limit-acquire.start");
    QVERIFY(!SolverDispatcher::acquire(root.path(),&error));QVERIFY(error.contains("4096"));QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QVERIFY(!QFileInfo::exists(root.filePath("runs")));
    stage("registry4096.over-limit-acquire.finished");stage("registry4096.exact-two-entry-removal.start");
    for(const auto* id:{"over-directory-budget","budget-0001"}){
        const QString owned=root.filePath(QStringLiteral("dispatcher-attempts/")+QString::fromLatin1(id));
        QVERIFY(SafeOwnedDirectory(owned,QString::fromLatin1(id)));QVERIFY(QFile::remove(File(owned,"intent.json")));QVERIFY(QFile::remove(File(owned,"revoked.json")));QVERIFY(QDir().rmdir(owned));
    }
    stage("registry4096.exact-two-entry-removal.finished");stage("registry4096.real-successor.start");
    QVERIFY2(RunSuccessor(root.path(),"after-capacity-failure",false,&error),qPrintable(error));
    stage("registry4096.real-successor.finished");stage("registry4096.body.finished");
}
void SolverDispatcherTests::registryFileAndAggregateByteBudgetsAreEnforced()
{
    qInfo().noquote()<<"dispatcher-stage registry-byte-budget.body.start utc="<<QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    DispatcherTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;auto options=Options(root.path(),"byte-budget");
    auto attempt=SolverDispatcher::claimImmediate(options,&error);QVERIFY2(attempt,qPrintable(error));const QString directory=attempt->record().directory;QVERIFY(attempt->revokeBeforeStart(&error));attempt.reset();QThreadPool::globalInstance()->waitForDone();
    const QByteArray oneMiB(static_cast<qsizetype>(SolverDispatcherIndex::MaximumMetadataBytes),'x');const QString first=File(directory,"padding-00.tmp");QVERIFY(Write(first,oneMiB));
    QVERIFY(SolverDispatcherIndex::scan(root.path()).complete);QFile oversized(first);QVERIFY(oversized.open(QIODevice::Append));QCOMPARE(oversized.write("x"),qint64(1));oversized.close();
    const auto perFile=SolverDispatcherIndex::scan(root.path());QVERIFY(!perFile.complete);QVERIFY(perFile.error.contains("1 MiB"));QVERIFY(!SolverDispatcher::acquire(root.path(),&error));
    QVERIFY(Write(first,oneMiB));for(int index=1;index<63;++index)QVERIFY(Write(File(directory,QStringLiteral("padding-%1.tmp").arg(index,2,10,QLatin1Char('0'))),oneMiB));
    const auto below=SolverDispatcherIndex::scan(root.path());QVERIFY2(below.complete,qPrintable(below.error));
    {auto held=SolverDispatcher::acquire(root.path(),&error);QVERIFY2(held,qPrintable(error));}QThreadPool::globalInstance()->waitForDone();
    QVERIFY(Write(File(directory,"padding-63.tmp"),oneMiB));const auto aggregate=SolverDispatcherIndex::scan(root.path());QVERIFY(!aggregate.complete);QVERIFY(aggregate.error.contains("64 MiB"));QVERIFY(!SolverDispatcher::acquire(root.path(),&error));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QVERIFY(!QFileInfo::exists(root.filePath("runs")));
}
void SolverDispatcherTests::oneLeaseCannotCreateTwoStartCoordinators()
{
    DispatcherTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;auto lease=SolverDispatcher::acquire(root.path(),&error);QVERIFY2(lease,qPrintable(error));
    auto first=SolverDispatcher::create(lease,Options(root.path(),"first"),{}, {},&error);QVERIFY2(first,qPrintable(error));
    QVERIFY(!SolverDispatcher::create(lease,Options(root.path(),"second"),{}, {},&error));QVERIFY(error.contains("consumed"));QVERIFY(!QFileInfo::exists(root.filePath("dispatcher-attempts/second")));
    QVERIFY(first->revokeBeforeStart(&error));QVERIFY(!SolverDispatcher::create(lease,Options(root.path(),"released"),{}, {},&error));QVERIFY(!QFileInfo::exists(root.filePath("dispatcher-attempts/released")));
    const auto original=first->record();QVERIFY(original.dispatcher);const auto intent=Read(File(original.directory,"intent.json"));const auto revoked=Read(File(original.directory,"revoked.json"));QVERIFY(!intent.isEmpty()&&!revoked.isEmpty());
    QLockFile sealedDecision(File(original.directory,".decision.lock"));sealedDecision.setStaleLockTime(0);QVERIFY(sealedDecision.tryLock(0));
    {auto permitted=SolverDispatcher::acquire(root.path(),&error);QVERIFY2(permitted,qPrintable(error));}QThreadPool::globalInstance()->waitForDone();
    QCOMPARE(Read(File(original.directory,"intent.json")),intent);QCOMPARE(Read(File(original.directory,"revoked.json")),revoked);QVERIFY(sealedDecision.isLocked());sealedDecision.unlock();
    auto artificialHost=*original.dispatcher;artificialHost.executablePath=original.intent.value("host_executable").toString();
    for(int mutation=0;mutation<4;++mutation){
        auto receipt=QJsonDocument::fromJson(revoked).object();QString added;
        if(mutation==0)receipt.insert("intent_sha256",QString(64,'0'));
        if(mutation==1)receipt.insert("schema_version",2);
        if(mutation<2)QVERIFY(Write(File(original.directory,"revoked.json"),QJsonDocument(receipt).toJson(QJsonDocument::Compact)));
        else{
            added=mutation==2?QStringLiteral("host.json"):QStringLiteral("admission.json");
            const auto contradiction=Marker(original.intent,intent,mutation==2?QStringLiteral("host_started"):QStringLiteral("host_admitted"),"host",Owner(artificialHost));
            QVERIFY(Write(File(original.directory,added),QJsonDocument(contradiction).toJson(QJsonDocument::Compact)));
        }
        QVERIFY(!SolverDispatcher::acquire(root.path(),&error));QVERIFY2(!error.isEmpty(),qPrintable(error));QVERIFY(!SolverDispatcherIndex::readSummary(original.directory).valid);
        QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QVERIFY(!QFileInfo::exists(root.filePath("runs")));
        if(!added.isEmpty())QVERIFY(QFile::remove(File(original.directory,added)));QVERIFY(Write(File(original.directory,"revoked.json"),revoked));
        QCOMPARE(Read(File(original.directory,"intent.json")),intent);QCOMPARE(Read(File(original.directory,"revoked.json")),revoked);QVERIFY(SolverDispatcherIndex::readSummary(original.directory).valid);
        {auto restored=SolverDispatcher::acquire(root.path(),&error);QVERIFY2(restored,qPrintable(error));}QThreadPool::globalInstance()->waitForDone();
    }
    QVERIFY(!QFileInfo::exists(File(original.directory,".decision.lock")));
}
void SolverDispatcherTests::retainedSourceSnapshotRejectsChangedLocatorBeforeHostStartup()
{
    DispatcherTestRoot root;QVERIFY(root.isValid());QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;
    auto original=Options(root.path(),"original-source");auto attempt=SolverDispatcher::claimImmediate(original,&error);QVERIFY2(attempt,qPrintable(error));
    const auto token=original.retainedSources;QVERIFY(token);QVERIFY2(SolverRunJob::retainSourcesForDispatch(original,&error),qPrintable(error));QVERIFY(original.retainedSources==token);
    const auto record=attempt->record();const auto intent=Read(File(record.directory,"intent.json"));QVERIFY(!intent.isEmpty());
    const QString replacement=root.filePath("second-valid-terrain.asc");QByteArray changedTerrain=Terrain;changedTerrain.replace("-16 -32 -64","-12 -24 -48");QVERIFY(Write(replacement,changedTerrain));
    auto changed=original;changed.bathymetryPath=replacement;changed.runId="changed-source";changed.packageDirectory=root.filePath("runs/changed-source");
    changed.dispatcherAttemptDirectory.clear();changed.dispatcherIntentSha256.clear();changed.onHostStarted={};
    QVERIFY(!SolverRunJob::retainSourcesForDispatch(changed,&error));QCOMPARE(error,QString("Retained source snapshot belongs to another locator set."));QVERIFY(changed.retainedSources==token);
    std::atomic_int hostStarts{0};changed.onHostStarted=[&](const RunnerProcessIdentity&,QString*){hostStarts.fetch_add(1,std::memory_order_relaxed);return true;};
    SolverRunJob rejected(changed);QSignalSpy logs(&rejected,&SolverRunJob::runLog);rejected.start();QTRY_VERIFY_WITH_TIMEOUT(rejected.isFinished(),10000);rejected.wait();
    const QString expected="Retained solver sources do not match the exact immutable locator set.";
    QVERIFY(!rejected.succeeded());QVERIFY(!rejected.cancelled());QCOMPARE(rejected.errorString(),expected);QCOMPARE(hostStarts.load(std::memory_order_relaxed),0);QVERIFY(logs.isEmpty());
    const QString journal=root.filePath("solver-jobs/changed-source");const auto fallback=SolverRunStore::readSummary(journal);QVERIFY2(fallback.valid,qPrintable(fallback.error));
    QCOMPARE(fallback.status,QString("failed"));QCOMPARE(fallback.code,QString("host_start_failed"));QCOMPARE(fallback.error,expected);QVERIFY(fallback.owner&&record.dispatcher);QVERIFY(SameOwner(*fallback.owner,*record.dispatcher));
    QCOMPARE(fallback.outcome.value("native_status"),QJsonValue(-1));QVERIFY(!fallback.preparedAvailable);QVERIFY(fallback.state.value("inputs_sha256").toString().isEmpty());
    QVERIFY(!QFileInfo::exists(File(journal,"inputs.tsunamiproj")));QVERIFY(!QFileInfo::exists(File(journal,"prepared-input")));QVERIFY(!QFileInfo::exists(File(journal,"execution-binding.json")));
    QVERIFY(!QFileInfo::exists(root.filePath("runs/changed-source")));QVERIFY(!QFileInfo::exists(root.filePath("dispatcher-attempts/changed-source")));
    QCOMPARE(Read(File(record.directory,"intent.json")),intent);const auto unstarted=SolverDispatcherIndex::readSummary(record.directory);QVERIFY2(unstarted.valid,qPrintable(unstarted.error));QVERIFY(!unstarted.host);QVERIFY(unstarted.admission.isEmpty());
    QVERIFY2(attempt->revokeBeforeStart(&error),qPrintable(error));QVERIFY(!SolverDispatcherIndex::readSummary(record.directory).revocation.isEmpty());
    QCOMPARE(Read(File(record.directory,"intent.json")),intent);QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs/original-source")));
    auto positive=original;positive.runId="after-source-mismatch";positive.packageDirectory=root.filePath("runs/after-source-mismatch");
    positive.dispatcherAttemptDirectory.clear();positive.dispatcherIntentSha256.clear();positive.onHostStarted={};
    auto successor=SolverDispatcher::claimImmediate(positive,&error);QVERIFY2(successor,qPrintable(error));QVERIFY(positive.retainedSources==token);
    SolverRunJob valid(positive);QVERIFY2(FinishJob(valid,&error),qPrintable(error));QVERIFY2(successor->finish(&error),qPrintable(error));
    ResultDataset result;QVERIFY2(result.loadRunPackage(positive.packageDirectory,positive.runId,&error),qPrintable(error));QCOMPARE(result.timesteps(),QList<int>({0,2,4}));
}
void SolverDispatcherTests::failedImmediateCreateDoesNotLeaveOwnershipEvidence()
{
    DispatcherTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;auto options=Options(root.path(),"missing-host");
    options.hostExecutablePath=root.filePath("missing-host.exe");auto lease=SolverDispatcher::acquire(root.path(),&error);QVERIFY2(lease,qPrintable(error));
    QVERIFY(!SolverDispatcher::create(lease,options,{}, {},&error));QVERIFY(!error.isEmpty());QVERIFY(!QFileInfo::exists(root.filePath("dispatcher-attempts/missing-host")));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QVERIFY(!QFileInfo::exists(root.filePath("runs")));lease.reset();QThreadPool::globalInstance()->waitForDone();
    QVERIFY2(RunSuccessor(root.path(),"after-missing-host",false,&error),qPrintable(error));
}
void SolverDispatcherTests::intentPublicationFailureRollsBackOnlyItsNewEmptyDirectory()
{
    DispatcherTestRoot root;QVERIFY(root.isValid());QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;
    auto lease=SolverDispatcher::acquire(root.path(),&error);QVERIFY2(lease,qPrintable(error));
    const QString registry=root.filePath("dispatcher-attempts");QVERIFY(QDir().mkpath(registry));QVERIFY(SafeOwnedDirectory(registry,"dispatcher-attempts"));
    const QString writable=File(registry,"before-denial.tmp");QVERIFY(Write(writable,"positive file-creation control"));QVERIFY(QFile::remove(writable));
    DispatcherIntentCreationDenial acl;
    const auto restore=qScopeGuard([&]{QString cleanupError;if(!acl.restore(&cleanupError)){root.setAutoRemove(false);QTest::qFail(qPrintable(cleanupError),__FILE__,__LINE__);}});
    QVERIFY2(acl.apply(root.path(),&error),qPrintable(error));
#ifdef Q_OS_WIN
    // Prove the fault's exact boundary on the same inherited DACL before using
    // the factory: directory creation succeeds and file creation is denied.
    const QString probe=File(registry,"acl-mkdir-probe");QVERIFY(QDir().mkdir(probe));
    const QString probeFile=File(probe,"must-be-denied.tmp");const QString nativeProbe=NativeFilePath(probeFile);
    HANDLE deniedFile=CreateFileW(reinterpret_cast<LPCWSTR>(nativeProbe.utf16()),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    const DWORD denialError=GetLastError();const bool fileDenied=deniedFile==INVALID_HANDLE_VALUE;
    if(!fileDenied){CloseHandle(deniedFile);QVERIFY(QFile::remove(probeFile));}
    if(!QDir().rmdir(probe)){root.setAutoRemove(false);QFAIL("Cannot remove the exact empty ACL directory probe; fixture preserved.");}
    QVERIFY2(fileDenied,"ACL baseline did not deny inherited file creation; do not weaken this publication-failure control.");QCOMPARE(denialError,DWORD(ERROR_ACCESS_DENIED));
    const QString nativeRegistry=NativeFilePath(registry);
    HANDLE mutation=FindFirstChangeNotificationW(reinterpret_cast<LPCWSTR>(nativeRegistry.utf16()),FALSE,FILE_NOTIFY_CHANGE_DIR_NAME);
    QVERIFY2(mutation!=INVALID_HANDLE_VALUE,"Cannot arm the native directory mutation witness for the owned registry.");
    const auto closeWitness=qScopeGuard([&]{FindCloseChangeNotification(mutation);});
    auto attempt=SolverDispatcher::create(lease,Options(root.path(),"publish-rollback"),{}, {},&error);
    const bool observedDirectoryMutation=WaitForSingleObject(mutation,3000)==WAIT_OBJECT_0;
    const bool registryEmpty=QDir(registry).entryList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot).isEmpty();
    // An unexpected survivor belongs to the failed evidence, not cleanup. Keep
    // it intact and fail instead of allowing QTemporaryDir to remove it.
    if(!registryEmpty)root.setAutoRemove(false);
    QVERIFY(!attempt);QVERIFY2(error.contains("Cannot publish dispatcher receipt"),qPrintable(error));
    QVERIFY2(observedDirectoryMutation,"The factory never created its new attempt directory; publication rollback was not exercised.");
    QVERIFY2(registryEmpty,"Failed intent publication left ownership evidence; the unexpected fixture was preserved.");
    QVERIFY(!QFileInfo::exists(root.filePath("dispatcher-attempts/publish-rollback/intent.json")));
    QVERIFY(!QFileInfo::exists(root.filePath("solver-jobs")));QVERIFY(!QFileInfo::exists(root.filePath("runs")));
    QVERIFY2(acl.restore(&error),qPrintable(error));lease.reset();QThreadPool::globalInstance()->waitForDone();
    const auto clean=SolverDispatcherIndex::scan(root.path());QVERIFY2(clean.complete,qPrintable(clean.error));QVERIFY(clean.records.isEmpty());
    QVERIFY2(RunSuccessor(root.path(),"after-publication-rollback",false,&error),qPrintable(error));
#else
    QFAIL("The real intent-publication ACL fault control requires Windows.");
#endif
}
void SolverDispatcherTests::observedHostReceiptFailureReconcilesBeforeAnotherRun_data()
{
    QTest::addColumn<bool>("queued");QTest::newRow("manual-finish")<<false;QTest::newRow("queued-last-coordinator-dropped")<<true;
}
void SolverDispatcherTests::observedHostReceiptFailureReconcilesBeforeAnotherRun()
{
    QFETCH(bool,queued);
    DispatcherTestRoot root;QVERIFY(Write(root.filePath("terrain.asc"),Terrain));QString error;auto options=Options(root.path(),"receipt-blocked");
    options.libraryPath=QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE);options.requiredSolverId.clear();options.requiredSolverVersion.clear();
    std::shared_ptr<SolverDispatchAttempt> attempt;std::shared_ptr<SolverQueueDispatch> queue;SolverQueuedRunRecord queuedRecord;
    if(queued){QVERIFY2(SolverRunQueue::prepare(options,queuedRecord,&error),qPrintable(error));queue=SolverRunQueue::claimNext(root.path(),&error);QVERIFY2(queue,qPrintable(error));options=queue->options();}
    else{attempt=SolverDispatcher::claimImmediate(options,&error);QVERIFY2(attempt,qPrintable(error));}
    const auto original=SolverDispatcherIndex::readSummary(options.dispatcherAttemptDirectory);QVERIFY2(original.valid,qPrintable(original.error));
    QLockFile decision(File(original.directory,".decision.lock"));decision.setStaleLockTime(0);QVERIFY(decision.tryLock(0));
    const auto bind=options.onHostStarted;std::optional<RunnerProcessIdentity> observed;std::atomic_bool bindReturned{false};bool bound=false;QString bindingError;
    options.onHostStarted=[&](const RunnerProcessIdentity& host,QString* diagnostic){
        observed=host;bound=bind(host,diagnostic);if(diagnostic)bindingError=*diagnostic;bindReturned.store(true,std::memory_order_release);return bound;
    };
    SolverRunJob job(options);
    const auto cleanup=qScopeGuard([&]{
        decision.unlock();if(!job.isFinished()){job.cancel();job.wait(10000);}QString ignored;if(queue)queue->finish(&ignored);if(attempt)attempt->finish(&ignored);
    });
    job.start();QTRY_VERIFY_WITH_TIMEOUT(bindReturned.load(std::memory_order_acquire),10000);QVERIFY(observed);QVERIFY(!bound);QVERIFY2(bindingError.contains("worker",Qt::CaseInsensitive),qPrintable(bindingError));
    QVERIFY(ProjectStorage::sameFilePath(observed->executablePath,QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST)));QVERIFY(decision.isLocked());
    QVERIFY(!QFileInfo::exists(File(original.directory,"host.json")));QVERIFY(!QFileInfo::exists(File(original.directory,"admission.json")));
    decision.unlock();QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(),10000);job.wait();QVERIFY(!job.succeeded());QVERIFY(RunnerProcessControl::waitForFinished(*observed,5000));QVERIFY(!RunnerProcessControl::isAlive(*observed));
    const QString journal=root.filePath("solver-jobs/receipt-blocked");const auto fallback=SolverRunStore::readSummary(journal);QVERIFY2(fallback.valid,qPrintable(fallback.error));QVERIFY(fallback.owner&&original.dispatcher);QVERIFY(SameOwner(*fallback.owner,*original.dispatcher));
    QVERIFY((fallback.status=="failed"&&fallback.code=="host_start_failed")||(fallback.status=="cancelled"&&fallback.code=="cancelled")||(fallback.status=="timeout"&&fallback.code=="hard_timeout"));
    QVERIFY(!fallback.preparedAvailable);QVERIFY(fallback.state.value("inputs_sha256").toString().isEmpty());QCOMPARE(fallback.outcome.value("native_status"),QJsonValue(-1));
    QVERIFY(!QFileInfo::exists(File(journal,"inputs.tsunamiproj")));QVERIFY(!QFileInfo::exists(File(journal,"prepared-input")));QVERIFY(!QFileInfo::exists(File(journal,"execution-binding.json")));QVERIFY(!QFileInfo::exists(root.filePath("runs/receipt-blocked")));
    const auto outcome=Read(File(journal,"outcome.json"));
    if(queued){
        queue.reset(); // The detached retainer must also run queue abandonment.
        QTRY_COMPARE_WITH_TIMEOUT(SolverRunQueue::readSummary(queuedRecord.directory).state,QString("interrupted"),10000);
        const auto abandoned=SolverRunQueue::readSummary(queuedRecord.directory);QVERIFY2(abandoned.valid,qPrintable(abandoned.error));QVERIFY(!abandoned.needsRecovery);
        const auto startup=QJsonDocument::fromJson(Read(File(queuedRecord.directory,"startup-revoked.json"))).object();
        QCOMPARE(startup.value("state"),QJsonValue("startup_revoked"));QCOMPARE(startup.value("ready_sha256"),QJsonValue(queuedRecord.readySha256));
        QCOMPARE(abandoned.outcome.value("state"),QJsonValue("interrupted"));
        std::shared_ptr<SolverDispatcherLease> released;
        QTRY_VERIFY_WITH_TIMEOUT(released||(released=SolverDispatcher::acquire(root.path(),&error)),10000);released.reset();QThreadPool::globalInstance()->waitForDone();
    }else QVERIFY2(attempt->finish(&error),qPrintable(error));
    const auto reconciled=SolverDispatcherIndex::readSummary(original.directory);QVERIFY2(reconciled.valid,qPrintable(reconciled.error));QVERIFY(!reconciled.revocation.isEmpty());QVERIFY(reconciled.admission.isEmpty());QVERIFY(!reconciled.host);
    QCOMPARE(Read(File(journal,"outcome.json")),outcome);QVERIFY2(RunSuccessor(root.path(),"after-receipt-failure",!queued,&error),qPrintable(error));
}
void SolverDispatcherTests::bareManualHistoryInspectsAndRecoversWithoutSolverCode()
{
    const QString root=ApplicationStoragePaths::standard().durableRoot;QVERIFY(SafeOwnedDirectory(root,QCoreApplication::applicationName()));QVERIFY(QDir().mkpath(root));QVERIFY(Write(File(root,"terrain.asc"),Terrain));QString error;
    const QString id=QStringLiteral("bare-history");const QString directory=File(root,"dispatcher-attempts/"+id);
    QProcess parent;Hidden(parent);SuspendedSolverHostFixture suspension;OwnedRunCleanup cleanup(parent,suspension,directory);
    parent.start(QCoreApplication::applicationFilePath(),{"--dispatcher-claim-child",root,id,"immediate"});QVERIFY(parent.waitForStarted(3000));QTRY_VERIFY_WITH_TIMEOUT(SolverDispatcherIndex::readSummary(directory).valid,10000);
    parent.kill();QVERIFY(parent.waitForFinished(3000));
    const auto entries=RunCatalog::scan(root);const auto found=std::find_if(entries.cbegin(),entries.cend(),[&](const auto& entry){return entry.selectionKey()=="dll:"+id;});
    QVERIFY(found!=entries.cend());QVERIFY(found->dispatcherAttempt);QVERIFY(!found->solverJob);QVERIFY(!found->solverQueue);QCOMPARE(found->state,RunCatalogState::Interrupted);
    SimulationRunnerWidget runner;QSignalSpy inspected(&runner,&SimulationRunnerWidget::solverInspectionFinished);QSignalSpy finished(&runner,&SimulationRunnerWidget::simulationFinished);
    auto* history=runner.findChild<QListWidget*>("runHistoryList");QVERIFY(history);QTRY_VERIFY_WITH_TIMEOUT(HistoryItem(history,"dll:"+id)!=nullptr,10000);auto* selected=HistoryItem(history,"dll:"+id);
    QVERIFY(selected);history->setCurrentItem(selected);auto* inspect=runner.findChild<QPushButton*>("inspectRunButton");auto* recover=runner.findChild<QPushButton*>("recoverRunButton");
    auto* repeat=runner.findChild<QPushButton*>("repeatRunButton");auto* restart=runner.findChild<QPushButton*>("restartRunButton");auto* open=runner.findChild<QPushButton*>("openHistoryResultButton");
    QVERIFY(inspect&&recover&&repeat&&restart&&open);QVERIFY(inspect->isEnabled());QVERIFY(recover->isEnabled());QVERIFY(!repeat->isEnabled());QVERIFY(!restart->isEnabled());QVERIFY(!open->isEnabled());
    QSignalSpy operation(&runner,&SimulationRunnerWidget::historyOperationFinished);inspect->click();QVERIFY(runner.hasActiveRun());QTRY_COMPARE_WITH_TIMEOUT(operation.count(),1,10000);QVERIFY(operation[0][0].toBool());
    auto* diagnostics=runner.findChild<QTextEdit*>("runPreflightDiagnostics");QVERIFY(diagnostics);const auto report=QJsonDocument::fromJson(diagnostics->toPlainText().toUtf8()).object();QCOMPARE(report.value("dispatcher").toObject().value("intent").toObject().value("run_id").toString(),id);
    recover->click();QVERIFY(runner.hasActiveRun());QTRY_COMPARE_WITH_TIMEOUT(operation.count(),2,10000);QVERIFY2(operation[1][0].toBool(),qPrintable(diagnostics->toPlainText()));
    const auto recovered=SolverDispatcherIndex::readSummary(directory);QVERIFY2(recovered.valid,qPrintable(recovered.error));QVERIFY(!recovered.revocation.isEmpty());QVERIFY(!recovered.needsRecovery);
    QTest::qWait(2200);QCOMPARE(inspected.count(),0);QCOMPARE(finished.count(),0);QVERIFY(!QFileInfo::exists(File(root,"solver-jobs/"+id)));QVERIFY(!QFileInfo::exists(File(root,"runs/"+id)));
    QVERIFY2(RunSuccessor(root,"after-history-recovery",false,&error),qPrintable(error));
}
void SolverDispatcherTests::idleClosePausesSuccessorAcrossTheUnsavedProjectDecision()
{
    const QString root=ApplicationStoragePaths::standard().durableRoot;QVERIFY(SafeOwnedDirectory(root,QCoreApplication::applicationName()));QVERIFY(QDir().mkpath(root));QVERIFY(Write(File(root,"terrain.asc"),Terrain));QString error;
    SolverQueuedRunRecord first,pending;QVERIFY2(SolverRunQueue::prepare(Options(root,"ui-idle-close-first"),first,&error),qPrintable(error));
    QVERIFY2(SolverRunQueue::prepare(Options(root,"ui-idle-close-pending"),pending,&error),qPrintable(error));const auto pendingReady=Read(File(pending.directory,"ready.json"));
    SimulationRunnerWidget runner;
    bool cleanupActive=false,gapSeen=false,idleAtGap=false,queueRunningAtGap=false,historyBusyAtGap=false,refreshStartedAtGap=false;
    bool admitted=false,metadataFinishedDuringDecision=false,decisionTimedOut=false,successorStartedDuringDecision=false,decisionCompleted=false;
    int decisionResult=0,historyStartsBeforeDispatch=0;
    QSignalSpy completion(&runner,&SimulationRunnerWidget::simulationFinished);QSignalSpy historyStarted(&runner,&SimulationRunnerWidget::historySnapshotStarted);
    QSignalSpy historyFinished(&runner,&SimulationRunnerWidget::historySnapshotFinished);
    const auto cleanup=qScopeGuard([&]{
        cleanupActive=true;runner.pauseSolverQueue();runner.cancel();QElapsedTimer stopping;stopping.start();while(runner.hasActiveRun()&&stopping.elapsed()<10000)QTest::qWait(10);
        for(const auto& id:{first.runId,pending.runId}){
            const auto record=SolverRunStore::readSummary(File(root,"solver-jobs/"+id));
            if(!record.owner||!ProjectStorage::sameFilePath(record.owner->executablePath,QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST)))continue;
            if(!RunnerProcessControl::waitForFinished(*record.owner,3000)){QTest::qFail("Idle-close fixture host remains alive during cleanup.",__FILE__,__LINE__);QString ignored;RunnerProcessControl::terminate(*record.owner,72U,&ignored);RunnerProcessControl::waitForFinished(*record.owner,3000);}
        }
    });
    connect(&runner,&SimulationRunnerWidget::simulationFinished,&runner,[&](bool success,const QString&,const QString& id,RunEngine){
        if(cleanupActive||id!=first.runId)return;
        gapSeen=success;idleAtGap=!runner.hasActiveRun();queueRunningAtGap=runner.solverQueueRunning();historyBusyAtGap=runner.isHistoryRefreshBusy();refreshStartedAtGap=historyStarted.count()>historyStartsBeforeDispatch;
        if(!idleAtGap||!historyBusyAtGap)return;
        admitted=runner.prepareForClose();if(!admitted)return;
        // Model MainWindow's later unsaved-project decision with a real nested
        // modal loop. The genuine passive history result closes this dialog.
        QMessageBox saveDecision(QMessageBox::Question,"Unsaved project fixture","Save project changes before closing?",QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,&runner);
        QTimer deadline;deadline.setSingleShot(true);
        connect(&runner,&SimulationRunnerWidget::historySnapshotFinished,&saveDecision,[&](bool,const QString&){
            metadataFinishedDuringDecision=true;successorStartedDuringDecision=runner.hasActiveRun()||QFileInfo::exists(File(root,"solver-jobs/"+pending.runId));saveDecision.done(QMessageBox::Cancel);
        });
        connect(&deadline,&QTimer::timeout,&saveDecision,[&]{decisionTimedOut=true;saveDecision.done(QMessageBox::Cancel);});deadline.start(10000);
        decisionResult=saveDecision.exec();decisionCompleted=true;
    },Qt::DirectConnection);
    QTRY_VERIFY_WITH_TIMEOUT(!runner.isHistoryRefreshBusy(),10000);historyStartsBeforeDispatch=historyStarted.count();runner.startSolverQueue();
    QTRY_VERIFY_WITH_TIMEOUT(decisionCompleted,20000);QVERIFY(gapSeen);QVERIFY(idleAtGap);QVERIFY(queueRunningAtGap);QVERIFY(historyBusyAtGap);QVERIFY(refreshStartedAtGap);QVERIFY(admitted);
    QVERIFY(metadataFinishedDuringDecision);QVERIFY(!decisionTimedOut);QCOMPARE(decisionResult,int(QMessageBox::Cancel));QVERIFY(!successorStartedDuringDecision);
    QVERIFY(!runner.solverQueueRunning());QVERIFY(!runner.hasActiveRun());QCOMPARE(completion.count(),1);QVERIFY(completion[0][0].toBool());QCOMPARE(completion[0][2].toString(),first.runId);
    auto preserved=SolverRunQueue::readSummary(pending.directory);QVERIFY2(preserved.valid,qPrintable(preserved.error));QCOMPARE(preserved.state,QString("queued"));QVERIFY(preserved.dispatch.isEmpty());
    QCOMPARE(Read(File(pending.directory,"ready.json")),pendingReady);QVERIFY(!QFileInfo::exists(File(root,"solver-jobs/"+pending.runId)));QVERIFY(!QFileInfo::exists(File(root,"runs/"+pending.runId)));
    const auto historyBeforeAbort=historyFinished.count();runner.abortPendingClose();
    QTRY_VERIFY_WITH_TIMEOUT(historyFinished.count()>historyBeforeAbort&&!runner.isHistoryRefreshBusy(),10000);QVERIFY(!runner.solverQueueRunning());QVERIFY(!runner.hasActiveRun());QCOMPARE(completion.count(),1);
    preserved=SolverRunQueue::readSummary(pending.directory);QVERIFY2(preserved.valid,qPrintable(preserved.error));QCOMPARE(preserved.state,QString("queued"));QVERIFY(preserved.dispatch.isEmpty());QCOMPARE(Read(File(pending.directory,"ready.json")),pendingReady);
    QVERIFY(!QFileInfo::exists(File(root,"solver-jobs/"+pending.runId)));auto* start=runner.findChild<QPushButton*>("startSolverQueueButton");QVERIFY(start&&start->isEnabled());start->click();
    QTRY_COMPARE_WITH_TIMEOUT(completion.count(),2,20000);QVERIFY2(completion[1][0].toBool(),qPrintable(runner.runSession()->log()));QCOMPARE(completion[1][2].toString(),pending.runId);
    QTRY_VERIFY_WITH_TIMEOUT(!runner.hasActiveRun()&&!runner.solverQueueRunning(),10000);QCOMPARE(SolverRunQueue::readSummary(first.directory).state,QString("completed"));QCOMPARE(SolverRunQueue::readSummary(pending.directory).state,QString("completed"));
    ResultDataset result;QVERIFY2(result.loadRunPackage(completion[1][1].toString(),pending.runId,&error),qPrintable(error));QCOMPARE(result.timesteps(),QList<int>({0,2,4}));
    for(const auto& id:{first.runId,pending.runId}){const auto record=SolverRunStore::readSummary(File(root,"solver-jobs/"+id));QVERIFY(record.owner);QVERIFY(!RunnerProcessControl::isAlive(*record.owner));}
}
void SolverDispatcherTests::largeHistoryScanKeepsHeartbeatCancelAndCloseOperable()
{
    QElapsedTimer stageTime;
    stageTime.start();
    const auto stage = [&stageTime](const char* name) {
        qInfo().noquote() << "dispatcher-history" << name << "elapsed_ms=" << stageTime.restart();
    };
    const QString root=ApplicationStoragePaths::standard().durableRoot;QVERIFY(SafeOwnedDirectory(root,QCoreApplication::applicationName()));QVERIFY(QDir().mkpath(root));QVERIFY(Write(File(root,"terrain.asc"),Terrain));QString error;
    qInfo().noquote() << "dispatcher-history root=" << root;
    auto templateOptions=Options(root,"ui-history-template");auto templateAttempt=SolverDispatcher::claimImmediate(templateOptions,&error);QVERIFY2(templateAttempt,qPrintable(error));
    const auto prototype=templateAttempt->record().intent;QVERIFY2(templateAttempt->revokeBeforeStart(&error),qPrintable(error));templateAttempt.reset();QThreadPool::globalInstance()->waitForDone();
    auto hanging=HangingOptions(root,"ui-history-hang");hanging.hardTimeoutSeconds=120;
    SolverQueuedRunRecord active,pending;QVERIFY2(SolverRunQueue::prepare(hanging,active,&error),qPrintable(error));QVERIFY2(SolverRunQueue::prepare(Options(root,"ui-history-pending"),pending,&error),qPrintable(error));
    const auto pendingBytes=Read(File(pending.directory,"ready.json"));SimulationRunnerWidget runner;std::optional<RunnerProcessIdentity> host;
    bool hostAliveAtCloseReady=true,dialogAnswered=false,actionExecuted=false,actionWhileBusy=false,cancelEnabled=false,closeDeferred=false;
    int heartbeats=0,busyHeartbeats=0;QTimer heartbeat,responder;
    QSignalSpy completion(&runner,&SimulationRunnerWidget::simulationFinished);QSignalSpy closeReady(&runner,&SimulationRunnerWidget::closeReady);
    QSignalSpy started(&runner,&SimulationRunnerWidget::historySnapshotStarted);
    const auto cleanup=qScopeGuard([&]{
        if(host&&ProjectStorage::sameFilePath(host->executablePath,QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST))&&RunnerProcessControl::isAlive(*host)){
            runner.cancel();QElapsedTimer stopping;stopping.start();while(RunnerProcessControl::isAlive(*host)&&stopping.elapsed()<5000)QTest::qWait(10);
            if(RunnerProcessControl::isAlive(*host)){QTest::qFail("Widget-owned history fixture host did not stop during cleanup.",__FILE__,__LINE__);QString ignored;RunnerProcessControl::terminate(*host,72U,&ignored);RunnerProcessControl::waitForFinished(*host,3000);}
        }
    });
    connect(&runner,&SimulationRunnerWidget::closeReady,&runner,[&]{hostAliveAtCloseReady=host&&RunnerProcessControl::isAlive(*host);});
    runner.startSolverQueue();
    const QString journal = File(root, "solver-jobs/" + active.runId);
    QTRY_VERIFY2_WITH_TIMEOUT(FixtureJournalPhase(journal) == QStringLiteral("running") || completion.count() > 0,
        qPrintable(QStringLiteral("History fixture did not reach running: %1").arg(FixtureJournalPhase(journal))), 15000);
    const auto running = SolverRunStore::readSummary(journal);
    QVERIFY2(running.phase == QStringLiteral("running"), qPrintable(running.phase + QStringLiteral(": ") + running.error));
    QVERIFY2(running.valid, qPrintable(running.error));
    QVERIFY(running.owner);host=running.owner;QVERIFY(RunnerProcessControl::isAlive(*host));
    QTRY_VERIFY_WITH_TIMEOUT(runner.runSession()->state()==RunSession::State::Running,5000);QTRY_VERIFY_WITH_TIMEOUT(!runner.isHistoryRefreshBusy(),20000);
    stage("fixture-host-ready");
    const auto initial=SolverDispatcherIndex::scan(root);QVERIFY2(initial.complete,qPrintable(initial.error));QVERIFY(initial.records.size()<SolverDispatcherIndex::MaximumEntries);
    stage("small-registry-scan");
    for(qsizetype index=initial.records.size();index<SolverDispatcherIndex::MaximumEntries;++index)QVERIFY(RawRevokedClone(root,prototype,QStringLiteral("ui-history-clone-%1").arg(index,4,10,QLatin1Char('0'))));
    stage("clone-registry");
    const auto populated=SolverDispatcherIndex::scan(root);QVERIFY2(populated.complete,qPrintable(populated.error));QCOMPARE(populated.records.size(),SolverDispatcherIndex::MaximumEntries);
    stage("full-registry-scan");
    QStringList ids;for(const auto& record:populated.records)ids.append(record.runId);const auto fingerprint=RegistryFingerprint(root,ids);
    stage("before-fingerprint");
    auto* refresh=runner.findChild<QPushButton*>("refreshRunHistoryButton");auto* cancel=runner.findChild<QPushButton*>("cancelSimulationButton");QVERIFY(refresh&&cancel&&refresh->isEnabled());
    connect(&heartbeat,&QTimer::timeout,&runner,[&]{++heartbeats;if(runner.isHistoryRefreshBusy())++busyHeartbeats;});heartbeat.start(0);
    connect(&responder,&QTimer::timeout,&runner,[&]{
        if(auto* message=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))for(auto* button:message->buttons())if(button->text()==QStringLiteral("Cancel Run and Close")){dialogAnswered=true;button->click();break;}
    });responder.start(1);
    QTimer::singleShot(0,&runner,[&,cancel]{
        actionWhileBusy=runner.isHistoryRefreshBusy();cancelEnabled=cancel->isEnabled();cancel->click();closeDeferred=!runner.prepareForClose();actionExecuted=true;
    });
    const auto startsBefore=started.count();refresh->click();QVERIFY(runner.isHistoryRefreshBusy());QVERIFY(started.count()>startsBefore);
    QTRY_VERIFY_WITH_TIMEOUT(actionExecuted,15000);QVERIFY(actionWhileBusy);QVERIFY(cancelEnabled);QVERIFY(closeDeferred);QVERIFY(dialogAnswered);
    QTRY_COMPARE_WITH_TIMEOUT(closeReady.count(),1,15000);heartbeat.stop();responder.stop();QVERIFY(heartbeats>0);QVERIFY(busyHeartbeats>0);QVERIFY(!hostAliveAtCloseReady);QVERIFY(!RunnerProcessControl::isAlive(*host));
    stage("refresh-cancel-and-close");
    QVERIFY(!runner.hasActiveRun());QCOMPARE(completion.count(),1);QVERIFY(!completion[0][0].toBool());QCOMPARE(completion[0][2].toString(),active.runId);
    const auto preserved=SolverRunQueue::readSummary(pending.directory);QVERIFY2(preserved.valid,qPrintable(preserved.error));QCOMPARE(preserved.state,QString("queued"));QVERIFY(preserved.dispatch.isEmpty());
    QCOMPARE(Read(File(pending.directory,"ready.json")),pendingBytes);QVERIFY(!QFileInfo::exists(File(root,"solver-jobs/"+pending.runId)));QCOMPARE(RegistryFingerprint(root,ids),fingerprint);
    stage("after-fingerprint");
    QThreadPool::globalInstance()->waitForDone();
    stage("background-drained");
}

int main(int argc,char** argv)
{
    const auto configureChild=[] {QCoreApplication::setOrganizationName("NskTshDispatcherTests");QCoreApplication::setApplicationName(qEnvironmentVariable("NSKTSH_DISPATCHER_TEST_APPLICATION"));QStandardPaths::setTestModeEnabled(true);};
    if(argc==5&&(QString::fromLocal8Bit(argv[1])=="--dispatcher-run-child"||QString::fromLocal8Bit(argv[1])=="--dispatcher-claim-child")){
        QCoreApplication app(argc,argv);configureChild();const QString command=QString::fromLocal8Bit(argv[1]);const QString root=QString::fromLocal8Bit(argv[2]);const QString id=QString::fromLocal8Bit(argv[3]);const QString mode=QString::fromLocal8Bit(argv[4]);
        const bool prequeued = mode == "prepared-queue";
        if(mode!="queue"&&mode!="immediate"&&!prequeued)return 64;const bool queued=mode=="queue"||prequeued;
        auto options=command=="--dispatcher-run-child"?HangingOptions(root,id):Options(root,id);QString error;
        std::shared_ptr<SolverQueueDispatch> queue;std::shared_ptr<SolverDispatchAttempt> immediate;
        if (queued) {
            SolverQueuedRunRecord record;
            if (!prequeued && !SolverRunQueue::prepare(options,record,&error)) return 2;
            queue=SolverRunQueue::claimNext(root,&error);if(!queue)return 3;options=queue->options();
        }
        else{immediate=SolverDispatcher::claimImmediate(options,&error);if(!immediate)return 4;}
        if(command=="--dispatcher-claim-child"){QTimer::singleShot(30000,&app,&QCoreApplication::quit);return app.exec();}
        SolverRunJob job(options);job.start();while(!job.isFinished()){QCoreApplication::processEvents();QThread::msleep(10);}job.wait();
        if(queued)queue->finish(&error);else immediate->finish(&error);return job.succeeded()?0:5;
    }
    QApplication app(argc,argv);QCoreApplication::setOrganizationName("NskTshDispatcherTests");QCoreApplication::setApplicationName(QStringLiteral("Dispatcher-")+QUuid::createUuid().toString(QUuid::Id128));QStandardPaths::setTestModeEnabled(true);QSettings::setDefaultFormat(QSettings::IniFormat);
    SolverDispatcherTests tests;
#if defined(NSKTSH_TEST_DISPATCHER_CAPACITY_ONLY) || defined(NSKTSH_TEST_DISPATCHER_LIFECYCLE_ONLY)
    const QString capacityTest=QStringLiteral("registryDirectoryBudgetNeverAdmitsAPartialScan");
    const QString historyTest=QStringLiteral("largeHistoryScanKeepsHeartbeatCancelAndCloseOperable");
    QStringList allTests,selected;
#ifdef NSKTSH_TEST_DISPATCHER_LIFECYCLE_ONLY
    const bool historyOnly = qEnvironmentVariableIsSet("NSKTSH_DISPATCHER_HISTORY_ONLY");
#endif
    const auto* meta=tests.metaObject();
    for(int index=meta->methodOffset();index<meta->methodCount();++index){
        const auto method=meta->method(index);
        if(method.methodType()!=QMetaMethod::Slot||method.access()!=QMetaMethod::Private||method.parameterCount()!=0||method.returnType()!=QMetaType::Void)continue;
        const QString name=QString::fromLatin1(method.name());
        if(name=="init"||name=="cleanup"||name=="initTestCase"||name=="cleanupTestCase"||name.endsWith("_data"))continue;
        allTests.append(name);
#ifdef NSKTSH_TEST_DISPATCHER_CAPACITY_ONLY
        if(name==capacityTest)selected.append(name);
#else
        if (historyOnly ? name == historyTest : name != capacityTest && name != historyTest)
            selected.append(name);
#endif
    }
    if(allTests.count(capacityTest)!=1||allTests.count(historyTest)!=1||selected.isEmpty()){qCritical("Dispatcher test group discovery is incomplete or ambiguous.");return 64;}
    auto allMethods=allTests;allMethods.removeDuplicates();allMethods.sort();auto selectedMethods=selected;selectedMethods.removeDuplicates();selectedMethods.sort();
#ifdef NSKTSH_TEST_DISPATCHER_CAPACITY_ONLY
    tests.setProperty("dispatcher_test_group",QStringLiteral("capacity"));
#else
    tests.setProperty("dispatcher_test_group", historyOnly ? QStringLiteral("history") : QStringLiteral("lifecycle"));
#endif
    tests.setProperty("dispatcher_all_tests",allMethods);tests.setProperty("dispatcher_selected_tests",selectedMethods);tests.setProperty("dispatcher_capacity_case",capacityTest);
    auto arguments=QCoreApplication::arguments();arguments.append(selected);
    const int result=QTest::qExec(&tests,arguments);
#else
    const int result=QTest::qExec(&tests,argc,argv);
#endif
    return result;
}

#include "SolverDispatcherTests.moc"
