#include "DomainMapTools.h"
#include "model/GridDataset.h"

#include <QAction>
#include <QComboBox>
#include <QEvent>
#include <QGraphicsObject>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineF>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
bool Finite(const QPointF& point)
{ return std::isfinite(point.x()) && std::isfinite(point.y()) && std::abs(point.x()) <= 1e9 && std::abs(point.y()) <= 1e9; }
int Snap(double value)
{ return static_cast<int>(std::clamp(std::round(value), -100000000.0, 100000000.0)); }
QRect Between(const QPoint& a, const QPoint& b)
{ return {std::min(a.x(), b.x()), std::min(a.y(), b.y()), std::abs(a.x() - b.x()), std::abs(a.y() - b.y())}; }
}

class DomainMapOverlay final : public QGraphicsObject
{
public:
    explicit DomainMapOverlay(DomainMapTools* owner) : owner_(owner) { setZValue(1000002); setAcceptedMouseButtons(Qt::NoButton); }
    QRectF boundingRect() const override { return bounds_; }
    void setBounds(const QRectF& bounds) { if (bounds_ != bounds) { prepareGeometryChange(); bounds_ = bounds; } }
    void paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) override { if (owner_) owner_->paintOverlay(painter); }
private:
    QPointer<DomainMapTools> owner_;
    QRectF bounds_;
};

