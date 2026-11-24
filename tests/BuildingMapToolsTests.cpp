#include "ui/BuildingMapTools.h"
#include "model/GridDataset.h"
#include "model/ModelDraft.h"
#include "solver/PreparedBuildingGeometry.h"

#include <QAction>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsRectItem>
#include <QGraphicsView>
#include <QPainter>
#include <QSignalSpy>
#include <QtTest>
#include <array>
#include <limits>

namespace {
void SetGrid(GridDataset& grid, bool registered = true)
{
    GridDataset::ParsedGrid parsed;
    parsed.rows = 8; parsed.cols = 8; parsed.data.assign(8, std::vector<double>(8, 10));
    parsed.georeferenced = registered; parsed.cellSize = 10; parsed.xllCorner = 100; parsed.yllCorner = 200;
    grid.applyParsedData(std::move(parsed));
}
BuildingModel Building()
{
    BuildingModel building; building.id = "coastal-building"; building.name = "Original";
    building.horizontalCrs = "LOCAL_METRES"; building.verticalDatum = "MSL";
    building.footprint = {{120, 220}, {140, 220}, {140, 240}, {120, 240}};
    return building;
}
void Show(QGraphicsView& view)
{ view.resize(400, 350); view.scale(30, 30); view.show(); QCoreApplication::processEvents(); }
void Click(QGraphicsView& view, const QPointF& scene)
{ QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, view.mapFromScene(scene)); }
int Overlays(const QGraphicsScene& scene)
{
    int count = 0;
    for (const auto* item : scene.items()) if (item->data(0).toString() == "building-map-overlay") ++count;
    return count;
}
}

class BuildingMapToolsTests : public QObject
{
    Q_OBJECT
private slots:
    void continuousWorldCoordinatesAndAdmission();
    void activationRechecksContextAndRetainsNewPendingGeometry();
    void invalidDraftRemainsUntilCorrectionOrCancel();
    void mouseDrawingFinishesWithEnterAndDoubleClick();
    void dragPublishesOnceAndKeepsOptimisticOriginal();
    void wholeBuildingDragAndInvalidRelease();
    void navigationDoesNotDeleteAndExplicitEditingDoes();
    void sameContextAndExternalChangesPreservePending();
    void suspendedContextRetainsWorldDraftAndGhost();
    void mappedPreviewUsesSingleSurvivingOverlay();
};

void BuildingMapToolsTests::continuousWorldCoordinatesAndAdmission()
{
    GridDataset grid; SetGrid(grid);
    QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    QString error; QPointF world, restored;
    QVERIFY(tools.editingAvailable(&error));
    QVERIFY(tools.sceneToWorld({1.25, 2.75}, &world, &error)); QCOMPARE(world, QPointF(112.5, 252.5));
    QVERIFY(tools.worldToScene(world, &restored)); QCOMPARE(restored, QPointF(1.25, 2.75));
    QVERIFY(tools.sceneToWorld({2, 3}, &world)); QCOMPARE(world, QPointF(120, 250));
    QVERIFY(tools.sceneToWorld({8, 8}, &world)); QCOMPARE(world, QPointF(180, 200));
    const auto retained = world;
    QVERIFY(!tools.sceneToWorld({8.01, 2}, &world)); QCOMPARE(world, retained);
    QVERIFY(!tools.sceneToWorld({std::numeric_limits<double>::quiet_NaN(), 1}, &world));
    tools.setContext(&grid, "EPSG:4326", "MSL", true); QVERIFY(!tools.setMode(BuildingMapTools::Mode::Draw, &error));
    tools.setContext(&grid, "EPSG:32637", "MSL", true); QVERIFY(tools.editingAvailable());
    tools.setContext(&grid, "LOCAL_METRES", {}, true); QVERIFY(!tools.editingAvailable());
    SetGrid(grid, false); tools.setContext(&grid, "LOCAL_METRES", "MSL", true); QVERIFY(!tools.editingAvailable());
    SetGrid(grid);
    auto parsed = grid.takeParsedData(); parsed.hasNoData = true; parsed.nodataValue = -9999; parsed.data[2][1] = -9999;
    grid.applyParsedData(std::move(parsed)); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    QVERIFY(!tools.sceneToWorld({1.25, 2.75}, &world, &error)); QVERIFY(error.contains("NODATA"));
}

