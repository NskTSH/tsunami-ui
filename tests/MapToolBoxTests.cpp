#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "ui/BuildingMapTools.h"
#include "ui/CoastHistogramTool.h"
#include "ui/DomainMapTools.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"
#include "ui/Localization.h"
#include "ui/MapToolBox.h"
#include "ui/WorkspaceMapTools.h"

#include <QAction>
#include <QDir>
#include <QDockWidget>
#include <QGraphicsView>
#include <QLabel>
#include <QKeySequence>
#include <QLineF>
#include <QLocale>
#include <QMainWindow>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QPainter>
#include <QScrollBar>
#include <QSet>
#include <QToolBar>
#include <QToolButton>
#include <QtTest>

#include <algorithm>

namespace {

constexpr int Rows = 12;
constexpr int Columns = 16;
using Group = GridViewerWidget::MapToolGroup;

void LoadGrid(GridDataset& grid)
{
    GridDataset::ParsedGrid parsed;
    parsed.rows = Rows;
    parsed.cols = Columns;
    parsed.georeferenced = true;
    parsed.cellSize = 100;
    parsed.data.assign(Rows, std::vector<double>(Columns, 0.0));
    for (int c = 1; c < Columns - 1; ++c) parsed.data[2][c] = 15.0;
    for (int r = 5; r < Rows; ++r)
        for (int c = 0; c < Columns; ++c) parsed.data[r][c] = 20.0 + r;
    grid.applyParsedData(std::move(parsed));
}

QToolButton* Button(GridViewerWidget& viewer, const char* name)
{
    const auto* toolbox = viewer.findChild<MapToolBox*>();
    if (!toolbox) return nullptr;
    for (auto* button : toolbox->findChildren<QToolButton*>()) {
        const auto* action = button->defaultAction();
        if (action && action->objectName() == QLatin1String(name)) return button;
    }
    return nullptr;
}

int CheckedModes(const GridViewerWidget& viewer)
{
    const auto* toolbox = viewer.findChild<MapToolBox*>();
    if (!toolbox) return 0;
    int count = 0;
    for (auto* button : toolbox->findChildren<QToolButton*>())
        if (button->isVisible() && button->isChecked()) ++count;
    return count;
}

void Click(QGraphicsView& view, const QPointF& point)
{
    // Clicks are sufficiently far apart to be distinct even on a HiDPI run.
    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, view.mapFromScene(point));
}

QGraphicsItem* SceneItem(const GridScene& scene, const QString& role)
{
    for (QGraphicsItem* item : scene.items())
        if (item->data(0).toString() == role) return item;
    return nullptr;
}

QImage Render(GridScene& scene)
{
    QImage image(480, 360, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter painter(&image);
    scene.render(&painter);
    painter.end();
    return image;
}

QString Text(const char* context, const char* source)
{
    return QCoreApplication::translate(context, source);
}

void ModelContext(GridViewerWidget& viewer, GridDataset& grid)
{
    viewer.setGridDataset(&grid);
    viewer.domainMapTools()->setContext(&grid,
        {{QStringLiteral("root"), {}, QRect(0, 0, Columns, Rows), QRectF(0, 0, Columns, Rows),
          1.0, Rows, Columns}}, true);
    viewer.buildingMapTools()->setContext(&grid, QStringLiteral("LOCAL_METRES"), QStringLiteral("test"), true);
}

} // namespace

class MapToolBoxTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void everyViewingToolWorksInTheSecondMap();
    void modelToolsFollowStepAndCancelToPan();
    void gesturesFinishUndoAndCancelPolygons();
    void concavePolygonAndLegacyRectangleSelectCoastalCentres();
    void sourcesFollowTheLayerOrder();
    void captures();
};

void MapToolBoxTests::initTestCase()
{
    qApp->setFont(QFont(QStringLiteral("Segoe UI"), 9));
    InstallTranslators(*qApp, {});
    const bool russian = qgetenv("TSUNAMI_UI_LANGUAGE") == "ru";
    QLocale::setDefault(QLocale(russian ? QStringLiteral("ru_RU") : QStringLiteral("en_US")));
    if (russian) {
        QVERIFY(Text("GridViewerWidget", "Pan") != QStringLiteral("Pan"));
    }
}

