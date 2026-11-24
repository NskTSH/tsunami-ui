#include "io/Hdf5Raster.h"
#include "io/Hdf5Support.h"
#include "model/Hdf5ProjectArchive.h"
#include "model/WorkspaceDocument.h"

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest>

#include <atomic>
#include <array>
#include <thread>

namespace {

// Every test path, including failed assertions, releases and joins the holder.
// In particular, a mutation back to a blocking lock cannot deadlock the runner.
class HeldHdf5
{
public:
    HeldHdf5() : thread_([this] {
        Hdf5Support::Guard guard;
        ready_.store(guard.ready());
        acquired_.release();
        release_.acquire();
    }) {}
    ~HeldHdf5() { release(); thread_.join(); }
    bool waitUntilHeld() { return acquired_.tryAcquire(1, 5000); }
    bool ready() const { return ready_.load(); }
    void release() { if (!released_.exchange(true)) release_.release(); }
private:
    QSemaphore acquired_;
    QSemaphore release_;
    std::atomic_bool ready_{false};
    std::atomic_bool released_{false};
    std::thread thread_;
};

QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

bool Raster(const QString& path, QString& error)
{
    Hdf5RasterMetadata metadata;
    metadata.rows = 1;
    metadata.columns = 1;
    return Hdf5Raster::write(path, metadata, [](int, int, int count, double* output) {
        if (count != 1) return false;
        output[0] = 3.5;
        return true;
    }, &error);
}

const char* const AmbientNames[]{"HDF5_VOL_CONNECTOR", "HDF5_DRIVER", "HDF5_DRIVER_CONFIG"};

int Probe()
{
    std::array<QByteArray, 3> before;
    for (std::size_t index = 0; index < before.size(); ++index) before[index] = qgetenv(AmbientNames[index]);
    Hdf5Support::Guard guard;
    bool unchanged = true;
    for (std::size_t index = 0; index < before.size(); ++index)
        unchanged = unchanged && qgetenv(AmbientNames[index]) == before[index];
    unsigned plugins = 1;
    if (guard.ready() && (H5PLget_loading_state(&plugins) < 0 || plugins != 0)) return 3;
    QTextStream(stdout) << (guard.ready() ? "READY" : "REJECTED") << (unchanged ? ";UNCHANGED" : ";CHANGED");
    return unchanged ? 0 : 4;
}

} // namespace

class Hdf5GuardTests : public QObject
{
    Q_OBJECT
private slots:
    void defaultGuardAndRecursiveAcquisition();
    void normalWaitStillSerializesLibraryAccess();
    void cancelledOperationsFinishWhileAnotherGuardIsHeld_data();
    void cancelledOperationsFinishWhileAnotherGuardIsHeld();
    void ambientConfigurationIsRejectedWithoutMutation_data();
    void ambientConfigurationIsRejectedWithoutMutation();
};

void Hdf5GuardTests::defaultGuardAndRecursiveAcquisition()
{
    Hdf5Support::Guard outer;
    QVERIFY(outer.ready());
    Hdf5Support::Guard inner;
    QVERIFY(inner.ready());
    const LoadControl cancelled{[] { return true; }, {}};
    Hdf5Support::Guard rejected(cancelled);
    QVERIFY(!rejected.ready());
    Hdf5Support::Guard another;
    QVERIFY(another.ready());
}

void Hdf5GuardTests::normalWaitStillSerializesLibraryAccess()
{
    HeldHdf5 holder;
    const bool held = holder.waitUntilHeld();
    const bool holderReady = holder.ready();
    QSemaphore started;
    QSemaphore completed;
    std::atomic_bool workerReady{false};
    std::thread worker([&] {
        started.release();
        Hdf5Support::Guard guard;
        workerReady.store(guard.ready());
        completed.release();
    });
    const bool workerStarted = started.tryAcquire(1, 5000);
    const bool enteredWhileHeld = completed.tryAcquire(1, 100);
    holder.release();
    if (!enteredWhileHeld) completed.tryAcquire(1, 5000);
    worker.join();
    QVERIFY(held && holderReady && workerStarted);
    QVERIFY(!enteredWhileHeld);
    QVERIFY(workerReady.load());
}

void Hdf5GuardTests::cancelledOperationsFinishWhileAnotherGuardIsHeld_data()
{
    QTest::addColumn<int>("operation");
    QTest::newRow("raster-read") << 0;
    QTest::newRow("raster-write") << 1;
    QTest::newRow("project-read") << 2;
    QTest::newRow("project-write") << 3;
}

