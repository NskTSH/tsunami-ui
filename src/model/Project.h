#pragma once

#include <QObject>
#include <QHash>
#include <QPointer>
#include <QString>
#include <QVector>

#include "WorkspaceDocument.h"

class ParameterSet;
class GridDataset;
class ResultDataset;

class Project : public QObject
{
    Q_OBJECT

public:
    explicit Project(QObject* parent = nullptr);

    // Strict, versioned .tsunamiproj document boundary. Unversioned legacy
    // four-path projects are admitted once and remain dirty until saved as V1.
    bool loadProject(const QString& path, QString* error = nullptr);
    bool saveProject(const QString& path = {}, QString* error = nullptr);
    void createNew(const QString& name = QStringLiteral("Untitled"));

    QString projectFilePath() const { return projectFilePath_; }
    QString name() const { return document_.name(); }
    void setName(const QString& value);

    const WorkspaceDocument& document() const { return document_; }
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
    bool setLayerState(const QString& viewId, const WorkspaceLayerState& state,
                       QString* error = nullptr);
    bool upsertLayer(const WorkspaceLayerData& layer, QString* error = nullptr);
    bool removeLayer(const QString& id, QString* error = nullptr);
    QString addResultLayer(const QString& runId, const QString& packagePath,
                           const QString& datasetId = QStringLiteral("state_eta_max"));
    QStringList addResultPackageLayers(const QString& runId,
                                       const QString& packagePath,
                                       QString* error = nullptr);

    void registerViewWindow() { ++openViewWindows_; }
    void unregisterViewWindow() { if (openViewWindows_ > 0) --openViewWindows_; }
    int openViewWindowCount() const { return openViewWindows_; }
    void beginSharedDataChange() { emit sharedDataAboutToChange(); }
    void finishSharedDataChange() { emit sharedDataChanged(); }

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
    int cachedResultDatasetCount() const { return resultDatasetCache_.size(); }

    bool isDirty() const { return dirty_; }

signals:
    void aboutToSave();
    void projectChanged();
    void layersChanged();
    void viewChanged(const QString& viewId);
    void sharedDataAboutToChange();
    void sharedDataChanged();
    void dirtyChanged(bool dirty);

private:
    void markDirty();
    void setDirty(bool dirty);
    void synchronizeLegacyLayer(const QString& id, WorkspaceLayerKind kind,
                                const QString& name, const QString& path,
                                const QString& datasetId = {});
    void clearResultDatasetCache();
    void registerCurrentResultDataset(const QString& packagePath);

    ParameterSet* params_ = nullptr;
    GridDataset* grid_ = nullptr;
    ResultDataset* results_ = nullptr;
    QHash<QString, QPointer<ResultDataset>> resultDatasetCache_;

    WorkspaceDocument document_;
    QString projectFilePath_;
    bool dirty_ = false;
    int openViewWindows_ = 0;
};
