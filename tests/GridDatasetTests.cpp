#include "io/AsyncGridLoader.h"
#include "model/GridDataset.h"
#include "io/Hdf5Raster.h"

#include <QFile>
#include <QDir>
#include <QElapsedTimer>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <algorithm>
#include <utility>

namespace {

const QByteArray ascHeader =
    "ncols 2\nnrows 2\nxllcorner 10\nyllcorner 20\ncellsize 0.5\nNODATA_value -9999\n";

QString writeGrid(const QTemporaryDir& directory, const QByteArray& contents,
                  const QString& filename = QStringLiteral("grid.txt"))
{
    const QString path = directory.filePath(filename);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size())
        return {};
    file.close();
    return path;
}

QByteArray largeGrid(bool asc, int rows = 256, int columns = 256)
{
    QByteArray contents;
    if (asc) {
        contents = "ncols " + QByteArray::number(columns) + "\nnrows " + QByteArray::number(rows) +
            "\nxllcorner 10\nyllcorner 20\ncellsize 0.5\nNODATA_value -9999\n";
    }
    const QByteArray row = QByteArray("-123.5 ").repeated(columns) + '\n';
    contents += row.repeated(rows);
    return contents;
}

} // namespace

class GridDatasetTests : public QObject
{
    Q_OBJECT

private slots:
    void ascPreservesDepthConventionAndMasksNoData();
    void allNoDataHasEmptyRange();
    void invalidInputPreservesOldGrid_data();
    void invalidInputPreservesOldGrid();
    void zLoadClearsGeoMetadata();
    void parsedTransferMovesStorage();
    void asyncUsesTheSameValidation_data();
    void asyncUsesTheSameValidation();
    void asyncHandlesClosedTarget();
    void deletingRunningLoaderWaitsWithoutLateCallback();
    void unicodePathsLoadSynchronouslyAndAsynchronously_data();
    void unicodePathsLoadSynchronouslyAndAsynchronously();
    void cancellingReadPreservesOldGrid_data();
    void cancellingReadPreservesOldGrid();
    void cancelledBeforeOpen();
    void asyncInterruptionStopsBeforePublishing();
    void cancelAfterWorkerExitPreventsPublication();
    void deletingLoaderCancelsAReadInProgress();
    void tokensAndRowsAcrossBufferBoundary();
    void hdf5RoundTripLoadsThroughAutoWorker();
    void immutableSnapshotSurvivesReplacementAndTransfer();
    void hdf5WrongQuantityPreservesOldGrid();
};

void GridDatasetTests::hdf5RoundTripLoadsThroughAutoWorker()
{
    QTemporaryDir root;
    const QString asc = writeGrid(root, ascHeader + "-10 -9999\n+2 -30\n", "source.asc");
    GridDataset source;
    QString error;
    QVERIFY(source.loadASC(asc, &error));
    const QString hdf5 = root.filePath(QString::fromUtf8("\xD1\x81\xD0\xB5\xD1\x82\xD0\xBA\xD0\xB0.h5"));
    QVERIFY2(source.saveHdf5(hdf5, &error), qPrintable(error));
    QVERIFY(QFile::remove(asc));
    GridDataset loaded;
    QVERIFY2(loaded.loadFile(hdf5, &error), qPrintable(error));
    QCOMPARE(loaded.value(0, 0), 10.0);
    QCOMPARE(loaded.value(1, 0), -2.0);
    QCOMPARE(loaded.nodataValue(), 9999.0);
    QCOMPARE(loaded.minValue(), -2.0);
    QCOMPARE(loaded.maxValue(), 30.0);
    QCOMPARE(loaded.worldX(1), 10.75);
    QCOMPARE(loaded.worldY(0), 20.75);
    GridDataset target;
    AsyncGridLoader worker(&target, hdf5, AsyncGridLoader::Auto);
    QSignalSpy finished(&worker, &AsyncGridLoader::loadFinished);
    worker.start();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QVERIFY(finished.front().front().toBool());
    QCOMPARE(target.value(0, 1), 9999.0);
    QCOMPARE(target.value(1, 1), 30.0);
}

