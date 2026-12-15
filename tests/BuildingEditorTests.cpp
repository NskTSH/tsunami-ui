#include "LegacyWorkspaceJson.h"
#include "ui/BuildingEditor.h"
#include "ui/PropertyGrid.h"
#include "model/ModelDraft.h"
#include "model/Project.h"
#include "model/WorkspaceDocument.h"

#include <QDir>
#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

namespace {
BuildingModel Building(const QString& id, const QString& name)
{
    BuildingModel building;
    building.id = id; building.name = name;
    building.horizontalCrs = QStringLiteral("local Cartesian metres");
    building.verticalDatum = QStringLiteral("local project datum");
    building.footprint = {{10, 20}, {20, 20}, {20, 30}, {10, 30}};
    building.height = 12;
    return building;
}
QLineEdit* Edit(BuildingEditor& editor, const char* name)
{
    return editor.findChild<QLineEdit*>(QString::fromLatin1(name));
}
QPushButton* Action(BuildingEditor& editor, const char* name)
{
    return editor.findChild<QPushButton*>(QString::fromLatin1(name));
}
QString TableText(QTableWidget* table, int row, int column)
{
    return table->item(row, column)->text();
}
}

class BuildingEditorTests : public QObject
{
    Q_OBJECT
private slots:
    void propertyGridsKeepEditorsAcrossSelectionAndCollapse();
    void buttonsApplySharedProjectAndUndoRedo();
    void invalidGeometryAndNumericTextRemainPending();
    void sameBuildingConflictsPreserveLocalDraft();
    void unrelatedObjectsAndProfileChangesMerge();
    void rfObjectKindStoresCodesAndReportsUnknown();
    void rfReferencesCasesAndProjectRoundTrip();
    void profileConflictRejectsWholeAtomicCommit();
    void duplicateRemoveAndStableIds();
};

void BuildingEditorTests::propertyGridsKeepEditorsAcrossSelectionAndCollapse()
{
    Project project;
    BuildingEditor editor;
    editor.setProject(&project);
    QVERIFY(editor.addBuilding(Building("a", "Harbor store")));
    QVERIFY(editor.addBuilding(Building("b", "Pump station")));

    auto* buildingGrid = editor.findChild<PropertyGrid*>("buildingPropertyGrid");
    auto* rfGrid = editor.findChild<PropertyGrid*>("rfDesignBasisPropertyGrid");
    QVERIFY(buildingGrid);
    QVERIFY(rfGrid);
    const auto categoryNames = [](const PropertyGrid* grid) {
        QStringList names;
        for (int i = 0; i < grid->topLevelItemCount(); ++i)
            names.append(grid->topLevelItem(i)->text(0));
        return names;
    };
    QCOMPARE(categoryNames(buildingGrid), QStringList({"Identity", "Coordinates", "Geometry", "Flow and structure", "Notes"}));
    QCOMPARE(categoryNames(rfGrid), QStringList({"Profile", "Review", "Basis and notes"}));

    const QStringList buildingNames{
        "building_id", "building_name", "building_type", "building_purpose", "building_horizontal_crs",
        "building_vertical_datum", "building_footprint", "buildingFootprintPreview", "building_base_elevation",
        "building_height", "building_floor_elevation", "building_openings_fraction", "building_orientation_degrees",
        "building_representation", "building_material", "building_foundation", "building_structural_reference",
        "building_geometry_source", "building_notes"
    };
    const QStringList rfNames{
        "rfProfile_profile_id", "rfProfile_profile_version", "rfProfile_object_kind", "rfProfile_project_stage",
        "rfProfile_project_date", "rfProfile_classification_system", "rfProfile_object_class", "rfProfile_reviewed_by",
        "rfProfile_reviewed_on", "rfProfile_catalogCheckedOn", "rfProfile_application_basis", "rfProfile_notes"
    };
    QHash<QString, QWidget*> editors;
    const auto collectEditors = [&editors](PropertyGrid* grid, const QStringList& names) {
        for (const auto& name : names) {
            auto* widget = grid->findChild<QWidget*>(name);
            QVERIFY2(widget, qPrintable(name));
            editors.insert(name, widget);
        }
    };
    collectEditors(buildingGrid, buildingNames);
    collectEditors(rfGrid, rfNames);
    QCOMPARE(editors.size(), buildingNames.size() + rfNames.size());
    auto* id = Edit(editor, "building_id");
    auto* name = Edit(editor, "building_name");
    QVERIFY(id && id->isReadOnly());
    QVERIFY(name);
    QVERIFY(editor.findChild<QComboBox*>("building_representation"));
    QCOMPARE(buildingGrid->itemWidget(buildingGrid->topLevelItem(0)->child(1), 1), name);
    QCOMPARE(name->text(), QStringLiteral("Pump station"));

    auto* geometry = buildingGrid->topLevelItem(2);
    auto* footprintRow = geometry->child(0);
    auto* previewRow = geometry->child(1);
    QVERIFY(footprintRow && footprintRow->isFirstColumnSpanned());
    QVERIFY(previewRow && previewRow->isFirstColumnSpanned());
    auto* footprintGroup = buildingGrid->itemWidget(footprintRow, 0);
    QVERIFY(footprintGroup && footprintGroup->isAncestorOf(editors.value("building_footprint")));
    QCOMPARE(buildingGrid->itemWidget(previewRow, 0), editors.value("buildingFootprintPreview"));
    geometry->setExpanded(false);
    QVERIFY(editor.selectBuilding("a"));
    geometry->setExpanded(true);
    for (auto it = editors.cbegin(); it != editors.cend(); ++it)
        QCOMPARE(editor.findChild<QWidget*>(it.key()), it.value());
    QCOMPARE(name->text(), QStringLiteral("Harbor store"));
    QVERIFY(!editor.hasPendingEdits());
}

