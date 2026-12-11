#include "ui/WorkspaceMapTools.h"
#include "ui/GaugePanel.h"
#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"

#include <QApplication>
#include <QDialog>
#include <QGraphicsScene>
#include <QGraphicsItem>
#include <QGraphicsView>
#include <QPainter>
#include <QLabel>
#include <QLineEdit>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QSignalSpy>
#include <QtTest>

#include <limits>

namespace {
void SetGrid(GridDataset& grid, bool registered = true)
{
    GridDataset::ParsedGrid parsed;
    parsed.cols = 4; parsed.rows = 3;
    parsed.data.assign(3, std::vector<double>(4, 10.0));
    parsed.georeferenced = registered;
    parsed.cellSize = 10.0;
    parsed.xllCorner = 100.0;
    parsed.yllCorner = 200.0;
    grid.applyParsedData(std::move(parsed));
}
void ClickScene(QGraphicsView& view, const QPointF& point)
{
    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, view.mapFromScene(point));
}
int OverlayCount(const QGraphicsScene& scene)
{
    int count = 0;
    for (const auto* item : scene.items())
        if (item->data(0).toString() == QStringLiteral("workspace-map-overlay")) ++count;
    return count;
}
}

class WorkspaceMapToolsTests : public QObject
{
    Q_OBJECT
private slots:
    void registeredGaugePlacementUsesCellCenters();
    void unregisteredAndMismatchedGridCannotInventCoordinates();
    void annotationsEditAndRemoveTransactionally();
    void labelsAreEditedWhereTheyAreOnTheMap();
    void profilePickingUsesSampleCoordinatesAndCancelPreservesExisting();
    void overlaysSurviveSceneRebuildAndSourcesRotate();
    void obsoleteGaugeSeriesCompletionsCannotReplaceCurrentSelection();
    void unrelatedProjectChangesPreservePendingGaugeEdits();
};

void WorkspaceMapToolsTests::registeredGaugePlacementUsesCellCenters()
{
    GridDataset grid;
    SetGrid(grid);
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 4, 3);
    QGraphicsView view(&scene);
    view.resize(400, 300);
    view.scale(50, 50);
    view.show();
    QCoreApplication::processEvents();
    WorkspaceMapTools tools(&view, &scene);
    tools.setGridDataset(&grid);
    QPointF world;
    QString error;
    QVERIFY2(tools.gaugeCoordinateAt({1.3, 0.9}, &world, &error), qPrintable(error));
    QCOMPARE(world, QPointF(115.0, 225.0));
    QPointF restored;
    QVERIFY(tools.worldToScene(world, &restored));
    QCOMPARE(restored, QPointF(1.5, 0.5));
    QVERIFY(!tools.gaugeCoordinateAt({4.0, 1.0}, &world, &error));
    QSignalSpy placed(&tools, &WorkspaceMapTools::gaugePlaced);
    tools.startGaugePlacement();
    ClickScene(view, {2.5, 1.5});
    QCOMPARE(placed.size(), 1);
    QCOMPARE(placed.at(0).at(0).toDouble(), 125.0);
    QCOMPARE(placed.at(0).at(1).toDouble(), 215.0);
    ClickScene(view, {0.5, 0.5});
    QCOMPARE(placed.size(), 1);
}

void WorkspaceMapToolsTests::unregisteredAndMismatchedGridCannotInventCoordinates()
{
    GridDataset grid;
    SetGrid(grid, false);
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 4, 3);
    QGraphicsView view(&scene);
    WorkspaceMapTools tools(&view, &scene);
    tools.setGridDataset(&grid);
    QPointF world(1, 2);
    QString error;
    QVERIFY(!tools.gaugeCoordinateAt({0.5, 0.5}, &world, &error));
    QCOMPARE(world, QPointF(1, 2));
    SetGrid(grid);
    // Any solver coordinate system: gauge coordinates are in the registered
    // raster's CRS and the backend resolves them to cells, so solver spacing
    // that differs from the raster's (a Cartesian run on a lon/lat raster)
    // does not prevent placement.
    ParameterSet parameters;
    parameters.setDeltaXStep(100);
    parameters.setDeltaYStep(10);
    tools.setParameterSet(&parameters);
    QVERIFY2(tools.gaugeCoordinateAt({0.5, 0.5}, &world, &error), qPrintable(error));
    QCOMPARE(world, QPointF(105, 225));
    parameters.setDeltaXStep(10);
    QVERIFY(tools.gaugeCoordinateAt({0.5, 0.5}, &world, &error));
    QCOMPARE(world, QPointF(105, 225));
    auto parsed = grid.takeParsedData();
    parsed.hasNoData = true;
    parsed.data[0][0] = parsed.nodataValue;
    grid.applyParsedData(std::move(parsed));
    QVERIFY(!tools.gaugeCoordinateAt({0.5, 0.5}, &world, &error));
    QVERIFY(error.contains(QStringLiteral("NoData")));
}

