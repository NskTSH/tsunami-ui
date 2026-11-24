#include "WorkspaceMapTools.h"

#include "model/GridDataset.h"
#include "model/ParameterSet.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGraphicsObject>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolBar>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
bool Fail(QString* error, const QString& text)
{
    if (error) *error = text;
    return false;
}
bool FinitePoint(const QPointF& point)
{
    return std::isfinite(point.x()) && std::isfinite(point.y());
}
}

class WorkspaceMapOverlay final : public QGraphicsObject
{
public:
    explicit WorkspaceMapOverlay(WorkspaceMapTools* owner) : owner_(owner)
    {
        setAcceptedMouseButtons(Qt::NoButton);
        setZValue(150.0);
        setData(0, QStringLiteral("workspace-map-overlay"));
    }
    QRectF boundingRect() const override { return bounds_; }
    void setBounds(const QRectF& bounds)
    {
        if (bounds == bounds_) return;
        prepareGeometryChange();
        bounds_ = bounds;
    }
    void paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) override
    {
        if (owner_) owner_->paintOverlay(painter);
    }
private:
    QPointer<WorkspaceMapTools> owner_;
    QRectF bounds_;
};

WorkspaceMapTools::WorkspaceMapTools(QGraphicsView* view, QGraphicsScene* scene,
                                   QObject* parent)
    : QObject(parent), view_(view), scene_(scene)
{
    toolbar_ = new QToolBar(tr("Map annotations and profiles"), view);
    toolbar_->setObjectName(QStringLiteral("workspaceMapTools"));
    const auto addAction = [this](const QString& title, const QString& name, auto callback) {
        QAction* action = toolbar_->addAction(title);
        action->setObjectName(name);
        connect(action, &QAction::triggered, this, callback);
        return action;
    };
    addAction(tr("Place gauge"), QStringLiteral("placeMapGaugeAction"), [this] { startGaugePlacement(); });
    addAction(tr("Add label"), QStringLiteral("addMapAnnotationAction"), [this] { startAnnotationPlacement(); });
    annotationChoice_ = new QComboBox;
    annotationChoice_->setObjectName(QStringLiteral("mapAnnotationChoice"));
    annotationChoice_->setMinimumContentsLength(12);
    toolbar_->addWidget(annotationChoice_);
    addAction(tr("Edit label"), QStringLiteral("editMapAnnotationAction"), [this] { editSelectedAnnotation(); });
    addAction(tr("Remove label"), QStringLiteral("removeMapAnnotationAction"), [this] {
        removeAnnotation(annotationChoice_->currentData().toString());
    });
    toolbar_->addSeparator();
    addAction(tr("Draw profile"), QStringLiteral("drawMapProfileAction"), [this] { startProfilePicking(); });
    addAction(tr("Finish"), QStringLiteral("finishMapProfileAction"), [this] { finishProfilePicking(); });
    addAction(tr("Clear profile"), QStringLiteral("clearMapProfileAction"), [this] {
        cancelInteraction();
        if (!profilePolyline_.isEmpty()) {
            profilePolyline_.clear();
            refreshOverlay();
            emit profilePolylineChanged(profilePolyline_);
        }
    });
    sourcesAction_ = addAction(tr("Sources"), QStringLiteral("mapSourcesAction"),
                               [this](bool checked) { setSourcesVisible(checked); });
    sourcesAction_->setCheckable(true);
    sourcesAction_->setChecked(true);
    addAction(tr("Cancel"), QStringLiteral("cancelMapToolAction"), [this] { cancelInteraction(); });
    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("mapToolsStatus"));
    toolbar_->addWidget(status_);
    if (view_) {
        view_->viewport()->installEventFilter(this);
        view_->installEventFilter(this);
    }
    if (scene_) {
        connect(scene_, &QGraphicsScene::sceneRectChanged, this, [this] { refreshOverlay(); });
    }
    refreshAnnotationList();
    refreshOverlay();
}

WorkspaceMapTools::~WorkspaceMapTools()
{
    destroying_ = true;
    if (view_) {
        view_->viewport()->removeEventFilter(this);
        view_->removeEventFilter(this);
        view_->viewport()->unsetCursor();
    }
    if (overlay_) delete overlay_.data();
    if (toolbar_) delete toolbar_.data();
}

QWidget* WorkspaceMapTools::toolsWidget() const { return toolbar_.data(); }

