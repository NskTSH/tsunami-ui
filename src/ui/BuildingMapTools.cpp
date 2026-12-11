#include "BuildingMapTools.h"
#include "model/GridDataset.h"
#include "model/WorkspaceDocument.h"
#include "solver/PreparedBuildingGeometry.h"

#include <QAction>
#include <QGraphicsObject>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolBar>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
bool Finite(const QPointF& p) { return std::isfinite(p.x()) && std::isfinite(p.y()); }
}

class BuildingMapOverlay final : public QGraphicsObject
{
public:
    explicit BuildingMapOverlay(BuildingMapTools* owner) : owner_(owner)
    {
        setAcceptedMouseButtons(Qt::NoButton);
        setZValue(10.0 * static_cast<double>(WorkspaceDocument::MaximumLayers) + 1000.0);
        setData(0, "building-map-overlay");
    }
    QRectF boundingRect() const override { return bounds_; }
    void setBounds(const QRectF& bounds)
    { if (bounds != bounds_) { prepareGeometryChange(); bounds_ = bounds; } }
    void paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) override
    { if (owner_) owner_->paintOverlay(painter); }
private:
    QPointer<BuildingMapTools> owner_;
    QRectF bounds_;
};

BuildingMapTools::BuildingMapTools(QGraphicsView* view, QGraphicsScene* scene, QObject* parent)
    : QObject(parent), view_(view), scene_(scene)
{
    toolbar_ = new QToolBar(tr("Building tools"), view);
    toolbar_->setObjectName("buildingMapTools");
    toolbar_->setMovable(false); toolbar_->setFloatable(false);
    // The modes are shown; Finish, Remove and Cancel appear on the map while a
    // tool is active (and answer Enter, Delete and Esc).
    const QString legend = tr("Blue: source contour, orange: mapped cells, red: exterior faces.");
    const auto action = [this, &legend](const QString& label, const QString& name, auto callback, bool editing,
                                        bool shown, std::optional<Mode> mode = std::nullopt) {
        auto* item = new QAction(label, toolbar_); item->setObjectName(name);
        connect(item, &QAction::triggered, this, callback);
        if (editing) editingActions_.append(item);
        if (shown) { toolbar_->addAction(item); item->setToolTip(label + QStringLiteral(". ") + legend); }
        if (mode) { item->setCheckable(true); modeActions_.append({item, *mode}); }
    };
    action(tr("Navigate"), "buildingMapNavigate", [this] { discardInteraction(); }, false, false);
    action(tr("Select"), "buildingMapSelect", [this] { setMode(Mode::Select); }, true, true, Mode::Select);
    action(tr("Draw building"), "buildingMapDraw", [this] { setMode(Mode::Draw); }, true, true, Mode::Draw);
    action(tr("Move vertex"), "buildingMapMoveVertex", [this] { setMode(Mode::MoveVertex); }, true, true, Mode::MoveVertex);
    action(tr("Move building"), "buildingMapMoveBuilding", [this] { setMode(Mode::MoveBuilding); }, true, true, Mode::MoveBuilding);
    action(tr("Finish"), "buildingMapFinish", [this] { finishPolygon(); }, true, false);
    action(tr("Remove"), "buildingMapRemove", [this] { removeSelected(); }, true, false);
    action(tr("Cancel"), "buildingMapCancel", [this] { discardInteraction(); }, false, false);
    auto* legendLabel = new QLabel(legend, toolbar_); legendLabel->setObjectName("buildingMapLegend"); legendLabel->hide();
    status_ = new QLabel(toolbar_); status_->setObjectName("buildingMapStatus"); status_->hide();
    if (view_) { view_->installEventFilter(this); view_->viewport()->installEventFilter(this); }
    if (scene_) connect(scene_, &QGraphicsScene::sceneRectChanged, this, [this] { refreshOverlay(); });
    updateActions(); refreshOverlay();
}

