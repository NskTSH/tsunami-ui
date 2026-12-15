#pragma once

#include <QObject>
#include <QHash>
#include <QPointer>
#include <QScopedValueRollback>
#include <QSharedPointer>
#include <QWeakPointer>
#include <QString>
#include <QStringList>
#include <QVector>
#include <memory>
#include <utility>

#include "WorkspaceDocument.h"
#include "ProjectStorage.h"
#include "RasterSource.h"
#include "ProjectScenarioAdmission.h"

class ParameterSet;
class GridDataset;
class ResultDataset;
class ProjectRasterRuntime;
class QtThreadRetirementGroup;
class AsyncPackageLoader;
class AsyncResultFrameLoader;
struct FrameData;

class Project : public QObject
{
    Q_OBJECT

public:
    explicit Project(QObject* parent = nullptr);
    ~Project() override;

    // Strict, versioned .tsunamiproj document boundary. Unversioned legacy
    // four-path/V1 projects acquire embedded parameters; V2 projects acquire
    // per-view result selection. Migrated projects remain dirty until saved.
    bool loadProject(const QString& path, QString* error = nullptr,
                      bool deferBathymetry = false);
    bool saveProject(const QString& path = {}, QString* error = nullptr);
    bool saveProject(const QString& path, ProjectStorageMode mode, QString* error = nullptr,
                     const LoadControl& control = {});
    // Owner-thread capture/publication around worker-only ProjectStorage I/O.
    bool captureProjectSave(WorkspaceDocument& snapshot, QString* error = nullptr,
                            bool* cancelled = nullptr);
    // The writer's exact revision is mandatory. The default rejects legacy
    // callers instead of adopting a later external writer's file as our save.
    bool publishProjectSave(const WorkspaceDocument& snapshot, const QString& destination,
                            ProjectStorageMode mode, QString* error = nullptr,
                            const ProjectFileRevision& writtenRevision = {},
                            const WorkspaceDocument* publishedDocument = nullptr);
    bool adoptProjectStorage(const QString& path, ProjectStorageDocument storage,
                             QString* error = nullptr, bool deferBathymetry = false);
    // Repeat restores independent owned inputs, never a save target for the
    // immutable run bundle. The draft must acquire its own filename on Save.
    bool adoptProjectDraft(ProjectStorageDocument storage, QString* error = nullptr,
                           bool deferBathymetry = true);
    ProjectStorageMode storageMode() const { return storageMode_; }
    ProjectFileRevision sourceRevision() const { return sourceRevision_; }
    QString embeddedAssetDirectory() const { return embeddedAssetDirectory_; }
    ProjectMountLeaseSet sourceLifetime() const { return sourceLifetime_; }
    void createNew(const QString& name = QStringLiteral("Untitled"));
    bool installRuntimeOwners(const QSharedPointer<ProjectRasterRuntime>& raster,
        const QSharedPointer<QtThreadRetirementGroup>& io, QString* error = nullptr);
    QSharedPointer<QtThreadRetirementGroup> ioRetirementGroup() const { return ioRetirementGroup_; }

    QString projectFilePath() const { return projectFilePath_; }
    QString name() const { return document_.name(); }
    void setName(const QString& value);

