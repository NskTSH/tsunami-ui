#include "GridScene.h"
#include "ColorScheme.h"
#include "GradientEditor.h"
#include "model/GridDataset.h"
#include "model/PaletteReference.h"
#include "model/ParameterSet.h"
#include "model/PreparedResultGeometry.h"
#include "model/WorkspaceDocument.h"
#include "geo/TileProvider.h"
#include "geo/Reprojection.h"

#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QGraphicsPixmapItem>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsEllipseItem>
#include <QGraphicsDropShadowEffect>
#include <QGraphicsLineItem>
#include <QGraphicsPathItem>
#include <QGraphicsTextItem>
#include <QPainterPath>
#include <QPen>
#include <QFont>
#include <QMap>
#include <QSet>
#include <QString>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace {

const QColor DefaultStripSeamColor(20, 20, 20, 235);
const QColor DefaultCellGridColor(30, 30, 30, 120);

QPen CosmeticPen(const QColor& color, double width, Qt::PenStyle style = Qt::SolidLine)
{
    QPen pen(color, width, style);
    pen.setCosmetic(true);
    return pen;
}

bool ChangeColor(QPen& pen, const QColor& color)
{
    if (!color.isValid() || pen.color() == color) return false;
    pen.setColor(color);
    return true;
}

bool ChangeWidth(QPen& pen, double width)
{
    if (!std::isfinite(width) || width <= 0.0 || pen.widthF() == width) return false;
    pen.setWidthF(width);
    return true;
}

// Long line sets (the shoreline, the DG mesh) are kept in squares of the grid,
// each square one path of a bounded number of edges. The view strokes and
// hit-tests only the squares it shows. One path across the whole grid is
// stroked edge by edge on every repaint, however little of it is in view.
class LineTiles final
{
public:
    LineTiles(const double side, const int batchSize) : side_(side), batch_(batchSize) {}

    void add(const QPointF& a, const QPointF& b)
    {
        const QPointF middle = (a + b) / 2.0;
        Tile& tile = open_[{static_cast<int>(std::floor(middle.y() / side_)),
                            static_cast<int>(std::floor(middle.x() / side_))}];
        tile.path.moveTo(a);
        tile.path.lineTo(b);
        if (++tile.edges < batch_) return;
        done_.append(std::exchange(tile.path, QPainterPath()));
        tile.edges = 0;
    }

    QVector<QPainterPath> take()
    {
        for (auto& tile : open_)
            if (tile.edges > 0) done_.append(std::move(tile.path));
        open_.clear();
        return std::move(done_);
    }

private:
    struct Tile
    {
        QPainterPath path;
        int edges = 0;
    };
    double side_;
    int batch_;
    QMap<QPair<int, int>, Tile> open_;
    QVector<QPainterPath> done_;
};

void ApplyPen(const QList<QGraphicsPathItem*>& items, const QPen& pen)
{
    for (auto* item : items) item->setPen(pen);
}

// One item and one original pixmap per tile. The item bounds and horizontal
// mapping stay affine. Only the vertical sampling changes between strips.
class MercatorTileItem final : public QGraphicsPixmapItem
{
public:
    MercatorTileItem(const QPixmap& pixmap, int zoom, int tileY, double north,
                     double south, QGraphicsItem* parent)
        : QGraphicsPixmapItem(pixmap, parent)
    {
        setShapeMode(BoundingRectShape);
        setAcceptedMouseButtons(Qt::NoButton);
        setTransformationMode(Qt::SmoothTransformation);
        // For latitude f(t) = atan(sinh(M - a*t)), |f''| <= a*|f'| where
        // a = 2*pi / 2^zoom. The interpolation error expressed in Mercator
        // pixels is bounded by 256*a*exp(a/n)/(8*n*n) for n equal strips.
        // Halving n every two levels keeps the bound below 0.06 px.
        const int strips = std::max(1, 64 >> (zoom / 2));
        if (strips == 1) return;

        setFlag(ItemUsesExtendedStyleOption);
        const double tiledWorld = std::ldexp(1.0, zoom);
        const double mercatorNorth = Reprojection::EARTH_RADIUS * M_PI *
            (1.0 - 2.0 * tileY / tiledWorld);
        const double stripMeters = Reprojection::EARTH_RADIUS * 2.0 * M_PI /
            (tiledWorld * strips);
        const double height = pixmap.deviceIndependentSize().height();
        destinationRows_.reserve(strips + 1);
        destinationRows_.append(0.0);
        for (int i = 1; i < strips; ++i) {
            const double meters = mercatorNorth - i * stripMeters;
            const double latitude = Reprojection::mercatorToLonLat(0.0, meters).second;
            destinationRows_.append(height * (north - latitude) / (north - south));
        }
        destinationRows_.append(height);
    }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override
    {
        if (destinationRows_.isEmpty()) {
            QGraphicsPixmapItem::paint(painter, option, widget);
            return;
        }

        const QPixmap source = pixmap();
        const double sourceStripHeight = double(source.height()) / static_cast<double>(destinationRows_.size() - 1);
        const double width = source.deviceIndependentSize().width();
        const QRectF& exposed = option->exposedRect;

        painter->save();
        painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
        for (qsizetype i = 0; i + 1 < destinationRows_.size(); ++i) {
            const double top = destinationRows_.at(i);
            const double bottom = destinationRows_.at(i + 1);
            if (bottom <= exposed.top() || top >= exposed.bottom()) continue;
            painter->drawPixmap(QRectF(0.0, top, width, bottom - top), source,
                                QRectF(0.0, static_cast<double>(i) * sourceStripHeight, source.width(), sourceStripHeight));
        }
        painter->restore();
    }

private:
    QList<double> destinationRows_;
};

double NativeDgImageScale(const QRectF& bounds)
{
    if (!bounds.isValid()) return 0.0;
    // Two pixels per cell, fewer when the image would exceed its memory budget.
    constexpr double PixelBudget = 48.0 * 1024.0 * 1024.0;
    const double area = std::max(1.0, bounds.width()) * std::max(1.0, bounds.height());
    const double scale = std::min(2.0, std::sqrt(PixelBudget / area));
    return scale >= 0.05 ? scale : 0.0;
}

bool HybridOverlayMatchesTerrain(const HybridOverlay* overlay, const GridDataset* grid)
{
    if (!overlay || overlay->rows <= 0 || overlay->columns <= 0) return false;
    if (!grid || !grid->isLoaded()) return true;
    if (grid->rows() != overlay->rows || grid->cols() != overlay->columns) return false;
    if (!overlay->georeference || !grid->isGeoreferenced()) return true;
    const auto& [xll, yll, cell] = *overlay->georeference;
    const double tolerance = std::max(1e-9, cell * 1e-6);
    return std::abs(grid->xllCorner() - xll) <= tolerance &&
           std::abs(grid->yllCorner() - yll) <= tolerance &&
           std::abs(grid->cellSize() - cell) <= tolerance;
}

const WorkspaceRasterLayerPresentation* NativeDgRasterLayer(const HybridOverlay* overlay,
    const GridDataset* grid, const QVector<WorkspaceRasterLayerPresentation>& layers)
{
    if (!HybridOverlayMatchesTerrain(overlay, grid) || overlay->runId.isEmpty() ||
        overlay->elementValueDatasetId.isEmpty() || overlay->elementValues.empty() ||
        NativeDgImageScale(overlay->meshBounds) == 0.0) return nullptr;

    for (const auto& layer : layers) {
        // A raster support mask does not describe support on the native polygons.
        // Keep a field that needs such a mask on its original raster.
        if (layer.runId == overlay->runId && layer.datasetId == overlay->elementValueDatasetId &&
            layer.frame->cols == overlay->columns && layer.frame->rows == overlay->rows &&
            layer.supportMasks.isEmpty())
            return &layer;
    }
    return nullptr;
}

// Palettes are layer references (PaletteReference): standard names or inline
// schemes. They are resolved once per rendered image, never per pixel.
ColorMapper LayerMapper(const QString& palette, const double minimum, const double maximum)
{
    return ColorMapper(ColorScheme::fromReference(palette), minimum, maximum);
}

} // namespace

// The MC cell lines, drawn only where a cell is a few screen pixels wide and
// only over the part of the scene that is exposed (millions of lines at full
// view would be grey noise and slow). DG strips are skipped: their own mesh is
// drawn instead.
class CellGridItem final : public QGraphicsItem
{
public:
    CellGridItem(int rows, int columns, QVector<QPair<int, int>> skipColumns, const QPen& pen)
        : bounds_(0, 0, columns, rows), skip_(std::move(skipColumns)), pen_(pen)
    {
        // Without it Qt hands paint() the whole item, not the exposed part.
        setFlag(QGraphicsItem::ItemUsesExtendedStyleOption, true);
    }
    QRectF boundingRect() const override
    {
        const double padding = pen_.widthF() / (2.0 * MinimumLod);
        return bounds_.adjusted(-padding, -padding, padding, padding);
    }
    void setPen(const QPen& pen)
    {
        if (pen.widthF() != pen_.widthF()) prepareGeometryChange();
        pen_ = pen;
        update();
    }
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget*) override
    {
        const double lod = option->levelOfDetailFromTransform(painter->worldTransform());
        if (lod < MinimumLod) return;
        const QRectF exposed = option->exposedRect.intersected(bounds_);
        const int c0 = std::max(0, static_cast<int>(std::floor(exposed.left())));
        const int c1 = std::min(static_cast<int>(bounds_.width()), static_cast<int>(std::ceil(exposed.right())));
        const int r0 = std::max(0, static_cast<int>(std::floor(exposed.top())));
        const int r1 = std::min(static_cast<int>(bounds_.height()), static_cast<int>(std::ceil(exposed.bottom())));
        QPen pen = pen_;
        if (lod < 8.0 && pen.color() == DefaultCellGridColor) pen.setColor(QColor(30, 30, 30, 70));
        painter->setPen(pen);
        const auto skipped = [this](int column) {
            for (const auto& range : skip_) if (column > range.first && column < range.second) return true;
            return false;
        };
        for (int c = c0; c <= c1; ++c)
            if (!skipped(c)) painter->drawLine(QPointF(c, r0), QPointF(c, r1));
        // Horizontal lines run over the MC parts only.
        QVector<QPair<int, int>> spans;
        int start = c0;
        for (const auto& range : skip_) {
            if (range.second <= c0 || range.first >= c1) continue;
            if (range.first > start) spans.push_back({start, range.first});
            start = std::max(start, range.second);
        }
        if (start < c1) spans.push_back({start, c1});
        for (int r = r0; r <= r1; ++r)
            for (const auto& span : spans) painter->drawLine(QPointF(span.first, r), QPointF(span.second, r));
    }

