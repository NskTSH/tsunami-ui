#include "model/DomainPreparationSpec.h"
#include "model/GridDataset.h"
#include "model/Project.h"
#include "model/ProjectStorage.h"
#include "ui/BuildingMapTools.h"
#include "ui/DataSourceInspector.h"
#include "ui/DomainBuilderWidget.h"
#include "ui/DomainMapController.h"
#include "ui/DomainMapTools.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"

#include <QAction>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QJsonArray>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QtTest>
#include <limits>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Terrain(bool missing = false)
{
    QByteArray bytes("ncols 32\nnrows 32\nxllcorner 100\nyllcorner 200\ncellsize 2\nNODATA_value -9999\n");
    for (int row = 0; row < 32; ++row) {
        for (int column = 0; column < 32; ++column) bytes += missing && row == 5 && column == 5 ? "-9999 " : "-2 ";
        bytes += '\n';
    }
    return bytes;
}
struct Fixture {
    QTemporaryDir directory;
    QSharedPointer<Project> project = QSharedPointer<Project>::create();
    QString source;
    bool create(QString* error, bool missing = false, bool children = false)
    {
        source = directory.filePath("terrain.asc");
        if (!directory.isValid() || !Write(source, Terrain(missing))) return false;
        DomainBuilderWidget defaults;
        ModelDraft draft; draft.domainPreparation = defaults.draftState();
        auto& state = draft.domainPreparation;
        state.insert("source_path", source); state.insert("output_directory", directory.filePath("prepared"));
        state.insert("horizontal_crs", "LOCAL_METRES"); state.insert("vertical_datum", "MSL");
        if (children) {
            auto definition = state.value("definition").toObject();
            definition.insert("levels", QJsonArray{
                QJsonObject{{"id", "shore"}, {"parent", "root"}, {"row", 4}, {"column", 4}, {"rows", 8}, {"columns", 8}, {"ratio", 2}},
                QJsonObject{{"id", "inner"}, {"parent", "shore"}, {"row", 2}, {"column", 2}, {"rows", 4}, {"columns", 4}, {"ratio", 2}}});
            state.insert("definition", definition); state.insert("definition_enabled", true);
        }
        project->setBathymetryPath(source);
        return project->gridDataset()->loadASC(source, error) && project->setModelDraft(draft, error);
    }
};
DomainMapController* Controller(MainWindow& window) { return window.findChild<DomainMapController*>(); }
DomainMapTools* Tools(MainWindow& window) { return window.findChild<GridViewerWidget*>()->domainMapTools(); }
bool Draw(DomainMapTools* tools, QPointF a, QPointF b, QString* error)
{ return tools->setMode(DomainMapTools::Mode::Draw, error) && tools->beginInteraction(a, error) && tools->updateInteraction(b, error) && tools->finishInteraction(error); }
QJsonObject Child(const QJsonObject& state, const QString& id)
{ for (const auto& value : state.value("definition").toObject().value("levels").toArray()) if (value.toObject().value("id").toString() == id) return value.toObject(); return {}; }
}

class DomainMapWorkflowTests final : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void rootDrawIsOneSharedUndoTransactionAndInvalidatesPreparedArtifact();
    void mouseDragUsesToolbarAndPublishesRootCrop();
    void childMoveResizePreservesIdentityAndUsesParentCells();
    void invalidNoDataDrawingRetainsThenCorrects();
    void stalePeerDomainDoesNotGetOverwritten();
    void pendingPeerBuilderFormRejectsStaleRectangle();
    void sourceContextSuspendsAndCancelRecovers();
    void pendingCropIsIncludedInProjectSave_data();
    void pendingCropIsIncludedInProjectSave();
    void activationVetoPreservesOtherGesture();
    void childContainmentAndSiblingOverlapAreNotSilentlyClamped();
    void overflowingSavedCropCanBeRepairedWithoutIntegerEdges();
};

