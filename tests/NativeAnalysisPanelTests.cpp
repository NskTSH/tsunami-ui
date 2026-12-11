#include "NativeResultFixture.h"
#include "model/Project.h"
#include "model/ResultDataset.h"
#include "solver/SolverResultPackage.h"
#include "ui/AnalysisPanel.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/GridViewerWidget.h"
#include "ui/NativeAnalysisPanel.h"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDockWidget>
#include <QFont>
#include <QHeaderView>
#include <QImage>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QUuid>
#include <QtTest>

using namespace NativeFixture;

namespace {
bool UiPackage(const QString& path, bool dynamic, QString* error, quint32 basis = 3)
{
    Input input; input.grid.id = {"root", 4}; input.value.base.settings_json = {"{}", 2};
    SolverResultPackage output(path, "native-ui-fixture", "artificial-native-ui", "test-only", "LOCAL_METRES", "MSL",
        input.value, 0, 64ULL * 1024 * 1024, 64ULL * 1024 * 1024, {});
    if (!output.begin(error)) return false;
    Geometry initial, refined(true); if (!output.appendGeometry(initial.value, error)) return false;
    for (quint64 step = 0; step <= 2; ++step) {
        const Geometry* geometry = &initial; quint64 epoch = 0;
        if (dynamic && step) {
            if (step == 1) { refined.value.epoch_id = 1; refined.value.first_step = 1; refined.value.time_seconds = 0.25; if (!output.appendGeometry(refined.value, error)) return false; }
            geometry = &refined; epoch = 1;
        }
        const auto values = geometry->polynomial(basis, step);
        if (!output.appendNativeField(Field(*geometry, input, values, basis, step, epoch), error)) return false;
    }
    return output.finish({}, error);
}
void Operation(NativeAnalysisPanel& panel, const QString& operation)
{ auto* value = panel.findChild<QComboBox*>("nativeAnalysisOperation"); value->setCurrentIndex(value->findData(operation)); }
void Point(NativeAnalysisPanel& panel, const QString& x, const QString& y)
{ panel.findChild<QLineEdit*>("nativeAnalysisX")->setText(x); panel.findChild<QLineEdit*>("nativeAnalysisY")->setText(y); }
void ShowPlot(NativeAnalysisPanel& panel)
{
    panel.findChild<QLabel*>("nativeAnalysisPreview")->setFixedHeight(220);
    panel.findChild<QToolButton*>("nativeAnalysisToggle")->setChecked(true);
    panel.resize(720, 1100); panel.show(); QCoreApplication::processEvents();
}
bool Capture(QWidget& widget, const QString& name, const QSize& size, QString* error)
{
    const auto directory = QDir(QCoreApplication::applicationDirPath()).filePath("test-reports/native-analysis");
    if (!QDir().mkpath(directory)) { if (error) *error = directory; return false; }
    widget.ensurePolished(); widget.resize(size); widget.show(); QCoreApplication::processEvents();
    const auto image = widget.grab(); const auto path = QDir(directory).filePath(name + ".png");
    if (image.isNull() || !image.save(path, "PNG")) { if (error) *error = path; return false; }
    return true;
}
int BluePixels(const QImage& image, const QRect& area)
{
    int count = 0; const auto clipped = area.intersected(image.rect());
    for (int y = clipped.top(); y <= clipped.bottom(); ++y) for (int x = clipped.left(); x <= clipped.right(); ++x) {
        const auto color = image.pixelColor(x, y);
        if (color.blue() > color.red() + 40 && color.blue() > color.green() + 30) ++count;
    }
    return count;
}
QVector<QStringList> ParseCsv(const QByteArray& bytes)
{
    QVector<QStringList> records; QStringList row; QString field; bool quoted = false;
    const QString text = QString::fromUtf8(bytes);
    for (qsizetype i = 0; i < text.size(); ++i) {
        const auto c = text[i];
        if (quoted) { if (c == '"') { if (i + 1 < text.size() && text[i + 1] == '"') { field += '"'; ++i; } else quoted = false; } else field += c; }
        else if (c == '"') quoted = true;
        else if (c == ',') { row.append(field); field.clear(); }
        else if (c == '\n') { if (field.endsWith('\r')) field.chop(1); row.append(field); records.append(row); row.clear(); field.clear(); }
        else field += c;
    }
    if (!row.isEmpty() || !field.isEmpty()) { row.append(field); records.append(row); }
    return records;
}
WorkspaceNativeAnalysisRecipe BoundRecipe()
{
    WorkspaceNativeAnalysisRecipe recipe; recipe.source = {"native-layer", "state_eta"}; recipe.runId = "native-ui-fixture"; recipe.manifestSha256 = QString(64, 'a');
    recipe.query.insert("field_artifact_id", "native_field_0"); recipe.query.insert("element_epoch_id", "0"); return recipe;
}
}

class NativeAnalysisPanelTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void initTestCase();
    void pointAndElementUseRecordedMeshValues();
    void profileGapsAndExportsKeepStatusesAndProvenance();
    void profileDoesNotJoinUnsampledElementBoundary_data();
    void profileDoesNotJoinUnsampledElementBoundary();
    void timeSeriesUsesPhysicalTimesAndEachMeshEpoch();
    void cancelledAndChangedSourcesCannotPublish();
    void changedArtifactIsRejectedAfterSelection();
    void recipeRestoreDoesNotCalculateOrSubstituteMissingField();
    void operationSwitchRetainsInputsWithoutCalculation();
    void sharedRecipeUndoSaveAndColdReopen();
    void malformedRecipeIsRejectedWithoutMutation_data();
    void malformedRecipeIsRejectedWithoutMutation();
    void sharedConflictsAndRemovedSourcesPreserveInputs();
private:
    QTemporaryDir settings_;
};

void NativeAnalysisPanelTests::initTestCase()
{
    QApplication::setQuitOnLastWindowClosed(false);
#ifdef Q_OS_WIN
    QApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
#endif
    QStandardPaths::setTestModeEnabled(true); QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
    QCoreApplication::setOrganizationName("NskTSH.NativeAnalysisTests"); QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

void NativeAnalysisPanelTests::pointAndElementUseRecordedMeshValues()
{
    QTemporaryDir root; QString error; const QString path = root.filePath("native"); QVERIFY2(UiPackage(path, false, &error), qPrintable(error));
    ResultDataset source; QVERIFY2(source.loadRunPackage(path, "native-ui-fixture", &error), qPrintable(error));
    NativeAnalysisPanel panel; panel.setSource(&source); Point(panel, "1", "0.2"); QSignalSpy completed(&panel, &NativeAnalysisPanel::analysisFinished);
    auto* fields = panel.findChild<QComboBox*>("nativeAnalysisField"); QVERIFY(fields->itemText(0).contains("Water surface elevation"));
    QVERIFY(fields->itemText(0).contains("epoch 0")); QVERIFY(fields->itemText(0).contains("P2")); QVERIFY(fields->itemData(0, Qt::ToolTipRole).toString().contains(source.nativeResults()->fields()[0].sha256));
    QVERIFY2(panel.calculate(&error), qPrintable(error)); QVERIFY(panel.isBusy());
    QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 15000); QVERIFY2(completed.last().first().toBool(), qPrintable(panel.statusText()));
    QVERIFY(panel.result()); QCOMPARE(panel.result()->samples.size(), qsizetype{1});
    QVERIFY(std::abs(panel.result()->samples[0].value - 1.24) < 1e-12); QCOMPARE(panel.result()->samples[0].elementIndex, quint64{0});
    QCOMPARE(panel.result()->context.value("uses_raster_projection"), QJsonValue(false));
    panel.findChild<QToolButton*>("nativeAnalysisToggle")->setChecked(true);
    QVERIFY2(Capture(panel, "native-point-480", {480, 650}, &error), qPrintable(error));
    QVERIFY(panel.findChild<QLabel*>("nativeAnalysisPreview")->isHidden());
    auto* pointTable = panel.findChild<QTableWidget*>("nativeAnalysisTable"); QCOMPARE(pointTable->item(0, 6)->text(), QStringLiteral("1.24"));
    QCOMPARE(pointTable->item(0, 6)->toolTip(), QString::number(panel.result()->samples[0].value, 'g', 17) + " m");
    Operation(panel, "element"); panel.findChild<QLineEdit*>("nativeAnalysisElement")->setText("1");
    QVERIFY(!panel.result()); QCOMPARE(pointTable->rowCount(), 0); QCOMPARE(completed.size(), 1); QVERIFY(panel.statusText().contains("Inputs changed"));
    QVERIFY(panel.calculate(&error)); QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 2, 15000); QVERIFY(completed.last().first().toBool());
    QCOMPARE(panel.result()->samples.size(), qsizetype{6}); QCOMPARE(panel.result()->samples.back().point, QPointF(0, 1));
    QCOMPARE(panel.result()->samples.back().value, 101.0);
    QCOMPARE(panel.result()->context.value("operation").toString(), QStringLiteral("raw_recorded_native_element_dofs"));
    QCOMPARE(panel.findChild<QTableWidget*>("nativeAnalysisTable")->rowCount(), 6);
}

