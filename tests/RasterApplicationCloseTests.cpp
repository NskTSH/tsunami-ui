#include "RasterRetirementReceipt_p.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QtTest>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// No apostrophe in this message: moc tokenizes skipped lines, reads it as an
// unterminated character literal and then finds no Q_OBJECT class at all.
#ifndef NSKTSH_TEST_RASTER_CLOSE_CHILD
#error Bind the exact absolute target-file path of the dedicated child target.
#endif

namespace {
constexpr qint64 ParentBudgetMilliseconds = 10000;
bool WithinDeclaredDeadline(qint64 observedMilliseconds, quint64 created, quint64 exited)
{
    return observedMilliseconds >= 0 && observedMilliseconds < ParentBudgetMilliseconds &&
        created != 0 && exited >= created &&
        exited - created <= static_cast<quint64>(ParentBudgetMilliseconds) * 10000;
}
struct Run
{
    bool naturalExit = false, identityVerified = false;
    quint64 processId = 0;
    QString birth, error;
    int exitCode = -1;
    QByteArray output, errors;
};

Run Execute(const QString& root, bool negative)
{
    Run result;
#ifndef Q_OS_WIN
    Q_UNUSED(root); Q_UNUSED(negative);
    result.error = "Native process/thread proof is Windows-only in this slice.";
#else
    const QString executable = QString::fromUtf8(NSKTSH_TEST_RASTER_CLOSE_CHILD);
    if (!QFileInfo(executable).isAbsolute() || !QFileInfo(executable).isFile() ||
        QFileInfo(executable).isSymLink() || QFileInfo(executable).isJunction()) { result.error = "Missing pinned child executable."; return result; }
    QProcess child;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("QT_QPA_PLATFORM", "offscreen");
    for (const QString& variable : {QStringLiteral("TEMP"), QStringLiteral("TMP"), QStringLiteral("APPDATA"), QStringLiteral("LOCALAPPDATA")}) {
        const QString directory = QDir(root).filePath(variable); QDir().mkpath(directory); environment.insert(variable, directory);
    }
    child.setProcessEnvironment(environment); child.setProgram(executable); child.setWorkingDirectory(QFileInfo(executable).absolutePath());
    QStringList arguments{"--fixture-root", root}; if (negative) arguments << "--negative-early-quit";
    child.setArguments(arguments);
    QElapsedTimer deadline; deadline.start(); // includes startup and native identity acquisition
    child.start();
    if (!child.waitForStarted(2000)) { result.error = child.errorString(); return result; }
    result.processId = static_cast<quint64>(child.processId());
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
        FALSE, static_cast<DWORD>(result.processId));
    FILETIME created{}, exited{}, kernel{}, user{}; wchar_t image[32768]{}; DWORD imageSize = 32768;
    if (handle && GetProcessTimes(handle, &created, &exited, &kernel, &user) &&
        QueryFullProcessImageNameW(handle, 0, image, &imageSize)) {
        result.birth = QString::number((static_cast<quint64>(created.dwHighDateTime) << 32) | created.dwLowDateTime);
        result.identityVerified = QDir::cleanPath(QDir::fromNativeSeparators(QString::fromWCharArray(image, static_cast<qsizetype>(imageSize))))
            .compare(QDir::cleanPath(QDir::fromNativeSeparators(executable)), Qt::CaseInsensitive) == 0;
    }
    bool overflow = false;
    while (child.state() != QProcess::NotRunning && deadline.elapsed() < ParentBudgetMilliseconds) {
        const qint64 remaining = ParentBudgetMilliseconds - deadline.elapsed();
        if (remaining <= 0) break;
        child.waitForReadyRead(static_cast<int>(qMin(qint64{10}, remaining)));
        result.output += child.readAllStandardOutput(); result.errors += child.readAllStandardError();
        if (result.output.size() > 64 * 1024 || result.errors.size() > 16 * 1024) { overflow = true; break; }
    }
    result.output += child.readAllStandardOutput(); result.errors += child.readAllStandardError();
    overflow = overflow || result.output.size() > 64 * 1024 || result.errors.size() > 16 * 1024;
    const bool nativeTimes = handle && GetProcessTimes(handle, &created, &exited, &kernel, &user);
    const quint64 createdTicks = (static_cast<quint64>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    const quint64 exitedTicks = (static_cast<quint64>(exited.dwHighDateTime) << 32) | exited.dwLowDateTime;
    if (child.state() == QProcess::NotRunning && handle && result.identityVerified && !overflow && nativeTimes &&
        WaitForSingleObject(handle, 0) == WAIT_OBJECT_0 &&
        result.birth == QString::number(createdTicks) && WithinDeclaredDeadline(deadline.elapsed(), createdTicks, exitedTicks)) {
        result.naturalExit = child.exitStatus() == QProcess::NormalExit; result.exitCode = child.exitCode();
    } else {
        result.error = "Owned child exceeded its fixed deadline, lost identity, overflowed output or did not prove native exit.";
        // Test-only timeout cleanup targets the retained native handle of the
        // exact just-created fixture, never an executable name/PID search.
        if (handle && result.identityVerified && WaitForSingleObject(handle, 0) == WAIT_TIMEOUT) {
            TerminateProcess(handle, 124); WaitForSingleObject(handle, 2000);
        }
        child.waitForFinished(2000);
    }
    result.output += child.readAllStandardOutput(); result.errors += child.readAllStandardError();
    if (result.naturalExit && (result.output.size() > 64 * 1024 || result.errors.size() > 16 * 1024 ||
            !WithinDeclaredDeadline(deadline.elapsed(), createdTicks, exitedTicks))) {
        result.naturalExit = false;
        result.error = "Final bounded drain/observation exceeded the declared parent deadline or output budget.";
    }
    if (handle) CloseHandle(handle);
#endif
    return result;
}

QByteArray Mutate(const QByteArray& baseline, qsizetype index, const QString& field, const QJsonValue& replacement)
{
    auto rows = baseline.split('\n'); auto object = QJsonDocument::fromJson(rows[index]).object();
    object.insert(field, replacement); rows[index] = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return rows.join('\n');
}
}

