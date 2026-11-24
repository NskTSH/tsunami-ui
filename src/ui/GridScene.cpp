#include "GridScene.h"
#include "GradientEditor.h"
#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/PreparedResultGeometry.h"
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
#include <QPainterPath>
#include <QPen>
#include <QFont>
#include <QSet>
#include <QString>
#include <algorithm>
#include <cmath>

namespace {

using Stops = std::vector<GradientStop>;

const Stops& PaletteStops(const QString& name)
{
    static const Stops ocean{
        {0.0, QColor(0, 0, 80)}, {0.3, QColor(0, 0, 200)},
        {0.5, QColor(0, 128, 255)}, {0.7, QColor(0, 200, 200)},
        {1.0, QColor(0, 255, 128)}};
    static const Stops terrain{
        {0.0, QColor(0, 100, 0)}, {0.3, QColor(34, 139, 34)},
        {0.5, QColor(160, 140, 80)}, {0.7, QColor(139, 90, 43)},
        {1.0, QColor(255, 255, 255)}};
    static const Stops diverging{
        {0.0, QColor(0, 0, 200)}, {0.5, QColor(255, 255, 255)},
        {1.0, QColor(200, 0, 0)}};
    static const Stops hot{
        {0.0, QColor(0, 0, 0)}, {0.33, QColor(200, 0, 0)},
        {0.66, QColor(255, 200, 0)}, {1.0, QColor(255, 255, 255)}};
    if (name == QStringLiteral("terrain")) return terrain;
    if (name == QStringLiteral("diverging")) return diverging;
    if (name == QStringLiteral("hot")) return hot;
    return ocean;
}

bool IsSupportedPalette(const QString& name)
{
    return name == QStringLiteral("ocean") ||
        name == QStringLiteral("terrain") ||
        name == QStringLiteral("diverging") ||
        name == QStringLiteral("hot");
}

QColor MapPaletteValue(const QString& palette, const double value,
                       const double minimum, const double maximum)
{
    const Stops& stops = PaletteStops(palette);
    double position = maximum > minimum
        ? (value - minimum) / (maximum - minimum) : 0.5;
    position = std::clamp(position, 0.0, 1.0);
    if (position <= stops.front().position) return stops.front().color;
    if (position >= stops.back().position) return stops.back().color;
    for (std::size_t index = 0; index + 1 < stops.size(); ++index) {
        const GradientStop& left = stops[index];
        const GradientStop& right = stops[index + 1];
        if (position < left.position || position > right.position) continue;
        const double fraction =
            (position - left.position) / (right.position - left.position);
        return QColor(
            static_cast<int>(left.color.red() +
                fraction * (right.color.red() - left.color.red())),
            static_cast<int>(left.color.green() +
                fraction * (right.color.green() - left.color.green())),
            static_cast<int>(left.color.blue() +
                fraction * (right.color.blue() - left.color.blue())));
    }
    return stops.back().color;
}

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
    : QGraphicsScene(parent)
{
    setBackgroundBrush(QColor(200, 220, 240)); // light blue while tiles load
}

void GridScene::setGridDataset(GridDataset* grid)
{
    grid_ = grid;
    if (grid_ && grid_->isLoaded())
        rebuildRaster();
}

void GridScene::setGradient(GradientEditor* gradient)
{
    gradient_ = gradient;
}

void GridScene::setTileProvider(TileProvider* provider)
{
    if (tileProvider_)
        disconnect(tileProvider_, nullptr, this, nullptr);
    tileProvider_ = provider;
    if (tileProvider_) {
        connect(tileProvider_, &TileProvider::tileReady,
                this, &GridScene::onTileReady);
    }
}

void GridScene::setParameterSet(ParameterSet* params)
{
    params_ = params;
}

void GridScene::rebuildRaster()
{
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

    clear();
    mapTileItems_.clear();
    selectionRectItem_ = nullptr;

    for (auto* item : coastlineCells_) {
        addItem(item);
    }

    for (auto* item : coastlineLabelItems_) {
        addItem(item);
    }

    // Document rasters carry immutable palette names and ranges, so they do
    // not depend on the legacy interactive GradientEditor.
    if (!gradient_ && !workspaceRasterMode_) return;

    bool hasGrid = grid_ && grid_->isLoaded();

    // Determine scene rect from grid or overlay
    if (hasGrid) {
        setSceneRect(0, 0, grid_->cols(), grid_->rows());
    } else if (workspaceRasterMode_ && !workspaceRasterLayers_.isEmpty()) {
        const auto& frame = workspaceRasterLayers_.front().frame;
        setSceneRect(0, 0, frame->cols, frame->rows);
    } else if (hasOverlay_ && overlayRows_ > 0 && overlayCols_ > 0) {
        setSceneRect(0, 0, overlayCols_, overlayRows_);
    } else {
        return;
    }

    // Layer 0: Request map tiles (non-blocking — tiles arrive via onTileReady)
    if (hasGrid && geographicMapTilesAllowed() && tileProvider_)
        requestMapTiles();

    // Layer 1: Bathymetry — only water cells (toggleable)
    if (hasGrid && showBathymetry_)
        renderBathymetryTiles();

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
        else if (hasGrid && params_) renderSubgridLines();
    }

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
}