private:
    static constexpr double MinimumLod = 4.0;
    QRectF bounds_;
    QVector<QPair<int, int>> skip_;
    QPen pen_;
};

namespace {

QPainter::CompositionMode CompositionMode(const QString& value)
{
    if (value == QStringLiteral("multiply")) {
        return QPainter::CompositionMode_Multiply;
    }
    if (value == QStringLiteral("screen")) {
        return QPainter::CompositionMode_Screen;
    }
    return QPainter::CompositionMode_SourceOver;
}

class CompositionPixmapItem final : public QGraphicsPixmapItem
{
public:
    CompositionPixmapItem(const QPixmap& pixmap,
                          const QPainter::CompositionMode mode)
        : QGraphicsPixmapItem(pixmap), mode_(mode)
    {
    }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
               QWidget* widget) override
    {
        const QPainter::CompositionMode previous = painter->compositionMode();
        painter->setCompositionMode(mode_);
        QGraphicsPixmapItem::paint(painter, option, widget);
        painter->setCompositionMode(previous);
    }

private:
    QPainter::CompositionMode mode_;
};

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

} // namespace

GridScene::GridScene(QObject* parent)
    : QGraphicsScene(parent),
      subgridPen_(CosmeticPen(QColor(255, 255, 0), 1.0)),
      stripSeamPen_(CosmeticPen(DefaultStripSeamColor, 2.0)),
      dgMeshPen_(CosmeticPen(QColor(20, 20, 20, 170), 1.0)),
      cellGridPen_(CosmeticPen(DefaultCellGridColor, 1.0)),
      shorelinePen_(CosmeticPen(QColor(25, 25, 25, 230), 1.0))
{
    setBackgroundBrush(QColor(200, 220, 240)); // light blue while tiles load
    mapTileTimer_.setSingleShot(true);
    mapTileTimer_.setInterval(150);
    connect(&mapTileTimer_, &QTimer::timeout, this, &GridScene::requestMapTiles);
}

void GridScene::setGridDataset(GridDataset* grid)
{
    const bool hadTerrain = bool(terrainCache_);
    grid_ = grid;
    if (hadTerrain || (grid_ && grid_->isLoaded())) rebuildRaster();
}

void GridScene::setGradient(GradientEditor* gradient)
{
    gradient_ = gradient;
}

void GridScene::setTileProvider(TileProvider* provider)
{
    if (tileProvider_ == provider) return;
    clearMapTiles();
    if (tileProvider_)
        disconnect(tileProvider_, nullptr, this, nullptr);
    tileProvider_ = provider;
    if (tileProvider_) {
        connect(tileProvider_, &TileProvider::tileReady,
                this, &GridScene::onTileReady);
        connect(tileProvider_, &QObject::destroyed, this, &GridScene::clearMapTiles);
        requestMapTiles();
    }
}

void GridScene::setParameterSet(ParameterSet* params)
{
    params_ = params;
}

GridScene::RasterUpdate::RasterUpdate(GridScene& scene) : scene_(&scene)
{
    ++scene_->rasterUpdateDepth_;
}

GridScene::RasterUpdate::~RasterUpdate()
{
    finish();
}

void GridScene::RasterUpdate::finish()
{
    GridScene* scene = std::exchange(scene_, nullptr);
    if (!scene || --scene->rasterUpdateDepth_ != 0) return;
    const bool rebuild = std::exchange(scene->rasterUpdatePending_, false);
    const bool refreshHybrid = std::exchange(scene->hybridRefreshPending_, false);
    if (rebuild) scene->rebuildRaster();
    else if (refreshHybrid) scene->refreshHybridOverlay();
}

void GridScene::rebuildRaster()
{
    if (rasterUpdateDepth_) {
        rasterUpdatePending_ = true;
        return;
    }
    ++rasterRebuilds_;

    QRectF savedSelectionRect;
    if (selectionRectItem_) {
        savedSelectionRect = selectionRectItem_->rect();
    }

    for (auto* item : coastlineCells_) {
        removeItem(item);
    }

    for (auto* item : coastlineLabelItems_) {
        removeItem(item);
    }

    if (mapTileRoot_) removeItem(mapTileRoot_);
    mapAttribution_ = nullptr;
    subgridItems_.clear();
    preparedGeometryItems_.clear();
    shorelineItems_.clear();
    hybridItems_.clear();
    stripSeamItems_.clear();
    dgMeshItems_.clear();
    cellGridItem_ = nullptr;
    clear();
    if (mapTileRoot_) addItem(mapTileRoot_);
    selectionRectItem_ = nullptr;

    for (auto* item : coastlineCells_) {
        addItem(item);
    }

    for (auto* item : coastlineLabelItems_) {
        addItem(item);
    }

    const bool hasGrid = grid_ && grid_->isLoaded();
    useTerrainCache(hasGrid ? grid_->sharedData() : nullptr);

    // Determine scene rect from grid or overlay
    if (hasGrid) {
        setSceneRect(0, 0, grid_->cols(), grid_->rows());
    } else if (workspaceRasterMode_ && !workspaceRasterLayers_.isEmpty()) {
        const auto& frame = workspaceRasterLayers_.front().frame;
        setSceneRect(0, 0, frame->cols, frame->rows);
    } else if (hasOverlay_ && overlayRows_ > 0 && overlayCols_ > 0) {
        setSceneRect(0, 0, overlayCols_, overlayRows_);
    } else {
        clearMapTiles();
        emit rasterRebuilt();
        return;
    }

    // Keep loaded basemap items during unrelated layer changes.
    requestMapTiles();

    // Layer 1: Bathymetry — only water cells (toggleable). Hidden terrain keeps
    // no coloured copy in memory.
    if (hasGrid && showBathymetry_)
        renderBathymetryTiles();
    else
        bathymetryTileCache_ = {};

    // Per-view workspace rasters retain their own z-order and composition
    // modes. The legacy single animation overlay is used only outside the
    // document renderer.
    if (workspaceRasterMode_)
        renderWorkspaceRasterLayers();
    else if (hasOverlay_ && showOverlay_)
        renderOverlay();

    // Layer 10: Computation mask
    if (hasGrid && showMask_)
        renderComputationMask();

    // The existing grid toggle displays run-bound native geometry when it is
    // present. Legacy decomposition bands apply only to packages without it.
    if (showSubgrids_) {
        const bool hasPreparedGeometry = std::any_of(workspaceRasterLayers_.cbegin(),
            workspaceRasterLayers_.cend(), [](const auto& layer) { return bool(layer.geometry); });
        if (workspaceRasterMode_ && hasPreparedGeometry) renderPreparedGeometry();
        else if (hasGrid && params_ && !hybridOverlay_) renderSubgridLines();
    }

    // The shoreline of the open terrain, above the result fields.
    if (hasGrid && showShoreline_)
        renderShoreline();

    // Combined computation: lines, unstructured mesh, structured grid, field.
    renderHybridOverlay();

    // Layer 25: Bathymetry isolines
    if (showBathIso_ && hasGrid)
        renderIsolines(bathIsoLevels_, bathIsoColor_, false, 25);

    // Layer 26: Overlay isolines
    if (showOverlayIso_ && hasOverlay_)
        renderIsolines(overlayIsoLevels_, overlayIsoColor_, true, 26);

    // Layer 30: Source ellipses
    if (showSources_ && params_)
        renderSourceEllipses();

    if (!savedSelectionRect.isNull() &&
        savedSelectionRect.width() > 0 &&
        savedSelectionRect.height() > 0)
    {
        setSelectedRegion(savedSelectionRect);
    }
    emit rasterRebuilt();
}

void GridScene::useTerrainCache(const std::shared_ptr<const TerrainRows>& data)
{
    if (terrainCache_ && terrainCache_->data.lock() == data && data) return;
    terrainCache_.reset();
    bathymetryTileCache_.reset();
    if (!data) return;

    // Only the GUI thread accesses these pixmaps. The index owns no terrain
    // or render data and snapshots from separate projects have different rows.
    static QHash<const TerrainRows*, std::weak_ptr<TerrainRenderCache>> caches;
    caches.removeIf([](decltype(caches)::iterator it) { return it.value().expired(); });
    terrainCache_ = caches.value(data.get()).lock();
    if (!terrainCache_ || terrainCache_->data.lock() != data) {
        terrainCache_ = std::make_shared<TerrainRenderCache>();
        terrainCache_->data = data;
        caches.insert(data.get(), terrainCache_);
    }
}

