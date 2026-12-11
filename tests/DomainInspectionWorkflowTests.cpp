#include "ui/DomainBuilderWidget.h"
#include "ui/PreparedDomainInspector.h"
#include "model/Project.h"
#include "UiRetirementTestOwner.h"

#include <QApplication>
#include <QCheckBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QUuid>
#include <QtTest>

namespace {
bool writeSource(const QString& path, bool noData = false)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    QByteArray bytes("ncols 8\nnrows 8\nxllcorner 100\nyllcorner 200\ncellsize 10\nNODATA_value -9999\n");
    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 8; ++column)
            bytes += (noData && row == 0 && column == 0 ? QByteArray("-9999") : QByteArray::number(-10 + row)) + ' ';
        bytes += '\n';
    }
    return file.write(bytes) == bytes.size();
}

QJsonObject stateFor(DomainBuilderWidget& builder, const QString& source, const QString& output)
{
    auto state = builder.draftState();
    state.insert("source_path", source);
    state.insert("output_directory", output);
    state.insert("horizontal_crs", "LOCAL_METRES");
    state.insert("vertical_datum", "MSL");
    return state;
}

bool hasError(const DomainBuilderWidget& builder, const QString& text)
{
    for (const auto& value : builder.inspectionReport().value("errors").toArray())
        if (value.toString().contains(text, Qt::CaseInsensitive)) return true;
    return false;
}
}

class DomainInspectionWorkflowTests : public QObject
{
    Q_OBJECT
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
    void sourceQualityAndCropInvalidation();
    void sharedGeometryRulesAndBudgets();
    void prepareInspectSharedUndoSaveReopen();
    void cancelledAndSupersededChecksNeverPublish();
    void geographicDraftRemainsSaveableAndUndoableButCannotPrepare();
};

