#pragma once

#include <QWidget>
#include <QColor>
#include <QFuture>
#include <QHash>
#include <QJsonObject>
#include <QPointF>
#include <QPointer>
#include <QPolygonF>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

#include "model/ResultDataset.h"
#include "ui/LayerPropertiesWidget.h"

class QGraphicsView;
class QAction;
class QMouseEvent;
class QLabel;
class QCheckBox;
class QComboBox;
class QFrame;
class QPushButton;
class QTimer;
class QSplitter;
class QTreeWidget;
class QTreeWidgetItem;
class GridScene;
class GradientEditor;
class LayerPropertiesWidget;
class MapLegend;
class MapToolBox;
class GridDataset;
class ParameterSet;
class TileProvider;
class AnimationPlayer;
class ProfileTool;
class CoastHistogramTool;
class MarigramTool;
class Project;
class WorkspaceMapTools;
class BuildingMapTools;
class DomainMapTools;
struct WorkspaceLayerState;

class GridViewerWidget : public QWidget
{
    Q_OBJECT

public:
    explicit GridViewerWidget(QWidget* parent = nullptr);
    ~GridViewerWidget() override;

    // Stops every background task that reads the ResultDataset and waits for
    // them to unwind. Must be called before whatever owns that dataset goes
    // away, otherwise a worker keeps reading a destroyed object.
    void cancelBackgroundWork();

    // Drops the histogram's scale authority and re-arms the scan against the
    // result set now loaded. Call after replacing what results_ points at, or
    // after loading new frames into it.
    void onResultSourceChanged();

    // Pushes the first indexed frame into the overlay and the analysis tools, so
    // they show the result set that is actually loaded rather than the previous
    // one. Returns false when nothing is indexed.
    bool showFirstResultFrame();

    void setGridDataset(GridDataset* grid, const QString& filename = {}, bool fitCamera = true);
    void fitTerrainInView();
    void setResultDataset(ResultDataset* results);
    void setParameterSet(ParameterSet* params, const QString& filename = {});
    void setTileProvider(TileProvider* provider);

    GridScene* scene() const { return scene_; }
    GradientEditor* gradientEditor() const { return gradient_; }
    AnimationPlayer* animationPlayer() const { return animPlayer_; }
    ProfileTool* profileTool() const { return profileTool_; }
    CoastHistogramTool* coastTool() const { return coastTool_; }
    MarigramTool* marigramTool() const;
    WorkspaceMapTools* mapTools() const { return mapTools_; }
    BuildingMapTools* buildingMapTools() const { return buildingMapTools_; }
    DomainMapTools* domainMapTools() const { return domainMapTools_; }
    bool terrainEditingPresentation() const;
    void setTerrainEditingPresentation(bool allowed);
    void setBuildingMapStatus(const QString& text);
    std::shared_ptr<FrameData> activeFrame() const { return activeFrame_; }
    // Layer tree is hosted by MainWindow in a dock; expose it for re-parenting.
    QTreeWidget* layerTreeWidget() const { return layerTree_; }
    // The property grid of the layer selected in the tree (hosted under it).
    LayerPropertiesWidget* layerPropertiesWidget() const { return layerProperties_; }
    // The layer shown in the property grid (object tree / layer list selection).
    void inspectLayer(const QString& layerId);
    QString inspectedLayerId() const { return inspectedLayerId_; }

    // What the map overlay layers of this window ask for (MainWindow reads the
    // view's MapOverlay layers and the terrain layer style).
    struct MapOverlayPresentation
    {
        bool shoreline = false;
        bool sources = false;
        bool mask = false;
        bool grid = false;
        QJsonObject shorelineStyle;
        QJsonObject gridStyle;
        QJsonObject bathymetryStyle;
        // The computational mesh description shown (empty - none) and its parts.
        QString hybridPath;
        QString hybridTitle;
        QString hybridGroupId;
        bool lines = false;
        bool field = false;
        bool mesh = false;
        bool cells = false;
        QJsonObject linesStyle;
        QJsonObject meshStyle;
        QJsonObject cellsStyle;
        // The drawing order (z) of each overlay among the layers of the view.
        QHash<QString, double> order;
    };
    // False with the reason when the computational mesh cannot be shown.
    bool presentMapOverlays(const MapOverlayPresentation& overlays, QString* error = nullptr);
    QString hybridOverlayPath() const { return hybridOverlayPath_; }
    // The colour and width a line overlay (MapOverlayRole) has by default.
    std::pair<QColor, double> defaultLineStyle(const QString& role) const;