void MapToolBoxTests::everyViewingToolWorksInTheSecondMap()
{
    GridDataset grid;
    LoadGrid(grid);
    Project project;
    const QString firstId = project.views().constFirst().id;
    const QString secondId = project.addView({}, QStringLiteral("Second"));
    QVERIFY(!secondId.isEmpty() && firstId != secondId);
    QMdiArea windows;
    auto* primary = new GridViewerWidget;
    auto* secondary = new GridViewerWidget;
    ModelContext(*primary, grid);
    ModelContext(*secondary, grid);
    secondary->setStepToolsAvailable(false);
    primary->bindWorkspace(&project, firstId);
    secondary->bindWorkspace(&project, secondId);
    primary->setToolGroup(Group::Domain);
    secondary->setToolGroup(Group::Domain);
    windows.addSubWindow(primary);
    auto* secondWindow = windows.addSubWindow(secondary);
    windows.resize(1280, 640);
    windows.show();
    windows.tileSubWindows();
    windows.setActiveSubWindow(secondWindow);
    auto* view = secondary->findChild<QGraphicsView*>();
    QVERIFY(view);
    view->setFocus();
    QCoreApplication::processEvents();

    QSet<QKeySequence> shortcuts;
    const auto names = {"mapPanAction", "mapZoomInAction", "mapZoomOutAction", "mapZoomRectangleAction",
                        "mapFitAction", "drawMapProfileAction", "placeMapGaugeAction", "addMapAnnotationAction",
                        "regionHistogramAction", "mapMeasureDistanceAction"};
    for (const char* name : names) {
        auto* button = Button(*secondary, name);
        QVERIFY2(button && button->isVisibleTo(secondary) && button->isEnabled(), name);
        auto* action = button->defaultAction();
        QVERIFY2(!action->shortcut().isEmpty() && !shortcuts.contains(action->shortcut()), name);
        QVERIFY(action->toolTip().contains(action->shortcut().toString(QKeySequence::NativeText)));
        const QImage icon = action->icon().pixmap(QSize(21, 21), view->devicePixelRatioF()).toImage();
        QVERIFY2(!icon.isNull(), name);
        QVERIFY2(std::any_of(icon.constBits(), icon.constBits() + icon.sizeInBytes(),
                             [](uchar byte) { return byte != 0; }), name);
        shortcuts.insert(action->shortcut());
    }
    QVERIFY(!Button(*secondary, "domainMapDraw")->isVisible());
    QVERIFY(!Button(*secondary, "buildingMapDraw")->isVisible());
    QTest::keyClick(view->viewport(), Qt::Key_D, Qt::AltModifier | Qt::ShiftModifier);
    QVERIFY(Button(*secondary, "mapPanAction")->isChecked());
    QVERIFY(secondary->domainMapTools()->mode() == DomainMapTools::Mode::Navigate);

    Button(*secondary, "mapFitAction")->click();
    const double fitted = secondary->viewZoom();
    Button(*secondary, "mapZoomInAction")->click();
    QVERIFY(secondary->viewZoom() > fitted);
    Button(*secondary, "mapZoomOutAction")->click();
    QVERIFY(qFuzzyCompare(secondary->viewZoom(), fitted));
    Button(*secondary, "mapZoomRectangleAction")->click();
    QVERIFY(Button(*secondary, "mapZoomRectangleAction")->isChecked());
    const QPoint start = view->mapFromScene({2, 4});
    const QPoint end = view->mapFromScene({8, 8});
    QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(view->viewport(), end);
    QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, end);
    QVERIFY(secondary->viewZoom() > fitted);
    QVERIFY(Button(*secondary, "mapPanAction")->isChecked());
    QVERIFY(Button(*primary, "mapPanAction")->isChecked());

    for (const char* name : {"drawMapProfileAction", "placeMapGaugeAction", "addMapAnnotationAction",
                             "regionHistogramAction", "mapMeasureDistanceAction"}) {
        QTest::mouseClick(Button(*secondary, name), Qt::LeftButton);
        QVERIFY2(Button(*secondary, name)->isChecked(), name);
        QCOMPARE(CheckedModes(*secondary), 1);
        QVERIFY(Button(*primary, "mapPanAction")->isChecked());
    }
    QTest::keyClick(view->viewport(), Qt::Key_Escape);
    QVERIFY(Button(*secondary, "mapPanAction")->isChecked());
    QCOMPARE(CheckedModes(*secondary), 1);
    view->setFocus();
    QTest::keyClick(view, Qt::Key_C, Qt::AltModifier | Qt::ShiftModifier);
    QTRY_VERIFY(Button(*secondary, "regionHistogramAction")->isChecked());
    QVERIFY(Button(*primary, "mapPanAction")->isChecked());

    Button(*secondary, "mapFitAction")->click();
    Button(*secondary, "drawMapProfileAction")->click();
    Click(*view, {2, 5});
    Click(*view, {7, 5});
    QTest::keyClick(view->viewport(), Qt::Key_Return);
    QCOMPARE(project.view(secondId)->profilePolyline.size(), 2);
    QVERIFY(project.view(firstId)->profilePolyline.isEmpty());
    Button(*secondary, "placeMapGaugeAction")->click();
    Click(*view, {7.5, 6.5});
    QCOMPARE(project.document().gauges().size(), 1);
    QCOMPARE(project.document().gauges().front().id, QStringLiteral("gauge-1"));
    Button(*secondary, "addMapAnnotationAction")->click();
    Click(*view, {9.5, 6.5});
    QCOMPARE(project.document().annotations().size(), 1);
    QCOMPARE(primary->mapTools()->annotations(), project.document().annotations());

    Button(*secondary, "mapMeasureDistanceAction")->click();
    const auto picked = [view](QPointF p) { return view->mapToScene(view->mapFromScene(p)); };
    const double measuredKm = (QLineF(picked({2, 5}), picked({7, 5})).length() +
                               QLineF(picked({7, 5}), picked({7, 10})).length()) * 0.1;
    Click(*view, {2, 5});
    Click(*view, {7, 5});
    Click(*view, {7, 10});
    QTest::keyClick(view->viewport(), Qt::Key_Return);
    QVERIFY(Button(*secondary, "mapPanAction")->isChecked());
    const auto* hint = secondary->findChild<QLabel*>(QStringLiteral("mapToolHintText"));
    QVERIFY(hint);
    QCOMPARE(hint->text(), Text("GridViewerWidget", "Distance: %L1 km").arg(measuredKm, 0, 'f', 3));
    QVERIFY(!secondary->coastTool()->hasRegion());
}

