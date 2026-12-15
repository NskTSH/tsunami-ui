#include "WorkspaceMapTools.h"
#include "DecimalSpinBox.h"

#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "solver/PreparedBuildingGeometry.h"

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
#include <QLineF>
#include <QMouseEvent>
#include <QFontMetricsF>
#include <QPainter>
#include <QMenu>
#include <QPainterPath>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <numbers>
#include "geo/Reprojection.h"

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
    explicit WorkspaceMapOverlay(WorkspaceMapTools* owner, bool sources = false)
        : owner_(owner), sources_(sources)
    {
        setAcceptedMouseButtons(Qt::NoButton);
        setData(0, sources ? MapOverlayRole::Sources : QStringLiteral("workspace-map-overlay"));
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
        if (!owner_) return;
        if (sources_) {
            painter->save();
            painter->setClipRect(bounds_, Qt::IntersectClip);
            painter->setRenderHint(QPainter::Antialiasing);
            QPen pen(QColor(180, 30, 30));
            pen.setCosmetic(true);
            pen.setWidthF(1.5);
            painter->setPen(pen);
            painter->setBrush(QColor(255, 70, 70, 32));
            for (const auto& polygon : owner_->sourcePolygons()) painter->drawPolygon(polygon);
            painter->restore();
        } else {
            owner_->paintOverlay(painter);
        }
    }
private:
    QPointer<WorkspaceMapTools> owner_;
    QRectF bounds_;
    bool sources_;
};