void GridDatasetTests::immutableSnapshotSurvivesReplacementAndTransfer()
{
    QTemporaryDir root;
    GridDataset grid;
    QVERIFY(grid.loadZ(writeGrid(root, "1 2\n3 4\n", "first.z")));
    const auto snapshot = grid.sharedData();
    const double* original = snapshot->front().data();
    auto parsed = grid.takeParsedData();
    QVERIFY(!grid.isLoaded());
    QCOMPARE(snapshot->front().data(), original);
    QCOMPARE(snapshot->front().front(), 1.0);
    QCOMPARE(parsed.data.back().back(), 4.0);
    QVERIFY(parsed.data.front().data() != original);
    QVERIFY(grid.loadZ(writeGrid(root, "9 8\n7 6\n", "second.z")));
    QCOMPARE(grid.value(0, 0), 9.0);
    QCOMPARE(snapshot->front().front(), 1.0);
    grid.clear();
    QCOMPARE(snapshot->back().back(), 4.0);
}

void GridDatasetTests::hdf5WrongQuantityPreservesOldGrid()
{
    QTemporaryDir root;
    GridDataset grid;
    QVERIFY(grid.loadZ(writeGrid(root, "1 2\n3 4\n")));
    const double* original = grid.data().front().data();
    const QString path = root.filePath("scalar.h5");
    Hdf5RasterMetadata metadata;
    metadata.rows = 2; metadata.columns = 2; metadata.quantity = "water_surface_elevation";
    QVERIFY(Hdf5Raster::write(path, metadata, [](int, int, int count, double* values) { std::fill_n(values, count, 9.0); return true; }));
    QString error;
    QVERIFY(!grid.loadFile(path, &error));
    QVERIFY(error.contains("bathymetry_depth"));
    QCOMPARE(grid.data().front().data(), original);
    QCOMPARE(grid.value(1, 1), 4.0);
}

void GridDatasetTests::ascPreservesDepthConventionAndMasksNoData()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeGrid(directory, ascHeader + "-10 -9999\n+2 -30\n");
    QVERIFY(!path.isEmpty());
    GridDataset grid;
    QSignalSpy loaded(&grid, &GridDataset::dataLoaded);
    QString error = QStringLiteral("old error");
    QVERIFY2(grid.loadASC(path, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(grid.isLoaded());
    QCOMPARE(loaded.count(), 1);
    QCOMPARE(grid.rows(), 2);
    QCOMPARE(grid.cols(), 2);
    QCOMPARE(grid.value(0, 0), 10.0);
    QCOMPARE(grid.value(1, 0), -2.0);
    QCOMPARE(grid.nodataValue(), 9999.0);
    QCOMPARE(grid.value(0, 1), grid.nodataValue());
    QCOMPARE(grid.minValue(), -2.0);
    QCOMPARE(grid.maxValue(), 30.0);
    QCOMPARE(grid.worldX(1), 10.75);
    QCOMPARE(grid.worldY(0), 20.75);
}

void GridDatasetTests::allNoDataHasEmptyRange()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeGrid(directory, ascHeader + "-9999 -9999\n-9999 -9999\n");
    QVERIFY(!path.isEmpty());
    GridDataset grid;
    QString error;
    QVERIFY2(grid.loadASC(path, &error), qPrintable(error));
    QCOMPARE(grid.minValue(), 0.0);
    QCOMPARE(grid.maxValue(), 0.0);
}

