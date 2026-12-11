#include "ObjectTreeWidget.h"

#include "model/Project.h"
#include "model/ProjectNode.h"

#include <QDir>
#include <QHeaderView>
#include <QMenu>
#include <QMimeData>
#include <QSet>
#include <QSignalBlocker>
#include <QTimer>

#include <functional>

namespace {

constexpr int LayerRole = Qt::UserRole;      // the layer id of a layer node
constexpr int ModelRole = Qt::UserRole + 1;  // ModelObject of a model node
constexpr int KeyRole = Qt::UserRole + 2;    // the node id ("preview" for the preview)
constexpr int KindRole = Qt::UserRole + 3;   // ProjectNodeKind

const QString PreviewKey = QStringLiteral("preview");

} // namespace

ObjectTreeWidget::ObjectTreeWidget(QWidget* parent)
    : QTreeWidget(parent)
{
    setObjectName(QStringLiteral("objectTree"));
    setHeaderHidden(true);
    setColumnCount(1);
    setIndentation(14);
    setUniformRowHeights(true);
    setTextElideMode(Qt::ElideMiddle);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setContextMenuPolicy(Qt::CustomContextMenu);
    setMinimumWidth(160);
    // Objects are dragged out (to a map window, a map tab, the layer list);
    // nothing is dropped into the tree, and a drop never moves an object.
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragOnly);
    setDefaultDropAction(Qt::CopyAction);
    connect(this, &QTreeWidget::itemChanged, this, &ObjectTreeWidget::onItemChanged);
    connect(this, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
        if (syncing_ || !current) return;
        const QString layer = current->data(0, LayerRole).toString();
        const auto model = static_cast<ModelObject>(current->data(0, ModelRole).toInt());
        if (!layer.isEmpty()) emit layerSelected(layer);
        else if (model != ModelObject::None) emit modelObjectSelected(model);
    });
    connect(this, &QTreeWidget::customContextMenuRequested, this, &ObjectTreeWidget::showContextMenu);
}

void ObjectTreeWidget::bind(Project* project, const QString& viewId)
{
    if (project_ != project) {
        if (project_) disconnect(project_, nullptr, this, nullptr);
        project_ = project;
        if (project_) {
            // Several notifications of one edit become one rebuild.
            const auto queue = [this] {
                if (rebuildQueued_) return;
                rebuildQueued_ = true;
                QTimer::singleShot(0, this, &ObjectTreeWidget::rebuild);
            };
            connect(project_, &Project::layersChanged, this, queue);
            connect(project_, &Project::viewChanged, this, [this](const QString& changed) {
                if (changed == viewId_) refreshChecks();
            });
        }
    }
    viewId_ = viewId;
    rebuild();
}

QString ObjectTreeWidget::displayName(const WorkspaceLayerData& layer)
{
    return ProjectNode::DisplayName(layer);
}

ObjectTreeWidget::ModelObject ObjectTreeWidget::modelObjectOf(const QString& nodeId)
{
    if (nodeId == ProjectNode::DataSourcesId) return ModelObject::DataSources;
    if (nodeId == ProjectNode::DomainId) return ModelObject::Domain;
    if (nodeId == ProjectNode::BuildingsId) return ModelObject::Buildings;
    if (nodeId == ProjectNode::GaugesId) return ModelObject::Gauges;
    if (nodeId == ProjectNode::ScenarioId) return ModelObject::Scenario;
    return ModelObject::None;
}

