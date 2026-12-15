// The window layout the owner asked for on 10.12.2026: the objects of the
// project top left, the flat layer list of the active map under them, the
// properties on the right, map windows in the centre, each with its own layers.
#include "UiRetirementTestOwner.h"
#include "LegacyWorkspaceJson.h"
#include "ui/BuildingEditor.h"
#include "ui/GaugePanel.h"

#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/ProjectNode.h"
#include "ui/AnalysisPanel.h"
#include "ui/ParameterEditorWidget.h"
#include "ui/AnimationPlayer.h"
#include "ui/CoastHistogramTool.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"
#include "ui/ProfileTool.h"
#include "ui/WorkspaceMapTools.h"
#include "ui/LayerListWidget.h"
#include "ui/GradientEditor.h"
#include "ui/LayerPropertiesWidget.h"
#include "ui/MainWindow.h"
#include "ui/MapLegend.h"
#include "ui/ObjectTreeWidget.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsView>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QTabBar>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenuBar>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTimer>
#include <QUrl>
#include <QTreeWidgetItemIterator>
#include <QUuid>
#include <QtTest>

namespace {

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QTreeWidgetItem* TreeItem(QTreeWidget* tree, const QString& layerId)
{
    for (QTreeWidgetItemIterator it(tree); *it; ++it)
        if ((*it)->data(0, Qt::UserRole).toString() == layerId) return *it;
    return nullptr;
}

QTreeWidgetItem* ObjectNode(QTreeWidget* tree, const QString& id)
{
    for (QTreeWidgetItemIterator it(tree); *it; ++it)
        if ((*it)->data(0, Qt::UserRole + 2).toString() == id) return *it;
    return nullptr;
}

const WorkspaceLayerState* State(const Project& project, const QString& viewId, const QString& layerId)
{
    const WorkspaceViewState* view = project.view(viewId);
    if (!view) return nullptr;
    for (const WorkspaceLayerState& state : view->layers)
        if (state.layerId == layerId) return &state;
    return nullptr;
}

int OrderOf(const Project& project, const QString& viewId, const QString& layerId)
{
    const WorkspaceViewState* view = project.view(viewId);
    for (int index = 0; view && index < view->layers.size(); ++index)
        if (view->layers.at(index).layerId == layerId) return index;
    return -1;
}

// Drags `data` over `target` and drops it at `position`, as the mouse does;
// true when the target took it as a copy (an object never leaves the tree).
bool DragAndDrop(QWidget* target, const QPoint& position, const QMimeData* data)
{
    const Qt::DropActions actions = Qt::CopyAction | Qt::MoveAction;
    QDragEnterEvent enter(position, actions, data, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(target, &enter);
    if (!enter.isAccepted()) return false;
    QDragMoveEvent move(position, actions, data, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(target, &move);
    if (!move.isAccepted()) return false;
    QDropEvent drop(QPointF(position), actions, data, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(target, &drop);
    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
}

QWidget* MapViewport(GridViewerWidget* viewer)
{
    for (QGraphicsView* view : viewer->findChildren<QGraphicsView*>())
        if (view->scene() == viewer->scene()) return view->viewport();
    return nullptr;
}

} // namespace

class MapWindowsWorkflowTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
    QTemporaryDir root_;
    // A project with terrain and parameters: their overlays are derived.
    QSharedPointer<Project> makeProject(MainWindow** window);
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
    void layoutHasObjectsLayersAndPropertiesOnly();
    void layerListOrdersAndHidesLayersOfTheMap();
    void objectTreeShowsDerivedOverlaysAndChecksTheMap();
    void lineColourOfAnOverlayIsAPropertyOfTheMap();
    void newMapReusesTerrainWithTheSamePaletteAndRange();
    void secondMapWindowKeepsItsOwnLayers();
    void objectsAreDraggedFromTheTreeToMapsAndLists();
    void typeRootsAreFixedAndClassifyOlderDocuments();
    void treeHomeCollapsesToSectionsAndScrollsToTop();
    void treeAddUsesSectionAndFolderActions();
    void modelSelectionSwitchesThePropertiesAndMapEditors();
    void legacyMeshHasNeutralTreeLayersAndMenuNames();
    void treeSearchKeepsAncestorsAndRestoresExpansion();
    void treeHeaderSortsObjectsWithoutMovingSections();
    void treeSectionCheckIsAnUndoableActiveMapEdit();
    void treeMenusTargetTheirFolderAndF2Renames();
    void treeDropLoadsByTypeAndChecksFoldersPerMap();
    void mapWindowsAreUndoneWithoutLosingEarlierEdits();
};

QSharedPointer<Project> MapWindowsWorkflowTests::makeProject(MainWindow** window)
{
    const QString par = root_.filePath(QStringLiteral("maps.par"));
    const QString bath = root_.filePath(QStringLiteral("maps.asc"));
    ParameterSet parameters;
    parameters.setTimesteps(10);
    if (!parameters.saveToFile(par)) return {};
    if (!Write(bath, QByteArrayLiteral("ncols 3\nnrows 3\nxllcorner 0\nyllcorner 0\ncellsize 1\n"
                                       "NODATA_value -9999\n-10 -20 5\n-30 -40 6\n-1 -2 7\n"))) return {};
    auto project = QSharedPointer<Project>::create();
    *window = new MainWindow(project, {}, nullptr, retirement_.coordinator());
    (*window)->resize(1400, 900);
    (*window)->show();
    QString error;
    if (!(*window)->paramEditor_->loadFromFile(par, &error)) return {};
    project->setParFilePath(par);
    (*window)->loadBathymetry(bath);
    if (!QTest::qWaitFor([&] { return project->gridDataset()->isLoaded() && project->bathymetryPath() == bath; }, 15000))
        return {};
    return project;
}

void MapWindowsWorkflowTests::typeRootsAreFixedAndClassifyOlderDocuments()
{
    Project project;
    ObjectTreeWidget tree;
    const QString viewId = project.views().front().id;
    tree.bind(&project, viewId);
    const QStringList names{
        QStringLiteral("Terrain (bathymetry)"), QStringLiteral("Calculation parameters"),
        QStringLiteral("Calculation results"), QStringLiteral("Computational meshes"),
        QStringLiteral("Gauges"), QStringLiteral("Labels"), QStringLiteral("Buildings"), QStringLiteral("Models")};
    QCOMPARE(tree.topLevelItemCount(), names.size());
    QCOMPARE(tree.iconSize(), QSize(16, 16));
    QSet<qint64> sectionIcons;
    const QByteArray emptyDocument = project.document().encode();
    for (int index = 0; index < names.size(); ++index) {
        auto* item = tree.topLevelItem(index);
        QCOMPARE(item->text(0), names.at(index));
        QCOMPARE(item->foreground(0).style(), Qt::NoBrush);
        QVERIFY(!item->font(0).italic() && !item->font(0).bold());
        QVERIFY(item->flags() & Qt::ItemIsEnabled);
        QVERIFY(item->flags() & Qt::ItemIsUserCheckable);
        QVERIFY(item->data(0, Qt::CheckStateRole).isValid());
        QCOMPARE(item->checkState(0), Qt::Unchecked);
        const QIcon icon = item->icon(0);
        QVERIFY(!icon.isNull());
        QCOMPARE(icon.pixmap(tree.iconSize(), 1.5).size(), QSize(24, 24));
        sectionIcons.insert(icon.cacheKey());
        if (index < names.size() - 1) {
            QCOMPARE(item->childCount(), 0);
            QCOMPARE(item->childIndicatorPolicy(), QTreeWidgetItem::DontShowIndicatorWhenChildless);
            QVERIFY(!tree.model()->hasChildren(tree.indexFromItem(item)));
            QCOMPARE(item->toolTip(0), QStringLiteral("No data. Open it with “+” or the context menu, or drag a file here."));
        }
        item->setCheckState(0, Qt::Checked);
        QCOMPARE(item->checkState(0), Qt::Unchecked);
    }
    QCOMPARE(sectionIcons.size(), names.size());
    QCOMPARE(project.document().encode(), emptyDocument);
    QVERIFY(!project.isDirty());
    QCOMPARE(tree.topLevelItem(7)->childCount(), 1);
    QCOMPARE(tree.topLevelItem(7)->child(0)->childCount(), 5);
    QVERIFY(tree.topLevelItem(7)->child(0)->font(0).bold());
    for (QTreeWidgetItemIterator it(&tree); *it; ++it) {
        QVERIFY(!(*it)->text(0).contains(QStringLiteral("empty"), Qt::CaseInsensitive));
        QVERIFY(!(*it)->text(0).contains(QStringLiteral("пусто"), Qt::CaseInsensitive));
        QVERIFY(!(*it)->icon(0).isNull());
    }

    // Schema-7 data in file/load order, with no persisted type nodes or folders.
    const auto par = root_.filePath(QStringLiteral("legacy.par"));
    const auto bath = root_.filePath(QStringLiteral("legacy.asc"));
    QVERIFY(ParameterSet{}.saveToFile(par));
    QVERIFY(Write(bath, "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n1 2\n3 4\n"));
    QVERIFY(project.setAnnotations({{QStringLiteral("note"), QStringLiteral("Harbor"), 0, 0}}));
    project.setParFilePath(par);
    project.setBathymetryPath(bath);
    const QString file = root_.filePath(QStringLiteral("flat-schema-7.tsunamiproj"));
    QString error;
    QVERIFY2(project.saveProject(file, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(file, &error, true), qPrintable(error));
    const QByteArray before = reopened.document().encode();
    tree.bind(&reopened, viewId);
    QCOMPARE(TreeItem(&tree, QStringLiteral("bathymetry"))->parent(), tree.topLevelItem(0));
    QCOMPARE(TreeItem(&tree, QStringLiteral("parameters"))->parent(), tree.topLevelItem(1));
    QCOMPARE(TreeItem(&tree, QStringLiteral("annotations"))->parent(), tree.topLevelItem(5));
    for (const int index : {0, 1, 5}) QCOMPARE(tree.topLevelItem(index)->text(0), names.at(index));
    for (QTreeWidgetItemIterator it(&tree); *it; ++it) QVERIFY(!(*it)->icon(0).isNull());
    QCOMPARE(reopened.document().encode(), before);
    QVERIFY(!reopened.isDirty());
}

void MapWindowsWorkflowTests::treeHomeCollapsesToSectionsAndScrollsToTop()
{
    const auto project = QSharedPointer<Project>::create();
    const QString results = ProjectNode::TypeRootId(ProjectObjectType::Results);
    const QString folder = project->createObjectFolder(results, QStringLiteral("Runs"));
    QVERIFY(!folder.isEmpty());
    for (int i = 0; i < 40; ++i)
        QVERIFY(!project->createObjectFolder(folder, QStringLiteral("Run %1").arg(i)).isEmpty());
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    window.resize(1100, 720);
    window.show();
    auto* tree = window.objectTree_;
    auto* home = window.findChild<QToolButton*>(QStringLiteral("objectTreeHome"));
    QVERIFY(home && !home->icon().isNull());
    QCOMPARE(home->toolTip(), QStringLiteral("Collapse to Sections"));
    QVERIFY(ObjectNode(tree, results)->isExpanded());
    QVERIFY(ObjectNode(tree, folder)->isExpanded());
    QTRY_VERIFY(tree->verticalScrollBar()->maximum() > 0);
    tree->scrollToBottom();
    QVERIFY(tree->verticalScrollBar()->value() > 0);
    const QByteArray before = project->document().encode();
    QTest::mouseClick(home, Qt::LeftButton);
    QCOMPARE(tree->verticalScrollBar()->value(), 0);
    for (QTreeWidgetItemIterator it(tree); *it; ++it) QVERIFY(!(*it)->isExpanded());
    QCOMPARE(tree->topLevelItemCount(), 8);

    auto* search = window.findChild<QLineEdit*>(QStringLiteral("objectTreeSearch"));
    QVERIFY(search);
    search->setText(QStringLiteral("Run 3"));
    QVERIFY(tree->topLevelItem(0)->isHidden());
    QVERIFY(ObjectNode(tree, results)->isExpanded());
    QTest::mouseClick(home, Qt::LeftButton);
    QVERIFY(search->text().isEmpty());
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QVERIFY(!tree->topLevelItem(i)->isHidden());
        QVERIFY(!tree->topLevelItem(i)->isExpanded());
    }
    QCOMPARE(project->document().encode(), before);
}

void MapWindowsWorkflowTests::treeAddUsesSectionAndFolderActions()
{
    const auto project = QSharedPointer<Project>::create();
    const QString parameters = ProjectNode::TypeRootId(ProjectObjectType::Parameters);
    const QString folder = project->createObjectFolder(parameters, QStringLiteral("Inputs"));
    QVERIFY(!folder.isEmpty());
    const QString par = root_.filePath(QStringLiteral("toolbar.par"));
    QVERIFY(ParameterSet{}.saveToFile(par));
    project->setParFilePath(par);
    QVERIFY(project->moveObjects({QStringLiteral("parameters")}, folder));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    window.resize(1100, 720);
    window.show();
    auto* tree = window.objectTree_;
    auto* add = window.findChild<QToolButton*>(QStringLiteral("objectTreeAdd"));
    QVERIFY(add && !add->icon().isNull());
    // Test the signal without launching the native file chooser from MainWindow.
    disconnect(tree, &ObjectTreeWidget::loadRequested, &window, nullptr);
    QSignalSpy load(tree, &ObjectTreeWidget::loadRequested);
    const struct { QString selected; QString target; bool open; bool folder; const char* place; } cases[] = {
        {ProjectNode::TypeRootId(ProjectObjectType::Terrain), {}, true, true, nullptr},
        {parameters, {}, true, true, nullptr},
        {ProjectNode::TypeRootId(ProjectObjectType::Results), {}, true, true, nullptr},
        {ProjectNode::TypeRootId(ProjectObjectType::Hybrid), {}, true, true, nullptr},
        {ProjectNode::TypeRootId(ProjectObjectType::Gauges), {}, false, true, "Place Gauge"},
        {ProjectNode::TypeRootId(ProjectObjectType::Labels), {}, false, true, "Add Label"},
        {ProjectNode::TypeRootId(ProjectObjectType::Buildings), {}, false, true, nullptr},
        {ProjectNode::ModelFolderId, {}, false, true, nullptr},
        {folder, {}, true, true, nullptr},
        {QStringLiteral("parameters"), parameters, true, true, nullptr},
        {ProjectNode::ModelObjectId(project->currentModelId(), ProjectNode::DomainId), ProjectNode::ModelFolderId, false, false, "Copy Model"},
    };
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, tree, [] {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) dialog->reject();
        if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) menu->close();
    });
    for (const auto& test : cases) {
        auto* item = ObjectNode(tree, test.selected);
        QVERIFY(item);
        tree->setCurrentItem(item);
        bool menuMatches = false;
        QTimer::singleShot(0, tree, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            QAction* open = nullptr;
            QAction* create = nullptr;
            QAction* place = nullptr;
            for (auto* action : menu->actions()) {
                if (action->text() == QStringLiteral("Open Data…")) open = action;
                if (action->text() == QStringLiteral("New Folder...")) create = action;
                if (test.place && action->text() == QLatin1String(test.place)) place = action;
            }
            const bool modelMenu = test.selected == ProjectNode::ModelFolderId || test.target == ProjectNode::ModelFolderId;
            menuMatches = (modelMenu ? !open : open && open->isEnabled() == test.open) &&
                (create && create->isEnabled()) == test.folder && (!test.place || (place && place->isEnabled()));
            QAction* trigger = test.open ? open : modelMenu ? nullptr : place;
            if (trigger) QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(trigger).center());
            else menu->close();
        });
        watchdog.start(1000);
        QTest::mouseClick(add, Qt::LeftButton);
        watchdog.stop();
        QVERIFY2(menuMatches, qPrintable(test.selected));
        if (test.open || (test.place && test.target != ProjectNode::ModelFolderId)) {
            QCOMPARE(load.count(), 1);
            QCOMPARE(load.takeFirst(), (QList<QVariant>{test.target.isEmpty() ? test.selected : test.target, QStringList{}}));
        } else {
            QCOMPARE(load.count(), 0);
        }
    }

    tree->setCurrentItem(ObjectNode(tree, folder));
    QTimer::singleShot(0, tree, [tree] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) return;
        for (auto* action : menu->actions()) {
            if (action->text() != QStringLiteral("New Folder...")) continue;
            QTimer::singleShot(0, tree, [] {
                if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                    dialog->setTextValue(QStringLiteral("Nested input"));
                    dialog->accept();
                }
            });
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
            return;
        }
        menu->close();
    });
    watchdog.start(1000);
    QTest::mouseClick(add, Qt::LeftButton);
    watchdog.stop();
    const QString created = tree->currentNodeId();
    const auto* layer = project->document().layer(created);
    QVERIFY(layer);
    QCOMPARE(layer->name, QStringLiteral("Nested input"));
    QCOMPARE(layer->parentId, folder);
    QVERIFY(project->undo());
    QVERIFY(!project->document().layer(created));
}