    const WorkspaceDocument& document() const { return document_; }
    quint64 authoringRevision() const { return authoringRevision_; }
    std::shared_ptr<const ProjectAuthoringCapture> captureScenarioEdit(QString* error = nullptr) const;
    bool applyScenarioEdit(const std::shared_ptr<const ProjectScenarioCandidate>& candidate, QString* error = nullptr);
    bool applyScenarioValues(const std::optional<WorkspaceScenarioDraft>& scenario,
                             const ModelDraft& model, QString* error = nullptr);
    const QVector<WorkspaceLayerData>& layers() const { return document_.layers(); }
    const QVector<WorkspaceViewState>& views() const { return document_.views(); }
    const WorkspaceViewState* view(const QString& id) const { return document_.view(id); }
    QString addView(const QString& preferredId = {}, const QString& name = {});
    bool removeView(const QString& id, QString* error = nullptr);
    bool setViewLayout(const QString& id, const QByteArray& geometry,
                       const QByteArray& windowState,
                       const WorkspaceCameraState& camera,
                       QString* error = nullptr);
    bool moveLayerInView(const QString& viewId, const QString& layerId,
                         int destinationIndex, QString* error = nullptr);
    // Several layer states of one view as one undoable change (a group check box).
    bool setLayerStates(const QString& viewId, const QVector<WorkspaceLayerState>& states,
                        QString* error = nullptr);
    // One undoable change of a view's drawing order (first = bottom).
    bool setLayerOrderInView(const QString& viewId, const QStringList& order,
                             QString* error = nullptr);
    // Shows or hides objects in a map window as one undoable change, by the
    // rules of the object tree: a group stands for its parts (a result package
    // switched on shows only its first field when none is shown yet); a map
    // shows one computational mesh, so showing a part of one hides the others.
    // With an anchor, the shown layers are drawn right above (or below) it;
    // with selectResult, the first shown result field becomes the selected one.
    struct ShowObjects {
        QString anchorLayerId;
        bool aboveAnchor = true;
        bool selectResult = false;
    };
    bool showObjectsInView(const QString& viewId, const QStringList& ids, bool visible,
                           const ShowObjects& options, QString* error = nullptr);
    bool showObjectsInView(const QString& viewId, const QStringList& ids, bool visible,
                           QString* error = nullptr)
    { return showObjectsInView(viewId, ids, visible, ShowObjects{}, error); }
    // Comparing map windows: every shown field of the same quantity (dataset
    // type and units) in every view takes the palette that layerId has in
    // viewId and one range from the lowest to the highest value of their
    // loaded frames — one undoable change. Returns how many layer states
    // changed (0 with error when there is nothing to compare yet).
    int applyCommonScale(const QString& viewId, const QString& layerId, QString* error = nullptr,
                         std::pair<double, double>* range = nullptr);
    bool setLayerState(const QString& viewId, const WorkspaceLayerState& state,
                       QString* error = nullptr);
    bool setResultSelection(const QString& viewId,
                            const WorkspaceResultSelection& selection,
                            QString* error = nullptr);
    const RunProfile& runProfile() const { return document_.runProfile(); }
    bool setRunProfile(const RunProfile& profile, QString* error = nullptr);
    const ModelDraft& modelDraft() const { return document_.modelDraft(); }
    const std::optional<WorkspaceScenarioDraft>& scenarioDraft() const { return document_.scenarioDraft(); }
    const QVector<WorkspaceModel>& models() const { return document_.models(); }
    const QString& currentModelId() const { return document_.currentModelId(); }
    bool setCurrentModel(const QString& id, QString* error = nullptr);
    bool takeModelTerrainLoadRequest();
    QString addModel(const QString& parentId = {}, QString* error = nullptr);
    QString copyModel(const QString& id, QString* error = nullptr);
    bool renameModel(const QString& id, const QString& name, QString* error = nullptr);
    bool removeModel(const QString& id, QString* error = nullptr);
    RasterImportOptions rasterImportOptionsForPath(const QString& path) const;
    RasterImportOptions rasterImportOptionsForCapturedPath(const QString& path) const;
    bool setModelDraft(const ModelDraft& draft, QString* error = nullptr);
    bool setDomainPreparationDraft(const QJsonObject& state, QString* error = nullptr);
    const QList<GaugeDefinition>& gauges() const { return document_.gauges(); }
    bool setGauges(const QList<GaugeDefinition>& points, QString* error = nullptr);
    const QList<WorkspaceAnnotation>& annotations() const { return document_.annotations(); }
    bool setAnnotations(const QList<WorkspaceAnnotation>& items, QString* error = nullptr);
    bool setProfilePolyline(const QString& viewId, const QList<QPointF>& points,
                             QString* error = nullptr);
    bool setAnalysisRecipe(const QString& viewId, const WorkspaceAnalysisRecipe& recipe,
                           QString* error = nullptr);
    bool setNativeAnalysisRecipe(const QString& viewId, const WorkspaceNativeAnalysisRecipe& recipe,
                                 QString* error = nullptr);
    bool setPlaybackSettings(const QString& viewId, const WorkspacePlaybackSettings& settings,
                             QString* error = nullptr);
    bool setViewCamera(const QString& viewId, const WorkspaceCameraState& camera,
                        QString* error = nullptr);
    bool synchronizeResultTime(const QString& viewId, QString* error = nullptr);
    bool synchronizeLegend(const QString& viewId, QString* error = nullptr);
    bool canUndo() const { return !undoHistory_.isEmpty(); }
    bool canRedo() const { return !redoHistory_.isEmpty(); }
    bool undo();
    bool redo();
    bool upsertLayer(const WorkspaceLayerData& layer, QString* error = nullptr);
    bool removeLayer(const QString& id, QString* error = nullptr);
    QString createObjectFolder(const QString& parentId, const QString& name, QString* error = nullptr);
    bool renameObjectFolder(const QString& id, const QString& name, QString* error = nullptr);
    bool deleteObjectFolder(const QString& id, QString* error = nullptr);
    bool moveObjects(const QStringList& ids, const QString& targetId, QString* error = nullptr);
    // Loaders copy this destination at admission, while the scope is active.
    QScopedValueRollback<QString> targetObjectLoad(const QString& containerId)
    { return QScopedValueRollback<QString>(objectLoadTarget_, containerId); }
    QString addResultLayer(const QString& runId, const QString& packagePath,
                           const QString& datasetId = QStringLiteral("state_eta_max"));
    // A new package's first field is shown in targetViewId only (every view
    // when it is empty); its other fields and the other views keep it hidden.
    QStringList addResultPackageLayers(const QString& runId,
                                       const QString& packagePath,
                                       QString* error = nullptr,
                                       const QString& targetViewId = {},
                                       const QString& objectTarget = {});
    // An computational mesh description (.json): a group with its boundaries, element field,
    // unstructured and structured meshes, as one undoable change. Returns the group id.
    QString addMapOverlayLayers(const QString& overlayPath, const QString& name,
                                QString* error = nullptr);