DomainMapTools::DomainMapTools(QGraphicsView* view, QGraphicsScene* scene, QObject* parent)
    : QObject(parent), view_(view), scene_(scene)
{
    toolbar_ = new QToolBar(tr("Domain tools")); toolbar_->setObjectName("domainMapTools");
    toolbar_->setMovable(false); toolbar_->setFloatable(false);
    targets_ = new QComboBox(toolbar_); targets_->setObjectName("domainMapTarget");
    targets_->hide();
    targetAction_ = toolbar_->addAction(tr("Choose region to edit"));
    targetAction_->setObjectName(QStringLiteral("domainMapChooseTarget"));
    auto* targetButton = toolbar_->widgetForAction(targetAction_);
    auto* targetMenu = new QMenu(targetButton);
    connect(targetAction_, &QAction::triggered, this, [this, targetButton, targetMenu] {
        targetMenu->clear();
        for (int index = 0; index < targets_->count(); ++index) {
            const QString id = targets_->itemData(index).toString();
            auto* item = targetMenu->addAction(targets_->itemText(index), this,
                                              [this, id] {
                const int current = targets_->findData(id);
                if (current >= 0) targets_->setCurrentIndex(current);
            });
            item->setCheckable(true);
            item->setChecked(index == targets_->currentIndex());
        }
        targetMenu->popup(targetButton->mapToGlobal(QPoint(targetButton->width(), 0)));
    });
    // The modes are shown; Finish and Cancel appear on the map while a tool is
    // active (and answer Enter and Esc).
    const auto action = [this](const QString& label, const char* name, const auto& callback, bool editing,
                               bool shown, std::optional<Mode> mode = std::nullopt) {
        auto* value = new QAction(label, toolbar_); value->setObjectName(QString::fromLatin1(name));
        connect(value, &QAction::triggered, this, callback); if (editing) actions_.append(value);
        if (shown) toolbar_->addAction(value);
        if (mode) { value->setCheckable(true); modeActions_.append({value, *mode}); }
    };
    action(tr("Navigate"), "domainMapNavigate", [this] { cancelInteraction(); }, false, false);
    action(tr("Draw ROI"), "domainMapDraw", [this] { setMode(Mode::Draw); }, true, true, Mode::Draw);
    action(tr("Move ROI"), "domainMapMove", [this] { setMode(Mode::Move); }, true, true, Mode::Move);
    action(tr("Resize ROI"), "domainMapResize", [this] { setMode(Mode::Resize); }, true, true, Mode::Resize);
    action(tr("Finish"), "domainMapFinish", [this] { finishInteraction(); }, true, false);
    action(tr("Cancel"), "domainMapCancel", [this] { cancelInteraction(); }, false, false);
    status_ = new QLabel(toolbar_); status_->setObjectName("domainMapStatus"); status_->hide();
    connect(targets_, &QComboBox::currentIndexChanged, this, [this] {
        const QString id = targets_->currentData().toString();
        if (!setSelectedId(id)) { const QSignalBlocker blocker(targets_); targets_->setCurrentIndex(targets_->findData(selectedId_)); }
    });
    if (view_) { view_->installEventFilter(this); view_->viewport()->installEventFilter(this); }
    updateActions(); refreshOverlay();
}
DomainMapTools::~DomainMapTools()
{
    destroying_ = true;
    if (view_) { view_->removeEventFilter(this); view_->viewport()->removeEventFilter(this); }
    delete overlay_.data(); delete toolbar_.data();
}
QWidget* DomainMapTools::toolsWidget() const { return toolbar_.data(); }
QString DomainMapTools::statusText() const { return status_ ? status_->text() : QString(); }
void DomainMapTools::setDiagnostic(const QString& text) { setStatus(text); }
void DomainMapTools::setStatus(const QString& text)
{
    if (status_) status_->setText(text);
    for (const auto& [action, mode] : modeActions_) if (action) { const QSignalBlocker blocker(action); action->setChecked(mode_ == mode); }
    emit toolStateChanged();
}
bool DomainMapTools::fail(QString* error, const QString& message)
{ if (error) *error = message; setStatus(message); emit validationFailed(message); return false; }
const DomainMapTools::Region* DomainMapTools::selected() const
{
    for (const auto& region : regions_) if (region.id == selectedId_) return &region;
    return nullptr;
}
bool DomainMapTools::editingAvailable() const
{ return editable_ && !suspended_ && grid_ && grid_->isLoaded() && selected(); }
void DomainMapTools::updateActions()
{
    for (const auto& action : actions_) if (action) action->setEnabled(editingAvailable());
    if (targets_) targets_->setEnabled(editable_ && !suspended_);
    if (targetAction_) targetAction_->setEnabled(editable_ && !suspended_ && targets_->count() > 0);
}
void DomainMapTools::setContext(GridDataset* grid, const QVector<Region>& regions, bool editable, bool preservePending)
{
    if (grid_ != grid) {
        if (grid_) disconnect(grid_, nullptr, this, nullptr);
        grid_ = grid;
        if (grid_) {
            connect(grid_, &GridDataset::dataLoaded, this, [this] {
                if (hasPendingInteraction()) suspended_ = true; else cancelInteraction();
                editable_ = false; updateActions(); refreshOverlay();
            });
            connect(grid_, &QObject::destroyed, this, [this] { editable_ = false; suspended_ = hasPendingInteraction(); updateActions(); refreshOverlay(); });
        }
    }
    if (!preservePending && hasPendingInteraction()) cancelInteraction();
    regions_ = regions; editable_ = editable; suspended_ = hasPendingInteraction() && !editable;
    if (!hasPendingInteraction() && !selected()) selectedId_ = QStringLiteral("root");
    {
        const QSignalBlocker blocker(targets_); targets_->clear();
        for (const auto& region : regions_) targets_->addItem(region.id == QLatin1String("root") ? tr("Root crop") : tr("Child: %1").arg(region.id), region.id);
        int index = targets_->findData(selectedId_);
        if (index < 0 && hasPendingInteraction()) { targets_->addItem(tr("%1 (pending)").arg(selectedId_), selectedId_); index = targets_->count() - 1; }
        targets_->setCurrentIndex(index);
    }
    if (suspended_) fail(nullptr, tr("ROI edit suspended: restore its source context or Cancel. The cell rectangle is retained."));
    updateActions(); refreshOverlay();
}
bool DomainMapTools::activate(QString* error)
{
    bool allowed = true; emit interactionStarted(&allowed);
    return allowed || fail(error, tr("Finish or cancel the other pending map interaction first."));
}
bool DomainMapTools::setSelectedId(const QString& id, QString* error)
{
    if (error) error->clear();
    if (id == selectedId_) return true;
    if (hasPendingInteraction()) return fail(error, tr("Finish or cancel the pending ROI before changing its target."));
    if (!activate(error)) return false;
    if (!editingAvailable()) return fail(error, tr("The source context changed while activating ROI tools. Verify the displayed source again."));
    if (hasPendingInteraction()) return fail(error, tr("Finish or cancel the pending ROI before changing its target."));
    bool found = false; for (const auto& region : regions_) if (region.id == id) found = true;
    if (!found) return fail(error, tr("Select the root or an existing hierarchy child."));
    selectedId_ = id;
    { const QSignalBlocker blocker(targets_); targets_->setCurrentIndex(targets_->findData(id)); }
    emit selectionChanged(id); updateActions(); refreshOverlay(); return true;
}
bool DomainMapTools::setMode(Mode mode, QString* error)
{
    if (error) error->clear();
    if (mode == Mode::Navigate) { cancelInteraction(); return true; }
    if (hasPendingInteraction()) return fail(error, tr("Finish or cancel the pending ROI first."));
    if (!editingAvailable()) return fail(error, tr("ROI editing requires the verified displayed source raster."));
    if (!activate(error)) return false;
    if (!editingAvailable()) return fail(error, tr("The source context changed while activating ROI tools. Verify the displayed source again."));
    if (hasPendingInteraction()) return fail(error, tr("Finish or cancel the pending ROI first."));
    mode_ = mode; if (view_) { view_->viewport()->setCursor(Qt::CrossCursor); view_->setFocus(); }
    setStatus(tr("Drag a cell-aligned rectangle, its interior to move, or a corner to resize. Esc cancels."));
    refreshOverlay(); return true;
}
QPoint DomainMapTools::parentPosition(const Region& region, const QPointF& scene) const
{ return {Snap((scene.x() - region.parentSceneRect.x()) / region.parentCellSize), Snap((scene.y() - region.parentSceneRect.y()) / region.parentCellSize)}; }
QRectF DomainMapTools::sceneRect(const Region& region, const QRect& cells) const
{ return {region.parentSceneRect.x() + cells.x() * region.parentCellSize, region.parentSceneRect.y() + cells.y() * region.parentCellSize,
    cells.width() * region.parentCellSize, cells.height() * region.parentCellSize}; }
