#include "solver/SolverHostProtocol.h"
#include "solver/SolverRunJob.h"
#include "model/ParameterSnapshot.h"
#include "model/ProjectStorage.h"
#include "model/ResultDataset.h"
#include "model/RunnerProcessControl.h"
#include "model/SolverRunStore.h"
#include "model/TerminalRunManifest.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>
#include <cstdio>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

#ifndef NSKTSH_TEST_SOLVER_HOST
#error NSKTSH_TEST_SOLVER_HOST must name the compiled application-owned host
#endif
#ifndef NSKTSH_TEST_SOLVER_VALID
#error NSKTSH_TEST_SOLVER_VALID must name the compiled SDK example
#endif
#ifndef NSKTSH_TEST_SOLVER_CRASH_QUERY
#error NSKTSH_TEST_SOLVER_CRASH_QUERY must name the fatal query fixture
#endif
#ifndef NSKTSH_TEST_SOLVER_HANG_QUERY
#error NSKTSH_TEST_SOLVER_HANG_QUERY must name the non-cooperative query fixture
#endif
#ifndef NSKTSH_TEST_SOLVER_CRASH_SOLVE
#error NSKTSH_TEST_SOLVER_CRASH_SOLVE must name the fatal solve fixture
#endif
#ifndef NSKTSH_TEST_SOLVER_HANG_SOLVE
#error NSKTSH_TEST_SOLVER_HANG_SOLVE must name the non-cooperative solve fixture
#endif

namespace {
const QByteArray Terrain("ncols 3\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -4 -8\n-16 -32 -64\n");

bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }

QByteArray Bytes(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }

QString HostPath() { return QString::fromUtf8(NSKTSH_TEST_SOLVER_HOST); }

