#pragma once

#include "model/BuildingLoadSeries.h"

#include <QPolygonF>
#include <QWidget>
#include <memory>

// Independent result map in recorded Cartesian metres. It owns only bounded
// display geometry copied from the admitted immutable run; no authoring model,
// current terrain or solver provider is consulted.
class BuildingResultMap final : public QWidget
{
    Q_OBJECT
public:
    static constexpr qsizetype MaximumVertices = 65536;
    static constexpr qsizetype MaximumObjects = MaximumVertices / 3;
    explicit BuildingResultMap(QWidget* parent = nullptr);
    bool setSeries(std::shared_ptr<const BuildingLoadSeries> series);
    bool selectObject(const QString& id);
    QString selectedObjectId() const { return selectedId_; }
    bool setSampleIndex(qsizetype index);
    qsizetype sampleIndex() const { return sampleIndex_; }
    void setComponent(BuildingLoadComponent component);
    BuildingLoadComponent component() const { return component_; }
    QString componentUnits() const;
    double displayedValue(const QString& id) const;
    QRectF recordedBounds() const { return bounds_; }
    qsizetype displayedVertexCount() const { return vertexCount_; }
    qsizetype displayedObjectCount() const { return objects_.size(); }
    QString statusText() const { return status_; }
    // Exposed mapping is also the interaction contract for headless tests.
    QPointF widgetPosition(const QPointF& recordedPoint) const;
    QString objectAtPosition(const QPointF& widgetPoint) const;

signals:
    void objectSelectionChanged(const QString& id);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    struct Object { QString id; QPolygonF footprint; double value = 0; };
    QRectF plotRect() const;
    QPolygonF displayPolygon(const Object& object) const;
    void updateValues();
    std::shared_ptr<const BuildingLoadSeries> series_;
    QVector<Object> objects_;
    QRectF bounds_;
    QString selectedId_, status_;
    qsizetype vertexCount_ = 0, sampleIndex_ = -1;
    BuildingLoadComponent component_ = BuildingLoadComponent::ForceX;
    double maximumAbsoluteValue_ = 0;
};