void GridScene::renderBathymetryTiles()
{
    if (!grid_ || (!gradient_ && bathymetryPalette_.isEmpty())) return;

    int rows = grid_->rows();
    int cols = grid_->cols();
    // A document bathymetry layer has a palette of its own; the legacy viewer
    // shares the legend's. Water cells are positive depths, so the automatic
    // scale starts at zero, not at the highest land.
    const double minV = bathymetryRangeMinimum_.value_or(bathymetryPalette_.isEmpty() ? grid_->minValue() : 0.0);
    const double maxV = bathymetryRangeMaximum_.value_or(grid_->maxValue());
    // Land (depth <= 0): the map tiles show it. Beneath them, a plain land
    // colour (as the map's own) keeps the coast visible where no tile came.
    const QRgb landColor = qRgb(242, 239, 233);
    const double landZ = mapLayerZ() - 1.0;
    const auto place = [this, landZ](const QPoint& at, const QPixmap& water, const QPixmap& land) {
        auto* item = addPixmap(water);
        item->setPos(at);
        item->setOpacity(bathymetryOpacity_);
        item->setZValue(bathymetryZ_);
        if (land.isNull()) return;
        // Below the map tiles.
        auto* landItem = addPixmap(land);
        landItem->setPos(at);
        landItem->setOpacity(bathymetryOpacity_);
        landItem->setZValue(landZ);
    };
    // The legacy gradient is mutable and has no palette identity.
    const bool cacheable = !bathymetryPalette_.isEmpty() && terrainCache_;
    if (cacheable) {
        for (const auto& entry : std::as_const(terrainCache_->tileSets)) {
            const auto tiles = entry.lock();
            if (!tiles || tiles->palette != bathymetryPalette_ ||
                tiles->minimum != minV || tiles->maximum != maxV) continue;
            bathymetryTileCache_ = tiles;
            for (const auto& tile : tiles->tiles) place(tile.at, tile.water, tile.land);
            return;
        }
    }
    bathymetryTileCache_.reset();
    const auto tiles = cacheable ? std::make_shared<BathymetryTiles>() : nullptr;
    if (tiles) {
        tiles->palette = bathymetryPalette_;
        tiles->minimum = minV;
        tiles->maximum = maxV;
    }
    const ColorMapper mapper = bathymetryPalette_.isEmpty()
        ? gradient_->mapper(minV, maxV) : LayerMapper(bathymetryPalette_, minV, maxV);

    ++bathymetryColourPasses_;
    for (int ty = 0; ty < rows; ty += TILE_SIZE) {
        for (int tx = 0; tx < cols; tx += TILE_SIZE) {
            int tw = std::min(TILE_SIZE, cols - tx);
            int th = std::min(TILE_SIZE, rows - ty);

            QImage tile(tw, th, QImage::Format_ARGB32);
            tile.fill(Qt::transparent);
            QImage land(tw, th, QImage::Format_ARGB32);
            land.fill(Qt::transparent);
            bool hasLand = false;

            for (int r = 0; r < th; ++r) {
                auto* line = reinterpret_cast<QRgb*>(tile.scanLine(r));
                auto* landLine = reinterpret_cast<QRgb*>(land.scanLine(r));
                for (int c = 0; c < tw; ++c) {
                    double v = grid_->value(ty + r, tx + c);
                    if (!grid_->isValidCell(ty + r, tx + c)) continue;
                    if (v <= 0.0) {
                        landLine[c] = landColor;
                        hasLand = true;
                        continue;
                    }

                    line[c] = mapper.map(v);
                }
            }

            const QPixmap water = QPixmap::fromImage(tile);
            const QPixmap landPixmap = hasLand ? QPixmap::fromImage(land) : QPixmap();
            place(QPoint(tx, ty), water, landPixmap);
            if (tiles) tiles->tiles.push_back({QPoint(tx, ty), water, landPixmap});
        }
    }
    if (tiles) {
        terrainCache_->tileSets.removeIf([](const auto& entry) { return entry.expired(); });
        terrainCache_->tileSets.append(tiles);
        bathymetryTileCache_ = tiles;
    }
}

bool GridScene::geographicMapTilesAllowed() const
{
    if (!grid_ || !grid_->isGeoreferenced()) return false;
    bool declaredGeographic = false;
    for (const auto& layer : workspaceRasterLayers_) {
        // Prepared geometry uses Cartesian easting/northing. Explicit result
        // CRS metadata must agree even if the current parameter editor does not.
        if (layer.geometry) return false;
        const bool geographic =
            layer.horizontalCrs.compare(QStringLiteral("EPSG:4326"), Qt::CaseInsensitive) == 0 ||
            layer.horizontalCrs.compare(QStringLiteral("OGC:CRS84"), Qt::CaseInsensitive) == 0;
        if (!layer.horizontalCrs.isEmpty() && !geographic) return false;
        declaredGeographic = declaredGeographic || geographic;
    }
    const double xll = grid_->xllCorner();
    const double yll = grid_->yllCorner();
    const double cell = grid_->cellSize();
    const double width = grid_->cols() * cell;
    const double height = grid_->rows() * cell;
    if (!(xll >= -180.0 && xll + width <= 180.0 && yll >= -90.0 && yll + height <= 90.0)) return false;
    // The raster's registration decides, not the solver's coordinate system:
    // a Cartesian run on a lon/lat raster still lies on the map.
    if (declaredGeographic || (params_ && params_->coordSystem() == CoordSystem::Spherical)) return true;
    // Undeclared: a grid at the origin with a tiny extent is a laboratory tank
    // in metres, not degrees.
    const bool atOrigin = std::abs(xll) < 1e-9 && std::abs(yll) < 1e-9;
    return !atOrigin && cell <= 0.5 && width >= 0.05 && height >= 0.05;
}

qint64 GridScene::TileRange::count() const
{
    return qint64(right - left + 1) * (bottom - top + 1);
}

bool GridScene::TileRange::contains(const TileKey& key) const
{
    return key.zoom == zoom && key.tx >= left && key.tx <= right && key.ty >= top && key.ty <= bottom;
}

bool GridScene::TileRange::intersects(const TileKey& key) const
{
    if (count() == 0) return false;
    if (key.zoom >= zoom) {
        const int shift = key.zoom - zoom;
        return contains({zoom, key.tx >> shift, key.ty >> shift});
    }
    const int shift = zoom - key.zoom;
    return key.tx >= (left >> shift) && key.tx <= (right >> shift) &&
           key.ty >= (top >> shift) && key.ty <= (bottom >> shift);
}

void GridScene::setVisibleArea(const QRectF& rect, const double scale)
{
    if (!rect.isValid() || !std::isfinite(rect.left()) || !std::isfinite(rect.right()) ||
        !std::isfinite(rect.top()) || !std::isfinite(rect.bottom()) || !std::isfinite(scale) || scale <= 0.0) return;
    if (visibleSceneRect_ == rect && devicePixelsPerSceneUnit_ == scale) return;
    visibleSceneRect_ = rect;
    devicePixelsPerSceneUnit_ = scale;
    if (mapAttribution_) mapAttribution_->setPos(rect.topLeft());
    if (!tileProvider_) return;

    // Drop obsolete queued requests immediately, even while the next selection
    // is waiting for the camera to settle. Shared demand from other views stays.
    if (!awaitingMapTiles_.isEmpty() && mapRegistration_) {
        // A scene-rect notification can run during a rebuild, before the
        // previous raster's registration has been cleared.
        const auto range = geographicMapTilesAllowed() && grid_->cellSize() > 0.0
            ? visibleTileRange() : TileRange{};
        if (awaitingMapTiles_.removeIf([&range](const TileKey& key) { return !range.contains(key); }) != 0) {
            appliedTileRange_.reset();
            tileProvider_->setWantedTiles(this, awaitingMapTiles_);
        }
    }
    mapTileTimer_.start();
}

GridScene::TileRange GridScene::visibleTileRange() const
{
    constexpr int MaxTilesPerUpdate = 64;
    const QRectF raster(0, 0, grid_->cols(), grid_->rows());
    const QRectF area = visibleSceneRect_.value_or(raster).intersected(raster);
    if (area.isEmpty()) return {};

    const double cell = grid_->cellSize();
    const double west = grid_->xllCorner();
    const double north = grid_->yllCorner() + grid_->rows() * cell;
    const double lonMin = west + area.left() * cell;
    const double lonMax = west + area.right() * cell;
    const double latMin = north - area.bottom() * cell;
    const double latMax = north - area.top() * cell;
    const double mercatorNorth = Reprojection::tileToLonLat(0, 0, 0).second;
    if (latMin >= mercatorNorth || latMax <= -mercatorNorth) return {};

    // Longitude gives the larger scene-space pixel footprint at this latitude.
    // Round up to keep the source at least as sharp as the view when possible.
    const double baseZoom = std::log2(360.0 / TileProvider::TileSize) - std::log2(cell);
    int zoom = visibleSceneRect_
        ? static_cast<int>(std::clamp(std::ceil(baseZoom + std::log2(devicePixelsPerSceneUnit_)),
                                     double(TileProvider::MinZoom), double(TileProvider::MaxZoom)))
        : static_cast<int>(std::clamp(std::floor(baseZoom), 1.0, 18.0));
    const int margin = visibleSceneRect_ ? 1 : 0;
    for (; ; --zoom) {
        auto [left, top] = Reprojection::lonLatToTile(lonMin, latMax, zoom);
        auto [right, bottom] = Reprojection::lonLatToTile(lonMax, latMin, zoom);
        const auto [eastEdge, southEdge] = Reprojection::tileToLonLat(right, bottom, zoom);
        // The far edge is exclusive when it lies exactly on a tile boundary.
        if (right > left && lonMax <= eastEdge) --right;
        if (bottom > top && latMin >= southEdge) --bottom;
        const int last = (1 << zoom) - 1;
        const TileRange range{zoom, std::max(0, left - margin), std::max(0, top - margin),
                              std::min(last, right + margin), std::min(last, bottom + margin)};
        if (range.count() <= MaxTilesPerUpdate) return range;
    }
}