void WorkspaceMapTools::setGridDataset(GridDataset* grid)
{
    if (grid_) disconnect(grid_, nullptr, this, nullptr);
    grid_ = grid;
    if (grid_) connect(grid_, &GridDataset::dataLoaded, this, [this] { refreshOverlay(); });
    cancelInteraction();
    refreshOverlay();
}

void WorkspaceMapTools::setParameterSet(ParameterSet* parameters)
{
    if (parameters_) disconnect(parameters_, nullptr, this, nullptr);
    parameters_ = parameters;
    if (parameters_) connect(parameters_, &ParameterSet::parameterChanged, this, [this] { refreshOverlay(); });
    refreshOverlay();
}

void WorkspaceMapTools::setGauges(const QList<GaugeDefinition>& gauges)
{
    gauges_ = gauges;
    refreshOverlay();
}

void WorkspaceMapTools::setSourcesVisible(bool visible)
{
    showSources_ = visible;
    const QSignalBlocker blocker(sourcesAction_);
    sourcesAction_->setChecked(visible);
    refreshOverlay();
}

void WorkspaceMapTools::setLayerVisibility(bool gauges, bool annotations)
{
    showGauges_ = gauges;
    showAnnotations_ = annotations;
    refreshOverlay();
}

void WorkspaceMapTools::setAnnotations(const QList<WorkspaceAnnotation>& annotations)
{
    annotations_ = annotations;
    refreshAnnotationList();
    refreshOverlay();
}

void WorkspaceMapTools::setProfilePolyline(const QVector<QPointF>& points)
{
    profilePolyline_ = points;
    refreshOverlay();
}

bool WorkspaceMapTools::sampleWithinGrid(const QPointF& point) const
{
    if (!scene_ || !FinitePoint(point)) return false;
    const QRectF area = scene_->sceneRect();
    return point.x() >= 0.0 && point.y() >= 0.0 &&
        point.x() <= area.width() - 1.0 && point.y() <= area.height() - 1.0;
}

bool WorkspaceMapTools::addAnnotation(const QString& text, const QPointF& sample, QString* error)
{
    if (text.trimmed().isEmpty() || text.size() > 4096 || !sampleWithinGrid(sample))
        return Fail(error, tr("A label needs 1–4096 characters and a point inside the displayed grid."));
    if (annotations_.size() >= WorkspaceDocument::MaximumAnnotations)
        return Fail(error, tr("The annotation limit has been reached."));
    annotations_.append({QUuid::createUuid().toString(QUuid::WithoutBraces), text, sample.x(), sample.y()});
    refreshAnnotationList();
    annotationChoice_->setCurrentIndex(annotationChoice_->count() - 1);
    refreshOverlay();
    if (error) error->clear();
    emit annotationsChanged(annotations_);
    return true;
}

bool WorkspaceMapTools::updateAnnotation(const WorkspaceAnnotation& annotation, QString* error)
{
    if (annotation.text.trimmed().isEmpty() || annotation.text.size() > 4096 ||
        !sampleWithinGrid({annotation.x, annotation.y}))
        return Fail(error, tr("A label needs valid text and grid sample coordinates."));
    for (auto& current : annotations_) {
        if (current.id != annotation.id) continue;
        current = annotation;
        refreshAnnotationList();
        refreshOverlay();
        if (error) error->clear();
        emit annotationsChanged(annotations_);
        return true;
    }
    return Fail(error, tr("The selected annotation no longer exists."));
}

bool WorkspaceMapTools::removeAnnotation(const QString& id)
{
    for (qsizetype index = 0; index < annotations_.size(); ++index) {
        if (annotations_.at(index).id != id) continue;
        annotations_.removeAt(index);
        refreshAnnotationList();
        refreshOverlay();
        emit annotationsChanged(annotations_);
        return true;
    }
    return false;
}

bool WorkspaceMapTools::setMode(Mode mode)
{
    if (mode != Mode::Navigate) {
        bool allowed = true;
        emit interactionStarted(&allowed);
        if (!allowed) return false;
    }
    mode_ = mode;
    if (view_) {
        if (mode == Mode::Navigate) view_->viewport()->unsetCursor();
        else view_->viewport()->setCursor(Qt::CrossCursor);
        view_->setFocus();
    }
    return true;
}