void MapToolBoxTests::modelToolsFollowStepAndCancelToPan()
{
    GridDataset grid;
    LoadGrid(grid);
    GridViewerWidget viewer;
    ModelContext(viewer, grid);
    viewer.resize(900, 600);
    viewer.show();
    QCoreApplication::processEvents();
    auto* view = viewer.findChild<QGraphicsView*>();
    auto* profile = Button(viewer, "drawMapProfileAction");
    auto* domainDraw = Button(viewer, "domainMapDraw");
    auto* buildingDraw = Button(viewer, "buildingMapDraw");
    QVERIFY(profile && domainDraw && buildingDraw);
    QVERIFY(profile->isVisible());
    QVERIFY(!domainDraw->isVisible() && !buildingDraw->isVisible());

    viewer.setToolGroup(Group::Domain);
    QVERIFY(domainDraw->isVisible() && !buildingDraw->isVisible());
    QVERIFY(profile->isVisible());
    domainDraw->click();
    QVERIFY(domainDraw->isChecked());
    QCOMPARE(CheckedModes(viewer), 1);
    profile->click();
    QVERIFY(profile->isChecked() && !domainDraw->isChecked());
    QCOMPARE(CheckedModes(viewer), 1);

    viewer.setToolGroup(Group::Buildings);
    QVERIFY(buildingDraw->isVisible() && !domainDraw->isVisible());
    QVERIFY(profile->isChecked());
    buildingDraw->click();
    QVERIFY(buildingDraw->isChecked() && !profile->isChecked());
    QCOMPARE(CheckedModes(viewer), 1);
    QTest::keyClick(view->viewport(), Qt::Key_Escape);
    QVERIFY(Button(viewer, "mapPanAction")->isChecked());
    QCOMPARE(CheckedModes(viewer), 1);
    buildingDraw->click();
    QString error;
    QVERIFY2(viewer.buildingMapTools()->addPolygonPoint({3.5, 5.5}, &error), qPrintable(error));
    const auto pending = viewer.buildingMapTools()->pendingFootprint();
    QCOMPARE(pending.size(), 1);
    viewer.setToolGroup(Group::Analysis);
    QVERIFY(!buildingDraw->isVisible());
    QVERIFY(Button(viewer, "mapPanAction")->isChecked());
    QTest::keyClick(view->viewport(), Qt::Key_Backspace);
    QCOMPARE(viewer.buildingMapTools()->pendingFootprint(), pending);
    viewer.setToolGroup(Group::Buildings);
    QVERIFY(buildingDraw->isChecked());
    QTest::keyClick(view->viewport(), Qt::Key_Escape);
    QVERIFY(viewer.buildingMapTools()->pendingFootprint().isEmpty());
    viewer.setStepToolsAvailable(false);
    QVERIFY(profile->isVisible() && !domainDraw->isVisible() && !buildingDraw->isVisible());
    viewer.setStepToolsAvailable(true);
    viewer.resize(760, 260);
    auto* toolbox = viewer.findChild<MapToolBox*>();
    auto* moveBuilding = Button(viewer, "buildingMapMoveBuilding");
    QVERIFY(toolbox && moveBuilding);
    QTRY_VERIFY2(toolbox->verticalScrollBar()->maximum() > 0,
                 qPrintable(QStringLiteral("viewer %1, toolbox viewport %2, content %3, minimum %4")
                     .arg(viewer.height()).arg(toolbox->viewport()->height())
                     .arg(toolbox->widget()->height()).arg(toolbox->widget()->minimumHeight())));
    toolbox->ensureWidgetVisible(moveBuilding);
    const QRect bounds(moveBuilding->mapTo(toolbox->viewport(), QPoint()), moveBuilding->size());
    QVERIFY(toolbox->viewport()->rect().contains(bounds));
}

