#include "model/Project.h"
#include "model/GridDataset.h"
#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "io/Hdf5Raster.h"
#include "io/AsyncGridLoader.h"
#include "ui/DomainBuilderWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/SimulationRunnerWidget.h"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
ModelDraft Draft(const QString& path, const RasterImportOptions& options)
{
    DomainBuilderWidget builder;
    ModelDraft draft;
    draft.domainPreparation = builder.draftState();
    draft.domainPreparation.insert("source_path", path);
    draft.domainPreparation.insert("horizontal_crs", "LOCAL_METRES");
    draft.domainPreparation.insert("vertical_datum", "MSL");
    draft.domainPreparation.insert("raster_import", options.toJson());
    return draft;
}
}

class RasterPipelineWorkflowTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void sourcePreviewProjectReopenAndUndoKeepInterpretation();
    void masksDoNotDependOnRegistrationOrAccidentalSentinels();
    void cropAndNormalizationAdmissionAreExplicit();
    void cliCannotDiscardImportSettings();
};

void RasterPipelineWorkflowTests::sourcePreviewProjectReopenAndUndoKeepInterpretation()
{
    QTemporaryDir root;
    const auto source = root.filePath("terrain.z");
    QVERIFY(Write(source, "-4 -3 -2 -1\n-4 -3 -2 -1\n0 1 2 3\n0 1 2 3\n"));
    RasterImportOptions options;
    options.verticalConvention = "positive_up"; options.registrationEnabled = true;
    options.xllCorner = 100; options.yllCorner = 200; options.cellSize = 2;
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY(project->setModelDraft(Draft(source, options), &error));
    MainWindow first(project, {}, nullptr, retirement_.coordinator()), second(project, {}, nullptr, retirement_.coordinator());
    first.domainBuilder_->findChild<QPushButton*>("domainPreviewSourceButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(project->gridDataset()->isLoaded(), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!first.gridLoader_, 10000);
    QCOMPARE(project->gridDataset()->value(0, 0), 4.0);
    QCOMPARE(project->gridDataset()->worldX(0), 101.0);
    QCOMPARE(project->gridDataset()->worldY(0), 207.0);
    QCOMPARE(project->gridDataset()->rasterImportOptions(), options);
    auto changed = project->modelDraft();
    auto down = options; down.verticalConvention = "positive_down";
    changed.domainPreparation.insert("raster_import", down.toJson());
    QVERIFY(project->setModelDraft(changed, &error));
    auto* launch = first.simRunner_->findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(!launch->isEnabled());
    QVERIFY(launch->toolTip().contains("interpretation"));
    QVERIFY(project->undo());
    QCOMPARE(project->rasterImportOptionsForPath(source), options);
    QVERIFY(!launch->toolTip().contains("interpretation"));
    const auto path = root.filePath("embedded.tsunamiproj");
    QVERIFY2(project->saveProject(path, ProjectStorageMode::Hdf5EmbeddedInputs, &error), qPrintable(error));
    QVERIFY(QFile::remove(source));
    Project restored;
    QVERIFY2(restored.loadProject(path, &error), qPrintable(error));
    QVERIFY(restored.gridDataset()->isLoaded());
    QCOMPARE(restored.gridDataset()->value(0, 0), 4.0);
    QCOMPARE(restored.gridDataset()->worldX(0), 101.0);
    QCOMPARE(restored.gridDataset()->rasterImportOptions(), options);
}

void RasterPipelineWorkflowTests::masksDoNotDependOnRegistrationOrAccidentalSentinels()
{
    QTemporaryDir root;
    const auto hdf = root.filePath("unregistered.h5");
    Hdf5RasterMetadata metadata;
    metadata.rows = 2; metadata.columns = 2;
    QVERIFY(Hdf5Raster::write(hdf, metadata, [](int row, int column, int count, double* values) {
        const double cells[]{1, -9999, 3, 4};
        for (int i = 0; i < count; ++i) values[i] = cells[row * 2 + column + i];
        return true;
    }));
    GridDataset grid;
    QString error;
    QVERIFY2(grid.loadFile(hdf, &error), qPrintable(error));
    QVERIFY(!grid.isGeoreferenced());
    QVERIFY(!grid.isValidCell(0, 1));
    QCOMPARE(grid.minValue(), 1.0);
    const auto z = root.filePath("valid-sentinel.z");
    QVERIFY(Write(z, "-9999 2\n3 4\n"));
    QVERIFY(grid.loadZ(z, &error));
    QVERIFY(grid.isValidCell(0, 0));
    QCOMPARE(grid.minValue(), -9999.0);
    QVERIFY(grid.saveHdf5(root.filePath("export.h5"), &error));
    GridDataset exported;
    QVERIFY(exported.loadFile(root.filePath("export.h5"), &error));
    QVERIFY(exported.isValidCell(0, 0));
    QCOMPARE(exported.value(0, 0), -9999.0);
}

void RasterPipelineWorkflowTests::cropAndNormalizationAdmissionAreExplicit()
{
    QTemporaryDir root;
    const auto path = root.filePath("masked.asc");
    QVERIFY(Write(path, "ncols 4\nnrows 4\nxllcorner 100\nyllcorner 200\ncellsize 2\nNODATA_value -9999\n"
        "-9999 -2 -2 -2\n-2 -2 -2 -2\n-2 -2 -2 -2\n-2 -2 -2 -2\n"));
    LocalDomainPreparationOptions options;
    options.inputPath = path; options.outputDirectory = root.filePath("rejected");
    options.horizontalCrs = "LOCAL_METRES"; options.verticalDatum = "MSL";
    QString manifest, error;
    QVERIFY(!LocalDomainPreparation::prepare(options, &manifest, &error));
    QVERIFY(error.contains("NODATA"));
    QVERIFY(!QFileInfo::exists(options.outputDirectory));
    options.outputDirectory = root.filePath("accepted");
    options.cropEnabled = true; options.cropRow = 1; options.cropRows = 3; options.cropColumns = 4;
    QVERIFY2(LocalDomainPreparation::prepare(options, &manifest, &error), qPrintable(error));
    QVERIFY2(PreparedDomain::load(manifest, &error).has_value(), qPrintable(error));
    const auto original = Read(manifest);
    auto json = QJsonDocument::fromJson(original).object();
    auto normalization = json.value("normalization").toObject();
    normalization.insert("xll_corner", 999.0);
    json.insert("normalization", normalization);
    QVERIFY(Write(manifest, QJsonDocument(json).toJson()));
    QVERIFY(!PreparedDomain::load(manifest, &error));
    QVERIFY(error.contains("normalization"));
    json = QJsonDocument::fromJson(original).object();
    normalization = json.value("normalization").toObject();
    normalization.insert("source_convention", "positive_down");
    json.insert("normalization", normalization);
    QVERIFY(Write(manifest, QJsonDocument(json).toJson()));
    QVERIFY(!PreparedDomain::load(manifest, &error));
    QVERIFY(error.contains("normalization"));
    QVERIFY(Write(manifest, original));
    json = QJsonDocument::fromJson(original).object();
    json.remove("normalization"); // Historical packages remain supported.
    QVERIFY(Write(manifest, QJsonDocument(json).toJson()));
    QVERIFY2(PreparedDomain::load(manifest, &error).has_value(), qPrintable(error));
}

void RasterPipelineWorkflowTests::cliCannotDiscardImportSettings()
{
    QTemporaryDir root;
    const auto path = root.filePath("source.z");
    QVERIFY(Write(path, "1 2\n3 4\n"));
    RasterImportOptions options; options.verticalConvention = "positive_up";
    SimulationRunnerWidget runner;
    auto profile = runner.runProfile(); profile.engine = RunEngine::CommandLine;
    runner.setRunProfile(profile);
    runner.setInputPaths({}, path);
    runner.setModelDraft(Draft(path, options));
    auto* launch = runner.findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(!launch->isEnabled());
    QVERIFY(launch->toolTip().contains("canonical"));
    runner.launch();
    QVERIFY(!runner.hasActiveRun());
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
    QCoreApplication::setApplicationName("RasterPipeline-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    RasterPipelineWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "RasterPipelineWorkflowTests.moc"
