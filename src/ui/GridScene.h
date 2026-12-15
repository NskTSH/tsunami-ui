#pragma once

#include <QGraphicsScene>
#include <QGraphicsPixmapItem>
#include <QImage>
#include <QPixmap>
#include <QHash>
#include <QMap>
#include <QPainterPath>
#include <QPen>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVector>
#include <array>
#include <memory>
#include <optional>
#include <vector>

#include "geo/TileProvider.h"
#include "model/ResultDataset.h"

class CellGridItem;
class GridDataset;
class GradientEditor;
class ParameterSet;

struct WorkspaceRasterLayerPresentation
{
    QString id;
    std::shared_ptr<const FrameData> frame;
    std::shared_ptr<const PreparedResultGeometry> geometry;
    QString horizontalCrs;
    // Only masks give zero the meaning "not selected". Physical zero is data.
    bool zeroIsTransparent = false;
    // All masks must be 1. A null entry is an in-flight dependency: retain
    // available frames but do not draw until the complete support is loaded.
    QVector<std::shared_ptr<const FrameData>> supportMasks;
    double opacity = 1.0;
    QString palette = QStringLiteral("ocean");
    std::optional<double> rangeMinimum;
    std::optional<double> rangeMaximum;
    QString blendMode = QStringLiteral("normal");
    // The result run, used with datasetId to bind the native DG field.
    QString runId;
    double zValue = 5.0;
    // The exact result dataset ID, including the individual frame in a series.
    QString datasetId;

    bool operator==(const WorkspaceRasterLayerPresentation&) const = default;
};

// A combined (hybrid) computation drawn over the map: the decomposition of the
// domain into lines (strips of columns), each computed by its own method, and
// the native triangular mesh of the DG lines with an optional per-element field.
// Coordinates are scene units (column, row) of the open raster.
struct HybridStrip
{
    int beginColumn = 0;   // inclusive
    int endColumn = 0;     // exclusive
    QString method;        // "MC" or "DG"
};

struct HybridOverlay
{
    QString title;
    int rows = 0;
    int columns = 0;
    QVector<HybridStrip> strips;
    QVector<QPointF> nodes;
    QVector<std::array<int, 3>> triangles;
    // One value per triangle (NaN - none); empty when the run saved none.
    std::vector<double> elementValues;
    QString elementValueLabel;
    // The result run whose DG lines the native field replaces; empty - none.
    QString runId;
    double elementValueMinimum = 0.0;
    double elementValueMaximum = 0.0;
    // Scene extent of the DG lines, for the native-field image.
    QRectF meshBounds;
    // xllcorner, yllcorner, cellsize of the raster it belongs to, if declared.
    std::optional<std::array<double, 3>> georeference;
    // Dataset identity (the value label is display text).
    QString elementValueDatasetId = QStringLiteral("state_eta_max");
};

// QGraphicsScene with tiled raster rendering of bathymetry
class GridScene : public QGraphicsScene
{
    Q_OBJECT

public:
    explicit GridScene(QObject* parent = nullptr);

    void setGridDataset(GridDataset* grid);
    void setGradient(GradientEditor* gradient);
    void setTileProvider(TileProvider* provider);
    // Report the viewport in raster scene coordinates after camera or size
    // changes. The scale includes the viewport's device pixel ratio. Tile
    // loading is debounced; before the first call the full raster is used.
    void setVisibleArea(const QRectF& visibleSceneRect, double devicePixelsPerSceneUnit);
    void setParameterSet(ParameterSet* params);

    // Selection region
    void setSelectedRegion(const QRectF &rect);
    void clearSelectionRegion();
    bool hasSelectedRegion() const;
    QRectF selectionRegion() const;
    void setCoastlineCells(const QVector<QPointF>& cells);
    void setCoastlineVisible(bool visible);
    void setCoastlineLabels(const QMap<int, QPointF>& labels);

    // Rebuild the raster image from grid data + gradient
    void rebuildRaster();
    quint64 rasterRebuilds() const { return rasterRebuilds_; }