void MapWindowsWorkflowTests::modelSelectionSwitchesThePropertiesAndMapEditors()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    auto* tree = window->objectTree_;
    const auto first = project->currentModelId();
    const auto folder = project->createObjectFolder(ProjectNode::ModelFolderId, QStringLiteral("Alternatives"));
    QTRY_VERIFY(ObjectNode(tree, folder));
    auto* add = window->findChild<QToolButton*>(QStringLiteral("objectTreeAdd"));
    QVERIFY(add);
    tree->setCurrentItem(ObjectNode(tree, first));
    bool lastProtected = false;
    QTimer::singleShot(0, tree, [&] {
        if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
            for (auto* action : menu->actions())
                if (action->text() == QStringLiteral("Delete"))
                    lastProtected = !action->isEnabled() && action->toolTip().contains(QStringLiteral("at least one model"));
            menu->close();
        }
    });
    QTest::mouseClick(add, Qt::LeftButton);
    QVERIFY(lastProtected);
    tree->setCurrentItem(ObjectNode(tree, folder));
    QTimer::singleShot(0, tree, [] {
        if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
            for (auto* action : menu->actions()) if (action->text() == QStringLiteral("New Model")) {
                QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
                return;
            }
            menu->close();
        }
    });
    QTest::mouseClick(add, Qt::LeftButton);
    QCOMPARE(project->models().size(), 2);
    const auto second = project->currentModelId();
    QVERIFY(second != first);
    QCOMPARE(project->document().currentModel().parentId, folder);
    tree->setCurrentItem(ObjectNode(tree, first));

    BuildingModel building;
    building.id = "house";
    building.name = "House";
    building.horizontalCrs = "LOCAL_METRES";
    building.verticalDatum = "MSL";
    building.footprint = {{0, 0}, {2, 0}, {2, 1}, {0, 1}};
    QVERIFY(window->buildingEditor_->addBuilding(building));
    QVERIFY(window->gaugePanel_->addPoint(0.5, 0.5));
    const auto oldGauges = project->document().gauges();

    tree->setCurrentItem(ObjectNode(tree, ProjectNode::ModelObjectId(second, ProjectNode::BuildingsId)));
    QCOMPARE(project->currentModelId(), second);
    QVERIFY(ObjectNode(tree, second)->font(0).bold());
    QVERIFY(!ObjectNode(tree, first)->font(0).bold());
    QCOMPARE(window->propertiesPage(), MainWindow::PropertiesPage::Buildings);
    QVERIFY(project->modelDraft().buildings.isEmpty());
    QVERIFY(window->gaugePanel_->points().isEmpty());
    building.name = QStringLiteral("Second House");
    QVERIFY(window->buildingEditor_->addBuilding(building));
    QCOMPARE(project->modelDraft().buildings.front().name, building.name);

    tree->setCurrentItem(ObjectNode(tree, ProjectNode::ModelObjectId(second, ProjectNode::GaugesId)));
    QCOMPARE(window->propertiesPage(), MainWindow::PropertiesPage::Gauges);
    auto* viewport = MapViewport(window->gridViewer_);
    QVERIFY(viewport);
    auto* map = qobject_cast<QGraphicsView*>(viewport->parentWidget());
    QVERIFY(map);
    window->gridViewer_->mapTools()->startGaugePlacement();
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, map->mapFromScene(QPointF(1.5, 1.5)));
    QTRY_COMPARE(project->document().gauges().size(), 1);
    QVERIFY(project->document().gauges() != oldGauges);

    auto* firstItem = ObjectNode(tree, first);
    QVERIFY(firstItem);
    std::unique_ptr<QMimeData> move(tree->mimeData({firstItem}));
    auto* target = ObjectNode(tree, folder);
    QVERIFY(target && move);
    tree->scrollToItem(target);
    QVERIFY(DragAndDrop(tree->viewport(), tree->visualItemRect(target).center(), move.get()));
    QCOMPARE(project->document().model(first)->parentId, folder);

    tree->setCurrentItem(ObjectNode(tree, ProjectNode::ModelObjectId(first, ProjectNode::GaugesId)));
    QCOMPARE(project->currentModelId(), first);
    QCOMPARE(window->gaugePanel_->points(), oldGauges);
    QCOMPARE(project->modelDraft().buildings.front().name, QStringLiteral("House"));
    QCOMPARE(project->document().model(second)->draft.buildings.front().name, QStringLiteral("Second House"));

    tree->setCurrentItem(ObjectNode(tree, first));
    QTimer::singleShot(0, tree, [] {
        if (auto* editor = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            editor->setTextValue(QStringLiteral("Reference Model"));
            editor->accept();
        }
    });
    QTest::keyClick(tree, Qt::Key_F2);
    QCOMPARE(project->document().model(first)->name, QStringLiteral("Reference Model"));
}

