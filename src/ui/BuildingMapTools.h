#pragma once

#include "model/BuildingModel.h"
#include <QObject>
#include <QPointer>
#include <QPointF>
#include <QPainterPath>
#include <QVector>
#include <memory>
#include <optional>
#include <utility>

class GridDataset;
class PreparedBuildingGeometry;
class QAction;
class QGraphicsObject;
class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QPainter;
class QToolBar;
class QWidget;
class BuildingMapOverlay;

// A view-only authoring tool. All mutations are optimistic requests to an
// external controller; a drag owns its original object until commit/cancel.
class BuildingMapTools final : public QObject
{
    Q_OBJECT
public:
    enum class Mode { Navigate, Select, Draw, MoveVertex, MoveBuilding };
    Q_ENUM(Mode)
    explicit BuildingMapTools(QGraphicsView* view, QGraphicsScene* scene, QObject* parent = nullptr);
    ~BuildingMapTools() override;
    QWidget* toolsWidget() const;
    void setContext(GridDataset* grid, const QString& horizontalCrs, const QString& verticalDatum,
                    bool editable, bool preservePending = false);
    void setBuildings(const QVector<BuildingModel>& buildings);
    void setPreparedPreview(std::shared_ptr<const PreparedBuildingGeometry> preview);
    void setSelectedId(const QString& id);
    QString selectedId() const { return selectedId_; }
    Mode mode() const { return mode_; }
    bool setMode(Mode mode, QString* error = nullptr);
    bool editingAvailable(QString* error = nullptr) const;
    bool hasPendingInteraction() const;
    QString statusText() const;
    const QVector<QPointF>& pendingFootprint() const { return pendingFootprint_; }
    std::optional<BuildingModel> proposedBuilding() const { return ghost_; }
    bool sceneToWorld(const QPointF& scenePosition, QPointF* world, QString* error = nullptr) const;
    bool worldToScene(const QPointF& world, QPointF* scenePosition) const;
    // Public deterministic counterparts of the actual viewport gestures.
    bool addPolygonPoint(const QPointF& scenePosition, QString* error = nullptr);
    // Finish emits a request but retains the draft/ghost. The controller calls
    // cancelInteraction only after accepting the optimistic transaction.
    bool finishPolygon(QString* error = nullptr);
    // Pure capture shared by Finish and compound Project settlement.
    bool capturePendingBuilding(BuildingModel& output, QString* error = nullptr) const;
    std::optional<BuildingModel> originalBuilding() const { return original_; }
    bool selectAt(const QPointF& scenePosition);
    bool beginDrag(const QPointF& scenePosition, QString* error = nullptr);
    bool updateDrag(const QPointF& scenePosition, QString* error = nullptr);
    bool finishDrag(QString* error = nullptr);
    bool removeSelected(QString* error = nullptr);
    void cancelInteraction();
    void discardInteraction(); // Explicit user Cancel/Escape, including a pending Delete command.
    void refreshOverlay();
    // The active tool, as shown by the map's tool hint (Finish/Remove/Cancel).
    bool toolActive() const;
    bool canFinishTool() const;
    bool canRemoveTool() const;
    void setMapInputPaused(bool paused) { mapInputPaused_ = paused; }
    bool mapInputPaused() const { return mapInputPaused_; }
signals:
    void toolStateChanged();
    void buildingSelected(const QString& id);
    void footprintCreated(const QVector<QPointF>& footprint, const QString& horizontalCrs,
                          const QString& verticalDatum, double baseSuggestion);
    void buildingGeometryChanged(const QString& id, const BuildingModel& expectedOriginalBuilding,
                                 const BuildingModel& proposedBuilding);
    void removeRequested(const QString& id, const BuildingModel& expectedOriginalBuilding);
    void interactionStarted(bool* allowed);
    void interactionChanged(bool pending);
    void proposalEdited();
    void interactionDiscarded();
    void validationFailed(const QString& error);
protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
private:
    friend class BuildingMapOverlay;
    bool fail(QString* error, const QString& text);
    void setStatus(const QString& text);
    void syncModeActions();
    bool registrationAvailable() const;
    bool compatible(const BuildingModel& building) const;
    bool validateFootprint(const QVector<QPointF>& footprint, QString* error);
    bool validateFootprintValue(const QVector<QPointF>& footprint, QString* error) const;
    const BuildingModel* selectedBuilding() const;
    QPointF scenePosition(const QPointF& world) const;
    void setPendingState();
    void paintOverlay(QPainter* painter);
    void updateActions();
    QPointer<QGraphicsView> view_;
    QPointer<QGraphicsScene> scene_;
    QPointer<GridDataset> grid_;
    QPointer<QGraphicsObject> overlay_;
    QPointer<QToolBar> toolbar_;
    QPointer<QLabel> status_;
    QVector<QPointer<QAction>> editingActions_;
    QVector<std::pair<QPointer<QAction>, Mode>> modeActions_;
    QVector<BuildingModel> buildings_;
    QString crs_, datum_, selectedId_;
    bool editable_ = false, destroying_ = false, consumeRelease_ = false, pendingReported_ = false;
    bool preserveContext_ = false, contextSuspended_ = false;
    QPointer<GridDataset> pendingGrid_;
    QString pendingCrs_, pendingDatum_;
    int pendingRows_ = 0, pendingColumns_ = 0;
    double pendingX_ = 0, pendingY_ = 0, pendingCell_ = 0;
    Mode mode_ = Mode::Navigate;
    QVector<QPointF> pendingFootprint_;
    std::optional<BuildingModel> original_, ghost_;
    QPointF dragStart_;
    QVector<QPointF> dragFootprint_;
    qsizetype dragVertex_ = -1;
    bool dragging_ = false;
    bool mapInputPaused_ = false;
    std::shared_ptr<const PreparedBuildingGeometry> preview_;
    QPainterPath mappedCells_, mappedFaces_;
};