    void registerViewWindow() { ++openViewWindows_; }
    void unregisterViewWindow() { if (openViewWindows_ > 0) --openViewWindows_; }
    int openViewWindowCount() const { return openViewWindows_; }
    void beginSharedDataChange() { emit sharedDataAboutToChange(); }
    void finishSharedDataChange() { emit sharedDataChanged(); }
    // Intermediate layer/view signals still update document readers. Map
    // presentation waits for the publication's final signal.
    QScopedValueRollback<bool> deferLayerPresentation()
    { return QScopedValueRollback<bool>(layerPresentationDeferred_, true); }
    bool layerPresentationDeferred() const { return layerPresentationDeferred_; }
    // Shared by every window. Check before publishing worker data or paths.
    quint64 beginGridLoad();
    bool isCurrentGridLoad(quint64 generation) const
    { return !gridLoadGenerationExhausted_ && generation != 0 && generation == gridLoadGeneration_; }

    // Ephemeral publication proof, never persisted. Only Project can issue or
    // advance it; an old callback cannot adopt an unrelated fresh generation.
    class GridPublicationToken final {
    public:
        bool isValid() const;
    private:
        friend class Project;
        QPointer<Project> owner_;
        QPointer<ProjectRasterRuntime> runtime_;
        quint64 gridGeneration_ = 0, sourceGeneration_ = 0;
        quint64 authoringRevision_ = 0;
        QJsonObject parameterSnapshot_;
    };
    GridPublicationToken captureGridPublication(quint64 generation) const;
    bool isCurrentGridPublication(const GridPublicationToken& token) const;
    GridPublicationToken commitGridModelState(const QJsonObject& state,
        const GridPublicationToken& token, QString* error = nullptr);
    GridPublicationToken commitGridParameters(const QJsonObject& snapshot,
        const GridPublicationToken& token, QString* error = nullptr);
    GridPublicationToken commitGridParameterPath(const QString& path,
        const GridPublicationToken& token, QString* error = nullptr);
    GridPublicationToken commitGridSourcePath(const QString& path,
        const GridPublicationToken& token, QString* error = nullptr);

    // Paths
    QString parFilePath() const { return document_.execution().parameterFile; }
    void setParFilePath(const QString& p);