void MapWindowsWorkflowTests::legacyMeshHasNeutralTreeLayersAndMenuNames()
{
    const auto source = root_.filePath(QStringLiteral("old-mesh.json"));
    QVERIFY(Write(source, R"({"format":"nsktsh-hybrid-overlay","version":1,"title":"S7 Japan Sea","grid":{"rows":2,"columns":2,"dx_m":1,"dy_m":1},"strips":[{"begin":0,"end":2,"method":"MC"}]})"));
    Project before;
    const auto terrain = root_.filePath(QStringLiteral("mesh.asc"));
    QVERIFY(Write(terrain, "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-1 -2\n-3 -4\n"));
    before.setBathymetryPath(terrain);
    const auto group = before.addMapOverlayLayers(source, QStringLiteral("MC/DG: S7 Japan Sea"));
    QVERIFY(!group.isEmpty());
    auto legacy = QJsonDocument::fromJson(before.document().encode()).object();
    DropSchemaEightFields(legacy);
    legacy.insert(QStringLiteral("schema_version"), 7);
    auto layers = legacy.value(QStringLiteral("layers")).toArray();
    for (auto index = 0; index < layers.size(); ++index) {
        auto layer = layers[index].toObject();
        if (layer.value("dataset_id") == MapOverlayRole::HybridLines) layer.insert("name", "Lines (MC / DG)");
        if (layer.value("dataset_id") == MapOverlayRole::HybridField) layer.insert("name", "DG field on its triangles");
        if (layer.value("dataset_id") == MapOverlayRole::HybridMesh) layer.insert("name", "DG mesh");
        if (layer.value("dataset_id") == MapOverlayRole::HybridGrid) layer.insert("name", "MC grid");
        layers[index] = layer;
    }
    legacy.insert(QStringLiteral("layers"), layers);
    const auto path = root_.filePath(QStringLiteral("old-mesh.tsunamiproj"));
    QVERIFY(Write(path, QJsonDocument(legacy).toJson()));
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY2(project->loadProject(path, &error), qPrintable(error));
    QCOMPARE(project->document().layer(group)->name, QStringLiteral("S7 Japan Sea"));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    QTRY_COMPARE(window.gridViewer_->hybridOverlayPath(), source);
    auto* mesh = ObjectNode(window.objectTree_, group);
    QVERIFY(mesh);
    QCOMPARE(mesh->text(0), QStringLiteral("S7 Japan Sea"));
    QCOMPARE(mesh->child(0)->text(0), QStringLiteral("Subdomain boundaries"));
    const auto neutral = [](const QString& name) {
        return !name.contains(QStringLiteral("MC/DG"), Qt::CaseInsensitive) &&
            !name.contains(QStringLiteral("MC / DG"), Qt::CaseInsensitive) &&
            !name.contains(QStringLiteral("DG field"), Qt::CaseInsensitive);
    };
    for (auto* tree : window.findChildren<QTreeWidget*>())
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            QVERIFY2(neutral((*it)->text(0)), qPrintable((*it)->text(0)));
    for (auto* list : window.findChildren<QListWidget*>())
        for (int i = 0; i < list->count(); ++i)
            QVERIFY2(neutral(list->item(i)->text()), qPrintable(list->item(i)->text()));
    bool foundOpen = false;
    for (auto* action : window.findChildren<QAction*>()) {
        QVERIFY2(neutral(action->text()), qPrintable(action->text()));
        foundOpen |= action->text() == QStringLiteral("Open Computational Mesh...");
    }
    QVERIFY(foundOpen);
    bool foundRemove = false;
    bool neutralMenu = true;
    QTimer::singleShot(0, window.objectTree_, [&] {
        if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
            for (auto* action : menu->actions()) {
                foundRemove |= action->text() == QStringLiteral("Remove Computational Mesh");
                neutralMenu &= neutral(action->text());
            }
            menu->close();
        }
    });
    window.objectTree_->scrollToItem(mesh);
    emit window.objectTree_->customContextMenuRequested(window.objectTree_->visualItemRect(mesh).center());
    QVERIFY(foundRemove);
    QVERIFY(neutralMenu);
}