BuildingMapTools::~BuildingMapTools()
{
    destroying_ = true;
    if (view_) { view_->removeEventFilter(this); view_->viewport()->removeEventFilter(this); view_->viewport()->unsetCursor(); }
    if (overlay_) delete overlay_.data();
    if (toolbar_) delete toolbar_.data();
}
QWidget* BuildingMapTools::toolsWidget() const { return toolbar_.data(); }
QString BuildingMapTools::statusText() const { return status_ ? status_->text() : QString(); }
void BuildingMapTools::setStatus(const QString& text)
{ if (status_) status_->setText(text); syncModeActions(); emit toolStateChanged(); }
void BuildingMapTools::syncModeActions()
{ for (const auto& [action, mode] : modeActions_) if (action) { const QSignalBlocker blocker(action); action->setChecked(mode_ == mode); } }
bool BuildingMapTools::toolActive() const { return mode_ != Mode::Navigate || hasPendingInteraction(); }
bool BuildingMapTools::canFinishTool() const { return mode_ == Mode::Draw; }
bool BuildingMapTools::canRemoveTool() const { return mode_ != Mode::Draw && mode_ != Mode::Navigate && selectedBuilding(); }
bool BuildingMapTools::fail(QString* error, const QString& text)
{ if (error) *error = text; setStatus(text); emit validationFailed(text); return false; }
bool BuildingMapTools::registrationAvailable() const
{
    return grid_ && grid_->isLoaded() && grid_->isGeoreferenced() && grid_->rows() > 0 && grid_->cols() > 0 &&
        std::isfinite(grid_->xllCorner()) && std::isfinite(grid_->yllCorner()) &&
        std::isfinite(grid_->cellSize()) && grid_->cellSize() > 0;
}
bool BuildingMapTools::editingAvailable(QString* error) const
{
    if (error) error->clear();
    if (editable_ && !contextSuspended_ && registrationAvailable() && PreparedBuildingGeometry::metricCrsSupported(crs_) && !datum_.trimmed().isEmpty()) return true;
    if (error) *error = tr("Building editing requires an editable registered metric root and explicit matching CRS/datum.");
    return false;
}
void BuildingMapTools::updateActions()
{ const bool available = editingAvailable(); for (const auto& action : editingActions_) if (action) action->setEnabled(available); }
void BuildingMapTools::setContext(GridDataset* grid, const QString& crs, const QString& datum, bool editable, bool preservePending)
{
    const bool changed = grid_ != grid || crs_ != crs || datum_ != datum || editable_ != editable;
    preserveContext_ = preservePending;
    if (grid_ != grid) {
        if (grid_) disconnect(grid_, nullptr, this, nullptr);
        grid_ = grid;
        if (grid_) {
            connect(grid_, &GridDataset::dataLoaded, this, [this] {
                if (preserveContext_ && hasPendingInteraction()) contextSuspended_ = true;
                else cancelInteraction();
                setPreparedPreview({}); updateActions(); refreshOverlay();
            });
            connect(grid_, &QObject::destroyed, this, [this] {
                if (preserveContext_ && hasPendingInteraction()) contextSuspended_ = true;
                else cancelInteraction();
                setPreparedPreview({}); updateActions(); refreshOverlay();
            });
        }
    }
    crs_ = crs; datum_ = datum; editable_ = editable;
    if (preservePending && hasPendingInteraction()) {
        const bool same = grid_ && grid_ == pendingGrid_ && crs_ == pendingCrs_ && datum_ == pendingDatum_ &&
            registrationAvailable() && grid_->rows() == pendingRows_ && grid_->cols() == pendingColumns_ &&
            grid_->xllCorner() == pendingX_ && grid_->yllCorner() == pendingY_ && grid_->cellSize() == pendingCell_;
        contextSuspended_ = !same || !editable_;
        if (changed || contextSuspended_) setPreparedPreview({});
        if (contextSuspended_) setStatus(tr("Building edit suspended: the source context changed. Restore its context or Cancel; pending world coordinates are retained."));
    } else {
        if (changed) { cancelInteraction(); setPreparedPreview({}); }
        if (!editingAvailable()) cancelInteraction();
    }
    updateActions(); refreshOverlay();
}
void BuildingMapTools::setBuildings(const QVector<BuildingModel>& buildings)
{
    if (buildings.size() > 1024) { fail(nullptr, tr("Building overlay exceeds its object budget.")); return; }
    qsizetype count = 0;
    for (const auto& building : buildings) {
        if (building.footprint.size() > BuildingModel::MaximumVertices || building.footprint.size() > 65536 - count) {
            fail(nullptr, tr("Building overlay exceeds its vertex budget.")); return;
        }
        count += building.footprint.size();
    }
    buildings_ = buildings;
    if (!hasPendingInteraction() && !selectedBuilding()) selectedId_.clear();
    refreshOverlay();
}
bool BuildingMapTools::compatible(const BuildingModel& building) const
{ return (building.horizontalCrs.isEmpty() || building.horizontalCrs == crs_) &&
         (building.verticalDatum.isEmpty() || building.verticalDatum == datum_); }
