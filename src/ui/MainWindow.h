#pragma once

#include <QHash>
#include <QMainWindow>
#include <QSet>
#include <memory>
#include <QSharedPointer>
#include <QPointer>
#include <QString>
#include <QJsonObject>
#include "model/ProjectMountLease.h"
#include "model/RunProfile.h"
#include "model/GaugeDefinition.h"
#include "model/RasterSource.h"
#include "model/ApplicationRetirementCoordinator.h"
#include "model/ProjectScenarioAdmission.h"
#include <functional>
#include <optional>

class WorkspaceAssistantHost;
class QDockWidget;
class QMenu;
class QAction;
class QLabel;
class QProgressBar;
class QPushButton;
class AsyncGridLoader;
class ParameterEditorWidget;
class GridViewerWidget;
class SimulationRunnerWidget;
class GaugePanel;
class ScenarioEditor;
class ScenarioAuthoringCoordinator;
class AnalysisPanel;
class DomainBuilderWidget;
class BuildingEditor;
class BuildingMapController;
class DataSourceInspector;
class DomainMapController;
class LayerListWidget;
class ObjectTreeWidget;
class Project;
class QMdiArea;
class QMdiSubWindow;
class QStackedWidget;
class TileProvider;
class ResultDataset;
struct FrameData;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QSharedPointer<Project> project = {},
                        const QString& viewId = {},
                        QWidget* parent = nullptr,
                        ApplicationRetirementCoordinator* retirement = nullptr);
    ~MainWindow() override;

    QString viewId() const { return viewId_; }
    using SharedScenarioLaunchHandler = std::function<bool(
        const std::shared_ptr<const ProjectAuthoringCapture>&, ProjectMountLeaseSet&, QString*)>;
    void setSharedScenarioLaunchHandler(SharedScenarioLaunchHandler handler) { sharedLaunch_ = std::move(handler); }

signals:
    void canonicalExportRequested(const std::shared_ptr<const ProjectAuthoringCapture>& capture);
    void mapPresented(GridViewerWidget* viewer);


protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    friend class GridPublicationTests;
    friend class SharedScenarioWorkflowTests;
    friend class WorkspaceRendererTests;
    friend class AnimationPlaybackTests;
    friend class ProjectStorageWorkflowTests;
    friend class Hdf5WorkflowTests;
    friend class SolverPluginWorkflowTests;
    friend class SolverV2WorkflowTests;
    friend class ModelDraftProjectWorkflowTests;
    friend class RasterPipelineWorkflowTests;
    friend class RealDataViewTests;
    friend class BuildingMapWorkflowTests;
    friend class UiProductionWorkflowTests;
    friend class DomainMapWorkflowTests;
    friend class MapWindowsWorkflowTests;
    void setupMenuBar();
    void setupDocks();
    void setupViewMenu();
    void setupWorkflowNavigation();
    void connectModules();
    void updateDomainToolchain();
    bool settleAuthoring(bool allWindows, QString* error = nullptr);
    bool finishCommittedClose(QCloseEvent* event);
    bool settleModelDrafts(bool allWindows, QString* error = nullptr);
    bool settleModelForms(bool allWindows, QString* error = nullptr);
    void updateModelPreparationState();

    // Dock layout helpers.
    QDockWidget* makeDock(const QString& title, const QString& objectName,
                          QWidget* content);
    void applyDefaultLayout();
    void saveLayout();
    void restoreLayout();
    void captureDocumentView();
    void applyDocumentView();
    void capturePlaybackSettings();
    void restorePlaybackSettings();
    void applyLayerPresentation();
    void applyViewPresentation(const QString& viewId, bool bindSharedData = false);
    void applyResultPublication(const QString& sourcePath, bool package);
    // Draws one view in one map window; the active one also feeds the analysis tools.
    bool presentView(GridViewerWidget* viewer, const QString& viewId, QByteArray& key, bool bindSharedData);
    // What each map window shows, for the comparison panel and the gauge series.
    struct AnalysisFeed
    {
        ResultDataset* dataset = nullptr;
        QString datasetId;
        std::shared_ptr<FrameData> frame;
        QPointer<GridViewerWidget> viewer;
    };
    QHash<QString, AnalysisFeed> analysisFeeds_;
    void bindAnalysisTo(const QString& viewId);
    void feedAnalysis(const QString& viewId);
    void feedGauges(const QString& viewId);

    // Map windows: the main one (its view = viewId_) and others, each a view of
    // the project with its own layers, colours and camera. The object tree, the
    // layer list and the layer properties follow the active one.
    struct MapWindow
    {
        QString viewId;
        QPointer<GridViewerWidget> viewer;
        QPointer<QMdiSubWindow> window;
        QByteArray presentationKey;
    };
    QMdiArea* mapArea_ = nullptr;
    QPointer<QMdiSubWindow> mainMapWindow_;
    QList<MapWindow> extraMaps_;
    QString activeViewId_;
    bool syncingMapWindows_ = false;
    bool mapWindowSyncQueued_ = false;
    QSet<QString> mapViewsOfThisWindow_;   // extra maps ever opened here
    QMenu* windowMenu_ = nullptr;
    void setupWindowMenu();
    void refreshWindowMenu();
    QMdiSubWindow* addMapSubWindow(GridViewerWidget* viewer, const QString& viewId);
    // Shows a view of the project as a map window (creates it the first time).
    void openMapWindow(const QString& viewId);
    void newMapWindow();
    void deleteMapWindow(const QString& viewId);
    // Closes the windows of views the project no longer has and opens windows
    // for views that have none (after undo/redo of adding or deleting a map).
    void syncMapWindowsWithViews();
    void activateMap(QMdiSubWindow* window);
    // Objects dragged from the object tree: onto a map window (or its tab) they
    // are shown there; onto the empty map area they open in a new map window.
    void installMapDropTargets();
    // Per map window: its coast chart and its "same scale in all maps" command.
    void connectCoastAnalysis(GridViewerWidget* viewer);
    void connectMarigram(GridViewerWidget* viewer);
    // Synchronized maps follow a moving map at once; the project records the
    // camera only when the movement settles.
    void followMovingCamera(const QString& viewId, const QPointF& center, double zoom);
    void applyCommonScale(const QString& layerId);
    bool dropObjectsOnMap(const QString& viewId, const QStringList& ids);
    bool dropObjectsOnNewMap(const QStringList& ids);
    QMdiSubWindow* mapTabAt(const QPoint& tabBarPosition) const;
    GridViewerWidget* activeViewer() const;
    QString activeViewId() const { return activeViewId_.isEmpty() ? viewId_ : activeViewId_; }
    bool saveCurrentProject(bool saveAs);
    bool prepareCanonicalLaunch(ProjectMountLeaseSet& sourceLifetime);
    // Default shared-scenario launch: an immutable RunConfig snapshot for the runner.
    bool stageScenarioSnapshot(const std::shared_ptr<const ProjectAuthoringCapture>& capture,
                               ProjectMountLeaseSet& sourceLifetime, QString* error);
    bool openProjectPath(const QString& path);
    void showProjectWindow(const QSharedPointer<Project>& project,
                           const QString& viewId, const QString& repeatedFrom = {});
    void repairProjectInputs();
    void updateProjectInputState();
    // Shown in targetViewId (the active map window when empty).
    void openResultPackage(const QString& path, const QString& runId = {},
                           const QString& expectedManifestSha256 = {}, const QString& targetViewId = {});
    void loadTreeObjects(const QString& targetId, const QStringList& paths);
    void placeTreeMapObject(const QString& targetId, bool gauge);
    QPointer<QObject> treeMapPlacement_;
    // Repeat with changes of a run with a parameter file: its inputs first;
    // its profile and gauges only when they loaded (finishRunRestore).
    void restoreRunInputs(const QString& par, const QString& bath);
    void finishRunRestore(bool applied);
    std::optional<RunProfile> pendingRunProfile_;
    std::optional<QList<GaugeDefinition>> pendingRunGauges_;

    void loadBathymetry(const QString& path, bool restoreParameters = false,
                        const std::optional<RasterImportOptions>& options = {},
                        bool repairSourceBinding = false, bool modelTerrain = false);
    bool exportBathymetryHdf5(const QString& path, QString* error = nullptr,
                              bool* cancelled = nullptr);
    void onSimulationFinished(bool success, const QString& outputDir,
                              const QString& runId, RunEngine engine);

    QSharedPointer<Project> project_;
    QString viewId_;
    TileProvider* tileProvider_ = nullptr;

    ParameterEditorWidget* paramEditor_ = nullptr;
    GridViewerWidget* gridViewer_ = nullptr;
    SimulationRunnerWidget* simRunner_ = nullptr;
    GaugePanel* gaugePanel_ = nullptr;
    ScenarioEditor* scenarioEditor_ = nullptr;
    ScenarioAuthoringCoordinator* scenarioAuthoring_ = nullptr;
    SharedScenarioLaunchHandler sharedLaunch_;
    QPointer<ApplicationRetirementCoordinator> retirement_;
    RetirementProjectToken retirementProject_;
    RetirementViewToken retirementView_;
    bool closeDecisionsCommitted_ = false;
    bool retirementCloseStarted_ = false;
    quint64 closeSettlementGeneration_ = 0;
    quint64 closeAuthoringRevision_ = 0;
    quint64 closeViewEpoch_ = 0;
    AnalysisPanel* analysisPanel_ = nullptr;
    DomainBuilderWidget* domainBuilder_ = nullptr;
    BuildingEditor* buildingEditor_ = nullptr;
    BuildingMapController* buildingMapController_ = nullptr;
    DataSourceInspector* dataSourceInspector_ = nullptr;
    DomainMapController* domainMapController_ = nullptr;
    bool closingAfterDomainWork_ = false;
    bool projectFileWork_ = false;
    bool scenarioSettledForClose_ = false;
    QString gaugeSeriesPackage_;

    // Left: the objects of the project over the layers of the map; right: the
    // properties of the selected object; bottom: tools opened on demand.
    QDockWidget* objectsDock_ = nullptr;
    QDockWidget* layersDock_ = nullptr;
    QDockWidget* propertiesDock_ = nullptr;
    QDockWidget* profileDock_ = nullptr;
    QDockWidget* coastDock_ = nullptr;
    QDockWidget* marigramDock_ = nullptr;
    QStackedWidget* marigramPages_ = nullptr;
    QDockWidget* simulationDock_ = nullptr;
    QDockWidget* analysisDock_ = nullptr;
    QDockWidget* assistantDock_ = nullptr;
    ObjectTreeWidget* objectTree_ = nullptr;
    LayerListWidget* layerList_ = nullptr;
    QStackedWidget* propertiesStack_ = nullptr;
    // What the Properties panel shows.
    enum class PropertiesPage { Empty, Layer, Parameters, DataSources, Domain, Buildings, Gauges, Scenario };
    QHash<int, QWidget*> propertiesPages_;
    void showProperties(PropertiesPage page);
    PropertiesPage propertiesPage() const;
    // The layer selected in the object tree or the layer list.
    void showLayerProperties(const QString& layerId);
    // Tool panels shown by the current workflow step (see setupWorkflowNavigation).
    QList<QDockWidget*> stepDocks_;
    bool stepChosen_ = false;
    WorkspaceAssistantHost* assistantHost_ = nullptr;

    QMenu* viewMenu_ = nullptr;
    QAction* openParAction_ = nullptr;
    QAction* saveParAction_ = nullptr;
    QAction* openBathAction_ = nullptr;
    QLabel* projectInputStatusLabel_ = nullptr;
    QString runnerParameterPath_;
    QString runnerBathymetryPath_;
    QLabel* loadingLabel_ = nullptr;
    QProgressBar* loadingProgress_ = nullptr;
    QPushButton* cancelLoadingButton_ = nullptr;
    QString loadingPackage_;
    QString loadingFrameId_;
    // Packages being opened: the map window each was opened from (by absolute path).
    QHash<QString, QString> packageTargetViews_;
    QPointer<AsyncGridLoader> gridLoader_;
    quint64 gridLoaderGeneration_ = 0;
    bool restoringRunInputs_ = false;
    QJsonObject pendingRunParameters_;
    QString pendingRunParameterPath_;
    QByteArray presentationKey_;
    bool rebuildingPresentation_ = false;
    bool restoringPlaybackSettings_ = false;
    QJsonObject appliedPlaybackSettings_;
    QAction* synchronizeViewAction_ = nullptr;
    void updateScenarioEditor();
};
