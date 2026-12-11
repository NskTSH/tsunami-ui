#include "io/Hdf5Raster.h"
#include "model/GridDataset.h"
#include "model/Project.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }

QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }

const QByteArray Grid = "ncols 2\nnrows 2\nxllcorner 10\nyllcorner 20\ncellsize 5\nNODATA_value -9999\n-4 -9999\n2 -1\n";
}

class Hdf5WorkflowTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void gridExportImportAndEmbeddedProjectSurviveOriginalRemoval();
    void exportKeepsItsImmutableRowsWhileLiveGridChanges();
    void cancellingExportPreservesDestinationAndLiveGrid();
    void unavailableGridCannotBeExported();
};

void Hdf5WorkflowTests::gridExportImportAndEmbeddedProjectSurviveOriginalRemoval()
{
    QTemporaryDir root;
    QVERIFY(QDir().mkpath(root.filePath("moved")));
    const QString asc = root.filePath("terrain.asc");
    const QString raster = root.filePath(QString::fromUtf8("\xD1\x80\xD0\xB5\xD0\xBB\xD1\x8C\xD0\xB5\xD1\x84.h5"));
    QVERIFY(Write(asc, Grid));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->gridDataset()->loadASC(asc));
    project->setBathymetryPath(asc);
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    QVERIFY(window.findChild<QAction*>("exportBathymetryHdf5Action"));
    QString error;
    QVERIFY2(window.exportBathymetryHdf5(raster, &error), qPrintable(error));
    QCOMPARE(project->bathymetryPath(), asc); // Export does not silently change solver inputs.
    QVERIFY(Hdf5Raster::isHdf5File(raster));
    project->gridDataset()->clear();
    window.loadBathymetry(raster);
    // The grid is filled first; its source path is committed after it.
    QTRY_VERIFY_WITH_TIMEOUT(project->gridDataset()->isLoaded() && project->bathymetryPath() == raster, 10000);
    QCOMPARE(project->gridDataset()->value(0, 0), 4.0);
    QCOMPARE(project->gridDataset()->value(1, 0), -2.0);
    const QString original = root.filePath("portable.tsunamiproj");
    QVERIFY2(project->saveProject(original, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    const QString moved = root.filePath("moved/portable.tsunamiproj");
    QVERIFY(QFile::rename(original, moved));
    QVERIFY(QFile::remove(asc));
    QVERIFY(QFile::remove(raster));
    Project reopened;
    QVERIFY2(reopened.loadProject(moved, &error), qPrintable(error));
    QCOMPARE(reopened.storageMode(), ProjectStorageMode::Hdf5EmbeddedAll);
    QVERIFY(reopened.gridDataset()->isLoaded());
    QCOMPARE(reopened.gridDataset()->value(0, 0), 4.0);
    QCOMPARE(reopened.gridDataset()->value(0, 1), 9999.0);
    QCOMPARE(reopened.gridDataset()->worldX(1), 17.5);
    QCOMPARE(reopened.gridDataset()->worldY(0), 27.5);
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_HDF5_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        const QString retained = QDir(evidence).filePath("example-hdf5-grid-project.tsunamiproj");
        QVERIFY(!QFileInfo::exists(retained));
        QVERIFY(QFile::copy(moved, retained));
    }
}

void Hdf5WorkflowTests::exportKeepsItsImmutableRowsWhileLiveGridChanges()
{
    QTemporaryDir root;
    const QString asc = root.filePath("first.asc");
    const QString z = root.filePath("replacement.z");
    const QString raster = root.filePath("snapshot.h5");
    QVERIFY(Write(asc, Grid));
    QVERIFY(Write(z, "99 98\n97 96\n"));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->gridDataset()->loadASC(asc));
    project->setBathymetryPath(asc);
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    bool changed = false;
    QTimer::singleShot(0, &window, [&] {
        changed = project->gridDataset()->loadZ(z);
    });
    QString error;
    QVERIFY2(window.exportBathymetryHdf5(raster, &error), qPrintable(error));
    QVERIFY(changed);
    QCOMPARE(project->gridDataset()->value(0, 0), 99.0);
    Hdf5RasterData exported;
    QVERIFY2(Hdf5Raster::read(raster, exported, &error), qPrintable(error));
    QCOMPARE(exported.values, (std::vector<double>{4, 9999, -2, 1}));
    QVERIFY(exported.metadata.georeferenced);
    QCOMPARE(exported.metadata.cellSize, 5.0);
}

void Hdf5WorkflowTests::cancellingExportPreservesDestinationAndLiveGrid()
{
    QTemporaryDir root;
    const QString destination = root.filePath("kept.h5");
    QVERIFY(Write(destination, "original destination"));
    auto project = QSharedPointer<Project>::create();
    GridDataset::ParsedGrid parsed;
    parsed.rows = 512; parsed.cols = 8192;
    parsed.data.resize(static_cast<std::size_t>(parsed.rows), std::vector<double>(static_cast<std::size_t>(parsed.cols), 3.0));
    project->gridDataset()->applyParsedData(std::move(parsed));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    bool requested = false;
    QTimer cancel;
    connect(&cancel, &QTimer::timeout, &window, [&] {
        if (auto* progress = window.findChild<QProgressDialog*>("hdf5RasterExportProgress")) {
            if (auto* button = progress->findChild<QPushButton*>()) {
                requested = true;
                button->click();
                cancel.stop();
            }
        }
    });
    cancel.start(0);
    QString error;
    bool cancelled = false;
    QVERIFY(!window.exportBathymetryHdf5(destination, &error, &cancelled));
    QVERIFY(requested);
    QVERIFY(cancelled);
    QCOMPARE(Read(destination), QByteArray("original destination"));
    QCOMPARE(project->gridDataset()->value(0, 0), 3.0);
    QVERIFY(project->gridDataset()->isLoaded());
}

void Hdf5WorkflowTests::unavailableGridCannotBeExported()
{
    QTemporaryDir root;
    MainWindow window({}, {}, nullptr, retirement_.coordinator());
    QString error;
    const QString destination = root.filePath("absent.h5");
    QVERIFY(!window.exportBathymetryHdf5(destination, &error));
    QVERIFY(error.contains("Load a bathymetry"));
    QVERIFY(!QFileInfo::exists(destination));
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
    QCoreApplication::setApplicationName("Hdf5Workflow-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    Hdf5WorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "Hdf5WorkflowTests.moc"
