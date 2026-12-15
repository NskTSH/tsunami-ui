#pragma once

#include "model/GaugeDefinition.h"
#include "model/WorkspaceDocument.h"

#include <QObject>
#include <QColor>
#include <QPainterPath>
#include <QPointer>
#include <QPointF>
#include <QPolygonF>
#include <optional>

class GridDataset;
class ParameterSet;
class QAction;
class QComboBox;
class QGraphicsObject;
class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QPainter;
class QToolBar;
class QToolButton;
class QWidget;
class WorkspaceMapOverlay;

struct MarigramMarker {
    QPointF position;
    QColor color;
    int number = 0;
};

// Annotation/profile coordinates refer to grid samples (column,row), whose
// scene-pixel centers are (column+0.5,row+0.5). Only gauges use physical CRS.
class WorkspaceMapTools : public QObject
{
    Q_OBJECT
public:
    explicit WorkspaceMapTools(QGraphicsView* view, QGraphicsScene* scene,
                               QObject* parent = nullptr);
    ~WorkspaceMapTools() override;
    QWidget* toolsWidget() const;
    void setGridDataset(GridDataset* grid);
    void setParameterSet(ParameterSet* parameters);
    void setGauges(const QList<GaugeDefinition>& gauges);
    void setSourcesVisible(bool visible);
    void setSourcesZ(double z);
    void setAnalysisOutlines(const QPolygonF& coast, const QPainterPath& gesture);
    // The coastal histogram on the map: the start and end of each stretch of
    // coast (scene coordinates) and the bar under the pointer in the chart.
    struct CoastMark
    {
        QPointF point;
        QString label;
        bool start = true;
    };
    void setCoastMarks(const QVector<CoastMark>& marks);
    void setCoastHover(const std::optional<QPointF>& point);
    void setMarigramMarkers(const QList<MarigramMarker>& markers);
    void setLayerVisibility(bool gauges, bool annotations);
    void setAnnotations(const QList<WorkspaceAnnotation>& annotations);
    void setProfilePolyline(const QVector<QPointF>& points);
    const QList<WorkspaceAnnotation>& annotations() const { return annotations_; }
    const QVector<QPointF>& profilePolyline() const { return profilePolyline_; }
    bool addAnnotation(const QString& text, const QPointF& sample,
                       QString* error = nullptr);
    bool updateAnnotation(const WorkspaceAnnotation& annotation, QString* error = nullptr);
    bool removeAnnotation(const QString& id);
    void startGaugePlacement();
    void startAnnotationPlacement();
    void startProfilePicking();
    bool finishProfilePicking();
    void cancelInteraction();
    void refreshOverlay();
    bool gaugeCoordinateAt(const QPointF& scenePosition, QPointF* world,
                           QString* error = nullptr) const;
    bool worldToScene(const QPointF& world, QPointF* scenePosition) const;
    QVector<QPolygonF> sourcePolygons() const;
    static QPointF sampleToScene(const QPointF& point) { return point + QPointF(0.5, 0.5); }
    static QPointF sceneToSample(const QPointF& point) { return point - QPointF(0.5, 0.5); }
    static std::optional<double> sceneDistanceKm(const GridDataset* grid, const QString& crs,
                                                 bool spherical, QPointF from, QPointF to);
    // The active tool, as shown by the map's tool hint (Finish/Cancel).
    bool toolActive() const { return mode_ != Mode::Navigate; }
    bool canFinishTool() const { return mode_ == Mode::Profile; }
    void finishTool();
    QString statusText() const;

signals:
    void toolStateChanged();
    void interactionStarted(bool* allowed);
    void gaugePlaced(double x, double y);
    void annotationsChanged(const QList<WorkspaceAnnotation>& annotations);
    void profilePolylineChanged(const QVector<QPointF>& polyline);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    friend class WorkspaceMapOverlay;
    enum class Mode { Navigate, Gauge, Annotation, Profile };
    void paintOverlay(QPainter* painter);
    bool setMode(Mode mode);
    void setStatus(const QString& text);
    void syncModeActions();
    // The label under a viewport position (marker or its text), if any.
    QString annotationAt(const QPoint& viewportPosition) const;
    void refreshAnnotationList();
    void editSelectedAnnotation();
    bool sampleWithinGrid(const QPointF& point) const;
    bool physicalGridAvailable(QString* error = nullptr) const;
    bool handleSceneClick(const QPointF& scenePosition);

    QPointer<QGraphicsView> view_;
    QPointer<QGraphicsScene> scene_;
    QPointer<GridDataset> grid_;
    QPointer<ParameterSet> parameters_;
    QPointer<QGraphicsObject> overlay_, sourceOverlay_;
    QPointer<QToolBar> toolbar_;
    QComboBox* annotationChoice_ = nullptr;
    QToolButton* labelsButton_ = nullptr;
    QLabel* status_ = nullptr;
    QAction* sourcesAction_ = nullptr;
    QAction* profileAction_ = nullptr;
    QAction* gaugeAction_ = nullptr;
    QAction* labelAction_ = nullptr;
    QList<GaugeDefinition> gauges_;
    QList<WorkspaceAnnotation> annotations_;
    QVector<QPointF> profilePolyline_;
    QVector<QPointF> pendingPolyline_;
    QPolygonF coastOutline_;
    QVector<CoastMark> coastMarks_;
    std::optional<QPointF> coastHover_;
    QPainterPath analysisGesture_;
    QList<MarigramMarker> marigramMarkers_;
    double sourcesZ_ = 150.0;
    Mode mode_ = Mode::Navigate;
    bool showSources_ = true;
    bool showGauges_ = true;
    bool showAnnotations_ = true;
    bool destroying_ = false;
    bool consumeRelease_ = false;
};