void GridDatasetTests::invalidInputPreservesOldGrid_data()
{
    QTest::addColumn<bool>("asc");
    QTest::addColumn<QByteArray>("contents");
    QTest::newRow("asc-truncated") << true << (ascHeader + "1 2\n3\n");
    QTest::newRow("asc-extra-cell") << true << (ascHeader + "1 2\n3 4 5\n");
    QTest::newRow("asc-invalid-cell") << true << (ascHeader + "1 bad\n3 4\n");
    QTest::newRow("asc-invalid-suffix") << true << (ascHeader + "1 2.0xyz\n3 4\n");
    QTest::newRow("asc-double-sign") << true << (ascHeader + "1 +-2\n3 4\n");
    QTest::newRow("asc-nan") << true << (ascHeader + "1 NaN\n3 4\n");
    QTest::newRow("asc-infinity") << true << (ascHeader + "1 inf\n3 4\n");
    QTest::newRow("asc-overflow") << true << (ascHeader + "1 1e999\n3 4\n");
    QTest::newRow("asc-bad-header") << true << QByteArray("columns 2\nnrows 2\n");
    QTest::newRow("asc-zero-dimension") << true << QByteArray(ascHeader).replace("ncols 2", "ncols 0");
    QTest::newRow("asc-negative-dimension") << true << QByteArray(ascHeader).replace("nrows 2", "nrows -1");
    QTest::newRow("asc-dimension-overflow") << true << QByteArray(ascHeader).replace("nrows 2", "nrows 99999999999999999");
    QTest::newRow("asc-invalid-cellsize") << true << QByteArray(ascHeader).replace("cellsize 0.5", "cellsize 0");
    QTest::newRow("asc-invalid-origin") << true << QByteArray(ascHeader).replace("xllcorner 10", "xllcorner nan");
    QTest::newRow("asc-coordinate-overflow") << true << QByteArray(ascHeader)
        .replace("xllcorner 10", "xllcorner 1e308").replace("cellsize 0.5", "cellsize 1e308");
    QTest::newRow("z-empty") << false << QByteArray("\n  \n");
    QTest::newRow("z-short-row") << false << QByteArray("1 2\n3\n");
    QTest::newRow("z-long-row") << false << QByteArray("1 2\n3 4 5\n");
    QTest::newRow("z-text-row") << false << QByteArray("1 2\nbad\n3 4\n");
    QTest::newRow("z-numeric-prefix") << false << QByteArray("1 2junk\n3 4\n");
    QTest::newRow("z-infinity") << false << QByteArray("1 2\n3 inf\n");
}

void GridDatasetTests::invalidInputPreservesOldGrid()
{
    QFETCH(bool, asc);
    QFETCH(QByteArray, contents);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString original = writeGrid(directory, ascHeader + "-10 -9999\n2 -30\n",
                                       QStringLiteral("original.asc"));
    const QString invalid = writeGrid(directory, contents);
    QVERIFY(!original.isEmpty());
    QVERIFY(!invalid.isEmpty());
    GridDataset grid;
    QVERIFY(grid.loadASC(original));
    const double* storedRow = grid.data().front().data();
    QSignalSpy loaded(&grid, &GridDataset::dataLoaded);
    QString error;
    QVERIFY(!(asc ? grid.loadASC(invalid, &error) : grid.loadZ(invalid, &error)));
    QVERIFY(!error.isEmpty());
    QCOMPARE(loaded.count(), 0);
    QVERIFY(grid.isLoaded());
    QVERIFY(grid.data().front().data() == storedRow);
    QCOMPARE(grid.rows(), 2);
    QCOMPARE(grid.cols(), 2);
    QCOMPARE(grid.value(0, 0), 10.0);
    QCOMPARE(grid.minValue(), -2.0);
    QCOMPARE(grid.maxValue(), 30.0);
    QVERIFY(grid.isGeoreferenced());
    QCOMPARE(grid.xllCorner(), 10.0);
    QCOMPARE(grid.nodataValue(), 9999.0);
}