void ObjectTreeWidget::rebuild()
{
    rebuildQueued_ = false;
    // Keep what the user collapsed and selected across the rebuild.
    QSet<QString> collapsed;
    const QString current = currentItem() ? currentItem()->data(0, KeyRole).toString() : QString();
    std::function<void(QTreeWidgetItem*)> remember = [&](QTreeWidgetItem* item) {
        for (int index = 0; index < item->childCount(); ++index) {
            QTreeWidgetItem* child = item->child(index);
            if (child->childCount() > 0 && !child->isExpanded()) collapsed.insert(child->data(0, KeyRole).toString());
            remember(child);
        }
    };
    remember(invisibleRootItem());

    syncing_ = true;
    const QSignalBlocker blocker(this);
    clear();
    if (!project_) {
        syncing_ = false;
        return;
    }
    // The nodes come parents first: each one goes under its parent's item.
    QHash<QString, QTreeWidgetItem*> items;
    QTreeWidgetItem* modelFolder = nullptr;
    for (const ProjectNode& node : ProjectNode::Collect(*project_, viewId_)) {
        auto* item = new QTreeWidgetItem;
        item->setText(0, node.name);
        item->setData(0, KeyRole, node.id);
        item->setData(0, KindRole, static_cast<int>(node.kind));
        Qt::ItemFlags flags = Qt::ItemIsEnabled;
        if (node.isLayer()) {
            QString tip = node.fullName;
            if (!node.sourcePath.isEmpty()) tip += QStringLiteral("\n") + QDir::toNativeSeparators(node.sourcePath);
            item->setToolTip(0, tip);
            item->setData(0, LayerRole, node.id);
            item->setCheckState(0, node.visible ? Qt::Checked : Qt::Unchecked);
            flags |= Qt::ItemIsSelectable | Qt::ItemIsUserCheckable;
            if (node.drawable) flags |= Qt::ItemIsDragEnabled;
        } else if (node.kind == ProjectNodeKind::ModelFolder) {
            QFont bold = item->font(0);
            bold.setBold(true);
            item->setFont(0, bold);
            modelFolder = item;
        } else {
            item->setData(0, ModelRole, static_cast<int>(modelObjectOf(node.id)));
            flags |= Qt::ItemIsSelectable;
        }
        item->setFlags(flags);
        if (QTreeWidgetItem* parent = items.value(node.parentId)) parent->addChild(item);
        else addTopLevelItem(item);
        items.insert(node.id, item);
    }
    static const struct { const QString* id; const char* tip; } tips[] = {
        {&ProjectNode::DataSourcesId, QT_TR_NOOP("Units, registration, missing data and links of the input files")},
        {&ProjectNode::DomainId, QT_TR_NOOP("Calculation regions, nested grids and the runup mesh")},
        {&ProjectNode::BuildingsId, QT_TR_NOOP("Buildings and the RF design profile")},
        {&ProjectNode::GaugesId, QT_TR_NOOP("Gauge points and their recorded series")},
        {&ProjectNode::ScenarioId, QT_TR_NOOP("The canonical scenario of the calculation")},
    };
    for (const auto& tip : tips)
        if (QTreeWidgetItem* item = items.value(*tip.id)) item->setToolTip(0, tr(tip.tip));
    // A group is shown when any of its layers is: its box is partly checked.
    for (QTreeWidgetItem* item : std::as_const(items)) {
        const auto kind = static_cast<ProjectNodeKind>(item->data(0, KindRole).toInt());
        if (item->childCount() == 0 || (kind != ProjectNodeKind::Group && kind != ProjectNodeKind::ResultPackage &&
                                        kind != ProjectNodeKind::HybridOverlay)) continue;
        int shown = 0;
        for (int index = 0; index < item->childCount(); ++index)
            shown += item->child(index)->checkState(0) == Qt::Checked ? 1 : 0;
        item->setCheckState(0, shown == 0 ? Qt::Unchecked : shown == item->childCount() ? Qt::Checked : Qt::PartiallyChecked);
    }

    if (!preview_.isEmpty()) {
        auto* item = new QTreeWidgetItem;
        item->setText(0, tr("Preview: %1").arg(preview_));
        item->setToolTip(0, tr("A result file shown in this map window only; it is not part of the project."));
        item->setData(0, KeyRole, PreviewKey);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        // Above the model, below the project's objects.
        const int at = modelFolder ? indexOfTopLevelItem(modelFolder) : topLevelItemCount();
        insertTopLevelItem(at, item);
    }

    std::function<void(QTreeWidgetItem*)> restore = [&](QTreeWidgetItem* item) {
        for (int index = 0; index < item->childCount(); ++index) {
            QTreeWidgetItem* child = item->child(index);
            if (child->childCount() > 0) child->setExpanded(!collapsed.contains(child->data(0, KeyRole).toString()));
            if (!current.isEmpty() && child->data(0, KeyRole).toString() == current) setCurrentItem(child);
            restore(child);
        }
    };
    restore(invisibleRootItem());
    syncing_ = false;
}