WorkspaceMapTools::WorkspaceMapTools(QGraphicsView* view, QGraphicsScene* scene,
                                   QObject* parent)
    : QObject(parent), view_(view), scene_(scene)
{
    toolbar_ = new QToolBar(tr("Analysis tools"), view);
    toolbar_->setObjectName(QStringLiteral("workspaceMapTools"));
    toolbar_->setMovable(false);
    toolbar_->setFloatable(false);
    // Actions live on the toolbar object; only the tools are shown on it. Finish,
    // Cancel and the hint appear on the map while a tool is active.
    const auto makeAction = [this](const QString& title, const QString& name, auto callback) {
        auto* action = new QAction(title, toolbar_);
        action->setObjectName(name);
        connect(action, &QAction::triggered, this, callback);
        return action;
    };
    profileAction_ = makeAction(tr("Profile"), QStringLiteral("drawMapProfileAction"), [this] { startProfilePicking(); });
    profileAction_->setToolTip(tr("Draw a profile line: click its vertices, Enter or double-click finishes, Esc cancels"));
    auto* clearProfile = makeAction(tr("Clear profile"), QStringLiteral("clearMapProfileAction"), [this] {
        cancelInteraction();
        if (!profilePolyline_.isEmpty()) {
            profilePolyline_.clear();
            refreshOverlay();
            emit profilePolylineChanged(profilePolyline_);
        }
    });
    auto* profileButton = new QToolButton(toolbar_);
    profileButton->setDefaultAction(profileAction_);
    profileButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    profileButton->setPopupMode(QToolButton::MenuButtonPopup);
    auto* profileMenu = new QMenu(profileButton);
    profileMenu->addAction(clearProfile);
    profileButton->setMenu(profileMenu);
    toolbar_->addWidget(profileButton);
    gaugeAction_ = makeAction(tr("Gauge"), QStringLiteral("placeMapGaugeAction"), [this] { startGaugePlacement(); });
    gaugeAction_->setToolTip(tr("Place a gauge: click a cell of the registered grid"));
    toolbar_->addAction(gaugeAction_);
    labelAction_ = makeAction(tr("Label"), QStringLiteral("addMapAnnotationAction"), [this] { startAnnotationPlacement(); });
    labelAction_->setToolTip(tr("Add a text label: click a cell. Double-click a label to edit it; right-click it to remove it."));
    for (QAction* mode : {profileAction_, gaugeAction_, labelAction_}) mode->setCheckable(true);
    // Existing labels are edited or removed from one menu.
    labelsButton_ = new QToolButton(toolbar_);
    labelsButton_->setObjectName(QStringLiteral("mapLabelsMenu"));
    labelsButton_->setDefaultAction(labelAction_);
    labelsButton_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    labelsButton_->setPopupMode(QToolButton::MenuButtonPopup);
    labelsButton_->setMenu(new QMenu(labelsButton_));
    toolbar_->addWidget(labelsButton_);
    annotationChoice_ = new QComboBox(toolbar_);
    annotationChoice_->setObjectName(QStringLiteral("mapAnnotationChoice"));
    annotationChoice_->hide();
    makeAction(tr("Edit label"), QStringLiteral("editMapAnnotationAction"), [this] { editSelectedAnnotation(); });
    makeAction(tr("Remove label"), QStringLiteral("removeMapAnnotationAction"), [this] {
        removeAnnotation(annotationChoice_->currentData().toString());
    });
    makeAction(tr("Finish"), QStringLiteral("finishMapProfileAction"), [this] { finishProfilePicking(); });
    makeAction(tr("Cancel"), QStringLiteral("cancelMapToolAction"), [this] { cancelInteraction(); });
    // Source visibility is the "Sources" layer of the layer tree.
    sourcesAction_ = makeAction(tr("Sources"), QStringLiteral("mapSourcesAction"),
                                [this](bool checked) { setSourcesVisible(checked); });
    sourcesAction_->setCheckable(true);
    sourcesAction_->setChecked(true);
    status_ = new QLabel(toolbar_);
    status_->setObjectName(QStringLiteral("mapToolsStatus"));
    status_->hide();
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
    if (sourceOverlay_) delete sourceOverlay_.data();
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
    if (gauges_ == gauges) return;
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

void WorkspaceMapTools::setSourcesZ(double z)
{
    sourcesZ_ = z;
    if (sourceOverlay_) sourceOverlay_->setZValue(z);
}

void WorkspaceMapTools::setAnalysisOutlines(const QPolygonF& coast, const QPainterPath& gesture)
{
    coastOutline_ = coast;
    analysisGesture_ = gesture;
    refreshOverlay();
}

void WorkspaceMapTools::setCoastMarks(const QVector<CoastMark>& marks)
{
    const bool same = marks.size() == coastMarks_.size() &&
        std::equal(marks.cbegin(), marks.cend(), coastMarks_.cbegin(), [](const CoastMark& a, const CoastMark& b) {
            return a.point == b.point && a.label == b.label && a.start == b.start;
        });
    if (same) return;
    coastMarks_ = marks;
    refreshOverlay();
}

void WorkspaceMapTools::setCoastHover(const std::optional<QPointF>& point)
{
    if (point == coastHover_) return;
    coastHover_ = point;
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
    if (annotations_ == annotations) return;
    annotations_ = annotations;
    refreshAnnotationList();
    refreshOverlay();
}

void WorkspaceMapTools::setProfilePolyline(const QVector<QPointF>& points)
{
    if (profilePolyline_ == points) return;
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
    syncModeActions();
    emit toolStateChanged();
    return true;
}

void WorkspaceMapTools::setStatus(const QString& text)
{
    if (status_) status_->setText(text);
    emit toolStateChanged();
}

QString WorkspaceMapTools::statusText() const { return status_ ? status_->text() : QString(); }

void WorkspaceMapTools::syncModeActions()
{
    const std::pair<QAction*, Mode> modes[]{{profileAction_, Mode::Profile}, {gaugeAction_, Mode::Gauge},
                                            {labelAction_, Mode::Annotation}};
    for (const auto& [action, mode] : modes) {
        if (!action) continue;
        const QSignalBlocker blocker(action);
        action->setChecked(mode_ == mode);
    }
}

void WorkspaceMapTools::finishTool()
{
    if (mode_ == Mode::Profile) finishProfilePicking();
}

QString WorkspaceMapTools::annotationAt(const QPoint& viewportPosition) const
{
    // The marker is drawn at the label's sample; its text runs up and right of it.
    constexpr int Reach = 8;
    QString found;
    int best = Reach * Reach + 1;
    for (const auto& annotation : annotations_) {
        if (!sampleWithinGrid({annotation.x, annotation.y})) continue;
        const QPoint marker = view_->mapFromScene(sampleToScene({annotation.x, annotation.y}));
        const QPoint delta = viewportPosition - marker;
        const QRect text(marker + QPoint(6, -6 - view_->fontMetrics().ascent()),
                         QSize(view_->fontMetrics().horizontalAdvance(annotation.text), view_->fontMetrics().height()));
        const int distance = QPoint::dotProduct(delta, delta);
        if (distance < best || (found.isEmpty() && text.contains(viewportPosition))) {
            best = std::min(best, distance);
            found = annotation.id;
        }
    }
    return found;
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
    // Gauge coordinates are in the registered raster's own CRS and the backend
    // resolves them to cells (GaugeDefinition), whatever coordinate system the
    // solver integrates in: a Cartesian run on a lon/lat raster places gauges too.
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

void WorkspaceMapTools::setMarigramMarkers(const QList<MarigramMarker>& markers)
{
    marigramMarkers_ = markers;
    refreshOverlay();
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

std::optional<double> WorkspaceMapTools::sceneDistanceKm(const GridDataset* grid, const QString& crs,
                                                         bool spherical, QPointF from, QPointF to)
{
    if (!grid || !grid->isGeoreferenced() || !std::isfinite(grid->cellSize()) || grid->cellSize() <= 0.0)
        return std::nullopt;
    const double cell = grid->cellSize();
    const double xll = grid->xllCorner(), yll = grid->yllCorner();
    const double width = grid->cols() * cell, height = grid->rows() * cell;
    // Match the tile view's legacy ASC convention for undeclared sea grids.
    // Small local grids at the origin retain Cartesian distances.
    const bool legacyDegrees = (std::abs(xll) >= 1e-9 || std::abs(yll) >= 1e-9) &&
        xll >= -180.0 && xll + width <= 180.0 && yll >= -90.0 && yll + height <= 90.0 &&
        cell <= 0.5 && width >= 0.05 && height >= 0.05;
    const bool mercator = crs == QStringLiteral("EPSG:3857");
    const bool degrees = crs == QStringLiteral("EPSG:4326") || crs == QStringLiteral("OGC:CRS84") ||
                         (crs.isEmpty() && (spherical || legacyDegrees));
    if (!mercator && !degrees) {
        if (!crs.isEmpty() && !PreparedBuildingGeometry::metricCrsSupported(crs)) return std::nullopt;
        return QLineF(from, to).length() * cell / 1000.0;
    }

    const auto lonLat = [grid, cell, mercator](const QPointF& point) {
        const double x = grid->xllCorner() + cell * point.x();
        const double y = grid->yllCorner() + cell * (grid->rows() - point.y());
        return mercator ? Reprojection::mercatorToLonLat(x, y) : std::pair{x, y};
    };
    const auto [lon1, lat1] = lonLat(from);
    const auto [lon2, lat2] = lonLat(to);
    if (!std::isfinite(lon1) || !std::isfinite(lon2) || !(std::abs(lat1) <= 90 && std::abs(lat2) <= 90))
        return std::nullopt;
    constexpr double rad = std::numbers::pi / 180.0;
    const double halfLatitude = std::sin((lat2 - lat1) * rad / 2.0);
    const double halfLongitude = std::sin((lon2 - lon1) * rad / 2.0);
    const double haversine = halfLatitude * halfLatitude +
        std::cos(lat1 * rad) * std::cos(lat2 * rad) * halfLongitude * halfLongitude;
    constexpr double earthRadiusKm = 6371.0;
    return 2.0 * earthRadiusKm * std::asin(std::sqrt(std::clamp(haversine, 0.0, 1.0)));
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
        setStatus(tr("Label added. Double-click it to change its text or position."));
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
    // Labels are edited where they are: double-click edits, right-click offers Edit/Remove.
    if (mode_ == Mode::Navigate && showAnnotations_ &&
        (event->type() == QEvent::MouseButtonDblClick || event->type() == QEvent::MouseButtonPress)) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        const bool edit = event->type() == QEvent::MouseButtonDblClick && mouse->button() == Qt::LeftButton;
        const bool menu = event->type() == QEvent::MouseButtonPress && mouse->button() == Qt::RightButton;
        const QString id = (edit || menu) ? annotationAt(mouse->position().toPoint()) : QString();
        if (!id.isEmpty()) {
            annotationChoice_->setCurrentIndex(annotationChoice_->findData(id));
            consumeRelease_ = true;
            if (edit) {
                editSelectedAnnotation();
            } else {
                QMenu context;
                context.addAction(tr("Edit label..."), this, [this] { editSelectedAnnotation(); });
                context.addAction(tr("Remove label"), this, [this, id] { removeAnnotation(id); });
                context.exec(mouse->globalPosition().toPoint());
            }
            return true;
        }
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
    const auto refresh = [this](QPointer<QGraphicsObject>& slot, bool sources, double z, bool visible) {
        if (!slot) {
            auto* item = new WorkspaceMapOverlay(this, sources);
            slot = item;
            scene_->addItem(item);
            connect(item, &QObject::destroyed, this, [this] {
                if (!destroying_) QTimer::singleShot(0, this, &WorkspaceMapTools::refreshOverlay);
            });
        }
        slot->setZValue(z);
        slot->setVisible(visible);
        static_cast<WorkspaceMapOverlay*>(slot.data())->setBounds(scene_->sceneRect());
        slot->update();
    };
    refresh(sourceOverlay_, true, sourcesZ_, showSources_);
    const double toolsZ = 10.0 * static_cast<double>(WorkspaceDocument::MaximumLayers) + 1010.0;
    refresh(overlay_, false, toolsZ, true);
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
    if (!labelsButton_) return;
    // One submenu per label: Edit... and Remove.
    QMenu* menu = labelsButton_->menu();
    menu->clear();
    qDeleteAll(menu->findChildren<QMenu*>(Qt::FindDirectChildrenOnly));
    for (const auto& annotation : annotations_) {
        const QString id = annotation.id;
        auto* item = new QMenu(annotation.text.left(40), menu);
        menu->addMenu(item);
        item->addAction(tr("Edit..."), this, [this, id] {
            annotationChoice_->setCurrentIndex(annotationChoice_->findData(id));
            editSelectedAnnotation();
        });
        item->addAction(tr("Remove"), this, [this, id] { removeAnnotation(id); });
    }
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
    auto* column = new DecimalSpinBox;
    auto* row = new DecimalSpinBox;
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
    QPen outline(QColor(10, 78, 105), 2.0);
    outline.setCosmetic(true);
    painter->setPen(outline);
    painter->setBrush(QColor(90, 190, 225, 28));
    if (!coastOutline_.isEmpty()) painter->drawPolygon(coastOutline_);
    outline.setStyle(Qt::DashLine);
    painter->setPen(outline);
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(analysisGesture_);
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
    // Coast polygon vertices: handles that are dragged on the map.
    painter->setPen(QPen(QColor(10, 78, 105), 1.5));
    painter->setBrush(Qt::white);
    for (const QPointF& vertex : coastOutline_)
        painter->drawRect(QRectF(transform.map(vertex) - QPointF(4.0, 4.0), QSizeF(8.0, 8.0)));
    // The coastal histogram: the start (green circle) and the end (dark red
    // square) of each stretch, the bar under the pointer as an orange ring.
    QFont markFont = painter->font();
    markFont.setBold(true);
    const QFontMetricsF markMetrics(markFont);
    // A label that would leave the map on the right is put left of its mark.
    const double rightEdge = transform.mapRect(scene_->sceneRect()).right();
    for (const auto& mark : coastMarks_) {
        const QPointF point = transform.map(mark.point);
        const QColor color = mark.start ? QColor(0, 140, 60) : QColor(150, 20, 20);
        painter->setPen(QPen(Qt::white, 1.5));
        painter->setBrush(color);
        if (mark.start) painter->drawEllipse(point, 6.0, 6.0);
        else painter->drawRect(QRectF(point - QPointF(5.0, 5.0), QSizeF(10.0, 10.0)));
        const double width = markMetrics.horizontalAdvance(mark.label);
        const double left = point.x() + 9.0 + width > rightEdge ? point.x() - 9.0 - width : point.x() + 9.0;
        QPainterPath text;
        text.addText(QPointF(left, point.y() - 8.0), markFont, mark.label);
        painter->setPen(QPen(QColor(255, 255, 255, 230), 3.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(text);
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        painter->drawPath(text);
    }
    if (coastHover_) {
        painter->setPen(QPen(QColor(255, 140, 0), 2.5));
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(transform.map(*coastHover_), 9.0, 9.0);
    }
    for (const auto& point : marigramMarkers_) {
        const QPointF center = transform.map(point.position);
        const QRectF disc(center - QPointF(9, 9), QSizeF(18, 18));
        painter->setPen(QPen(Qt::white, 1.5));
        painter->setBrush(point.color);
        painter->drawEllipse(disc);
        painter->drawText(disc, Qt::AlignCenter, QString::number(point.number));
    }
    painter->restore();
}
