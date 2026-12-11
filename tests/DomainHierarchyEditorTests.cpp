#include "ui/DomainHierarchyEditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTreeWidget>
#include <QtTest>

namespace {
QJsonObject Level(const QString& id, const QString& parent, int row, int column,
                  int rows = 2, int columns = 2, int ratio = 2)
{
    return {{"id", id}, {"parent", parent}, {"row", row}, {"column", column},
        {"rows", rows}, {"columns", columns}, {"ratio", ratio}};
}
}

class DomainHierarchyEditorTests : public QObject
{
    Q_OBJECT
private slots:
    void siblingsGrandchildrenAndDefinitionRoundTrip();
    void invalidChangesAreTransactional();
    void renameAndReparentKeepDescendants();
    void removeBranchKeepsSibling();
    void controlsApplyRegionAndAdaptiveCriteria();
    void addChildButtonCreatesValidIdentifier();
    void selectedRegionSurvivesDefinitionReload();
};

void DomainHierarchyEditorTests::siblingsGrandchildrenAndDefinitionRoundTrip()
{
    DomainHierarchyEditor editor;
    editor.setRootGrid(20, 30);
    QSignalSpy changed(&editor, &DomainHierarchyEditor::definitionChanged);
    QString error;
    QVERIFY2(editor.addLevel(Level("west", "root", 2, 2, 5, 5), &error), qPrintable(error));
    QVERIFY2(editor.addLevel(Level("east", "root", 2, 15, 5, 5), &error), qPrintable(error));
    QVERIFY2(editor.addLevel(Level("harbour", "west", 2, 2, 3, 3, 3), &error), qPrintable(error));
    QVERIFY(editor.hasPreparationFeatures());
    QVERIFY(editor.validationError().isEmpty());
    QCOMPARE(changed.count(), 3);
    const auto definition = editor.definition();
    DomainHierarchyEditor restored;
    restored.setRootGrid(20, 30);
    QVERIFY2(restored.setDefinition(definition, &error), qPrintable(error));
    QCOMPARE(restored.definition(), definition);
    auto* tree = restored.findChild<QTreeWidget*>("domainHierarchyTree");
    QCOMPARE(tree->topLevelItemCount(), 1);
    QCOMPARE(tree->topLevelItem(0)->childCount(), 2);
    QCOMPARE(tree->topLevelItem(0)->child(0)->childCount(), 1);
    QCOMPARE(tree->topLevelItem(0)->child(0)->child(0)->text(0), QStringLiteral("harbour"));
}

void DomainHierarchyEditorTests::invalidChangesAreTransactional()
{
    DomainHierarchyEditor editor;
    editor.setRootGrid(20, 30);
    QVERIFY(editor.addLevel(Level("parent", "root", 2, 2, 5, 5)));
    QVERIFY(editor.addLevel(Level("child", "parent", 1, 1)));
    const auto original = editor.definition();
    QString error;
    QVERIFY(!editor.addLevel(Level("overlap", "root", 3, 3), &error));
    QVERIFY(error.contains(QStringLiteral("overlap")));
    QCOMPARE(editor.definition(), original);
    QVERIFY(!editor.addLevel(Level("edge", "root", 19, 2), &error));
    QCOMPARE(editor.definition(), original);
    QVERIFY(!editor.updateLevel("parent", Level("parent", "child", 1, 1), &error));
    QCOMPARE(editor.definition(), original);
    QVERIFY(!editor.addLevel(Level("bad_ratio", "root", 12, 12, 2, 2, 9), &error));
    QCOMPARE(editor.definition(), original);
    editor.setRootGrid(4, 4);
    QVERIFY(!editor.validationError().isEmpty());
    QCOMPARE(editor.definition(), original);
}

void DomainHierarchyEditorTests::renameAndReparentKeepDescendants()
{
    DomainHierarchyEditor editor;
    editor.setRootGrid(30, 30);
    QVERIFY(editor.addLevel(Level("west", "root", 2, 2, 5, 5)));
    QVERIFY(editor.addLevel(Level("detail", "west", 1, 1)));
    QVERIFY(editor.addLevel(Level("east", "root", 15, 15, 5, 5)));
    QString error;
    QVERIFY2(editor.updateLevel("west", Level("western", "root", 2, 2, 5, 5), &error), qPrintable(error));
    QCOMPARE(editor.definition().value("levels").toArray().at(1).toObject().value("parent").toString(), QStringLiteral("western"));
    QVERIFY2(editor.updateLevel("detail", Level("detail", "east", 1, 1), &error), qPrintable(error));
    const auto levels = editor.definition().value("levels").toArray();
    QCOMPARE(levels.at(1).toObject().value("id").toString(), QStringLiteral("east"));
    QCOMPARE(levels.at(2).toObject().value("parent").toString(), QStringLiteral("east"));
}