void BuildingMapToolsTests::activationRechecksContextAndRetainsNewPendingGeometry()
{
    GridDataset grid; SetGrid(grid);
    QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    QString error;
    const auto invalidate = connect(&tools, &BuildingMapTools::interactionStarted, this, [&](bool*) {
        tools.setContext(nullptr, {}, {}, false, true);
    });
    QVERIFY(!tools.setMode(BuildingMapTools::Mode::Draw, &error));
    QCOMPARE(tools.mode(), BuildingMapTools::Mode::Navigate);
    QVERIFY(!tools.hasPendingInteraction());
    disconnect(invalidate);
    tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    QVERIFY(tools.setMode(BuildingMapTools::Mode::Draw, &error));
    const auto pending = connect(&tools, &BuildingMapTools::interactionStarted, this, [&](bool*) {
        QVERIFY(tools.addPolygonPoint({2, 3}));
    });
    QVERIFY(!tools.setMode(BuildingMapTools::Mode::Select, &error));
    QCOMPARE(tools.mode(), BuildingMapTools::Mode::Draw);
    QVERIFY(tools.hasPendingInteraction());
    QCOMPARE(tools.pendingFootprint().size(), 1);
    disconnect(pending);
    tools.cancelInteraction();
}

void BuildingMapToolsTests::invalidDraftRemainsUntilCorrectionOrCancel()
{
    GridDataset grid; SetGrid(grid); QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene); Show(view);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    int requests = 0;
    connect(&tools, &BuildingMapTools::footprintCreated, this, [&](const auto&, const QString& crs, const QString& datum, double base) {
        ++requests; QCOMPARE(crs, QStringLiteral("LOCAL_METRES")); QCOMPARE(datum, QStringLiteral("MSL")); QCOMPARE(base, -10.0);
    });
    QVERIFY(tools.setMode(BuildingMapTools::Mode::Draw));
    for (const QPointF& point : QVector<QPointF>{{1, 1}, {3, 3}, {1, 3}, {3, 1}}) QVERIFY(tools.addPolygonPoint(point));
    QString error;
    QVERIFY(!tools.finishPolygon(&error)); QVERIFY(!error.isEmpty()); QCOMPARE(requests, 0);
    QCOMPARE(tools.pendingFootprint().size(), 4); QVERIFY(tools.hasPendingInteraction());
    QVERIFY(!tools.setMode(BuildingMapTools::Mode::Select));
    QTest::keyClick(&view, Qt::Key_Backspace); QCOMPARE(tools.pendingFootprint().size(), 3);
    QVERIFY(tools.finishPolygon(&error)); QCOMPARE(requests, 1);
    QVERIFY(tools.hasPendingInteraction()); // Rejected/unacknowledged controller keeps the authored polygon.
    QTest::keyClick(&view, Qt::Key_Escape); QVERIFY(!tools.hasPendingInteraction());
}