class RasterApplicationCloseTests final : public QObject
{
    Q_OBJECT
private slots:
    void actualHdfMainWindowCloseStopsBeforeQtTeardown();
    void realEarlyQuitChildCannotQualify();
    void deadlinePredicateRejectsLateObservationOrNativeExit();
};

void RasterApplicationCloseTests::deadlinePredicateRejectsLateObservationOrNativeExit()
{
    constexpr quint64 creation = 900000;
    QVERIFY(WithinDeclaredDeadline(9999, creation, creation + 9999 * 10000));
    QVERIFY(!WithinDeclaredDeadline(10000, creation, creation + 9999 * 10000));
    QVERIFY(!WithinDeclaredDeadline(10001, creation, creation + 1000));
    QVERIFY(!WithinDeclaredDeadline(9999, creation, creation + 10001 * 10000));
    QVERIFY(!WithinDeclaredDeadline(9999, creation, creation - 1));
    QVERIFY(!WithinDeclaredDeadline(1, 0, 1));
}

void RasterApplicationCloseTests::actualHdfMainWindowCloseStopsBeforeQtTeardown()
{
#ifndef Q_OS_WIN
    QSKIP("The first-slice native process/thread retirement backend is Windows-only.");
#else
    QTemporaryDir root; QVERIFY(root.isValid()); root.setAutoRemove(false);
    qInfo("Owned actual-HDF-close fixture (preserved on failure): %s", qPrintable(root.path()));
    const auto run = Execute(root.path(), false);
    QVERIFY2(run.identityVerified && run.naturalExit, qPrintable(run.error + QString::fromUtf8(run.errors)));
    QCOMPARE(run.exitCode, 0);
    QFile file(root.filePath("active-close-source.h5")); QVERIFY(file.open(QIODevice::ReadOnly));
    const qint64 size = file.size(); QVERIFY(size > 0 && size <= 1024 * 1024);
    const auto bytes = file.read(size + 1); QCOMPARE(bytes.size(), size);
    const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    QString error;
    QVERIFY2(RasterRetirementReceipt::Validate(run.output, run.processId, run.birth, sha, static_cast<quint64>(size), &error), qPrintable(error));
    const auto rejects = [&](const QByteArray& changed) {
        return !RasterRetirementReceipt::Validate(changed, run.processId, run.birth, sha, static_cast<quint64>(size));
    };
    QVERIFY(rejects(Mutate(run.output, 14, "all_stopped", false)));
    QVERIFY(rejects(Mutate(run.output, 3, "accepted", true)));
    QVERIFY(rejects(Mutate(run.output, 4, "visible", false)));
    QVERIFY(rejects(Mutate(run.output, 12, "birth_filetime", "1")));
    QVERIFY(rejects(Mutate(run.output, 7, "cleanup_complete", false)));
    QVERIFY(rejects(Mutate(run.output, 8, "runtime_stopped", true)));
    QVERIFY(rejects(Mutate(run.output, 2, "bytes_completed", "0")));
    QVERIFY(rejects(Mutate(run.output, 1, "full_payload_validated", true)));
    QVERIFY(rejects(Mutate(run.output, 1, "source_sha256", QString(64, QLatin1Char('f')))));
    auto swapped = run.output.split('\n'); swapped.swapItemsAt(11, 14); QVERIFY(rejects(swapped.join('\n')));
    file.close(); QVERIFY(root.remove());
#endif
}
void RasterApplicationCloseTests::realEarlyQuitChildCannotQualify()
{
#ifndef Q_OS_WIN
    QSKIP("The first-slice native process/thread retirement backend is Windows-only.");
#else
    QTemporaryDir root; QVERIFY(root.isValid()); root.setAutoRemove(false);
    qInfo("Owned negative-close fixture (preserved on failure): %s", qPrintable(root.path()));
    const auto run = Execute(root.path(), true);
    QVERIFY2(run.identityVerified && run.naturalExit, qPrintable(run.error + QString::fromUtf8(run.errors)));
    QCOMPARE(run.exitCode, 78); QVERIFY(run.output.contains("negative-early-quit"));
    QVERIFY(run.output.contains("negative-cleanup-stopped"));
    QVERIFY(!RasterRetirementReceipt::Validate(run.output, run.processId, run.birth, {}, 0));
    QVERIFY(root.remove());
#endif
}

QTEST_GUILESS_MAIN(RasterApplicationCloseTests)
#include "RasterApplicationCloseTests.moc"