void GridDatasetTests::zLoadClearsGeoMetadata()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString asc = writeGrid(directory, ascHeader + "1 2\n3 4\n", QStringLiteral("grid.asc"));
    const QString z = writeGrid(directory, "\n 1 -2  \n\n 3 +4\n");
    QVERIFY(!asc.isEmpty());
    QVERIFY(!z.isEmpty());
    GridDataset grid;
    QVERIFY(grid.loadASC(asc));
    QString error;
    QVERIFY2(grid.loadZ(z, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(!grid.isGeoreferenced());
    QCOMPARE(grid.xllCorner(), 0.0);
    QCOMPARE(grid.yllCorner(), 0.0);
    QCOMPARE(grid.cellSize(), 0.0);
    QCOMPARE(grid.value(0, 1), -2.0);
    QCOMPARE(grid.minValue(), -2.0);
    QCOMPARE(grid.maxValue(), 4.0);
}

void GridDatasetTests::parsedTransferMovesStorage()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeGrid(directory, ascHeader + "-10 -9999\n2 -30\n");
    QVERIFY(!path.isEmpty());
    GridDataset staged;
    QVERIFY(staged.loadASC(path));
    const double* storedRow = staged.data().front().data();
    auto parsed = staged.takeParsedData();
    QVERIFY(!staged.isLoaded());
    QCOMPARE(staged.rows(), 0);
    QVERIFY(staged.data().empty());
    QVERIFY(parsed.data.front().data() == storedRow);
    GridDataset target;
    QSignalSpy loaded(&target, &GridDataset::dataLoaded);
    target.applyParsedData(std::move(parsed));
    QVERIFY(target.data().front().data() == storedRow);
    QCOMPARE(target.value(0, 1), target.nodataValue());
    QCOMPARE(target.maxValue(), 30.0);
    QCOMPARE(loaded.count(), 1);
}

void GridDatasetTests::asyncUsesTheSameValidation_data()
{
    QTest::addColumn<bool>("asc");
    QTest::addColumn<QByteArray>("contents");
    QTest::addColumn<bool>("valid");
    QTest::newRow("asc-nodata") << true << (ascHeader + "-10 -9999\n2 -30\n") << true;
    QTest::newRow("asc-truncated") << true << (ascHeader + "1 2\n3\n") << false;
    QTest::newRow("z-valid") << false << QByteArray("1 -2\n3 4\n") << true;
    QTest::newRow("z-malformed") << false << QByteArray("1 2junk\n3 4\n") << false;
    QTest::newRow("z-ragged") << false << QByteArray("1 2\n3\n") << false;
}

void GridDatasetTests::asyncUsesTheSameValidation()
{
    QFETCH(bool, asc);
    QFETCH(QByteArray, contents);
    QFETCH(bool, valid);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeGrid(directory, contents);
    const QString original = writeGrid(directory, "101 102\n103 104\n", QStringLiteral("old.z"));
    QVERIFY(!path.isEmpty());
    QVERIFY(!original.isEmpty());
    GridDataset direct;
    QString directError;
    QCOMPARE(asc ? direct.loadASC(path, &directError) : direct.loadZ(path, &directError), valid);

    GridDataset target;
    QVERIFY(target.loadZ(original));
    AsyncGridLoader loader(&target, path, asc ? AsyncGridLoader::ASC : AsyncGridLoader::Z);
    QSignalSpy finished(&loader, &AsyncGridLoader::loadFinished);
    QSignalSpy loaded(&target, &GridDataset::dataLoaded);
    bool appliedOnOwningThread = false;
    connect(&target, &GridDataset::dataLoaded, &target, [&]() {
        appliedOnOwningThread = QThread::currentThread() == target.thread();
    }, Qt::DirectConnection);
    loader.start();
    QVERIFY(finished.wait(5000));
    QVERIFY(loader.wait(5000));
    QCOMPARE(finished.count(), 1);
    QCOMPARE(finished.front().front().toBool(), valid);
    QCOMPARE(loader.errorString(), directError);
    QCOMPARE(loaded.count(), valid ? 1 : 0);
    if (valid) {
        QVERIFY(appliedOnOwningThread);
        QCOMPARE(target.value(0, 0), direct.value(0, 0));
        QCOMPARE(target.value(0, 1), direct.value(0, 1));
        QCOMPARE(target.nodataValue(), direct.nodataValue());
        QCOMPARE(target.minValue(), direct.minValue());
        QCOMPARE(target.maxValue(), direct.maxValue());
    } else {
        QCOMPARE(target.value(0, 0), 101.0);
        QVERIFY(!target.isGeoreferenced());
    }
}