void BuildingMapToolsTests::mouseDrawingFinishesWithEnterAndDoubleClick()
{
    GridDataset grid; SetGrid(grid); QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene); Show(view);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    QVector<QPointF> accepted; int requests = 0;
    connect(&tools, &BuildingMapTools::footprintCreated, this, [&](const auto& polygon, const auto&, const auto&, double) {
        accepted = polygon; ++requests; tools.cancelInteraction();
    });
    const QVector<QPointF> corners{{2, 2}, {4, 2}, {4, 4}, {2, 4}};
    QVERIFY(tools.setMode(BuildingMapTools::Mode::Draw));
    for (const auto& point : corners) Click(view, point);
    QCOMPARE(requests, 0); QTest::keyClick(&view, Qt::Key_Return);
    QCOMPARE(requests, 1); QCOMPARE(accepted.size(), 4); QCOMPARE(accepted.front(), QPointF(120, 260));
    QVERIFY(!tools.hasPendingInteraction());
    QVERIFY(tools.setMode(BuildingMapTools::Mode::Draw));
    for (qsizetype i = 0; i < 3; ++i) Click(view, corners.at(i));
    // The ordinary first press of a real double click has already added this vertex.
    Click(view, corners.back());
    QTest::mouseDClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, view.mapFromScene(corners.back()));
    QCOMPARE(requests, 2); QCOMPARE(accepted.size(), 4); QVERIFY(!tools.hasPendingInteraction());
    QVERIFY(tools.setMode(BuildingMapTools::Mode::Draw)); Click(view, {1, 1});
    QTest::mouseClick(view.viewport(), Qt::RightButton, Qt::NoModifier, view.mapFromScene(QPointF(1, 1)));
    QCOMPARE(requests, 2); QVERIFY(!tools.hasPendingInteraction());
}

void BuildingMapToolsTests::dragPublishesOnceAndKeepsOptimisticOriginal()
{
    GridDataset grid; SetGrid(grid); QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene); Show(view);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    const auto original = Building(); tools.setBuildings({original}); tools.setSelectedId(original.id);
    int requests = 0; BuildingModel expected, proposed;
    connect(&tools, &BuildingMapTools::buildingGeometryChanged, this, [&](const QString& id, const auto& before, const auto& after) {
        QCOMPARE(id, original.id); expected = before; proposed = after; ++requests;
    });
    QVERIFY(tools.setMode(BuildingMapTools::Mode::MoveVertex));
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, view.mapFromScene(QPointF(2, 6)));
    QTest::mouseMove(view.viewport(), view.mapFromScene(QPointF(1.5, 6.5)));
    QCOMPARE(requests, 0); QVERIFY(tools.hasPendingInteraction());
    auto external = original; external.name = "Changed in other window"; tools.setBuildings({external});
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, view.mapFromScene(QPointF(1.5, 6.5)));
    QCOMPARE(requests, 1); QCOMPARE(expected.toJson(), original.toJson());
    QCOMPARE(proposed.footprint.front(), QPointF(115, 215)); QVERIFY(tools.hasPendingInteraction());
    tools.cancelInteraction(); QVERIFY(!tools.hasPendingInteraction());
}

void BuildingMapToolsTests::wholeBuildingDragAndInvalidRelease()
{
    GridDataset grid; SetGrid(grid); QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    const auto original = Building(); tools.setBuildings({original}); tools.setSelectedId(original.id);
    int requests = 0; BuildingModel proposed;
    connect(&tools, &BuildingMapTools::buildingGeometryChanged, this, [&](const auto&, const auto&, const auto& after) { ++requests; proposed = after; });
    QVERIFY(tools.setMode(BuildingMapTools::Mode::MoveBuilding));
    QVERIFY(tools.beginDrag({3, 5})); QVERIFY(tools.updateDrag({3.5, 5.25})); QCOMPARE(requests, 0);
    QVERIFY(tools.finishDrag()); QCOMPARE(requests, 1);
    for (qsizetype i = 0; i < original.footprint.size(); ++i) QCOMPARE(proposed.footprint.at(i), original.footprint.at(i) + QPointF(5, -2.5));
    tools.cancelInteraction(); QVERIFY(tools.setMode(BuildingMapTools::Mode::MoveVertex));
    QVERIFY(tools.beginDrag({2, 6})); QVERIFY(!tools.updateDrag({-1, 6}));
    QVERIFY(!tools.finishDrag()); QCOMPARE(requests, 1); QVERIFY(tools.hasPendingInteraction());
    QVERIFY(tools.proposedBuilding().has_value()); QCOMPARE(tools.proposedBuilding()->footprint.front(), QPointF(90, 220));
    tools.cancelInteraction(); QVERIFY(!tools.hasPendingInteraction());
}