void BuildingEditorTests::buttonsApplySharedProjectAndUndoRedo()
{
    Project project;
    BuildingEditor first, second;
    first.setProject(&project); second.setProject(&project);
    QSignalSpy projectChanges(&project, &Project::modelDraftChanged);
    Action(first, "buildingAdd")->click();
    QVERIFY(first.hasPendingEdits());
    QVERIFY(project.modelDraft().buildings.isEmpty());
    Edit(first, "building_name")->setText(QStringLiteral("Shelter A"));
    Edit(first, "building_height")->setText(QStringLiteral("18.25"));
    Edit(first, "building_floor_elevation")->setText(QStringLiteral("2.5"));
    Edit(first, "building_material")->setText(QStringLiteral("reinforced concrete"));
    const QString id = first.selectedBuildingId();
    QVERIFY(!id.isEmpty());
    Action(first, "buildingApply")->click();
    QVERIFY(!first.hasPendingEdits());
    QCOMPARE(project.modelDraft().buildings.size(), 1);
    QCOMPARE(project.modelDraft().buildings.first().id, id);
    QCOMPARE(project.modelDraft().buildings.first().height, 18.25);
    QCOMPARE(*project.modelDraft().buildings.first().floorElevation, 2.5);
    QCOMPARE(second.findChild<QListWidget*>("buildingCatalog")->count(), 1);
    QVERIFY(second.selectBuilding(id));
    QCOMPARE(Edit(second, "building_name")->text(), QStringLiteral("Shelter A"));
    QVERIFY(first.findChild<QWidget*>("buildingFootprintPreview"));
    QVERIFY(project.undo());
    QVERIFY(project.modelDraft().buildings.isEmpty());
    QCOMPARE(first.findChild<QListWidget*>("buildingCatalog")->count(), 0);
    QCOMPARE(second.findChild<QListWidget*>("buildingCatalog")->count(), 0);
    QVERIFY(project.redo());
    QCOMPARE(project.modelDraft().buildings.first().id, id);
    QCOMPARE(projectChanges.count(), 3);
    QVERIFY(second.selectBuilding(id));
    QCOMPARE(Edit(second, "building_height")->text(), QStringLiteral("18.25"));
}