    // Legends drawn over the map, one per corner (a later request in the same
    // corner - a layer drawn above - wins). Switched on per layer (its style).
    struct LegendRequest
    {
        QString layerId;
        QString title;
        QString unit;
        QString palette;
        double minimum = 0.0;
        double maximum = 1.0;
        QString corner;   // WorkspaceLayerStyle::LegendCorner value; empty = bottom right
    };
    void presentLegends(const QVector<LegendRequest>& legends);
    // The legend shown in a corner, if any (tests).
    MapLegend* legendAt(const QString& corner) const { return legends_.value(corner); }

    // File > Open Result Package... (a run folder with run_manifest.json, added as
    // document layers) and File > Open Result File... (one text matrix shown as
    // an unsaved preview).
    void openResultPackageDialog();
    void openResultFileDialog();

    QPointF viewCenter() const;
    double viewZoom() const;
    void restoreView(const QPointF& center, double zoom);
    // Records a camera still settling after the wheel or a drag (before a save).
    void flushCamera();
    void bindWorkspace(Project* project, const QString& viewId);
    bool selectWorkspaceResult(const QString& layerId, const QString& datasetId = {},
                               QString* error = nullptr);
    // A view-local, unsaved preview; package data and persisted selection stay intact.
    bool openStandaloneResult(const QString& path, QString* error = nullptr);
    quint64 prepareWorkspaceResultPresentation(const QString& layerId, ResultDataset* dataset,
                                                const QString& datasetId);
    bool acceptWorkspaceResultPresentation(const QString& layerId, ResultDataset* dataset,
                                            const QString& datasetId, quint64 generation);
    bool presentWorkspaceResult(const QString& layerId, ResultDataset* dataset,
                                const QString& datasetId,
                                const std::shared_ptr<FrameData>& frame,
                                const WorkspaceLayerState& state, quint64 generation = 0);
    void clearWorkspaceResult();
    void presentWorkspaceResultLoading(const QString& layerId, ResultDataset* dataset,
                                       const QString& datasetId, quint64 generation = 0);
    QString activeResultLayerId() const { return activeResultLayerId_; }
    QString activeDatasetId() const { return activeDatasetId_; }
    QString activeResultDescription() const { return activeResultDescription_; }
    ResultDataset* activeResultDataset() const { return activeResults_; }

    // Show overlay frame (from animation)
    void setOverlayData(const std::vector<double>& values, int rows, int cols,
                        double minVal, double maxVal);
    void clearOverlay();
    void clearResults();

    // The palette window for a document layer (empty - the selected result, or
    // the legend of a standalone preview).
    void openPaletteWindow(const QString& layerId = {});
    // Without a selected result the legend shows the bathymetry layer's palette.
    void showBathymetryLegend(const QString& palette, std::optional<double> minimum,
                              std::optional<double> maximum);
    // Computational mesh (lines, unstructured mesh, structured grid, field),
    // shown as layers of the "Map overlays" group; File > Open Computational Mesh...
    bool loadHybridOverlay(const QString& path, QString* error = nullptr);
    void openHybridOverlayDialog();
    void removeHybridOverlay();

    // The model section of the map toolbox follows the workflow step.
    enum class MapToolGroup { Analysis, Domain, Buildings };
    void setToolGroup(MapToolGroup group);
    MapToolGroup toolGroup() const { return toolGroup_; }
    // Every map has navigation and analysis. Model tools belong to the main map.
    void setStepToolsAvailable(bool available);

