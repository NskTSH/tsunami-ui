#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

#include <optional>

enum class WorkspaceLayerKind
{
    Group,
    Bathymetry,
    ResultField,
    TimeFrame,
    VectorStructures,
    VectorGauges,
    Annotation,
    Parameters,
};

struct WorkspaceLayerData
{
    QString id;
    QString parentId;
    WorkspaceLayerKind kind = WorkspaceLayerKind::Group;
    QString name;
    QString sourcePath;
    QString datasetId;
};

struct WorkspaceLayerState
{
    QString layerId;
    bool visible = true;
    double opacity = 1.0;
    QString palette = QStringLiteral("ocean");
    std::optional<double> rangeMinimum;
    std::optional<double> rangeMaximum;
    QString blendMode = QStringLiteral("normal");
};

struct WorkspaceCameraState
{
    double centerX = 0.0;
    double centerY = 0.0;
    double zoom = 1.0;
    bool synchronized = false;
    QString synchronizationGroup;
};

struct WorkspaceViewState
{
    QString id;
    QString name;
    QByteArray geometry;
    QByteArray windowState;
    WorkspaceCameraState camera;
    QVector<WorkspaceLayerState> layers;
};

struct WorkspaceExecutionState
{
    QString parameterFile;
    QString bathymetryFile;
    QString resultDirectory;
    QString simulatorExecutable;
};

class WorkspaceDocument
{
public:
    static constexpr int CurrentSchemaVersion = 1;
    static constexpr qsizetype MaximumDocumentBytes = 16 * 1024 * 1024;
    static constexpr qsizetype MaximumLayers = 4096;
    static constexpr qsizetype MaximumViews = 64;

    WorkspaceDocument();

    QString name() const { return name_; }
    void setName(const QString& value) { name_ = value; }

    const WorkspaceExecutionState& execution() const { return execution_; }
    WorkspaceExecutionState& execution() { return execution_; }

    const QVector<WorkspaceLayerData>& layers() const { return layers_; }
    const QVector<WorkspaceViewState>& views() const { return views_; }

    const WorkspaceLayerData* layer(const QString& id) const;
    const WorkspaceViewState* view(const QString& id) const;

    bool upsertLayer(const WorkspaceLayerData& layer, QString* error = nullptr);
    bool removeLayer(const QString& id, QString* error = nullptr);
    bool moveLayerInView(const QString& viewId, const QString& layerId,
                         int destinationIndex, QString* error = nullptr);
    bool setLayerState(const QString& viewId, const WorkspaceLayerState& state,
                       QString* error = nullptr);
    QString addView(const QString& preferredId = {}, const QString& name = {});
    bool removeView(const QString& id, QString* error = nullptr);
    bool setViewLayout(const QString& id, const QByteArray& geometry,
                       const QByteArray& windowState,
                       const WorkspaceCameraState& camera,
                       QString* error = nullptr);

    bool validate(QString* error = nullptr) const;
    QByteArray encode(QString* error = nullptr) const;

    static bool decode(const QByteArray& bytes, WorkspaceDocument* output,
                       bool* migratedLegacy = nullptr,
                       QString* error = nullptr);

private:
    static QString nextViewId(const QVector<WorkspaceViewState>& views);
    void ensureLayerStates(const WorkspaceLayerData& layer);

    QString name_ = QStringLiteral("Untitled");
    WorkspaceExecutionState execution_;
    QVector<WorkspaceLayerData> layers_;
    QVector<WorkspaceViewState> views_;
};

QString WorkspaceLayerKindToString(WorkspaceLayerKind kind);
bool WorkspaceLayerKindFromString(const QString& value, WorkspaceLayerKind* kind);