void MapWindowsWorkflowTests::treeSearchKeepsAncestorsAndRestoresExpansion()
{
    const auto project = QSharedPointer<Project>::create();
    const QString results = ProjectNode::TypeRootId(ProjectObjectType::Results);
    const QString region = project->createObjectFolder(results, QStringLiteral("Region"));
    const QString harbor = project->createObjectFolder(region, QStringLiteral("Harbor"));
    const QString offshore = project->createObjectFolder(region, QStringLiteral("Offshore"));
    QVERIFY(!region.isEmpty() && !harbor.isEmpty() && !offshore.isEmpty());
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    auto* tree = window.objectTree_;
    auto* search = window.findChild<QLineEdit*>(QStringLiteral("objectTreeSearch"));
    QVERIFY(search);
    QCOMPARE(search->placeholderText(), QStringLiteral("Search"));
    tree->setCurrentItem(ObjectNode(tree, harbor));
    ObjectNode(tree, offshore)->setSelected(true);
    ObjectNode(tree, results)->setExpanded(false);
    ObjectNode(tree, region)->setExpanded(true);
    QVERIFY(ObjectNode(tree, ProjectNode::ModelFolderId)->isExpanded());
    QTest::keyClicks(search, QStringLiteral("hArB"));
    QVERIFY(!ObjectNode(tree, results)->isHidden());
    QVERIFY(ObjectNode(tree, results)->isExpanded());
    QVERIFY(!ObjectNode(tree, region)->isHidden());
    QVERIFY(ObjectNode(tree, region)->isExpanded());
    QVERIFY(!ObjectNode(tree, harbor)->isHidden());
    QVERIFY(ObjectNode(tree, offshore)->isHidden());
    QVERIFY(ObjectNode(tree, ProjectNode::ModelFolderId)->isHidden());

    // A rebuild must preserve the unfiltered expansion and selection, including hidden rows.
    QVERIFY(project->renameObjectFolder(offshore, QStringLiteral("Harbor East")));
    QTRY_COMPARE(ObjectNode(tree, offshore)->text(0), QStringLiteral("Harbor East"));
    QVERIFY(!ObjectNode(tree, offshore)->isHidden());
    search->setText(QStringLiteral("no such folder"));
    for (int i = 0; i < tree->topLevelItemCount(); ++i) QVERIFY(tree->topLevelItem(i)->isHidden());

    search->clear();
    for (QTreeWidgetItemIterator it(tree); *it; ++it) QVERIFY(!(*it)->isHidden());
    QVERIFY(!ObjectNode(tree, results)->isExpanded());
    QVERIFY(ObjectNode(tree, region)->isExpanded());
    QVERIFY(ObjectNode(tree, ProjectNode::ModelFolderId)->isExpanded());
    QCOMPARE(tree->currentNodeId(), harbor);
    QVERIFY(ObjectNode(tree, harbor)->isSelected());
    QVERIFY(ObjectNode(tree, offshore)->isSelected());
}

void MapWindowsWorkflowTests::treeHeaderSortsObjectsWithoutMovingSections()
{
    const auto project = QSharedPointer<Project>::create();
    const QString results = ProjectNode::TypeRootId(ProjectObjectType::Results);
    const QString zulu = project->createObjectFolder(results, QStringLiteral("Zulu"));
    const QString alpha = project->createObjectFolder(results, QStringLiteral("Alpha"));
    QVERIFY(!zulu.isEmpty() && !alpha.isEmpty());
    QVERIFY(!project->createObjectFolder(zulu, QStringLiteral("West")).isEmpty());
    QVERIFY(!project->createObjectFolder(zulu, QStringLiteral("East")).isEmpty());
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    auto* tree = window.objectTree_;
    auto* header = tree->header();
    QVERIFY(header->isVisible());
    QCOMPARE(tree->headerItem()->text(0), QStringLiteral("Name"));
    const auto sections = [tree] {
        QStringList names;
        for (int i = 0; i < tree->topLevelItemCount(); ++i) names.append(tree->topLevelItem(i)->text(0));
        return names;
    };
    const auto childNames = [](const QTreeWidgetItem* parent) {
        QStringList names;
        for (int i = 0; i < parent->childCount(); ++i) names.append(parent->child(i)->text(0));
        return names;
    };
    const QStringList original = sections();
    const auto* section = ObjectNode(tree, results);
    const auto* folder = ObjectNode(tree, zulu);
    tree->setCurrentItem(ObjectNode(tree, alpha));
    QCOMPARE(childNames(section), (QStringList{QStringLiteral("Zulu"), QStringLiteral("Alpha")}));
    QCOMPARE(childNames(folder), (QStringList{QStringLiteral("West"), QStringLiteral("East")}));
    const QByteArray before = project->document().encode();
    QTest::mouseClick(header->viewport(), Qt::LeftButton);
    QCOMPARE(sections(), original);
    QVERIFY(header->isSortIndicatorShown());
    QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
    QCOMPARE(childNames(section), (QStringList{QStringLiteral("Alpha"), QStringLiteral("Zulu")}));
    QCOMPARE(childNames(folder), (QStringList{QStringLiteral("East"), QStringLiteral("West")}));
    QTest::mouseClick(header->viewport(), Qt::LeftButton);
    QCOMPARE(sections(), original);
    QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
    QCOMPARE(childNames(section), (QStringList{QStringLiteral("Zulu"), QStringLiteral("Alpha")}));
    QCOMPARE(childNames(folder), (QStringList{QStringLiteral("West"), QStringLiteral("East")}));
    QCOMPARE(project->document().encode(), before);
    QCOMPARE(tree->currentNodeId(), alpha);
    QVERIFY(!project->createObjectFolder(results, QStringLiteral("Beta")).isEmpty());
    QTRY_COMPARE(childNames(ObjectNode(tree, results)),
                 (QStringList{QStringLiteral("Zulu"), QStringLiteral("Beta"), QStringLiteral("Alpha")}));
    QCOMPARE(sections(), original);
    QCOMPARE(tree->currentNodeId(), alpha);
}

void MapWindowsWorkflowTests::treeSectionCheckIsAnUndoableActiveMapEdit()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    auto* tree = window->objectTree_;
    const QString viewId = tree->viewId();
    const QString other = project->addView(QStringLiteral("section-other"), QStringLiteral("Other"));
    QVERIFY(!other.isEmpty());
    const QString root = ProjectNode::TypeRootId(ProjectObjectType::Terrain);
    const QString terrain = QStringLiteral("bathymetry");
    const QString shore = WorkspaceDocument::ShorelineLayerId;
    QTRY_COMPARE(ObjectNode(tree, root)->checkState(0), Qt::Checked);
    TreeItem(tree, shore)->setCheckState(0, Qt::Unchecked);
    QTRY_COMPARE(ObjectNode(tree, root)->checkState(0), Qt::PartiallyChecked);
    auto* search = window->findChild<QLineEdit*>(QStringLiteral("objectTreeSearch"));
    QVERIFY(search);
    // Filtering must not change which layers the section controls.
    search->setText(TreeItem(tree, shore)->text(0));
    tree->setCurrentItem(ObjectNode(tree, root));
    const QByteArray before = project->document().encode();
    QTest::keyClick(tree, Qt::Key_Space);
    QCOMPARE(ObjectNode(tree, root)->checkState(0), Qt::Unchecked);
    QVERIFY(!State(*project, viewId, terrain)->visible);
    QVERIFY(!State(*project, viewId, shore)->visible);
    QVERIFY(State(*project, other, terrain)->visible);
    QVERIFY(State(*project, other, shore)->visible);
    QVERIFY(project->undo());
    QCOMPARE(project->document().encode(), before);
    QTRY_COMPARE(ObjectNode(tree, root)->checkState(0), Qt::PartiallyChecked);
    search->clear();
    ObjectNode(tree, root)->setCheckState(0, Qt::Unchecked);
    ObjectNode(tree, root)->setCheckState(0, Qt::Checked);
    QCOMPARE(ObjectNode(tree, root)->checkState(0), Qt::Checked);
    QVERIFY(State(*project, viewId, terrain)->visible);
    QVERIFY(State(*project, viewId, shore)->visible);
}

void MapWindowsWorkflowTests::treeMenusTargetTheirFolderAndF2Renames()
{
    Project project;
    ObjectTreeWidget tree;
    const QString root = ProjectNode::TypeRootId(ProjectObjectType::Results);
    const QString folder = project.createObjectFolder(root, QStringLiteral("Run group"));
    QVERIFY(!folder.isEmpty());
    tree.bind(&project, project.views().front().id);
    tree.resize(360, 460);
    tree.show();
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &tree, [] {
        if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) menu->close();
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) dialog->reject();
    });
    QSignalSpy load(&tree, &ObjectTreeWidget::loadRequested);
    for (const QString& id : {root, folder}) {
        auto* item = ObjectNode(&tree, id);
        QVERIFY(item);
        bool actionFound = false;
        QTimer::singleShot(0, &tree, [&actionFound] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            for (auto* action : menu->actions()) {
                if (action->text() != QStringLiteral("Open Data…")) continue;
                actionFound = true;
                QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
                return;
            }
            menu->close();
        });
        watchdog.start(1000);
        emit tree.customContextMenuRequested(tree.visualItemRect(item).center());
        watchdog.stop();
        QVERIFY(actionFound);
        QCOMPARE(load.count(), 1);
        QCOMPARE(load.takeFirst(), (QList<QVariant>{id, QStringList{}}));
    }

    tree.setCurrentItem(ObjectNode(&tree, folder));
    QTimer::singleShot(0, &tree, [] {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            dialog->setTextValue(QStringLiteral("Renamed runs"));
            dialog->accept();
        }
    });
    watchdog.start(1000);
    QTest::keyClick(&tree, Qt::Key_F2);
    watchdog.stop();
    QCOMPARE(project.document().layer(folder)->name, QStringLiteral("Renamed runs"));
    QVERIFY(project.undo());
    QCOMPARE(project.document().layer(folder)->name, QStringLiteral("Run group"));
}