void MapToolBoxTests::gesturesFinishUndoAndCancelPolygons()
{
    GridDataset grid;
    LoadGrid(grid);
    GridViewerWidget viewer;
    viewer.resize(960, 620);
    viewer.setGridDataset(&grid);
    viewer.show();
    auto* view = viewer.findChild<QGraphicsView*>();
    Button(viewer, "mapFitAction")->click();
    auto* coastButton = Button(viewer, "regionHistogramAction");
    QSignalSpy finished(&viewer, &GridViewerWidget::coastAnalysisRequested);
    coastButton->click();
    Click(*view, {2, 4});
    Click(*view, {8, 4});
    Click(*view, {8, 8});
    QTest::keyClick(view->viewport(), Qt::Key_Backspace);
    QTest::keyClick(view->viewport(), Qt::Key_Return);
    QCOMPARE(finished.count(), 0);
    QVERIFY(!viewer.coastTool()->hasRegion() && coastButton->isChecked());
    QTest::keyClick(view->viewport(), Qt::Key_Escape);
    QVERIFY(Button(viewer, "mapPanAction")->isChecked());
    QVERIFY(!viewer.coastTool()->hasRegion());

    coastButton->click();
    Click(*view, {2, 4});
    Click(*view, {8, 4});
    Click(*view, {8, 8});
    QTest::mouseDClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene({2, 8}));
    QCOMPARE(finished.count(), 1);
    QCOMPARE(viewer.coastTool()->polygon().size(), 4);
    QVERIFY(Button(viewer, "mapPanAction")->isChecked());

    coastButton->click();
    const QPoint a = view->mapFromScene({6, 8});
    const QPoint b = view->mapFromScene({1, 1});
    QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::ShiftModifier, a);
    QTest::mouseMove(view->viewport(), b);
    QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::ShiftModifier, b);
    QCOMPARE(finished.count(), 2);
    const auto rectangle = viewer.coastTool()->polygon();
    QCOMPARE(rectangle.size(), 4);
    QCOMPARE(rectangle.front(), view->mapToScene(b));
    QCOMPARE(rectangle.at(2), view->mapToScene(a));
    QVERIFY(Button(viewer, "mapPanAction")->isChecked());

    coastButton->click();
    Click(*view, {2, 4});
    Click(*view, {8, 4});
    Click(*view, {8, 8});
    QTest::keyClick(view->viewport(), Qt::Key_Return);
    QCOMPARE(finished.count(), 3);
    QCOMPARE(viewer.coastTool()->polygon().size(), 3);
    const auto accepted = viewer.coastTool()->polygon();
    coastButton->click();
    Click(*view, {5, 6});
    QTest::keyClick(view->viewport(), Qt::Key_Escape);
    QCOMPARE(finished.count(), 3);
    QCOMPARE(viewer.coastTool()->polygon(), accepted);
}