void BuildingMapToolsTests::navigationDoesNotDeleteAndExplicitEditingDoes()
{
    GridDataset grid; SetGrid(grid); QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene); Show(view);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    const auto building = Building(); tools.setBuildings({building}); tools.setSelectedId(building.id);
    int requests = 0, selections = 0;
    connect(&tools, &BuildingMapTools::removeRequested, this, [&](const QString& id, const auto& expected) {
        QCOMPARE(id, building.id); QCOMPARE(expected.toJson(), building.toJson()); ++requests;
    });
    connect(&tools, &BuildingMapTools::buildingSelected, this, [&](const QString&) { ++selections; });
    Click(view, {3, 5}); QTest::keyClick(&view, Qt::Key_Delete); QCOMPARE(requests, 0); QCOMPARE(selections, 0);
    QVERIFY(tools.setMode(BuildingMapTools::Mode::Select)); Click(view, {3, 5}); QCOMPARE(selections, 1);
    QTest::keyClick(&view, Qt::Key_Delete); QCOMPARE(requests, 1); QVERIFY(!tools.hasPendingInteraction());
    auto mismatch = building; mismatch.horizontalCrs = "EPSG:4326"; tools.setBuildings({mismatch});
    QVERIFY(!tools.removeSelected()); QCOMPARE(requests, 1);
}

void BuildingMapToolsTests::sameContextAndExternalChangesPreservePending()
{
    GridDataset grid; SetGrid(grid); QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    QVERIFY(tools.setMode(BuildingMapTools::Mode::Draw)); QVERIFY(tools.addPolygonPoint({2.25, 3.75}));
    const auto vertices = tools.pendingFootprint(); tools.setBuildings({Building()});
    tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    QCOMPARE(tools.pendingFootprint(), vertices); QVERIFY(tools.hasPendingInteraction());
    tools.setContext(nullptr, {}, {}, false); QVERIFY(!tools.hasPendingInteraction()); QVERIFY(!tools.editingAvailable());
}

void BuildingMapToolsTests::suspendedContextRetainsWorldDraftAndGhost()
{
    GridDataset grid; SetGrid(grid); QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    QVERIFY(tools.setMode(BuildingMapTools::Mode::Draw));
    QVERIFY(tools.addPolygonPoint({2, 2})); QVERIFY(tools.addPolygonPoint({4, 2}));
    const auto authored = tools.pendingFootprint();
    tools.setContext(nullptr, {}, {}, false, true);
    QVERIFY(tools.hasPendingInteraction()); QCOMPARE(tools.pendingFootprint(), authored);
    QVERIFY(!tools.editingAvailable()); QVERIFY(!tools.finishPolygon());
    QTest::keyClick(&view, Qt::Key_Backspace); QCOMPARE(tools.pendingFootprint(), authored);
    QCOMPARE(tools.mode(), BuildingMapTools::Mode::Draw);
    // The old grid's signal is disconnected while suspended.
    SetGrid(grid); QCOMPARE(tools.pendingFootprint(), authored);
    tools.setContext(&grid, "LOCAL_METRES", "MSL", true, true);
    QVERIFY(tools.editingAvailable()); QVERIFY(tools.addPolygonPoint({4, 4}));
    int creations = 0, changes = 0;
    connect(&tools, &BuildingMapTools::footprintCreated, this, [&](const auto&, const auto&, const auto&, double) { ++creations; });
    QVERIFY(tools.finishPolygon()); QCOMPARE(creations, 1); QVERIFY(tools.hasPendingInteraction()); tools.cancelInteraction();
    const auto original = Building(); tools.setBuildings({original}); tools.setSelectedId(original.id);
    QVERIFY(tools.setMode(BuildingMapTools::Mode::MoveVertex)); QVERIFY(tools.beginDrag({2, 6})); QVERIFY(tools.updateDrag({1.5, 6}));
    const auto proposed = tools.proposedBuilding(); QVERIFY(proposed.has_value());
    tools.setContext(&grid, "LOCAL_CARTESIAN_METRES", "MSL", true, true);
    QVERIFY(!tools.editingAvailable()); QVERIFY(!tools.finishDrag());
    QCOMPARE(tools.proposedBuilding()->toJson(), proposed->toJson());
    connect(&tools, &BuildingMapTools::buildingGeometryChanged, this, [&](const auto&, const auto& expected, const auto&) {
        QCOMPARE(expected.toJson(), original.toJson()); ++changes;
    });
    tools.setContext(&grid, "LOCAL_METRES", "MSL", true, true);
    QVERIFY(tools.editingAvailable()); QVERIFY(tools.finishDrag()); QCOMPARE(changes, 1);
    QVERIFY(tools.hasPendingInteraction()); tools.cancelInteraction(); QVERIFY(!tools.hasPendingInteraction());
}