void MapWindowsWorkflowTests::treeDropLoadsByTypeAndChecksFoldersPerMap()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    auto* tree = window->objectTree_;
    const QString terrainRoot = ProjectNode::TypeRootId(ProjectObjectType::Terrain);
    const QString terrainFolder = project->createObjectFolder(terrainRoot, QStringLiteral("Survey"));
    const QString parFolder = project->createObjectFolder(ProjectNode::TypeRootId(ProjectObjectType::Parameters), QStringLiteral("Settings"));
    const QString overlayFolder = project->createObjectFolder(ProjectNode::TypeRootId(ProjectObjectType::Hybrid), QStringLiteral("Mesh"));
    QVERIFY(!terrainFolder.isEmpty() && !parFolder.isEmpty() && !overlayFolder.isEmpty());
    const auto drop = [tree](const QString& id, const QMimeData& data) {
        auto* item = ObjectNode(tree, id);
        if (!item) return false;
        tree->scrollToItem(item);
        return DragAndDrop(tree->viewport(), tree->visualItemRect(item).center(), &data);
    };
    const auto files = [&drop](const QString& id, const QString& path) {
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(path)});
        return drop(id, data);
    };
    const QString par = root_.filePath(QStringLiteral("other.par"));
    QVERIFY(ParameterSet{}.saveToFile(par));
    QTRY_VERIFY(ObjectNode(tree, parFolder));
    QVERIFY(files(terrainFolder, par));
    QVERIFY(window->statusBar()->currentMessage().contains(QStringLiteral("cannot be opened in this data type")));
    QCOMPARE(project->parFilePath(), root_.filePath(QStringLiteral("maps.par")));
    QVERIFY(files(parFolder, par));
    QCOMPARE(project->parFilePath(), par);
    QCOMPARE(project->document().layer(QStringLiteral("parameters"))->parentId, parFolder);

    const QString asc = root_.filePath(QStringLiteral("drop.asc"));
    QVERIFY(Write(asc, "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-4 -5\n-6 -7\n"));
    QVERIFY(files(terrainFolder, asc));
    QVERIFY(project->renameObjectFolder(terrainFolder, QStringLiteral("Japan Sea survey")));
    QTRY_COMPARE_WITH_TIMEOUT(project->bathymetryPath(), asc, 10000);
    QCOMPARE(project->document().layer(QStringLiteral("bathymetry"))->parentId, terrainFolder);

    const QString overlay = root_.filePath(QStringLiteral("drop-overlay.json"));
    QVERIFY(Write(overlay, R"({"format":"nsktsh-hybrid-overlay","version":1,"title":"Fixture",
        "grid":{"rows":2,"columns":2,"dx_m":1,"dy_m":1},"strips":[{"begin":0,"end":2,"method":"MC"}]})"));
    QVERIFY(files(overlayFolder, overlay));
    QTRY_COMPARE(ObjectNode(tree, overlayFolder)->childCount(), 1);
    QCOMPARE(ObjectNode(tree, overlayFolder)->child(0)->childCount(), 4);

    const QString viewId = window->viewId();
    const QString second = project->addView(QStringLiteral("other-map"), QStringLiteral("Other map"));
    QVERIFY(!second.isEmpty());
    QTRY_COMPARE(ObjectNode(tree, terrainFolder)->checkState(0), Qt::Checked);
    TreeItem(tree, WorkspaceDocument::ShorelineLayerId)->setCheckState(0, Qt::Unchecked);
    QTRY_COMPARE(ObjectNode(tree, terrainFolder)->checkState(0), Qt::PartiallyChecked);
    ObjectNode(tree, terrainFolder)->setCheckState(0, Qt::Checked); // clicking the mixed box hides it
    QTRY_COMPARE(ObjectNode(tree, terrainFolder)->checkState(0), Qt::Unchecked);
    QVERIFY(!State(*project, viewId, QStringLiteral("bathymetry"))->visible);
    QVERIFY(State(*project, second, QStringLiteral("bathymetry"))->visible);
    QVERIFY(project->undo());
    QVERIFY(State(*project, viewId, QStringLiteral("bathymetry"))->visible);
    QVERIFY(!State(*project, viewId, terrainFolder)->visible);
    QVERIFY(!window->layerList_->shownLayerIds().contains(terrainFolder));

    QTRY_VERIFY(TreeItem(tree, QStringLiteral("bathymetry")));
    const std::unique_ptr<QMimeData> terrain(tree->mimeData({TreeItem(tree, QStringLiteral("bathymetry"))}));
    QVERIFY(terrain);
    QVERIFY(!drop(parFolder, *terrain));
    QCOMPARE(project->document().layer(QStringLiteral("bathymetry"))->parentId, terrainFolder);
    QVERIFY(drop(terrainRoot, *terrain));
    QVERIFY(project->document().layer(QStringLiteral("bathymetry"))->parentId.isEmpty());
    QVERIFY(project->undo());
    QCOMPARE(project->document().layer(QStringLiteral("bathymetry"))->parentId, terrainFolder);

    // The existing grid reader also accepts a numeric Z matrix with a .grd suffix.
    const QString grd = root_.filePath(QStringLiteral("drop.grd"));
    QVERIFY(Write(grd, "-1 -2\n-3 -4\n"));
    QVERIFY(files(terrainFolder, grd));
    QTRY_COMPARE_WITH_TIMEOUT(project->bathymetryPath(), grd, 10000);
    QCOMPARE(project->document().layer(QStringLiteral("bathymetry"))->parentId, terrainFolder);
}

void MapWindowsWorkflowTests::layoutHasObjectsLayersAndPropertiesOnly()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    // Shown: objects and layers on the left, properties on the right. Tools are closed.
    QStringList shown;
    for (auto* dock : window->findChildren<QDockWidget*>())
        if (dock->isVisible()) shown.append(dock->objectName());
    shown.sort();
    QCOMPARE(shown, (QStringList{QStringLiteral("layersDock"), QStringLiteral("objectsDock"), QStringLiteral("propertiesDock")}));
    QCOMPARE(window->dockWidgetArea(window->objectsDock_), Qt::LeftDockWidgetArea);
    QCOMPARE(window->dockWidgetArea(window->layersDock_), Qt::LeftDockWidgetArea);
    QVERIFY(window->objectsDock_->geometry().top() < window->layersDock_->geometry().top());
    QCOMPARE(window->dockWidgetArea(window->propertiesDock_), Qt::RightDockWidgetArea);
    // Nothing selected: the panel keeps its width, the map gets the rest
    // (the widest form scrolls instead of widening the panel).
    QTRY_VERIFY2(window->propertiesDock_->width() < window->width() / 3,
                 qPrintable(QStringLiteral("properties %1 of %2").arg(window->propertiesDock_->width()).arg(window->width())));
    // The time row lives under the map and appears only for a series of frames.
    auto* timeline = window->gridViewer_->animationPlayer();
    QVERIFY(window->gridViewer_->isAncestorOf(timeline));
    QVERIFY(!timeline->isVisible());
    // Help is the last menu.
    const auto menus = window->menuBar()->actions();
    QVERIFY(!menus.isEmpty());
    QCOMPARE(menus.last()->menu()->objectName(), QStringLiteral("helpMenu"));
    // The map is a window of the map area.
    QVERIFY(qobject_cast<QMdiArea*>(window->centralWidget()));
    QCOMPARE(window->mapArea_->subWindowList().size(), 1);
}

