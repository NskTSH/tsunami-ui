#include "ui/DomainBuilderWidget.h"
#include "ui/DomainHierarchyEditor.h"
#include "model/Project.h"
#include "model/ScenarioDocument.h"
#include "UiRetirementTestOwner.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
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
QJsonObject FullDraft(DomainBuilderWidget& builder)
{
    auto state = builder.draftState();
    state.insert("source_path", "missing-survey.asc");
    state.insert("output_directory", "future-prepared-domain");
    state.insert("horizontal_crs", "EPSG:32654");
    state.insert("vertical_datum", "MSL");
    state.insert("crop_enabled", true);
    state.insert("crop_row", 7);
    state.insert("crop_column", 8);
    state.insert("crop_rows", 40);
    state.insert("crop_columns", 50);
    state.insert("refinement_ratio", 3);
    state.insert("build_mesh", true);
    state.insert("definition_enabled", true);
    auto definition = state.value("definition").toObject();
    definition.insert("levels", QJsonArray{QJsonObject{{"id", "harbour"}, {"parent", "root"},
        {"row", 2}, {"column", 3}, {"rows", 4}, {"columns", 5}, {"ratio", 2}}});
    auto adaptation = definition.value("adaptation").toObject();
    adaptation.insert("enabled", true);
    adaptation.insert("coast_band_m", 2.5);
    adaptation.insert("slope_threshold", 0.5);
    adaptation.insert("target_size", 2.0);
    definition.insert("adaptation", adaptation);
    state.insert("definition", definition);
    auto runup = state.value("runup").toObject();
    runup.insert("solver_id", "prepared-adaptive-dg-cpu");
    runup.insert("still_water_level", 3.5);
    runup.insert("step_seconds", 0.025);
    runup.insert("steps", 75);
    runup.insert("max_cfl", 0.2);
    runup.insert("hierarchy_time_stepping", "local");
    runup.insert("dry_depth", 1e-9);
    runup.insert("dynamic_adaptation", true);
    runup.insert("adaptation_interval", 8);
    runup.insert("maximum_refinement_levels", 3);
    runup.insert("maximum_elements", 15000);
    runup.insert("refine_threshold", 0.03);
    runup.insert("coarsen_threshold", 0.005);
    runup.insert("refine_wet_front", false);
    runup.insert("patch_enabled", false);
    runup.insert("interface_column", 9);
    runup.insert("patch_ratio", 4);
    runup.insert("source_license", "CC0 survey");
    runup.insert("source_version", "survey-2026");
    runup.insert("wave_enabled", true);
    runup.insert("center_x", 124.25);
    runup.insert("center_y", 325.75);
    runup.insert("semi_axis_x", 40.0);
    runup.insert("semi_axis_y", 15.0);
    runup.insert("amplitude", 1.25);
    runup.insert("rotation_degrees", 27.5);
    state.insert("runup", runup);
    return state;
}
}

class DomainDraftWorkflowTests : public QObject
{
    Q_OBJECT
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
    void emptyBindingDoesNotCreateChanges();
    void allOptionsShareUndoAndRedo();
    void projectSaveAndOpenRestoreFullDraft();
    void invalidRestoreIsTransactional();
    void pendingRegionIsCommittedAndInvalidEditPreserved();
    void concurrentEditsRequireExplicitReload();
    void savedDomainRequiresExplicitAdmission();
    void numericPrecisionAndAuthoringInconsistencySurvive();
    void incompleteNumericInputBlocksCommitAndCanBeDiscarded();
    void prepareVerifyAndSaveScenarioPreserveSharedAuthoring();
};

void DomainDraftWorkflowTests::emptyBindingDoesNotCreateChanges()
{
    Project project;
    const bool dirty = project.isDirty();
    DomainBuilderWidget first, second;
    first.setProject(&project);
    second.setProject(&project);
    QVERIFY(project.modelDraft().domainPreparation.isEmpty());
    QCOMPARE(project.isDirty(), dirty);
    QVERIFY(!project.canUndo());
    QVERIFY(!first.hasPendingDraft());
    QVERIFY(!second.hasPendingDraft());
    QVERIFY(first.findChild<QDoubleSpinBox*>("domainTimeStep")->isEnabled());
}