SolverRunOptions Options(const QTemporaryDir& root, const QString& id)
{
    SolverRunOptions options;
    options.isolatedProcess = true;
    options.hostExecutablePath = HostPath();
    options.hardTimeoutSeconds = 20;
    options.cancellationGraceMilliseconds = 100;
    options.applicationDataDirectory = root.path();
    options.parameterSnapshot = DefaultParameterSnapshot();
    options.parameterSnapshot.insert("timesteps", 4);
    options.parameterSnapshot.insert("delta_t", .25);
    options.bathymetryPath = root.filePath(QStringLiteral("terrain.asc"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID);
    options.requiredSolverId = QStringLiteral("sdk-example");
    options.requiredSolverVersion = QStringLiteral("1.0.0");
    options.runId = id;
    options.packageDirectory = root.filePath(QStringLiteral("runs/") + id);
    options.snapshotIntervalOverride = 2;
    return options;
}

QString Journal(const SolverRunOptions& options)
{ return QDir(options.applicationDataDirectory).filePath(QStringLiteral("solver-jobs/") + options.runId); }

// Only inspect this test process's direct children. Other simultaneous tests
// and user-run hosts are unrelated and must not influence this lifecycle proof.
int LiveChildHosts()
{
#ifdef Q_OS_WIN
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return -1;
    PROCESSENTRY32W entry{};
    entry.dwSize = static_cast<DWORD>(sizeof(entry));
    int count = 0;
    const QString name = QFileInfo(HostPath()).fileName();
    if (Process32FirstW(snapshot, &entry)) do {
        if (entry.th32ParentProcessID == GetCurrentProcessId() &&
            QString::fromWCharArray(entry.szExeFile).compare(name, Qt::CaseInsensitive) == 0) ++count;
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return count;
#elif defined(Q_OS_LINUX)
    int count = 0;
    const auto parent = QCoreApplication::applicationPid();
    const QString host = QFileInfo(HostPath()).canonicalFilePath();
    for (const QString& entry : QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool numeric = false;
        const auto processId = entry.toULongLong(&numeric);
        if (!numeric || processId == 0) continue;
        QFile file(QStringLiteral("/proc/") + entry + QStringLiteral("/stat"));
        if (!file.open(QIODevice::ReadOnly)) continue;
        const QByteArray stat = file.read(4096);
        const auto close = stat.lastIndexOf(')');
        if (close < 0) continue;
        const auto fields = stat.mid(close + 2).simplified().split(' ');
        if (fields.size() < 2 || fields[1].toLongLong() != parent) continue;
        if (QFileInfo(QStringLiteral("/proc/") + entry + QStringLiteral("/exe")).symLinkTarget() == host) ++count;
    }
    return count;
#else
    return 0;
#endif
}

void CheckExitedHostOwner(const SolverRunRecord& record)
{
    QVERIFY(record.owner.has_value());
    QVERIFY(record.owner->processId != static_cast<quint64>(QCoreApplication::applicationPid()));
    QVERIFY(ProjectStorage::sameFilePath(record.owner->executablePath, HostPath()));
    QVERIFY(!RunnerProcessControl::isAlive(*record.owner));
}

// Test-only host implementation. It authenticates the normal private request,
// proves that the losing launch passed its precheck, and parks without creating
// a journal or loading native code. The actual winner still uses the real host.
int ParkedHostHelper(const QStringList& arguments)
{
    if (arguments.size() != 4 || arguments[1] != QStringLiteral("--request")) return 64;
    SolverHostRequest request;
    QString error;
    if (!SolverHostProtocol::readRequest(arguments[2], arguments[3], request, &error) || request.operation != QStringLiteral("run")) return 65;
    const auto self = RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),
        QCoreApplication::applicationFilePath(), &error);
    if (!self) return 66;
    const QByteArray started = SolverHostProtocol::message(request.token, 1, QStringLiteral("started"),
        {{"process_id", QString::number(self->processId)}});
    if (std::fwrite(started.constData(), 1, static_cast<std::size_t>(started.size()), stdout) != static_cast<std::size_t>(started.size()) ||
        std::fflush(stdout) != 0) return 67;
    const QJsonObject identity{{"process_id", QString::number(self->processId)},
        {"process_start_token", QString::number(self->processStartToken)}, {"executable_path", self->executablePath}};
    const QString readyPath = QDir(request.options.applicationDataDirectory).filePath(QStringLiteral("loser-host-ready.json"));
    if (QFileInfo::exists(readyPath)) return 68;
    QSaveFile ready(readyPath);
    const QByteArray bytes = QJsonDocument(identity).toJson(QJsonDocument::Compact);
    if (!ready.open(QIODevice::WriteOnly) || ready.write(bytes) != bytes.size() || !ready.commit()) return 69;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 20000 && RunnerProcessControl::isAlive(request.parent)) QThread::msleep(20);
    return 70;
}
}

class SolverProcessIsolationTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanup();
    void inspectAdmitsTheActualSdkDescriptor();
    void inspectCrashAndHangAreContained_data();
    void inspectCrashAndHangAreContained();
    void completedRunHasVerifiedOwnedHistoryAndCanRepeat();
    void fatalQueryAndSolveLeaveInterruptedHistory_data();
    void fatalQueryAndSolveLeaveInterruptedHistory();
    void uncooperativeQueryAndSolveReachTimeout_data();
    void uncooperativeQueryAndSolveReachTimeout();
    void durableCancellationStopsUncooperativeSolve();
    void destructorCancelsAndReapsHungHost();
    void verifiedPublicationSurvivesNativeUnloadCrash();
    void unavailableHostCannotClaimCompletion();
    void protocolInfoHasTheExactNonLoadingContract();
    void inspectionCancellationIsBounded();
    void strictRequestsAreRejectedBeforeNativeQuery_data();
    void strictRequestsAreRejectedBeforeNativeQuery();
    void forgedNativeOutputCannotClaimACompletedRun();
    void losingLaunchCannotCancelTheSameIdWinner();
};

void SolverProcessIsolationTests::initTestCase()
{
    QVERIFY(QFileInfo(HostPath()).isFile());
    QVERIFY(QFileInfo(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID)).isFile());
    QVERIFY(SolverRunOptions{}.isolatedProcess);
    QCOMPARE(LiveChildHosts(), 0);
}

