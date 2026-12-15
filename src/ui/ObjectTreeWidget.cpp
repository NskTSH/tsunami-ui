#include "ObjectTreeWidget.h"
#include "SvgIcon.h"

#include "model/Project.h"
#include "model/ProjectNode.h"

#include <QDir>
#include <QDragMoveEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QSet>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>
#include <optional>

namespace {

constexpr int LayerRole = Qt::UserRole;      // the layer id of a layer node
constexpr int ModelRole = Qt::UserRole + 1;  // ModelObject of a model node
constexpr int KeyRole = Qt::UserRole + 2;    // the node id ("preview" for the preview)
constexpr int ModelIdRole = Qt::UserRole + 10;
constexpr int KindRole = Qt::UserRole + 3;   // ProjectNodeKind
constexpr int CheckRole = Qt::UserRole + 4;  // last applied aggregate state
constexpr int RemovableRole = Qt::UserRole + 5;

const QString PreviewKey = QStringLiteral("preview");

ProjectNodeKind Kind(const QTreeWidgetItem* item)
{
    return static_cast<ProjectNodeKind>(item->data(0, KindRole).toInt());
}

bool IsSection(const ProjectNodeKind kind)
{
    return kind == ProjectNodeKind::TypeRoot || kind == ProjectNodeKind::ModelFolder;
}

bool IsGroup(const ProjectNodeKind kind)
{
    return IsSection(kind) || kind == ProjectNodeKind::Group || kind == ProjectNodeKind::Folder ||
        kind == ProjectNodeKind::ResultPackage || kind == ProjectNodeKind::HybridOverlay;
}

QIcon TreeIcon(const char* name)
{
    static QHash<QString, QIcon> icons;
    const QString key = QString::fromLatin1(name);
    auto it = icons.find(key);
    if (it == icons.end())
        it = icons.insert(key, QIcon(new SvgIconEngine(QStringLiteral(":/object-tree/") + key + QStringLiteral(".svg"))));
    return it.value();
}

const char* IconName(const ProjectNode& node)
{
    switch (node.kind) {
    case ProjectNodeKind::TypeRoot:
        switch (node.type) {
        case ProjectObjectType::Terrain: return "terrain";
        case ProjectObjectType::Parameters: return "parameters";
        case ProjectObjectType::Results: return "results";
        case ProjectObjectType::Hybrid: return "layers";
        case ProjectObjectType::Gauges: return "gauge";
        case ProjectObjectType::Labels: return "label";
        case ProjectObjectType::Buildings: return "buildings";
        case ProjectObjectType::Model: return "model";
        case ProjectObjectType::None: return "folder";
        }
        break;
    case ProjectNodeKind::Terrain:
    case ProjectNodeKind::InputRaster: return "terrain-file";
    case ProjectNodeKind::Parameters: return "parameters";
    case ProjectNodeKind::ResultPackage: return "package";
    case ProjectNodeKind::ResultField:
    case ProjectNodeKind::TimeFrame: return "field";
    case ProjectNodeKind::HybridOverlay:
    case ProjectNodeKind::HybridPart: return "layers";
    case ProjectNodeKind::DerivedOverlay: return "overlay";
    case ProjectNodeKind::Gauges: return "gauge";
    case ProjectNodeKind::Labels: return "label";
    case ProjectNodeKind::Structures: return "buildings";
    case ProjectNodeKind::Group:
    case ProjectNodeKind::Folder: return "folder";
    case ProjectNodeKind::Model:
    case ProjectNodeKind::ModelFolder: return "model";
    case ProjectNodeKind::ModelObject:
        if (node.modelPage == ProjectNode::DataSourcesId) return "terrain-file";
        if (node.modelPage == ProjectNode::DomainId) return "domain";
        if (node.modelPage == ProjectNode::BuildingsId) return "buildings";
        if (node.modelPage == ProjectNode::GaugesId) return "gauge";
        return "editor";
    }
    return "folder";
}

} // namespace