void GridScene::requestMapTiles()
{
    if (!tileProvider_ || !grid_ || !grid_->isLoaded() || (!gradient_ && !workspaceRasterMode_) ||
        !geographicMapTilesAllowed() || grid_->cellSize() <= 0.0) {
        clearMapTiles();
        return;
    }
    if (mapTileRoot_) mapTileRoot_->setZValue(mapLayerZ());
    const std::array registration{grid_->xllCorner(), grid_->yllCorner(), grid_->cellSize(),
                                  double(grid_->cols()), double(grid_->rows())};
    if (mapRegistration_ != registration) {
        clearMapTiles();
        mapRegistration_ = registration;
    } else if (mapTileTimer_.isActive()) {
        updateMapAttribution();
        return;
    }

    const auto range = visibleTileRange();
    if (appliedTileRange_ != range) {
        appliedTileRange_ = range;
        QList<TileKey> missing;
        for (int y = range.top; y <= range.bottom; ++y) {
            for (int x = range.left; x <= range.right; ++x) {
                const TileKey key{range.zoom, x, y};
                if (mapTileItems_.contains(key)) continue;
                const auto pixmap = tileProvider_->cachedTile(key);
                if (pixmap.isNull()) missing.append(key);
                else placeMapTile(key, pixmap);
            }
        }
        // Load the viewport interior before filling its margin.
        const auto distance = [&range](const TileKey& key) {
            return std::abs(2 * key.tx - range.left - range.right) + std::abs(2 * key.ty - range.top - range.bottom);
        };
        std::stable_sort(missing.begin(), missing.end(), [&distance](const TileKey& a, const TileKey& b) {
            return distance(a) < distance(b);
        });
        awaitingMapTiles_ = std::move(missing);
        tileProvider_->setWantedTiles(this, awaitingMapTiles_);
        pruneMapTiles(range);
    }
    updateMapAttribution();
}

void GridScene::clearMapTiles()
{
    mapTileTimer_.stop();
    if (tileProvider_) tileProvider_->setWantedTiles(this, {});
    awaitingMapTiles_.clear();
    appliedTileRange_.reset();
    mapRegistration_.reset();
    mapTileItems_.clear();
    delete std::exchange(mapTileRoot_, nullptr);
    delete std::exchange(mapAttribution_, nullptr);
}

void GridScene::pruneMapTiles(const TileRange& range)
{
    constexpr int MaxSceneTiles = 192;
    auto it = mapTileItems_.begin();
    while (it != mapTileItems_.end()) {
        const auto key = it.key();
        const int shift = key.zoom - range.zoom;
        // On zoom-out retain the finer tile until its replacement arrives.
        if (!range.intersects(key) || (shift > 0 && mapTileItems_.contains({range.zoom, key.tx >> shift, key.ty >> shift}))) {
            delete it.value();
            it = mapTileItems_.erase(it);
        } else {
            ++it;
        }
    }

    // A tile is fully replaced only when all four quadrants have pixels. They
    // may themselves be covered by tiles at several different finer levels.
    QSet<TileKey> covered;
    QSet<TileKey> replaced;
    for (TileKey key : mapTileItems_.keys()) {
        while (!covered.contains(key)) {
            covered.insert(key);
            if (key.zoom == TileProvider::MinZoom) break;
            const int x = key.tx & ~1;
            const int y = key.ty & ~1;
            if (!covered.contains({key.zoom, x, y}) || !covered.contains({key.zoom, x + 1, y}) ||
                !covered.contains({key.zoom, x, y + 1}) || !covered.contains({key.zoom, x + 1, y + 1})) break;
            key = {key.zoom - 1, x / 2, y / 2};
            replaced.insert(key);
        }
    }
    for (const auto& key : replaced) {
        // Never evict a requested tile in favor of a temporary fallback.
        if (!range.contains(key)) delete mapTileItems_.take(key);
    }
    for (auto reverse = mapTileItems_.end(); mapTileItems_.size() > MaxSceneTiles;) {
        --reverse;
        if (range.contains(reverse.key())) continue;
        // Evict the most detailed fallbacks first to keep broader coverage.
        delete reverse.value();
        reverse = mapTileItems_.erase(reverse);
    }
}

double GridScene::mapLayerZ() const
{
    // The usual basemap z is 0. Custom data stacks can also use smaller z-values.
    double z = showBathymetry_ ? std::min(0.0, bathymetryZ_ - 1.0) : 0.0;
    if (workspaceRasterMode_) {
        for (const auto& layer : workspaceRasterLayers_) z = std::min(z, layer.zValue - 1.0);
    } else if (showOverlay_ && hasOverlay_) {
        z = std::min(z, overlayZ_ - 1.0);
    }
    return z;
}

void GridScene::placeMapTile(const TileKey& key, const QPixmap& pixmap)
{
    if (pixmap.isNull() || mapTileItems_.contains(key)) return;
    const auto [west, north] = Reprojection::tileToLonLat(key.tx, key.ty, key.zoom);
    const auto [east, south] = Reprojection::tileToLonLat(key.tx + 1, key.ty + 1, key.zoom);
    const double cell = grid_->cellSize();
    const double rasterNorth = grid_->yllCorner() + grid_->rows() * cell;

    if (!mapTileRoot_) {
        mapTileRoot_ = addRect(QRectF(), QPen(Qt::NoPen));
        mapTileRoot_->setFlag(QGraphicsItem::ItemHasNoContents);
        mapTileRoot_->setZValue(mapLayerZ());
    }
    auto* item = new MercatorTileItem(pixmap, key.zoom, key.ty, north, south, mapTileRoot_);
    const QSizeF size = pixmap.deviceIndependentSize();
    item->setPos((west - grid_->xllCorner()) / cell, (rasterNorth - north) / cell);
    item->setTransform(QTransform::fromScale((east - west) / (cell * size.width()),
                                             (north - south) / (cell * size.height())));

    // Child z-values only order items within the basemap layer.
    item->setZValue(key.zoom);
    item->setData(0, QStringLiteral("osm-map-tile"));
    mapTileItems_[key] = item;
}

void GridScene::onTileReady(int zoom, int tx, int ty, const QPixmap& pixmap)
{
    if (!geographicMapTilesAllowed() || grid_->cellSize() <= 0.0) return;
    const TileKey key{zoom, tx, ty};
    if (!tileProvider_) {
        // A providerless scene can still accept an injected world tile.
        if (key == TileKey{0, 0, 0}) placeMapTile(key, pixmap);
    } else if (mapRegistration_) {
        const auto range = visibleTileRange();
        // A coarse tile already downloading when the user zoomed can still
        // fill a gap. Stale arrivals outside the new area never enter the scene.
        if (key.zoom > range.zoom || !range.intersects(key)) return;
        awaitingMapTiles_.removeOne(key);
        placeMapTile(key, pixmap);
        if (appliedTileRange_ == range) pruneMapTiles(range);
    }
    updateMapAttribution();
}

void GridScene::updateMapAttribution()
{
    if (mapTileItems_.isEmpty()) {
        delete std::exchange(mapAttribution_, nullptr);
        return;
    }
    if (!mapAttribution_) {
        mapAttribution_ = addText(QString());
        mapAttribution_->setHtml(QStringLiteral("<a href='https://www.openstreetmap.org/copyright' "
                                                "style='background-color:#ffffff;color:#202020'>%1</a>")
                                     .arg(tr("© OpenStreetMap contributors").toHtmlEscaped()));
        mapAttribution_->setFlag(QGraphicsItem::ItemIgnoresTransformations);
        mapAttribution_->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
        mapAttribution_->setOpenExternalLinks(true);
        mapAttribution_->setZValue(std::numeric_limits<double>::max());
    }
    mapAttribution_->setPos(visibleSceneRect_.value_or(sceneRect()).topLeft());
}

void GridScene::renderComputationMask()
{
    if (!grid_ || !params_) return;

    int rows = grid_->rows();
    int cols = grid_->cols();
    double minDepth = params_->minimumDepthToCalculate();

    QImage mask(cols, rows, QImage::Format_ARGB32);
    mask.fill(Qt::transparent);

    for (int r = 0; r < rows; ++r) {
        auto* line = reinterpret_cast<QRgb*>(mask.scanLine(r));
        for (int c = 0; c < cols; ++c) {
            double d = grid_->value(r, c);
            if (d <= 0.0) continue;
            if (d >= minDepth)
                line[c] = qRgba(0, 200, 0, 80);
            else
                line[c] = qRgba(200, 0, 0, 80);
        }
    }

    auto* item = addPixmap(QPixmap::fromImage(mask));
    item->setPos(0, 0);
    stackOverlay(item, MapOverlayRole::ComputationMask, 10);
}

void GridScene::renderSubgridLines()
{
    if (!params_ || !grid_) return;

    int numSub = params_->numSubgrids();
    if (numSub <= 0) return;

    int rows = grid_->rows();
    int cols = grid_->cols();
    QPen pen = subgridPen_;
    pen.setStyle(Qt::DashLine);

    int bandHeight = rows / numSub;
    for (int i = 1; i < numSub; ++i) {
        int y = i * bandHeight;
        auto* line = addLine(0, y, cols, y, pen);
        stackOverlay(line, MapOverlayRole::ComputationalGrid, 20);
        subgridItems_.append(line);
    }
}

void GridScene::renderSourceEllipses()
{
    if (!params_) return;

    const auto& sources = params_->sources();
    QPen pen(Qt::red, 0);
    pen.setWidth(2);

    bool geo = grid_ && grid_->isGeoreferenced();

    for (const auto& s : sources) {
        if (s.type == 0) {
            double cx = s.centerX;
            double cy = s.centerY;
            double rx = s.radius1;
            double ry = s.radius2;

            if (geo) {
                // Source coords are in world (lon/lat), convert to grid pixels
                double cs = grid_->cellSize();
                cx = (s.centerX - grid_->xllCorner()) / cs;
                cy = (grid_->yllCorner() + grid_->rows() * cs - s.centerY) / cs;
                rx = s.radius1 / cs;
                ry = s.radius2 / cs;
            }

            auto* ellipse = addEllipse(
                cx - rx, cy - ry,
                rx * 2, ry * 2,
                pen, QBrush(QColor(255, 0, 0, 40)));
            ellipse->setTransformOriginPoint(cx, cy);
            ellipse->setRotation(-s.angle);
            ellipse->setZValue(30);
        }
    }
}