void DomainDraftWorkflowTests::allOptionsShareUndoAndRedo()
{
    Project project;
    DomainBuilderWidget first, second;
    first.setProject(&project);
    second.setProject(&project);
    const auto initial = first.draftState();
    const auto state = FullDraft(first);
    QString error;
    QVERIFY2(first.setDraftState(state, &error), qPrintable(error));
    QVERIFY(first.hasPendingDraft());
    QVERIFY(project.modelDraft().domainPreparation.isEmpty());
    QVERIFY2(first.commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(project.modelDraft().domainPreparation, state);
    QCOMPARE(second.draftState(), state);
    QVERIFY(!first.hasPendingDraft());
    QVERIFY(!second.hasPendingDraft());
    QVERIFY(project.undo());
    QCOMPARE(first.draftState(), initial);
    QCOMPARE(second.draftState(), initial);
    QVERIFY(project.modelDraft().domainPreparation.isEmpty());
    QVERIFY(project.redo());
    QCOMPARE(first.draftState(), state);
    QCOMPARE(second.draftState(), state);
    QVERIFY(!project.canRedo());
}

void DomainDraftWorkflowTests::projectSaveAndOpenRestoreFullDraft()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("survey.asc");
    QFile grid(source);
    QVERIFY(grid.open(QIODevice::WriteOnly));
    QVERIFY(grid.write("ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-1 -1\n-1 -1\n") > 0);
    grid.close();
    Project project;
    DomainBuilderWidget first;
    first.setProject(&project);
    auto state = FullDraft(first);
    state.insert("source_path", source);
    state.insert("output_directory", temporary.filePath("future-domain"));
    QString error;
    QVERIFY2(first.setDraftState(state, &error), qPrintable(error));
    QVERIFY2(first.commitPendingDraft(&error), qPrintable(error));
    const auto path = temporary.filePath("authoring.tsunamiproj");
    QVERIFY2(project.saveProject(path, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error, true), qPrintable(error));
    DomainBuilderWidget second;
    second.setProject(&reopened);
    QCOMPARE(second.draftState(), state);
    QVERIFY(!second.hasPendingDraft());
    QVERIFY(!reopened.isDirty());
}