void BuildingEditorTests::invalidGeometryAndNumericTextRemainPending()
{
    Project project;
    BuildingEditor editor;
    editor.setProject(&project);
    QString error;
    QVERIFY2(editor.addBuilding(Building("a", "Building A"), &error), qPrintable(error));
    const auto before = project.modelDraft().toJson();
    auto* footprint = editor.findChild<QPlainTextEdit*>("building_footprint");
    footprint->setPlainText(QStringLiteral("0 0\n10 10\n0 10\n10 0"));
    QVERIFY(editor.hasPendingEdits());
    QVERIFY(!editor.prepareForProjectSave(&error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(project.modelDraft().toJson(), before);
    QCOMPARE(footprint->toPlainText(), QStringLiteral("0 0\n10 10\n0 10\n10 0"));
    editor.discardPendingEdits();
    QVERIFY(!editor.hasPendingEdits());
    Edit(editor, "building_height")->setText(QStringLiteral("not a number"));
    QVERIFY(!editor.commitPendingEdits(&error));
    QVERIFY(error.contains(QStringLiteral("finite")));
    QCOMPARE(Edit(editor, "building_height")->text(), QStringLiteral("not a number"));
    QCOMPARE(project.modelDraft().toJson(), before);
    editor.discardPendingEdits();
    Edit(editor, "building_openings_fraction")->setText(QStringLiteral("1.5"));
    QVERIFY(!editor.commitPendingEdits(&error));
    QCOMPARE(project.modelDraft().toJson(), before);
}

void BuildingEditorTests::sameBuildingConflictsPreserveLocalDraft()
{
    Project project;
    BuildingEditor first, second;
    first.setProject(&project); second.setProject(&project);
    QVERIFY(first.addBuilding(Building("a", "Original")));
    QVERIFY(second.selectBuilding("a"));
    Edit(first, "building_name")->setText(QStringLiteral("Local unfinished name"));
    Edit(second, "building_name")->setText(QStringLiteral("Remote committed name"));
    QString error;
    QVERIFY2(second.commitPendingEdits(&error), qPrintable(error));
    QCOMPARE(Edit(first, "building_name")->text(), QStringLiteral("Local unfinished name"));
    QVERIFY(first.hasPendingEdits());
    QVERIFY(!first.commitPendingEdits(&error));
    QVERIFY(error.contains(QStringLiteral("another view")));
    QCOMPARE(project.modelDraft().buildings.first().name, QStringLiteral("Remote committed name"));
    first.discardPendingEdits();
    QCOMPARE(Edit(first, "building_name")->text(), QStringLiteral("Remote committed name"));
    QVERIFY(project.undo());
    QCOMPARE(Edit(first, "building_name")->text(), QStringLiteral("Original"));
}

void BuildingEditorTests::unrelatedObjectsAndProfileChangesMerge()
{
    Project project;
    BuildingEditor editor;
    editor.setProject(&project);
    QVERIFY(editor.addBuilding(Building("a", "A")));
    QVERIFY(editor.addBuilding(Building("b", "B")));
    QVERIFY(editor.selectBuilding("a"));
    Edit(editor, "building_height")->setText(QStringLiteral("25"));
    auto remote = project.modelDraft();
    remote.buildings[1].name = QStringLiteral("Remote B");
    remote.rfProfile.notes = QStringLiteral("Current profile note");
    QVERIFY(project.setModelDraft(remote));
    QVERIFY(editor.hasPendingEdits());
    QCOMPARE(Edit(editor, "building_height")->text(), QStringLiteral("25"));
    QString error;
    QVERIFY2(editor.commitPendingEdits(&error), qPrintable(error));
    QCOMPARE(project.modelDraft().buildings[0].height, 25.0);
    QCOMPARE(project.modelDraft().buildings[1].name, QStringLiteral("Remote B"));
    QCOMPARE(project.modelDraft().rfProfile.notes, QStringLiteral("Current profile note"));
    QCOMPARE(project.modelDraft().domainPreparation, remote.domainPreparation);
}

void BuildingEditorTests::rfObjectKindStoresCodesAndReportsUnknown()
{
    Project project;
    BuildingEditor editor;
    editor.setProject(&project);
    auto* kind = editor.findChild<QComboBox*>("rfProfile_object_kind");
    QVERIFY(kind);
    QVERIFY(!kind->isEditable());
    const QStringList codes{"ordinary_coastal_building", "hydraulic_structure", "bridge",
        "special_structure", "evacuation_structure"};
    QCOMPARE(kind->count(), codes.size());
    for (const auto& code : codes) {
        const int index = kind->findData(code);
        QVERIFY2(index >= 0, qPrintable(code));
        QVERIFY(kind->itemText(index) != code);
    }
    QCOMPARE(kind->currentData().toString(), codes.first());
    QVERIFY(!editor.hasPendingEdits());
    kind->setCurrentIndex(kind->findData(QStringLiteral("bridge")));
    QString error;
    QVERIFY2(editor.commitPendingEdits(&error), qPrintable(error));
    QCOMPARE(project.modelDraft().rfProfile.toJson().value("object_kind").toString(), QStringLiteral("bridge"));

    // Cover the editor's fallback without bypassing the project's model setter.
    const QString unknown = QStringLiteral("legacy-object");
    ModelDraft accepted = project.modelDraft();
    accepted.rfProfile.objectKind = unknown;
    editor.setSharedAuthoringCommit([](QString*) { return false; });
    editor.acceptSharedModel(accepted);
    QCOMPARE(kind->count(), codes.size() + 1);
    QCOMPARE(kind->currentData().toString(), unknown);
    QVERIFY(kind->currentText().contains(unknown));
    QVERIFY(editor.findChild<QLabel*>("buildingEditorStatus")->text().contains(unknown));
    QVERIFY(!editor.hasPendingEdits());

    Edit(editor, "rfProfile_project_stage")->setText(QStringLiteral("Detailed design"));
    ModelDraft base, proposed;
    QVERIFY(!editor.capturePendingModel(base, proposed, &error));
    QVERIFY2(error.contains(unknown), qPrintable(error));
    QCOMPARE(kind->currentData().toString(), unknown);

    kind->setCurrentIndex(kind->findData(QStringLiteral("hydraulic_structure")));
    QVERIFY2(editor.capturePendingModel(base, proposed, &error), qPrintable(error));
    QCOMPARE(proposed.rfProfile.objectKind, QStringLiteral("hydraulic_structure"));
    editor.acceptSharedModel(proposed);
    QCOMPARE(kind->count(), codes.size());

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto legacy = QJsonDocument::fromJson(WorkspaceDocument().encode()).object();
    DropSchemaEightFields(legacy);
    legacy.insert("schema_version", 7);
    auto draft = legacy.value("model_draft").toObject();
    auto profile = draft.value("rf_profile").toObject();
    profile.insert("object_kind", unknown);
    draft.insert("rf_profile", profile);
    legacy.insert("model_draft", draft);
    QFile legacyProject(directory.filePath(QStringLiteral("legacy.tsunamiproj")));
    QVERIFY(legacyProject.open(QIODevice::WriteOnly));
    const auto bytes = QJsonDocument(legacy).toJson(QJsonDocument::Compact);
    QCOMPARE(legacyProject.write(bytes), bytes.size());
    legacyProject.close();
    QVERIFY(!project.loadProject(legacyProject.fileName(), &error));
    QVERIFY2(error.contains(unknown), qPrintable(error));
    QCOMPARE(project.modelDraft().rfProfile.objectKind, QStringLiteral("bridge"));
}

void BuildingEditorTests::rfReferencesCasesAndProjectRoundTrip()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Project project;
    BuildingEditor editor;
    editor.setProject(&project);
    QVERIFY(editor.addBuilding(Building("a", QStringLiteral("Береговое здание"))));
    const auto originalAmendments = project.modelDraft().rfProfile.references.first().amendments;
    auto* kind = editor.findChild<QComboBox*>("rfProfile_object_kind");
    QVERIFY(kind);
    kind->setCurrentIndex(kind->findData(QStringLiteral("bridge")));
    Edit(editor, "rfProfile_project_stage")->setText(QStringLiteral("Design draft"));
    Edit(editor, "rfProfile_project_date")->setText(QStringLiteral("2026-11-06"));
    editor.findChild<QPlainTextEdit*>("rfProfile_application_basis")->setPlainText(QStringLiteral("Agreed coastal building scope"));
    auto* references = editor.findChild<QTableWidget*>("rfProfileReferences");
    QVERIFY(references->rowCount() >= 3);
    references->item(0, 4)->setText(QStringLiteral("4.4.3; 5.4.9"));
    references->item(0, 7)->setText(QStringLiteral("applicable"));
    Action(editor, "rfCaseAdd")->click();
    auto* cases = editor.findChild<QTableWidget*>("rfProfileCases");
    QCOMPARE(cases->rowCount(), 1);
    cases->item(0, 1)->setText(QStringLiteral("Inundation direction A"));
    cases->item(0, 2)->setText(QStringLiteral("270"));
    cases->item(0, 3)->setText(QStringLiteral("2.5"));
    cases->item(0, 4)->setText(QStringLiteral("Scenario source: agreed input"));
    QString error;
    QVERIFY2(editor.commitPendingEdits(&error), qPrintable(error));
    QCOMPARE(project.modelDraft().rfProfile.references.first().clauses, QStringList({"4.4.3", "5.4.9"}));
    QCOMPARE(project.modelDraft().rfProfile.references.first().amendments, originalAmendments);
    QCOMPARE(project.modelDraft().rfProfile.toJson().value("status").toString(), QStringLiteral("draft"));
    QCOMPARE(*project.modelDraft().rfProfile.cases.first().directionDegrees, 270.0);
    QCOMPARE(*project.modelDraft().rfProfile.cases.first().waterLevel, 2.5);
    const auto committed = project.modelDraft().toJson();
    cases->item(0, 2)->setText(QStringLiteral("nan"));
    QVERIFY(!editor.commitPendingEdits(&error));
    QCOMPARE(project.modelDraft().toJson(), committed);
    editor.discardPendingEdits();
    const QString filename = QDir(directory.path()).filePath(QStringLiteral("Застройка.tsunamiproj"));
    QVERIFY2(project.saveProject(filename, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(filename, &error), qPrintable(error));
    QCOMPARE(reopened.modelDraft().toJson(), committed);
    BuildingEditor restored;
    restored.setProject(&reopened);
    QVERIFY(restored.selectBuilding("a"));
    QVERIFY(restored.findChild<QComboBox*>("rfProfile_object_kind"));
    QCOMPARE(restored.findChild<QComboBox*>("rfProfile_object_kind")->currentData().toString(), QStringLiteral("bridge"));
    QCOMPARE(Edit(restored, "building_name")->text(), QStringLiteral("Береговое здание"));
    QCOMPARE(Edit(restored, "rfProfile_project_stage")->text(), QStringLiteral("Design draft"));
    QCOMPARE(TableText(restored.findChild<QTableWidget*>("rfProfileCases"), 0, 1), QStringLiteral("Inundation direction A"));
}

void BuildingEditorTests::profileConflictRejectsWholeAtomicCommit()
{
    Project project;
    BuildingEditor first, second;
    first.setProject(&project); second.setProject(&project);
    QVERIFY(first.addBuilding(Building("a", "A")));
    Edit(first, "building_height")->setText(QStringLiteral("30"));
    Edit(first, "rfProfile_project_stage")->setText(QStringLiteral("Local stage"));
    Edit(second, "rfProfile_project_stage")->setText(QStringLiteral("Remote stage"));
    QString error;
    QVERIFY2(second.commitPendingEdits(&error), qPrintable(error));
    const auto before = project.modelDraft().toJson();
    QVERIFY(!first.commitPendingEdits(&error));
    QVERIFY(error.contains(QStringLiteral("RF profile changed")));
    QCOMPARE(project.modelDraft().toJson(), before);
    QCOMPARE(project.modelDraft().buildings.first().height, 12.0);
    QCOMPARE(Edit(first, "building_height")->text(), QStringLiteral("30"));
    QCOMPARE(Edit(first, "rfProfile_project_stage")->text(), QStringLiteral("Local stage"));
}

void BuildingEditorTests::duplicateRemoveAndStableIds()
{
    Project project;
    BuildingEditor editor;
    editor.setProject(&project);
    QVERIFY(editor.addBuilding(Building("a", "A")));
    Action(editor, "buildingDuplicate")->click();
    QCOMPARE(project.modelDraft().buildings.size(), 2);
    const QString copyId = editor.selectedBuildingId();
    QVERIFY(copyId != QStringLiteral("a"));
    QCOMPARE(project.modelDraft().buildings[1].footprint, project.modelDraft().buildings[0].footprint);
    Action(editor, "buildingRemove")->click();
    QCOMPARE(project.modelDraft().buildings.size(), 1);
    QVERIFY(project.undo());
    QCOMPARE(project.modelDraft().buildings.size(), 2);
    QCOMPARE(project.modelDraft().buildings[1].id, copyId);
    auto invalid = project.modelDraft().buildings.first();
    invalid.id = QStringLiteral("replacement-id");
    QString error;
    QVERIFY(!editor.updateBuilding("a", invalid, &error));
    QVERIFY(error.contains(QStringLiteral("stable ID")));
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
    QCoreApplication::setApplicationName(QStringLiteral("BuildingEditor-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    BuildingEditorTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "BuildingEditorTests.moc"