void ObjectTreeWidget::refreshChecks()
{
    if (!project_) return;
    const WorkspaceViewState* view = project_->view(viewId_);
    if (!view) return;
    // A new layer or a removed one changes the structure: rebuild.
    int layerItems = 0;
    std::function<void(QTreeWidgetItem*)> count = [&](QTreeWidgetItem* item) {
        for (int index = 0; index < item->childCount(); ++index) {
            if (!item->child(index)->data(0, LayerRole).toString().isEmpty()) ++layerItems;
            count(item->child(index));
        }
    };
    count(invisibleRootItem());
    if (layerItems != project_->document().layers().size()) {
        rebuild();
        return;
    }
    const bool wasSyncing = syncing_;
    syncing_ = true;
    const QSignalBlocker blocker(this);
    const auto isGroup = [](const QTreeWidgetItem* item) {
        const auto kind = static_cast<ProjectNodeKind>(item->data(0, KindRole).toInt());
        return kind == ProjectNodeKind::Group || kind == ProjectNodeKind::ResultPackage ||
               kind == ProjectNodeKind::HybridOverlay;
    };
    // Objects with children (terrain, parameters) keep their own state; groups follow their parts.
    for (const WorkspaceLayerState& state : view->layers)
        if (QTreeWidgetItem* item = itemOf(state.layerId); item && !isGroup(item))
            item->setCheckState(0, state.visible ? Qt::Checked : Qt::Unchecked);
    std::function<void(QTreeWidgetItem*)> groups = [&](QTreeWidgetItem* item) {
        for (int index = 0; index < item->childCount(); ++index) groups(item->child(index));
        if (item == invisibleRootItem() || !isGroup(item) || item->childCount() == 0) return;
        int shown = 0;
        for (int index = 0; index < item->childCount(); ++index)
            shown += item->child(index)->checkState(0) == Qt::Checked ? 1 : 0;
        item->setCheckState(0, shown == 0 ? Qt::Unchecked : shown == item->childCount() ? Qt::Checked : Qt::PartiallyChecked);
    };
    groups(invisibleRootItem());
    syncing_ = wasSyncing;
}

QTreeWidgetItem* ObjectTreeWidget::itemOf(const QString& nodeId) const
{
    if (nodeId.isEmpty()) return nullptr;
    QTreeWidgetItem* found = nullptr;
    std::function<void(QTreeWidgetItem*)> search = [&](QTreeWidgetItem* item) {
        for (int index = 0; !found && index < item->childCount(); ++index) {
            if (item->child(index)->data(0, KeyRole).toString() == nodeId) found = item->child(index);
            else search(item->child(index));
        }
    };
    search(invisibleRootItem());
    return found;
}

void ObjectTreeWidget::onItemChanged(QTreeWidgetItem* item, int)
{
    if (syncing_ || !project_ || !item) return;
    const QString id = item->data(0, LayerRole).toString();
    if (id.isEmpty() || !project_->document().layer(id)) return;
    setVisibility({id}, item->checkState(0) != Qt::Unchecked);
}

void ObjectTreeWidget::setVisibility(const QStringList& layerIds, bool visible)
{
    if (!project_) return;
    // The project applies the rules (groups, one MC/DG overlay per map) as one undo step.
    QString error;
    if (!project_->showObjectsInView(viewId_, layerIds, visible, &error))
        qWarning("Layer visibility not applied: %s", qPrintable(error));
    refreshChecks();
}

QStringList ObjectTreeWidget::mimeTypes() const
{
    return {ProjectNodeMime::Type};
}