void DomainInspectionWorkflowTests::sourceQualityAndCropInvalidation()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("source.asc"), output = temporary.filePath("prepared");
    QVERIFY(writeSource(source, true));
    QString error;
    const auto project = QSharedPointer<Project>::create();
    QVERIFY2(retirement_.installProject(project, &error), qPrintable(error));
    DomainBuilderWidget builder;
    builder.setProject(project.data());
    auto state = stateFor(builder, source, output);
    state.insert("crop_enabled", true);
    state.insert("crop_row", 1);
    state.insert("crop_column", 1);
    state.insert("crop_rows", 6);
    state.insert("crop_columns", 6);
    QVERIFY2(builder.setDraftState(state, &error), qPrintable(error));
    QVERIFY(!builder.inspectionReport().value("source_checked").toBool());
    QSignalSpy checked(&builder, &DomainBuilderWidget::inspectionFinished);
    QVERIFY2(builder.inspectSource(&error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 30000);
    const auto report = builder.inspectionReport();
    QVERIFY(report.value("source_checked").toBool());
    QCOMPARE(report.value("root_cells").toInteger(), 36);
    QCOMPARE(report.value("source").toObject().value("invalid_cells").toInteger(), 1);
    QCOMPARE(report.value("source").toObject().value("selected_invalid_cells").toInteger(), 0);
    QCOMPARE(report.value("source").toObject().value("source_sha256").toString().size(), 64);
    QVERIFY2(report.value("errors").toArray().isEmpty(), qPrintable(QString::fromUtf8(QJsonDocument(report).toJson())));
    QVERIFY(!QFile::exists(output));
    QCOMPARE(builder.draftState(), state); // Inspection itself is not an authoring command.
    builder.findChild<QSpinBox*>("domainCropRow")->setValue(0);
    builder.findChild<QSpinBox*>("domainCropColumn")->setValue(0);
    QVERIFY(!builder.inspectionReport().value("source_checked").toBool());
    QVERIFY2(builder.inspectSource(&error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 2, 30000);
    QCOMPARE(builder.inspectionReport().value("source").toObject().value("selected_invalid_cells").toInteger(), 1);
    QVERIFY(hasError(builder, "NODATA"));
    builder.findChild<QSpinBox*>("domainCropRow")->setValue(7);
    QVERIFY2(builder.inspectSource(&error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 3, 30000);
    QVERIFY(hasError(builder, "outside"));
    QVERIFY(!QFile::exists(output));
}

void DomainInspectionWorkflowTests::sharedGeometryRulesAndBudgets()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("source.asc");
    QVERIFY(writeSource(source));
    DomainBuilderWidget builder;
    auto state = stateFor(builder, source, temporary.filePath("prepared"));
    state.insert("crop_enabled", true);
    state.insert("crop_rows", 8);
    state.insert("crop_columns", 8);
    state.insert("definition_enabled", true);
    auto definition = state.value("definition").toObject();
    definition.insert("levels", QJsonArray{QJsonObject{{"id", "outside"}, {"parent", "root"},
        {"row", 6}, {"column", 6}, {"rows", 2}, {"columns", 2}, {"ratio", 2}}});
    state.insert("definition", definition);
    QString error;
    QVERIFY2(builder.setDraftState(state, &error), qPrintable(error));
    QVERIFY(hasError(builder, "interior margin"));
    definition.insert("levels", QJsonArray{});
    auto adaptation = definition.value("adaptation").toObject();
    adaptation.insert("enabled", true);
    adaptation.insert("max_triangles", 2);
    definition.insert("adaptation", adaptation);
    state.insert("definition", definition);
    QVERIFY2(builder.setDraftState(state, &error), qPrintable(error));
    QCOMPARE(builder.inspectionReport().value("initial_mesh_triangles").toInteger(), 128);
    QCOMPARE(builder.inspectionReport().value("mesh_triangle_limit").toInteger(), 2);
    QVERIFY(hasError(builder, "initial mesh"));
    state.insert("crop_rows", 1000);
    state.insert("crop_columns", 1000);
    state.insert("refinement_ratio", 64);
    QVERIFY2(builder.setDraftState(state, &error), qPrintable(error));
    QVERIFY(hasError(builder, "1,000,000"));
    QVERIFY(!QFile::exists(temporary.filePath("prepared")));
}

void DomainInspectionWorkflowTests::prepareInspectSharedUndoSaveReopen()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("source.asc");
    QVERIFY(writeSource(source));
    QString error;
    const auto projectOwner = QSharedPointer<Project>::create();
    QVERIFY2(retirement_.installProject(projectOwner, &error), qPrintable(error));
    Project& project = *projectOwner;
    DomainBuilderWidget first, second;
    first.setProject(&project);
    second.setProject(&project);
    auto state = stateFor(first, source, temporary.filePath("prepared"));
    state.insert("definition_enabled", true);
    auto definition = state.value("definition").toObject();
    definition.insert("levels", QJsonArray{
        QJsonObject{{"id", "harbour"}, {"parent", "root"}, {"row", 2}, {"column", 2}, {"rows", 3}, {"columns", 3}, {"ratio", 2}},
        QJsonObject{{"id", "quay"}, {"parent", "harbour"}, {"row", 1}, {"column", 1}, {"rows", 2}, {"columns", 2}, {"ratio", 2}}});
    auto adaptation = definition.value("adaptation").toObject();
    adaptation.insert("enabled", true);
    definition.insert("adaptation", adaptation);
    state.insert("definition", definition);
    QVERIFY2(first.setDraftState(state, &error), qPrintable(error));
    QVERIFY2(first.commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(second.draftState(), state);
    QSignalSpy checked(&first, &DomainBuilderWidget::inspectionFinished);
    QVERIFY2(first.inspectSource(&error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 30000);
    QCOMPARE(first.inspectionReport().value("total_grid_cells").toInteger(), 116);
    QVERIFY2(first.inspectionReport().value("errors").toArray().isEmpty(), qPrintable(first.findChild<QLabel*>("domainInspectionReport")->text()));
    QSignalSpy prepared(&first, &DomainBuilderWidget::workFinished);
    first.findChild<QPushButton*>("domainPrepareButton")->click();
    QVERIFY2(first.isBusy(), qPrintable(first.findChild<QLabel*>("domainBuilderStatus")->text()));
    QTRY_COMPARE_WITH_TIMEOUT(prepared.count(), 1, 30000);
    QVERIFY2(first.inspectionReport().value("prepared_verified").toBool(), qPrintable(first.findChild<QLabel*>("domainBuilderStatus")->text()));
    const auto admitted = project.modelDraft().domainPreparation;
    QCOMPARE(second.draftState(), admitted);
    auto* inspector = first.findChild<PreparedDomainInspector*>();
    QVERIFY(inspector);
    auto* tree = inspector->findChild<QTreeWidget*>("domainInspectionLevels");
    QCOMPARE(tree->topLevelItemCount(), 1);
    QCOMPARE(tree->topLevelItem(0)->childCount(), 1);
    QCOMPARE(tree->topLevelItem(0)->child(0)->childCount(), 1);
    QVERIFY(inspector->selectLevel("quay"));
    auto* preview = first.findChild<QWidget*>("domainGeometryPreview");
    QCOMPARE(preview->property("selectedLevelId").toString(), QStringLiteral("quay"));
    QCOMPARE(preview->property("hierarchyRegionCount").toInt(), 2);
    QVERIFY(preview->property("meshPreviewEdgeCount").toLongLong() > 0);
    QVERIFY(preview->property("meshPreviewEdgeCount").toLongLong() <= 24000);
    QVERIFY(first.findChild<QLabel*>("domainInspectionMesh")->text().contains("1 bottom (south)"));
    const auto triangles = first.inspectionReport().value("mesh").toObject().value("triangle_count").toInteger();
    QVERIFY(triangles > 128); // Real child-driven mesh adaptation, verified by shared topology admission.
    first.findChild<QCheckBox*>("domainPreviewMeshVisible")->setChecked(false);
    first.findChild<QCheckBox*>("domainPreviewHierarchyVisible")->setChecked(false);
    QVERIFY(!preview->property("meshVisible").toBool());
    QVERIFY(!preview->property("hierarchyVisible").toBool());
    QCOMPARE(project.modelDraft().domainPreparation, admitted); // Display controls do not dirty authoring.
    first.findChild<QSpinBox*>("domainRefinement")->setValue(2);
    // Spin-box valueChanged keeps typing local; editingFinished and the shared
    // Save/Run guard publish the completed authoring command. The inspection
    // must already stop showing the old geometry while this edit is pending.
    QVERIFY(first.hasPendingDraft());
    QCOMPARE(project.modelDraft().domainPreparation, admitted);
    QVERIFY(!first.inspectionReport().value("prepared_verified").toBool());
    QCOMPARE(preview->property("meshPreviewEdgeCount").toLongLong(), 0);
    QVERIFY2(first.commitPendingDraft(&error), qPrintable(error));
    QVERIFY(!first.hasPendingDraft());
    QVERIFY(project.modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
    QVERIFY(!first.inspectionReport().value("prepared_verified").toBool());
    QCOMPARE(second.draftState(), first.draftState());
    QVERIFY(project.undo());
    QCOMPARE(first.draftState(), admitted);
    QCOMPARE(second.draftState(), admitted);
    QVERIFY(!first.inspectionReport().value("prepared_verified").toBool()); // Undo never reopens external assets.
    QVERIFY(project.redo());
    QVERIFY(project.undo());
    const auto saved = temporary.filePath("inspection.tsunamiproj");
    QVERIFY2(project.saveProject(saved, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(saved, &error, true), qPrintable(error));
    DomainBuilderWidget restored;
    restored.setProject(&reopened);
    QCOMPARE(restored.draftState(), admitted);
    QSignalSpy verified(&restored, &DomainBuilderWidget::workFinished);
    restored.findChild<QPushButton*>("domainVerifySavedButton")->click();
    QTRY_COMPARE_WITH_TIMEOUT(verified.count(), 1, 30000);
    QVERIFY2(restored.inspectionReport().value("prepared_verified").toBool(), qPrintable(restored.findChild<QLabel*>("domainBuilderStatus")->text()));
    QVERIFY(restored.findChild<PreparedDomainInspector*>()->selectLevel("harbour"));
    QCOMPARE(restored.findChild<QWidget*>("domainGeometryPreview")->property("selectedLevelId").toString(), QStringLiteral("harbour"));
    QCOMPARE(restored.inspectionReport().value("mesh").toObject().value("triangle_count").toInteger(), triangles);
}

void DomainInspectionWorkflowTests::cancelledAndSupersededChecksNeverPublish()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("source.asc");
    QVERIFY(writeSource(source));
    QString error;
    const auto projectOwner = QSharedPointer<Project>::create();
    QVERIFY2(retirement_.installProject(projectOwner, &error), qPrintable(error));
    Project& project = *projectOwner;
    DomainBuilderWidget builder;
    builder.setProject(&project);
    auto state = stateFor(builder, source, temporary.filePath("prepared"));
    QVERIFY2(builder.setDraftState(state, &error), qPrintable(error));
    QVERIFY2(builder.commitPendingDraft(&error), qPrintable(error));
    QSignalSpy checked(&builder, &DomainBuilderWidget::inspectionFinished);
    QVERIFY2(builder.inspectSource(&error), qPrintable(error));
    builder.cancelWork();
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 30000);
    QVERIFY(!builder.inspectionReport().value("source_checked").toBool());
    QVERIFY2(builder.inspectSource(&error), qPrintable(error));
    auto remote = project.modelDraft();
    remote.domainPreparation.insert("crop_enabled", true);
    remote.domainPreparation.insert("crop_rows", 4);
    remote.domainPreparation.insert("crop_columns", 4);
    QVERIFY2(project.setModelDraft(remote, &error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 2, 30000);
    QVERIFY(!builder.inspectionReport().value("source_checked").toBool());
    QCOMPARE(builder.draftState(), remote.domainPreparation);
    QVERIFY(!QFile::exists(temporary.filePath("prepared")));
    QVERIFY2(builder.inspectSource(&error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 3, 30000);
    QVERIFY(builder.inspectionReport().value("source_checked").toBool());
    QCOMPARE(builder.inspectionReport().value("root_cells").toInteger(), 16);
}


void DomainInspectionWorkflowTests::geographicDraftRemainsSaveableAndUndoableButCannotPrepare()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("source.asc");
    QVERIFY(writeSource(source));
    Project project;
    DomainBuilderWidget first, second;
    first.setProject(&project); second.setProject(&project);
    auto cartesian = stateFor(first, source, temporary.filePath("prepared"));
    cartesian.insert("horizontal_crs", "ORG:Survey Cartesian metres v1");
    QString error;
    QVERIFY2(first.setDraftState(cartesian, &error), qPrintable(error));
    QVERIFY2(first.commitPendingDraft(&error), qPrintable(error));
    auto geographic = cartesian;
    geographic.insert("horizontal_crs", "EPSG:4326");
    QVERIFY2(first.setDraftState(geographic, &error), qPrintable(error));
    QVERIFY2(first.commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(second.draftState(), geographic);
    QVERIFY(hasError(first, "Geographic CRS"));
    const auto saved = temporary.filePath("geographic-draft.tsunamiproj");
    QVERIFY2(project.saveProject(saved, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    QVERIFY(project.undo());
    QCOMPARE(first.draftState(), cartesian); QCOMPARE(second.draftState(), cartesian);
    QVERIFY(!hasError(first, "Geographic CRS"));
    QVERIFY(project.redo());
    QCOMPARE(first.draftState(), geographic);
    const auto reopened = QSharedPointer<Project>::create();
    QVERIFY2(reopened->loadProject(saved, &error, true), qPrintable(error));
    QVERIFY2(retirement_.installProject(reopened, &error), qPrintable(error));
    DomainBuilderWidget restored;
    restored.setProject(reopened.data());
    QCOMPARE(restored.draftState(), geographic);
    QVERIFY(hasError(restored, "Geographic CRS"));
    QSignalSpy checked(&restored, &DomainBuilderWidget::inspectionFinished);
    QVERIFY2(restored.inspectSource(&error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 30000);
    QVERIFY(restored.inspectionReport().value("source_checked").toBool());
    QVERIFY(hasError(restored, "Geographic CRS"));
    const auto report = restored.findChild<QLabel*>("domainInspectionReport")->text();
    QVERIFY(report.contains("source units"));
    QVERIFY(!report.contains("Geometry preflight passed"));
    QSignalSpy finished(&restored, &DomainBuilderWidget::workFinished);
    restored.findChild<QPushButton*>("domainPrepareButton")->click();
    QVERIFY2(restored.isBusy(), qPrintable(restored.findChild<QLabel*>("domainBuilderStatus")->text()));
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QVERIFY(restored.findChild<QLabel*>("domainBuilderStatus")->text().contains("Geographic CRS"));
    QVERIFY(!QFile::exists(temporary.filePath("prepared")));
    QCOMPARE(restored.draftState(), geographic);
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
    QCoreApplication::setApplicationName(QStringLiteral("DomainInspectionWorkflow-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    DomainInspectionWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "DomainInspectionWorkflowTests.moc"
