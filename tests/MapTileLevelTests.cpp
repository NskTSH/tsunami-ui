#include "geo/TileProvider.h"
#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "ui/GradientEditor.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsView>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

namespace {

using TileKey = TileProvider::TileKey;

class StubTileReply final : public QNetworkReply
{
public:
    StubTileReply(const QNetworkRequest& request, QObject* parent) : QNetworkReply(parent)
    {
        setRequest(request);
        setUrl(request.url());
        open(ReadOnly | Unbuffered);
    }

    void finish(const QByteArray& png)
    {
        data_ = png;
        if (data_.isEmpty()) setError(ContentNotFoundError, QStringLiteral("No test tile"));
        setFinished(true);
        emit finished();
    }

    void abort() override { finish({}); }
    qint64 bytesAvailable() const override { return data_.size() + QNetworkReply::bytesAvailable(); }

private:
    qint64 readData(char* buffer, qint64 maximum) override
    {
        if (data_.isEmpty()) return -1;
        const qint64 count = std::min(maximum, qint64(data_.size()));
        std::memcpy(buffer, data_.constData(), static_cast<std::size_t>(count));
        data_.remove(0, count);
        return count;
    }

    QByteArray data_;
};

class StubTileNetwork final : public QNetworkAccessManager
{
public:
    QList<QNetworkRequest> requests;
    QList<StubTileReply*> inFlight;

    void finishFirst(const QByteArray& png = {}) { inFlight.takeFirst()->finish(png); }
    void finishAll(const QByteArray& png = {})
    {
        while (!inFlight.isEmpty()) finishFirst(png);
    }

    QList<TileKey> requestedKeys() const
    {
        QList<TileKey> keys;
        for (const auto& request : requests) {
            const auto parts = request.url().path().split(u'/', Qt::SkipEmptyParts);
            keys.append({parts.at(0).toInt(), parts.at(1).toInt(), QFileInfo(parts.at(2)).baseName().toInt()});
        }
        return keys;
    }

private:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override
    {
        auto* reply = new StubTileReply(request, this);
        requests.append(request);
        inFlight.append(reply);
        return reply;
    }
};

QImage TileImage(const QColor& color)
{
    QImage image(TileProvider::TileSize, TileProvider::TileSize, QImage::Format_RGB32);
    image.fill(color);
    return image;
}

QString TileFile(const QString& cache, const TileKey& key)
{
    return QStringLiteral("%1/%2/%3/%4.png").arg(cache).arg(key.zoom).arg(key.tx).arg(key.ty);
}

bool SaveTile(const QString& cache, const TileKey& key, const QColor& color)
{
    const auto path = TileFile(cache, key);
    return QDir().mkpath(QFileInfo(path).path()) && TileImage(color).save(path);
}

QByteArray TilePng(const QColor& color)
{
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly) || !TileImage(color).save(&buffer, "PNG")) return {};
    return png;
}

QList<QGraphicsPixmapItem*> MapTiles(const GridScene& scene, int zoom)
{
    QList<QGraphicsPixmapItem*> tiles;
    for (auto* item : scene.items()) {
        if (item->data(0).toString() == QStringLiteral("osm-map-tile") && item->zValue() == zoom)
            tiles.append(qgraphicsitem_cast<QGraphicsPixmapItem*>(item));
    }
    return tiles;
}

struct MapFixture {
    QTemporaryDir cache;
    StubTileNetwork network;
    TileProvider provider{nullptr, &network};
    GridDataset grid;
    GradientEditor gradient;
    GridScene scene;

    MapFixture()
    {
        provider.setCacheDir(cache.path());
        scene.setGradient(&gradient);
        scene.setTileProvider(&provider);
        GridDataset::ParsedGrid parsed;
        parsed.rows = 96;
        parsed.cols = 192;
        parsed.data.assign(96, std::vector<double>(192, -1.0));
        parsed.georeferenced = true;
        parsed.xllCorner = -135.0;
        parsed.yllCorner = 8.0;
        parsed.cellSize = 0.125;
        grid.applyParsedData(std::move(parsed));
    }

    void open() { scene.setGridDataset(&grid); }
};