void GridScene::renderPreparedGeometry()
{
    QSet<const PreparedResultGeometry*> rendered;
    for (const auto& layer : workspaceRasterLayers_) {
        if (!layer.geometry || rendered.contains(layer.geometry.get())) continue;
        rendered.insert(layer.geometry.get());
        double geometryZ = layer.zValue + 0.5;
        for (const auto& candidate : workspaceRasterLayers_) {
            if (candidate.geometry == layer.geometry) geometryZ = std::max(geometryZ, candidate.zValue + 0.5);
        }
        const auto& edges = layer.geometry->edges();
        // Bounded batches avoid millions of individually indexed scene items.
        constexpr qsizetype batchSize = 2048;
        for (qsizetype start = 0; start < edges.size(); start += batchSize) {
            QPainterPath path;
            const qsizetype end = std::min(start + batchSize, edges.size());
            for (qsizetype index = start; index < end; ++index) {
                path.moveTo(edges.at(index).p1());
                path.lineTo(edges.at(index).p2());
            }
            auto* item = addPath(path, subgridPen_);
            preparedGeometryItems_.append(item);
            item->setZValue(geometryZ);
            item->setOpacity(layer.opacity);
            item->setData(0, QStringLiteral("prepared-result-geometry"));
            item->setToolTip(layer.geometry->triangleCount() > 0
                ? tr("Unstructured mesh: %1 triangles. Field shown as %2.")
                    .arg(layer.geometry->triangleCount()).arg(layer.geometry->projectionMethod())
                : tr("Computed hierarchy: %1 level outlines. Field shown as %2.")
                    .arg(layer.geometry->hierarchyLevelCount()).arg(layer.geometry->projectionMethod()));
        }
    }
}

void GridScene::setOverlayData(const std::vector<double>& data, int rows, int cols,
                               double minVal, double maxVal)
{
    if (data.empty()) return;

    overlayData_ = data;
    overlayRows_ = rows;
    overlayCols_ = cols;
    overlayMin_ = minVal;
    overlayMax_ = maxVal;
    hasOverlay_ = true;
    if (workspaceRasterMode_ && showOverlayIso_) rebuildRaster();
}

void GridScene::clearOverlay()
{
    const bool removeIsolines = hasOverlay_ && workspaceRasterMode_ && showOverlayIso_;
    hasOverlay_ = false;
    overlayImage_ = QImage();
    overlayData_.clear();
    overlayRows_ = 0;
    overlayCols_ = 0;
    if (removeIsolines) rebuildRaster();
}

bool GridScene::setWorkspaceRasterLayers(
    const QVector<WorkspaceRasterLayerPresentation>& layers,
    QString* error)
{
    QSet<QString> ids;
    int rows = 0;
    int cols = 0;
    std::shared_ptr<const PreparedResultGeometry> registration;
    for (const WorkspaceRasterLayerPresentation& layer : layers) {
        if (layer.id.trimmed().isEmpty() || ids.contains(layer.id)) {
            return Fail(error, QStringLiteral(
                "workspace raster layer id is empty or duplicate"));
        }
        if (!layer.frame || layer.frame->rows <= 0 || layer.frame->cols <= 0 ||
            layer.frame->values.size() !=
                static_cast<std::size_t>(layer.frame->rows) *
                static_cast<std::size_t>(layer.frame->cols)) {
            return Fail(error, QStringLiteral(
                "workspace raster layer %1 has invalid frame storage").arg(layer.id));
        }
        if (rows == 0) {
            rows = layer.frame->rows;
            cols = layer.frame->cols;
        } else if (rows != layer.frame->rows || cols != layer.frame->cols) {
            return Fail(error, QStringLiteral(
                "workspace raster layers do not share one matrix shape"));
        }
        for (const auto& mask : layer.supportMasks) {
            if (mask && (mask->rows != layer.frame->rows || mask->cols != layer.frame->cols ||
                         mask->values.size() != layer.frame->values.size()))
                return Fail(error, QStringLiteral("Workspace support mask is not registered to its field."));
        }
        if (layer.geometry) {
            if (layer.geometry->rows() != layer.frame->rows || layer.geometry->columns() != layer.frame->cols ||
                (registration && !registration->sameRegistration(*layer.geometry))) {
                return Fail(error, QStringLiteral("Prepared result geometry and visible raster registrations disagree."));
            }
            if (grid_ && grid_->isLoaded() && grid_->isGeoreferenced()) {
                const double tolerance = layer.geometry->cellSize() * 1e-7;
                if (grid_->rows() != layer.geometry->rows() || grid_->cols() != layer.geometry->columns() ||
                    std::abs(grid_->xllCorner() - layer.geometry->xllCorner()) > tolerance ||
                    std::abs(grid_->yllCorner() - layer.geometry->yllCorner()) > tolerance ||
                    std::abs(grid_->cellSize() - layer.geometry->cellSize()) > tolerance ||
                    std::abs(grid_->cellSize() - layer.geometry->spacingY()) > tolerance) {
                    return Fail(error, QStringLiteral("Prepared result geometry is not registered to the open bathymetry."));
                }
            }
            registration = layer.geometry;
        }
        if (!std::isfinite(layer.opacity) || layer.opacity < 0.0 ||
            layer.opacity > 1.0 || !std::isfinite(layer.zValue)) {
            return Fail(error, QStringLiteral(
                "workspace raster layer %1 presentation is non-finite").arg(layer.id));
        }
        if (!PaletteReference::Validate(layer.palette)) {
            return Fail(error, QStringLiteral(
                "workspace raster layer %1 palette is unsupported").arg(layer.id));
        }
        if (layer.blendMode != QStringLiteral("normal") &&
            layer.blendMode != QStringLiteral("multiply") &&
            layer.blendMode != QStringLiteral("screen")) {
            return Fail(error, QStringLiteral(
                "workspace raster layer %1 blend mode is unsupported").arg(layer.id));
        }
        if (layer.rangeMinimum.has_value() != layer.rangeMaximum.has_value() ||
            (layer.rangeMinimum &&
             (!std::isfinite(*layer.rangeMinimum) ||
              !std::isfinite(*layer.rangeMaximum) ||
              *layer.rangeMinimum >= *layer.rangeMaximum))) {
            return Fail(error, QStringLiteral(
                "workspace raster layer %1 palette range is invalid").arg(layer.id));
        }
        ids.insert(layer.id);
    }

    if (workspaceRasterMode_ && workspaceRasterLayers_ == layers) return true;

    for (auto iterator = workspaceImageCache_.begin();
         iterator != workspaceImageCache_.end();) {
        if (!ids.contains(iterator.key())) iterator = workspaceImageCache_.erase(iterator);
        else ++iterator;
    }
    workspaceRasterLayers_ = layers;
    workspaceRasterMode_ = true;
    rebuildRaster();
    return true;
}

void GridScene::clearWorkspaceRasterLayers()
{
    if (!workspaceRasterMode_) return;
    workspaceRasterLayers_.clear();
    workspaceImageCache_.clear();
    workspaceRasterMode_ = false;
    rebuildRaster();
}

double GridScene::overlayValueAt(int row, int col) const
{
    if (!hasOverlay_ || row < 0 || row >= overlayRows_ || col < 0 || col >= overlayCols_)
        return 0.0;
    return overlayData_[row * overlayCols_ + col];
}

void GridScene::renderOverlay()
{
    if (!hasOverlay_ || overlayData_.empty() || !gradient_) return;

    // Rebuild overlay image from raw data using current gradient
    int alpha = showBathymetry_ ? 200 : 255;
    overlayImage_ = QImage(overlayCols_, overlayRows_, QImage::Format_ARGB32);
    overlayImage_.fill(Qt::transparent);
    // The legend's own scale (limits set in the palette window, else the data).
    const auto limits = gradient_->definedLimits();
    const double low = limits ? limits->first : overlayMin_;
    const double high = limits ? limits->second : overlayMax_;
    const ColorMapper mapper = gradient_->mapper(low, high);

    for (int r = 0; r < overlayRows_; ++r) {
        auto* line = reinterpret_cast<QRgb*>(overlayImage_.scanLine(r));
        for (int c = 0; c < overlayCols_; ++c) {
            double v = overlayData_[static_cast<std::size_t>(r) * static_cast<std::size_t>(overlayCols_) +
                                    static_cast<std::size_t>(c)];
            if (!std::isfinite(v)) continue;
            const QRgb color = mapper.map(v);
            line[c] = qRgba(qRed(color), qGreen(color), qBlue(color), qAlpha(color) * alpha / 255);
        }
    }

    auto* item = addPixmap(QPixmap::fromImage(overlayImage_));
    item->setPos(0, 0);
    item->setOpacity(overlayOpacity_);
    item->setZValue(overlayZ_);
}