void NativeAnalysisPanelTests::profileGapsAndExportsKeepStatusesAndProvenance()
{
    QTemporaryDir root; QString error; const QString path = root.filePath("native"); QVERIFY(UiPackage(path, false, &error));
    ResultDataset source; QVERIFY2(source.loadRunPackage(path, "native-ui-fixture", &error), qPrintable(error));
    NativeAnalysisPanel panel; panel.setSource(&source); Operation(panel, "profile");
    panel.findChild<QPlainTextEdit*>("nativeAnalysisPolyline")->setPlainText("1,0.1\n1,0.9"); panel.findChild<QSpinBox*>("nativeAnalysisSamples")->setValue(3);
    QSignalSpy finished(&panel, &NativeAnalysisPanel::analysisFinished); QVERIFY(panel.calculate(&error)); QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000); QVERIFY(finished.last().first().toBool());
    const auto result = panel.result(); QVERIFY(result); QVERIFY(result->samples[0].isValid()); QVERIFY(result->samples[2].isValid());
    QCOMPARE(result->samples[1].status, NativeSampleStatus::AmbiguousBoundary); QVERIFY(std::isnan(result->samples[1].value));
    QCOMPARE(panel.findChild<QTableWidget*>("nativeAnalysisTable")->item(1, 0)->text(), QStringLiteral("Shared edge: choose side"));
    QCOMPARE(result->context.value("distance_units").toString(), QStringLiteral("m")); QVERIFY(panel.statusText().contains("1 excluded"));
    QSignalSpy exported(&panel, &NativeAnalysisPanel::exportFinished);
    const QString json = root.filePath("profile.json"); QVERIFY(panel.exportAsync(json, &error)); QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 15000); QVERIFY(exported.last().first().toBool());
    const auto report = Object(json); QCOMPARE(report.value("format").toString(), QStringLiteral("nsktsh-native-analysis"));
    QCOMPARE(report.value("samples").toArray()[1].toObject().value("value"), QJsonValue(QJsonValue::Null));
    QCOMPARE(report.value("context").toObject().value("source_manifest_sha256").toString(), source.manifestSha256());
    const QString csv = root.filePath("profile.csv"); QVERIFY(panel.exportAsync(csv, &error)); QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 2, 15000); QVERIFY(exported.last().first().toBool());
    const auto records = ParseCsv(Read(csv)); QCOMPARE(records.size(), qsizetype{4}); QCOMPARE(records[0].size(), 23);
    for (qsizetype i = 1; i < records.size(); ++i) QCOMPARE(records[i].size(), records[0].size());
    QCOMPARE(records[2][1], QStringLiteral("ambiguous_element_boundary")); QVERIFY(records[2][12].isEmpty());
    QCOMPARE(records[1][16], source.manifestSha256()); QCOMPARE(records[1][18].size(), qsizetype{64}); QCOMPARE(records[1][19].size(), qsizetype{64});
    const auto context = QJsonDocument::fromJson(records[1][22].toUtf8()).object(); QCOMPARE(context, result->context);
    QCOMPARE(Hash(records[1][22].toUtf8()), records[1][21]); QVERIFY(records[2][22].isEmpty());
    QCOMPARE(records[1][12], QString::number(result->samples[0].value, 'g', 17));
    panel.findChild<QToolButton*>("nativeAnalysisToggle")->setChecked(true);
    QVERIFY2(Capture(panel, "native-profile-gap-480", {480, 1000}, &error), qPrintable(error));
    const auto* preview = panel.findChild<QLabel*>("nativeAnalysisPreview");
    QVERIFY(!preview->hasScaledContents()); QCOMPARE(preview->pixmap().width(), preview->contentsRect().width());
    auto* table = panel.findChild<QTableWidget*>("nativeAnalysisTable");
    QCOMPARE(table->horizontalScrollBar()->maximum(), 0);
    for (const int row : {0, 2}) {
        const auto* item = table->item(row, 6); const auto cell = table->visualItemRect(item);
        QVERIFY(table->viewport()->rect().contains(cell));
        QVERIFY(table->fontMetrics().horizontalAdvance(item->text()) + 8 <= cell.width());
        QCOMPARE(item->toolTip(), QString::number(result->samples[row].value, 'g', 17) + " m");
    }
}

void NativeAnalysisPanelTests::timeSeriesUsesPhysicalTimesAndEachMeshEpoch()
{
    QTemporaryDir root; QString error; const QString path = root.filePath("native"); QVERIFY(UiPackage(path, true, &error));
    ResultDataset source; QVERIFY2(source.loadRunPackage(path, "native-ui-fixture", &error), qPrintable(error));
    NativeAnalysisPanel panel; panel.setSource(&source); Operation(panel, "time_series"); Point(panel, "3.5", "0.4");
    ShowPlot(panel);
    QSignalSpy finished(&panel, &NativeAnalysisPanel::analysisFinished); QVERIFY(panel.calculate(&error)); QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000); QVERIFY(finished.last().first().toBool());
    const auto result = panel.result(); QCOMPARE(result->samples.size(), qsizetype{3});
    for (qsizetype i = 0; i < result->samples.size(); ++i) { const auto& sample = result->samples[i]; QVERIFY(sample.isValid()); QCOMPARE(sample.timeSeconds, 0.25 * static_cast<double>(i)); QCOMPARE(sample.epochId, i ? quint64{1} : quint64{0}); }
    QVERIFY(std::abs(result->samples[0].value - 13.81) < 1e-12); QVERIFY(std::abs(result->samples[1].value - 114.81) < 1e-12);
    // The spatial split rule must not disconnect an ordinary temporal trace
    // merely because its two saved samples use different mesh epochs.
    const auto temporal = panel.findChild<QLabel*>("nativeAnalysisPreview")->pixmap().toImage();
    QVERIFY(BluePixels(temporal, QRect(204, 105, 12, 12)) > 0);
    QSignalSpy exported(&panel, &NativeAnalysisPanel::exportFinished); const QString csv = root.filePath("times.csv"); QVERIFY(panel.exportAsync(csv, &error)); QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 15000);
    QVERIFY(exported.last().first().toBool()); const auto records = ParseCsv(Read(csv)); QCOMPARE(records.size(), qsizetype{4});
    QVERIFY(records[1][18] != records[2][18]); QVERIFY(records[1][19] != records[2][19]); QCOMPARE(records[2][19], records[3][19]);
    QCOMPARE(records[2][6], QStringLiteral("0.25")); QCOMPARE(records[2][8], QStringLiteral("1"));
}

