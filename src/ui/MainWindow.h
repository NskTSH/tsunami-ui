#pragma once

#include <QMainWindow>
#include <QSharedPointer>
#include <QPointer>
#include <QString>
#include <QJsonObject>
#include "model/ProjectMountLease.h"
#include "model/RunProfile.h"
#include "model/RasterSource.h"
#include "model/ApplicationRetirementCoordinator.h"
#include "model/ProjectScenarioAdmission.h"
#include <functional>
#include <optional>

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
class Project;
class TileProvider;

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


protected:
    void closeEvent(QCloseEvent* event) override;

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
    friend class BuildingMapWorkflowTests;
    friend class UiProductionWorkflowTests;
    friend class DomainMapWorkflowTests;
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
    bool saveCurrentProject(bool saveAs);
    bool prepareCanonicalLaunch(ProjectMountLeaseSet& sourceLifetime);
    bool openProjectPath(const QString& path);
    void showProjectWindow(const QSharedPointer<Project>& project,
                           const QString& viewId, const QString& repeatedFrom = {});
    void repairProjectInputs();
    void updateProjectInputState();
    void openResultPackage(const QString& path, const QString& runId = {},
                           const QString& expectedManifestSha256 = {});

    void loadBathymetry(const QString& path, bool restoreParameters = false,
                        const std::optional<RasterImportOptions>& options = {},
                        bool repairSourceBinding = false);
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

    // Docks hosting the workspace panels (map is the central widget).
    QDockWidget* layersDock_ = nullptr;
    QDockWidget* parametersDock_ = nullptr;
    QDockWidget* profileDock_ = nullptr;
    QDockWidget* coastDock_ = nullptr;
    QDockWidget* timelineDock_ = nullptr;
    QDockWidget* simulationDock_ = nullptr;
    QDockWidget* gaugesDock_ = nullptr;
    QDockWidget* scenarioDock_ = nullptr;
    QDockWidget* analysisDock_ = nullptr;
    QDockWidget* domainDock_ = nullptr;
    QDockWidget* buildingsDock_ = nullptr;
    QDockWidget* dataSourceDock_ = nullptr;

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
    QString selectLoadedPackage_;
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