ObjectTreeWidget::ObjectTreeWidget(QWidget* parent)
    : QTreeWidget(parent)
{
    Q_INIT_RESOURCE(object_tree_icons);
    setObjectName(QStringLiteral("objectTree"));
    setColumnCount(1);
    setHeaderLabel(tr("Name"));
    header()->setSectionsClickable(true);
    header()->setSortIndicatorShown(false);
    setIconSize(QSize(16, 16));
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
    connect(header(), &QHeaderView::sectionClicked, this, [this](int column) {
        if (column != 0) return;
        sortOrder_ = sortOrder_ == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
        header()->setSortIndicator(0, *sortOrder_);
        header()->setSortIndicatorShown(true);
        sortObjects();
    });
    connect(this, &QTreeWidget::itemChanged, this, &ObjectTreeWidget::onItemChanged);
    connect(this, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current, QTreeWidgetItem* previous) {
        if (syncing_ || !current) return;
        const QString layer = current->data(0, LayerRole).toString();
        const auto model = static_cast<ModelObject>(current->data(0, ModelRole).toInt());
        const auto kind = Kind(current);
        const auto id = current->data(0, ModelIdRole).toString();
        const auto previousKey = previous ? previous->data(0, KeyRole).toString() : QString{};
        QString error;
        if (!id.isEmpty() && project_ && !project_->setCurrentModel(id, &error)) {
            {
                const QSignalBlocker blocker(this);
                setCurrentItem(itemOf(previousKey));
            }
            emit statusMessage(error);
            return;
        }
        if (!layer.isEmpty() && kind != ProjectNodeKind::Folder) emit layerSelected(layer);
        else if (model != ModelObject::None || IsSection(kind) ||
                 kind == ProjectNodeKind::Folder || kind == ProjectNodeKind::Model) emit modelObjectSelected(model);
    });
    connect(this, &QTreeWidget::customContextMenuRequested, this, &ObjectTreeWidget::showContextMenu);
}