void NativeAnalysisPanelTests::profileDoesNotJoinUnsampledElementBoundary_data()
{
    QTest::addColumn<int>("sampleCount");
    QTest::newRow("four-valid-samples") << 4;
    QTest::newRow("mixed-display-bucket") << 4004;
}
void NativeAnalysisPanelTests::profileDoesNotJoinUnsampledElementBoundary()
{
    QFETCH(int, sampleCount);
    QTemporaryDir root; QString error; const QString path = root.filePath("native-p0");
    QVERIFY2(UiPackage(path, false, &error, 1), qPrintable(error)); ResultDataset source;
    QVERIFY2(source.loadRunPackage(path, "native-ui-fixture", &error), qPrintable(error));
    NativeAnalysisPanel panel; panel.setSource(&source); Operation(panel, "profile");
    panel.findChild<QPlainTextEdit*>("nativeAnalysisPolyline")->setPlainText("1,0.1\n1,0.9");
    panel.findChild<QSpinBox*>("nativeAnalysisSamples")->setValue(sampleCount); // Shared edge y=0.5 is deliberately unsampled.
    ShowPlot(panel);
    QSignalSpy finished(&panel, &NativeAnalysisPanel::analysisFinished); QVERIFY(panel.calculate(&error));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000); QVERIFY2(finished.last().first().toBool(), qPrintable(panel.statusText()));
    const auto result = panel.result(); QVERIFY(result); QCOMPARE(result->samples.size(), static_cast<qsizetype>(sampleCount));
    for (qsizetype i = 0; i < result->samples.size(); ++i) {
        const auto& sample = result->samples[i]; QVERIFY(sample.isValid()); QCOMPARE(sample.basis, quint32{1});
        QCOMPARE(sample.elementIndex, i < sampleCount / 2 ? quint64{0} : quint64{1}); QCOMPARE(sample.value, i < sampleCount / 2 ? 7.0 : 107.0);
        QVERIFY(sample.point.y() != 0.5);
    }
    const auto image = panel.findChild<QLabel*>("nativeAnalysisPreview")->pixmap().toImage();
    QCOMPARE(image.size(), QSize(720, 220));
    // Positive controls prove both constant branches were drawn. A line
    // between them would cross the centre rectangle and introduce fictitious
    // values near 57; the direct P0 field contains only 7 and 107.
    QVERIFY(BluePixels(image, QRect(176, 182, 9, 7)) > 0);
    QVERIFY(BluePixels(image, QRect(596, 32, 9, 7)) > 0);
    QCOMPARE(BluePixels(image, QRect(367, 103, 16, 16)), 0);
    QCOMPARE(result->context.value("spatial_plot_policy").toString(), QStringLiteral("break_between_recorded_elements_and_epochs"));
    QVERIFY(panel.statusText().contains("Profile lines stop at element boundaries"));
    QSignalSpy exported(&panel, &NativeAnalysisPanel::exportFinished); const QString csv = root.filePath("p0-profile.csv");
    QVERIFY(panel.exportAsync(csv, &error)); QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 15000); QVERIFY(exported.last().first().toBool());
    const auto records = ParseCsv(Read(csv)); QCOMPARE(records.size(), static_cast<qsizetype>(sampleCount + 1));
    for (qsizetype i = 1; i < records.size(); ++i) { QCOMPARE(records[i][1], QStringLiteral("valid")); QCOMPARE(records[i][12], i <= sampleCount / 2 ? QStringLiteral("7") : QStringLiteral("107")); }
    const auto context = QJsonDocument::fromJson(records[1][22].toUtf8()).object(); QCOMPARE(context.value("spatial_plot_policy"), result->context.value("spatial_plot_policy"));
    QVERIFY(panel.statusText().contains("Profile lines stop at element boundaries"));
    panel.findChild<QToolButton*>("nativeAnalysisToggle")->setChecked(true);
    if (sampleCount == 4) {
        QVERIFY2(Capture(panel, "native-profile-p0-unsampled-edge-480", {480, 1000}, &error), qPrintable(error));
        const auto* preview = panel.findChild<QLabel*>("nativeAnalysisPreview");
        QVERIFY(!preview->hasScaledContents()); QCOMPARE(preview->pixmap().width(), preview->contentsRect().width());
        QCOMPARE(finished.size(), 1); // Width-aware repaint does not restart analysis.
    }
}