void WorkspaceMapToolsTests::annotationsEditAndRemoveTransactionally()
{
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 4, 3);
    QGraphicsView view(&scene);
    WorkspaceMapTools tools(&view, &scene);
    int changes = 0;
    connect(&tools, &WorkspaceMapTools::annotationsChanged, this, [&changes] { ++changes; });
    QString error;
    QVERIFY(tools.addAnnotation(QStringLiteral("Harbor"), {2, 1}, &error));
    QCOMPARE(changes, 1);
    const auto original = tools.annotations();
    QVERIFY(!tools.addAnnotation(QStringLiteral("outside"), {4, 1}, &error));
    QVERIFY(tools.annotations() == original);
    auto edited = original.front();
    edited.text = QStringLiteral("Harbor station");
    edited.x = 2.25;
    QVERIFY(tools.updateAnnotation(edited, &error));
    QCOMPARE(tools.annotations().front().text, edited.text);
    QCOMPARE(changes, 2);
    edited.y = std::numeric_limits<double>::quiet_NaN();
    QVERIFY(!tools.updateAnnotation(edited, &error));
    QCOMPARE(tools.annotations().front().y, 1.0);
    QVERIFY(!tools.removeAnnotation(QStringLiteral("missing")));
    QVERIFY(tools.removeAnnotation(original.front().id));
    QVERIFY(tools.annotations().isEmpty());
    QCOMPARE(changes, 3);
}

void WorkspaceMapToolsTests::labelsAreEditedWhereTheyAreOnTheMap()
{
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 4, 3);
    QGraphicsView view(&scene);
    view.resize(400, 300);
    view.scale(50, 50);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    WorkspaceMapTools tools(&view, &scene);
    QString error;
    QVERIFY(tools.addAnnotation(QStringLiteral("Harbor"), {2, 1}, &error));
    // The edit dialog opens on the label and is answered by this responder.
    int dialogs = 0;
    QTimer respond;
    connect(&respond, &QTimer::timeout, this, [&dialogs] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            ++dialogs;
            dialog->reject();
        }
    });
    respond.start(5);
    const QPoint label = view.mapFromScene(WorkspaceMapTools::sampleToScene({2, 1}));
    QTest::mouseDClick(view.viewport(), Qt::LeftButton, {}, label);
    QTRY_COMPARE(dialogs, 1);
    // Away from any label a double-click is ordinary navigation.
    QTest::mouseDClick(view.viewport(), Qt::LeftButton, {}, view.mapFromScene(WorkspaceMapTools::sampleToScene({0, 2})));
    QTest::qWait(50);
    QCOMPARE(dialogs, 1);
    QCOMPARE(tools.annotations().size(), 1);
}

void WorkspaceMapToolsTests::profilePickingUsesSampleCoordinatesAndCancelPreservesExisting()
{
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 4, 3);
    QGraphicsView view(&scene);
    view.resize(400, 300);
    view.scale(50, 50);
    view.show();
    QCoreApplication::processEvents();
    WorkspaceMapTools tools(&view, &scene);
    const QVector<QPointF> original{{0, 0}, {1, 2}};
    tools.setProfilePolyline(original);
    int changes = 0;
    connect(&tools, &WorkspaceMapTools::profilePolylineChanged, this, [&changes] { ++changes; });
    tools.startProfilePicking();
    ClickScene(view, {1.5, 0.5});
    QVERIFY(!tools.finishProfilePicking());
    tools.cancelInteraction();
    QCOMPARE(tools.profilePolyline(), original);
    QCOMPARE(changes, 0);
    tools.startProfilePicking();
    ClickScene(view, {0.5, 0.5});
    ClickScene(view, {2.5, 1.5});
    ClickScene(view, {3.5, 2.5});
    QVERIFY(tools.finishProfilePicking());
    QCOMPARE(tools.profilePolyline(), QVector<QPointF>({{0, 0}, {2, 1}, {3, 2}}));
    QCOMPARE(changes, 1);
    QCOMPARE(WorkspaceMapTools::sampleToScene({2, 1}), QPointF(2.5, 1.5));
    QCOMPARE(WorkspaceMapTools::sceneToSample({2.5, 1.5}), QPointF(2, 1));
}

