#pragma once

#include <QWidget>
#include <QFuture>
#include <QPointF>
#include <QPointer>
#include <atomic>
#include <memory>
#include <vector>

#include "model/ResultDataset.h"

class QGraphicsView;
class QAction;
class QToolBar;
class QLabel;
class QCheckBox;
class QComboBox;
class QSplitter;
class QTreeWidget;
class QTreeWidgetItem;
class GridScene;
class GradientEditor;
class GridDataset;
class ParameterSet;
class TileProvider;
class AnimationPlayer;
class ProfileTool;
class CoastHistogramTool;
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

    void setGridDataset(GridDataset* grid, const QString& filename = {});
    void setResultDataset(ResultDataset* results);
    void setParameterSet(ParameterSet* params, const QString& filename = {});
    void setTileProvider(TileProvider* provider);

    GridScene* scene() const { return scene_; }
    GradientEditor* gradientEditor() const { return gradient_; }
    AnimationPlayer* animationPlayer() const { return animPlayer_; }
    ProfileTool* profileTool() const { return profileTool_; }
    CoastHistogramTool* coastTool() const { return coastTool_; }
    WorkspaceMapTools* mapTools() const { return mapTools_; }
    BuildingMapTools* buildingMapTools() const { return buildingMapTools_; }
    DomainMapTools* domainMapTools() const { return domainMapTools_; }
    bool terrainEditingPresentation() const;
    void setTerrainEditingPresentation(bool allowed);
    void setBuildingMapStatus(const QString& text);
    std::shared_ptr<FrameData> activeFrame() const { return activeFrame_; }
    // Layer tree is hosted by MainWindow in a dock; expose it for re-parenting.
    QTreeWidget* layerTreeWidget() const { return layerTree_; }

    QPointF viewCenter() const;
    double viewZoom() const;
    void restoreView(const QPointF& center, double zoom);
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
    void cameraChanged(const QPointF& center, double zoom);
    void terrainContextChanged();
    void prepareBuildingInteractionChange(bool* allowed);
    void prepareDomainInteractionChange(bool* allowed);

private:
    void setupUI();
    void setupToolbar();
    void setupLayerTree();
    void updateStatusLabel(QPointF scenePos);
    void onFrameChanged(int timestep, quint64 generation = 0);
    bool selectWorkspaceResultInternal(const QString& layerId, const QString& datasetId,
                                        QString* error, bool playback);
    void onLayerTreeContextMenu(QPoint pos);
    void onLayerItemChanged(QTreeWidgetItem* item, int column);
    void onLayerItemDoubleClicked(QTreeWidgetItem* item, int column);
    void syncWorkspaceLayerTree();
    void persistWorkspaceLayerOrder();

    void clearSelection();
    void startRegionScan(int rowMin, int rowMax, int colMin, int colMax);
    void removeBathymetryLayerItem();
    void removeResultLayerItem();

    QIcon colorIcon(const QColor& c) const;

    QGraphicsView* view_ = nullptr;
    GridScene* scene_ = nullptr;
    GradientEditor* gradient_ = nullptr;
    QToolBar* toolbar_ = nullptr;
    QAction* computationalMeshAction_ = nullptr;
    QLabel* coordLabel_ = nullptr;
    QComboBox* presetCombo_ = nullptr;
    QTreeWidget* layerTree_ = nullptr;

    // Category items (always present)
    QTreeWidgetItem* catBathymetry_ = nullptr;
    QTreeWidgetItem* catResults_ = nullptr;
    QTreeWidgetItem* catParameters_ = nullptr;
    QTreeWidgetItem* catDocument_ = nullptr;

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
    ResultDataset* results_ = nullptr;
    std::unique_ptr<ResultDataset> standaloneResults_;
    GridDataset* grid_ = nullptr;

    // Rubber-band endpoints in scene coordinates. The flag is the only valid
    // "unset" marker: (0,0) is the grid origin, a perfectly legal endpoint.
    bool hasRubberBand_ = false;
    QPointF lastRubberFrom_;
    QPointF lastRubberTo_;

    // Last selected region, kept so the scan can be re-armed when the result
    // set underneath it is replaced.
    bool hasSelection_ = false;
    int selRowMin_ = 0, selRowMax_ = 0, selColMin_ = 0, selColMax_ = 0;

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
};
