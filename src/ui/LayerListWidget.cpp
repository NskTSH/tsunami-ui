#include "LayerListWidget.h"

#include "ColorSchemeCatalog.h"
#include "ObjectTreeWidget.h"
#include "model/Project.h"
#include "model/ProjectNode.h"

#include <QAbstractItemModel>
#include <QDir>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QListWidget>
#include <QPainter>
#include <QSignalBlocker>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

constexpr int LayerRole = Qt::UserRole;

bool HasColourScale(const WorkspaceLayerKind kind)
{
    return kind == WorkspaceLayerKind::Bathymetry || kind == WorkspaceLayerKind::ResultField ||
           kind == WorkspaceLayerKind::TimeFrame || kind == WorkspaceLayerKind::InputRaster;
}

// A small swatch: the palette of a field, the line colour of an overlay.
QIcon Swatch(const WorkspaceLayerData& layer, const WorkspaceLayerState& state)
{
    if (HasColourScale(layer.kind)) {
        // Also a palette changed for this layer only (kept in the layer).
        const QIcon palette = ColorSchemeReferencePreviewIcon(state.palette);
        if (!palette.isNull()) return palette;
    }
    QColor colour(120, 120, 120);
    const QString line = state.style.value(WorkspaceLayerStyle::LineColor).toString();
    if (QColor::isValidColorName(line)) colour = QColor::fromString(line);
    QPixmap pixmap(48, 12);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setPen(QPen(colour, 2));
    painter.drawLine(2, 6, 46, 6);
    return QIcon(pixmap);
}

} // namespace

LayerListWidget::LayerListWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("layerList"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("layerListView"));
    list_->setDragDropMode(QAbstractItemView::InternalMove);
    list_->setDefaultDropAction(Qt::MoveAction);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->setIconSize(QSize(36, 10));
    list_->setUniformItemSizes(true);
    layout->addWidget(list_, 1);

    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(2, 0, 2, 2);
    buttons->setSpacing(2);
    const auto button = [this, buttons](QStyle::StandardPixmap icon, const QString& tip, const QString& name) {
        auto* item = new QToolButton(this);
        item->setObjectName(name);
        item->setIcon(style()->standardIcon(icon));
        item->setToolTip(tip);
        item->setAutoRaise(true);
        buttons->addWidget(item);
        return item;
    };
    top_ = button(QStyle::SP_TitleBarShadeButton, tr("To the top: drawn over all others"), QStringLiteral("layerToTop"));
    up_ = button(QStyle::SP_ArrowUp, tr("Up one layer"), QStringLiteral("layerUp"));
    down_ = button(QStyle::SP_ArrowDown, tr("Down one layer"), QStringLiteral("layerDown"));
    bottom_ = button(QStyle::SP_TitleBarUnshadeButton, tr("To the bottom: drawn under all others"), QStringLiteral("layerToBottom"));
    buttons->addStretch(1);
    hide_ = button(QStyle::SP_DialogCloseButton, tr("Hide in this window (the object tree shows it again)"), QStringLiteral("layerHide"));
    layout->addLayout(buttons);

    connect(top_, &QToolButton::clicked, this, [this] { moveCurrent(Move::Top); });
    connect(up_, &QToolButton::clicked, this, [this] { moveCurrent(Move::Up); });
    connect(down_, &QToolButton::clicked, this, [this] { moveCurrent(Move::Down); });
    connect(bottom_, &QToolButton::clicked, this, [this] { moveCurrent(Move::Bottom); });
    connect(hide_, &QToolButton::clicked, this, &LayerListWidget::hideCurrent);
    connect(list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* current, QListWidgetItem*) {
        updateButtons();
        if (!syncing_ && current) emit layerSelected(current->data(LayerRole).toString());
    });
    // A drop moves the item inside the list; the project takes the new order.
    connect(list_->model(), &QAbstractItemModel::rowsMoved, this, [this] {
        if (syncing_) return;
        const QStringList order = shownLayerIds();
        QTimer::singleShot(0, this, [this, order] { applyOrder(order); });
    });
    // Objects from the object tree; moves inside the list stay with the list.
    list_->viewport()->installEventFilter(this);
    updateButtons();
}