void MapWindowsWorkflowTests::layerListOrdersAndHidesLayersOfTheMap()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    const QString viewId = window->viewId();
    auto* list = window->layerList_;
    // Drawn, top first: the overlays added after the terrain are above it.
    QTRY_VERIFY(list->shownLayerIds().contains(WorkspaceDocument::ShorelineLayerId));
    QVERIFY(list->shownLayerIds().contains(QStringLiteral("bathymetry")));
    QVERIFY(!list->shownLayerIds().contains(QStringLiteral("parameters")));   // not drawn
    QVERIFY(!list->shownLayerIds().contains(WorkspaceDocument::ComputationalGridLayerId));   // off at first
    QVERIFY(OrderOf(*project, viewId, WorkspaceDocument::ShorelineLayerId) > OrderOf(*project, viewId, QStringLiteral("bathymetry")));

    // Bottom button: the shoreline goes under the terrain, as one undoable change.
    list->selectLayer(WorkspaceDocument::ShorelineLayerId);
    QCOMPARE(list->currentLayerId(), WorkspaceDocument::ShorelineLayerId);
    list->findChild<QToolButton*>(QStringLiteral("layerToBottom"))->click();
    QTRY_VERIFY(OrderOf(*project, viewId, WorkspaceDocument::ShorelineLayerId) <
                OrderOf(*project, viewId, QStringLiteral("bathymetry")));
    QTRY_COMPARE(list->shownLayerIds().last(), WorkspaceDocument::ShorelineLayerId);
    QVERIFY(project->undo());
    QTRY_VERIFY(OrderOf(*project, viewId, WorkspaceDocument::ShorelineLayerId) >
                OrderOf(*project, viewId, QStringLiteral("bathymetry")));

    // Moving to a position (what a drop does) keeps the hidden layers in place.
    const int gridBefore = OrderOf(*project, viewId, WorkspaceDocument::ComputationalGridLayerId);
    QTRY_VERIFY(list->shownLayerIds().first() != QStringLiteral("bathymetry"));
    QVERIFY(list->moveTo(QStringLiteral("bathymetry"), 0));
    QTRY_COMPARE(list->shownLayerIds().first(), QStringLiteral("bathymetry"));
    QCOMPARE(OrderOf(*project, viewId, WorkspaceDocument::ComputationalGridLayerId), gridBefore);

    // Hide: off this map, unchecked in the object tree.
    list->selectLayer(WorkspaceDocument::ShorelineLayerId);
    list->findChild<QToolButton*>(QStringLiteral("layerHide"))->click();
    QTRY_VERIFY(!State(*project, viewId, WorkspaceDocument::ShorelineLayerId)->visible);
    QTRY_VERIFY(!list->shownLayerIds().contains(WorkspaceDocument::ShorelineLayerId));
    QTRY_COMPARE(TreeItem(window->objectTree_, WorkspaceDocument::ShorelineLayerId)->checkState(0), Qt::Unchecked);
}

void MapWindowsWorkflowTests::objectTreeShowsDerivedOverlaysAndChecksTheMap()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    const QString viewId = window->viewId();
    auto* tree = window->objectTree_;
    QTRY_VERIFY(TreeItem(tree, WorkspaceDocument::ComputationalGridLayerId));
    QTreeWidgetItem* grid = TreeItem(tree, WorkspaceDocument::ComputationalGridLayerId);
    QCOMPARE(grid->parent()->data(0, Qt::UserRole).toString(), QStringLiteral("parameters"));
    QCOMPARE(grid->checkState(0), Qt::Unchecked);
    // The terrain is known by its file name (the tree is rebuilt on the next event loop).
    QTRY_VERIFY(TreeItem(tree, QStringLiteral("bathymetry")));
    QTreeWidgetItem* terrain = TreeItem(tree, QStringLiteral("bathymetry"));
    QCOMPARE(terrain->text(0), QStringLiteral("maps.asc"));
    QCOMPARE(TreeItem(tree, WorkspaceDocument::ShorelineLayerId)->parent(), terrain);
    grid = TreeItem(tree, WorkspaceDocument::ComputationalGridLayerId);

    // A check box shows the object in the map and puts it on the layer list.
    grid->setCheckState(0, Qt::Checked);
    QTRY_VERIFY(State(*project, viewId, WorkspaceDocument::ComputationalGridLayerId)->visible);
    QTRY_VERIFY(window->layerList_->shownLayerIds().contains(WorkspaceDocument::ComputationalGridLayerId));
    // The map draws the calculation grid.
    auto* mesh = window->gridViewer_->findChild<QAction*>(QStringLiteral("computationalMeshToggle"));
    QTRY_VERIFY(mesh && mesh->isChecked());

    // One MC/DG overlay per map: adding another hides the parts of the first,
    // and showing a part of the first again hides the second.
    const QString first = root_.filePath(QStringLiteral("first-mcdg.json"));
    const QString second = root_.filePath(QStringLiteral("second-mcdg.json"));
    QVERIFY(Write(first, "{}") && Write(second, "{}"));
    QString error;
    QVERIFY2(!project->addMapOverlayLayers(first, QStringLiteral("first"), &error).isEmpty(), qPrintable(error));
    QVERIFY2(!project->addMapOverlayLayers(second, QStringLiteral("second"), &error).isEmpty(), qPrintable(error));
    const auto linesOf = [&project](const QString& path) {
        for (const WorkspaceLayerData& layer : project->layers())
            if (layer.datasetId == MapOverlayRole::HybridLines && QFileInfo(layer.sourcePath) == QFileInfo(path)) return layer.id;
        return QString();
    };
    QVERIFY(!State(*project, viewId, linesOf(first))->visible);
    QVERIFY(State(*project, viewId, linesOf(second))->visible);
    QTRY_VERIFY(TreeItem(tree, linesOf(first)));
    TreeItem(tree, linesOf(first))->setCheckState(0, Qt::Checked);
    QTRY_VERIFY(State(*project, viewId, linesOf(first))->visible);
    QVERIFY(!State(*project, viewId, linesOf(second))->visible);
    // The overlay files are empty here: the map reports them, nothing stays drawn.
    QTRY_VERIFY(window->gridViewer_->hybridOverlayPath().isEmpty());

    // Selecting a model object shows its editor in the Properties panel.
    tree->selectModelObject(ObjectTreeWidget::ModelObject::Domain);
    emit tree->modelObjectSelected(ObjectTreeWidget::ModelObject::Domain);
    QCOMPARE(window->propertiesPage(), MainWindow::PropertiesPage::Domain);
    // Selecting the parameter file shows the calculation parameters.
    tree->setCurrentItem(TreeItem(tree, QStringLiteral("parameters")));
    QTRY_COMPARE(window->propertiesPage(), MainWindow::PropertiesPage::Parameters);
}

void MapWindowsWorkflowTests::lineColourOfAnOverlayIsAPropertyOfTheMap()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    const QString viewId = window->viewId();
    QTRY_VERIFY(TreeItem(window->objectTree_, WorkspaceDocument::ComputationalGridLayerId));
    window->objectTree_->setCurrentItem(TreeItem(window->objectTree_, WorkspaceDocument::ComputationalGridLayerId));
    QTRY_COMPARE(window->propertiesPage(), MainWindow::PropertiesPage::Layer);
    auto* properties = window->gridViewer_->layerPropertiesWidget();
    QCOMPARE(properties->layerId(), WorkspaceDocument::ComputationalGridLayerId);
    auto* colour = properties->findChild<QToolButton*>(QStringLiteral("layerLineColour"));
    auto* width = properties->findChild<QDoubleSpinBox*>(QStringLiteral("layerLineWidth"));
    QVERIFY(colour && width && colour->isVisibleTo(properties));
    QCOMPARE(colour->text(), QStringLiteral("#ffff00"));   // yellow until changed
    // A white grid, as the owner asked: stored with this map's layer state.
    WorkspaceLayerState state = *State(*project, viewId, WorkspaceDocument::ComputationalGridLayerId);
    state.style.insert(WorkspaceLayerStyle::LineColor, QStringLiteral("#ffffff"));
    QVERIFY(project->setLayerState(viewId, state));
    QTRY_COMPARE(colour->text(), QStringLiteral("#ffffff"));
    width->setValue(2.5);
    QTRY_COMPARE(State(*project, viewId, WorkspaceDocument::ComputationalGridLayerId)->style
                     .value(WorkspaceLayerStyle::LineWidth).toDouble(), 2.5);
    // The terrain has isolines and a legend switch instead.
    auto* terrain = TreeItem(window->objectTree_, QStringLiteral("bathymetry"));
    QVERIFY(terrain);
    window->objectTree_->setCurrentItem(terrain);
    QTRY_COMPARE(properties->layerId(), QStringLiteral("bathymetry"));
    QTRY_VERIFY(!colour->isVisibleTo(properties));
    QVERIFY(properties->findChild<QCheckBox*>(QStringLiteral("layerIsolines"))->isVisibleTo(properties));
    auto* legend = properties->findChild<QCheckBox*>(QStringLiteral("layerLegend"));
    QVERIFY(legend && legend->isVisibleTo(properties));
    // No colour strip beside the map: the legend is drawn over it when switched on.
    QVERIFY(!window->gridViewer_->gradientEditor()->isVisible());
    QVERIFY(!window->gridViewer_->legendAt(QStringLiteral("bottom_right")));
    legend->setChecked(true);
    QTRY_VERIFY(window->gridViewer_->legendAt(QStringLiteral("bottom_right")) &&
                window->gridViewer_->legendAt(QStringLiteral("bottom_right"))->isVisible());
    QVERIFY(State(*project, viewId, QStringLiteral("bathymetry"))->style.value(WorkspaceLayerStyle::Legend).toBool());
    // Another corner.
    auto* corner = properties->findChild<QComboBox*>(QStringLiteral("layerLegendCorner"));
    QVERIFY(corner && corner->isEnabled());
    corner->setCurrentIndex(corner->findData(QStringLiteral("top_left")));
    emit corner->activated(corner->currentIndex());
    QTRY_VERIFY(window->gridViewer_->legendAt(QStringLiteral("top_left")) &&
                window->gridViewer_->legendAt(QStringLiteral("top_left"))->isVisible());
    QVERIFY(!window->gridViewer_->legendAt(QStringLiteral("bottom_right"))->isVisible());
    legend->setChecked(false);
    QTRY_VERIFY(!window->gridViewer_->legendAt(QStringLiteral("top_left"))->isVisible());
}