void MapToolBoxTests::concavePolygonAndLegacyRectangleSelectCoastalCentres()
{
    GridDataset grid;
    LoadGrid(grid);
    CoastHistogramTool coast;
    coast.setGridDataset(&grid);
    std::vector<double> heights(Rows * Columns);
    for (int c = 1; c < Columns - 1; ++c) heights[2 * Columns + c] = c * 0.25;
    coast.setEtaMaxData(heights, Rows, Columns);
    // The top strip joins two arms; the missing middle intersects the coast.
    const QPolygonF polygon{{1,0}, {15,0}, {15,4}, {10,4}, {10,2}, {6,2}, {6,4}, {1,4}};
    coast.setPolygon(polygon);
    QCOMPARE(coast.polygon(), polygon);
    QSet<int> columns;
    for (const auto& node : coast.displayedSamples()) {
        QCOMPARE(node.row, 2);
        QCOMPARE(node.value, node.column * 0.25);
        columns.insert(node.column);
    }
    QCOMPARE(columns, QSet<int>({1, 2, 3, 4, 5, 10, 11, 12, 13, 14}));
    const auto* label = coast.findChild<QLabel*>(QStringLiteral("coastInfoLabel"));
    QVERIFY(label && label->text().contains(QLocale().toString(0.8, 'f', 2)));
    QVERIFY(label->text().contains(Text("CoastHistogramTool", "Coastal polygon (%1 nodes, %2)")
                                      .arg(10).arg(Text("CoastHistogramTool", "%L1 km of coast").arg(0.8, 0, 'f', 2))));
    QVERIFY(CoastHistogramTool::containsCell(QPolygonF{{1.5, 2.5}, {5.5, 2.5}, {5.5, 4}}, 2, 1));
    QVERIFY(!CoastHistogramTool::containsCell(polygon, 2, 7));

    coast.setRegion(2, 2, 1, 14);
    QCOMPARE(coast.polygon(), QPolygonF({{1,2}, {15,2}, {15,3}, {1,3}}));
    QCOMPARE(coast.displayedSamples().size(), 14);
    QCOMPARE(coast.displayedSamples().constFirst().row, 2);
    coast.clearRegion();
    QVERIFY(coast.displayedSamples().isEmpty());
    QVERIFY(!coast.hasRegion());
}

void MapToolBoxTests::sourcesFollowTheLayerOrder()
{
    GridDataset grid;
    LoadGrid(grid);
    ParameterSet parameters;
    // Centre the ellipse in opaque water. Land is intentionally transparent
    // in the bathymetry layer so it cannot prove occlusion.
    parameters.setSources({{QStringLiteral("ellipse"), 0, 800, 350, 170, 120, 0}});
    GridViewerWidget viewer;
    viewer.setGridDataset(&grid);
    viewer.setParameterSet(&parameters);
    auto* scene = viewer.scene();
    scene->setBathymetryPresentation(true, 1.0, 10.0);
    QVERIFY(!viewer.mapTools()->sourcePolygons().isEmpty());
    GridViewerWidget::MapOverlayPresentation presentation;
    presentation.sources = false;
    QVERIFY(viewer.presentMapOverlays(presentation));
    const QImage hidden = Render(*scene);

    presentation.sources = true;
    presentation.order.insert(MapOverlayRole::Sources, 2.0);
    QVERIFY(viewer.presentMapOverlays(presentation));
    auto* sources = SceneItem(*scene, MapOverlayRole::Sources);
    auto* tools = SceneItem(*scene, QStringLiteral("workspace-map-overlay"));
    QVERIFY(sources && tools && sources != tools);
    QCOMPARE(sources->zValue(), 2.0);
    QCOMPARE(Render(*scene), hidden);
    presentation.order.insert(MapOverlayRole::Sources, 30.0);
    QVERIFY(viewer.presentMapOverlays(presentation));
    QCOMPARE(sources->zValue(), 30.0);
    QVERIFY(tools->zValue() > sources->zValue());
    QVERIFY(Render(*scene) != hidden);
    scene->clear();
    viewer.mapTools()->refreshOverlay();
    sources = SceneItem(*scene, MapOverlayRole::Sources);
    QVERIFY(sources && sources->isVisible());
    QCOMPARE(sources->zValue(), 30.0);
}