    QString bathymetryPath() const { return document_.execution().bathymetryFile; }
    void setBathymetryPath(const QString& p);

    QString resultDirectory() const { return document_.execution().resultDirectory; }
    void setResultDirectory(const QString& p);

    QString simulatorPath() const { return document_.execution().simulatorExecutable; }
    void setSimulatorPath(const QString& p);

    // Sub-models (owned)
    ParameterSet* parameterSet() const { return params_; }
    GridDataset* gridDataset() const { return grid_; }
    ResultDataset* resultDataset() const { return results_; }

    // Lazily admit a manifest-backed result source once per shared document.
    // All windows receive the same ResultDataset pointer and therefore the
    // same verified frame cache; presentation remains per WorkspaceViewState.
    ResultDataset* resultDatasetForPath(const QString& packagePath,
                                        QString* error = nullptr);
    // These UI entry points never parse package contents on the owner thread.
    ResultDataset* cachedResultDatasetForPath(const QString& packagePath,
                                              QString* error = nullptr) const;
    bool requestResultPackage(const QString& packagePath,
                               const QString& expectedRunId = {},
                               bool addLayers = false, QString* error = nullptr,
                               const QString& expectedManifestSha256 = {},
                               const QString& targetViewId = {});
    bool resultPackageLoading(const QString& packagePath) const;
    QString resultPackageError(const QString& packagePath) const;
    void clearResultPackageError(const QString& packagePath);
    void cancelResultPackage(const QString& packagePath);
    std::shared_ptr<FrameData> cachedResultFrame(const QString& packagePath,
                                                const QString& datasetId) const;
    bool requestResultFrame(const QString& packagePath, const QString& datasetId,
                             QString* error = nullptr);
    bool resultFrameLoading(const QString& packagePath, const QString& datasetId) const;
    QString resultFrameError(const QString& packagePath, const QString& datasetId) const;
    void clearResultFrameError(const QString& packagePath, const QString& datasetId);
    void cancelResultFrame(const QString& packagePath, const QString& datasetId);
    int cachedResultDatasetCount() const { return resultDatasetCache_.size(); }

    bool isDirty() const { return dirty_; }
    bool parametersAvailable() const { return parametersAvailable_; }
    QStringList loadWarnings() const;

signals:
    // Direct owner-thread guards let every shared window settle its scenario
    // before the immutable project snapshot is captured.
    void prepareProjectSave(bool* allowed);
    void aboutToSave();
    void projectChanged();
    void modelDraftChanged();
    void prepareModelSwitch(bool* allowed, QString* error);
    void currentModelChanged(const QString& id, bool terrainChanged);
    void scenarioAuthoringCommitted(bool terrainChanged, bool preparationInvalidated);
    void layersChanged();
    void viewChanged(const QString& viewId);
    void sharedDataAboutToChange();
    void sharedDataChanged();
    void rasterSourcesInvalidated(quint64 generation);
    void dirtyChanged(bool dirty);
    void historyChanged();
    void resultPackageProgress(const QString& path, const QString& phase,
                               quint64 bytesCompleted, quint64 bytesTotal,
                               quint64 datasetsCompleted, quint64 datasetsTotal);
    void resultPackageFinished(const QString& path, bool success, const QString& error);
    void resultPackagePublished(const QString& path);
    void resultFrameProgress(const QString& path, const QString& datasetId,
                             const QString& phase, quint64 bytesCompleted, quint64 bytesTotal);
    void resultFrameFinished(const QString& path, const QString& datasetId,
                             bool success, const QString& error);

private:
    void finishResultPackagePublication(const QString& path, bool success, const QString& error, quint64 epoch);
    bool layerPresentationDeferred_ = false;
    friend class AsyncPackageLoaderTests; // Exact registered native I/O test observation only.
    void markDirty();
    void advanceAuthoringRevision();
    void setDirty(bool dirty);
    void synchronizeLegacyLayer(const QString& id, WorkspaceLayerKind kind,
                                const QString& name, const QString& path,
                                const QString& datasetId = {}, const QString& objectTarget = {});
    void publishObjectTreeEdit(WorkspaceDocument candidate);
    void publishCurrentModelChange(bool terrainChanged);
    bool modelTerrainLoadPending_ = false;
    bool switchingModel_ = false;
    void invalidateRasterSources();
    void clearResultDatasetCache();
    void registerCurrentResultDataset(const QString& packagePath);
    void cancelAllResultPackages();
    void startPendingResultLoads();
    void recordUndo(const WorkspaceDocument& previous);
    void clearHistory();
    void restoreHistoryDocument(WorkspaceDocument restored);
    bool applyResultTimeSynchronization(WorkspaceDocument& candidate, const QString& viewId,
                                         QStringList& changedViews, QString* error);
    bool applyLegendSynchronization(WorkspaceDocument& candidate, const QString& viewId,
                                     QStringList& changedViews, QString* error);
    // False when nothing changed.
    // authoring = false: navigation only (the camera). It is saved with the
    // project but leaves the authoring revision, so a terrain load or a
    // scenario worker in flight is not superseded by moving the map.
    bool publishViewEdit(WorkspaceDocument candidate, const QStringList& changedViews, bool record = true,
                         bool authoring = true);
    // The view whose camera the last Undo step moved, while nothing else was edited since.
    QString cameraEditView_;