void NativeAnalysisPanelTests::cancelledAndChangedSourcesCannotPublish()
{
    QTemporaryDir root; QString error; const QString first = root.filePath("first"), second = root.filePath("second");
    QVERIFY(UiPackage(first, false, &error)); QVERIFY(UiPackage(second, true, &error));
    ResultDataset a, b; QVERIFY(a.loadRunPackage(first, "native-ui-fixture", &error)); QVERIFY(b.loadRunPackage(second, "native-ui-fixture", &error));
    NativeAnalysisPanel panel; panel.setSource(&a); Point(panel, "1", "0.2"); QSignalSpy completed(&panel, &NativeAnalysisPanel::analysisFinished);
    QVERIFY(panel.calculate(&error)); panel.cancel(); QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 15000); QVERIFY(!completed.last().first().toBool()); QVERIFY(!panel.result()); QVERIFY(!panel.isBusy()); QVERIFY(panel.statusText().contains("cancelled"));
    QVERIFY(panel.calculate(&error)); panel.setSource(&b); QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 2, 15000); QVERIFY(!completed.last().first().toBool()); QVERIFY(!panel.result()); QCOMPARE(panel.sourceDataset(), &b);
    QVERIFY(panel.calculate(&error)); QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 3, 15000); QVERIFY2(completed.last().first().toBool(), qPrintable(panel.statusText()));
    auto temporary = std::make_unique<ResultDataset>(); QVERIFY(temporary->loadRunPackage(first, "native-ui-fixture", &error)); panel.setSource(temporary.get());
    QVERIFY(panel.calculate(&error)); temporary.reset(); QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 4, 15000); QVERIFY(!completed.last().first().toBool()); QVERIFY(!panel.result()); QVERIFY(!panel.sourceDataset());
}

void NativeAnalysisPanelTests::changedArtifactIsRejectedAfterSelection()
{
    QTemporaryDir root; QString error; const QString path = root.filePath("native"); QVERIFY(UiPackage(path, false, &error)); ResultDataset source;
    QVERIFY(source.loadRunPackage(path, "native-ui-fixture", &error)); NativeAnalysisPanel panel; panel.setSource(&source); Point(panel, "1", "0.2");
    const auto manifest = TerminalRunManifest::load(path, "native-ui-fixture"); const auto artifact = manifest.artifactPath(source.nativeResults()->fields()[0].artifactId);
    auto bytes = Read(artifact); QVERIFY(!bytes.isEmpty()); bytes[0] = static_cast<char>(bytes[0] ^ 1); QVERIFY(Write(artifact, bytes));
    QSignalSpy completed(&panel, &NativeAnalysisPanel::analysisFinished); QVERIFY(panel.calculate(&error)); QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 15000);
    QVERIFY(!completed.last().first().toBool()); QVERIFY(!panel.result()); QVERIFY(!panel.statusText().isEmpty());
}

void NativeAnalysisPanelTests::recipeRestoreDoesNotCalculateOrSubstituteMissingField()
{
    QTemporaryDir root; QString error; const QString path = root.filePath("native"); QVERIFY(UiPackage(path, false, &error)); ResultDataset source;
    QVERIFY(source.loadRunPackage(path, "native-ui-fixture", &error)); NativeAnalysisPanel panel; panel.setSource(&source); Point(panel, "1", "0.2");
    const auto query = panel.recipe(&error); QVERIFY2(!query.isEmpty(), qPrintable(error)); QSignalSpy completed(&panel, &NativeAnalysisPanel::analysisFinished);
    QVERIFY(panel.restoreRecipe(query, &error)); QCOMPARE(completed.size(), 0); QVERIFY(!panel.isBusy()); QVERIFY(!panel.result()); QCOMPARE(panel.recipe(), query);
    auto missing = query; missing.insert("field_artifact_id", "not-in-this-run"); QVERIFY(panel.restoreRecipe(missing, &error));
    QVERIFY(!panel.calculate(&error)); QVERIFY(error.contains("unavailable")); QCOMPARE(panel.recipe().value("field_artifact_id"), QJsonValue("not-in-this-run"));
    auto malformed = missing; malformed.insert("sample_count", 2.5); QVERIFY(!panel.restoreRecipe(malformed, &error)); QCOMPARE(panel.recipe(), missing);
    panel.findChild<QToolButton*>("nativeAnalysisToggle")->setChecked(true); panel.resize(480, 1200); panel.show(); QCoreApplication::processEvents(); QVERIFY(panel.minimumSizeHint().width() <= 480);
}