QImage Render(GridScene& scene, const QRectF& source, const QSize& size)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(Qt::black);
    QPainter painter(&image);
    scene.render(&painter, QRectF(QPointF(), QSizeF(size)), source);
    painter.end();
    return image;
}

void Capture(GridScene& scene, const QRectF& area, const QString& filename)
{
    const QString folder = qEnvironmentVariable("NSKTSH_TILE_TEST_SHOTS");
    if (folder.isEmpty()) return;
    QGraphicsView view(&scene);
    view.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view.resize(500, 400);
    view.show();
    view.fitInView(area, Qt::KeepAspectRatio);
    QVERIFY(view.grab().save(QDir(folder).filePath(filename)));
}

} // namespace

class MapTileLevelTests final : public QObject
{
    Q_OBJECT

private slots:
    void choosesZoomFromDeviceScale_data();
    void choosesZoomFromDeviceScale();
    void requestsViewportAndOneTileMargin();
    void lowersZoomToCapRequests();
    void keepsCoarseTilesDuringRefinement();
    void acceptsInFlightCoarseTileAfterZoom();
    void dropsStaleQueuedTilesDuringDebounce();
    void keepsSharedDemandAndCapsDownloads();
    void sharesDownloadSlotsAcrossProviders();
    void evictsLeastRecentlyUsedPixmap();
    void rendersCustomLineStyles();
    void projectsTileRowsToMercatorLatitudes_data();
    void projectsTileRowsToMercatorLatitudes();
    void shorelineSurvivesHiddenBathymetry();
    void reusesColouredTerrainForOtherChanges();
    void terrainTreeAndUnchangedVisibilityDoNotRebuild();
};

void MapTileLevelTests::choosesZoomFromDeviceScale_data()
{
    QTest::addColumn<double>("scale");
    QTest::addColumn<int>("zoom");
    QTest::newRow("minimum") << 0.01 << 0;
    QTest::newRow("one-device-pixel") << 1.0 << 4;
    QTest::newRow("two-device-pixels") << 2.0 << 5;
    QTest::newRow("eight-device-pixels") << 8.0 << 7;
    QTest::newRow("maximum") << 1000000.0 << 19;
}

void MapTileLevelTests::choosesZoomFromDeviceScale()
{
    QFETCH(double, scale);
    QFETCH(int, zoom);
    MapFixture fixture;
    QVERIFY(fixture.cache.isValid());
    QVERIFY(SaveTile(fixture.cache.path(), {3, 1, 3}, Qt::red));
    fixture.open();
    QCOMPARE(MapTiles(fixture.scene, 3).size(), 1);
    QVERIFY(fixture.network.requests.isEmpty());

    fixture.scene.setVisibleArea(QRectF(50.125, 40.125, 0.001, 0.001), scale);
    QVERIFY(fixture.network.requests.isEmpty());
    QTRY_VERIFY(!fixture.network.requests.isEmpty());
    fixture.network.finishAll();
    for (const auto& key : fixture.network.requestedKeys()) QCOMPARE(key.zoom, zoom);
}

void MapTileLevelTests::requestsViewportAndOneTileMargin()
{
    MapFixture fixture;
    QVERIFY(fixture.cache.isValid());
    QVERIFY(SaveTile(fixture.cache.path(), {3, 1, 3}, Qt::red));
    fixture.open();
    // At z7 this small rectangle lies inside x18, y58.
    const QRectF viewport(55, 37, 1, 1);
    fixture.scene.setVisibleArea(viewport, 8.0);
    QTRY_VERIFY(!fixture.network.requests.isEmpty());
    fixture.network.finishAll();

    auto keys = fixture.network.requestedKeys();
    QCOMPARE(keys.first(), (TileKey{7, 18, 58}));
    std::sort(keys.begin(), keys.end());
    QList<TileKey> expected;
    for (int x = 17; x <= 19; ++x) {
        for (int y = 57; y <= 59; ++y) expected.append({7, x, y});
    }
    QCOMPARE(keys, expected);

    fixture.scene.setVisibleArea(viewport, 8.0);
    QTest::qWait(200);
    QCOMPARE(fixture.network.requests.size(), qsizetype(9));
}