void MapWindowsWorkflowTests::newMapReusesTerrainWithTheSamePaletteAndRange()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    const QString firstId = window->viewId();
    const QString bathymetry = QStringLiteral("bathymetry");
    auto* first = window->gridViewer_->scene();
    const auto tileKey = [&](const GridScene& scene, const QString& viewId) {
        const double z = 1.0 + 10.0 * OrderOf(*project, viewId, bathymetry);
        for (auto* item : scene.items()) {
            auto* tile = qgraphicsitem_cast<QGraphicsPixmapItem*>(item);
            if (tile && tile->zValue() == z) return tile->pixmap().cacheKey();
        }
        return qint64{0};
    };
    const auto start = first->bathymetryColourPasses();
    const auto reference = tileKey(*first, firstId);
    QVERIFY(reference);
    QString error;
    const QString secondId = project->addView({}, QStringLiteral("Second"));
    window->openMapWindow(secondId);
    auto* second = window->extraMaps_.front().viewer->scene();
    qInfo() << "Colour passes while opening second map:" << first->bathymetryColourPasses() - start
            << second->bathymetryColourPasses();
    QCOMPARE(first->bathymetryColourPasses(), start);
    QCOMPARE(second->bathymetryColourPasses(), 0ULL);
    QCOMPARE(tileKey(*second, secondId), reference);

    auto state = *State(*project, secondId, bathymetry);
    const auto initial = state;
    state.rangeMinimum = 0.0;
    state.rangeMaximum = 50.0;
    QVERIFY2(project->setLayerState(secondId, state, &error), qPrintable(error));
    QCOMPARE(second->bathymetryColourPasses(), 1ULL);
    QVERIFY(tileKey(*second, secondId) != reference);
    state.palette = QStringLiteral("hot_r");
    QVERIFY2(project->setLayerState(secondId, state, &error), qPrintable(error));
    QCOMPARE(second->bathymetryColourPasses(), 2ULL);
    QVERIFY2(project->setLayerState(secondId, initial, &error), qPrintable(error));
    QCOMPARE(second->bathymetryColourPasses(), 2ULL);
    QCOMPARE(tileKey(*second, secondId), reference);
    QCOMPARE(tileKey(*first, firstId), reference);
}

void MapWindowsWorkflowTests::secondMapWindowKeepsItsOwnLayers()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    const QString mainView = window->viewId();
    auto* add = window->findChild<QAction*>(QStringLiteral("newMapWindowAction"));
    QVERIFY(add);
    add->trigger();
    QCOMPARE(window->extraMaps_.size(), 1);
    const QString second = window->extraMaps_.front().viewId;
    QVERIFY(second != mainView);
    QCOMPARE(window->mapArea_->subWindowList().size(), 2);
    // The panels follow the new map window.
    QTRY_COMPARE(window->activeViewId(), second);
    QCOMPARE(window->objectTree_->viewId(), second);
    QCOMPARE(window->layerList_->viewId(), second);

    // Hiding the terrain in the second map leaves the main map as it was.
    TreeItem(window->objectTree_, QStringLiteral("bathymetry"))->setCheckState(0, Qt::Unchecked);
    QTRY_VERIFY(!State(*project, second, QStringLiteral("bathymetry"))->visible);
    QVERIFY(State(*project, mainView, QStringLiteral("bathymetry"))->visible);
    QTRY_VERIFY(!window->layerList_->shownLayerIds().contains(QStringLiteral("bathymetry")));

    // The comparison, profile and coast panels work on the active map window too.
    GridViewerWidget* secondViewer = window->extraMaps_.front().viewer;
    QCOMPARE(window->analysisPanel_->viewId(), second);
    QVERIFY(window->analysisDock_->windowTitle().endsWith(window->extraMaps_.front().window->windowTitle()));
    QCOMPARE(window->profileDock_->widget(), static_cast<QWidget*>(secondViewer->profileTool()));
    QCOMPARE(window->coastDock_->widget(), static_cast<QWidget*>(secondViewer->coastTool()));
    QVERIFY(!window->gridViewer_->profileTool()->isVisible());
    // A profile line drawn in the second map is kept with it, not with the main map.
    const QVector<QPointF> line{{0.5, 0.5}, {2.0, 1.5}};
    emit secondViewer->mapTools()->profilePolylineChanged(line);
    QTRY_COMPARE(project->view(second)->profilePolyline.size(), 2);
    QVERIFY(project->view(mainView)->profilePolyline.isEmpty());

    // Back to the main map: the tree and the list show its layers again.
    window->mapArea_->setActiveSubWindow(window->mainMapWindow_);
    QTRY_COMPARE(window->activeViewId(), mainView);
    QCOMPARE(window->analysisPanel_->viewId(), mainView);
    QCOMPARE(window->profileDock_->widget(), static_cast<QWidget*>(window->gridViewer_->profileTool()));
    QVERIFY(!secondViewer->profileTool()->isVisible());
    // A coast polygon finished in the second map opens its chart there.
    QVERIFY(!window->coastDock_->isVisible());
    emit secondViewer->coastAnalysisRequested();
    QTRY_COMPARE(window->activeViewId(), second);
    QVERIFY(window->coastDock_->isVisible());
    QCOMPARE(window->coastDock_->widget(), static_cast<QWidget*>(secondViewer->coastTool()));
    window->coastDock_->hide();
    window->mapArea_->setActiveSubWindow(window->mainMapWindow_);
    QTRY_COMPARE(window->activeViewId(), mainView);
    QTRY_COMPARE(TreeItem(window->objectTree_, QStringLiteral("bathymetry"))->checkState(0), Qt::Checked);
    QTRY_VERIFY(window->layerList_->shownLayerIds().contains(QStringLiteral("bathymetry")));

    // Side by side and back to tabs (Window menu).
    auto* side = window->findChild<QAction*>(QStringLiteral("mapWindowsSideBySide"));
    QVERIFY(side);
    side->trigger();
    QCOMPARE(window->mapArea_->viewMode(), QMdiArea::SubWindowView);
    for (QMdiSubWindow* sub : window->mapArea_->subWindowList()) QVERIFY(sub->isVisible());
    window->refreshWindowMenu();
    auto* tabs = window->findChild<QAction*>(QStringLiteral("mapWindowsAsTabs"));
    QVERIFY(tabs);
    tabs->trigger();
    QCOMPARE(window->mapArea_->viewMode(), QMdiArea::TabbedView);

    // Closing a map window hides it; the project keeps its view.
    window->extraMaps_.front().window->close();
    QTRY_VERIFY(!window->extraMaps_.front().window->isVisible());
    QVERIFY(project->view(second));
    window->openMapWindow(second);
    QTRY_VERIFY(window->extraMaps_.front().window->isVisible());
    // Deleting it removes the view.
    window->deleteMapWindow(second);
    QVERIFY(!project->view(second));
    QCOMPARE(window->extraMaps_.size(), 0);
    QCOMPARE(window->activeViewId(), mainView);
}