void GridScene::renderWorkspaceRasterLayers()
{
    const auto* nativeLayer = showDgField_
        ? NativeDgRasterLayer(hybridOverlay_.get(), grid_, workspaceRasterLayers_) : nullptr;
    for (const WorkspaceRasterLayerPresentation& layer : std::as_const(workspaceRasterLayers_)) {
        if (std::any_of(layer.supportMasks.cbegin(), layer.supportMasks.cend(),
                        [](const auto& mask) { return !mask; })) continue;
        const double minimum = layer.rangeMinimum.value_or(layer.frame->minVal);
        const double maximum = layer.rangeMaximum.value_or(layer.frame->maxVal);
        CachedWorkspaceImage& cached = workspaceImageCache_[layer.id];
        const auto cachedFrame = cached.frame.lock();
        bool masksChanged = cached.supportMasks.size() != layer.supportMasks.size();
        if (!masksChanged) {
            for (qsizetype i = 0; i < layer.supportMasks.size(); ++i)
                masksChanged = masksChanged || cached.supportMasks.at(i).lock() != layer.supportMasks.at(i);
        }
        // Dry land: a zero on a land cell of the open terrain is "the wave did not
        // come", not a value; it stays see-through so the land (map) shows, as
        // in the project's figures. A non-zero value there (run-up) is drawn.
        const bool landMasked = grid_ && grid_->isLoaded() &&
            grid_->rows() == layer.frame->rows && grid_->cols() == layer.frame->cols;
        const auto terrain = landMasked ? grid_->sharedData() : nullptr;
        QString nativeStrips;
        // In the registered field, native triangles replace the DG columns.
        // Include the actual ranges in the image key because two descriptions
        // for the same run may have different strips.
        if (&layer == nativeLayer) {
            for (const HybridStrip& strip : hybridOverlay_->strips)
                if (strip.method == QStringLiteral("DG"))
                    nativeStrips += QStringLiteral("|dg:%1-%2").arg(strip.beginColumn).arg(strip.endColumn);
        }
        if (!cachedFrame || cachedFrame.get() != layer.frame.get() ||
            cached.palette != layer.palette || cached.minimum != minimum ||
            cached.maximum != maximum || cached.zeroIsTransparent != layer.zeroIsTransparent ||
            masksChanged || cached.terrain.owner_before(terrain) || terrain.owner_before(cached.terrain) ||
            cached.nativeStrips != nativeStrips ||
            cached.pixmap.isNull()) {
            cached.terrain = terrain;
            cached.nativeStrips = nativeStrips;
            cached.frame = layer.frame;
            cached.palette = layer.palette;
            cached.minimum = minimum;
            cached.maximum = maximum;
            cached.zeroIsTransparent = layer.zeroIsTransparent;
            cached.supportMasks.clear();
            for (const auto& mask : layer.supportMasks) cached.supportMasks.push_back(mask);
            QImage image(layer.frame->cols, layer.frame->rows, QImage::Format_ARGB32);
            image.fill(Qt::transparent);
            const ColorMapper mapper = LayerMapper(layer.palette, minimum, maximum);
            const QRgb undefined = mapper.map(std::numeric_limits<double>::quiet_NaN());
            std::vector<bool> dgColumn;
            if (&layer == nativeLayer) {
                dgColumn.resize(static_cast<std::size_t>(layer.frame->cols));
                for (const HybridStrip& strip : hybridOverlay_->strips) {
                    if (strip.method != QStringLiteral("DG")) continue;
                    std::fill(dgColumn.begin() + strip.beginColumn, dgColumn.begin() + strip.endColumn, true);
                }
            }
            for (int row = 0; row < layer.frame->rows; ++row) {
                auto* pixels = reinterpret_cast<QRgb*>(image.scanLine(row));
                for (int column = 0; column < layer.frame->cols; ++column) {
                    if (!dgColumn.empty() && dgColumn[static_cast<std::size_t>(column)]) continue;
                    const std::size_t sample =
                        static_cast<std::size_t>(row) *
                        static_cast<std::size_t>(layer.frame->cols) +
                        static_cast<std::size_t>(column);
                    if (std::any_of(layer.supportMasks.cbegin(), layer.supportMasks.cend(),
                            [sample](const auto& mask) { return mask->values[sample] != 1.0; })) continue;
                    const double value = layer.frame->values[sample];
                    if (!std::isfinite(value)) {
                        // The scheme's colour of "no value", if it sets one.
                        pixels[column] = undefined;
                        continue;
                    }
                    if (layer.zeroIsTransparent && value == 0.0) continue;
                    if (landMasked && value == 0.0 && grid_->isValidCell(row, column) &&
                        grid_->value(row, column) <= 0.0) continue;
                    pixels[column] = mapper.map(value);
                }
            }
            cached.pixmap = QPixmap::fromImage(std::move(image));
        }
        auto* item = new CompositionPixmapItem(
            cached.pixmap, CompositionMode(layer.blendMode));
        addItem(item);
        item->setPos(0, 0);
        item->setOpacity(layer.opacity);
        item->setZValue(layer.zValue);
    }
}

double GridScene::valueAt(int row, int col) const
{
    if (grid_)
        return grid_->value(row, col);
    return 0.0;
}

void GridScene::renderIsolines(const std::vector<double>& levels, const QColor& color,
                               bool useOverlay, double zValue)
{
    if (levels.empty()) return;
    if (useOverlay && overlayData_.empty()) return;
    if (!useOverlay && !grid_) return;

    int rows = useOverlay ? overlayRows_ : grid_->rows();
    int cols = useOverlay ? overlayCols_ : grid_->cols();

    QPen pen(color, 0);
    pen.setCosmetic(true);
    pen.setWidthF(1.0);

    QFont labelFont;
    labelFont.setPixelSize(8);

    auto val = [&](int r, int c) -> double {
        if (useOverlay)
            return overlayData_[r * cols + c];
        return grid_->value(r, c);
    };

    for (double level : levels) {
        int segCount = 0;
        for (int r = 0; r < rows - 1; ++r) {
            for (int c = 0; c < cols - 1; ++c) {
                double v00 = val(r, c);
                double v10 = val(r, c + 1);
                double v01 = val(r + 1, c);
                double v11 = val(r + 1, c + 1);

                int code = 0;
                if (v00 >= level) code |= 1;
                if (v10 >= level) code |= 2;
                if (v11 >= level) code |= 4;
                if (v01 >= level) code |= 8;

                if (code == 0 || code == 15) continue;

                auto lerp = [](double a, double b, double lev) -> double {
                    if (std::abs(b - a) < 1e-12) return 0.5;
                    return (lev - a) / (b - a);
                };

                double tTop = lerp(v00, v10, level);
                double tRight = lerp(v10, v11, level);
                double tBottom = lerp(v01, v11, level);
                double tLeft = lerp(v00, v01, level);

                QPointF pTop(c + tTop, r);
                QPointF pRight(c + 1, r + tRight);
                QPointF pBottom(c + tBottom, r + 1);
                QPointF pLeft(c, r + tLeft);

                auto drawSeg = [&](QPointF a, QPointF b) {
                    auto* line = addLine(a.x(), a.y(), b.x(), b.y(), pen);
                    line->setZValue(zValue);
                    ++segCount;

                    if (isolineLabelInterval_ > 0
                        && segCount % isolineLabelInterval_ == 0) {
                        QPointF mid = (a + b) / 2.0;
                        double dx = b.x() - a.x();
                        double dy = b.y() - a.y();
                        double angleDeg = std::atan2(dy, dx) * 180.0 / M_PI;
                        // Keep label readable (not upside-down)
                        if (angleDeg > 90) angleDeg -= 180;
                        if (angleDeg < -90) angleDeg += 180;

                        auto* label = addSimpleText(
                            QString::number(level, 'g', 4), labelFont);
                        label->setPos(mid);
                        label->setRotation(angleDeg);
                        label->setBrush(color);
                        label->setZValue(zValue + 0.5);
                    }
                };

                switch (code) {
                    case 1: case 14: drawSeg(pTop, pLeft); break;
                    case 2: case 13: drawSeg(pTop, pRight); break;
                    case 3: case 12: drawSeg(pLeft, pRight); break;
                    case 4: case 11: drawSeg(pRight, pBottom); break;
                    case 5: drawSeg(pTop, pRight); drawSeg(pLeft, pBottom); break;
                    case 6: case 9: drawSeg(pTop, pBottom); break;
                    case 7: case 8: drawSeg(pLeft, pBottom); break;
                    case 10: drawSeg(pTop, pLeft); drawSeg(pRight, pBottom); break;
                }
            }
        }
    }
}

void GridScene::setBathIsolineLevels(const std::vector<double>& levels)
{
    bathIsoLevels_ = levels;
    rebuildRaster();
}

void GridScene::setOverlayIsolineLevels(const std::vector<double>& levels)
{
    overlayIsoLevels_ = levels;
    rebuildRaster();
}

void GridScene::autoComputeBathIsolineLevels(int count)
{
    if (count <= 0 || !grid_ || !grid_->isLoaded()) return;

    double lo = grid_->minValue();
    double hi = grid_->maxValue();
    if (lo < 0) lo = 0;
    if (hi <= lo) return;

    bathIsoLevels_.clear();
    double step = (hi - lo) / (count + 1);
    for (int i = 1; i <= count; ++i)
        bathIsoLevels_.push_back(lo + i * step);

    rebuildRaster();
}

void GridScene::autoComputeOverlayIsolineLevels(int count)
{
    if (count <= 0 || !hasOverlay_ || overlayData_.empty()) return;

    double lo = overlayMin_;
    double hi = overlayMax_;
    if (hi <= lo) return;

    overlayIsoLevels_.clear();
    double step = (hi - lo) / (count + 1);
    for (int i = 1; i <= count; ++i)
        overlayIsoLevels_.push_back(lo + i * step);

    rebuildRaster();
}

void GridScene::setShowBathymetry(bool show)
{
    if (showBathymetry_ == show) return;
    showBathymetry_ = show;
    rebuildRaster();
}
void GridScene::setShowComputationMask(bool show) { showMask_ = show; rebuildRaster(); }
void GridScene::setShowSubgridLines(bool show) { showSubgrids_ = show; rebuildRaster(); }
void GridScene::setShowSources(bool show) { showSources_ = show; rebuildRaster(); }
void GridScene::setShowBathIsolines(bool show)
{
    if (showBathIso_ == show) return;
    showBathIso_ = show;
    rebuildRaster();
}
void GridScene::setShowOverlayIsolines(bool show) { showOverlayIso_ = show; rebuildRaster(); }

void GridScene::setBathymetryPresentation(const bool visible, const double opacity,
                                          const double zValue)
{
    const double clamped = std::clamp(opacity, 0.0, 1.0);
    if (showBathymetry_ == visible && bathymetryOpacity_ == clamped && bathymetryZ_ == zValue) return;
    showBathymetry_ = visible;
    bathymetryOpacity_ = clamped;
    bathymetryZ_ = zValue;
    rebuildRaster();
}

void GridScene::setShowShoreline(const bool show)
{
    if (showShoreline_ == show) return;
    showShoreline_ = show;
    rebuildRaster();
}

void GridScene::setSubgridColor(const QColor& color)
{
    if (ChangeColor(subgridPen_, color)) applySubgridPen();
}

void GridScene::setSubgridWidth(double width)
{
    if (ChangeWidth(subgridPen_, width)) applySubgridPen();
}

void GridScene::applySubgridPen()
{
    QPen dashed = subgridPen_;
    dashed.setStyle(Qt::DashLine);
    for (auto* item : subgridItems_) item->setPen(dashed);
    ApplyPen(preparedGeometryItems_, subgridPen_);
}

void GridScene::setStripSeamColor(const QColor& color)
{
    if (ChangeColor(stripSeamPen_, color)) {
        for (const auto& seam : std::as_const(stripSeamItems_)) applyStripSeamPen(seam);
    }
}