int LayerListWidget::dropRow(const QPoint& position) const
{
    const QModelIndex index = list_->indexAt(position);
    if (!index.isValid()) return list_->count();
    const QRect rect = list_->visualRect(index);
    return position.y() < rect.center().y() ? index.row() : index.row() + 1;
}

bool LayerListWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != list_->viewport() || !project_) return QWidget::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::DragEnter:
    case QEvent::DragMove: {
        auto* drag = static_cast<QDragMoveEvent*>(event);
        if (drag->source() == list_ || !ProjectNodeMime::Has(drag->mimeData())) break;
        if (ProjectNodeMime::Decode(drag->mimeData(), *project_).isEmpty()) {
            drag->ignore();
            return true;
        }
        // Shown in this window, never moved out of the tree.
        drag->setDropAction(Qt::CopyAction);
        drag->accept();
        return true;
    }
    case QEvent::Drop: {
        auto* drop = static_cast<QDropEvent*>(event);
        if (drop->source() == list_ || !ProjectNodeMime::Has(drop->mimeData())) break;
        const QStringList ids = ProjectNodeMime::Decode(drop->mimeData(), *project_);
        if (ids.isEmpty() || !showObjectsAt(ids, dropRow(drop->position().toPoint()))) {
            drop->ignore();
            return true;
        }
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        return true;
    }
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

bool LayerListWidget::showObjectsAt(const QStringList& ids, const int row)
{
    if (!project_ || ids.isEmpty()) return false;
    const QStringList shown = shownLayerIds();
    Project::ShowObjects options;
    options.selectResult = true;
    // Above the layer at that row; under the last one when dropped below the list.
    if (row >= 0 && row < shown.size()) {
        options.anchorLayerId = shown.at(row);
        options.aboveAnchor = true;
    } else if (!shown.isEmpty()) {
        options.anchorLayerId = shown.last();
        options.aboveAnchor = false;
    }
    QString error;
    if (!project_->showObjectsInView(viewId_, ids, true, options, &error)) {
        qWarning("Objects not shown: %s", qPrintable(error));
        return false;
    }
    rebuild();
    for (const QString& id : ids)
        if (shownLayerIds().contains(id)) {
            selectLayer(id);
            emit layerSelected(id);
            break;
        }
    return true;
}

void LayerListWidget::bind(Project* project, const QString& viewId)
{
    if (project_ != project) {
        if (project_) disconnect(project_, nullptr, this, nullptr);
        project_ = project;
        if (project_) {
            const auto queue = [this] {
                if (rebuildQueued_) return;
                rebuildQueued_ = true;
                QTimer::singleShot(0, this, &LayerListWidget::rebuild);
            };
            connect(project_, &Project::layersChanged, this, queue);
            connect(project_, &Project::viewChanged, this, [this, queue](const QString& changed) {
                if (changed == viewId_) queue();
            });
        }
    }
    viewId_ = viewId;
    rebuild();
}

QStringList LayerListWidget::shownLayerIds() const
{
    QStringList ids;
    for (int row = 0; row < list_->count(); ++row) ids.push_back(list_->item(row)->data(LayerRole).toString());
    return ids;
}

QString LayerListWidget::currentLayerId() const
{
    return list_->currentItem() ? list_->currentItem()->data(LayerRole).toString() : QString();
}

void LayerListWidget::selectLayer(const QString& layerId)
{
    for (int row = 0; row < list_->count(); ++row) {
        if (list_->item(row)->data(LayerRole).toString() != layerId) continue;
        if (list_->currentRow() == row) return;
        const bool wasSyncing = syncing_;
        syncing_ = true;
        list_->setCurrentRow(row);
        syncing_ = wasSyncing;
        updateButtons();
        return;
    }
    // Not shown in this window: nothing selected here.
    const bool wasSyncing = syncing_;
    syncing_ = true;
    list_->setCurrentRow(-1);
    syncing_ = wasSyncing;
    updateButtons();
}