void MapTileLevelTests::lowersZoomToCapRequests()
{
    MapFixture fixture;
    QVERIFY(fixture.cache.isValid());
    QVERIFY(SaveTile(fixture.cache.path(), {3, 1, 3}, Qt::red));
    fixture.open();
    fixture.scene.setVisibleArea(fixture.scene.sceneRect(), 128.0);
    QTRY_VERIFY(!fixture.network.requests.isEmpty());
    fixture.network.finishAll();
    const auto keys = fixture.network.requestedKeys();
    QVERIFY(keys.size() <= 64);
    QCOMPARE(keys.size(), qsizetype(35));
    for (const auto& key : keys) QCOMPARE(key.zoom, 6);
}

void MapTileLevelTests::keepsCoarseTilesDuringRefinement()
{
    MapFixture fixture;
    QVERIFY(fixture.cache.isValid());
    QVERIFY(SaveTile(fixture.cache.path(), {3, 1, 3}, Qt::red));
    QVERIFY(SaveTile(fixture.cache.path(), {4, 2, 7}, Qt::green));
    fixture.provider.setDownloadsEnabled(false);
    fixture.open();
    const auto coarse = MapTiles(fixture.scene, 3);
    QCOMPARE(coarse.size(), qsizetype(1));
    QCOMPARE(coarse.front()->pixmap().size(), QSize(256, 256));
    const QRectF viewport(144, 26, 48, 38);
    const QRectF sample(154, 40, 4, 4);
    const QRectF uncovered(182, 40, 4, 4);
    QCOMPARE(Render(fixture.scene, sample, QSize(80, 80)).pixelColor(40, 40), QColor(Qt::red));
    Capture(fixture.scene, viewport, QStringLiteral("01_coarse.png"));

    fixture.scene.setVisibleArea(viewport, 1.0);
    QCOMPARE(MapTiles(fixture.scene, 4).size(), qsizetype(0));
    QTRY_COMPARE(MapTiles(fixture.scene, 4).size(), qsizetype(1));
    QVERIFY(fixture.network.requests.isEmpty());
    QCOMPARE(MapTiles(fixture.scene, 3), coarse);
    fixture.scene.rebuildRaster();
    QCOMPARE(MapTiles(fixture.scene, 3), coarse);
    QCOMPARE(Render(fixture.scene, sample, QSize(80, 80)).pixelColor(40, 40), QColor(Qt::green));
    QCOMPARE(Render(fixture.scene, uncovered, QSize(80, 80)).pixelColor(40, 40), QColor(Qt::red));
    Capture(fixture.scene, viewport, QStringLiteral("02_fine_over_coarse.png"));

    fixture.scene.setBathymetryPresentation(true, 1.0, -2.0);
    const auto items = fixture.scene.items();
    const auto bathymetry = std::find_if(items.begin(), items.end(), [](const QGraphicsItem* item) {
        return item->zValue() == -2.0 && qgraphicsitem_cast<const QGraphicsPixmapItem*>(item);
    });
    QVERIFY(bathymetry != items.end());
    QVERIFY(bathymetry < std::find(items.begin(), items.end(), MapTiles(fixture.scene, 4).front()));

    const auto png = TilePng(Qt::green);
    QVERIFY(!png.isEmpty());
    fixture.provider.setDownloadsEnabled(true);
    fixture.network.finishAll(png);
    QCOMPARE(MapTiles(fixture.scene, 4).size(), qsizetype(12));
    QVERIFY(MapTiles(fixture.scene, 3).isEmpty());
    const auto joined = Render(fixture.scene, QRectF(178, 40, 4, 4), QSize(80, 80));
    for (int x = 35; x <= 45; ++x) QCOMPARE(joined.pixelColor(x, 40), QColor(Qt::green));

    fixture.scene.setVisibleArea(QRectF(178, 80, 2, 2), 8.0);
    QTRY_VERIFY(MapTiles(fixture.scene, 4).size() < 12);
}