const BuildingModel* BuildingMapTools::selectedBuilding() const
{
    for (const auto& building : buildings_) if (building.id == selectedId_) return &building;
    return nullptr;
}
void BuildingMapTools::setSelectedId(const QString& id)
{
    if (id == selectedId_) return;
    if (hasPendingInteraction()) { fail(nullptr, tr("Finish or cancel the pending building edit before changing selection.")); return; }
    selectedId_ = id; refreshOverlay();
}
bool BuildingMapTools::hasPendingInteraction() const
{ return !pendingFootprint_.isEmpty() || dragging_ || ghost_.has_value(); }
void BuildingMapTools::setPendingState()
{
    const bool pending = hasPendingInteraction();
    if(pending || pendingReported_)emit proposalEdited();
    if (pending != pendingReported_) {
        if (pending && registrationAvailable()) {
            pendingGrid_ = grid_; pendingCrs_ = crs_; pendingDatum_ = datum_;
            pendingRows_ = grid_->rows(); pendingColumns_ = grid_->cols();
            pendingX_ = grid_->xllCorner(); pendingY_ = grid_->yllCorner(); pendingCell_ = grid_->cellSize();
        } else if (!pending) { pendingGrid_.clear(); pendingCrs_.clear(); pendingDatum_.clear(); }
        pendingReported_ = pending; emit interactionChanged(pending);
    }
    refreshOverlay();
}
void BuildingMapTools::cancelInteraction()
{
    pendingFootprint_.clear(); original_.reset(); ghost_.reset(); dragging_ = false; dragVertex_ = -1;
    dragFootprint_.clear(); mode_ = Mode::Navigate; consumeRelease_ = false; contextSuspended_ = false;
    if (view_) view_->viewport()->unsetCursor();
    setStatus({});
    setPendingState(); updateActions();
}
void BuildingMapTools::discardInteraction()
{
    cancelInteraction();
    emit interactionDiscarded();
}
bool BuildingMapTools::setMode(Mode mode, QString* error)
{
    if (error) error->clear();
    if (mode == Mode::Navigate) { discardInteraction(); return true; }
    QString reason;
    if (!editingAvailable(&reason)) return fail(error, reason);
    if (hasPendingInteraction()) return fail(error, tr("Finish or cancel the pending building edit first."));
    bool allowed = true;
    emit interactionStarted(&allowed);
    if (!allowed) return fail(error, tr("Finish or cancel the other pending map interaction first."));
    // Settling another tool/form is synchronous and can replace or suspend
    // this context. Recheck before cancelling anything or activating a mode.
    if (!editingAvailable(&reason)) return fail(error, reason);
    if (hasPendingInteraction()) return fail(error, tr("Finish or cancel the pending building edit first."));
    cancelInteraction(); mode_ = mode;
    if (view_) { view_->viewport()->setCursor(Qt::CrossCursor); view_->setFocus(); }
    setStatus(mode == Mode::Draw
        ? tr("Click continuous world vertices; Enter/Finish closes the polygon, Backspace removes a vertex, Esc cancels.")
        : tr("Select a compatible building; drag in a move mode. Esc cancels; Delete requests removal."));
    refreshOverlay(); return true;
}
bool BuildingMapTools::sceneToWorld(const QPointF& scene, QPointF* world, QString* error) const
{
    if (error) error->clear();
    const auto reject = [error](const QString& text) { if (error) *error = text; return false; };
    if (!world || !registrationAvailable() || !Finite(scene) || scene.x() < 0 || scene.y() < 0 ||
        scene.x() > grid_->cols() || scene.y() > grid_->rows())
        return reject(tr("Choose a finite point inside the registered root."));
    const int column = std::min(grid_->cols() - 1, static_cast<int>(std::floor(scene.x())));
    const int row = std::min(grid_->rows() - 1, static_cast<int>(std::floor(scene.y())));
    if (!grid_->isValidCell(row, column) || !std::isfinite(grid_->value(row, column)))
        return reject(tr("Building vertices require valid terrain support; this point is NODATA."));
    const QPointF candidate(grid_->xllCorner() + scene.x() * grid_->cellSize(),
        grid_->yllCorner() + (static_cast<double>(grid_->rows()) - scene.y()) * grid_->cellSize());
    if (!Finite(candidate)) return reject(tr("World coordinates exceed the finite range."));
    *world = candidate; return true;
}
QPointF BuildingMapTools::scenePosition(const QPointF& world) const
{ return {(world.x() - grid_->xllCorner()) / grid_->cellSize(),
    static_cast<double>(grid_->rows()) - (world.y() - grid_->yllCorner()) / grid_->cellSize()}; }