void WorkspaceMapToolsTests::overlaysSurviveSceneRebuildAndSourcesRotate()
{
    GridDataset grid;
    SetGrid(grid);
    ParameterSet parameters;
    parameters.setDeltaXStep(10);
    parameters.setDeltaYStep(10);
    parameters.setSources({{QStringLiteral("source"), 0, 120, 215, 5, 10, 90}});
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 4, 3);
    QGraphicsView view(&scene);
    WorkspaceMapTools tools(&view, &scene);
    tools.setGridDataset(&grid);
    tools.setParameterSet(&parameters);
    QVERIFY(tools.addAnnotation(QStringLiteral("Retained"), {1, 1}));
    tools.setGauges({{QStringLiteral("station"), 115, 215}});
    QCOMPARE(OverlayCount(scene), 1);
    const auto polygons = tools.sourcePolygons();
    QCOMPARE(polygons.size(), 1);
    QCOMPARE(polygons.front().size(), 64);
    QVERIFY(QLineF(polygons.front().front(), QPointF(2, 1)).length() < 1e-12);
    scene.clear();
    tools.refreshOverlay();
    QCoreApplication::processEvents();
    QCOMPARE(OverlayCount(scene), 1);
    QCOMPARE(tools.annotations().size(), 1);
    QImage rendered(200, 150, QImage::Format_ARGB32);
    rendered.fill(Qt::white);
    QPainter painter(&rendered);
    scene.render(&painter);
    painter.end();
    bool painted = false;
    for (int row = 0; row < rendered.height() && !painted; ++row)
        for (int column = 0; column < rendered.width(); ++column)
            if (rendered.pixelColor(column, row) != QColor(Qt::white)) { painted = true; break; }
    QVERIFY(painted);
    tools.setSourcesVisible(false);
    tools.setLayerVisibility(false, false);
    rendered.fill(Qt::white);
    painter.begin(&rendered);
    scene.render(&painter);
    painter.end();
    for (int row = 0; row < rendered.height(); ++row)
        for (int column = 0; column < rendered.width(); ++column)
            QCOMPARE(rendered.pixelColor(column, row), QColor(Qt::white));
}

void WorkspaceMapToolsTests::obsoleteGaugeSeriesCompletionsCannotReplaceCurrentSelection()
{
    QTemporaryDir root;
    GaugePanel panel;
    QSignalSpy completions(&panel, &GaugePanel::seriesLoadFinished);
    panel.loadRunPackage(root.path() + QStringLiteral("/first"), QStringLiteral("first"));
    panel.loadRunPackage(root.path() + QStringLiteral("/second"), QStringLiteral("second"));
    QTRY_VERIFY_WITH_TIMEOUT(!panel.isSeriesLoading(), 5000);
    QCOMPARE(completions.size(), 1);
    QVERIFY(!completions.front().front().toBool());
    panel.loadRunPackage(root.path() + QStringLiteral("/third"), QStringLiteral("third"));
    panel.clearSeries(QStringLiteral("Selection cleared"));
    QTest::qWait(50);
    QCOMPARE(completions.size(), 1);
    QCOMPARE(panel.findChild<QLabel*>(QStringLiteral("gaugeSeriesContext"))->text(), QStringLiteral("Selection cleared"));
    QVERIFY(!panel.series().isLoaded());
}

void WorkspaceMapToolsTests::unrelatedProjectChangesPreservePendingGaugeEdits()
{
    Project project;
    project.createNew();
    const QString viewId = project.views().front().id;
    QVERIFY(project.setGauges({{QStringLiteral("harbor"), 12.0, 34.0}}));
    GaugePanel panel;
    const auto synchronizePanel = [&project, &panel] {
        panel.setPoints(project.gauges());
        panel.setSampleIntervalSteps(project.runProfile().gaugeSampleIntervalSteps);
    };
    connect(&project, &Project::projectChanged, &panel, synchronizePanel);
    synchronizePanel();
    auto* table = panel.findChild<QTableWidget*>(QStringLiteral("gaugePointsTable"));
    auto* interval = panel.findChild<QLineEdit*>(QStringLiteral("gaugeSampleIntervalEdit"));
    QVERIFY(table);
    QVERIFY(interval);
    table->openPersistentEditor(table->item(0, 1));
    QPointer<QLineEdit> cellEditor = table->findChild<QLineEdit*>();
    QVERIFY(cellEditor);
    cellEditor->setText(QStringLiteral("123."));
    interval->setText(QStringLiteral("17"));
    QCOMPARE(panel.points().front().x, 12.0);
    QCOMPARE(panel.sampleIntervalSteps(), quint64{1});

    auto camera = project.view(viewId)->camera;
    camera.centerX = 25.0;
    camera.zoom = 2.0;
    QVERIFY(project.setViewCamera(viewId, camera));
    project.setName(QStringLiteral("Renamed while editing"));
    QCoreApplication::processEvents();
    QVERIFY(cellEditor);
    QCOMPARE(cellEditor->text(), QStringLiteral("123."));
    QCOMPARE(interval->text(), QStringLiteral("17"));
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("12"));
    QCOMPARE(panel.points().front().x, 12.0);
    QCOMPARE(panel.sampleIntervalSteps(), quint64{1});

    // A real external gauge/profile change must still replace stale edits.
    QVERIFY(project.setGauges({{QStringLiteral("harbor"), 56.0, 78.0}}));
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("56"));
    auto profile = project.runProfile();
    profile.gaugeSampleIntervalSteps = 9;
    QVERIFY(project.setRunProfile(profile));
    QCOMPARE(interval->text(), QStringLiteral("9"));
    QCOMPARE(panel.sampleIntervalSteps(), quint64{9});
}

QTEST_MAIN(WorkspaceMapToolsTests)
#include "WorkspaceMapToolsTests.moc"