void MapTileLevelTests::acceptsInFlightCoarseTileAfterZoom()
{
    MapFixture fixture;
    QVERIFY(fixture.cache.isValid());
    fixture.open();
    QCOMPARE(fixture.network.requestedKeys(), (QList<TileKey>{{3, 1, 3}}));
    fixture.scene.setVisibleArea(QRectF(39, 38, 4, 4), 1.0);
    const auto png = TilePng(Qt::red);
    QVERIFY(!png.isEmpty());
    fixture.network.finishFirst(png);
    QCOMPARE(MapTiles(fixture.scene, 3).size(), qsizetype(1));
    QTRY_COMPARE(fixture.network.requests.size(), qsizetype(3));
    QCOMPARE(MapTiles(fixture.scene, 3).size(), qsizetype(1));
}

void MapTileLevelTests::dropsStaleQueuedTilesDuringDebounce()
{
    MapFixture fixture;
    QVERIFY(fixture.cache.isValid());
    QVERIFY(SaveTile(fixture.cache.path(), {3, 1, 3}, Qt::red));
    fixture.open();
    fixture.scene.setVisibleArea(QRectF(26, 34, 1, 1), 8.0);
    // The test transport holds both downloads, leaving seven tiles queued.
    QTRY_COMPARE(fixture.network.requests.size(), qsizetype(2));
    fixture.scene.setVisibleArea(QRectF(176, 75, 1, 1), 8.0);
    const auto png = TilePng(Qt::blue);
    QVERIFY(!png.isEmpty());
    fixture.network.finishAll(png);
    QCOMPARE(fixture.network.requests.size(), qsizetype(2));
    QVERIFY(MapTiles(fixture.scene, 7).isEmpty());
    for (const auto& key : fixture.network.requestedKeys())
        QVERIFY(QFileInfo::exists(TileFile(fixture.cache.path(), key)));
    QTRY_COMPARE(fixture.network.requests.size(), qsizetype(4));
    fixture.network.finishAll();
    const auto keys = fixture.network.requestedKeys();
    QCOMPARE(keys.size(), qsizetype(11));
    for (qsizetype i = 2; i < keys.size(); ++i) {
        QCOMPARE(keys.at(i).zoom, 7);
        QVERIFY(keys.at(i).tx >= 22);
    }
}

void MapTileLevelTests::keepsSharedDemandAndCapsDownloads()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    StubTileNetwork network;
    TileProvider provider(nullptr, &network);
    provider.setCacheDir(cache.path());
    QObject first;
    QObject second;
    const TileKey a{5, 1, 1};
    const TileKey b{5, 2, 1};
    const TileKey stale{5, 3, 1};
    const TileKey shared{5, 4, 1};
    const TileKey replacement{5, 5, 1};
    provider.setWantedTiles(&first, {a, b, stale, shared});
    provider.setWantedTiles(&second, {shared});
    QCOMPARE(network.requestedKeys(), (QList<TileKey>{a, b}));

    provider.setWantedTiles(&first, {replacement});
    QCOMPARE(network.inFlight.size(), qsizetype(2));
    network.finishFirst();
    QCOMPARE(network.requestedKeys(), (QList<TileKey>{a, b, shared}));
    QCOMPARE(network.inFlight.size(), qsizetype(2));
    network.finishAll();
    QCOMPARE(network.requestedKeys(), (QList<TileKey>{a, b, shared, replacement}));
    QCOMPARE(network.requests.first().url().scheme(), QStringLiteral("https"));
    QCOMPARE(network.requests.first().url().host(), QStringLiteral("tile.openstreetmap.org"));
    QVERIFY(network.requests.first().rawHeader("User-Agent").startsWith("TsunamiSimUI/"));
}

void MapTileLevelTests::sharesDownloadSlotsAcrossProviders()
{
    StubTileNetwork firstNetwork;
    StubTileNetwork secondNetwork;
    TileProvider first(nullptr, &firstNetwork);
    TileProvider second(nullptr, &secondNetwork);
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    first.setCacheDir(cache.path());
    second.setCacheDir(cache.path());
    QObject firstView;
    QObject secondView;
    auto closedView = std::make_unique<QObject>();
    const TileKey a{5, 1, 1};
    const TileKey b{5, 2, 1};
    const TileKey c{5, 3, 1};
    const TileKey d{5, 4, 1};
    first.setWantedTiles(&firstView, {a, b});
    second.setWantedTiles(closedView.get(), {c});
    second.setWantedTiles(&secondView, {d});
    closedView.reset();
    QCOMPARE(firstNetwork.requestedKeys(), (QList<TileKey>{a, b}));
    QVERIFY(secondNetwork.requests.isEmpty());
    firstNetwork.finishFirst();
    QCOMPARE(secondNetwork.requestedKeys(), (QList<TileKey>{d}));
    QCOMPARE(firstNetwork.inFlight.size() + secondNetwork.inFlight.size(), qsizetype(2));
    firstNetwork.finishAll();
    secondNetwork.finishAll();
}