void LayerListWidget::rebuild()
{
    rebuildQueued_ = false;
    const QString current = currentLayerId();
    syncing_ = true;
    const QSignalBlocker blocker(list_);
    list_->clear();
    const WorkspaceViewState* view = project_ ? project_->view(viewId_) : nullptr;
    if (view) {
        const WorkspaceDocument& document = project_->document();
        // The document keeps the drawing order bottom first; the list shows the top first.
        for (auto it = view->layers.crbegin(); it != view->layers.crend(); ++it) {
            const WorkspaceLayerState& state = *it;
            const WorkspaceLayerData* layer = document.layer(state.layerId);
            // Groups and the parameter file are not drawn themselves.
            if (!layer || !state.visible || layer->kind == WorkspaceLayerKind::Group ||
                layer->kind == WorkspaceLayerKind::Parameters) continue;
            QString text = ObjectTreeWidget::displayName(*layer);
            if (const WorkspaceLayerData* group = document.layer(layer->parentId))
                text = group->name + QStringLiteral(" · ") + text;
            auto* item = new QListWidgetItem(Swatch(*layer, state), text, list_);
            QString tip = text;
            if (!layer->sourcePath.isEmpty()) tip += QStringLiteral("\n") + QDir::toNativeSeparators(layer->sourcePath);
            item->setToolTip(tip);
            item->setData(LayerRole, layer->id);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
            if (layer->id == current) list_->setCurrentItem(item);
        }
    }
    syncing_ = false;
    updateButtons();
}

void LayerListWidget::updateButtons()
{
    const int row = list_->currentRow();
    const int count = list_->count();
    top_->setEnabled(row > 0);
    up_->setEnabled(row > 0);
    down_->setEnabled(row >= 0 && row + 1 < count);
    bottom_->setEnabled(row >= 0 && row + 1 < count);
    hide_->setEnabled(row >= 0);
}

bool LayerListWidget::moveCurrent(const Move move)
{
    const int row = list_->currentRow();
    if (row < 0) return false;
    const int last = list_->count() - 1;
    int target = row;
    switch (move) {
    case Move::Top: target = 0; break;
    case Move::Up: target = row - 1; break;
    case Move::Down: target = row + 1; break;
    case Move::Bottom: target = last; break;
    }
    if (target < 0 || target > last || target == row) return false;
    return moveTo(currentLayerId(), target);
}

bool LayerListWidget::moveTo(const QString& layerId, int position)
{
    QStringList order = shownLayerIds();
    const qsizetype from = order.indexOf(layerId);
    if (from < 0 || position < 0 || position >= order.size() || from == position) return false;
    order.move(from, position);
    applyOrder(order);
    selectLayer(layerId);
    return true;
}

void LayerListWidget::applyOrder(const QStringList& topToBottom)
{
    const WorkspaceViewState* view = project_ ? project_->view(viewId_) : nullptr;
    if (!view) return;
    // Hidden layers keep their places; the shown ones take the new order.
    QStringList full;
    QVector<qsizetype> positions;
    QSet<QString> shown(topToBottom.cbegin(), topToBottom.cend());
    for (const WorkspaceLayerState& state : view->layers) {
        if (shown.contains(state.layerId)) positions.push_back(full.size());
        full.push_back(state.layerId);
    }
    if (positions.size() != topToBottom.size()) {
        rebuild();
        return;
    }
    for (qsizetype index = 0; index < positions.size(); ++index)
        full[positions.at(index)] = topToBottom.at(topToBottom.size() - 1 - index);
    QString error;
    if (!project_->setLayerOrderInView(viewId_, full, &error))
        qWarning("Layer order not applied: %s", qPrintable(error));
    rebuild();
}

void LayerListWidget::hideCurrent()
{
    const QString id = currentLayerId();
    const WorkspaceViewState* view = project_ ? project_->view(viewId_) : nullptr;
    if (id.isEmpty() || !view) return;
    for (const WorkspaceLayerState& state : view->layers) {
        if (state.layerId != id) continue;
        WorkspaceLayerState hidden = state;
        hidden.visible = false;
        QString error;
        if (!project_->setLayerState(viewId_, hidden, &error))
            qWarning("Layer not hidden: %s", qPrintable(error));
        return;
    }
}