    ParameterSet* params_ = nullptr;
    GridDataset* grid_ = nullptr;
    ResultDataset* results_ = nullptr;
    QHash<QString, QPointer<ResultDataset>> resultDatasetCache_;
    struct PendingResultPackage {
        AsyncPackageLoader* loader = nullptr;
        QString expectedRunId;
        bool addLayers = false;
        quint64 epoch = 0;
        bool started = false;
        QString expectedManifestSha256;
        QString targetViewId;   // the map window the package was opened from
        QString objectTarget;
    };
    QHash<QString, PendingResultPackage> pendingResultPackages_;
    QHash<QString, QString> resultPackageErrors_;
    quint64 resultPackageEpoch_ = 0;
    struct PendingResultFrame {
        AsyncResultFrameLoader* loader = nullptr;
        QPointer<ResultDataset> dataset;
        quint64 generation = 0;
        bool started = false;
    };
    struct ResultFrameHandoff {
        QPointer<ResultDataset> dataset;
        quint64 generation = 0;
        std::weak_ptr<FrameData> frame;
    };
    struct ResultFrameFailure {
        QPointer<ResultDataset> dataset;
        quint64 generation = 0;
        QString error;
    };
    QHash<QString, PendingResultFrame> pendingResultFrames_;
    QHash<QString, ResultFrameHandoff> resultFrameHandoffs_;
    QHash<QString, ResultFrameFailure> resultFrameErrors_;
    QVector<WorkspaceDocument> undoHistory_;
    QVector<WorkspaceDocument> redoHistory_;
    QVector<ProjectMountLeaseSet> undoSourceHistory_;
    QVector<ProjectMountLeaseSet> redoSourceHistory_;
    QVector<std::shared_ptr<const ProjectRetainedScenarioSources>> undoScenarioProofHistory_, redoScenarioProofHistory_;
    std::shared_ptr<const ProjectRetainedScenarioSources> scenarioRetainedSources_;
    QString authoringInstanceId_;
    quint64 authoringRevision_ = 1;
    bool authoringRevisionExhausted_ = false;
    bool restoringHistory_ = false;
    bool synchronizingViews_ = false;

    WorkspaceDocument document_;
    QString projectFilePath_;
    ProjectFileRevision sourceRevision_;
    ProjectStorageMode storageMode_ = ProjectStorageMode::ExternalLinks;
    QString embeddedAssetDirectory_;
    ProjectMountLeaseSet sourceLifetime_;
    bool dirty_ = false;
    bool parametersAvailable_ = true;
    QString parameterLoadWarning_;
    QString bathymetryLoadWarning_;
    int openViewWindows_ = 0;
    quint64 gridLoadGeneration_ = 0;
    QString objectLoadTarget_;
    QString gridObjectTarget_;
    quint64 gridObjectTargetGeneration_ = 0;
    bool gridLoadGenerationExhausted_ = false;
    QWeakPointer<ProjectRasterRuntime> rasterRuntime_;
    QSharedPointer<QtThreadRetirementGroup> ioRetirementGroup_;
};
