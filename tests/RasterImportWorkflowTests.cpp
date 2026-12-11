#include "ui/DomainBuilderWidget.h"
#include "model/Project.h"
#include "model/RasterSource.h"
#include "model/ScenarioDocument.h"
#include "io/Hdf5Raster.h"
#include "UiRetirementTestOwner.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <algorithm>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray ZGrid(double depth = 10)
{
    return (QByteArray::number(depth) + ' ').repeated(8).append('\n').repeated(8);
}

QJsonObject Configure(DomainBuilderWidget& builder, const QString& source, const QString& destination,
                      const RasterImportOptions* options = nullptr)
{
    auto state = builder.draftState();
    state.insert("source_path", source);
    state.insert("output_directory", destination);
    state.insert("horizontal_crs", "LOCAL_METRES");
    state.insert("vertical_datum", "MSL");
    state.insert("build_mesh", true);
    if (options) state.insert("raster_import", options->toJson());
    return state;
}

bool HdfGrid(const QString& path, QString* error)
{
    Hdf5RasterMetadata metadata;
    metadata.rows = metadata.columns = 8;
    metadata.georeferenced = true;
    metadata.xllCorner = 100; metadata.yllCorner = 200; metadata.cellSize = 10;
    return Hdf5Raster::write(path, metadata, [](int, int, int count, double* output) {
        std::fill_n(output, count, 10.0);
        return true;
    }, error);
}
}

class RasterImportWorkflowTests : public QObject
{
    Q_OBJECT
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
    void oldDraftAbsenceKeepsExactSnapshot();
    void exactSourceOptionsSaveOpenUndoAndPreview();
    void sourceControlsPublishValidSettings();
    void malformedOptionsAndIncompleteNumbersAreTransactional();
    void prepareSourceAndSaveScenario_data();
    void prepareSourceAndSaveScenario();
    void changingImportSettingsInvalidatesPreparedArtifact();
    void missingZRegistrationAndConflictingHdfConventionFail();
};

void RasterImportWorkflowTests::oldDraftAbsenceKeepsExactSnapshot()
{
    Project project;
    DomainBuilderWidget builder;
    const auto oldState = builder.draftState();
    QVERIFY(!oldState.contains("raster_import"));
    auto model = project.modelDraft();
    model.domainPreparation = oldState;
    QString error;
    QVERIFY2(project.setModelDraft(model, &error), qPrintable(error));
    const auto fingerprint = project.modelDraft().fingerprint();
    builder.setProject(&project);
    QCOMPARE(builder.draftState(), oldState);
    RasterImportOptions actual;
    QVERIFY2(builder.rasterImportOptions(actual, &error), qPrintable(error));
    QVERIFY(actual == RasterImportOptions{});
    QVERIFY(!builder.hasPendingDraft());
    QVERIFY(builder.commitPendingDraft(&error));
    QCOMPARE(project.modelDraft().fingerprint(), fingerprint);
}