void NativeAnalysisPanelTests::sharedRecipeUndoSaveAndColdReopen()
{
    QTemporaryDir root; QTemporaryDir source(root.filePath("source-XXXXXX")); const QString package = source.filePath("native"); QString error;
    QVERIFY(UiPackage(package, true, &error)); auto project = QSharedPointer<Project>::create(); auto* dataset = project->resultDatasetForPath(package, &error); QVERIFY2(dataset, qPrintable(error));
    const auto datasetId = dataset->defaultDatasetId(); const auto layer = project->addResultLayer("Native", package, datasetId); QVERIFY(!layer.isEmpty());
    auto window = std::make_unique<MainWindow>(project, QString(), nullptr, retirement_.coordinator()); auto* panel = window->findChild<AnalysisPanel*>(); QVERIFY(panel); panel->setActiveResult(dataset, datasetId, dataset->frame(datasetId), nullptr, {});
    auto* native = panel->nativeAnalysisPanel(); Point(*native, "1", "0.2"); QVERIFY(panel->hasPendingRecipe()); QVERIFY2(panel->commitPendingRecipe(&error), qPrintable(error));
    const auto view = window->viewId(); QVERIFY(project->view(view)->nativeAnalysisRecipe); const auto first = *project->view(view)->nativeAnalysisRecipe;
    QCOMPARE(first.source.layerId, layer); QCOMPARE(first.manifestSha256, dataset->manifestSha256());
    const auto cloned = project->addView(); QVERIFY(!cloned.isEmpty()); QCOMPARE(project->view(cloned)->nativeAnalysisRecipe, project->view(view)->nativeAnalysisRecipe);
    Point(*native, "1.2", "0.2"); QVERIFY(panel->commitPendingRecipe(&error)); const auto changed = *project->view(view)->nativeAnalysisRecipe;
    QVERIFY(project->undo()); QCOMPARE(*project->view(view)->nativeAnalysisRecipe, first); QCOMPARE(native->findChild<QLineEdit*>("nativeAnalysisX")->text(), QStringLiteral("1"));
    QVERIFY(project->redo()); QCOMPARE(*project->view(view)->nativeAnalysisRecipe, changed); QVERIFY(!native->result());
    const QString projectPath = root.filePath("native.tsunamiproj"); QVERIFY2(project->saveProject(projectPath, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    const auto validFile = Read(projectPath); native->findChild<QLineEdit*>("nativeAnalysisX")->setText("unfinished"); QVERIFY(panel->hasPendingRecipe());
    native->findChild<QPlainTextEdit*>("nativeAnalysisPolyline")->setPlainText("1,0.1\n1,0.9");
    Operation(*native, "profile"); QVERIFY(native->findChild<QLineEdit*>("nativeAnalysisX")->isHidden());
    QSignalSpy blocked(native, &NativeAnalysisPanel::analysisFinished);
    QVERIFY(!project->saveProject(projectPath, &error)); QCOMPARE(Read(projectPath), validFile); QCOMPARE(native->findChild<QLineEdit*>("nativeAnalysisX")->text(), QStringLiteral("unfinished"));
    QVERIFY(window->statusBar()->currentMessage().contains("Operation: Point value"));
    QVERIFY(!native->calculate(&error)); QVERIFY2(error.contains("Operation: Point value"), qPrintable(error));
    QCOMPARE(native->findChild<QLineEdit*>("nativeAnalysisX")->text(), QStringLiteral("unfinished"));
    QCOMPARE(blocked.size(), 0); QVERIFY(!native->isBusy()); QVERIFY(!native->result());
    panel->restoreRecipe(); QVERIFY(!panel->hasPendingRecipe());
    Operation(*native, "time_series"); Point(*native, "3.5", "0.4"); QSignalSpy completed(native, &NativeAnalysisPanel::analysisFinished);
    QVERIFY2(native->calculate(&error), qPrintable(error)); QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 15000); QVERIFY2(completed.last().first().toBool(), qPrintable(native->statusText()));
    const auto before = native->result(); QVERIFY(project->saveProject(projectPath, &error)); const auto saved = *project->view(view)->nativeAnalysisRecipe;
    native->findChild<QToolButton*>("nativeAnalysisToggle")->setChecked(true);
    auto* showAnalysis = window->findChild<QAction*>("workflowAnalyze"); auto* dock = window->findChild<QDockWidget*>("analysisDock");
    QVERIFY(showAnalysis && dock); showAnalysis->trigger(); window->resize(1400, 900); window->show(); QCoreApplication::processEvents();
    window->resizeDocks({dock}, {500}, Qt::Horizontal);
    QCoreApplication::processEvents();
    auto* viewer = window->findChild<GridViewerWidget*>(); QVERIFY(viewer);
    auto* mesh = viewer->findChild<QAction*>("computationalMeshToggle"); QVERIFY(mesh); mesh->setChecked(true);
    bool fitted = false;
    for (auto* action : viewer->findChildren<QAction*>()) if (action->text() == "Fit") { action->trigger(); fitted = true; break; }
    QVERIFY(fitted); window->statusBar()->clearMessage();
    if (auto* scroll = qobject_cast<QScrollArea*>(dock->widget())) scroll->ensureWidgetVisible(native->findChild<QComboBox*>("nativeAnalysisField"));
    QVERIFY2(Capture(*window, "native-analysis-mainwindow", {1400, 900}, &error), qPrintable(error));
    window.reset(); project.reset();
    QVERIFY2(retirement_.drainRetired(&error), qPrintable(error));
    QVERIFY(source.remove()); QVERIFY(!QFileInfo::exists(package));
    Project reopened; QVERIFY2(reopened.loadProject(projectPath, &error), qPrintable(error)); const auto* restored = reopened.view(view); QVERIFY(restored && restored->nativeAnalysisRecipe); QCOMPARE(*restored->nativeAnalysisRecipe, saved);
    QSignalSpy loading(&reopened, &Project::resultPackageProgress); AnalysisPanel cold(&reopened, view); auto* coldNative = cold.nativeAnalysisPanel();
    QCOMPARE(loading.size(), 0); QVERIFY(!coldNative->isBusy()); QVERIFY(!coldNative->result()); QVERIFY(!cold.hasPendingRecipe()); QCOMPARE(coldNative->recipe(), saved.query);
    const auto* restoredLayer = reopened.document().layer(saved.source.layerId); QVERIFY(restoredLayer); auto* reopenedDataset = reopened.resultDatasetForPath(restoredLayer->sourcePath, &error); QVERIFY2(reopenedDataset, qPrintable(error));
    cold.setActiveResult(reopenedDataset, saved.source.datasetId, reopenedDataset->frame(saved.source.datasetId), nullptr, {});
    QSignalSpy repeated(coldNative, &NativeAnalysisPanel::analysisFinished); QVERIFY2(coldNative->calculate(&error), qPrintable(error)); QTRY_COMPARE_WITH_TIMEOUT(repeated.size(), 1, 15000); QVERIFY2(repeated.last().first().toBool(), qPrintable(coldNative->statusText()));
    QCOMPARE(coldNative->result()->context, before->context); QCOMPARE(coldNative->result()->samples.size(), before->samples.size());
    for (qsizetype i = 0; i < before->samples.size(); ++i) QCOMPARE(coldNative->result()->samples[i].toJson(), before->samples[i].toJson());
}

void NativeAnalysisPanelTests::operationSwitchRetainsInputsWithoutCalculation()
{
    QTemporaryDir root; QString error; const auto path = root.filePath("native"); QVERIFY(UiPackage(path, false, &error));
    ResultDataset source; QVERIFY(source.loadRunPackage(path, "native-ui-fixture", &error)); NativeAnalysisPanel panel; panel.setSource(&source);
    auto* x = panel.findChild<QLineEdit*>("nativeAnalysisX"); auto* y = panel.findChild<QLineEdit*>("nativeAnalysisY");
    auto* element = panel.findChild<QLineEdit*>("nativeAnalysisElement"); auto* vertices = panel.findChild<QPlainTextEdit*>("nativeAnalysisPolyline");
    auto* samples = panel.findChild<QSpinBox*>("nativeAnalysisSamples"); auto* policy = panel.findChild<QComboBox*>("nativeAnalysisBoundaryPolicy");
    Point(panel, "1.25", "0.3"); vertices->setPlainText("0.5,0.1\n2.5,0.1"); samples->setValue(321); ShowPlot(panel);
    QSignalSpy completed(&panel, &NativeAnalysisPanel::analysisFinished); const auto original = panel.recipe(&error); QVERIFY(!original.isEmpty());
    QVERIFY(x->isVisible() && y->isVisible()); QVERIFY(vertices->isHidden() && samples->isHidden() && element->isHidden());
    Operation(panel, "profile"); QVERIFY(x->isHidden() && y->isHidden() && element->isHidden()); QVERIFY(vertices->isVisible() && samples->isVisible());
    Operation(panel, "element"); QVERIFY(element->isVisible()); QVERIFY(x->isHidden() && y->isHidden() && vertices->isHidden() && samples->isHidden() && policy->isHidden());
    Operation(panel, "time_series"); QVERIFY(x->isVisible() && y->isVisible() && policy->isVisible()); QVERIFY(vertices->isHidden() && samples->isHidden());
    policy->setCurrentIndex(policy->findData(static_cast<int>(NativeBoundaryPolicy::SelectedElement))); QVERIFY(element->isVisible());
    Operation(panel, "point"); const auto restored = panel.recipe(&error); QVERIFY(!restored.isEmpty());
    QCOMPARE(restored.value("point"), original.value("point")); QCOMPARE(restored.value("polyline"), original.value("polyline"));
    QCOMPARE(restored.value("sample_count"), original.value("sample_count")); QCOMPARE(x->text(), QStringLiteral("1.25")); QCOMPARE(y->text(), QStringLiteral("0.3"));
    QCOMPARE(completed.size(), 0); QVERIFY(!panel.isBusy()); QVERIFY(!panel.result());
}

void NativeAnalysisPanelTests::malformedRecipeIsRejectedWithoutMutation_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"unknown-top", "unknown-source", "source-type", "bad-layer", "sha", "identity-pair", "unknown-query", "version", "operation", "policy", "element-overflow", "epoch-overflow", "point", "single-vertex", "sample-fraction", "field-type", "element-no-epoch", "selected-profile"}) QTest::newRow(fault) << QString::fromLatin1(fault);
}
void NativeAnalysisPanelTests::malformedRecipeIsRejectedWithoutMutation()
{
    QFETCH(QString, fault); const auto previous = BoundRecipe(); auto object = previous.toJson(), query = object.value("query").toObject(), source = object.value("source").toObject();
    if (fault == "unknown-top") object.insert("extra", true);
    else if (fault == "unknown-source") source.insert("extra", true);
    else if (fault == "source-type") source.insert("dataset_id", 123);
    else if (fault == "bad-layer") source.insert("layer_id", "bad layer");
    else if (fault == "sha") object.insert("manifest_sha256", "short");
    else if (fault == "identity-pair") object.insert("run_id", "");
    else if (fault == "unknown-query") query.insert("extra", true);
    else if (fault == "version") query.insert("schema_version", 99);
    else if (fault == "operation") query.insert("operation", "raster_projection");
    else if (fault == "policy") query.insert("boundary_policy", 99);
    else if (fault == "element-overflow") query.insert("element_index", "18446744073709551616");
    else if (fault == "epoch-overflow") query.insert("element_epoch_id", "18446744073709551616");
    else if (fault == "point") query.insert("point", QJsonArray{0, QJsonValue(QJsonValue::Null)});
    else if (fault == "single-vertex") query.insert("polyline", QJsonArray{QJsonArray{0, 0}});
    else if (fault == "sample-fraction") query.insert("sample_count", 2.5);
    else if (fault == "field-type") query.insert("field_artifact_id", 123);
    else if (fault == "element-no-epoch") { query.insert("operation", "element"); query.insert("element_epoch_id", QJsonValue(QJsonValue::Null)); }
    else if (fault == "selected-profile") { query.insert("operation", "profile"); query.insert("boundary_policy", 2); query.insert("polyline", QJsonArray{QJsonArray{0, 0}, QJsonArray{1, 1}}); }
    object.insert("source", source); object.insert("query", query); auto output = previous; QString error;
    QVERIFY(!WorkspaceNativeAnalysisRecipe::fromJson(object, output, &error)); QVERIFY(!error.isEmpty()); QCOMPARE(output, previous);
    WorkspaceDocument document; QVERIFY(document.setNativeAnalysisRecipe(document.views().front().id, previous, &error)); const auto unchanged = document.encode();
    auto encoded = QJsonDocument::fromJson(unchanged).object(); auto views = encoded.value("views").toArray(); auto view = views[0].toObject(); view.insert("native_analysis_recipe", object); views[0] = view; encoded.insert("views", views);
    QVERIFY(!WorkspaceDocument::decode(QJsonDocument(encoded).toJson(), &document, nullptr, &error)); QCOMPARE(document.encode(), unchanged);
}