    // Apply related layer changes before placing the scene items once.
    class RasterUpdate final
    {
    public:
        explicit RasterUpdate(GridScene& scene);
        ~RasterUpdate();
        RasterUpdate(const RasterUpdate&) = delete;
        RasterUpdate& operator=(const RasterUpdate&) = delete;
        void finish();

    private:
        GridScene* scene_;
    };

    // Overlay toggles
    void setShowBathymetry(bool show);
    bool showBathymetry() const { return showBathymetry_; }
    quint64 bathymetryColourPasses() const { return bathymetryColourPasses_; }
    void setShowComputationMask(bool show);
    void setShowSubgridLines(bool show);
    void setShowSources(bool show);
    void setShowBathIsolines(bool show);
    bool showBathIsolines() const { return showBathIso_; }
    void setShowOverlayIsolines(bool show);
    void setBathymetryPresentation(bool visible, double opacity, double zValue);
    // The palette (PaletteReference) and scale of the document bathymetry
    // layer; an empty palette keeps the legacy shared legend.
    void setBathymetryPalette(const QString& palette, std::optional<double> minimum = std::nullopt,
                              std::optional<double> maximum = std::nullopt);
    void setOverlayPresentation(bool visible, double opacity, double zValue);
    // The water/land boundary of the open terrain, drawn over the result fields.
    void setShowShoreline(bool show);
    // Where each map overlay (MapOverlayRole) is drawn among the layers of the
    // view: its z value. A role not named keeps its place above every raster.
    void setOverlayOrder(const QHash<QString, double>& order);
    bool showShoreline() const { return showShoreline_; }

    // Combined MC/DG computation overlay and its toggles.
    void setHybridOverlay(std::shared_ptr<const HybridOverlay> overlay);
    std::shared_ptr<const HybridOverlay> hybridOverlay() const { return hybridOverlay_; }
    void setShowStrips(bool show);
    void setShowDgMesh(bool show);
    void setShowCellGrid(bool show);
    // The DG field on its own triangles, coloured with `palette` on low..high.
    void setShowDgField(bool show);
    void setDgFieldPalette(const QString& palette, double low, double high);
    bool showStrips() const { return showStrips_; }
    bool showDgMesh() const { return showDgMesh_; }
    quint64 dgMeshEdgeBuilds() const { return dgMeshEdgeBuilds_; }
    bool showCellGrid() const { return showCellGrid_; }
    bool showDgField() const { return showDgField_; }

    // Isoline levels — separate sets for bathymetry and overlay
    void setBathIsolineLevels(const std::vector<double>& levels);
    void setOverlayIsolineLevels(const std::vector<double>& levels);
    void setBathIsolineColor(const QColor& color) { bathIsoColor_ = color; rebuildRaster(); }
    void setOverlayIsolineColor(const QColor& color) { overlayIsoColor_ = color; rebuildRaster(); }

    void autoComputeBathIsolineLevels(int count);
    void autoComputeOverlayIsolineLevels(int count);

    // Line widths are positive cosmetic widths in device pixels.
    void setSubgridColor(const QColor& color);
    QColor subgridColor() const { return subgridPen_.color(); }
    void setSubgridWidth(double width);
    double subgridWidth() const { return subgridPen_.widthF(); }
    void setStripSeamColor(const QColor& color);
    QColor stripSeamColor() const { return stripSeamPen_.color(); }
    void setStripSeamWidth(double width);
    double stripSeamWidth() const { return stripSeamPen_.widthF(); }
    void setDgMeshColor(const QColor& color);
    QColor dgMeshColor() const { return dgMeshPen_.color(); }
    void setDgMeshWidth(double width);
    double dgMeshWidth() const { return dgMeshPen_.widthF(); }
    void setCellGridColor(const QColor& color);
    QColor cellGridColor() const { return cellGridPen_.color(); }
    void setCellGridWidth(double width);
    double cellGridWidth() const { return cellGridPen_.widthF(); }
    void setShorelineColor(const QColor& color);
    QColor shorelineColor() const { return shorelinePen_.color(); }
    void setShorelineWidth(double width);
    double shorelineWidth() const { return shorelinePen_.widthF(); }