void WorkspaceMapTools::setStatus(const QString& text)
{
    if (status_) status_->setText(text);
}

void WorkspaceMapTools::startGaugePlacement()
{
    cancelInteraction();
    QString error;
    if (!physicalGridAvailable(&error)) { setStatus(error); return; }
    if (!setMode(Mode::Gauge)) return;
    setStatus(tr("Click a registered grid cell; Esc cancels."));
}

void WorkspaceMapTools::startAnnotationPlacement()
{
    cancelInteraction();
    if (!setMode(Mode::Annotation)) return;
    setStatus(tr("Click a grid cell to add a label; Esc cancels."));
}

void WorkspaceMapTools::startProfilePicking()
{
    cancelInteraction();
    if (!setMode(Mode::Profile)) return;
    setStatus(tr("Click profile vertices, then Finish or Enter; Esc cancels."));
}

bool WorkspaceMapTools::finishProfilePicking()
{
    if (mode_ != Mode::Profile) return false;
    if (pendingPolyline_.size() < 2) { setStatus(tr("A profile needs at least two distinct points.")); return false; }
    profilePolyline_ = std::move(pendingPolyline_);
    pendingPolyline_.clear();
    setMode(Mode::Navigate);
    setStatus({});
    refreshOverlay();
    emit profilePolylineChanged(profilePolyline_);
    return true;
}

void WorkspaceMapTools::cancelInteraction()
{
    pendingPolyline_.clear();
    setMode(Mode::Navigate);
    setStatus({});
    refreshOverlay();
}

bool WorkspaceMapTools::physicalGridAvailable(QString* error) const
{
    if (!grid_ || !grid_->isLoaded() || !grid_->isGeoreferenced() ||
        !std::isfinite(grid_->cellSize()) || grid_->cellSize() <= 0.0)
        return Fail(error, tr("Gauge placement requires a registered ASC grid."));
    if (parameters_ && parameters_->coordSystem() == CoordSystem::Cartesian) {
        const double cell = grid_->cellSize();
        const double tolerance = 1e-12 * std::max(1.0, std::abs(cell));
        if (!std::isfinite(parameters_->deltaXStep()) || !std::isfinite(parameters_->deltaYStep()) ||
            parameters_->deltaXType() != 0 || parameters_->deltaYType() != 0 ||
            std::abs(parameters_->deltaXStep() - cell) > tolerance ||
            std::abs(parameters_->deltaYStep() - cell) > tolerance)
            return Fail(error, tr("Gauge placement requires Cartesian spacing matching the ASC registration."));
    }
    return true;
}

bool WorkspaceMapTools::gaugeCoordinateAt(const QPointF& scenePosition, QPointF* world,
                                         QString* error) const
{
    if (!world || !physicalGridAvailable(error)) return false;
    if (!FinitePoint(scenePosition) || scenePosition.x() < 0 || scenePosition.y() < 0 ||
        scenePosition.x() >= grid_->cols() || scenePosition.y() >= grid_->rows())
        return Fail(error, tr("Choose a point inside the registered grid."));
    const int column = static_cast<int>(std::floor(scenePosition.x()));
    const int row = static_cast<int>(std::floor(scenePosition.y()));
    if (!grid_->isValidCell(row, column))
        return Fail(error, tr("An observation point cannot be placed on NoData."));
    const QPointF candidate(grid_->xllCorner() + (static_cast<double>(column) + 0.5) * grid_->cellSize(),
                            grid_->yllCorner() + (static_cast<double>(grid_->rows() - row) - 0.5) * grid_->cellSize());
    if (!FinitePoint(candidate)) return Fail(error, tr("Gauge coordinates exceed the numeric range."));
    *world = candidate;
    if (error) error->clear();
    return true;
}

bool WorkspaceMapTools::worldToScene(const QPointF& world, QPointF* scenePosition) const
{
    if (!scenePosition || !physicalGridAvailable() || !FinitePoint(world)) return false;
    const QPointF candidate((world.x() - grid_->xllCorner()) / grid_->cellSize(),
                            static_cast<double>(grid_->rows()) - (world.y() - grid_->yllCorner()) / grid_->cellSize());
    if (!FinitePoint(candidate)) return false;
    *scenePosition = candidate;
    return true;
}