void MapToolBoxTests::captures()
{
    GridDataset grid;
    LoadGrid(grid);
    QMainWindow window;
    auto* viewer = new GridViewerWidget;
    window.setCentralWidget(viewer);
    ModelContext(*viewer, grid);
    viewer->layerPropertiesWidget()->hide();   // Normally hosted in MainWindow's Properties dock.
    viewer->scene()->setBathymetryPalette(QStringLiteral("ocean_blue"));
    auto* dock = new QDockWidget(Text("MainWindow", "Coast Histogram"), &window);
    dock->setWidget(viewer->coastTool());
    window.addDockWidget(Qt::BottomDockWidgetArea, dock);
    dock->hide();
    connect(viewer, &GridViewerWidget::coastAnalysisRequested, dock, &QDockWidget::show);
    connect(dock, &QDockWidget::visibilityChanged, viewer->coastTool(), &CoastHistogramTool::setDockVisible);
    window.resize(980, 760);
    window.show();
    QCoreApplication::processEvents();
    viewer->setToolGroup(Group::Buildings);
    auto* view = viewer->findChild<QGraphicsView*>();
    Button(*viewer, "mapFitAction")->click();

    const QString output = qEnvironmentVariable("NSKTSH_MAP_TOOLBOX_SHOTS");
    const QString tag = qEnvironmentVariable("TSUNAMI_UI_LANGUAGE", "en") +
                        QLatin1Char('-') + qEnvironmentVariable("QT_SCALE_FACTOR", "1");
    const QDir folder(output);
    const auto capture = [&](const QString& name) {
        return output.isEmpty() || window.grab().save(folder.filePath(tag + QLatin1Char('-') + name + ".png"));
    };
    auto* toolbox = viewer->findChild<MapToolBox*>();
    QVERIFY(toolbox && toolbox->geometry().right() < view->geometry().left());
    QCoreApplication::processEvents();
    for (auto* button : toolbox->findChildren<QToolButton*>()) {
        if (!button->isVisible() || !button->defaultAction()) continue;
        const QRect bounds(button->mapTo(toolbox->viewport(), QPoint()), button->size());
        QVERIFY2(toolbox->viewport()->rect().contains(bounds), qPrintable(button->defaultAction()->objectName()));
    }
    QVERIFY(capture(QStringLiteral("model")));

    viewer->setToolGroup(Group::Analysis);
    std::vector<double> values(Rows * Columns);
    for (int c = 1; c < Columns - 1; ++c) values[2 * Columns + c] = c * 0.25;
    viewer->coastTool()->setEtaMaxData(values, Rows, Columns);
    Button(*viewer, "regionHistogramAction")->click();
    Click(*view, {1, 1});
    Click(*view, {15, 1});
    Click(*view, {15, 4});
    Click(*view, {11, 4});
    Click(*view, {11, 3.2});
    Click(*view, {5, 3.2});
    Click(*view, {5, 4});
    Click(*view, {1, 4});
    QCoreApplication::processEvents();
    const auto* hint = viewer->findChild<QLabel*>(QStringLiteral("mapToolHintText"));
    QVERIFY(hint && hint->isVisible());
    QVERIFY(hint->heightForWidth(hint->width()) <= hint->height());
    QVERIFY(capture(QStringLiteral("polygon")));
    QTest::keyClick(view->viewport(), Qt::Key_Return);
    QTRY_VERIFY(dock->isVisible());
    QCOMPARE(viewer->coastTool()->displayedSamples().size(), 14);
    QVERIFY(capture(QStringLiteral("coast")));
    QCoreApplication::processEvents();
    const QImage withOutline = Render(*viewer->scene());
    dock->hide();
    QCoreApplication::processEvents();
    const QImage withoutOutline = Render(*viewer->scene());
    QVERIFY(withOutline != withoutOutline);
    dock->show();
    QCoreApplication::processEvents();
    QCOMPARE(Render(*viewer->scene()), withOutline);
}

QTEST_MAIN(MapToolBoxTests)
#include "MapToolBoxTests.moc"