    // Set overlay on grid (e.g., eta frame from animation)
    void setOverlayData(const std::vector<double>& data, int rows, int cols,
                        double minVal, double maxVal);
    void clearOverlay();

    // Transactionally replace the visible result/time-frame stack for one
    // workspace view. Frame storage is shared by Project; only palette images
    // are cached per window because presentation is deliberately view-local.
    bool setWorkspaceRasterLayers(
        const QVector<WorkspaceRasterLayerPresentation>& layers,
        QString* error = nullptr);
    void clearWorkspaceRasterLayers();
    int workspaceRasterLayerCount() const { return workspaceRasterLayers_.size(); }

    // Get value at grid position (bathymetry)
    double valueAt(int row, int col) const;
    // Get overlay value at grid position (wave height etc.)
    double overlayValueAt(int row, int col) const;
    bool hasOverlayData() const { return hasOverlay_; }

public slots:
    void onTileReady(int zoom, int tx, int ty, const QPixmap& pixmap);

signals:
    void rasterRebuilt();
    void shorelineGeometryBuilt();

private:
    int rasterUpdateDepth_ = 0;
    bool rasterUpdatePending_ = false;
    bool hybridRefreshPending_ = false;
    quint64 rasterRebuilds_ = 0;

    using TileKey = TileProvider::TileKey;
    struct TileRange {
        int zoom = 0, left = 0, top = 0, right = -1, bottom = -1;
        bool operator==(const TileRange&) const = default;
        qint64 count() const;
        bool contains(const TileKey& key) const;
        bool intersects(const TileKey& key) const;
    };

    void renderBathymetryTiles();
    TileRange visibleTileRange() const;
    void requestMapTiles();
    void clearMapTiles();
    void pruneMapTiles(const TileRange& range);
    void placeMapTile(const TileKey& key, const QPixmap& pixmap);
    double mapLayerZ() const;
    void updateMapAttribution();
    bool geographicMapTilesAllowed() const;
    void renderComputationMask();
    void renderSubgridLines();
    void renderPreparedGeometry();
    void renderSourceEllipses();
    void renderOverlay();
    void renderWorkspaceRasterLayers();
    void renderHybridOverlay();
    void renderShoreline();
    QVector<QPainterPath> buildShorelinePaths() const;
    // Tags an overlay part with its role and places it in the drawing order.
    void stackOverlay(QGraphicsItem* item, const QString& role, double fallback, double offset = 0.0);
    static constexpr int OverlayRoleKey = 11;
    static constexpr int OverlayFallbackKey = 12;
    static constexpr int OverlayOffsetKey = 13;
    QHash<QString, double> overlayOrder_;
    void renderIsolines(const std::vector<double>& levels, const QColor& color,
                        bool useOverlay, double zValue);

    struct StripSeamItems {
        QGraphicsLineItem* casing;
        QGraphicsLineItem* line;
        bool dashed;
    };
    void applySubgridPen();
    void applyStripSeamPen(const StripSeamItems& seam);

    GridDataset* grid_ = nullptr;
    GradientEditor* gradient_ = nullptr;
    QPointer<TileProvider> tileProvider_;
    ParameterSet* params_ = nullptr;
    QGraphicsRectItem* selectionRectItem_ = nullptr;

    QVector<QGraphicsRectItem*> coastlineCells_;
    bool coastlineVisible_ = true;
    QVector<QGraphicsSimpleTextItem*> coastlineLabelItems_;

    QImage overlayImage_;
    bool hasOverlay_ = false;
    std::vector<double> overlayData_;
    int overlayRows_ = 0;
    int overlayCols_ = 0;
    double overlayMin_ = 0, overlayMax_ = 0;

    struct CachedWorkspaceImage {
        std::weak_ptr<const FrameData> frame;
        QString palette;
        double minimum = 0.0;
        double maximum = 0.0;
        bool zeroIsTransparent = false;
        QVector<std::weak_ptr<const FrameData>> supportMasks;
        std::weak_ptr<const std::vector<std::vector<double>>> terrain;
        QString nativeStrips;
        QPixmap pixmap;
    };
    bool workspaceRasterMode_ = false;
    QVector<WorkspaceRasterLayerPresentation> workspaceRasterLayers_;
    QHash<QString, CachedWorkspaceImage> workspaceImageCache_;