void SolverProcessIsolationTests::cleanup()
{
    QTRY_COMPARE_WITH_TIMEOUT(LiveChildHosts(), 0, 3000);
}

void SolverProcessIsolationTests::inspectAdmitsTheActualSdkDescriptor()
{
    QString error = QStringLiteral("stale");
    const auto inspected = SolverHostProtocol::inspect(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), &error, 5000, HostPath());
    QVERIFY2(inspected.has_value(), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(inspected->id, QStringLiteral("sdk-example"));
    QCOMPARE(inspected->version, QStringLiteral("1.0.0"));
    QCOMPARE(inspected->abiVersion, quint32{1});
    QVERIFY(!inspected->displayName.isEmpty());
    QVERIFY((inspected->capabilities & NSKTSH_SOLVER_CAP_REGULAR_GRID) != 0);
    QVERIFY((inspected->capabilities & NSKTSH_SOLVER_CAP_RASTER_OUTPUT) != 0);
}

void SolverProcessIsolationTests::inspectCrashAndHangAreContained_data()
{
    QTest::addColumn<QString>("library");
    QTest::newRow("query-crash") << QString::fromUtf8(NSKTSH_TEST_SOLVER_CRASH_QUERY);
    QTest::newRow("query-hang") << QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_QUERY);
}

void SolverProcessIsolationTests::inspectCrashAndHangAreContained()
{
    QFETCH(QString, library);
    QString error;
    QElapsedTimer timer;
    timer.start();
    QVERIFY(!SolverHostProtocol::inspect(library, &error, 1000, HostPath()));
    QVERIFY(!error.isEmpty());
    QVERIFY2(timer.elapsed() < 7000, qPrintable(QStringLiteral("Inspection exceeded its bound: %1 ms").arg(timer.elapsed())));
    QCOMPARE(LiveChildHosts(), 0);
    // A failed native query cannot poison later inspections in this process.
    const auto valid = SolverHostProtocol::inspect(QString::fromUtf8(NSKTSH_TEST_SOLVER_VALID), &error, 5000, HostPath());
    QVERIFY2(valid.has_value(), qPrintable(error));
}

void SolverProcessIsolationTests::completedRunHasVerifiedOwnedHistoryAndCanRepeat()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto options = Options(root, QStringLiteral("isolated-completed"));
    QVERIFY(Write(options.bathymetryPath, Terrain));
    SolverRunJob job(options);
    QSignalSpy progress(&job, &SolverRunJob::runProgress);
    job.start();
    QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 15000);
    QVERIFY(job.wait(1000));
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    QVERIFY(!job.cancelled()); QVERIFY(!progress.isEmpty());
    QCOMPARE(job.packageDirectory(), options.packageDirectory);
    const auto record = SolverRunStore::readSummary(Journal(options));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("completed"));
    QVERIFY(record.inputsAvailable); QVERIFY(record.preparedAvailable);
    QVERIFY(!record.outcome.isEmpty()); QVERIFY(!record.needsRecovery);
    CheckExitedHostOwner(record);
    QString error;
    QVERIFY2(SolverRunStore::verifyResult(Journal(options), &error), qPrintable(error));
    ResultDataset results;
    QVERIFY2(results.loadRunPackage(job.packageDirectory(), options.runId, &error), qPrintable(error));
    QCOMPARE(results.timesteps(), QList<int>({0, 2, 4}));
    QVERIFY(QFile::remove(options.bathymetryPath));
    ProjectStorageDocument restored;
    QVERIFY2(SolverRunStore::restoreInputs(Journal(options), restored, &error), qPrintable(error));
    auto repeat = Options(root, QStringLiteral("isolated-repeat"));
    repeat.parameterSnapshot = restored.document.parameterSnapshot();
    repeat.bathymetryPath = restored.document.execution().bathymetryFile;
    repeat.canonicalConfigPath = restored.document.runProfile().canonicalConfigPath;
    repeat.requestedProfileJson = restored.document.runProfile().toJson();
    repeat.gauges = restored.document.gauges();
    repeat.modelDraft = restored.document.modelDraft();
    repeat.sourceLifetime = restored.sourceLifetime;
    repeat.repeatedFrom = record.selectionKey();
    SolverRunJob repeated(repeat);
    repeated.start();
    QTRY_VERIFY_WITH_TIMEOUT(repeated.isFinished(), 15000);
    QVERIFY(repeated.wait(1000));
    QVERIFY2(repeated.succeeded(), qPrintable(repeated.errorString()));
    const auto repeatedRecord = SolverRunStore::readSummary(Journal(repeat));
    QVERIFY2(repeatedRecord.valid, qPrintable(repeatedRecord.error));
    QCOMPARE(repeatedRecord.status, QStringLiteral("completed"));
    QCOMPARE(repeatedRecord.request.value("repeated_from").toString(), record.selectionKey());
    CheckExitedHostOwner(repeatedRecord);
    QVERIFY2(SolverRunStore::verifyResult(Journal(repeat), &error), qPrintable(error));
    QVERIFY(QFileInfo::exists(options.packageDirectory));
    QVERIFY(QFileInfo::exists(repeat.packageDirectory));
}