void MapTileLevelTests::evictsLeastRecentlyUsedPixmap()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    TileProvider provider;
    provider.setCacheDir(cache.path());
    provider.setDownloadsEnabled(false);
    for (int x = 0; x <= TileProvider::MemoryTileLimit; ++x) {
        const TileKey key{8, x, 0};
        if (x == TileProvider::MemoryTileLimit) QVERIFY(!provider.cachedTile({8, 0, 0}).isNull());
        QVERIFY(SaveTile(cache.path(), key, Qt::blue));
        QVERIFY(!provider.cachedTile(key).isNull());
        QVERIFY(QFile::remove(TileFile(cache.path(), key)));
    }
    QVERIFY(provider.hasTile(8, 0, 0));
    QVERIFY(!provider.hasTile(8, 1, 0));
    QVERIFY(provider.hasTile(8, TileProvider::MemoryTileLimit, 0));
}

void MapTileLevelTests::rendersCustomLineStyles()
{
    GridDataset grid;
    GridDataset::ParsedGrid parsed;
    parsed.rows = parsed.cols = 20;
    parsed.data.assign(20, std::vector<double>(20, -1.0));
    for (std::size_t r = 11; r < parsed.data.size(); ++r)
        std::fill(parsed.data[r].begin(), parsed.data[r].end(), 1.0);
    grid.applyParsedData(std::move(parsed));
    GradientEditor gradient;
    ParameterSet params;
    GridScene scene;
    scene.setGradient(&gradient);
    scene.setParameterSet(&params);
    scene.setGridDataset(&grid);

    auto overlay = std::make_shared<HybridOverlay>();
    overlay->rows = overlay->columns = 20;
    overlay->strips = {{0, 4, QStringLiteral("MC")}, {4, 8, QStringLiteral("MC")},
                       {8, 20, QStringLiteral("DG")}};
    overlay->nodes = {{9, 5}, {18, 5}, {18, 10}};
    overlay->triangles.append({0, 1, 2});
    scene.setHybridOverlay(overlay);
    scene.setShowDgMesh(true);
    scene.setShowCellGrid(true);
    const auto beforeItems = scene.items();
    QCOMPARE(scene.dgMeshColor(), QColor(20, 20, 20, 170));
    QCOMPARE(scene.stripSeamWidth(), 2.0);
    scene.setDgMeshColor(Qt::white);
    scene.setDgMeshWidth(3.0);
    scene.setCellGridColor(Qt::yellow);
    scene.setCellGridWidth(2.0);
    scene.setStripSeamColor(Qt::magenta);
    scene.setStripSeamWidth(3.0);
    scene.setShorelineColor(Qt::cyan);
    scene.setShorelineWidth(4.0);
    QCOMPARE(scene.items(), beforeItems);
    QCOMPARE(scene.dgMeshWidth(), 3.0);
    QCOMPARE(scene.cellGridColor(), QColor(Qt::yellow));
    QCOMPARE(scene.stripSeamColor(), QColor(Qt::magenta));
    QCOMPARE(scene.shorelineWidth(), 4.0);

    const QRectF area(0, 0, 20, 20);
    const auto image = Render(scene, area, QSize(320, 320));
    QCOMPARE(image.pixelColor(192, 80), QColor(Qt::white));   // DG edge, (12, 5)
    QCOMPARE(image.pixelColor(48, 120), QColor(Qt::yellow));  // MC cell, (3, 7.5)
    QCOMPARE(image.pixelColor(128, 120), QColor(Qt::magenta)); // Solid seam, (8, 7.5)
    QCOMPARE(image.pixelColor(192, 176), QColor(Qt::cyan));   // Shoreline, (12, 11)
    const auto seam = std::find_if(beforeItems.begin(), beforeItems.end(), [](QGraphicsItem* item) {
        const auto* line = qgraphicsitem_cast<QGraphicsLineItem*>(item);
        return line && line->line().x1() == 4.0 && line->pen().style() == Qt::DashLine;
    });
    QVERIFY(seam != beforeItems.end());
    QCOMPARE(qgraphicsitem_cast<QGraphicsLineItem*>(*seam)->pen().color(), QColor(Qt::magenta));
    Capture(scene, area, QStringLiteral("03_line_styles.png"));

    scene.setHybridOverlay(nullptr);
    scene.setShowSubgridLines(true);
    scene.setSubgridColor(Qt::white);
    scene.setSubgridWidth(2.5);
    QCOMPARE(scene.subgridColor(), QColor(Qt::white));
    QCOMPARE(scene.subgridWidth(), 2.5);
    const auto items = scene.items();
    const auto subgrid = std::find_if(items.begin(), items.end(), [](QGraphicsItem* item) {
        return item->zValue() == 20.0 && qgraphicsitem_cast<QGraphicsLineItem*>(item);
    });
    QVERIFY(subgrid != items.end());
    const auto pen = qgraphicsitem_cast<QGraphicsLineItem*>(*subgrid)->pen();
    QCOMPARE(pen.color(), QColor(Qt::white));
    QCOMPARE(pen.widthF(), 2.5);
    QVERIFY(pen.isCosmetic());
}