void DomainMapWorkflowTests::rootDrawIsOneSharedUndoTransactionAndInvalidatesPreparedArtifact()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error), qPrintable(error));
    auto original = fixture.project->modelDraft().domainPreparation;
    const auto manifest = fixture.directory.filePath("old-prepared.json"); QVERIFY(Write(manifest, "{}"));
    original.insert("prepared_manifest_path", manifest); QVERIFY(fixture.project->setDomainPreparationDraft(original, &error));
    MainWindow first(fixture.project, {}, nullptr, retirement_.coordinator()), second(fixture.project, {}, nullptr, retirement_.coordinator());
    auto* controller = Controller(first); QVERIFY(controller); QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    QVERIFY2(Draw(Tools(first), {2.2, 3.2}, {14.2, 15.2}, &error), qPrintable(error));
    const auto changed = fixture.project->modelDraft().domainPreparation;
    QCOMPARE(changed.value("crop_column").toInt(), 2); QCOMPARE(changed.value("crop_row").toInt(), 3);
    QCOMPARE(changed.value("crop_columns").toInt(), 12); QCOMPARE(changed.value("crop_rows").toInt(), 12);
    QVERIFY(changed.value("crop_enabled").toBool()); QVERIFY(changed.value("prepared_manifest_path").toString().isEmpty());
    QCOMPARE(second.findChild<DomainBuilderWidget*>()->draftState(), changed);
    QVERIFY(fixture.project->undo()); QCOMPARE(fixture.project->modelDraft().domainPreparation, original);
    QVERIFY(fixture.project->redo()); QCOMPARE(fixture.project->modelDraft().domainPreparation, changed);
}
void DomainMapWorkflowTests::mouseDragUsesToolbarAndPublishesRootCrop()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator()); window.resize(1000, 750);
    for (auto* dock : window.findChildren<QDockWidget*>()) dock->hide();
    window.show(); QCoreApplication::processEvents();
    auto* controller = Controller(window); QVERIFY(controller); QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    auto* viewer = window.findChild<GridViewerWidget*>(); auto* view = viewer->findChild<QGraphicsView*>(); QVERIFY(view);
    view->fitInView(view->scene()->sceneRect(), Qt::KeepAspectRatio);
    auto* draw = viewer->findChild<QAction*>("domainMapDraw"); QVERIFY(draw && draw->isEnabled()); draw->trigger();
    QCOMPARE(Tools(window)->mode(), DomainMapTools::Mode::Draw);
    const auto start = view->mapFromScene(QPointF(3, 4)), finish = view->mapFromScene(QPointF(15, 17));
    QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(view->viewport(), finish);
    QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, finish);
    QTRY_VERIFY(!controller->hasPendingEdits());
    const auto state = fixture.project->modelDraft().domainPreparation;
    QCOMPARE(state.value("crop_column").toInt(), 3); QCOMPARE(state.value("crop_row").toInt(), 4);
    QCOMPARE(state.value("crop_columns").toInt(), 12); QCOMPARE(state.value("crop_rows").toInt(), 13);
}
void DomainMapWorkflowTests::childMoveResizePreservesIdentityAndUsesParentCells()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error, false, true), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator()); auto* controller = Controller(window); QVERIFY(controller);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    const auto initial = fixture.project->modelDraft().domainPreparation;
    auto* tools = Tools(window); QVERIFY(tools->setSelectedId("shore", &error));
    QVERIFY(tools->setMode(DomainMapTools::Mode::Move, &error));
    QVERIFY(tools->beginInteraction({6, 6}, &error)); QVERIFY(tools->updateInteraction({8, 9}, &error)); QVERIFY2(tools->finishInteraction(&error), qPrintable(error));
    auto moved = fixture.project->modelDraft().domainPreparation;
    QCOMPARE(Child(moved, "shore").value("row").toInt(), 7); QCOMPARE(Child(moved, "shore").value("column").toInt(), 6);
    QCOMPARE(Child(moved, "inner"), Child(initial, "inner"));
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    QVERIFY(tools->setMode(DomainMapTools::Mode::Resize, &error));
    QVERIFY(tools->beginInteraction({14, 15}, &error)); QVERIFY(tools->updateInteraction({18, 19}, &error)); QVERIFY2(tools->finishInteraction(&error), qPrintable(error));
    auto resized = fixture.project->modelDraft().domainPreparation;
    const auto shore = Child(resized, "shore"); QCOMPARE(shore.value("id").toString(), QString("shore"));
    QCOMPARE(shore.value("parent").toString(), QString("root")); QCOMPARE(shore.value("ratio").toInt(), 2);
    QCOMPARE(shore.value("rows").toInt(), 12); QCOMPARE(shore.value("columns").toInt(), 12);
    // Grandchild cell size is 1/2 source cell. A source-cell translation of
    // 0.5 moves exactly one parent-grid cell, with stable hierarchy identities.
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    QVERIFY(tools->setSelectedId("inner", &error)); QVERIFY(tools->setMode(DomainMapTools::Mode::Move, &error));
    QVERIFY(tools->beginInteraction({8, 9}, &error)); QVERIFY(tools->updateInteraction({8.5, 9.5}, &error)); QVERIFY2(tools->finishInteraction(&error), qPrintable(error));
    const auto inner = Child(fixture.project->modelDraft().domainPreparation, "inner");
    QCOMPARE(inner.value("row").toInt(), 3); QCOMPARE(inner.value("column").toInt(), 3);
    QCOMPARE(inner.value("parent").toString(), QString("shore")); QCOMPARE(inner.value("ratio").toInt(), 2);
}
void DomainMapWorkflowTests::invalidNoDataDrawingRetainsThenCorrects()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error, true), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator()); auto* controller = Controller(window); QVERIFY(controller);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    const auto before = fixture.project->modelDraft().domainPreparation;
    auto* tools = Tools(window); QVERIFY(!Draw(tools, {2, 2}, {8, 8}, &error));
    QVERIFY(error.contains("NODATA")); QVERIFY(controller->hasPendingEdits()); QCOMPARE(fixture.project->modelDraft().domainPreparation, before);
    QVERIFY(!fixture.project->saveProject(fixture.directory.filePath("invalid.tsunamiproj"), &error));
    QVERIFY(controller->hasPendingEdits()); QCOMPARE(fixture.project->modelDraft().domainPreparation, before);
    QVERIFY(tools->beginInteraction({8, 8}, &error)); QVERIFY(tools->updateInteraction({16, 16}, &error)); QVERIFY2(tools->finishInteraction(&error), qPrintable(error));
    QVERIFY(!controller->hasPendingEdits()); QCOMPARE(fixture.project->modelDraft().domainPreparation.value("crop_row").toInt(), 8);
}
void DomainMapWorkflowTests::stalePeerDomainDoesNotGetOverwritten()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow first(fixture.project, {}, nullptr, retirement_.coordinator()), peer(fixture.project, {}, nullptr, retirement_.coordinator()); auto* controller = Controller(first); QVERIFY(controller);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    auto* tools = Tools(first); QVERIFY(tools->setMode(DomainMapTools::Mode::Draw, &error));
    QVERIFY(tools->beginInteraction({2, 2}, &error)); QVERIFY(tools->updateInteraction({10, 10}, &error));
    auto newer = fixture.project->modelDraft().domainPreparation; newer.insert("output_directory", fixture.directory.filePath("peer-output"));
    QVERIFY(fixture.project->setDomainPreparationDraft(newer, &error));
    QVERIFY(!tools->finishInteraction(&error)); QVERIFY(controller->hasPendingEdits()); QCOMPARE(fixture.project->modelDraft().domainPreparation, newer);
    controller->discardPendingEdits(); QVERIFY(!controller->hasPendingEdits());
}
void DomainMapWorkflowTests::pendingPeerBuilderFormRejectsStaleRectangle()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow first(fixture.project, {}, nullptr, retirement_.coordinator()), peer(fixture.project, {}, nullptr, retirement_.coordinator()); auto* controller = Controller(first); QVERIFY(controller);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    auto* tools = Tools(first); QVERIFY(tools->setMode(DomainMapTools::Mode::Draw, &error));
    QVERIFY(tools->beginInteraction({2, 2}, &error)); QVERIFY(tools->updateInteraction({10, 10}, &error));
    auto* builder = peer.findChild<DomainBuilderWidget*>(); auto* version = builder->findChild<QLineEdit*>("domainSourceVersion");
    QVERIFY(version); version->setText("peer-pending-v2"); QVERIFY(builder->hasPendingDraft());
    QVERIFY(!tools->finishInteraction(&error)); QVERIFY(controller->hasPendingEdits());
    const auto current = fixture.project->modelDraft().domainPreparation;
    QCOMPARE(current.value("runup").toObject().value("source_version").toString(), QString("peer-pending-v2"));
    QVERIFY(!current.value("crop_enabled").toBool());
    controller->discardPendingEdits();
}
void DomainMapWorkflowTests::sourceContextSuspendsAndCancelRecovers()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator()); auto* controller = Controller(window); QVERIFY(controller);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    auto* tools = Tools(window); QVERIFY(tools->setMode(DomainMapTools::Mode::Draw, &error));
    QVERIFY(tools->beginInteraction({2, 2}, &error)); QVERIFY(tools->updateInteraction({10, 10}, &error));
    const auto pending = tools->pendingRectangle();
    auto* viewer = window.findChild<GridViewerWidget*>(); viewer->setTerrainEditingPresentation(false);
    QVERIFY(!controller->editingAvailable()); QVERIFY(controller->hasPendingEdits()); QVERIFY(tools->pendingRectangle() == pending);
    QVERIFY(!controller->commitPendingEdits(&error));
    viewer->setTerrainEditingPresentation(true); QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    controller->discardPendingEdits(); QVERIFY(!controller->hasPendingEdits());
    // A verified prepared-root binding remains insufficient for source ROI.
    auto state = fixture.project->modelDraft().domainPreparation; state.insert("source_path", fixture.directory.filePath("other.asc"));
    QVERIFY(Write(state.value("source_path").toString(), Terrain())); QVERIFY(fixture.project->setDomainPreparationDraft(state, &error));
    QTRY_VERIFY(!controller->editingAvailable());
}
void DomainMapWorkflowTests::pendingCropIsIncludedInProjectSave_data()
{ QTest::addColumn<bool>("embedded"); QTest::newRow("external") << false; QTest::newRow("embedded-hdf5") << true; }
void DomainMapWorkflowTests::pendingCropIsIncludedInProjectSave()
{
    QFETCH(bool, embedded);
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator()); auto* controller = Controller(window); QVERIFY(controller);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    auto* tools = Tools(window); QVERIFY(tools->setMode(DomainMapTools::Mode::Draw, &error));
    QVERIFY(tools->beginInteraction({3, 4}, &error)); QVERIFY(tools->updateInteraction({15, 17}, &error));
    QVERIFY(controller->hasPendingEdits());
    const auto path = fixture.directory.filePath("domain-map.tsunamiproj");
    QVERIFY2(fixture.project->saveProject(path, embedded ? ProjectStorageMode::Hdf5EmbeddedAll : ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    QVERIFY(!controller->hasPendingEdits());
    const auto expected = fixture.project->modelDraft().domainPreparation;
    QCOMPARE(expected.value("crop_column").toInt(), 3); QCOMPARE(expected.value("crop_row").toInt(), 4);
    QCOMPARE(expected.value("crop_columns").toInt(), 12); QCOMPARE(expected.value("crop_rows").toInt(), 13);
    if (embedded) QVERIFY(QFile::remove(fixture.source));
    Project reopened; QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    const auto restored = reopened.modelDraft().domainPreparation;
    QCOMPARE(restored.value("crop_row"), expected.value("crop_row")); QCOMPARE(restored.value("crop_column"), expected.value("crop_column"));
    QCOMPARE(restored.value("crop_rows"), expected.value("crop_rows")); QCOMPARE(restored.value("crop_columns"), expected.value("crop_columns"));
    if (embedded) QVERIFY(QFileInfo::exists(restored.value("source_path").toString()));
}
void DomainMapWorkflowTests::activationVetoPreservesOtherGesture()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error, false, true), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator()); auto* controller = Controller(window); QVERIFY(controller);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    auto* tools = Tools(window);
    const auto veto = connect(tools, &DomainMapTools::interactionStarted, this, [](bool* allowed) { *allowed = false; });
    QVERIFY(!tools->setMode(DomainMapTools::Mode::Draw, &error)); QCOMPARE(tools->mode(), DomainMapTools::Mode::Navigate);
    disconnect(veto);
    const auto invalidate = connect(tools, &DomainMapTools::interactionStarted, this, [tools](bool*) {
        tools->setContext(nullptr, {}, false, true);
    });
    QVERIFY(!tools->setMode(DomainMapTools::Mode::Draw, &error));
    QCOMPARE(tools->mode(), DomainMapTools::Mode::Navigate); QVERIFY(!tools->hasPendingInteraction());
    disconnect(invalidate);
    controller->refreshContext();
    QTRY_VERIFY_WITH_TIMEOUT(tools->editingAvailable(), 15000);
    const auto removeTarget = connect(tools, &DomainMapTools::interactionStarted, this, [tools](bool*) {
        const QVector<DomainMapTools::Region> regions{
            {"root", {}, QRect(0, 0, 32, 32), QRectF(0, 0, 32, 32), 1, 32, 32},
            {"shore", "root", QRect(4, 4, 8, 8), QRectF(0, 0, 32, 32), 1, 32, 32}};
        tools->setContext(nullptr, regions, false, true);
    });
    QVERIFY(!tools->setSelectedId("shore", &error));
    QCOMPARE(tools->selectedId(), QString("root"));
    disconnect(removeTarget);
    controller->refreshContext();
    QTRY_VERIFY_WITH_TIMEOUT(tools->editingAvailable(), 15000);
    QVERIFY(tools->setMode(DomainMapTools::Mode::Draw, &error));
    const auto createPending = connect(tools, &DomainMapTools::interactionStarted, this, [tools](bool*) {
        QVERIFY(tools->beginInteraction({2, 3}));
    });
    QVERIFY(!tools->setMode(DomainMapTools::Mode::Move, &error));
    QCOMPARE(tools->mode(), DomainMapTools::Mode::Draw); QVERIFY(controller->hasPendingEdits());
    disconnect(createPending); controller->discardPendingEdits();
    auto* building = window.findChild<GridViewerWidget*>()->buildingMapTools();
    const auto buildingVeto = connect(building, &BuildingMapTools::interactionStarted, this, [](bool* allowed) { *allowed = false; });
    QVERIFY(!building->setMode(BuildingMapTools::Mode::Draw, &error)); QCOMPARE(building->mode(), BuildingMapTools::Mode::Navigate);
    disconnect(buildingVeto);
}
void DomainMapWorkflowTests::childContainmentAndSiblingOverlapAreNotSilentlyClamped()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error, false, true), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator()); auto* controller = Controller(window); QVERIFY(controller);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    const auto before = fixture.project->modelDraft().domainPreparation;
    auto* tools = Tools(window); QVERIFY(tools->setSelectedId("shore", &error));
    // Touching the outer boundary violates the mandatory interior margin.
    QVERIFY(!Draw(tools, {0, 0}, {8, 8}, &error)); QVERIFY(controller->hasPendingEdits());
    QCOMPARE(fixture.project->modelDraft().domainPreparation, before);
    controller->discardPendingEdits();
    // Shrinking the parent cannot silently drop its existing grandchild.
    QVERIFY(!Draw(tools, {4, 4}, {6, 6}, &error)); QVERIFY(controller->hasPendingEdits());
    QCOMPARE(fixture.project->modelDraft().domainPreparation, before);
    controller->discardPendingEdits();
    auto withSibling = before; auto definition = withSibling.value("definition").toObject(); auto levels = definition.value("levels").toArray();
    levels.append(QJsonObject{{"id", "harbor"}, {"parent", "root"}, {"row", 4}, {"column", 16}, {"rows", 8}, {"columns", 8}, {"ratio", 2}});
    definition.insert("levels", levels); withSibling.insert("definition", definition);
    QVERIFY(fixture.project->setDomainPreparationDraft(withSibling, &error));
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    QVERIFY(!Draw(tools, {12, 4}, {20, 12}, &error)); QVERIFY(error.contains("overlap"));
    QVERIFY(controller->hasPendingEdits()); QCOMPARE(fixture.project->modelDraft().domainPreparation, withSibling);
}
void DomainMapWorkflowTests::overflowingSavedCropCanBeRepairedWithoutIntegerEdges()
{
    Fixture fixture; QString error; QVERIFY2(fixture.create(&error), qPrintable(error));
    auto invalid = fixture.project->modelDraft().domainPreparation;
    invalid.insert("crop_enabled", true); invalid.insert("crop_column", std::numeric_limits<int>::max());
    invalid.insert("crop_columns", std::numeric_limits<int>::max()); invalid.insert("crop_row", 0); invalid.insert("crop_rows", 8);
    QVERIFY2(fixture.project->setDomainPreparationDraft(invalid, &error), qPrintable(error));
    MainWindow window(fixture.project, {}, nullptr, retirement_.coordinator()); auto* controller = Controller(window); QVERIFY(controller);
    QTRY_VERIFY_WITH_TIMEOUT(controller->editingAvailable(), 15000);
    QVERIFY2(Draw(Tools(window), {2, 2}, {10, 10}, &error), qPrintable(error));
    const auto repaired = fixture.project->modelDraft().domainPreparation;
    QCOMPARE(repaired.value("crop_column").toInt(), 2); QCOMPARE(repaired.value("crop_columns").toInt(), 8);
}

QTEST_MAIN(DomainMapWorkflowTests)
#include "DomainMapWorkflowTests.moc"