    bool showBathymetry_ = true;
    bool showMask_ = false;
    bool showSubgrids_ = false;
    bool showSources_ = true;
    bool showBathIso_ = false;
    bool showOverlayIso_ = false;
    bool showOverlay_ = true;
    double bathymetryOpacity_ = 1.0;
    double overlayOpacity_ = 1.0;
    double bathymetryZ_ = 1.0;
    double overlayZ_ = 5.0;
    bool showShoreline_ = true;
    QString bathymetryPalette_;
    std::optional<double> bathymetryRangeMinimum_;
    std::optional<double> bathymetryRangeMaximum_;
    // Each map keeps its current tiles alive. Other maps with the same terrain,
    // palette and scale can attach the same pixmaps to their own scene items.
    struct BathymetryTiles
    {
        QString palette;
        double minimum = 0.0;
        double maximum = 0.0;
        struct Tile { QPoint at; QPixmap water; QPixmap land; };
        QVector<Tile> tiles;
    };
    using TerrainRows = std::vector<std::vector<double>>;
    struct TerrainRenderCache
    {
        std::weak_ptr<const TerrainRows> data;
        QList<std::weak_ptr<const BathymetryTiles>> tileSets;
        std::optional<QVector<QPainterPath>> shoreline;
    };
    void useTerrainCache(const std::shared_ptr<const TerrainRows>& data);
    std::shared_ptr<TerrainRenderCache> terrainCache_;
    std::shared_ptr<const BathymetryTiles> bathymetryTileCache_;
    quint64 bathymetryColourPasses_ = 0;

    std::shared_ptr<const HybridOverlay> hybridOverlay_;
    bool showStrips_ = true;
    bool showDgMesh_ = false;
    bool showCellGrid_ = false;
    bool showDgField_ = true;
    QString dgFieldPalette_ = QStringLiteral("hot_r");
    double dgFieldLow_ = 0.0;
    double dgFieldHigh_ = 1.0;
    // The native field image is costly; kept until the overlay or palette change.
    QImage dgFieldImage_;
    QString dgFieldImageKey_;
    QVector<QLineF> hybridMeshEdges_;
    void buildHybridMeshEdges();
    quint64 dgMeshEdgeBuilds_ = 0;
    QList<QGraphicsItem*> hybridItems_;
    void refreshHybridOverlay();
    std::vector<double> bathIsoLevels_;
    std::vector<double> overlayIsoLevels_;
    QColor bathIsoColor_ = QColor(40, 40, 40);
    QColor overlayIsoColor_ = QColor(200, 0, 0);
    QPen subgridPen_;
    QPen stripSeamPen_;
    QPen dgMeshPen_;
    QPen cellGridPen_;
    QPen shorelinePen_;
    QList<QGraphicsLineItem*> subgridItems_;
    QList<QGraphicsPathItem*> preparedGeometryItems_;
    QList<StripSeamItems> stripSeamItems_;
    QList<QGraphicsPathItem*> dgMeshItems_;
    CellGridItem* cellGridItem_ = nullptr;
    QList<QGraphicsPathItem*> shorelineItems_;
    int isolineLabelInterval_ = 50;

    // Keep map items together so raster rebuilds preserve loaded basemap tiles.
    QGraphicsRectItem* mapTileRoot_ = nullptr;
    QGraphicsTextItem* mapAttribution_ = nullptr;
    QMap<TileKey, QGraphicsPixmapItem*> mapTileItems_;
    QList<TileKey> awaitingMapTiles_;
    std::optional<TileRange> appliedTileRange_;
    std::optional<std::array<double, 5>> mapRegistration_;
    std::optional<QRectF> visibleSceneRect_;
    double devicePixelsPerSceneUnit_ = 1.0;
    QTimer mapTileTimer_;

    static constexpr int TILE_SIZE = 256;
};