void MapTileLevelTests::projectsTileRowsToMercatorLatitudes_data()
{
    QTest::addColumn<int>("zoom");
    QTest::addColumn<int>("x");
    QTest::addColumn<int>("y");
    QTest::newRow("whole-world") << 0 << 0 << 0;
    QTest::newRow("japan-sea") << 6 << 55 << 23;
    QTest::newRow("north-edge") << 6 << 20 << 0;
    QTest::newRow("south-edge") << 6 << 20 << 63;
    QTest::newRow("street-level") << 15 << 28000 << 12000;
}

void MapTileLevelTests::projectsTileRowsToMercatorLatitudes()
{
    QFETCH(int, zoom);
    QFETCH(int, x);
    QFETCH(int, y);
    const double tiles = std::ldexp(1.0, zoom);
    constexpr double Pi = std::numbers::pi_v<double>;
    const auto latitude = [tiles, y](double row) {
        return std::atan(std::sinh(Pi * (1.0 - 2.0 * (y + row / 256.0) / tiles))) * 180.0 / Pi;
    };
    const auto tileRow = [tiles, y](double lat) {
        return 256.0 * (tiles * (1.0 - std::asinh(std::tan(lat * Pi / 180.0)) / Pi) / 2.0 - y);
    };
    const double longitude = (x + 0.5) * 360.0 / tiles - 180.0;
    const double centerLatitude = latitude(128.0);

    MapFixture fixture;
    QVERIFY(fixture.cache.isValid());
    fixture.provider.setDownloadsEnabled(false);
    constexpr double Cell = 0.125;
    GridDataset::ParsedGrid parsed;
    parsed.rows = parsed.cols = 16;
    parsed.data.assign(16, std::vector<double>(16, -1.0));
    parsed.georeferenced = true;
    parsed.xllCorner = longitude - 1.0;
    parsed.yllCorner = centerLatitude - 1.0;
    parsed.cellSize = Cell;
    fixture.grid.applyParsedData(std::move(parsed));

    auto tile = TileImage(Qt::black);
    QPainter stripes(&tile);
    for (int row = 8; row < 256; row += 32)
        stripes.fillRect(0, row, 256, 16, Qt::white);
    stripes.end();
    const auto file = TileFile(fixture.cache.path(), {zoom, x, y});
    QVERIFY(QDir().mkpath(QFileInfo(file).path()));
    QVERIFY(tile.save(file));

    fixture.scene.setBackgroundBrush(Qt::black);
    fixture.scene.setShowBathymetry(false);
    fixture.open();
    const double tileScale = 256.0 * Cell * tiles / 360.0;
    fixture.scene.setVisibleArea(QRectF(7.999, 7.999, 0.002, 0.002), tileScale * 0.99);
    QTRY_COMPARE(MapTiles(fixture.scene, zoom).size(), qsizetype(1));

    // Measure the transitions at 128 samples per source row, in the middle of
    // the tile. Converting back to Mercator makes the tolerance independent of
    // latitude and zoom.
    const double north = latitude(0.0);
    const double south = latitude(256.0);
    const double width = (360.0 / tiles) / Cell;
    const QRectF sample(8.0 + width / 8.0, (centerLatitude + 1.0 - north) / Cell,
                        width / 16.0, (north - south) / Cell);
    for (auto* item : fixture.scene.items())
        if (item->flags().testFlag(QGraphicsItem::ItemIgnoresTransformations)) item->hide();
    QImage rendered(24, 32760, QImage::Format_RGB32);
    rendered.fill(Qt::black);
    QPainter painter(&rendered);
    fixture.scene.render(&painter, QRectF(QPointF(), QSizeF(rendered.size())), sample,
                         Qt::IgnoreAspectRatio);
    painter.end();
    int expectedRow = 8;
    bool wasWhite = false;
    for (int row = 0; row < rendered.height(); ++row) {
        const QColor pixel = rendered.pixelColor(12, row);
        const bool white = pixel.red() >= 128 && pixel.green() >= 128 && pixel.blue() >= 128;
        if (white == wasWhite) continue;
        wasWhite = white;
        const double lat = north - (north - south) * row / rendered.height();
        const double actualRow = tileRow(lat);
        QVERIFY2(std::abs(actualRow - expectedRow) < 0.1,
                 qPrintable(QStringLiteral("Expected row %1, rendered at Mercator row %2")
                            .arg(expectedRow).arg(actualRow, 0, 'f', 4)));
        expectedRow += 16;
    }
    QCOMPARE(expectedRow, 264);
}