void BuildingMapToolsTests::mappedPreviewUsesSingleSurvivingOverlay()
{
    GridDataset grid; SetGrid(grid); QGraphicsScene scene; scene.setSceneRect(0, 0, 8, 8); QGraphicsView view(&scene);
    BuildingMapTools tools(&view, &scene); tools.setContext(&grid, "LOCAL_METRES", "MSL", true);
    auto building = Building(); building.baseElevation = -10; building.height = 30;
    tools.setBuildings({building}); tools.setSelectedId(building.id);
    std::array<double, 64> depth{}; depth.fill(10); std::array<uint8_t, 64> valid{}; valid.fill(1);
    nsktsh_solver_grid_v1 root{}; root.struct_size = static_cast<uint32_t>(sizeof(root)); root.parent_index = -1;
    root.rows = 8; root.columns = 8; root.spacing_x = 10; root.spacing_y = 10; root.xll_corner = 100; root.yll_corner = 200;
    root.depth = depth.data(); root.valid = valid.data(); root.value_count = depth.size();
    ModelDraft draft; draft.buildings = {building}; QString error;
    const auto preview = PreparedBuildingGeometry::prepareRoot(draft, root, "LOCAL_METRES", "MSL", true, &error);
    QVERIFY2(preview, qPrintable(error)); tools.setPreparedPreview(preview); QCOMPARE(Overlays(scene), 1);
    scene.clear(); QCoreApplication::processEvents(); tools.refreshOverlay(); QCOMPARE(Overlays(scene), 1);
    auto* highLayer = scene.addRect(scene.sceneRect(), Qt::NoPen, Qt::black);
    highLayer->setZValue(40961); // Above the bounded workspace raster-layer range.
    QImage image(240, 240, QImage::Format_ARGB32); image.fill(Qt::white); QPainter painter(&image); scene.render(&painter); painter.end();
    int orange = 0, blue = 0;
    for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) {
        const auto color = image.pixelColor(x, y);
        if (color.red() > color.blue() + 20 && color.green() > color.blue() + 10) ++orange;
        if (color.blue() > color.red() + 30) ++blue;
    }
    QVERIFY(orange > 0); QVERIFY(blue > 0); QCOMPARE(scene.items().size(), 2); QCOMPARE(Overlays(scene), 1);
    delete highLayer;
    tools.setContext(nullptr, {}, {}, false);
    image.fill(Qt::white); painter.begin(&image); scene.render(&painter); painter.end();
    for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) QCOMPARE(image.pixelColor(x, y), QColor(Qt::white));
}

QTEST_MAIN(BuildingMapToolsTests)
#include "BuildingMapToolsTests.moc"