void GridScene::setStripSeamWidth(double width)
{
    if (ChangeWidth(stripSeamPen_, width)) {
        for (const auto& seam : std::as_const(stripSeamItems_)) applyStripSeamPen(seam);
    }
}

void GridScene::applyStripSeamPen(const StripSeamItems& seam)
{
    QPen line = stripSeamPen_;
    if (seam.dashed) {
        line.setStyle(Qt::DashLine);
        line.setWidthF(line.widthF() * 0.75);
        if (line.color() == DefaultStripSeamColor) line.setColor(QColor(255, 255, 255, 230));
        seam.casing->setPen(CosmeticPen(QColor(20, 20, 20, 170), line.widthF() + 1.5));
    } else {
        seam.casing->setPen(CosmeticPen(QColor(255, 255, 255, 210), line.widthF() + 2.0));
    }
    seam.line->setPen(line);
}

void GridScene::setDgMeshColor(const QColor& color)
{
    if (ChangeColor(dgMeshPen_, color)) ApplyPen(dgMeshItems_, dgMeshPen_);
}

void GridScene::setDgMeshWidth(double width)
{
    if (ChangeWidth(dgMeshPen_, width)) ApplyPen(dgMeshItems_, dgMeshPen_);
}

void GridScene::setCellGridColor(const QColor& color)
{
    if (ChangeColor(cellGridPen_, color) && cellGridItem_) cellGridItem_->setPen(cellGridPen_);
}

void GridScene::setCellGridWidth(double width)
{
    if (ChangeWidth(cellGridPen_, width) && cellGridItem_) cellGridItem_->setPen(cellGridPen_);
}

void GridScene::setShorelineColor(const QColor& color)
{
    if (ChangeColor(shorelinePen_, color)) ApplyPen(shorelineItems_, shorelinePen_);
}

void GridScene::setShorelineWidth(double width)
{
    if (ChangeWidth(shorelinePen_, width)) ApplyPen(shorelineItems_, shorelinePen_);
}

void GridScene::stackOverlay(QGraphicsItem* item, const QString& role, const double fallback, const double offset)
{
    item->setData(OverlayRoleKey, role);
    item->setData(OverlayFallbackKey, fallback);
    item->setData(OverlayOffsetKey, offset);
    const auto ordered = overlayOrder_.constFind(role);
    item->setZValue((ordered == overlayOrder_.cend() ? fallback : *ordered) + offset);
}

void GridScene::setOverlayOrder(const QHash<QString, double>& order)
{
    if (order == overlayOrder_) return;
    overlayOrder_ = order;
    // Only the drawing order changes: no part is rebuilt.
    for (QGraphicsItem* item : items()) {
        const QString role = item->data(OverlayRoleKey).toString();
        if (role.isEmpty()) continue;
        const auto ordered = overlayOrder_.constFind(role);
        const double base = ordered == overlayOrder_.cend() ? item->data(OverlayFallbackKey).toDouble() : *ordered;
        item->setZValue(base + item->data(OverlayOffsetKey).toDouble());
    }
}

void GridScene::renderShoreline()
{
    if (!terrainCache_) return;
    if (!terrainCache_->shoreline) {
        terrainCache_->shoreline = buildShorelinePaths();
        emit shorelineGeometryBuilt();
    }
    double top = std::max(bathymetryZ_, overlayZ_);
    for (const auto& layer : workspaceRasterLayers_) top = std::max(top, layer.zValue + 0.5);
    for (const auto& path : *terrainCache_->shoreline) {
        auto* item = addPath(path, shorelinePen_);
        stackOverlay(item, MapOverlayRole::Shoreline, top + 5.8);
        item->setData(0, QStringLiteral("shoreline"));
        shorelineItems_.append(item);
    }
}

QVector<QPainterPath> GridScene::buildShorelinePaths() const
{
    const int rows = grid_->rows();
    const int cols = grid_->cols();
    const auto water = [this](int row, int column) {
        return grid_->isValidCell(row, column) && grid_->value(row, column) > 0.0;
    };
    const auto land = [this](int row, int column) {
        return grid_->isValidCell(row, column) && grid_->value(row, column) <= 0.0;
    };
    // In squares of 128 cells (see LineTiles): only the shown part is stroked.
    LineTiles tiles(128.0, 8192);
    // The cell edges between a water cell and a land cell, as the solver sees them.
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const bool wet = water(r, c);
            const bool dry = !wet && land(r, c);
            if (!wet && !dry) continue;
            if (c + 1 < cols && (wet ? land(r, c + 1) : water(r, c + 1)))
                tiles.add(QPointF(c + 1, r), QPointF(c + 1, r + 1));
            if (r + 1 < rows && (wet ? land(r + 1, c) : water(r + 1, c)))
                tiles.add(QPointF(c, r + 1), QPointF(c + 1, r + 1));
        }
    }
    return tiles.take();
}

void GridScene::setBathymetryPalette(const QString& palette, const std::optional<double> minimum,
                                     const std::optional<double> maximum)
{
    const bool validRange = minimum && maximum && std::isfinite(*minimum) && std::isfinite(*maximum) &&
        *maximum > *minimum;
    const QString usable = palette.isEmpty() || PaletteReference::Validate(palette) ? palette : QString();
    const std::optional<double> low = validRange ? minimum : std::nullopt;
    const std::optional<double> high = validRange ? maximum : std::nullopt;
    if (usable == bathymetryPalette_ && low == bathymetryRangeMinimum_ && high == bathymetryRangeMaximum_) return;
    bathymetryPalette_ = usable;
    bathymetryRangeMinimum_ = low;
    bathymetryRangeMaximum_ = high;
    if (grid_ && grid_->isLoaded() && showBathymetry_) rebuildRaster();
}

void GridScene::setHybridOverlay(std::shared_ptr<const HybridOverlay> overlay)
{
    hybridOverlay_ = std::move(overlay);
    dgFieldImage_ = QImage();
    dgFieldImageKey_.clear();
    hybridMeshEdges_.clear();
    rebuildRaster();
}