void GridScene::renderBathymetryTiles()
{
    if (!grid_ || !gradient_) return;

    int rows = grid_->rows();
    int cols = grid_->cols();
    double minV = grid_->minValue();
    double maxV = grid_->maxValue();

    for (int ty = 0; ty < rows; ty += TILE_SIZE) {
        for (int tx = 0; tx < cols; tx += TILE_SIZE) {
            int tw = std::min(TILE_SIZE, cols - tx);
            int th = std::min(TILE_SIZE, rows - ty);

            QImage tile(tw, th, QImage::Format_ARGB32);
            tile.fill(Qt::transparent);

            for (int r = 0; r < th; ++r) {
                auto* line = reinterpret_cast<QRgb*>(tile.scanLine(r));
                for (int c = 0; c < tw; ++c) {
                    double v = grid_->value(ty + r, tx + c);
                    if (!grid_->isValidCell(ty + r, tx + c)) continue;
                    if (v <= 0.0) continue;

                    QColor color = gradient_->mapValue(v, minV, maxV);
                    line[c] = color.rgba();
                }
            }

            auto* item = addPixmap(QPixmap::fromImage(tile));
            item->setPos(tx, ty);
            item->setOpacity(bathymetryOpacity_);
            item->setZValue(bathymetryZ_);
        }
    }
}

bool GridScene::geographicMapTilesAllowed() const
{
    if (!grid_ || !grid_->isGeoreferenced() || !params_ ||
        params_->coordSystem() != CoordSystem::Spherical) return false;
    for (const auto& layer : workspaceRasterLayers_) {
        // Prepared geometry uses Cartesian easting/northing. Explicit result
        // CRS metadata must agree even if the current parameter editor does not.
        if (layer.geometry) return false;
        if (!layer.horizontalCrs.isEmpty() &&
            layer.horizontalCrs.compare(QStringLiteral("EPSG:4326"), Qt::CaseInsensitive) != 0 &&
            layer.horizontalCrs.compare(QStringLiteral("OGC:CRS84"), Qt::CaseInsensitive) != 0)
            return false;
    }
    return grid_->xllCorner() >= -180.0 &&
        grid_->xllCorner() + grid_->cols() * grid_->cellSize() <= 180.0 &&
        grid_->yllCorner() >= -90.0 &&
        grid_->yllCorner() + grid_->rows() * grid_->cellSize() <= 90.0;
}

void GridScene::requestMapTiles()
{
    if (!tileProvider_ || !geographicMapTilesAllowed())
        return;

    double lonMin = grid_->xllCorner();
    double lonMax = lonMin + grid_->cols() * grid_->cellSize();
    double latMin = grid_->yllCorner();
    double latMax = latMin + grid_->rows() * grid_->cellSize();

    double degreesPerPixel = grid_->cellSize();
    int zoom = static_cast<int>(std::log2(360.0 / (degreesPerPixel * 256.0)));
    zoom = std::clamp(zoom, 1, 18);
    currentZoom_ = zoom;

    auto [txMin, tyMin] = Reprojection::lonLatToTile(lonMin, latMax, zoom);
    auto [txMax, tyMax] = Reprojection::lonLatToTile(lonMax, latMin, zoom);

    for (int tileY = tyMin; tileY <= tyMax; ++tileY) {
        for (int tileX = txMin; tileX <= txMax; ++tileX) {
            QPixmap pix = tileProvider_->requestTile(zoom, tileX, tileY);
            if (!pix.isNull()) {
                // Tile was cached — place immediately
                placeMapTile(zoom, tileX, tileY, pix);
            }
            // Otherwise: tile download started, onTileReady will be called later
        }
    }
}

void GridScene::placeMapTile(int zoom, int tx, int ty, const QPixmap& pixmap)
{
    if (!geographicMapTilesAllowed()) return;

    TileKey key{zoom, tx, ty};
    if (mapTileItems_.contains(key)) return;

    double lonMin = grid_->xllCorner();
    double latMax = grid_->yllCorner() + grid_->rows() * grid_->cellSize();
    double cs = grid_->cellSize();

    auto [tLon, tLat] = Reprojection::tileToLonLat(tx, ty, zoom);
    auto [tLon2, tLat2] = Reprojection::tileToLonLat(tx + 1, ty + 1, zoom);

    double gxMin = (tLon - lonMin) / cs;
    double gyMin = (latMax - tLat) / cs;
    double gxMax = (tLon2 - lonMin) / cs;
    double gyMax = (latMax - tLat2) / cs;

    // +1 pixel overlap to eliminate seam lines between tiles
    int w = std::max(1, static_cast<int>(std::ceil(gxMax - gxMin))) + 1;
    int h = std::max(1, static_cast<int>(std::ceil(gyMax - gyMin))) + 1;

    QPixmap scaled = pixmap.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    auto* item = addPixmap(scaled);
    item->setPos(gxMin, gyMin);
    item->setZValue(0);

    mapTileItems_[key] = item;
}