void Hdf5GuardTests::cancelledOperationsFinishWhileAnotherGuardIsHeld()
{
    QFETCH(int, operation);
    QTemporaryDir root;
    const QString raster = root.filePath("raster.h5");
    const QString project = root.filePath("project.tsunamiproj");
    const QString destination = root.filePath("unchanged.h5");
    const QByteArray previous("previous destination");
    WorkspaceDocument workspace;
    const QByteArray workspaceBytes = workspace.encode();
    QString error;
    QVERIFY2(Raster(raster, error), qPrintable(error));
    QVERIFY2(Hdf5ProjectArchive::write(project, workspaceBytes, "embedded_inputs", {}, &error), qPrintable(error));
    // The read preflight is exactly one bounded archive-hash block. The
    // semaphore below therefore identifies a failed timed-lock attempt.
    QVERIFY(QFileInfo(project).size() < LoadIo::ChunkBytes);
    QVERIFY(Write(destination, previous));

    HeldHdf5 holder;
    const bool held = holder.waitUntilHeld();
    const bool holderReady = holder.ready();
    std::atomic_bool cancelled{false};
    std::atomic_bool succeeded{true};
    std::atomic_int checks{0};
    QSemaphore waiting;
    QSemaphore resume;
    QSemaphore completed;
    Hdf5RasterData rasterOutput;
    rasterOutput.values = {77};
    ProjectArchiveContents projectOutput;
    projectOutput.workspaceBytes = "previous workspace";
    std::thread worker([&] {
        // Raster operations/project writes check once before Guard; project
        // reads check before hashing, before its one block and after hashing.
        // Two more checks reach Guard's first failed timed-lock attempt.
        const int waitCheck = operation == 2 ? 5 : 3;
        const LoadControl control{[&] {
            const bool snapshot = cancelled.load();
            if (checks.fetch_add(1) + 1 == waitCheck) {
                waiting.release();
                resume.acquire();
            }
            return snapshot;
        }, {}};
        bool result = false;
        if (operation == 0) result = Hdf5Raster::read(raster, rasterOutput, &error, control);
        else if (operation == 1) {
            Hdf5RasterMetadata metadata;
            metadata.rows = 1;
            metadata.columns = 1;
            result = Hdf5Raster::write(destination, metadata, [](int, int, int, double*) { return true; }, &error, control);
        } else if (operation == 2)
            result = Hdf5ProjectArchive::read(project, projectOutput, &error, control, root.filePath("cache"));
        else result = Hdf5ProjectArchive::write(destination, workspaceBytes, "embedded_inputs", {}, &error, control);
        succeeded.store(result);
        completed.release();
    });
    const bool lockWaitObserved = waiting.tryAcquire(1, 5000);
    cancelled.store(true);
    resume.release();
    const bool finishedBeforeRelease = completed.tryAcquire(1, 1500);
    // Always unblock the old implementation too before any assertion/join.
    holder.release();
    resume.release();
    if (!finishedBeforeRelease) completed.tryAcquire(1, 5000);
    worker.join();
    QVERIFY(held && holderReady);
    QVERIFY(lockWaitObserved);
    QVERIFY(finishedBeforeRelease);
    QVERIFY(!succeeded.load());
    QVERIFY2(error.contains("cancel", Qt::CaseInsensitive), qPrintable(error));
    QCOMPARE(Read(destination), previous);
    QCOMPARE(rasterOutput.values, std::vector<double>{77});
    QCOMPARE(projectOutput.workspaceBytes, QByteArray("previous workspace"));
    QCOMPARE(QDir(root.path()).entryList({".tsunami-raster-*", ".nsktsh-hdf5-*"},
        QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot).size(), qsizetype{0});
}

void Hdf5GuardTests::ambientConfigurationIsRejectedWithoutMutation_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("value");
    QTest::addColumn<bool>("accepted");
    QTest::newRow("default") << QString() << QString() << true;
    QTest::newRow("native-vol") << QString("HDF5_VOL_CONNECTOR") << QString("native") << true;
    QTest::newRow("custom-vol") << QString("HDF5_VOL_CONNECTOR") << QString("nsktsh-missing-connector") << false;
    QTest::newRow("custom-driver") << QString("HDF5_DRIVER") << QString("nsktsh-missing-driver") << false;
    QTest::newRow("driver-config") << QString("HDF5_DRIVER_CONFIG") << QString("unexpected=config") << false;
}

void Hdf5GuardTests::ambientConfigurationIsRejectedWithoutMutation()
{
    QFETCH(QString, name);
    QFETCH(QString, value);
    QFETCH(bool, accepted);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const auto* item : AmbientNames) environment.remove(QString::fromLatin1(item));
    if (!name.isEmpty()) environment.insert(name, value);
    QProcess process;
    process.setProcessEnvironment(environment);
    process.start(QCoreApplication::applicationFilePath(), {"--guard-probe"});
    QVERIFY(process.waitForStarted(5000));
    const bool finished = process.waitForFinished(10000);
    if (!finished) { process.kill(); process.waitForFinished(5000); }
    QVERIFY(finished);
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
    QCOMPARE(process.readAllStandardOutput(), accepted ? QByteArray("READY;UNCHANGED") : QByteArray("REJECTED;UNCHANGED"));
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    if (application.arguments().contains("--guard-probe")) return Probe();
    Hdf5GuardTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "Hdf5GuardTests.moc"