    // Dynamic layer tree management
    void addBathymetryLayer(const QString& filename);
    void removeBathymetryLayer();
    void addResultLayer(const QString& filename);
    void removeResultLayer();
    void addParameterLayer(const QString& filename);
    void removeParameterLayer();

signals:
    void cellHovered(int row, int col, double value);
    void gridClearRequested();
    void resultsClearRequested();
    void workspacePresentationRequested();
    void resultPackageOpenRequested(const QString& path, const QString& runId);
    // The camera of the map once it has settled (recorded in the project).
    void cameraChanged(const QPointF& center, double zoom);
    // Every step while the map is dragged or zoomed (synchronized maps follow).
    void cameraMoving(const QPointF& center, double zoom);
    void terrainContextChanged();
    void coastAnalysisRequested();
    void prepareBuildingInteractionChange(bool* allowed);
    void prepareDomainInteractionChange(bool* allowed);
    // The property grid moved to another layer (a new result selection).
    void inspectedLayerChanged(const QString& layerId);
    // An unsaved preview file shown in this window (empty - closed).
    void previewChanged(const QString& title);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setupUI();
    // Tells the scene what the map shows (OSM tiles at the matching zoom).
    void reportMapViewport();
    // Sends the settled camera now (the movement has ended).
    void commitCamera();
    void setupToolbar();
    void setupToolHint();
    void refreshToolHint();
    void placeToolHint();
    // Pan is the plain cursor (drag moves the map); InfoCursor also labels the
    // cell under the pointer.
    enum class CanvasTool { Pan, InfoCursor, ZoomRectangle, CoastPolygon, Measure, Marigram };
    void updateInfoCursor(QPointF scenePos, bool inside);
    // A drawing tool (zoom box, polygon, measure) rather than one of the cursors.
    bool drawingCanvasTool() const { return canvasTool_ != CanvasTool::Pan && canvasTool_ != CanvasTool::InfoCursor; }
    void activateCanvasTool(CanvasTool tool);
    void setCanvasTool(CanvasTool tool);
    void syncToolState();
    void refreshMarigramSource();
    bool domainToolActive() const;
    bool buildingToolActive() const;
    void cancelActiveTool();
    void finishCanvasTool();
    bool handleCanvasMouse(QMouseEvent* event);
    // Drags a vertex of the coast polygon with the cursor tools.
    bool dragCoastVertex(QMouseEvent* event);
    int coastVertexAt(const QPointF& viewPosition) const;
    void updateAnalysisOutlines();
    QString measurementText() const;
    QString terrainCoordinateReference() const;
    void setResultContext(const QString& text, const QString& explanation = {});
    void setupLayerTree();
    void updateStatusLabel(QPointF scenePos);
    void onFrameChanged(int timestep, quint64 generation = 0);
    bool selectWorkspaceResultInternal(const QString& layerId, const QString& datasetId,
                                        QString* error, bool playback);
    void onLayerTreeContextMenu(QPoint pos);
    void onLayerItemChanged(QTreeWidgetItem* item, int column);
    void onLayerItemDoubleClicked(QTreeWidgetItem* item, int column);
    void syncWorkspaceLayerTree();
    void parkLegacyItems();
    void rehostLegacyItems();
    void persistWorkspaceLayerOrder();

    void clearSelection();
    void startRegionScan();
    void removeBathymetryLayerItem();
    void removeResultLayerItem();

    QIcon colorIcon(const QColor& c) const;
    std::optional<WorkspaceLayerState> workspaceLayerState(const QString& layerId) const;
    QString paletteTargetLayerId() const;
    void setupHybridActions();

    QGraphicsView* view_ = nullptr;
    GridScene* scene_ = nullptr;
    GradientEditor* gradient_ = nullptr;
    MapToolBox* toolBox_ = nullptr;
    QAction* panAction_ = nullptr;
    QAction* infoCursorAction_ = nullptr;
    QAction* zoomRectangleAction_ = nullptr;
    QAction* measureAction_ = nullptr;
    QAction* marigramAction_ = nullptr;
    QAction* computationalMeshAction_ = nullptr;
    QAction* hybridStripsAction_ = nullptr;
    QAction* hybridMeshAction_ = nullptr;
    QAction* hybridGridAction_ = nullptr;
    QAction* hybridFieldAction_ = nullptr;
    QAction* regionAction_ = nullptr;
    QFrame* toolHint_ = nullptr;
    QLabel* toolHintText_ = nullptr;
    QPushButton* toolHintFinish_ = nullptr;
    QPushButton* toolHintRemove_ = nullptr;
    QPushButton* toolHintCancel_ = nullptr;
    QTimer* toolHintTimer_ = nullptr;
    QTimer* cameraSettleTimer_ = nullptr;
    QString dismissedToolHint_;
    MapToolGroup toolGroup_ = MapToolGroup::Analysis;
    bool stepToolsAvailable_ = true;
    QLabel* coordLabel_ = nullptr;
    QLabel* infoCursorLabel_ = nullptr;
    QTreeWidget* layerTree_ = nullptr;
    QPointer<LayerPropertiesWidget> layerProperties_;
    // The layer shown in the properties, and the result selection last seen.
    QString inspectedLayerId_;
    QString syncedSelection_;