void RasterImportWorkflowTests::exactSourceOptionsSaveOpenUndoAndPreview()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("survey.z");
    QVERIFY(Write(source, ZGrid()));
    Project project;
    DomainBuilderWidget builder, sibling;
    builder.setProject(&project);
    sibling.setProject(&project);
    QString error;
    const auto oldState = Configure(builder, source, temporary.filePath("prepared"));
    QVERIFY2(builder.setDraftState(oldState, &error), qPrintable(error));
    QVERIFY2(builder.commitPendingDraft(&error), qPrintable(error));
    RasterImportOptions options;
    options.verticalConvention = "positive_down";
    options.registrationEnabled = true;
    options.xllCorner = 123.12345678901234;
    options.yllCorner = 789.9876543210987;
    options.cellSize = 0.12345678901234567;
    options.noDataEnabled = true;
    options.noDataValue = -9876.123456789012;
    const auto state = Configure(builder, source, temporary.filePath("prepared"), &options);
    QVERIFY2(builder.setDraftState(state, &error), qPrintable(error));
    QVERIFY2(builder.commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(sibling.draftState(), state);
    QCOMPARE(builder.findChild<QLineEdit*>("domainSourceCellSize")->text(), QString::number(options.cellSize, 'g', 17));
    QVERIFY(project.undo());
    QCOMPARE(builder.draftState(), oldState);
    QVERIFY(!builder.draftState().contains("raster_import"));
    QVERIFY(project.redo());
    QCOMPARE(builder.draftState(), state);
    int previews = 0;
    RasterImportOptions previewOptions;
    QString previewPath;
    connect(&builder, &DomainBuilderWidget::sourcePreviewRequested, this,
        [&](QString path, RasterImportOptions import) { ++previews; previewPath = path; previewOptions = import; });
    builder.findChild<QPushButton*>("domainPreviewSourceButton")->click();
    QCOMPARE(previews, 1);
    QCOMPARE(previewPath, source);
    QVERIFY(previewOptions == options);
    const auto destination = temporary.filePath("source-options.tsunamiproj");
    QVERIFY2(project.saveProject(destination, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(destination, &error, true), qPrintable(error));
    DomainBuilderWidget restored;
    restored.setProject(&reopened);
    QCOMPARE(restored.draftState(), state);
    RasterImportOptions restoredOptions;
    QVERIFY(restored.rasterImportOptions(restoredOptions, &error));
    QVERIFY(restoredOptions == options);
    QVERIFY(!restored.hasPendingDraft());
}

void RasterImportWorkflowTests::sourceControlsPublishValidSettings()
{
    Project project;
    DomainBuilderWidget builder, sibling;
    builder.setProject(&project);
    sibling.setProject(&project);
    auto* registration = builder.findChild<QCheckBox*>("domainSourceRegistrationEnabled");
    QVERIFY(!builder.findChild<QLineEdit*>("domainSourceCellSize")->isEnabled());
    registration->setChecked(true);
    QVERIFY(builder.findChild<QLineEdit*>("domainSourceCellSize")->isEnabled());
    builder.findChild<QLineEdit*>("domainSourceXllCorner")->setText("100.12345678901234");
    builder.findChild<QLineEdit*>("domainSourceYllCorner")->setText("-200.12345678901235");
    builder.findChild<QLineEdit*>("domainSourceCellSize")->setText("2.5");
    auto* convention = builder.findChild<QComboBox*>("domainSourceVerticalConvention");
    convention->setCurrentIndex(convention->findData("positive_up"));
    builder.findChild<QCheckBox*>("domainSourceNoDataEnabled")->setChecked(true);
    builder.findChild<QLineEdit*>("domainSourceNoDataValue")->setText("-1234.5");
    QString error;
    QVERIFY2(builder.commitPendingDraft(&error), qPrintable(error));
    RasterImportOptions options;
    QVERIFY(builder.rasterImportOptions(options, &error));
    QCOMPARE(options.verticalConvention, QStringLiteral("positive_up"));
    QCOMPARE(options.xllCorner, 100.12345678901234);
    QCOMPARE(options.yllCorner, -200.12345678901235);
    QCOMPARE(options.cellSize, 2.5);
    QVERIFY(options.registrationEnabled && options.noDataEnabled);
    QCOMPARE(options.noDataValue, -1234.5);
    QCOMPARE(project.modelDraft().domainPreparation.value("raster_import").toObject(), options.toJson());
    QCOMPARE(sibling.draftState(), builder.draftState());
}

void RasterImportWorkflowTests::malformedOptionsAndIncompleteNumbersAreTransactional()
{
    Project project;
    DomainBuilderWidget builder;
    builder.setProject(&project);
    const auto initial = builder.draftState();
    auto invalid = RasterImportOptions{}.toJson();
    invalid.insert("unexpected", true);
    auto state = initial;
    state.insert("raster_import", invalid);
    QString error;
    QVERIFY(!builder.setDraftState(state, &error));
    QCOMPARE(builder.draftState(), initial);
    state.insert("raster_import", QJsonArray{});
    QVERIFY(!builder.setDraftState(state, &error));
    QCOMPARE(builder.draftState(), initial);
    builder.findChild<QCheckBox*>("domainSourceRegistrationEnabled")->setChecked(true);
    const auto shared = project.modelDraft();
    auto* cell = builder.findChild<QLineEdit*>("domainSourceCellSize");
    cell->setText("1e");
    QVERIFY(builder.hasPendingDraft());
    QVERIFY(!builder.commitPendingDraft(&error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(cell->text(), QStringLiteral("1e"));
    QCOMPARE(project.modelDraft(), shared);
    builder.discardPendingDraft();
    QCOMPARE(cell->text(), QStringLiteral("1"));
    QVERIFY(!builder.hasPendingDraft());
}

void RasterImportWorkflowTests::prepareSourceAndSaveScenario_data()
{
    QTest::addColumn<QString>("format");
    QTest::newRow("registered-z-depth") << QStringLiteral("z");
    QTest::newRow("registered-hdf5-depth") << QStringLiteral("hdf5");
}

void RasterImportWorkflowTests::prepareSourceAndSaveScenario()
{
    QFETCH(QString, format);
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("source." + format);
    QString error;
    RasterImportOptions options;
    if (format == "z") {
        QVERIFY(Write(source, ZGrid()));
        options.registrationEnabled = true;
        options.xllCorner = 100; options.yllCorner = 200; options.cellSize = 10;
    } else {
        QVERIFY2(HdfGrid(source, &error), qPrintable(error));
    }
    const auto projectOwner = QSharedPointer<Project>::create();
    QVERIFY2(retirement_.installProject(projectOwner, &error), qPrintable(error));
    Project& project = *projectOwner;
    DomainBuilderWidget builder;
    builder.setProject(&project);
    QVERIFY(builder.setDraftState(Configure(builder, source, temporary.filePath("prepared"), &options), &error));
    QVERIFY2(builder.commitPendingDraft(&error), qPrintable(error));
    const auto captured = builder.preparationOptions(&error);
    QVERIFY2(captured.has_value(), qPrintable(error));
    QVERIFY(captured->rasterImport == options);
    int previews = 0;
    NormalizedRaster preview;
    connect(&builder, &DomainBuilderWidget::sourcePreviewRequested, this, [&](QString path, RasterImportOptions import) {
        ++previews;
        QVERIFY2(RasterSource::read(path, preview, &error, import), qPrintable(error));
    });
    builder.findChild<QPushButton*>("domainPreviewSourceButton")->click();
    QCOMPARE(previews, 1);
    QVERIFY(!preview.elevations.empty());
    QCOMPARE(preview.elevations.front(), -10.0);
    QSignalSpy finished(&builder, &DomainBuilderWidget::workFinished);
    builder.findChild<QPushButton*>("domainPrepareButton")->click();
    QVERIFY2(builder.isBusy(), qPrintable(builder.findChild<QLabel*>("domainBuilderStatus")->text()));
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    const auto manifest = project.modelDraft().domainPreparation.value("prepared_manifest_path").toString();
    QVERIFY2(!manifest.isEmpty(), qPrintable(builder.findChild<QLabel*>("domainBuilderStatus")->text()));
    const auto prepared = PreparedDomain::load(manifest, &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    QCOMPARE(prepared->rows, preview.rows);
    QCOMPARE(prepared->columns, preview.columns);
    QCOMPARE(prepared->xllCorner, preview.xllCorner);
    QCOMPARE(prepared->yllCorner, preview.yllCorner);
    QCOMPARE(prepared->cellSize, preview.cellSize);
    QCOMPARE(prepared->elevations.size(), static_cast<qsizetype>(preview.elevations.size()));
    for (qsizetype index = 0; index < prepared->elevations.size(); ++index)
        QCOMPARE(prepared->elevations.at(index), preview.elevations.at(static_cast<std::size_t>(index)));
    const auto scenario = temporary.filePath("runup.json");
    QVERIFY2(builder.saveRunupScenario(scenario, &error), qPrintable(error));
    ScenarioDocument saved;
    QVERIFY2(saved.load(scenario, &error), qPrintable(error));
    QCOMPARE(saved.value("coastal_data.topobathymetry.asset.path").toString(), prepared->gridPath);
    QCOMPARE(saved.value("coastal_data.vertical_value_convention").toString(), QStringLiteral("elevation_positive_up"));
}

void RasterImportWorkflowTests::changingImportSettingsInvalidatesPreparedArtifact()
{
    Project project;
    DomainBuilderWidget builder;
    auto draft = project.modelDraft();
    draft.domainPreparation = builder.draftState();
    draft.domainPreparation.insert("prepared_manifest_path", "old-prepared-domain.json");
    QString error;
    QVERIFY(project.setModelDraft(draft, &error));
    builder.setProject(&project);
    auto* convention = builder.findChild<QComboBox*>("domainSourceVerticalConvention");
    convention->setCurrentIndex(convention->findData("positive_down"));
    QVERIFY(project.modelDraft().domainPreparation.contains("raster_import"));
    QVERIFY(project.modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
    QVERIFY(!builder.findChild<QPushButton*>("domainVerifySavedButton")->isEnabled());
    QVERIFY(project.undo());
    QCOMPARE(builder.draftState(), draft.domainPreparation);
    QVERIFY(!builder.isBusy());
    QVERIFY(!builder.findChild<QPushButton*>("domainSaveScenarioButton")->isEnabled());
}

void RasterImportWorkflowTests::missingZRegistrationAndConflictingHdfConventionFail()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto sourceZ = temporary.filePath("source.z");
    QVERIFY(Write(sourceZ, ZGrid()));
    QString error;
    const auto project = QSharedPointer<Project>::create();
    QVERIFY2(retirement_.installProject(project, &error), qPrintable(error));
    DomainBuilderWidget builder;
    builder.setProject(project.data());
    QVERIFY(builder.setDraftState(Configure(builder, sourceZ, temporary.filePath("missing-registration")), &error));
    QVERIFY(!builder.preparationOptions(&error));
    QVERIFY(error.contains("registration", Qt::CaseInsensitive) || error.contains("coordinates", Qt::CaseInsensitive));
    const auto sourceHdf = temporary.filePath("source.h5");
    QVERIFY2(HdfGrid(sourceHdf, &error), qPrintable(error));
    RasterImportOptions options;
    options.verticalConvention = "positive_up";
    QVERIFY(builder.setDraftState(Configure(builder, sourceHdf, temporary.filePath("conflict"), &options), &error));
    QSignalSpy finished(&builder, &DomainBuilderWidget::workFinished);
    builder.findChild<QPushButton*>("domainPrepareButton")->click();
    QVERIFY2(builder.isBusy(), qPrintable(builder.findChild<QLabel*>("domainBuilderStatus")->text()));
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QVERIFY(!QFile::exists(temporary.filePath("conflict")));
    QVERIFY(builder.draftState().value("prepared_manifest_path").toString().isEmpty());
    QVERIFY(!builder.findChild<QPushButton*>("domainSaveScenarioButton")->isEnabled());
}

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("RasterImportWorkflow-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    RasterImportWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "RasterImportWorkflowTests.moc"