bool BuildingMapTools::worldToScene(const QPointF& world, QPointF* scene) const
{
    if (!scene || !registrationAvailable() || !Finite(world)) return false;
    const auto result = scenePosition(world); if (!Finite(result)) return false;
    *scene = result; return true;
}
bool BuildingMapTools::validateFootprintValue(const QVector<QPointF>& footprint, QString* error) const
{
    const auto reject=[error](const QString& text){if(error)*error=text;return false;};
    QString reason;
    if (!editingAvailable(&reason)) return reject(reason);
    BuildingModel candidate; candidate.id = "map-draft"; candidate.horizontalCrs = crs_; candidate.verticalDatum = datum_;
    candidate.footprint = footprint;
    if (!candidate.validate(&reason)) return reject(reason);
    for (const auto& vertex : footprint) {
        QPointF world;
        if (!sceneToWorld(scenePosition(vertex), &world, &reason)) return reject(reason);
    }
    return true;
}
bool BuildingMapTools::validateFootprint(const QVector<QPointF>& footprint, QString* error)
{
    QString reason;
    return validateFootprintValue(footprint,&reason) || fail(error,reason);
}
bool BuildingMapTools::addPolygonPoint(const QPointF& scene, QString* error)
{
    if (mode_ != Mode::Draw) return fail(error, tr("Choose Draw building first."));
    QString reason; QPointF world;
    if (!editingAvailable(&reason) || !sceneToWorld(scene, &world, &reason)) return fail(error, reason);
    if (pendingFootprint_.size() >= BuildingModel::MaximumVertices) return fail(error, tr("The footprint vertex limit has been reached."));
    if (!pendingFootprint_.isEmpty() && pendingFootprint_.back() == world) return true;
    pendingFootprint_.append(world); setPendingState(); return true;
}
bool BuildingMapTools::capturePendingBuilding(BuildingModel& output, QString* error) const
{
    const auto reject=[error](const QString& text){if(error)*error=text;return false;};
    if (ghost_ && original_) {
        if (!validateFootprintValue(ghost_->footprint,error) || !ghost_->validate(error)) return false;
        output=*ghost_; return true;
    }
    if (mode_ != Mode::Draw) return reject( tr("There is no drawn polygon to finish."));
    if (!validateFootprintValue(pendingFootprint_, error)) return false;
    double base = std::numeric_limits<double>::infinity();
    QRectF bounds;
    bool first = true;
    for (const auto& point : pendingFootprint_) {
        const auto scene = scenePosition(point);
        if (first) { bounds = QRectF(scene, QSizeF()); first = false; }
        else bounds = QRectF(QPointF(std::min(bounds.left(), scene.x()), std::min(bounds.top(), scene.y())),
            QPointF(std::max(bounds.right(), scene.x()), std::max(bounds.bottom(), scene.y())));
    }
    const int left = std::min(grid_->cols() - 1, static_cast<int>(std::floor(bounds.left())));
    const int right = std::min(grid_->cols() - 1, static_cast<int>(std::floor(bounds.right())));
    const int top = std::min(grid_->rows() - 1, static_cast<int>(std::floor(bounds.top())));
    const int bottom = std::min(grid_->rows() - 1, static_cast<int>(std::floor(bounds.bottom())));
    if (static_cast<quint64>(right - left + 1) * static_cast<quint64>(bottom - top + 1) > PreparedBuildingGeometry::MaximumRootCells)
        return reject( tr("The footprint support exceeds the bounded authoring preview budget."));
    // A conservative suggestion cannot float above occupied sloping terrain.
    // It is authoring metadata; exact polygon/cell admission remains explicit.
    for (int row = top; row <= bottom; ++row) for (int column = left; column <= right; ++column)
        if (grid_->isValidCell(row, column) && std::isfinite(grid_->value(row, column)))
            base = std::min(base, -grid_->value(row, column));
    if (!std::isfinite(base) || std::abs(base) > 1e7) return reject( tr("Terrain elevations exceed the building authoring range."));
    BuildingModel proposed; proposed.id="map-draft"; proposed.horizontalCrs=crs_; proposed.verticalDatum=datum_;
    proposed.footprint=pendingFootprint_; proposed.baseElevation=base;
    output=std::move(proposed); return true;
}
bool BuildingMapTools::finishPolygon(QString* error)
{
    BuildingModel proposed;
    if (!capturePendingBuilding(proposed,error)) return false;
    if (mode_!=Mode::Draw) return fail(error,tr("There is no drawn polygon to finish."));
    emit footprintCreated(proposed.footprint,proposed.horizontalCrs,proposed.verticalDatum,proposed.baseElevation);
    return true;
}
bool BuildingMapTools::selectAt(const QPointF& scene)
{
    if (hasPendingInteraction()) return fail(nullptr, tr("Finish or cancel the pending building edit before changing selection."));
    if (!editingAvailable() || !Finite(scene)) return false;
    QString selected;
    for (auto entry = buildings_.crbegin(); entry != buildings_.crend(); ++entry) {
        if (!compatible(*entry)) continue;
        QPolygonF polygon;
        for (const auto& world : entry->footprint) { QPointF point; if (worldToScene(world, &point)) polygon.append(point); }
        if (polygon.containsPoint(scene, Qt::OddEvenFill)) { selected = entry->id; break; }
    }
    selectedId_ = selected; refreshOverlay(); emit buildingSelected(selected); return !selected.isEmpty();
}
bool BuildingMapTools::beginDrag(const QPointF& scene, QString* error)
{
    if (mode_ != Mode::MoveVertex && mode_ != Mode::MoveBuilding) return fail(error, tr("Choose a building move mode first."));
    QString reason; QPointF world;
    if (!editingAvailable(&reason)) return fail(error, reason);
    if (ghost_ && Finite(scene)) {
        world = {grid_->xllCorner() + scene.x() * grid_->cellSize(),
            grid_->yllCorner() + (static_cast<double>(grid_->rows()) - scene.y()) * grid_->cellSize()};
        if (!Finite(world)) return fail(error, tr("Choose finite drag coordinates."));
    } else if (!sceneToWorld(scene, &world, &reason)) return fail(error, reason);
    if (!ghost_ && !selectedBuilding()) selectAt(scene);
    const auto* building = ghost_ ? &*ghost_ : selectedBuilding();
    if (!building || !compatible(*building)) return fail(error, tr("Select a building with matching CRS and datum."));
    qsizetype vertex = -1;
    if (mode_ == Mode::MoveVertex) {
        double nearest = 10;
        for (qsizetype i = 0; i < building->footprint.size(); ++i) {
            const QPointF point = scenePosition(building->footprint.at(i));
            const double distance = view_ ? QLineF(view_->mapFromScene(point), view_->mapFromScene(scene)).length() : QLineF(point, scene).length();
            if (distance < nearest) { nearest = distance; vertex = i; }
        }
        if (vertex < 0) return fail(error, tr("Drag a selected vertex handle."));
    } else {
        QPolygonF polygon; for (const auto& p : building->footprint) polygon.append(scenePosition(p));
        if (!polygon.containsPoint(scene, Qt::OddEvenFill)) return fail(error, tr("Start the drag inside the selected building."));
    }
    if (!original_) original_ = *building;
    ghost_ = *building; dragFootprint_ = building->footprint; dragStart_ = world; dragVertex_ = vertex; dragging_ = true;
    setPendingState(); return true;
}
bool BuildingMapTools::updateDrag(const QPointF& scene, QString* error)
{
    if (!dragging_ || !ghost_) return false;
    QString reason; QPointF world;
    if (!editingAvailable(&reason)) return fail(error, reason);
    if (!registrationAvailable() || !Finite(scene)) return fail(error, tr("Choose finite registered drag coordinates."));
    world = {grid_->xllCorner() + scene.x() * grid_->cellSize(),
        grid_->yllCorner() + (static_cast<double>(grid_->rows()) - scene.y()) * grid_->cellSize()};
    if (!Finite(world)) return fail(error, tr("Drag coordinates exceed the finite range."));
    auto proposed = dragFootprint_;
    if (dragVertex_ >= 0) proposed[dragVertex_] = world;
    else { const QPointF delta = world - dragStart_; for (auto& vertex : proposed) vertex += delta; }
    ghost_->footprint = std::move(proposed); emit proposalEdited(); refreshOverlay();
    QPointF supported;
    if (!sceneToWorld(scene, &supported, &reason)) return fail(error, reason);
    return true;
}
bool BuildingMapTools::finishDrag(QString* error)
{
    if (!ghost_ || !original_) return false;
    dragging_ = false;
    if (!validateFootprint(ghost_->footprint, error)) { setPendingState(); return false; }
    QString reason;
    if (!ghost_->validate(&reason)) { setPendingState(); return fail(error, reason); }
    const auto original = *original_, proposed = *ghost_; const QString id = original.id;
    if (original != proposed) emit buildingGeometryChanged(id, original, proposed);
    else { original_.reset(); ghost_.reset(); dragFootprint_.clear(); dragVertex_ = -1; }
    setPendingState();
    return true;
}
bool BuildingMapTools::removeSelected(QString* error)
{
    if (mode_ == Mode::Navigate || !editingAvailable()) return fail(error, tr("Choose an editing mode before removing a building."));
    if (hasPendingInteraction()) return fail(error, tr("Finish or cancel the pending building edit before removing it."));
    const auto* selected = selectedBuilding();
    if (!selected || !compatible(*selected)) return fail(error, tr("Select a compatible building to remove."));
    const auto original = *selected; emit removeRequested(original.id, original); return true;
}
void BuildingMapTools::setPreparedPreview(std::shared_ptr<const PreparedBuildingGeometry> preview)
{
    preview_.reset(); mappedCells_ = {}; mappedFaces_ = {};
    if (preview && registrationAvailable()) {
        const auto metadata = preview->metadata(); const auto& abi = preview->abi();
        const auto cells = static_cast<uint64_t>(grid_->rows()) * static_cast<uint64_t>(grid_->cols());
        if (metadata.value("horizontal_crs").toString() == crs_ && metadata.value("vertical_datum").toString() == datum_ &&
            abi.cell_owner_count == cells && cells <= PreparedBuildingGeometry::MaximumRootCells && abi.cell_owners &&
            abi.face_count <= PreparedBuildingGeometry::MaximumFaces && (!abi.face_count || abi.faces)) {
            preview_ = std::move(preview);
            for (int row = 0; row < grid_->rows(); ++row) {
                int column = 0;
                while (column < grid_->cols()) {
                    const auto owner = abi.cell_owners[static_cast<std::size_t>(row) * grid_->cols() + column];
                    if (!owner) { ++column; continue; }
                    const int first = column++;
                    while (column < grid_->cols() && abi.cell_owners[static_cast<std::size_t>(row) * grid_->cols() + column] == owner) ++column;
                    mappedCells_.addRect(first, row, column - first, 1);
                }
            }
            for (uint64_t index = 0; index < abi.face_count; ++index) {
                const auto& face = abi.faces[index];
                const QPointF tangent(-face.normal_y * face.length * 0.5, face.normal_x * face.length * 0.5);
                const QPointF center(face.center_x, face.center_y);
                mappedFaces_.moveTo(scenePosition(center - tangent)); mappedFaces_.lineTo(scenePosition(center + tangent));
            }
        }
    }
    refreshOverlay();
}
bool BuildingMapTools::eventFilter(QObject* watched, QEvent* event)
{
    if (mapInputPaused_ || !view_ || (watched != view_ && watched != view_->viewport()))
        return QObject::eventFilter(watched, event);
    if (event->type() == QEvent::KeyPress && mode_ != Mode::Navigate) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape) { discardInteraction(); return true; }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) { if (mode_ == Mode::Draw) finishPolygon(); return true; }
        if (key->key() == Qt::Key_Backspace || key->key() == Qt::Key_Delete) {
            QString reason;
            if (!editingAvailable(&reason)) { fail(nullptr, reason); return true; }
            if (mode_ == Mode::Draw && !pendingFootprint_.isEmpty()) { pendingFootprint_.removeLast(); setPendingState(); }
            else if (key->key() == Qt::Key_Delete) removeSelected();
            return true;
        }
    }
    if (watched != view_->viewport()) return QObject::eventFilter(watched, event);
    if (event->type() == QEvent::MouseButtonRelease && consumeRelease_) {
        auto* mouse = static_cast<QMouseEvent*>(event); consumeRelease_ = false;
        if (dragging_ && mouse->button() == Qt::LeftButton) {
            const bool supported = updateDrag(view_->mapToScene(mouse->position().toPoint()));
            if (supported) finishDrag(); else { dragging_ = false; setPendingState(); }
        }
        return true;
    }
    if (mode_ == Mode::Navigate) return QObject::eventFilter(watched, event);
    if (!editingAvailable() && event->type() != QEvent::MouseButtonPress)
        return QObject::eventFilter(watched, event);
    if (event->type() == QEvent::MouseMove && dragging_) {
        auto* mouse = static_cast<QMouseEvent*>(event); updateDrag(view_->mapToScene(mouse->position().toPoint())); return true;
    }
    if (event->type() == QEvent::MouseButtonDblClick && mode_ == Mode::Draw) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton) { addPolygonPoint(view_->mapToScene(mouse->position().toPoint())); finishPolygon(); consumeRelease_ = true; return true; }
    }
    if (event->type() == QEvent::MouseButtonPress) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::RightButton) { discardInteraction(); consumeRelease_ = true; return true; }
        if (mouse->button() == Qt::LeftButton) {
            consumeRelease_ = true; const auto scene = view_->mapToScene(mouse->position().toPoint());
            if (mode_ == Mode::Draw) addPolygonPoint(scene);
            else if (mode_ == Mode::Select) selectAt(scene);
            else beginDrag(scene);
            return true;
        }
    }
    return QObject::eventFilter(watched, event);
}
void BuildingMapTools::refreshOverlay()
{
    if (destroying_ || !scene_) return;
    if (!overlay_) {
        auto* item = new BuildingMapOverlay(this); overlay_ = item; scene_->addItem(item);
        connect(item, &QObject::destroyed, this, [this] {
            if (!destroying_) QTimer::singleShot(0, this, [this] { refreshOverlay(); });
        });
    }
    static_cast<BuildingMapOverlay*>(overlay_.data())->setBounds(scene_->sceneRect()); overlay_->update();
}
void BuildingMapTools::paintOverlay(QPainter* painter)
{
    if (!registrationAvailable() || contextSuspended_ || !scene_) return;
    painter->save(); painter->setClipRect(scene_->sceneRect(), Qt::IntersectClip);
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen); painter->setBrush(QColor(240, 145, 25, 95)); painter->drawPath(mappedCells_);
    QPen facePen(QColor(195, 45, 35)); facePen.setCosmetic(true); facePen.setWidthF(2);
    painter->setPen(facePen); painter->setBrush(Qt::NoBrush); painter->drawPath(mappedFaces_);
    const auto draw = [this, painter](const QVector<QPointF>& footprint, const QColor& color, Qt::PenStyle style, bool handles) {
        QPolygonF polygon;
        for (const auto& world : footprint) { QPointF point; if (!worldToScene(world, &point)) return; polygon.append(point); }
        QPen pen(color); pen.setCosmetic(true); pen.setWidthF(handles ? 2.5 : 1.5); pen.setStyle(style);
        painter->setPen(pen); painter->setBrush(Qt::NoBrush); painter->drawPolygon(polygon);
        if (handles) {
            const auto transform = painter->worldTransform(); painter->save(); painter->resetTransform();
            painter->setBrush(QColor(255, 255, 255, 220));
            for (const auto& point : polygon) painter->drawEllipse(transform.map(point), 3.5, 3.5);
            painter->restore();
        }
    };
    for (const auto& building : buildings_) {
        if (!compatible(building)) continue;
        draw(building.footprint, QColor(25, 85, 190), Qt::SolidLine, building.id == selectedId_ && !ghost_);
    }
    if (ghost_) draw(ghost_->footprint, QColor(145, 40, 190), Qt::DashLine, true);
    if (!pendingFootprint_.isEmpty()) draw(pendingFootprint_, QColor(145, 40, 190), Qt::DashLine, true);
    painter->restore();
}