QVector<QPolygonF> WorkspaceMapTools::sourcePolygons() const
{
    QVector<QPolygonF> polygons;
    if (!parameters_ || !physicalGridAvailable()) return polygons;
    for (const auto& source : parameters_->sources()) {
        if (source.type != 0 || !ParameterSet::validateSource(source)) continue;
        const double angle = source.angle * std::numbers::pi / 180.0;
        QPolygonF polygon;
        for (int vertex = 0; vertex < 64; ++vertex) {
            const double theta = static_cast<double>(vertex) * 2.0 * std::numbers::pi / 64.0;
            const double x = source.radius1 * std::cos(theta);
            const double y = source.radius2 * std::sin(theta);
            const QPointF world(source.centerX + x * std::cos(angle) - y * std::sin(angle),
                                 source.centerY + x * std::sin(angle) + y * std::cos(angle));
            QPointF point;
            if (!worldToScene(world, &point)) { polygon.clear(); break; }
            polygon.append(point);
        }
        if (!polygon.isEmpty()) polygons.append(polygon);
    }
    return polygons;
}

bool WorkspaceMapTools::handleSceneClick(const QPointF& position)
{
    if (!scene_ || !scene_->sceneRect().contains(position) || !FinitePoint(position)) {
        setStatus(tr("Choose a point inside the displayed grid."));
        return true;
    }
    if (mode_ == Mode::Gauge) {
        QPointF world;
        QString error;
        if (!gaugeCoordinateAt(position, &world, &error)) { setStatus(error); return true; }
        setMode(Mode::Navigate);
        setStatus({});
        emit gaugePlaced(world.x(), world.y());
        return true;
    }
    const QRectF area = scene_->sceneRect();
    if (area.width() < 1 || area.height() < 1) return true;
    const QPointF sample(std::clamp(position.x() - 0.5, 0.0, area.width() - 1.0),
                         std::clamp(position.y() - 0.5, 0.0, area.height() - 1.0));
    if (mode_ == Mode::Annotation) {
        QString error;
        if (!addAnnotation(tr("Annotation %1").arg(annotations_.size() + 1), sample, &error)) {
            setStatus(error);
            return true;
        }
        setMode(Mode::Navigate);
        setStatus(tr("Label added. Select Edit label to change text or sample coordinates."));
    } else if (mode_ == Mode::Profile) {
        if (pendingPolyline_.size() >= WorkspaceDocument::MaximumProfileVertices) {
            setStatus(tr("A profile supports at most %1 vertices.").arg(WorkspaceDocument::MaximumProfileVertices));
            return true;
        }
        if (pendingPolyline_.isEmpty() || pendingPolyline_.last() != sample) pendingPolyline_.append(sample);
        refreshOverlay();
    }
    return true;
}

bool WorkspaceMapTools::eventFilter(QObject* watched, QEvent* event)
{
    if (!view_) return QObject::eventFilter(watched, event);
    if ((watched == view_ || watched == view_->viewport()) && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (mode_ != Mode::Navigate && key->key() == Qt::Key_Escape) { cancelInteraction(); return true; }
        if (mode_ == Mode::Profile && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
            finishProfilePicking();
            return true;
        }
    }
    if (watched != view_->viewport()) return QObject::eventFilter(watched, event);
    if (event->type() == QEvent::MouseButtonRelease && consumeRelease_) {
        consumeRelease_ = false;
        return true;
    }
    if (mode_ != Mode::Navigate && event->type() == QEvent::MouseButtonDblClick) {
        consumeRelease_ = true;
        if (mode_ == Mode::Profile) finishProfilePicking();
        return true;
    }
    if (mode_ != Mode::Navigate && event->type() == QEvent::MouseButtonPress) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::RightButton) { cancelInteraction(); consumeRelease_ = true; return true; }
        if (mouse->button() == Qt::LeftButton) {
            consumeRelease_ = true;
            return handleSceneClick(view_->mapToScene(mouse->position().toPoint()));
        }
    }
    return QObject::eventFilter(watched, event);
}

void WorkspaceMapTools::refreshOverlay()
{
    if (destroying_ || !scene_) return;
    if (!overlay_) {
        auto* item = new WorkspaceMapOverlay(this);
        overlay_ = item;
        scene_->addItem(item);
        connect(item, &QObject::destroyed, this, [this] {
            if (!destroying_) QTimer::singleShot(0, this, [this] { refreshOverlay(); });
        });
    }
    static_cast<WorkspaceMapOverlay*>(overlay_.data())->setBounds(scene_->sceneRect());
    overlay_->update();
}

