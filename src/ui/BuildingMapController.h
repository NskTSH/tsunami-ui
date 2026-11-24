#pragma once

#include "model/GridDataset.h"
#include "model/ModelDraft.h"
#include "model/ProjectMountLease.h"

#include <QFuture>
#include <QMap>
#include <QObject>
#include <QPointer>
#include "model/ModelDraft.h"
#include <functional>
#include <optional>
#include <atomic>
#include <memory>

class Project;
class BuildingEditor;
class BuildingMapTools;
class GridViewerWidget;
class QTimer;
class PreparedBuildingGeometry;

// Authoring transactions and bounded background mapping for the displayed
// terrain. A displayed preview never substitutes for final solver admission.
class BuildingMapController final : public QObject
{
    Q_OBJECT
public:
    BuildingMapController(Project*, BuildingEditor*, GridViewerWidget*, QObject* parent = nullptr);
    ~BuildingMapController() override;
    bool hasPendingEdits() const;
    bool commitPendingEdits(QString* error = nullptr);
    void setSharedAuthoringCommit(std::function<bool(QString*)> callback) { sharedCommit_=std::move(callback); }
    bool capturePendingModel(ModelDraft& base,ModelDraft& proposed,QString* error) const;
    quint64 authoringEditGeneration() const { return authoringGeneration_; }
    void acceptSharedModel(const ModelDraft&);
    void discardPendingEdits();
    void cancelBackgroundWork();
    void refreshContext();
    bool editingAvailable() const { return contextReady_; }
    bool isPreviewBusy() const;
    QString statusText() const { return status_; }
signals:
    void prepareModelMutation(bool* allowed, QString* error);
    void pendingEditsChanged(bool pending);
    void previewFinished(bool success, const QString& diagnostic);
    void statusChanged(const QString& text);
private:
    struct Request {
        ModelDraft draft;
        QByteArray fingerprint, key;
        std::shared_ptr<const GridDataset::RowStorage> rows;
        int rowCount = 0, columns = 0;
        double x = 0, y = 0, cell = 0, nodata = 0;
        bool hasNoData = false, verified = false;
        QString displayedPath, sourcePath, manifestPath, crs, datum;
        RasterImportOptions import;
        ProjectMountLeaseSet lifetime;
    };
    struct Outcome {
        bool admitted = false;
        QString crs, datum, error;
        std::shared_ptr<const PreparedBuildingGeometry> geometry;
    };
    static Outcome compute(const Request&, const std::shared_ptr<std::atomic_bool>&);
    bool capture(Request&, QString* error) const;
    bool prepareMutation(QString* error);
    void createFootprint(QVector<QPointF>, QString crs, QString datum, double base);
    void changeGeometry(QString id, BuildingModel original, BuildingModel proposed);
    void removeBuilding(QString id, BuildingModel original);
    void reject(const QString&);
    void setStatus(const QString&);
    void startPreview();
    void cancelPreview();

    std::function<bool(QString*)> sharedCommit_;
    quint64 authoringGeneration_=1;
    QPointer<Project> project_;
    QPointer<BuildingEditor> editor_;
    QPointer<GridViewerWidget> viewer_;
    QPointer<BuildingMapTools> tools_;
    QTimer* debounce_ = nullptr;
    QMap<quint64, QFuture<Outcome>> jobs_;
    std::shared_ptr<std::atomic_bool> cancellation_;
    quint64 generation_ = 0;
    Request pending_;
    QString pendingBuildingId_;
    std::optional<ModelDraft> commandBase_,commandProposed_;
    bool stageCommand(const ModelDraft&,const ModelDraft&,QString*);
    QByteArray verifiedKey_;
    QByteArray completedKey_, completedFingerprint_;
    QByteArray interactionKey_;
    QString verifiedCrs_, verifiedDatum_, status_, mutationError_;
    bool contextReady_ = false, publishing_ = false, destroying_ = false;
};