void MapWindowsWorkflowTests::objectsAreDraggedFromTheTreeToMapsAndLists()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    const QString mainView = window->viewId();
    auto* tree = window->objectTree_;
    QTRY_VERIFY(TreeItem(tree, WorkspaceDocument::ComputationalGridLayerId) &&
                TreeItem(tree, WorkspaceDocument::ComputationMaskLayerId));

    // The tree builds itself from the project's nodes: every node has a parent, a name and a kind.
    const QVector<ProjectNode> nodes = ProjectNode::Collect(*project, mainView);
    const auto node = [&nodes](const QString& id) {
        return std::find_if(nodes.cbegin(), nodes.cend(), [&id](const ProjectNode& value) { return value.id == id; });
    };
    QVERIFY(node(WorkspaceDocument::ComputationalGridLayerId) != nodes.cend());
    QCOMPARE(node(WorkspaceDocument::ComputationalGridLayerId)->parentId, QStringLiteral("parameters"));
    QCOMPARE(node(WorkspaceDocument::ComputationalGridLayerId)->fullName,
             QStringLiteral("Calculation parameters / maps.par / Computational grid"));
    QCOMPARE(node(WorkspaceDocument::ComputationalGridLayerId)->kind, ProjectNodeKind::DerivedOverlay);
    QVERIFY(node(WorkspaceDocument::ComputationalGridLayerId)->drawable);
    QVERIFY(!node(QStringLiteral("parameters"))->drawable);   // the parameter file is not drawn itself
    QCOMPARE(node(ProjectNode::ModelObjectId(project->currentModelId(), ProjectNode::DomainId))->parentId, project->currentModelId());
    auto* parameters = TreeItem(tree, QStringLiteral("parameters"));
    QVERIFY(parameters->flags() & Qt::ItemIsDragEnabled);
    std::unique_ptr<QMimeData> parameterDrag(tree->mimeData({parameters}));
    QVERIFY(parameterDrag);
    QVERIFY(ProjectNodeMime::Decode(parameterDrag.get(), *project).isEmpty());
    QCOMPARE(ProjectNodeMime::DecodeTreeNodes(parameterDrag.get(), *project), QStringList{QStringLiteral("parameters")});

    // Onto the map: shown there and selected. Nothing leaves the tree.
    std::unique_ptr<QMimeData> grid(tree->mimeData({TreeItem(tree, WorkspaceDocument::ComputationalGridLayerId)}));
    QVERIFY(grid);
    QWidget* mainViewport = MapViewport(window->gridViewer_);
    QVERIFY(mainViewport);
    // Objects of another project are refused.
    Project other;
    std::unique_ptr<QMimeData> foreign(ProjectNodeMime::Encode(other, {WorkspaceDocument::ComputationalGridLayerId}));
    QVERIFY(!DragAndDrop(mainViewport, mainViewport->rect().center(), foreign.get()));
    QVERIFY(DragAndDrop(mainViewport, mainViewport->rect().center(), grid.get()));
    QTRY_VERIFY(State(*project, mainView, WorkspaceDocument::ComputationalGridLayerId)->visible);
    QTRY_COMPARE(tree->currentLayerId(), WorkspaceDocument::ComputationalGridLayerId);
    QVERIFY(TreeItem(tree, WorkspaceDocument::ComputationalGridLayerId));

    // Onto the layer list: shown at that place, as one undoable change.
    auto* list = window->layerList_;
    // The list is rebuilt after the change of the map: wait for the grid on it.
    QTRY_VERIFY(list->shownLayerIds().contains(WorkspaceDocument::ComputationalGridLayerId) &&
                list->list()->count() == list->shownLayerIds().size() && list->list()->count() >= 2);
    const QStringList before = list->shownLayerIds();
    const QString anchor = before.at(1);
    std::unique_ptr<QMimeData> mask(tree->mimeData({TreeItem(tree, WorkspaceDocument::ComputationMaskLayerId)}));
    QVERIFY(mask);
    // Dropped on the upper half of the second row: drawn right above that layer.
    const QRect second = list->list()->visualItemRect(list->list()->item(1));
    QVERIFY(DragAndDrop(list->list()->viewport(), QPoint(second.left() + 4, second.top() + 2), mask.get()));
    QTRY_VERIFY(list->shownLayerIds().contains(WorkspaceDocument::ComputationMaskLayerId));
    const QStringList after = list->shownLayerIds();
    QCOMPARE(after.indexOf(WorkspaceDocument::ComputationMaskLayerId), after.indexOf(anchor) - 1);
    QCOMPARE(after.first(), before.first());
    QCOMPARE(after.size(), before.size() + 1);
    QVERIFY(project->undo());
    QTRY_VERIFY(!State(*project, mainView, WorkspaceDocument::ComputationMaskLayerId)->visible);
    QTRY_COMPARE(list->shownLayerIds(), before);

    // Onto the tab of another map: shown in that map only.
    window->findChild<QAction*>(QStringLiteral("newMapWindowAction"))->trigger();
    QCOMPARE(window->extraMaps_.size(), 1);
    const QString secondView = window->extraMaps_.front().viewId;
    QTRY_COMPARE(window->activeViewId(), secondView);
    QTabBar* tabs = window->mapArea_->findChild<QTabBar*>(QString(), Qt::FindDirectChildrenOnly);
    QVERIFY(tabs && tabs->count() == 2);
    QCOMPARE(window->mapTabAt(tabs->tabRect(0).center()), window->mainMapWindow_.data());
    QCOMPARE(window->mapTabAt(tabs->tabRect(1).center()), window->extraMaps_.front().window.data());
    QVERIFY(!State(*project, mainView, WorkspaceDocument::ComputationMaskLayerId)->visible);
    QVERIFY(DragAndDrop(tabs, tabs->tabRect(0).center(), mask.get()));
    QTRY_VERIFY(State(*project, mainView, WorkspaceDocument::ComputationMaskLayerId)->visible);
    QVERIFY(!State(*project, secondView, WorkspaceDocument::ComputationMaskLayerId)->visible);
    QTRY_COMPARE(window->activeViewId(), mainView);

    // Onto the empty map area: a new map window with the object.
    window->findChild<QAction*>(QStringLiteral("mapWindowsSideBySide"))->trigger();
    for (QMdiSubWindow* sub : window->mapArea_->subWindowList()) sub->setGeometry(0, 0, 200, 150);
    QWidget* area = window->mapArea_->viewport();
    const QPoint empty(area->width() - 10, area->height() - 10);
    QVERIFY(!window->mapArea_->subWindowList().isEmpty());
    const qsizetype views = project->views().size();
    QVERIFY(DragAndDrop(area, empty, grid.get()));
    QTRY_COMPARE(project->views().size(), views + 1);
    QTRY_COMPARE(window->extraMaps_.size(), 2);
    const QString third = window->extraMaps_.back().viewId;
    QTRY_VERIFY(State(*project, third, WorkspaceDocument::ComputationalGridLayerId) &&
                State(*project, third, WorkspaceDocument::ComputationalGridLayerId)->visible);
    QTRY_COMPARE(window->activeViewId(), third);

    // The comparison sources take result fields only.
    auto* sourceA = window->analysisPanel_->findChild<QComboBox*>(QStringLiteral("analysisSourceA"));
    QVERIFY(sourceA);
    std::unique_ptr<QMimeData> terrain(tree->mimeData({TreeItem(tree, QStringLiteral("bathymetry"))}));
    QVERIFY(terrain);
    QVERIFY(!DragAndDrop(sourceA, sourceA->rect().center(), terrain.get()));
}

void MapWindowsWorkflowTests::mapWindowsAreUndoneWithoutLosingEarlierEdits()
{
    MainWindow* created = nullptr;
    const auto project = makeProject(&created);
    std::unique_ptr<MainWindow> window(created);
    QVERIFY(project);
    const QString mainView = window->viewId();
    const auto colour = [&] {
        return State(*project, mainView, WorkspaceDocument::ShorelineLayerId)->style
            .value(WorkspaceLayerStyle::LineColor).toString();
    };
    // An edit first: a white shoreline.
    WorkspaceLayerState shore = *State(*project, mainView, WorkspaceDocument::ShorelineLayerId);
    shore.style.insert(WorkspaceLayerStyle::LineColor, QStringLiteral("#ffffff"));
    QVERIFY(project->setLayerState(mainView, shore));

    window->findChild<QAction*>(QStringLiteral("newMapWindowAction"))->trigger();
    QCOMPARE(window->extraMaps_.size(), 1);
    const QString second = window->extraMaps_.front().viewId;
    QVERIFY(project->canUndo());
    // Undo back past the new window (its camera moves are edits too): the window goes.
    for (int step = 0; step < 8 && project->view(second); ++step) QVERIFY(project->undo());
    QVERIFY(!project->view(second));
    QTRY_COMPARE(window->extraMaps_.size(), 0);
    QCOMPARE(window->mapArea_->subWindowList().size(), 1);
    QTRY_COMPARE(window->activeViewId(), mainView);
    // The edit made before the window is still there to undo.
    QCOMPARE(colour(), QStringLiteral("#ffffff"));
    QVERIFY(project->undo());
    QVERIFY(colour() != QStringLiteral("#ffffff"));
    // Redo all: the colour and the window come back.
    for (int step = 0; step < 16 && project->canRedo(); ++step) QVERIFY(project->redo());
    QCOMPARE(colour(), QStringLiteral("#ffffff"));
    QTRY_COMPARE(window->extraMaps_.size(), 1);
    QCOMPARE(window->extraMaps_.front().viewId, second);
    QTRY_VERIFY(window->extraMaps_.front().window && window->extraMaps_.front().window->isVisible());

    // Deleting a map window is undone the same way.
    window->deleteMapWindow(second);
    QCOMPARE(window->extraMaps_.size(), 0);
    QVERIFY(project->undo());
    QVERIFY(project->view(second));
    QTRY_COMPARE(window->extraMaps_.size(), 1);
    QCOMPARE(window->mapArea_->subWindowList().size(), 2);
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
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiMapWindows-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    MapWindowsWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "MapWindowsWorkflowTests.moc"