void GridScene::buildHybridMeshEdges()
{
    if (!hybridMeshEdges_.isEmpty() || hybridOverlay_->triangles.isEmpty()) return;
    ++dgMeshEdgeBuilds_;
    // Each shared edge once, from the node pairs of the supplied triangles.
    std::vector<std::uint64_t> keys;
    keys.reserve(static_cast<std::size_t>(hybridOverlay_->triangles.size()) * 3U);
    for (const auto& triangle : hybridOverlay_->triangles) {
        for (int edge = 0; edge < 3; ++edge) {
            const auto a = static_cast<std::uint64_t>(triangle[static_cast<std::size_t>(edge)]);
            const auto b = static_cast<std::uint64_t>(triangle[static_cast<std::size_t>((edge + 1) % 3)]);
            keys.push_back((std::min(a, b) << 32U) | std::max(a, b));
        }
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    hybridMeshEdges_.reserve(static_cast<qsizetype>(keys.size()));
    for (const auto key : keys)
        hybridMeshEdges_.append(QLineF(hybridOverlay_->nodes.at(static_cast<qsizetype>(key >> 32U)),
                                       hybridOverlay_->nodes.at(static_cast<qsizetype>(key & 0xffffffffULL))));
}

void GridScene::setShowStrips(const bool show) { if (showStrips_ != show) { showStrips_ = show; refreshHybridOverlay(); } }
void GridScene::setShowDgMesh(const bool show) { if (showDgMesh_ != show) { showDgMesh_ = show; refreshHybridOverlay(); } }
void GridScene::setShowCellGrid(const bool show) { if (showCellGrid_ != show) { showCellGrid_ = show; refreshHybridOverlay(); } }
void GridScene::setShowDgField(const bool show)
{
    if (showDgField_ == show) return;
    showDgField_ = show;
    // The run's own raster is hidden in its DG lines while the native field shows.
    rebuildRaster();
}

void GridScene::setDgFieldPalette(const QString& palette, const double low, const double high)
{
    if (!PaletteReference::Validate(palette) || !std::isfinite(low) || !std::isfinite(high) || !(high > low)) return;
    if (palette == dgFieldPalette_ && low == dgFieldLow_ && high == dgFieldHigh_) return;
    dgFieldPalette_ = palette;
    dgFieldLow_ = low;
    dgFieldHigh_ = high;
    if (showDgField_) refreshHybridOverlay();
}

void GridScene::refreshHybridOverlay()
{
    if (rasterUpdateDepth_) {
        hybridRefreshPending_ = true;
        return;
    }
    stripSeamItems_.clear();
    dgMeshItems_.clear();
    cellGridItem_ = nullptr;
    for (QGraphicsItem* item : std::as_const(hybridItems_)) {
        removeItem(item);
        delete item;
    }
    hybridItems_.clear();
    renderHybridOverlay();
}

void GridScene::renderHybridOverlay()
{
    const auto& overlay = hybridOverlay_;
    if (!HybridOverlayMatchesTerrain(overlay.get(), grid_)) return;
    // Above every raster and its geometry, however many layers the view has,
    // unless the layer order of the view places the part elsewhere.
    double top = std::max(bathymetryZ_, overlayZ_);
    for (const auto& layer : workspaceRasterLayers_) top = std::max(top, layer.zValue + 0.5);
    const auto keep = [this, top](QGraphicsItem* item, const double z) {
        // Each part keeps its own drawing order (z - top tells which part).
        const double offset = z - top;
        const QString& role = offset < 2.0 ? MapOverlayRole::HybridField
            : offset < 3.5 ? MapOverlayRole::HybridGrid
            : offset < 4.25 ? MapOverlayRole::HybridMesh : MapOverlayRole::HybridLines;
        const double base = role == MapOverlayRole::HybridField ? top + 1.0
            : role == MapOverlayRole::HybridGrid ? top + 3.0
            : role == MapOverlayRole::HybridMesh ? top + 4.0 : top + 4.5;
        stackOverlay(item, role, base, z - base);
        hybridItems_.append(item);
    };

    // Bound descriptions use the exact same layer for the cutout and the
    // triangle colours. Standalone descriptions keep their own field palette.
    const auto* nativeLayer = showDgField_
        ? NativeDgRasterLayer(hybridOverlay_.get(), grid_, workspaceRasterLayers_) : nullptr;
    const QRectF bounds = overlay->meshBounds;
    const double scale = NativeDgImageScale(bounds);
    if (showDgField_ && (nativeLayer || overlay->runId.isEmpty()) &&
        !overlay->elementValues.empty() && scale > 0.0) {
        const QString& fieldPalette = nativeLayer ? nativeLayer->palette : dgFieldPalette_;
        const double fieldLow = nativeLayer ? nativeLayer->rangeMinimum.value_or(nativeLayer->frame->minVal) : dgFieldLow_;
        const double fieldHigh = nativeLayer ? nativeLayer->rangeMaximum.value_or(nativeLayer->frame->maxVal) : dgFieldHigh_;
        const QString key = QStringLiteral("%1|%2|%3").arg(fieldPalette).arg(fieldLow, 0, 'g', 17)
                                .arg(fieldHigh, 0, 'g', 17);
        if (dgFieldImage_.isNull() || dgFieldImageKey_ != key) {
            dgFieldImage_ = QImage(std::max(1, static_cast<int>(std::ceil(bounds.width() * scale))),
                                    std::max(1, static_cast<int>(std::ceil(bounds.height() * scale))),
                                   QImage::Format_ARGB32_Premultiplied);
            dgFieldImageKey_.clear();
        }
        if (!dgFieldImage_.isNull() && dgFieldImageKey_ != key) {
            dgFieldImage_.fill(Qt::transparent);
            QPainter painter(&dgFieldImage_);
            painter.setRenderHint(QPainter::Antialiasing, false);
            // Each element writes its own colour: with a translucent palette the
            // shared edges are not blended twice (no grid where the mesh is off).
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.scale(scale, scale);
            painter.translate(-bounds.topLeft());
            const ColorMapper mapper = LayerMapper(fieldPalette, fieldLow, fieldHigh);
            for (qsizetype i = 0; i < overlay->triangles.size(); ++i) {
                const double value = overlay->elementValues[static_cast<std::size_t>(i)];
                // Never wetted (exactly 0): no colour, as dry land in the rasters.
                if (!std::isfinite(value) || value == 0.0) continue;
                const QColor color = QColor::fromRgba(mapper.map(value));
                // A hairline of the same colour closes the gaps between neighbours.
                painter.setPen(QPen(color, 0));
                painter.setBrush(color);
                const auto& t = overlay->triangles.at(i);
                const QPointF points[3] = {overlay->nodes.at(t[0]), overlay->nodes.at(t[1]), overlay->nodes.at(t[2])};
                painter.drawPolygon(points, 3);
            }
            dgFieldImageKey_ = key;
        }
        if (!dgFieldImage_.isNull() && dgFieldImageKey_ == key) {
            auto* item = addPixmap(QPixmap::fromImage(dgFieldImage_));
            item->setPos(bounds.topLeft());
            item->setScale(1.0 / scale);
            item->setToolTip(tr("%1 on the unstructured mesh").arg(overlay->elementValueLabel));
            keep(item, top + 1.0);
        }
    }

    // MC cell lines outside the DG lines (drawn only when zoomed in).
    if (showCellGrid_) {
        QVector<QPair<int, int>> skip;
        for (const HybridStrip& strip : overlay->strips)
            if (strip.method == QStringLiteral("DG")) skip.push_back({strip.beginColumn, strip.endColumn});
        cellGridItem_ = new CellGridItem(overlay->rows, overlay->columns, std::move(skip), cellGridPen_);
        addItem(cellGridItem_);
        keep(cellGridItem_, top + 3.0);
    }

    // DG mesh edges in squares of 64 cells, bounded batches (see LineTiles).
    if (showDgMesh_) {
        buildHybridMeshEdges();
        LineTiles tiles(64.0, 4096);
        for (const QLineF& edge : std::as_const(hybridMeshEdges_)) tiles.add(edge.p1(), edge.p2());
        for (const QPainterPath& path : tiles.take()) {
            auto* item = addPath(path, dgMeshPen_);
            item->setToolTip(tr("Unstructured mesh: %1 triangles").arg(overlay->triangles.size()));
            dgMeshItems_.append(item);
            keep(item, top + 4.0);
        }
    }

    // The lines of the decomposition, every line numbered. No colour judges a
    // line: the method boundaries (MC|DG seams) are solid, MC|MC joins dashed.
    if (showStrips_) {
        const auto addSeam = [this, &keep, top, rows = overlay->rows](double x, bool dashed) {
            StripSeamItems seam{addLine(x, 0, x, rows), addLine(x, 0, x, rows), dashed};
            applyStripSeamPen(seam);
            keep(seam.casing, top + 4.5);
            keep(seam.line, top + 5.0);
            stripSeamItems_.append(seam);
        };
        for (qsizetype index = 0; index < overlay->strips.size(); ++index) {
            const HybridStrip& strip = overlay->strips.at(index);
            const bool dg = strip.method == QStringLiteral("DG");
            // The strip's own columns: borders and the MC grid cut agree, and
            // each DG strip is drawn on its own (the mesh shows where the nodes are).
            const double left = strip.beginColumn;
            const double right = strip.endColumn;
            if (dg) {
                addSeam(left, false);
                addSeam(right, false);
            } else if (index > 0 && overlay->strips.at(index - 1).method != QStringLiteral("DG")) {
                // A dark band under a light dash: readable over sea colours and over land.
                addSeam(left, true);
            }
            auto* label = new QGraphicsTextItem;
            label->setHtml(QStringLiteral("<span style=\"background-color:rgba(255,255,255,220);"
                                          "color:%1;font-weight:bold;\">&nbsp;%2&nbsp;%3&nbsp;</span>")
                               .arg(QStringLiteral("#202020"))
                               .arg(index + 1).arg(strip.method.toHtmlEscaped()));
            label->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
            label->setPos((left + right) / 2.0, 0.0);
            label->setToolTip(tr("Line %1: columns %2–%3, %4")
                                  .arg(index + 1).arg(strip.beginColumn).arg(strip.endColumn - 1)
                                  .arg(dg ? tr("discontinuous Galerkin (P2)") : tr("MacCormack")));
            addItem(label);
            keep(label, top + 6.0);
        }
    }
}

void GridScene::setOverlayPresentation(const bool visible, const double opacity,
                                       const double zValue)
{
    showOverlay_ = visible;
    overlayOpacity_ = std::clamp(opacity, 0.0, 1.0);
    overlayZ_ = zValue;
    rebuildRaster();
}

void GridScene::setSelectedRegion(const QRectF &rect) {
    if (selectionRectItem_) {
        removeItem(selectionRectItem_);
        delete selectionRectItem_;
        selectionRectItem_ = nullptr;
    }

    QPen pen(Qt::red, 2, Qt::SolidLine);
    selectionRectItem_ = addRect(rect, pen);

    const int Z_VALUE_FOR_SELECTION = 100;
    selectionRectItem_->setZValue(Z_VALUE_FOR_SELECTION);

    update();
}

void GridScene::clearSelectionRegion() {
    if (selectionRectItem_) {
        removeItem(selectionRectItem_);
    }
    delete selectionRectItem_;
    selectionRectItem_ = nullptr;
    update();
}

bool GridScene::hasSelectedRegion() const { return selectionRectItem_ != nullptr; }

QRectF GridScene::selectionRegion() const {
    if (selectionRectItem_) {
        return selectionRectItem_->rect();
    }
    return QRectF();
}

void GridScene::setCoastlineCells(const QVector<QPointF> &cells) {
    for (auto* item : coastlineCells_) {
        removeItem(item);
        delete item;
    }
    coastlineCells_.clear();

    if (cells.isEmpty()) {
        return;
    }

    QBrush brush(Qt::red);
    QPen pen(Qt::red, 1, Qt::SolidLine);
    pen.setCosmetic(true);

    for (const QPointF& cell : cells) {
        const qreal CELL_SIDE_SIZE = 1.0;
        QGraphicsRectItem* rect = addRect(cell.x(), cell.y(), CELL_SIDE_SIZE, CELL_SIDE_SIZE, pen, brush);

        const int Z_VALUE_FOR_COASTLINE = 99;
        rect->setZValue(Z_VALUE_FOR_COASTLINE);

        rect->setVisible(coastlineVisible_);

        coastlineCells_.append(rect);
    }

    update();
}

void GridScene::setCoastlineVisible(bool visible) {
    if (visible == coastlineVisible_) {
        return;
    }

    coastlineVisible_ = visible;

    for (auto* item : coastlineCells_) {
        item->setVisible(coastlineVisible_);
    }

    for (auto* item : coastlineLabelItems_) {
        item->setVisible(coastlineVisible_);
    }
}

void GridScene::setCoastlineLabels(const QMap<int, QPointF>& labels)
{
    for (auto* item : coastlineLabelItems_) {
        removeItem(item);
        delete item;
    }
    coastlineLabelItems_.clear();

    for (auto it = labels.begin(); it != labels.end(); ++it) {
        int id = it.key();
        QPointF pos = it.value();

        QGraphicsSimpleTextItem* textItem = new QGraphicsSimpleTextItem(QString::number(id));

        textItem->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
        textItem->setPos(pos.x(), pos.y());
        textItem->setBrush(Qt::white);
        textItem->setFont(QFont("Arial", 10, QFont::Bold));

        QGraphicsDropShadowEffect* shadow = new QGraphicsDropShadowEffect;
        shadow->setBlurRadius(3);
        shadow->setColor(Qt::black);
        shadow->setOffset(1, 1);

        textItem->setGraphicsEffect(shadow);
        textItem->setVisible(coastlineVisible_);

        const int Z_VALUE_FOR_COASTLINE_LABELS = 101;
        textItem->setZValue(Z_VALUE_FOR_COASTLINE_LABELS);

        addItem(textItem);
        coastlineLabelItems_.append(textItem);
    }
}