void DomainHierarchyEditorTests::removeBranchKeepsSibling()
{
    DomainHierarchyEditor editor;
    editor.setRootGrid(20, 30);
    QVERIFY(editor.addLevel(Level("west", "root", 2, 2, 5, 5)));
    QVERIFY(editor.addLevel(Level("child", "west", 1, 1)));
    QVERIFY(editor.addLevel(Level("east", "root", 2, 15, 5, 5)));
    QVERIFY(editor.removeBranch("west"));
    const auto levels = editor.definition().value("levels").toArray();
    QCOMPARE(levels.size(), 1);
    QCOMPARE(levels.first().toObject().value("id").toString(), QStringLiteral("east"));
    QString error;
    QVERIFY(!editor.removeBranch("root", &error));
    QCOMPARE(editor.definition().value("levels").toArray(), levels);
}

void DomainHierarchyEditorTests::controlsApplyRegionAndAdaptiveCriteria()
{
    DomainHierarchyEditor editor;
    editor.setRootGrid(20, 30);
    QVERIFY(editor.addLevel(Level("region", "root", 2, 2, 3, 3)));
    auto* ratio = editor.findChild<QSpinBox*>("domainRegionRatio");
    ratio->setValue(4);
    QVERIFY(!editor.validationError().isEmpty());
    editor.findChild<QPushButton*>("domainHierarchyApply")->click();
    QVERIFY(editor.validationError().isEmpty());
    QCOMPARE(editor.definition().value("levels").toArray().first().toObject().value("ratio").toInt(), 4);
    editor.findChild<QCheckBox*>("domainAdaptiveEnabled")->setChecked(true);
    editor.findChild<QDoubleSpinBox*>("domainAdaptiveCoastBand")->setValue(3.5);
    editor.findChild<QDoubleSpinBox*>("domainAdaptiveSlope")->setValue(0.25);
    editor.findChild<QDoubleSpinBox*>("domainAdaptiveTargetSize")->setValue(2.0);
    editor.findChild<QSpinBox*>("domainAdaptivePasses")->setValue(9);
    editor.findChild<QSpinBox*>("domainAdaptiveTriangles")->setValue(17000);
    const auto adaptation = editor.definition().value("adaptation").toObject();
    QCOMPARE(adaptation.value("enabled").toBool(), true);
    QCOMPARE(adaptation.value("coast_band_m").toDouble(), 3.5);
    QCOMPARE(adaptation.value("slope_threshold").toDouble(), 0.25);
    QCOMPARE(adaptation.value("target_size").toDouble(), 2.0);
    QCOMPARE(adaptation.value("max_passes").toInt(), 9);
    QCOMPARE(adaptation.value("max_triangles").toInt(), 17000);
}

void DomainHierarchyEditorTests::addChildButtonCreatesValidIdentifier()
{
    DomainHierarchyEditor editor;
    editor.setRootGrid(20, 30);
    auto* add = editor.findChild<QPushButton*>("domainHierarchyAdd");
    add->click();
    QCOMPARE(editor.definition().value("levels").toArray().size(), 1);
    add->click();
    const auto levels = editor.definition().value("levels").toArray();
    QCOMPARE(levels.size(), 2);
    QCOMPARE(levels.at(1).toObject().value("parent").toString(), levels.at(0).toObject().value("id").toString());
    QVERIFY2(editor.validationError().isEmpty(), qPrintable(editor.validationError()));
}

void DomainHierarchyEditorTests::selectedRegionSurvivesDefinitionReload()
{
    DomainHierarchyEditor editor;
    editor.setRootGrid(20, 30);
    QVERIFY(editor.addLevel(Level("west", "root", 2, 2, 5, 5)));
    QVERIFY(editor.addLevel(Level("child", "west", 1, 1)));
    QVERIFY(editor.setSelectedId("root"));
    QSignalSpy selected(&editor, &DomainHierarchyEditor::selectionChanged);
    QVERIFY(editor.setSelectedId("child"));
    QCOMPARE(selected.count(), 1);
    QCOMPARE(selected.first().first().toString(), QStringLiteral("child"));
    QVERIFY(editor.setDefinition(editor.definition()));
    QCOMPARE(editor.selectedId(), QStringLiteral("child"));
    QVERIFY(!editor.setSelectedId("unknown"));
    QCOMPARE(editor.selectedId(), QStringLiteral("child"));
    QCOMPARE(selected.count(), 1);
    auto empty = editor.definition();
    empty.insert("levels", QJsonArray{});
    QVERIFY(editor.setDefinition(empty));
    QCOMPARE(editor.selectedId(), QStringLiteral("root"));
    QCOMPARE(selected.count(), 2);
}

QTEST_MAIN(DomainHierarchyEditorTests)
#include "DomainHierarchyEditorTests.moc"