void SolverProcessIsolationTests::fatalQueryAndSolveLeaveInterruptedHistory_data()
{
    QTest::addColumn<QString>("library");
    QTest::addColumn<QString>("solverId");
    QTest::newRow("crash-query") << QString::fromUtf8(NSKTSH_TEST_SOLVER_CRASH_QUERY) << QStringLiteral("crash-query");
    QTest::newRow("crash-solve") << QString::fromUtf8(NSKTSH_TEST_SOLVER_CRASH_SOLVE) << QStringLiteral("crash-solve");
}

void SolverProcessIsolationTests::fatalQueryAndSolveLeaveInterruptedHistory()
{
    QFETCH(QString, library);
    QFETCH(QString, solverId);
    QTemporaryDir root;
    auto options = Options(root, solverId);
    options.libraryPath = library; options.requiredSolverId = solverId;
    QVERIFY(Write(options.bathymetryPath, Terrain));
    SolverRunJob job(options);
    job.start();
    QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 12000);
    QVERIFY(job.wait(1000));
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled()); QVERIFY(!job.errorString().isEmpty());
    const auto record = SolverRunStore::readSummary(Journal(options));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("interrupted"));
    QVERIFY(!record.outcome.isEmpty()); QVERIFY(!record.needsRecovery);
    QVERIFY(record.inputsAvailable);
    CheckExitedHostOwner(record);
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
    QVERIFY(QFileInfo::exists(QDir(Journal(options)).filePath(QStringLiteral("prepared-request/manifest.json"))));
}

void SolverProcessIsolationTests::uncooperativeQueryAndSolveReachTimeout_data()
{
    QTest::addColumn<QString>("library");
    QTest::addColumn<QString>("solverId");
    QTest::newRow("hang-query") << QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_QUERY) << QStringLiteral("hang-query");
    QTest::newRow("hang-solve") << QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE) << QStringLiteral("hang-solve");
}

void SolverProcessIsolationTests::uncooperativeQueryAndSolveReachTimeout()
{
    QFETCH(QString, library);
    QFETCH(QString, solverId);
    QTemporaryDir root;
    auto options = Options(root, solverId);
    options.libraryPath = library; options.requiredSolverId = solverId;
    options.hardTimeoutSeconds = 1;
    QVERIFY(Write(options.bathymetryPath, Terrain));
    SolverRunJob job(options);
    QElapsedTimer timer;
    timer.start();
    job.start();
    QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 12000);
    QVERIFY(job.wait(1000));
    QVERIFY2(timer.elapsed() < 10000, qPrintable(QStringLiteral("Timed out host was not reaped: %1 ms").arg(timer.elapsed())));
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    const auto record = SolverRunStore::readSummary(Journal(options));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("timeout"));
    QVERIFY(!record.outcome.isEmpty()); QVERIFY(!record.needsRecovery);
    QVERIFY2(record.code.contains("timeout"), qPrintable(record.code));
    CheckExitedHostOwner(record);
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