void WorkspaceMapTools::refreshAnnotationList()
{
    const QString selected = annotationChoice_->currentData().toString();
    const QSignalBlocker blocker(annotationChoice_);
    annotationChoice_->clear();
    for (const auto& annotation : annotations_)
        annotationChoice_->addItem(annotation.text.left(40), annotation.id);
    const int index = annotationChoice_->findData(selected);
    if (index >= 0) annotationChoice_->setCurrentIndex(index);
}

void WorkspaceMapTools::editSelectedAnnotation()
{
    const QString id = annotationChoice_->currentData().toString();
    const auto found = std::find_if(annotations_.cbegin(), annotations_.cend(), [&id](const auto& item) { return item.id == id; });
    if (found == annotations_.cend()) { setStatus(tr("Select an annotation to edit.")); return; }
    WorkspaceAnnotation edited = *found;
    QDialog dialog(view_);
    dialog.setWindowTitle(tr("Edit map annotation"));
    auto* form = new QFormLayout(&dialog);
    auto* text = new QLineEdit(edited.text);
    text->setMaxLength(4096);
    auto* column = new QDoubleSpinBox;
    auto* row = new QDoubleSpinBox;
    column->setDecimals(6); row->setDecimals(6);
    column->setRange(0, scene_ ? std::max(0.0, scene_->sceneRect().width() - 1.0) : 0.0);
    row->setRange(0, scene_ ? std::max(0.0, scene_->sceneRect().height() - 1.0) : 0.0);
    column->setValue(edited.x); row->setValue(edited.y);
    form->addRow(tr("Text"), text);
    form->addRow(tr("Column (sample coordinate)"), column);
    form->addRow(tr("Row (sample coordinate)"), row);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    edited.text = text->text(); edited.x = column->value(); edited.y = row->value();
    QString error;
    updateAnnotation(edited, &error);
    setStatus(error);
}

void WorkspaceMapTools::paintOverlay(QPainter* painter)
{
    if (!scene_) return;
    painter->save();
    painter->setClipRect(scene_->sceneRect(), Qt::IntersectClip);
    painter->setRenderHint(QPainter::Antialiasing);
    QPen sourcePen(QColor(180, 30, 30)); sourcePen.setCosmetic(true); sourcePen.setWidthF(1.5);
    if (showSources_) {
        painter->setPen(sourcePen);
        painter->setBrush(QColor(255, 70, 70, 32));
        for (const auto& polygon : sourcePolygons()) painter->drawPolygon(polygon);
    }
    QPen profilePen(QColor(160, 30, 220)); profilePen.setCosmetic(true); profilePen.setWidthF(2.0);
    painter->setPen(profilePen);
    painter->setBrush(Qt::NoBrush);
    const auto& line = mode_ == Mode::Profile ? pendingPolyline_ : profilePolyline_;
    QPainterPath path;
    for (qsizetype index = 0; index < line.size(); ++index) {
        const QPointF point = sampleToScene(line.at(index));
        if (index == 0) path.moveTo(point); else path.lineTo(point);
    }
    painter->drawPath(path);
    const QTransform transform = painter->worldTransform();
    painter->resetTransform();
    const auto marker = [painter, &transform](const QPointF& scenePosition, const QString& label, const QColor& color) {
        const QPointF point = transform.map(scenePosition);
        painter->setPen(QPen(color, 1.7));
        painter->setBrush(QColor(255, 255, 255, 210));
        painter->drawEllipse(point, 3.5, 3.5);
        painter->drawText(point + QPointF(6, -6), label);
    };
    if (showGauges_) {
        for (const auto& gauge : gauges_) {
            QPointF point;
            if (worldToScene({gauge.x, gauge.y}, &point)) marker(point, gauge.id, QColor(15, 60, 160));
        }
    }
    if (showAnnotations_) {
        for (const auto& annotation : annotations_)
            if (sampleWithinGrid({annotation.x, annotation.y}))
                marker(sampleToScene({annotation.x, annotation.y}), annotation.text, QColor(90, 35, 5));
    }
    for (const auto& point : line) marker(sampleToScene(point), {}, QColor(160, 30, 220));
    painter->restore();
}