void GridDatasetTests::asyncHandlesClosedTarget()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeGrid(directory, "1 2\n3 4\n");
    QVERIFY(!path.isEmpty());
    auto* target = new GridDataset;
    AsyncGridLoader loader(target, path, AsyncGridLoader::Z);
    delete target;
    QSignalSpy finished(&loader, &AsyncGridLoader::loadFinished);
    loader.start();
    QVERIFY(finished.wait(5000));
    QVERIFY(loader.wait(5000));
    QCOMPARE(finished.front().front().toBool(), false);
    QVERIFY(!loader.errorString().isEmpty());
}

void GridDatasetTests::deletingRunningLoaderWaitsWithoutLateCallback()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeGrid(directory, "1 2\n3 4\n");
    QVERIFY(!path.isEmpty());
    QSemaphore started;
    QSemaphore mayRead;
    std::atomic_bool exited{false};
    GridDataset target;
    QObject observer;
    int callbacks = 0;

    class GatedLoader final : public AsyncGridLoader
    {
    public:
        GatedLoader(GridDataset* dataset, const QString& file, QSemaphore& entered,
                    QSemaphore& gate, std::atomic_bool& exited)
            : AsyncGridLoader(dataset, file, Z), entered_(entered), gate_(gate), exited_(exited)
        {
        }
        ~GatedLoader() override { gate_.release(); }
    protected:
        void run() override
        {
            // The gates outlive this object. Keep local pointers so the worker
            // does not read derived members after its destructor releases it.
            auto* const entered = &entered_;
            auto* const gate = &gate_;
            auto* const exited = &exited_;
            entered->release();
            gate->acquire();
            AsyncGridLoader::run();
            exited->store(true);
        }
    private:
        QSemaphore& entered_;
        QSemaphore& gate_;
        std::atomic_bool& exited_;
    };

    auto* loader = new GatedLoader(&target, path, started, mayRead, exited);
    connect(loader, &AsyncGridLoader::loadFinished, &observer, [&](bool) { ++callbacks; });
    loader->start();
    const bool entered = started.tryAcquire(1, 5000);
    const bool runningWhenDeleted = loader->isRunning();
    delete loader;
    QVERIFY(entered);
    QVERIFY(runningWhenDeleted);
    QVERIFY(exited.load());
    QCoreApplication::processEvents();
    QCOMPARE(callbacks, 0);
    QVERIFY(!target.isLoaded());
}

void GridDatasetTests::unicodePathsLoadSynchronouslyAndAsynchronously_data()
{
    QTest::addColumn<bool>("asc");
    QTest::newRow("unicode-asc") << true;
    QTest::newRow("unicode-z") << false;
}

void GridDatasetTests::unicodePathsLoadSynchronouslyAndAsynchronously()
{
    QFETCH(bool, asc);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString folder = QStringLiteral("\u0411\u0430\u0442\u0438\u043c\u0435\u0442\u0440\u0438\u044f \u6d77");
    QVERIFY(QDir().mkpath(directory.filePath(folder)));
    const QByteArray contents = (asc ? ascHeader : QByteArray{}) + "-10 -20\n+2 -30\n";
    const QString path = writeGrid(directory, contents,
        folder + QStringLiteral("/\u0441\u0435\u0442\u043a\u0430 \u6d77") + (asc ? ".asc" : ".z"));
    QVERIFY(!path.isEmpty());
    GridDataset direct;
    QString error;
    QVERIFY2(asc ? direct.loadASC(path, &error) : direct.loadZ(path, &error), qPrintable(error));
    QCOMPARE(direct.value(0, 0), asc ? 10.0 : -10.0);
    GridDataset asynchronous;
    AsyncGridLoader loader(&asynchronous, path, asc ? AsyncGridLoader::ASC : AsyncGridLoader::Z);
    QSignalSpy finished(&loader, &AsyncGridLoader::loadFinished);
    loader.start();
    QVERIFY(finished.wait(5000));
    QVERIFY(loader.wait(5000));
    QVERIFY2(finished.front().front().toBool(), qPrintable(loader.errorString()));
    QCOMPARE(asynchronous.rows(), direct.rows());
    QCOMPARE(asynchronous.cols(), direct.cols());
    QCOMPARE(asynchronous.value(0, 0), direct.value(0, 0));
    QCOMPARE(asynchronous.minValue(), direct.minValue());
    QCOMPARE(asynchronous.maxValue(), direct.maxValue());
}