void SolverProcessIsolationTests::durableCancellationStopsUncooperativeSolve()
{
    QTemporaryDir root;
    auto options = Options(root, QStringLiteral("durable-cancel"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE);
    options.requiredSolverId = QStringLiteral("hang-solve");
    QVERIFY(Write(options.bathymetryPath, Terrain));
    SolverRunJob job(options);
    job.start();
    // Stop waiting as soon as preparation fails: an old phase remains in a
    // terminal journal and is not evidence that native solve is still starting.
    QElapsedTimer readiness;
    readiness.start();
    SolverRunRecord ready;
    while (readiness.elapsed() < 10000) {
        ready = SolverRunStore::readSummary(Journal(options));
        if (ready.phase == QStringLiteral("running") || job.isFinished()) break;
        QTest::qWait(20);
    }
    ready = SolverRunStore::readSummary(Journal(options));
    if (ready.phase != QStringLiteral("running")) {
        root.setAutoRemove(false); // Preserve only this test's owned scratch tree.
        const bool alreadyFinished = job.isFinished();
        const QString beforeError = alreadyFinished ? job.errorString() : QStringLiteral("worker still active");
        QFile beforeLog(QDir(Journal(options)).filePath(QStringLiteral("run.log")));
        const QString log = beforeLog.open(QIODevice::ReadOnly) ? QString::fromUtf8(beforeLog.read(65536)) : beforeLog.errorString();
        job.cancel();
        const bool reaped = job.wait(7000);
        const auto after = SolverRunStore::readSummary(Journal(options));
        const QJsonObject diagnostic{{"phase_before", ready.phase}, {"status_before", ready.status},
            {"code_before", ready.code}, {"journal_error_before", ready.error}, {"job_finished_before", alreadyFinished},
            {"job_error_before", beforeError}, {"state_before", ready.state}, {"outcome_before", ready.outcome},
            {"request_before", ready.request}, {"log_before", log}, {"worker_reaped", reaped},
            {"job_error_after", reaped ? job.errorString() : QStringLiteral("worker did not finish within cancellation bound")},
            {"state_after", after.state}, {"outcome_after", after.outcome}};
        (void)Write(root.filePath(QStringLiteral("isolation-failure.json")), QJsonDocument(diagnostic).toJson(QJsonDocument::Indented));
        const QString failure = QStringLiteral("Native solve was never reached: phase=%1 status=%2 code=%3 journal=%4 job=%5. Evidence retained at %6")
            .arg(ready.phase, ready.status, ready.code, ready.error, beforeError, root.path());
        QFAIL(qPrintable(failure));
    }
    QString error;
    QVERIFY2(SolverRunStore::requestCancellation(Journal(options), &error), qPrintable(error));
    QElapsedTimer timer;
    timer.start();
    QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 7000);
    QVERIFY(job.wait(1000));
    QVERIFY2(timer.elapsed() < 6000, qPrintable(QStringLiteral("Cancellation exceeded grace: %1 ms").arg(timer.elapsed())));
    QVERIFY(!job.succeeded()); QVERIFY(job.cancelled());
    const auto record = SolverRunStore::readSummary(Journal(options));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("cancelled"));
    QVERIFY(!record.outcome.isEmpty()); QVERIFY(!record.needsRecovery);
    QVERIFY(QFileInfo::exists(QDir(Journal(options)).filePath(QStringLiteral("cancel.request"))));
    CheckExitedHostOwner(record);
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

