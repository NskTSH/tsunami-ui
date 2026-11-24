#pragma once

#include "GaugeDefinition.h"
#include "RunProfile.h"
#include "ModelDraft.h"
#include "WorkspaceScenarioDraft.h"

#include <QByteArray>
#include <QJsonObject>
#include <QPointF>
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
    InputRaster,
};

struct WorkspaceLayerData
{
    QString id;
    QString parentId;
    WorkspaceLayerKind kind = WorkspaceLayerKind::Group;
    QString name;
    QString sourcePath;
    QString datasetId;
    std::optional<WorkspaceSourceBinding> rasterSource;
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

struct WorkspaceResultSelection
{
    // Dataset admission belongs to the result reader; the timeline may select
    // another dataset from the series represented by this layer.
    QString layerId;
    QString datasetId;
    bool operator==(const WorkspaceResultSelection&) const = default;
};

struct WorkspaceAnalysisRecipe
{
    // Empty A follows the active result; empty B follows it only when enabled.
    WorkspaceResultSelection sourceA, sourceB;
    bool referenceEnabled = false;
    QList<QPointF> profilePolyline;
    int sampleCount = 200;
    QString interpolation = QStringLiteral("nearest");
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject&, WorkspaceAnalysisRecipe&, QString* error = nullptr);
    bool operator==(const WorkspaceAnalysisRecipe&) const = default;
};

struct WorkspacePlaybackSettings
{
    QString mode = QStringLiteral("frame_index");
    double speed = 1.0;
    bool loop = true;
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject& json, WorkspacePlaybackSettings& output, QString* error = nullptr);
    bool operator==(const WorkspacePlaybackSettings&) const = default;
};

struct WorkspaceNativeAnalysisRecipe
{
    WorkspaceResultSelection source;
    QString runId, manifestSha256;
    // Versioned native mesh coordinates/query, validated without opening data.
    static QJsonObject defaultQuery();
    QJsonObject query = defaultQuery();
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject&, WorkspaceNativeAnalysisRecipe&, QString* error = nullptr);
    bool operator==(const WorkspaceNativeAnalysisRecipe&) const = default;
};

struct WorkspaceViewState
{
    QString id;
    QString name;
    QByteArray geometry;
    QByteArray windowState;
    WorkspaceCameraState camera;
    QVector<WorkspaceLayerState> layers;
    WorkspaceResultSelection resultSelection;
    // Grid sample coordinates: x=column, y=row. No CRS transform is inferred.
    QList<QPointF> profilePolyline;
    std::optional<WorkspaceAnalysisRecipe> analysisRecipe;
    std::optional<WorkspaceNativeAnalysisRecipe> nativeAnalysisRecipe;
    WorkspacePlaybackSettings playback;
};

struct WorkspaceAnnotation
{
    QString id;
    QString text;
    // Grid sample coordinates, matching WorkspaceViewState::profilePolyline.
    double x = 0.0;
    double y = 0.0;
    bool operator==(const WorkspaceAnnotation&) const = default;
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
    static constexpr int CurrentSchemaVersion = 6;
    static constexpr qsizetype MaximumDocumentBytes = 16 * 1024 * 1024;
    static constexpr qsizetype MaximumLayers = 4096;
    static constexpr qsizetype MaximumViews = 64;
    static constexpr qsizetype MaximumAnnotations = 1024;
    static constexpr qsizetype MaximumProfileVertices = 4096;

    WorkspaceDocument();

    QString name() const { return name_; }
    void setName(const QString& value) { name_ = value; }

    const WorkspaceExecutionState& execution() const { return execution_; }
    WorkspaceExecutionState& execution() { return execution_; }

    bool hasParameterSnapshot() const { return !parameterSnapshot_.isEmpty(); }
    const QJsonObject& parameterSnapshot() const { return parameterSnapshot_; }
    bool setParameterSnapshot(const QJsonObject& snapshot, QString* error = nullptr);
    const RunProfile& runProfile() const { return runProfile_; }
    bool setRunProfile(const RunProfile& profile, QString* error = nullptr);
    const ModelDraft& modelDraft() const { return modelDraft_; }
    bool setModelDraft(const ModelDraft& draft, QString* error = nullptr);
    const std::optional<WorkspaceScenarioDraft>& scenarioDraft() const { return scenarioDraft_; }
    QVector<WorkspaceScenarioAsset> scenarioAssets() const;
    bool setScenarioDraft(const std::optional<WorkspaceScenarioDraft>& draft, QString* error = nullptr);
    // Pure value transaction. Existing/new input layers and the accepted draft
    // are validated together; no intermediate mismatch is published.
    bool applyScenarioInputs(const std::optional<WorkspaceScenarioDraft>& draft,
                             const QVector<WorkspaceLayerData>& inputs,
                             QString* error = nullptr);
    const QList<GaugeDefinition>& gauges() const { return gauges_; }
    bool setGauges(const QList<GaugeDefinition>& gauges, QString* error = nullptr);
    const QList<WorkspaceAnnotation>& annotations() const { return annotations_; }
    bool setAnnotations(const QList<WorkspaceAnnotation>& annotations, QString* error = nullptr);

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
    bool setResultSelection(const QString& viewId,
                            const WorkspaceResultSelection& selection,
                            QString* error = nullptr);
    bool setProfilePolyline(const QString& viewId, const QList<QPointF>& vertices,
                            QString* error = nullptr);
    bool setAnalysisRecipe(const QString& viewId, const WorkspaceAnalysisRecipe& recipe,
                           QString* error = nullptr);
    bool setNativeAnalysisRecipe(const QString& viewId, const WorkspaceNativeAnalysisRecipe& recipe,
                                 QString* error = nullptr);
    bool setPlaybackSettings(const QString& viewId, const WorkspacePlaybackSettings& settings,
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
    QJsonObject parameterSnapshot_;
    RunProfile runProfile_;
    ModelDraft modelDraft_;
    std::optional<WorkspaceScenarioDraft> scenarioDraft_;
    QList<GaugeDefinition> gauges_;
    QList<WorkspaceAnnotation> annotations_;
    QVector<WorkspaceLayerData> layers_;
    QVector<WorkspaceViewState> views_;
};

QString WorkspaceLayerKindToString(WorkspaceLayerKind kind);
bool WorkspaceLayerKindFromString(const QString& value, WorkspaceLayerKind* kind);