void GridDatasetTests::cancellingReadPreservesOldGrid_data()
{
    QTest::addColumn<bool>("asc");
    QTest::addColumn<bool>("singleRow");
    QTest::newRow("asc-many-rows") << true << false;
    QTest::newRow("z-many-rows") << false << false;
    QTest::newRow("asc-one-long-row") << true << true;
    QTest::newRow("z-one-long-row") << false << true;
}

void GridDatasetTests::cancellingReadPreservesOldGrid()
{
    QFETCH(bool, asc);
    QFETCH(bool, singleRow);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString original = writeGrid(directory, "101 102\n103 104\n", QStringLiteral("old.z"));
    const QByteArray contents = singleRow ? largeGrid(asc, 1, 65536) : largeGrid(asc);
    const QString path = writeGrid(directory, contents);
    QVERIFY(!path.isEmpty());
    QVERIFY(!original.isEmpty());
    GridDataset grid;
    QVERIFY(grid.loadZ(original));
    const double* storedRow = grid.data().front().data();
    QSignalSpy loaded(&grid, &GridDataset::dataLoaded);
    bool cancelled = false;
    QList<qint64> progress;
    GridDataset::LoadCallbacks callbacks;
    callbacks.isCancelled = [&]() { return cancelled; };
    callbacks.progress = [&](qint64 bytesRead, qint64 totalBytes) {
        QCOMPARE(totalBytes, static_cast<qint64>(contents.size()));
        progress.push_back(bytesRead);
        if (bytesRead >= 2 * 64 * 1024) cancelled = true;
    };
    QString error;
    QVERIFY(!(asc ? grid.loadASC(path, &error, callbacks) : grid.loadZ(path, &error, callbacks)));
    QVERIFY(error.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive));
    QVERIFY(cancelled);
    QVERIFY(progress.size() >= 3);
    QCOMPARE(progress.front(), qint64{0});
    QVERIFY(progress.back() < contents.size());
    for (qsizetype index = 1; index < progress.size(); ++index) {
        QVERIFY(progress[index] >= progress[index - 1]);
        QVERIFY(progress[index] - progress[index - 1] <= 64 * 1024);
    }
    QCOMPARE(loaded.count(), 0);
    QVERIFY(grid.data().front().data() == storedRow);
    QCOMPARE(grid.value(0, 0), 101.0);
    QCOMPARE(grid.maxValue(), 104.0);
}

void GridDatasetTests::cancelledBeforeOpen()
{
    GridDataset grid;
    GridDataset::LoadCallbacks callbacks;
    callbacks.isCancelled = []() { return true; };
    QString error;
    QVERIFY(!grid.loadASC(QStringLiteral("missing.asc"), &error, callbacks));
    QVERIFY(error.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive));
    QVERIFY(!grid.loadZ(QStringLiteral("missing.z"), &error, callbacks));
    QVERIFY(error.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive));
    QVERIFY(!grid.isLoaded());
}

void GridDatasetTests::asyncInterruptionStopsBeforePublishing()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeGrid(directory, largeGrid(true));
    const QString original = writeGrid(directory, "101 102\n103 104\n", QStringLiteral("old.z"));
    QVERIFY(!path.isEmpty());
    QVERIFY(!original.isEmpty());
    GridDataset target;
    QVERIFY(target.loadZ(original));
    const double* storedRow = target.data().front().data();
    AsyncGridLoader loader(&target, path, AsyncGridLoader::ASC);
    QSignalSpy loaded(&target, &GridDataset::dataLoaded);
    QSignalSpy finished(&loader, &AsyncGridLoader::loadFinished);
    std::atomic_bool interruptedDuringRead{false};
    connect(&loader, &AsyncGridLoader::loadProgressBytes, &loader,
            [&](qint64 bytesRead, qint64 totalBytes) {
        if (bytesRead > 0 && bytesRead < totalBytes) {
            interruptedDuringRead.store(true);
            loader.requestInterruption();
        }
    }, Qt::DirectConnection);
    loader.start();
    QVERIFY(finished.wait(5000));
    QVERIFY(loader.wait(5000));
    QVERIFY(interruptedDuringRead.load());
    QVERIFY(!finished.front().front().toBool());
    QVERIFY(loader.errorString().contains(QStringLiteral("cancelled"), Qt::CaseInsensitive));
    QCOMPARE(loaded.count(), 0);
    QVERIFY(target.data().front().data() == storedRow);
    QCOMPARE(target.value(0, 0), 101.0);
}

