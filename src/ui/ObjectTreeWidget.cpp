#include "ObjectTreeWidget.h"

#include "model/Project.h"
#include "model/ProjectNode.h"

#include <QDir>
#include <QDragMoveEvent>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QSignalBlocker>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <optional>

namespace {

constexpr int LayerRole = Qt::UserRole;      // the layer id of a layer node
constexpr int ModelRole = Qt::UserRole + 1;  // ModelObject of a model node
constexpr int KeyRole = Qt::UserRole + 2;    // the node id ("preview" for the preview)
constexpr int KindRole = Qt::UserRole + 3;   // ProjectNodeKind
constexpr int CheckRole = Qt::UserRole + 4;  // last applied aggregate state
constexpr int RemovableRole = Qt::UserRole + 5;

const QString PreviewKey = QStringLiteral("preview");

ProjectNodeKind Kind(const QTreeWidgetItem* item)
{
    return static_cast<ProjectNodeKind>(item->data(0, KindRole).toInt());
}

bool IsGroup(const ProjectNodeKind kind)
{
    return kind == ProjectNodeKind::Group || kind == ProjectNodeKind::Folder ||
        kind == ProjectNodeKind::ResultPackage || kind == ProjectNodeKind::HybridOverlay;
}

const char* LoadCommand(const ProjectObjectType type)
{
    switch (type) {
    case ProjectObjectType::Terrain: return QT_TRANSLATE_NOOP("ObjectTreeWidget", "Open Bathymetry...");
    case ProjectObjectType::Parameters: return QT_TRANSLATE_NOOP("ObjectTreeWidget", "Open .par file...");
    case ProjectObjectType::Results: return QT_TRANSLATE_NOOP("ObjectTreeWidget", "Open Result Package...");
    case ProjectObjectType::Hybrid: return QT_TRANSLATE_NOOP("ObjectTreeWidget", "Open MC/DG Overlay...");
    case ProjectObjectType::Gauges: return QT_TRANSLATE_NOOP("ObjectTreeWidget", "Place Gauge");
    case ProjectObjectType::Labels: return QT_TRANSLATE_NOOP("ObjectTreeWidget", "Add Label");
    default: return nullptr;
    }
}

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
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDropIndicatorShown(false);
    setDefaultDropAction(Qt::CopyAction);
    connect(this, &QTreeWidget::itemChanged, this, &ObjectTreeWidget::onItemChanged);
    connect(this, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
        if (syncing_ || !current) return;
        const QString layer = current->data(0, LayerRole).toString();
        const auto model = static_cast<ModelObject>(current->data(0, ModelRole).toInt());
        if (!layer.isEmpty() && Kind(current) != ProjectNodeKind::Folder) emit layerSelected(layer);
        else if (model != ModelObject::None || Kind(current) == ProjectNodeKind::TypeRoot ||
                 Kind(current) == ProjectNodeKind::Folder) emit modelObjectSelected(model);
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
                QTimer::singleShot(0, this, [this] {
                    if (rebuildQueued_) rebuild();
                });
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
    QHash<QString, bool> expanded;
    const QString current = currentItem() ? currentItem()->data(0, KeyRole).toString() : QString();
    std::function<void(QTreeWidgetItem*)> remember = [&](QTreeWidgetItem* item) {
        for (int index = 0; index < item->childCount(); ++index) {
            QTreeWidgetItem* child = item->child(index);
            if (child->childCount() > 0) expanded.insert(child->data(0, KeyRole).toString(), child->isExpanded());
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
    for (const ProjectNode& node : ProjectNode::Collect(*project_, viewId_)) {
        auto* item = new QTreeWidgetItem;
        item->setText(0, node.name);
        item->setData(0, KeyRole, node.id);
        item->setData(0, KindRole, static_cast<int>(node.kind));
        item->setData(0, RemovableRole, node.removable);
        Qt::ItemFlags flags = Qt::ItemIsEnabled;
        if (node.isLayer()) {
            QString tip = node.fullName;
            if (!node.sourcePath.isEmpty()) tip += QStringLiteral("\n") + QDir::toNativeSeparators(node.sourcePath);
            item->setToolTip(0, tip);
            item->setData(0, LayerRole, node.id);
            item->setCheckState(0, node.visible ? Qt::Checked : Qt::Unchecked);
            flags |= Qt::ItemIsSelectable | Qt::ItemIsUserCheckable;
            if (node.drawable || node.kind == ProjectNodeKind::Parameters) flags |= Qt::ItemIsDragEnabled;
            if (node.kind == ProjectNodeKind::Folder) flags |= Qt::ItemIsDropEnabled;
        } else if (node.kind == ProjectNodeKind::ModelFolder || node.kind == ProjectNodeKind::TypeRoot) {
            QFont bold = item->font(0);
            bold.setBold(true);
            item->setFont(0, bold);
            if (node.kind == ProjectNodeKind::TypeRoot) flags |= Qt::ItemIsSelectable | Qt::ItemIsDropEnabled;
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
    if (!preview_.isEmpty()) {
        auto* item = new QTreeWidgetItem;
        item->setText(0, tr("Preview: %1").arg(preview_));
        item->setToolTip(0, tr("A result file shown in this map window only; it is not part of the project."));
        item->setData(0, KeyRole, PreviewKey);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        items.value(ProjectNode::TypeRootId(ProjectObjectType::Results))->addChild(item);
    }

    std::function<void(QTreeWidgetItem*)> restore = [&](QTreeWidgetItem* item) {
        for (int index = 0; index < item->childCount(); ++index) {
            QTreeWidgetItem* child = item->child(index);
            if (child->childCount() > 0) {
                const bool openByDefault = Kind(child) != ProjectNodeKind::ResultPackage &&
                    Kind(child) != ProjectNodeKind::HybridOverlay;
                child->setExpanded(expanded.value(child->data(0, KeyRole).toString(), openByDefault));
            } else if (Kind(child) == ProjectNodeKind::TypeRoot) {
                child->setText(0, tr("%1 (empty)").arg(child->text(0)));
                child->setForeground(0, palette().brush(QPalette::PlaceholderText));
            }
            if (Kind(child) == ProjectNodeKind::TypeRoot) child->setToolTip(0, child->text(0));
            if (!current.isEmpty() && child->data(0, KeyRole).toString() == current) setCurrentItem(child);
            restore(child);
        }
    };
    restore(invisibleRootItem());
    refreshChecks();
    syncing_ = false;
}

void ObjectTreeWidget::refreshChecks()
{
    if (!project_) return;
    // A view change can arrive before the queued structural update has run.
    // Apply it first so new objects can already be selected in this map.
    if (rebuildQueued_) {
        rebuild();
        return;
    }
    const WorkspaceViewState* view = project_->view(viewId_);
    if (!view) return;
    const bool wasSyncing = syncing_;
    syncing_ = true;
    const QSignalBlocker blocker(this);
    QHash<QString, bool> visibility;
    for (const WorkspaceLayerState& state : view->layers)
        visibility.insert(state.layerId, state.visible);
    std::function<std::optional<Qt::CheckState>(QTreeWidgetItem*)> update =
        [&](QTreeWidgetItem* item) -> std::optional<Qt::CheckState> {
        std::optional<Qt::CheckState> combined;
        const auto add = [&combined](const std::optional<Qt::CheckState> state) {
            if (state) combined = combined && combined != state ? Qt::PartiallyChecked : *state;
        };
        for (int index = 0; index < item->childCount(); ++index) add(update(item->child(index)));
        const QString layerId = item->data(0, LayerRole).toString();
        if (layerId.isEmpty()) return std::nullopt;
        const bool group = IsGroup(Kind(item));
        const Qt::CheckState state = group ? combined.value_or(Qt::Unchecked)
            : visibility.value(layerId) ? Qt::Checked : Qt::Unchecked;
        item->setCheckState(0, state);
        item->setData(0, CheckRole, static_cast<int>(state));
        if (!group) add(state);
        return combined;
    };
    update(invisibleRootItem());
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
    const bool partlyShownFolder = Kind(item) == ProjectNodeKind::Folder &&
        item->data(0, CheckRole).toInt() == Qt::PartiallyChecked;
    setVisibility({id}, item->checkState(0) != Qt::Unchecked && !partlyShownFolder);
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
    return {ProjectNodeMime::Type, ProjectNodeMime::TreeType, QStringLiteral("text/uri-list")};
}

QMimeData* ObjectTreeWidget::mimeData(const QList<QTreeWidgetItem*>& items) const
{
    if (!project_) return nullptr;
    QStringList ids;
    QStringList treeIds;
    for (const QTreeWidgetItem* item : items) {
        if (!item || !(item->flags() & Qt::ItemIsDragEnabled)) continue;
        const QString id = item->data(0, LayerRole).toString();
        if (id.isEmpty()) continue;
        if (Kind(item) != ProjectNodeKind::Parameters && !ids.contains(id)) ids.push_back(id);
        if (!treeIds.contains(id)) treeIds.push_back(id);
    }
    if (treeIds.isEmpty()) return nullptr;
    auto* mime = ids.isEmpty() ? new QMimeData : ProjectNodeMime::Encode(*project_, ids);
    if (ids != treeIds) ProjectNodeMime::AddTreeNodes(*mime, *project_, treeIds);
    return mime;
}

QString ObjectTreeWidget::currentLayerId() const
{
    return currentItem() && Kind(currentItem()) != ProjectNodeKind::Folder
        ? currentItem()->data(0, LayerRole).toString() : QString();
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
    const QString id = item->data(0, KeyRole).toString();
    const auto type = ProjectNode::ContainerType(project_->document(), id);
    const auto kind = Kind(item);
    if (type != ProjectObjectType::None) {
        if (const char* command = LoadCommand(type))
            menu.addAction(tr(command), this, [this, id] { emit loadRequested(id, {}); });
        menu.addAction(tr("New Folder..."), this, [this, id] { editFolderName(id, true); });
        if (kind == ProjectNodeKind::Folder) {
            menu.addAction(tr("Rename Folder..."), this, [this, id] { editFolderName(id, false); });
            menu.addAction(tr("Delete Folder"), this, [this, id] {
                QString error;
                if (project_ && !project_->deleteObjectFolder(id, &error)) emit statusMessage(error);
            });
        }
    }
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
    if (item->data(0, RemovableRole).toBool() && project_->document().layer(id)) {
        menu.addSeparator();
        menu.addAction(tr("Remove from Project"), this, [this, id] { emit removeRequested(id); });
    }
    if (!menu.isEmpty()) menu.exec(viewport()->mapToGlobal(position));
}

void ObjectTreeWidget::editFolderName(const QString& id, const bool create)
{
    const QPointer<Project> project = project_;
    if (!project) return;
    const auto* folder = project->document().layer(id);
    if (!create && (!folder || !folder->isObjectFolder())) return;
    bool accepted = false;
    const QString name = QInputDialog::getText(this, create ? tr("New Folder") : tr("Rename Folder"),
        tr("Folder name:"), QLineEdit::Normal, create ? QString{} : folder->name, &accepted).trimmed();
    if (!accepted || project != project_ || !project) return;
    QString error;
    const QString selected = create ? project->createObjectFolder(id, name, &error)
        : project->renameObjectFolder(id, name, &error) ? id : QString{};
    if (selected.isEmpty()) {
        emit statusMessage(error);
        return;
    }
    rebuild();
    if (auto* item = itemOf(selected)) {
        setCurrentItem(item);
        scrollToItem(item);
    }
}

void ObjectTreeWidget::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_F2 && currentItem() && Kind(currentItem()) == ProjectNodeKind::Folder) {
        editFolderName(currentNodeId(), false);
        event->accept();
        return;
    }
    QTreeWidget::keyPressEvent(event);
}

void ObjectTreeWidget::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasUrls() || ProjectNodeMime::Has(event->mimeData()) ||
        event->mimeData()->hasFormat(ProjectNodeMime::TreeType))
        event->acceptProposedAction();
}

void ObjectTreeWidget::dragMoveEvent(QDragMoveEvent* event)
{
    const auto* item = itemAt(event->position().toPoint());
    if (item && (item->flags() & Qt::ItemIsDropEnabled)) event->acceptProposedAction();
    else event->ignore();
}

void ObjectTreeWidget::dropEvent(QDropEvent* event)
{
    const auto* item = itemAt(event->position().toPoint());
    if (!project_ || !item || !(item->flags() & Qt::ItemIsDropEnabled)) {
        event->ignore();
        return;
    }
    const QString target = item->data(0, KeyRole).toString();
    if (event->mimeData()->hasUrls()) {
        QStringList paths;
        for (const QUrl& url : event->mimeData()->urls()) {
            if (!url.isLocalFile()) {
                emit statusMessage(tr("Drop local files or folders from Explorer."));
                event->ignore();
                return;
            }
            paths.push_back(url.toLocalFile());
        }
        if (!paths.isEmpty()) emit loadRequested(target, paths);
    } else {
        const QStringList ids = ProjectNodeMime::DecodeTreeNodes(event->mimeData(), *project_);
        QString error;
        if (ids.isEmpty() || !project_->moveObjects(ids, target, &error)) {
            emit statusMessage(ids.isEmpty() ? tr("These objects belong to another project.") : error);
            event->ignore();
            return;
        }
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
}