void NativeAnalysisPanelTests::sharedConflictsAndRemovedSourcesPreserveInputs()
{
    QTemporaryDir root; QString error; const auto path = root.filePath("native"); QVERIFY(UiPackage(path, false, &error)); Project project;
    auto* source = project.resultDatasetForPath(path, &error); QVERIFY2(source, qPrintable(error)); const auto id = source->defaultDatasetId();
    const auto layer = project.addResultLayer("Native", path, id), view = project.views().first().id;
    AnalysisPanel first(&project, view), second(&project, view); first.setActiveResult(source, id, source->frame(id), nullptr, {}); second.setActiveResult(source, id, source->frame(id), nullptr, {});
    Point(*first.nativeAnalysisPanel(), "1", "0.2"); Point(*second.nativeAnalysisPanel(), "1.2", "0.2"); QVERIFY(second.commitPendingRecipe(&error));
    QVERIFY(!first.commitPendingRecipe(&error)); QVERIFY(error.contains("shared native")); QCOMPARE(first.nativeAnalysisPanel()->findChild<QLineEdit*>("nativeAnalysisX")->text(), QStringLiteral("1"));
    first.restoreRecipe(); QVERIFY(!first.hasPendingRecipe());
    QSignalSpy loading(&project, &Project::resultPackageProgress); QVERIFY(project.removeLayer(layer, &error)); QCOMPARE(loading.size(), 0);
    QVERIFY(project.view(view)->nativeAnalysisRecipe); QCOMPARE(project.view(view)->nativeAnalysisRecipe->source.layerId, layer);
    QVERIFY(!first.nativeAnalysisPanel()->sourceDataset()); QVERIFY(!first.nativeAnalysisPanel()->calculate(&error));
    QCOMPARE(first.nativeAnalysisPanel()->recipe().value("point").toArray()[0].toDouble(), 1.2);
}

QTEST_MAIN(NativeAnalysisPanelTests)
#include "NativeAnalysisPanelTests.moc"