void MapTileLevelTests::shorelineSurvivesHiddenBathymetry()
{
    GridDataset grid;
    GridDataset::ParsedGrid parsed;
    parsed.rows = parsed.cols = 4;
    parsed.data = {{-1, -1, 1, 1}, {-1, -1, 1, 1}, {-1, -1, 1, 1}, {-1, -1, 1, 1}};
    grid.applyParsedData(std::move(parsed));
    GradientEditor gradient;
    GridScene scene;
    scene.setGradient(&gradient);
    QSignalSpy coastBuilds(&scene, &GridScene::shorelineGeometryBuilt);
    scene.setGridDataset(&grid);
    scene.setShorelineColor(Qt::magenta);
    const QRectF area(0, 0, 4, 4);
    const auto coastPixel = [&] { return Render(scene, area, QSize(80, 80)).pixelColor(40, 40); };
    QCOMPARE(coastPixel(), QColor(Qt::magenta));
    scene.setBathymetryPresentation(false, 1.0, 1.0);
    QCOMPARE(coastPixel(), QColor(Qt::magenta));
    Capture(scene, area, QStringLiteral("04_shoreline_without_bathymetry.png"));
    scene.setShowShoreline(false);
    QVERIFY(coastPixel() != QColor(Qt::magenta));
    scene.setShowShoreline(true);
    QCOMPARE(coastBuilds.size(), 1);
    GridDataset::ParsedGrid replacement;
    replacement.rows = replacement.cols = 4;
    replacement.data.assign(4, {-1, 1, 1, 1});
    grid.applyParsedData(std::move(replacement));
    scene.rebuildRaster();
    QCOMPARE(coastBuilds.size(), 2);
    QVERIFY(coastPixel() != QColor(Qt::magenta));
    QCOMPARE(Render(scene, area, QSize(80, 80)).pixelColor(20, 40), QColor(Qt::magenta));
    scene.setGridDataset(nullptr);
    QVERIFY(coastPixel() != QColor(Qt::magenta));

    GridScene shorelineOnly;
    shorelineOnly.setShowBathymetry(false);
    shorelineOnly.setShorelineColor(Qt::magenta);
    shorelineOnly.setGridDataset(&grid);
    QCOMPARE(Render(shorelineOnly, area, QSize(80, 80)).pixelColor(20, 40), QColor(Qt::magenta));
}