void SolverProcessIsolationTests::destructorCancelsAndReapsHungHost()
{
    QTemporaryDir root;
    auto options = Options(root, QStringLiteral("destructor-cancel"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE);
    options.requiredSolverId = QStringLiteral("hang-solve");
    QVERIFY(Write(options.bathymetryPath, Terrain));
    auto job = std::make_unique<SolverRunJob>(options);
    job->start();
    QTRY_COMPARE_WITH_TIMEOUT(SolverRunStore::readSummary(Journal(options)).phase, QStringLiteral("running"), 10000);
    const auto active = SolverRunStore::readSummary(Journal(options));
    QVERIFY(active.owner.has_value()); QVERIFY(RunnerProcessControl::isAlive(*active.owner));
    QElapsedTimer timer;
    timer.start();
    job.reset();
    QVERIFY2(timer.elapsed() < 6000, qPrintable(QStringLiteral("Job destruction blocked: %1 ms").arg(timer.elapsed())));
    QVERIFY(!RunnerProcessControl::isAlive(*active.owner));
    const auto record = SolverRunStore::readSummary(Journal(options));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("cancelled"));
    QVERIFY(!record.outcome.isEmpty());
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

void SolverProcessIsolationTests::unavailableHostCannotClaimCompletion()
{
    QTemporaryDir root;
    auto options = Options(root, QStringLiteral("host-unavailable"));
    options.hostExecutablePath = root.filePath(QStringLiteral("missing-host.exe"));
    QVERIFY(Write(options.bathymetryPath, Terrain));
    SolverRunJob job(options);
    job.start();
    QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 7000);
    QVERIFY(job.wait(1000));
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled()); QVERIFY(!job.errorString().isEmpty());
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

void SolverProcessIsolationTests::verifiedPublicationSurvivesNativeUnloadCrash()
{
    QTemporaryDir root;
    auto options = Options(root, QStringLiteral("published-before-native-crash"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_CRASH_SOLVE);
    options.requiredSolverId = QStringLiteral("crash-solve");
    options.snapshotIntervalOverride = 777;
    QVERIFY(Write(options.bathymetryPath, Terrain));
    SolverRunJob job(options);
    job.start();
    QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 15000);
    QVERIFY(job.wait(1000));
    QVERIFY2(job.succeeded(), qPrintable(job.errorString()));
    QVERIFY(!job.cancelled());
    const auto record = SolverRunStore::readSummary(Journal(options));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("completed"));
    QCOMPARE(record.code, QStringLiteral("recovered_completed"));
    QVERIFY(!record.needsRecovery);
    CheckExitedHostOwner(record);
    QString error;
    QVERIFY2(SolverRunStore::verifyResult(Journal(options), &error), qPrintable(error));
    ResultDataset result;
    QVERIFY2(result.loadRunPackage(options.packageDirectory, options.runId, &error), qPrintable(error));
    QCOMPARE(result.timesteps(), QList<int>({0, 4}));
}

void SolverProcessIsolationTests::protocolInfoHasTheExactNonLoadingContract()
{
    QProcess process;
    process.start(HostPath(), {QStringLiteral("--protocol-info")});
    QVERIFY(process.waitForStarted(3000));
    const bool finished = process.waitForFinished(3000);
    if (!finished) { process.kill(); process.waitForFinished(1000); }
    QVERIFY(finished);
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(process.readAllStandardOutput(), &error);
    QCOMPARE(error.error, QJsonParseError::NoError);
    QVERIFY(document.isObject());
    const auto object = document.object();
    QCOMPARE(object.size(), qsizetype{5});
    QCOMPARE(object.value("format"), QJsonValue("nsktsh-solver-host-info"));
    QCOMPARE(object.value("schema_version"), QJsonValue(1));
    QCOMPARE(object.value("application_owned"), QJsonValue(true));
    QCOMPARE(object.value("dll_loaded"), QJsonValue(false));
    QCOMPARE(object.value("protocol"), QJsonValue("json-lines-v1"));
    QVERIFY(process.readAllStandardError().isEmpty());
}

void SolverProcessIsolationTests::inspectionCancellationIsBounded()
{
    QString error;
    QElapsedTimer timer;
    timer.start();
    const auto inspected = SolverHostProtocol::inspect(QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_QUERY),
        &error, 5000, HostPath(), [&] { return timer.elapsed() > 100; });
    QVERIFY(!inspected);
    QVERIFY2(error.contains("cancel", Qt::CaseInsensitive), qPrintable(error));
    QVERIFY2(timer.elapsed() < 2000, qPrintable(QStringLiteral("Inspection cancel blocked for %1 ms").arg(timer.elapsed())));
    QCOMPARE(LiveChildHosts(), 0);
}