void DomainDraftWorkflowTests::invalidRestoreIsTransactional()
{
    Project project;
    DomainBuilderWidget builder;
    builder.setProject(&project);
    const auto initial = builder.draftState();
    QString error;
    for (const QJsonValue& bad : {QJsonValue(-1), QJsonValue(1.5), QJsonValue("2")}) {
        auto state = initial;
        state.insert("crop_rows", bad);
        QVERIFY(!builder.setDraftState(state, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(builder.draftState(), initial);
        QVERIFY(!builder.hasPendingDraft());
        QVERIFY(project.modelDraft().domainPreparation.isEmpty());
    }
    auto state = initial;
    auto runup = state.value("runup").toObject();
    runup.insert("maximum_elements", 20001);
    state.insert("runup", runup);
    QVERIFY(!builder.setDraftState(state, &error));
    QCOMPARE(builder.draftState(), initial);
    state = initial;
    state.insert("surprise", true);
    QVERIFY(!builder.setDraftState(state, &error));
    QCOMPARE(builder.draftState(), initial);
}

void DomainDraftWorkflowTests::pendingRegionIsCommittedAndInvalidEditPreserved()
{
    Project project;
    DomainBuilderWidget builder;
    builder.setProject(&project);
    QString error;
    QVERIFY2(builder.setDraftState(FullDraft(builder), &error), qPrintable(error));
    QVERIFY2(builder.commitPendingDraft(&error), qPrintable(error));
    auto* hierarchy = builder.findChild<DomainHierarchyEditor*>();
    auto* tree = builder.findChild<QTreeWidget*>("domainHierarchyTree");
    tree->setCurrentItem(tree->topLevelItem(0)->child(0));
    builder.findChild<QSpinBox*>("domainRegionRatio")->setValue(4);
    QVERIFY(hierarchy->hasPendingEdits());
    QVERIFY(builder.hasPendingDraft());
    QVERIFY2(builder.commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(project.modelDraft().domainPreparation.value("definition").toObject().value("levels").toArray().first().toObject().value("ratio").toInt(), 4);
    const auto admitted = project.modelDraft();
    auto* id = builder.findChild<QLineEdit*>("domainRegionId");
    id->setFocus();
    id->selectAll();
    QTest::keyClicks(id, "invalid id");
    QVERIFY(hierarchy->hasPendingEdits());
    QVERIFY(!builder.commitPendingDraft(&error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(id->text(), QStringLiteral("invalid id"));
    QCOMPARE(project.modelDraft(), admitted);
    builder.discardPendingDraft();
    QVERIFY(!builder.hasPendingDraft());
    QCOMPARE(project.modelDraft(), admitted);
}

void DomainDraftWorkflowTests::concurrentEditsRequireExplicitReload()
{
    Project project;
    DomainBuilderWidget first, second;
    first.setProject(&project);
    second.setProject(&project);
    auto* local = second.findChild<QLineEdit*>("domainHorizontalCrs");
    local->setText("local unfinished CRS");
    QVERIFY(second.hasPendingDraft());
    QString error;
    auto shared = FullDraft(first);
    QVERIFY(first.setDraftState(shared, &error));
    QVERIFY2(first.commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(local->text(), QStringLiteral("local unfinished CRS"));
    QVERIFY(!second.commitPendingDraft(&error));
    QCOMPARE(project.modelDraft().domainPreparation, shared);
    second.discardPendingDraft();
    QCOMPARE(second.draftState(), shared);
    QVERIFY(!second.hasPendingDraft());
    local->setText("another pending CRS");
    auto independent = project.modelDraft();
    independent.rfProfile.notes = QStringLiteral("Updated construction dossier");
    QVERIFY2(project.setModelDraft(independent, &error), qPrintable(error));
    QCOMPARE(local->text(), QStringLiteral("another pending CRS"));
    QVERIFY2(second.commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(project.modelDraft().rfProfile.notes, independent.rfProfile.notes);
}

void DomainDraftWorkflowTests::savedDomainRequiresExplicitAdmission()
{
    Project project;
    DomainBuilderWidget builder;
    auto draft = project.modelDraft();
    draft.domainPreparation = FullDraft(builder);
    draft.domainPreparation.insert("prepared_manifest_path", "missing-prepared-domain.json");
    QString error;
    QVERIFY2(project.setModelDraft(draft, &error), qPrintable(error));
    QSignalSpy finished(&builder, &DomainBuilderWidget::workFinished);
    builder.setProject(&project);
    QVERIFY(!builder.isBusy());
    QCOMPARE(finished.count(), 0);
    QVERIFY(builder.findChild<QPushButton*>("domainVerifySavedButton")->isEnabled());
    QVERIFY(!builder.findChild<QPushButton*>("domainSaveScenarioButton")->isEnabled());
    builder.findChild<QPushButton*>("domainVerifySavedButton")->click();
    QVERIFY(!builder.isBusy());
    QVERIFY(builder.findChild<QLabel*>("domainBuilderStatus")->text().contains("does not exist"));
    QCOMPARE(builder.draftState(), draft.domainPreparation);
    builder.findChild<QLineEdit*>("domainHorizontalCrs")->setText("LOCAL_METRES");
    QVERIFY2(builder.commitPendingDraft(&error), qPrintable(error));
    QVERIFY(project.modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
    QVERIFY(!builder.findChild<QPushButton*>("domainVerifySavedButton")->isEnabled());
    QVERIFY(project.undo());
    QCOMPARE(builder.draftState(), draft.domainPreparation);
    QVERIFY(!builder.isBusy());
    QVERIFY(!builder.findChild<QPushButton*>("domainSaveScenarioButton")->isEnabled());
}

void DomainDraftWorkflowTests::numericPrecisionAndAuthoringInconsistencySurvive()
{
    Project project;
    DomainBuilderWidget first, second;
    first.setProject(&project);
    second.setProject(&project);
    auto state = FullDraft(first);
    auto runup = state.value("runup").toObject();
    runup.insert("still_water_level", 1e11);
    runup.insert("step_seconds", 1e-12);
    runup.insert("center_x", 0.12345678901234567);
    runup.insert("semi_axis_x", 1e-12);
    runup.insert("amplitude", -1e11);
    runup.insert("max_cfl", 0.4);
    runup.insert("coarsen_threshold", 0.1);
    runup.insert("boundary_model", "absorbing");
    runup.insert("patch_enabled", true);
    state.insert("runup", runup);
    state.insert("definition_enabled", false);
    QString error;
    QVERIFY2(first.setDraftState(state, &error), qPrintable(error));
    QCOMPARE(first.draftState(), state);
    QVERIFY2(first.commitPendingDraft(&error), qPrintable(error));
    QCOMPARE(second.draftState(), state);
    second.findChild<QLineEdit*>("domainSourceVersion")->setText("only provenance changes");
    QVERIFY2(second.commitPendingDraft(&error), qPrintable(error));
    auto expected = state.value("runup").toObject();
    expected.insert("source_version", "only provenance changes");
    state.insert("runup", expected);
    QCOMPARE(project.modelDraft().domainPreparation, state);
    QCOMPARE(first.draftState(), state);
}

void DomainDraftWorkflowTests::incompleteNumericInputBlocksCommitAndCanBeDiscarded()
{
    Project project;
    DomainBuilderWidget builder;
    builder.setProject(&project);
    auto* spin = builder.findChild<QSpinBox*>("domainCropRows");
    spin->findChild<QLineEdit*>()->setText("-");
    QVERIFY(!spin->hasAcceptableInput());
    QVERIFY(builder.hasPendingDraft());
    QString error;
    QVERIFY(!builder.commitPendingDraft(&error));
    QVERIFY(!error.isEmpty());
    QVERIFY(project.modelDraft().domainPreparation.isEmpty());
    QCOMPARE(spin->findChild<QLineEdit*>()->text(), QStringLiteral("-"));
    builder.discardPendingDraft();
    QVERIFY(spin->hasAcceptableInput());
    QVERIFY(!builder.hasPendingDraft());
}

void DomainDraftWorkflowTests::prepareVerifyAndSaveScenarioPreserveSharedAuthoring()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const auto source = temporary.filePath("source.asc");
    QFile grid(source);
    QVERIFY(grid.open(QIODevice::WriteOnly));
    const auto bytes = QByteArray("ncols 8\nnrows 8\nxllcorner 0\nyllcorner 0\ncellsize 10\nNODATA_value -9999\n") +
        QByteArray("-10 -10 -10 -10 -10 -10 -10 -10\n").repeated(8);
    QCOMPARE(grid.write(bytes), bytes.size());
    grid.close();
    QString error;
    const auto projectOwner = QSharedPointer<Project>::create();
    QVERIFY2(retirement_.installProject(projectOwner, &error), qPrintable(error));
    Project& project = *projectOwner;
    DomainBuilderWidget first, second;
    first.setProject(&project);
    second.setProject(&project);
    auto state = first.draftState();
    state.insert("source_path", source);
    state.insert("output_directory", temporary.filePath("prepared"));
    state.insert("horizontal_crs", "LOCAL_METRES");
    state.insert("vertical_datum", "MSL");
    state.insert("build_mesh", true);
    auto runup = state.value("runup").toObject();
    runup.insert("wave_enabled", true);
    runup.insert("center_x", 23.25);
    runup.insert("center_y", 32.75);
    runup.insert("semi_axis_x", 5.5);
    runup.insert("semi_axis_y", 8.25);
    runup.insert("amplitude", 0.125);
    runup.insert("rotation_degrees", 12.25);
    runup.insert("source_license", "test survey");
    runup.insert("source_version", "3");
    state.insert("runup", runup);
    QVERIFY2(first.setDraftState(state, &error), qPrintable(error));
    QVERIFY2(first.commitPendingDraft(&error), qPrintable(error));
    QSignalSpy prepared(&first, &DomainBuilderWidget::workFinished);
    first.findChild<QPushButton*>("domainPrepareButton")->click();
    QVERIFY2(first.isBusy(), qPrintable(first.findChild<QLabel*>("domainBuilderStatus")->text()));
    QTRY_COMPARE_WITH_TIMEOUT(prepared.count(), 1, 30000);
    QVERIFY2(first.findChild<QLabel*>("domainBuilderStatus")->text().contains("verified"),
        qPrintable(first.findChild<QLabel*>("domainBuilderStatus")->text()));
    const auto admitted = first.draftState();
    QVERIFY(!admitted.value("prepared_manifest_path").toString().isEmpty());
    QCOMPARE(admitted.value("runup").toObject(), runup);
    QCOMPARE(second.draftState(), admitted);
    QVERIFY(!second.isBusy());
    QVERIFY(!second.findChild<QPushButton*>("domainSaveScenarioButton")->isEnabled());
    QSignalSpy verified(&second, &DomainBuilderWidget::workFinished);
    second.findChild<QPushButton*>("domainVerifySavedButton")->click();
    QTRY_COMPARE_WITH_TIMEOUT(verified.count(), 1, 30000);
    QCOMPARE(second.draftState(), admitted);
    QCOMPARE(project.modelDraft().domainPreparation, admitted);
    const auto scenario = temporary.filePath("runup.json");
    QVERIFY2(second.saveRunupScenario(scenario, &error), qPrintable(error));
    ScenarioDocument saved;
    QVERIFY2(saved.load(scenario, &error), qPrintable(error));
    QCOMPARE(saved.value("sources.0.parameters.center_x_m").toDouble(), 23.25);
    QCOMPARE(saved.value("sources.0.parameters.center_y_m").toDouble(), 32.75);
    QCOMPARE(saved.value("sources.0.parameters.amplitude_m").toDouble(), 0.125);
    second.findChild<QSpinBox*>("domainRefinement")->setValue(2);
    QVERIFY2(second.commitPendingDraft(&error), qPrintable(error));
    QVERIFY(project.modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
    QVERIFY(!second.findChild<QPushButton*>("domainVerifySavedButton")->isEnabled());
    QVERIFY(!second.saveRunupScenario(temporary.filePath("stale-runup.json"), &error));
    QVERIFY(!QFile::exists(temporary.filePath("stale-runup.json")));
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
    QCoreApplication::setApplicationName(QStringLiteral("DomainDraftWorkflow-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    DomainDraftWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "DomainDraftWorkflowTests.moc"