void GridScene::onTileReady(int zoom, int tx, int ty, const QPixmap& pixmap)
{
    // A tile just downloaded — add it incrementally, no full rebuild
    if (zoom == currentZoom_)
        placeMapTile(zoom, tx, ty, pixmap);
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
    item->setZValue(10);
}

void GridScene::renderSubgridLines()
{
    if (!params_ || !grid_) return;

    int numSub = params_->numSubgrids();
    if (numSub <= 0) return;

    int rows = grid_->rows();
    int cols = grid_->cols();
    QPen pen(subgridColor_, 0);
    pen.setStyle(Qt::DashLine);

    int bandHeight = rows / numSub;
    for (int i = 1; i < numSub; ++i) {
        int y = i * bandHeight;
        auto* line = addLine(0, y, cols, y, pen);
        line->setZValue(20);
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
    QPen pen(subgridColor_, 0);
    pen.setCosmetic(true);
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
            auto* item = addPath(path, pen);
            item->setZValue(geometryZ);
            item->setOpacity(layer.opacity);
            item->setData(0, QStringLiteral("prepared-result-geometry"));
            item->setToolTip(layer.geometry->triangleCount() > 0
                ? tr("Computed DG mesh: %1 triangles. Field shown as %2.")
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
}

void GridScene::clearOverlay()
{
    hasOverlay_ = false;
    overlayImage_ = QImage();
    overlayData_.clear();
    overlayRows_ = 0;
    overlayCols_ = 0;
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
        if (!IsSupportedPalette(layer.palette)) {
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

    for (int r = 0; r < overlayRows_; ++r) {
        auto* line = reinterpret_cast<QRgb*>(overlayImage_.scanLine(r));
        for (int c = 0; c < overlayCols_; ++c) {
            double v = overlayData_[r * overlayCols_ + c];
            if (!std::isfinite(v)) continue;
            QColor color = gradient_->mapValue(v, overlayMin_, overlayMax_);
            color.setAlpha(alpha);
            line[c] = color.rgba();
        }
    }

    auto* item = addPixmap(QPixmap::fromImage(overlayImage_));
    item->setPos(0, 0);
    item->setOpacity(overlayOpacity_);
    item->setZValue(overlayZ_);
}

void GridScene::renderWorkspaceRasterLayers()
{
    for (const WorkspaceRasterLayerPresentation& layer : workspaceRasterLayers_) {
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
        if (!cachedFrame || cachedFrame.get() != layer.frame.get() ||
            cached.palette != layer.palette || cached.minimum != minimum ||
            cached.maximum != maximum || cached.zeroIsTransparent != layer.zeroIsTransparent ||
            masksChanged || cached.image.isNull()) {
            cached.frame = layer.frame;
            cached.palette = layer.palette;
            cached.minimum = minimum;
            cached.maximum = maximum;
            cached.zeroIsTransparent = layer.zeroIsTransparent;
            cached.supportMasks.clear();
            for (const auto& mask : layer.supportMasks) cached.supportMasks.push_back(mask);
            cached.image = QImage(
                layer.frame->cols, layer.frame->rows, QImage::Format_ARGB32);
            cached.image.fill(Qt::transparent);
            for (int row = 0; row < layer.frame->rows; ++row) {
                auto* pixels = reinterpret_cast<QRgb*>(cached.image.scanLine(row));
                for (int column = 0; column < layer.frame->cols; ++column) {
                    const std::size_t sample =
                        static_cast<std::size_t>(row) *
                        static_cast<std::size_t>(layer.frame->cols) +
                        static_cast<std::size_t>(column);
                    if (std::any_of(layer.supportMasks.cbegin(), layer.supportMasks.cend(),
                            [sample](const auto& mask) { return mask->values[sample] != 1.0; })) continue;
                    const double value = layer.frame->values[sample];
                    if (!std::isfinite(value) || (layer.zeroIsTransparent && value == 0.0)) continue;
                    pixels[column] = MapPaletteValue(
                        layer.palette, value, minimum, maximum).rgba();
                }
            }
        }
        auto* item = new CompositionPixmapItem(
            QPixmap::fromImage(cached.image), CompositionMode(layer.blendMode));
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
    showBathymetry_ = show;
    rebuildRaster();
}
void GridScene::setShowComputationMask(bool show) { showMask_ = show; rebuildRaster(); }
void GridScene::setShowSubgridLines(bool show) { showSubgrids_ = show; rebuildRaster(); }
void GridScene::setShowSources(bool show) { showSources_ = show; rebuildRaster(); }
void GridScene::setShowBathIsolines(bool show) { showBathIso_ = show; rebuildRaster(); }
void GridScene::setShowOverlayIsolines(bool show) { showOverlayIso_ = show; rebuildRaster(); }

void GridScene::setBathymetryPresentation(const bool visible, const double opacity,
                                          const double zValue)
{
    showBathymetry_ = visible;
    bathymetryOpacity_ = std::clamp(opacity, 0.0, 1.0);
    bathymetryZ_ = zValue;
    rebuildRaster();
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