bool DomainMapTools::beginInteraction(const QPointF& point, QString* error)
{
    if (!editingAvailable() || !Finite(point) || mode_ == Mode::Navigate) return fail(error, tr("Choose a ROI editing mode on the verified source."));
    if (!original_) {
        const auto* region = selected(); if (!region) return false;
        if (region->parentCellSize <= 0 || !std::isfinite(region->parentCellSize)) return fail(error, tr("ROI parent registration is invalid."));
        if (mode_ == Mode::Move && !sceneRect(*region, region->cells).contains(point)) return fail(error, tr("Start the move inside the selected ROI."));
        original_ = *region; proposal_ = region->cells;
        emit interactionChanged(true);
    }
    anchor_ = parentPosition(*original_, point);
    if (mode_ == Mode::Draw) proposal_ = QRect(anchor_, QSize(0, 0));
    if (mode_ == Mode::Resize) {
        const auto current = *proposal_;
        const QPoint corners[]{current.topLeft(), {current.x() + current.width(), current.y()}, {current.x(), current.y() + current.height()}, {current.x() + current.width(), current.y() + current.height()}};
        int nearest = 0; double distance = std::numeric_limits<double>::infinity();
        for (int i = 0; i < 4; ++i) { const double value = QLineF(QPointF(corners[i]), QPointF(anchor_)).length(); if (value < distance) { distance = value; nearest = i; } }
        fixedCorner_ = corners[3 - nearest];
    }
    dragging_ = true; emit proposalEdited(); refreshOverlay(); return true;
}
bool DomainMapTools::updateInteraction(const QPointF& point, QString* error)
{
    if (!original_ || !proposal_ || !dragging_) return false;
    if (!editingAvailable() || !Finite(point)) return fail(error, tr("ROI context changed; restore it or Cancel."));
    const QPoint position = parentPosition(*original_, point);
    if (mode_ == Mode::Draw) proposal_ = Between(anchor_, position);
    else if (mode_ == Mode::Resize) proposal_ = Between(fixedCorner_, position);
    else { const QPoint delta = position - anchor_; proposal_->translate(delta); anchor_ = position; }
    emit proposalEdited(); refreshOverlay(); return true;
}
bool DomainMapTools::capturePendingRegion(Region& original, QRect& proposed, QString* error) const
{
    if (error) error->clear();
    const auto reject=[error](const QString& text){if(error)*error=text;return false;};
    if (!original_ || !proposal_) return reject( tr("There is no pending ROI."));
    if (!editingAvailable()) return reject( tr("The pending ROI belongs to another source context. Restore it or Cancel."));
    const auto rect = *proposal_;
    if (rect.width() <= 0 || rect.height() <= 0 || rect.x() < 0 || rect.y() < 0 ||
        static_cast<qint64>(rect.x()) + rect.width() > original_->parentColumns || static_cast<qint64>(rect.y()) + rect.height() > original_->parentRows)
        return reject( tr("ROI must contain positive whole parent-grid cells inside its parent."));
    original=*original_; proposed=rect; return true;
}
bool DomainMapTools::finishInteraction(QString* error)
{
    Region original; QRect proposed;
    if (!capturePendingRegion(original,proposed,error)) return false;
    dragging_=false;
    emit regionChangeRequested(original.id,original.cells,proposed);
    return !hasPendingInteraction() || fail(error,statusText().isEmpty()?tr("The ROI transaction was not accepted; correct it or Cancel."):statusText());
}
void DomainMapTools::cancelInteraction()
{
    const bool pending = hasPendingInteraction(); if(pending)emit proposalEdited(); original_.reset(); proposal_.reset(); dragging_ = false; suspended_ = false; mode_ = Mode::Navigate;
    if (view_) view_->viewport()->unsetCursor();
    setStatus({});
    if (pending) emit interactionChanged(false);
    updateActions(); refreshOverlay();
}
bool DomainMapTools::eventFilter(QObject* watched, QEvent* event)
{
    if (mapInputPaused_ || !view_ || (watched != view_ && watched != view_->viewport()))
        return QObject::eventFilter(watched, event);
    if (event->type() == QEvent::KeyPress && mode_ != Mode::Navigate) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape) { cancelInteraction(); return true; }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) { finishInteraction(); return true; }
    }
    if (watched != view_->viewport() || mode_ == Mode::Navigate) return QObject::eventFilter(watched, event);
    if (event->type() == QEvent::MouseButtonPress) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::RightButton) { cancelInteraction(); return true; }
        if (mouse->button() == Qt::LeftButton) { beginInteraction(view_->mapToScene(mouse->position().toPoint())); return true; }
    }
    if (event->type() == QEvent::MouseMove && dragging_) { auto* mouse = static_cast<QMouseEvent*>(event); updateInteraction(view_->mapToScene(mouse->position().toPoint())); return true; }
    if (event->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
        if (dragging_) { auto* mouse = static_cast<QMouseEvent*>(event); if (updateInteraction(view_->mapToScene(mouse->position().toPoint()))) finishInteraction(); else dragging_ = false; }
        return true;
    }
    return QObject::eventFilter(watched, event);
}
void DomainMapTools::refreshOverlay()
{
    if (destroying_ || !scene_) return;
    if (!overlay_) {
        overlay_ = new DomainMapOverlay(this); scene_->addItem(overlay_.data());
        connect(overlay_.data(), &QObject::destroyed, this, [this] { if (!destroying_) QTimer::singleShot(0, this, &DomainMapTools::refreshOverlay); });
    }
    static_cast<DomainMapOverlay*>(overlay_.data())->setBounds(scene_->sceneRect()); overlay_->update();
}
void DomainMapTools::paintOverlay(QPainter* painter)
{
    if (!grid_ || suspended_ || !editable_) return;
    painter->save(); painter->setClipRect(scene_->sceneRect()); painter->setBrush(Qt::NoBrush);
    for (const auto& region : regions_) {
        QPen pen(region.id == selectedId_ ? QColor(0, 115, 85) : QColor(0, 145, 155)); pen.setCosmetic(true); pen.setWidthF(region.id == selectedId_ ? 2.5 : 1.2);
        painter->setPen(pen); painter->drawRect(sceneRect(region, region.cells));
    }
    if (original_ && proposal_) { QPen pen(QColor(165, 30, 180)); pen.setCosmetic(true); pen.setStyle(Qt::DashLine); pen.setWidthF(2); painter->setPen(pen); painter->drawRect(sceneRect(*original_, *proposal_)); }
    painter->restore();
}