void SolverProcessIsolationTests::strictRequestsAreRejectedBeforeNativeQuery_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto* mutation : {"version", "unknown-key", "token", "parent-creation", "relative-path", "relative-library", "oversize"})
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void SolverProcessIsolationTests::strictRequestsAreRejectedBeforeNativeQuery()
{
    QFETCH(QString, mutation);
    QTemporaryDir directory(QDir::tempPath() + QStringLiteral("/nsktsh-solver-host-XXXXXX"));
    QVERIFY(directory.isValid());
    QString error;
    const auto parent = RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()),
        QCoreApplication::applicationFilePath(), &error);
    QVERIFY2(parent.has_value(), qPrintable(error));
    const QString token(64, 'a');
    QString argumentToken = token;
    QJsonObject identity{{"process_id", QString::number(parent->processId)}, {"start_token", QString::number(parent->processStartToken)},
        {"executable", parent->executablePath}};
    QJsonObject request{{"format", "nsktsh-solver-host-request"}, {"schema_version", 1}, {"token", token},
        {"parent", identity}, {"operation", "inspect"}, {"options", QJsonValue(QJsonValue::Null)},
        {"library_path", QString::fromUtf8(NSKTSH_TEST_SOLVER_CRASH_QUERY)}};
    if (mutation == "version") request.insert("schema_version", 2);
    if (mutation == "unknown-key") request.insert("unexpected", true);
    if (mutation == "token") argumentToken = QString(64, 'b');
    if (mutation == "parent-creation") {
        identity.insert("start_token", QString::number(parent->processStartToken + 1));
        request.insert("parent", identity);
    }
    if (mutation == "relative-library") request.insert("library_path", "crash_query.dll");
    const QString path = directory.filePath(QStringLiteral("request.json"));
    const QByteArray bytes = mutation == "oversize" ? QByteArray(SolverHostProtocol::MaximumRequestBytes + 1, 'x')
        : QJsonDocument(request).toJson(QJsonDocument::Compact);
    QVERIFY(Write(path, bytes));
    QProcess process;
    process.setWorkingDirectory(directory.path());
    process.start(HostPath(), {QStringLiteral("--request"), mutation == "relative-path" ? QStringLiteral("request.json") : path, argumentToken});
    QVERIFY(process.waitForStarted(3000));
    const bool finished = process.waitForFinished(3000);
    if (!finished) { process.kill(); process.waitForFinished(1000); }
    QVERIFY2(finished, qPrintable(mutation));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    // Querying the selected fixture aborts. Exit65 proves that admission failed
    // before the native descriptor was queried or a started event was emitted.
    QCOMPARE(process.exitCode(), 65);
    QVERIFY(process.readAllStandardOutput().isEmpty());
}

void SolverProcessIsolationTests::forgedNativeOutputCannotClaimACompletedRun()
{
    QTemporaryDir root;
    auto options = Options(root, QStringLiteral("forged-native-protocol"));
    options.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_CRASH_SOLVE);
    options.requiredSolverId = QStringLiteral("crash-solve");
    options.snapshotIntervalOverride = 778;
    QVERIFY(Write(options.bathymetryPath, Terrain));
    SolverRunJob job(options);
    job.start();
    QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 7000);
    QVERIFY(job.wait(1000));
    QVERIFY(!job.succeeded()); QVERIFY(!job.cancelled());
    const auto record = SolverRunStore::readSummary(Journal(options));
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("interrupted"));
    QVERIFY(!record.outcome.isEmpty()); QVERIFY(!record.needsRecovery);
    CheckExitedHostOwner(record);
    QVERIFY(!QFileInfo::exists(options.packageDirectory));
}