QWidget* ObjectTreeWidget::createPanel(QWidget* parent)
{
    auto* panel = new QWidget(parent);
    panel->setObjectName(QStringLiteral("objectTreePanel"));
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(1);

    auto* tools = new QHBoxLayout;
    tools->setContentsMargins(2, 1, 2, 1);
    tools->setSpacing(2);
    auto* home = new QToolButton(panel);
    home->setObjectName(QStringLiteral("objectTreeHome"));
    home->setIcon(TreeIcon("home"));
    home->setText(tr("Collapse to Sections"));
    home->setToolTip(home->text());
    tools->addWidget(home);

    auto* add = new QToolButton(panel);
    add->setObjectName(QStringLiteral("objectTreeAdd"));
    add->setIcon(TreeIcon("add"));
    add->setText(tr("Add"));
    add->setToolTip(add->text());
    connect(add, &QToolButton::clicked, this, [this, add] {
        if (!project_) return;
        QMenu menu(this);
        addObjectActions(menu, currentItem() ? currentItem() : topLevelItem(0));
        if (!menu.isEmpty()) menu.exec(add->mapToGlobal(QPoint(0, add->height())));
    });
    tools->addWidget(add);

    auto* search = new QLineEdit(panel);
    search->setObjectName(QStringLiteral("objectTreeSearch"));
    search->setPlaceholderText(tr("Search"));
    search->setAccessibleName(search->placeholderText());
    search->setClearButtonEnabled(true);
    auto* magnifier = search->addAction(TreeIcon("search"), QLineEdit::TrailingPosition);
    magnifier->setText(search->placeholderText());
    connect(magnifier, &QAction::triggered, search, [search] { search->setFocus(); });
    connect(search, &QLineEdit::textChanged, this, &ObjectTreeWidget::setFilter);
    connect(home, &QToolButton::clicked, this, [this, search] {
        search->clear();
        collapseAll();
        scrollToTop();
    });
    tools->addWidget(search, 1);
    layout->addLayout(tools);
    layout->addWidget(this, 1);
    return panel;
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
            connect(project_, &Project::currentModelChanged, this, [this](const QString& id) {
                for (QTreeWidgetItemIterator row(this); *row; ++row) {
                    if (Kind(*row) != ProjectNodeKind::Model) continue;
                    auto font = (*row)->font(0);
                    font.setBold((*row)->data(0, ModelIdRole).toString() == id);
                    (*row)->setFont(0, font);
                }
                const auto* selected = currentItem();
                const auto previous = selected ? selected->data(0, ModelIdRole).toString() : QString{};
                if (previous.isEmpty() || previous == id) return;
                if (const auto page = currentModelObject(); page != ModelObject::None) selectModelObject(page);
                else if (auto* item = itemOf(id)) {
                    const QSignalBlocker blocker(this);
                    setCurrentItem(item);
                }
            });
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
    const auto expanded = filter_.isEmpty() ? expansionState() : searchExpansion_;
    const QString current = currentNodeId();
    QStringList selected;
    // The view's selectedItems() omits rows hidden by the search.
    for (const QModelIndex& index : selectionModel()->selectedRows(0))
        selected.push_back(index.data(KeyRole).toString());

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
        item->setIcon(0, TreeIcon(IconName(node)));
        item->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicatorWhenChildless);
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
        } else if (IsSection(node.kind)) {
            flags |= Qt::ItemIsSelectable | Qt::ItemIsUserCheckable;
            flags |= Qt::ItemIsDropEnabled;
            item->setCheckState(0, Qt::Unchecked);
        } else {
            item->setData(0, ModelIdRole, node.modelId);
            item->setData(0, ModelRole, static_cast<int>(modelObjectOf(node.modelPage)));
            flags |= Qt::ItemIsSelectable;
            if (node.kind == ProjectNodeKind::Model) {
                flags |= Qt::ItemIsDragEnabled;
                auto font = item->font(0);
                font.setBold(node.active);
                item->setFont(0, font);
            }
        }
        item->setFlags(flags);
        if (QTreeWidgetItem* parent = items.value(node.parentId)) parent->addChild(item);
        else addTopLevelItem(item);
        items.insert(node.id, item);
    }
    static const struct { const QString* id; const char* tip; } tips[] = {
        {&ProjectNode::DataSourcesId, QT_TR_NOOP("Project input files and the current model’s terrain interpretation")},
        {&ProjectNode::DomainId, QT_TR_NOOP("Calculation regions, nested grids and the runup mesh")},
        {&ProjectNode::BuildingsId, QT_TR_NOOP("Buildings and the RF design profile")},
        {&ProjectNode::GaugesId, QT_TR_NOOP("Gauge points and their recorded series")},
        {&ProjectNode::ScenarioId, QT_TR_NOOP("The canonical scenario of the calculation")},
    };
    for (const auto& model : project_->models())
        for (const auto& tip : tips)
            if (auto* item = items.value(ProjectNode::ModelObjectId(model.id, *tip.id)))
                item->setToolTip(0, tr(tip.tip));
    if (!preview_.isEmpty()) {
        auto* item = new QTreeWidgetItem;
        item->setText(0, tr("Preview: %1").arg(preview_));
        item->setIcon(0, TreeIcon("field"));
        item->setToolTip(0, tr("A result file shown in this map window only; it is not part of the project."));
        item->setData(0, KeyRole, PreviewKey);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        items.value(ProjectNode::TypeRootId(ProjectObjectType::Results))->addChild(item);
        items.insert(PreviewKey, item);
    }
    if (items.contains(current)) setCurrentItem(items.value(current), 0, QItemSelectionModel::NoUpdate);
    for (const QString& id : selected)
        if (items.contains(id)) items.value(id)->setSelected(true);
    for (auto it = items.cbegin(); it != items.cend(); ++it) {
        auto* item = it.value();
        const auto kind = Kind(item);
        const bool hasChildren = item->childCount() > 0;
        if (hasChildren)
            item->setExpanded(expanded.value(it.key(),
                kind != ProjectNodeKind::ResultPackage && kind != ProjectNodeKind::HybridOverlay));
        if (IsSection(kind)) item->setToolTip(0, hasChildren ? item->text(0)
            : tr("No data. Open it with “+” or the context menu, or drag a file here."));
    }
    if (sortOrder_) sortObjects();
    if (!filter_.isEmpty()) {
        searchExpansion_ = expansionState();
        filterRows();
    }
    refreshChecks();
    syncing_ = false;
}

QHash<QString, bool> ObjectTreeWidget::expansionState()
{
    QHash<QString, bool> result;
    for (QTreeWidgetItemIterator it(this); auto* item = *it; ++it)
        if (item->childCount() > 0) result.insert(item->data(0, KeyRole).toString(), item->isExpanded());
    return result;
}

void ObjectTreeWidget::setFilter(const QString& text)
{
    const QString query = text.trimmed();
    if (query == filter_) return;
    if (filter_.isEmpty()) searchExpansion_ = expansionState();
    filter_ = query;
    const QSignalBlocker blocker(this);
    filterRows();
    if (filter_.isEmpty()) searchExpansion_.clear();
}

void ObjectTreeWidget::filterRows()
{
    const std::function<bool(QTreeWidgetItem*)> apply = [&](QTreeWidgetItem* item) {
        bool matchingChild = false;
        for (int i = 0; i < item->childCount(); ++i)
            matchingChild |= apply(item->child(i));
        const bool visible = matchingChild || item->text(0).contains(filter_, Qt::CaseInsensitive);
        item->setHidden(!visible);
        if (item->childCount() > 0) {
            item->setExpanded(filter_.isEmpty()
                ? searchExpansion_.value(item->data(0, KeyRole).toString())
                : matchingChild);
        }
        return visible;
    };
    for (int i = 0; i < topLevelItemCount(); ++i) apply(topLevelItem(i));
}