    // Category items (always present)
    QTreeWidgetItem* catBathymetry_ = nullptr;
    QTreeWidgetItem* catResults_ = nullptr;
    QTreeWidgetItem* catParameters_ = nullptr;
    QTreeWidgetItem* catDocument_ = nullptr;
    QTreeWidgetItem* catOverlays_ = nullptr;
    QTreeWidgetItem* shorelineItem_ = nullptr;
    QTreeWidgetItem* hybridItem_ = nullptr;
    QHash<QTreeWidgetItem*, QAction*> overlayItems_;

    // Dynamic items (created on load, removed on clear)
    QTreeWidgetItem* bathItem_ = nullptr;      // e.g. "JapanSea.asc"
    QTreeWidgetItem* bathIsoItem_ = nullptr;
    QTreeWidgetItem* bathIsoAutoItem_ = nullptr;

    QTreeWidgetItem* resultItem_ = nullptr;    // e.g. "eta_timestep_100/"
    QTreeWidgetItem* resultIsoItem_ = nullptr;
    QTreeWidgetItem* resultIsoAutoItem_ = nullptr;

    QTreeWidgetItem* paramItem_ = nullptr;     // e.g. "S7.par"
    QTreeWidgetItem* sourcesItem_ = nullptr;
    QTreeWidgetItem* maskItem_ = nullptr;
    QTreeWidgetItem* subgridItem_ = nullptr;

    // Embedded results tools
    AnimationPlayer* animPlayer_ = nullptr;
    ProfileTool* profileTool_ = nullptr;
    CoastHistogramTool* coastTool_ = nullptr;
    QPointer<MarigramTool> marigramTool_;
    ResultDataset* results_ = nullptr;
    std::unique_ptr<ResultDataset> standaloneResults_;
    GridDataset* grid_ = nullptr;

    QPointer<ParameterSet> mapParameters_;
    CanvasTool canvasTool_ = CanvasTool::Pan;
    QPolygonF gestureVertices_;
    // The coast polygon vertex being dragged and the polygon as it moves.
    int coastVertex_ = -1;
    QPolygonF coastDrag_;
    std::optional<QPointF> gestureCursor_;
    std::optional<QPointF> rectangleStart_;
    bool consumeGestureRelease_ = false;
    QString gestureMessage_;

    // Background scan of every frame over the selected region. The flag is
    // polled by the worker so a cancel does not have to wait out the whole scan.
    QFuture<double> regionScan_;
    std::shared_ptr<std::atomic_bool> regionScanCancelled_;

    QPointer<Project> workspaceProject_;
    QString workspaceViewId_;
    bool workspaceSyncing_ = false;
    QPointer<ResultDataset> activeResults_;
    QString activeResultLayerId_;
    QString activeDatasetId_;
    QPointer<ResultDataset> playbackRequestedDataset_;
    QString playbackRequestedLayerId_, playbackRequestedDatasetId_;
    quint64 playbackRequestedGeneration_ = 0;
    QString activeResultDescription_;
    QString activeResultUnits_;
    // The selected result as the info cursor names it.
    QString activeProbeRun_;
    QString activeProbeTitle_;
    std::shared_ptr<FrameData> activeFrame_;
    QLabel* resultContextLabel_ = nullptr;
    bool applyingResultPresentation_ = false;
    bool activeCoastSupported_ = false;
    WorkspaceMapTools* mapTools_ = nullptr;
    BuildingMapTools* buildingMapTools_ = nullptr;
    DomainMapTools* domainMapTools_ = nullptr;
    QLabel* buildingMapStatus_ = nullptr;
    bool terrainPresentationAllowed_ = true;
    bool restoringCamera_ = false;
    bool regionScanPending_ = false;
    // Map overlays as last applied (presentMapOverlays).
    QString hybridOverlayPath_;
    QString hybridGroupId_;
    QString failedHybridPath_, failedHybridReason_;
    QHash<QString, std::pair<QColor, double>> lineDefaults_;
    QHash<QString, MapLegend*> legends_;
    QHash<QString, QString> legendLayers_;   // corner -> layer id
    QColor appliedIsolineColour_{40, 40, 40};
    int isolineCount_ = 0;
    bool maskShown_ = false;
};