void MapTileLevelTests::reusesColouredTerrainForOtherChanges()
{
    GridDataset grid;
    const auto load = [&grid](double deep) {
        GridDataset::ParsedGrid parsed;
        parsed.rows = parsed.cols = 4;
        parsed.data = {{-1, -1, 1, deep}, {-1, -1, 1, deep}, {-1, -1, 1, deep}, {-1, -1, 1, deep}};
        grid.applyParsedData(std::move(parsed));
    };
    load(2.0);
    GridScene scene;
    scene.setBathymetryPalette(QStringLiteral("ocean"), std::nullopt, std::nullopt);
    scene.setBathymetryPresentation(true, 1.0, 3.0);
    scene.setGridDataset(&grid);
    scene.rebuildRaster();
    // The coloured water tiles (their pixmaps) of the current scene.
    const auto terrain = [&scene] {
        QList<qint64> keys;
        for (QGraphicsItem* item : scene.items())
            if (auto* tile = dynamic_cast<QGraphicsPixmapItem*>(item); tile && tile->zValue() == 3.0)
                keys.push_back(tile->pixmap().cacheKey());
        std::sort(keys.begin(), keys.end());
        return keys;
    };
    const QList<qint64> first = terrain();
    QVERIFY(!first.isEmpty());
    // A line colour or another overlay: the same coloured tiles, not coloured again.
    scene.setShorelineColor(Qt::white);
    scene.rebuildRaster();
    QCOMPARE(terrain(), first);
    // Another scale: coloured again.
    scene.setBathymetryPalette(QStringLiteral("ocean"), 0.0, 10.0);
    scene.rebuildRaster();
    const QList<qint64> rescaled = terrain();
    QVERIFY(rescaled != first);
    // Other terrain data with the same palette and scale: coloured again, and drawn.
    const QRectF area(0, 0, 4, 4);
    const QColor before = Render(scene, area, QSize(80, 80)).pixelColor(70, 40);
    load(9.0);
    scene.rebuildRaster();
    QVERIFY(terrain() != rescaled);
    QVERIFY(Render(scene, area, QSize(80, 80)).pixelColor(70, 40) != before);
    // Hidden terrain keeps nothing; shown again it is coloured anew.
    scene.setBathymetryPresentation(false, 1.0, 3.0);
    scene.rebuildRaster();
    QVERIFY(terrain().isEmpty());
}

void MapTileLevelTests::terrainTreeAndUnchangedVisibilityDoNotRebuild()
{
    MapFixture fixture;
    GridViewerWidget viewer;
    viewer.setGridDataset(&fixture.grid);
    auto* scene = viewer.scene();
    auto* tree = viewer.findChild<QTreeWidget*>(QStringLiteral("legacyLayerTree"));
    QVERIFY(tree);
    QSignalSpy rebuilds(scene, &GridScene::rasterRebuilt);
    QSignalSpy treeChanges(tree, &QTreeWidget::itemChanged);

    viewer.addBathymetryLayer(QStringLiteral("terrain.asc"));
    qInfo() << "Terrain tree changes and rebuilds:" << treeChanges.count() << rebuilds.count();
    QCOMPARE(rebuilds.count(), 0);
    QCOMPARE(treeChanges.count(), 0);
    scene->setShowBathymetry(true);
    scene->setShowBathIsolines(false);
    QCOMPARE(rebuilds.count(), 0);

    scene->setShowBathymetry(false);
    scene->setShowBathIsolines(true);
    QCOMPARE(rebuilds.count(), 2);
    viewer.addBathymetryLayer(QStringLiteral("terrain.asc"));
    QCOMPARE(rebuilds.count(), 2);
    const auto terrain = tree->findItems(QStringLiteral("terrain.asc"), Qt::MatchExactly | Qt::MatchRecursive);
    QCOMPARE(terrain.size(), 1);
    QCOMPARE(terrain.front()->checkState(0), Qt::Unchecked);
    QCOMPARE(terrain.front()->child(0)->checkState(0), Qt::Checked);
}

QTEST_MAIN(MapTileLevelTests)
#include "MapTileLevelTests.moc"