void SolverProcessIsolationTests::losingLaunchCannotCancelTheSameIdWinner()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto losingOptions = Options(root, QStringLiteral("same-id-owner-race"));
    losingOptions.hostExecutablePath = QCoreApplication::applicationFilePath();
    QVERIFY(Write(losingOptions.bathymetryPath, Terrain));
    const QString readyPath = root.filePath(QStringLiteral("loser-host-ready.json"));
    auto loser = std::make_unique<SolverRunJob>(losingOptions);
    loser->start();
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(readyPath), 5000);
    const auto ready = QJsonDocument::fromJson(Bytes(readyPath)).object();
    QCOMPARE(ready.size(), qsizetype{3});
    RunnerProcessIdentity losingIdentity;
    losingIdentity.processId = ready.value("process_id").toString().toULongLong();
    losingIdentity.processStartToken = ready.value("process_start_token").toString().toULongLong();
    losingIdentity.executablePath = ready.value("executable_path").toString();
    QVERIFY(losingIdentity.isValid());
    QVERIFY(RunnerProcessControl::isAlive(losingIdentity));
    QVERIFY(!QFileInfo::exists(Journal(losingOptions)));

    auto winningOptions = Options(root, losingOptions.runId);
    winningOptions.libraryPath = QString::fromUtf8(NSKTSH_TEST_SOLVER_HANG_SOLVE);
    winningOptions.requiredSolverId = QStringLiteral("hang-solve");
    auto winner = std::make_unique<SolverRunJob>(winningOptions);
    winner->start();
    const QString directory = Journal(winningOptions);
    QTRY_COMPARE_WITH_TIMEOUT(SolverRunStore::readSummary(directory).phase, QStringLiteral("running"), 10000);
    const auto active = SolverRunStore::readSummary(directory);
    QVERIFY2(active.valid && active.owner.has_value(), qPrintable(active.error));
    QVERIFY(active.owner->processId != losingIdentity.processId);
    QVERIFY(ProjectStorage::sameFilePath(active.owner->executablePath, HostPath()));
    QVERIFY(RunnerProcessControl::isAlive(*active.owner));
    const QByteArray requestBefore = Bytes(QDir(directory).filePath(QStringLiteral("request.json")));
    const QByteArray stateBefore = Bytes(QDir(directory).filePath(QStringLiteral("state.json")));
    QVERIFY(!requestBefore.isEmpty()); QVERIFY(!stateBefore.isEmpty());
    QElapsedTimer timer;
    timer.start();
    loser->cancel();
    QTRY_VERIFY_WITH_TIMEOUT(loser->isFinished(), 6000);
    QVERIFY(loser->wait(1000));
    QVERIFY2(timer.elapsed() < 6000, qPrintable(QStringLiteral("Losing host was not reaped: %1 ms").arg(timer.elapsed())));
    QVERIFY(!loser->succeeded()); QVERIFY(!loser->cancelled());
    QVERIFY2(loser->errorString().contains("owner", Qt::CaseInsensitive), qPrintable(loser->errorString()));
    QVERIFY(!RunnerProcessControl::isAlive(losingIdentity));
    QVERIFY(!winner->isFinished());
    QVERIFY(RunnerProcessControl::isAlive(*active.owner));
    QCOMPARE(Bytes(QDir(directory).filePath(QStringLiteral("request.json"))), requestBefore);
    QCOMPARE(Bytes(QDir(directory).filePath(QStringLiteral("state.json"))), stateBefore);
    QVERIFY(!QFileInfo::exists(QDir(directory).filePath(QStringLiteral("cancel.request"))));
    QVERIFY(!QFileInfo::exists(QDir(directory).filePath(QStringLiteral("outcome.json"))));

    winner->cancel();
    QTRY_VERIFY_WITH_TIMEOUT(winner->isFinished(), 6000);
    QVERIFY(winner->wait(1000));
    QVERIFY(winner->cancelled());
    QVERIFY(!RunnerProcessControl::isAlive(*active.owner));
    const auto cancelled = SolverRunStore::readSummary(directory);
    QVERIFY2(cancelled.valid, qPrintable(cancelled.error));
    QCOMPARE(cancelled.status, QStringLiteral("cancelled"));
}

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    if (app.arguments().size() > 1 && app.arguments()[1] == QStringLiteral("--request")) return ParkedHostHelper(app.arguments());
    SolverProcessIsolationTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "SolverProcessIsolationTests.moc"