QMimeData* ObjectTreeWidget::mimeData(const QList<QTreeWidgetItem*>& items) const
{
    if (!project_) return nullptr;
    QStringList ids;
    for (const QTreeWidgetItem* item : items) {
        if (!item || !(item->flags() & Qt::ItemIsDragEnabled)) continue;
        const QString id = item->data(0, LayerRole).toString();
        if (!id.isEmpty() && !ids.contains(id)) ids.push_back(id);
    }
    if (ids.isEmpty()) return nullptr;
    return ProjectNodeMime::Encode(*project_, ids);
}

QString ObjectTreeWidget::currentLayerId() const
{
    return currentItem() ? currentItem()->data(0, LayerRole).toString() : QString();
}

QString ObjectTreeWidget::currentNodeId() const
{
    return currentItem() ? currentItem()->data(0, KeyRole).toString() : QString();
}

ObjectTreeWidget::ModelObject ObjectTreeWidget::currentModelObject() const
{
    return currentItem() ? static_cast<ModelObject>(currentItem()->data(0, ModelRole).toInt()) : ModelObject::None;
}

void ObjectTreeWidget::selectLayer(const QString& layerId)
{
    QTreeWidgetItem* item = itemOf(layerId);
    if (!item || item == currentItem()) return;
    const bool wasSyncing = syncing_;
    syncing_ = true;
    setCurrentItem(item);
    scrollToItem(item);
    syncing_ = wasSyncing;
}

void ObjectTreeWidget::selectModelObject(const ModelObject object)
{
    std::function<QTreeWidgetItem*(QTreeWidgetItem*)> search = [&](QTreeWidgetItem* item) -> QTreeWidgetItem* {
        for (int index = 0; index < item->childCount(); ++index) {
            if (static_cast<ModelObject>(item->child(index)->data(0, ModelRole).toInt()) == object) return item->child(index);
            if (QTreeWidgetItem* found = search(item->child(index))) return found;
        }
        return nullptr;
    };
    QTreeWidgetItem* item = search(invisibleRootItem());
    if (!item || item == currentItem()) return;
    const bool wasSyncing = syncing_;
    syncing_ = true;
    setCurrentItem(item);
    scrollToItem(item);
    syncing_ = wasSyncing;
}

void ObjectTreeWidget::setPreview(const QString& title)
{
    if (preview_ == title) return;
    preview_ = title;
    rebuild();
}

void ObjectTreeWidget::showContextMenu(const QPoint& position)
{
    QTreeWidgetItem* item = itemAt(position);
    if (!item || !project_) return;
    QMenu menu(this);
    if (item->data(0, KeyRole).toString() == PreviewKey) {
        menu.addAction(tr("Close Preview"), this, [this] { emit closePreviewRequested(); });
        menu.exec(viewport()->mapToGlobal(position));
        return;
    }
    const QString id = item->data(0, LayerRole).toString();
    if (!project_->document().layer(id)) return;
    const auto nodes = ProjectNode::Collect(*project_, viewId_);
    const auto node = std::find_if(nodes.cbegin(), nodes.cend(), [&id](const ProjectNode& value) { return value.id == id; });
    if (node == nodes.cend()) return;
    if (item->flags() & Qt::ItemIsUserCheckable) {
        // The menu runs its own event loop: the tree may be rebuilt meanwhile,
        // so the action finds the layer again by its id and map window.
        const bool shown = item->checkState(0) != Qt::Unchecked;
        const QString viewId = viewId_;
        menu.addAction(shown ? tr("Hide in This Window") : tr("Show in This Window"), this, [this, id, viewId, shown] {
            if (viewId != viewId_ || !project_ || !project_->document().layer(id)) return;
            setVisibility({id}, !shown);
        });
    }
    if (node->removable) {
        menu.addSeparator();
        menu.addAction(tr("Remove from Project"), this, [this, id] { emit removeRequested(id); });
    }
    if (!menu.isEmpty()) menu.exec(viewport()->mapToGlobal(position));
}