void GridDatasetTests::cancelAfterWorkerExitPreventsPublication()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = writeGrid(directory, "1 2\n3 4\n");
    QVERIFY(!path.isEmpty());
    GridDataset target;
    AsyncGridLoader loader(&target, path, AsyncGridLoader::Z);
    QSignalSpy finished(&loader, &AsyncGridLoader::loadFinished);
    loader.start();
    QVERIFY(loader.wait(5000)); // Publication remains queued on this thread.
    loader.cancel();
    QVERIFY(finished.wait(5000));
    QVERIFY(!finished.front().front().toBool());
    QVERIFY(loader.errorString().contains(QStringLiteral("cancelled"), Qt::CaseInsensitive));
    QVERIFY(!target.isLoaded());
}

void GridDatasetTests::deletingLoaderCancelsAReadInProgress()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QByteArray contents = largeGrid(false, 1024, 256);
    const QString path = writeGrid(directory, contents);
    QVERIFY(!path.isEmpty());
    QSemaphore startedReading;
    QSemaphore resumeReading;
    GridDataset target;
    QObject observer;
    std::atomic<qint64> observedBytes{0};
    int callbacks = 0;
    class ReleasingLoader final : public AsyncGridLoader
    {
    public:
        ReleasingLoader(GridDataset* dataset, const QString& file, QSemaphore& gate)
            : AsyncGridLoader(dataset, file, Z), gate_(gate) {}
        ~ReleasingLoader() override { gate_.release(); }
    private:
        QSemaphore& gate_;
    };
    auto* loader = new ReleasingLoader(&target, path, resumeReading);
    connect(loader, &AsyncGridLoader::loadFinished, &observer, [&](bool) { ++callbacks; });
    connect(loader, &AsyncGridLoader::loadProgressBytes, &observer,
            [&](qint64 bytesRead, qint64) {
        if (bytesRead > 0 && observedBytes.exchange(bytesRead) == 0) {
            startedReading.release();
            resumeReading.acquire();
        }
    }, Qt::DirectConnection);
    loader->start();
    const bool reading = startedReading.tryAcquire(1, 5000);
    QElapsedTimer elapsed;
    elapsed.start();
    delete loader;
    QVERIFY(reading);
    QVERIFY(elapsed.elapsed() < 2000);
    QVERIFY(observedBytes.load() < contents.size());
    QCoreApplication::processEvents();
    QCOMPARE(callbacks, 0);
    QVERIFY(!target.isLoaded());
}

void GridDatasetTests::tokensAndRowsAcrossBufferBoundary()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString asc = writeGrid(directory,
        ascHeader + QByteArray(65536 - ascHeader.size() - 2, ' ') + "-12.5 2\n3 4\n",
        QStringLiteral("boundary.asc"));
    const QString z = writeGrid(directory, QByteArray(65534, ' ') + "1\r\n2\n");
    QVERIFY(!asc.isEmpty());
    QVERIFY(!z.isEmpty());
    GridDataset grid;
    QString error;
    QVERIFY2(grid.loadASC(asc, &error), qPrintable(error));
    QCOMPARE(grid.value(0, 0), 12.5);
    QVERIFY2(grid.loadZ(z, &error), qPrintable(error));
    QCOMPARE(grid.rows(), 2);
    QCOMPARE(grid.cols(), 1);
    QCOMPARE(grid.value(1, 0), 2.0);
}

QTEST_GUILESS_MAIN(GridDatasetTests)
#include "GridDatasetTests.moc"