void ObjectTreeWidget::sortObjects()
{
    for (QTreeWidgetItemIterator it(this); auto* item = *it; ++it)
        if (IsSection(Kind(item)) || Kind(item) == ProjectNodeKind::Folder)
            item->sortChildren(0, *sortOrder_);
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
    const bool wasSyncing = syncing_;
    syncing_ = true;
    const QSignalBlocker blocker(this);
    QHash<QString, bool> visibility;
    if (view)
        for (const WorkspaceLayerState& state : view->layers) visibility.insert(state.layerId, state.visible);
    std::function<std::optional<Qt::CheckState>(QTreeWidgetItem*)> update =
        [&](QTreeWidgetItem* item) -> std::optional<Qt::CheckState> {
        std::optional<Qt::CheckState> combined;
        const auto add = [&combined](const std::optional<Qt::CheckState> state) {
            if (state) combined = combined && combined != state ? Qt::PartiallyChecked : *state;
        };
        for (int index = 0; index < item->childCount(); ++index) add(update(item->child(index)));
        const QString layerId = item->data(0, LayerRole).toString();
        if (layerId.isEmpty() && !IsSection(Kind(item))) return combined;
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
    if (syncing_ || !project_ || !item || !(item->flags() & Qt::ItemIsUserCheckable)) return;
    const auto previous = static_cast<Qt::CheckState>(item->data(0, CheckRole).toInt());
    if (previous == item->checkState(0)) return;
    const bool mixedGroup = (IsSection(Kind(item)) || Kind(item) == ProjectNodeKind::Folder) &&
        previous == Qt::PartiallyChecked;
    setItemVisibility(item, item->checkState(0) != Qt::Unchecked && !mixedGroup);
}

void ObjectTreeWidget::setItemVisibility(QTreeWidgetItem* item, bool visible)
{
    QStringList layerIds;
    if (IsSection(Kind(item))) {
        QSet<QString> members;
        const std::function<void(QTreeWidgetItem*)> collect = [&](QTreeWidgetItem* row) {
            const QString id = row->data(0, LayerRole).toString();
            if (!id.isEmpty() && !IsGroup(Kind(row))) members.insert(id);
            for (int i = 0; i < row->childCount(); ++i) collect(row->child(i));
        };
        collect(item);
        // Keep the document's order for the existing single-overlay rule.
        for (const auto& layer : project_->layers())
            if (members.contains(layer.id)) layerIds.push_back(layer.id);
    } else {
        layerIds.push_back(item->data(0, LayerRole).toString());
    }
    // The project applies the rules (groups, one computational mesh per map) as one undo step.
    QString error;
    if (!layerIds.isEmpty() && !project_->showObjectsInView(viewId_, layerIds, visible, &error))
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
        const QString id = item->data(0, KeyRole).toString();
        if (id.isEmpty()) continue;
        if (!item->data(0, LayerRole).toString().isEmpty() && Kind(item) != ProjectNodeKind::Parameters &&
            !ids.contains(id)) ids.push_back(id);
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
    if (!project_ || object == ModelObject::None) return;
    const auto* model = itemOf(project_->currentModelId());
    QTreeWidgetItem* item = nullptr;
    if (model) for (int index = 0; index < model->childCount(); ++index) {
        auto* child = model->child(index);
        if (static_cast<ModelObject>(child->data(0, ModelRole).toInt()) == object) {
            item = child;
            break;
        }
    }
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

void ObjectTreeWidget::addObjectActions(QMenu& menu, QTreeWidgetItem* selected)
{
    if (!selected || !project_) return;
    const auto modelId = selected->data(0, ModelIdRole).toString();
    if (!modelId.isEmpty()) {
        while (Kind(selected) != ProjectNodeKind::Model) selected = selected->parent();
        selected = selected->parent();
    } else if (Kind(selected) != ProjectNodeKind::Folder) {
        while (selected->parent()) selected = selected->parent();
    }
    const QString target = selected->data(0, KeyRole).toString();
    const auto type = ProjectNode::ContainerType(project_->document(), target);
    const QPointer<Project> project = project_;
    if (type == ProjectObjectType::Model) {
        menu.setToolTipsVisible(true);
        const auto create = [this, target, modelId, project](bool copy) {
            if (!project || project != project_) return;
            QString error;
            const auto created = copy ? project->copyModel(modelId, &error) : project->addModel(target, &error);
            if (created.isEmpty()) emit statusMessage(error);
            else {
                rebuild();
                if (auto* item = itemOf(created)) setCurrentItem(item);
                if (auto* item = itemOf(created)) scrollToItem(item);
            }
        };
        menu.addAction(tr("New Model"), this, [create] { create(false); });
        if (!modelId.isEmpty()) {
            menu.addAction(tr("Copy Model"), this, [create] { create(true); });
            menu.addAction(tr("Rename..."), this, [this, modelId, project] {
                if (project && project == project_) editModelName(modelId);
            });
            auto* remove = menu.addAction(tr("Delete"), this, [this, modelId, project] {
                if (!project || project != project_) return;
                QString error;
                if (!project->removeModel(modelId, &error)) emit statusMessage(error);
                else if (auto* item = itemOf(project->currentModelId())) setCurrentItem(item);
            });
            remove->setEnabled(project_->models().size() > 1);
            if (!remove->isEnabled()) remove->setToolTip(tr("The project must keep at least one model."));
        } else {
            menu.addAction(tr("New Folder..."), this, [this, target, project] {
                if (project && project == project_) editFolderName(target, true);
            });
        }
        return;
    }
    const auto load = [this, target, type, project] {
        if (project && project == project_ && ProjectNode::ContainerType(project->document(), target) == type)
            emit loadRequested(target, {});
    };
    auto* open = menu.addAction(tr("Open Data…"), this, load);
    open->setEnabled(type == ProjectObjectType::Terrain || type == ProjectObjectType::Parameters ||
                     type == ProjectObjectType::Results || type == ProjectObjectType::Hybrid);
    if (type == ProjectObjectType::Gauges) menu.addAction(tr("Place Gauge"), this, load);
    if (type == ProjectObjectType::Labels) menu.addAction(tr("Add Label"), this, load);
    auto* folder = menu.addAction(tr("New Folder..."), this, [this, target, project] {
        if (project && project == project_) editFolderName(target, true);
    });
    folder->setEnabled(type != ProjectObjectType::None);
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
    const auto kind = Kind(item);
    addObjectActions(menu, item);
    if (kind == ProjectNodeKind::Folder) {
        menu.addAction(tr("Rename Folder..."), this, [this, id] { editFolderName(id, false); });
        menu.addAction(tr("Delete Folder"), this, [this, id] {
            QString error;
            if (project_ && !project_->deleteObjectFolder(id, &error)) emit statusMessage(error);
        });
    }
    if ((item->flags() & Qt::ItemIsUserCheckable) && kind != ProjectNodeKind::ModelFolder &&
        (kind != ProjectNodeKind::TypeRoot || item->childCount() > 0)) {
        // The menu runs its own event loop: the tree may be rebuilt meanwhile,
        // so the action finds the item again by its id and map window.
        const bool shown = item->checkState(0) != Qt::Unchecked;
        const QString viewId = viewId_;
        const QPointer<Project> project = project_;
        menu.addAction(shown ? tr("Hide in This Window") : tr("Show in This Window"), this,
            [this, id, viewId, shown, project] {
                if (viewId != viewId_ || !project || project != project_) return;
                if (auto* row = itemOf(id)) setItemVisibility(row, !shown);
            });
    }
    if (item->data(0, RemovableRole).toBool() && project_->document().layer(id)) {
        menu.addSeparator();
        menu.addAction(kind == ProjectNodeKind::HybridOverlay ? tr("Remove Computational Mesh") : tr("Remove from Project"),
            this, [this, id] { emit removeRequested(id); });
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

void ObjectTreeWidget::editModelName(const QString& id)
{
    const QPointer<Project> project = project_;
    const auto* model = project ? project->document().model(id) : nullptr;
    if (!model) return;
    bool accepted = false;
    const auto name = QInputDialog::getText(this, tr("Rename Model"), tr("Name:"),
        QLineEdit::Normal, ProjectNode::DisplayModelName(*model), &accepted);
    if (!accepted || !project || project != project_) return;
    QString error;
    if (!project->renameModel(id, name, &error)) emit statusMessage(error);
}

void ObjectTreeWidget::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_F2 && currentItem() && Kind(currentItem()) == ProjectNodeKind::Model) {
        editModelName(currentNodeId());
        event->accept();
        return;
    }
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
    if (item && (item->flags() & Qt::ItemIsDropEnabled) &&
        (!event->mimeData()->hasUrls() || !project_ ||
         ProjectNode::ContainerType(project_->document(), item->data(0, KeyRole).toString()) != ProjectObjectType::Model))
        event->acceptProposedAction();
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
