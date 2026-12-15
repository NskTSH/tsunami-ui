#include "ProjectNode.h"

#include "Project.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>

#include <algorithm>
#include <functional>

namespace {

// The texts keep the context of the object tree, where they were translated first.
QString Tr(const char* text)
{
    return QCoreApplication::translate("ObjectTreeWidget", text);
}

QString DefaultFileName(const WorkspaceLayerData& layer, const char* defaultName)
{
    if (layer.name != QLatin1String(defaultName)) return layer.name;
    return layer.sourcePath.isEmpty() ? Tr(defaultName) : QFileInfo(layer.sourcePath).fileName();
}

QString ResultFieldName(const QString& name)
{
    // Generated captions can include a unit and a frame time. Keep that metadata verbatim.
    static constexpr const char* fields[] = {
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Water surface elevation"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Maximum water surface elevation (full run)"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Maximum water surface elevation (current segment)"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "X velocity"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Y velocity"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Result bathymetry depth"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Water depth"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Wet/dry mask"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Initial land mask"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Observed inundation extent"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Maximum inundation depth"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Time of maximum inundation depth"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Maximum inundation speed"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "First observed inundation arrival time"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Observed inundation duration"),
        QT_TRANSLATE_NOOP("ObjectTreeWidget", "Scientifically unreliable region mask"),
    };
    for (const char* field : fields) {
        const QLatin1StringView prefix(field);
        if (!name.startsWith(prefix)) continue;
        const QStringView suffix = QStringView(name).sliced(prefix.size());
        if (suffix.isEmpty() || suffix.startsWith(QLatin1String(" [")) || suffix.startsWith(QLatin1String(" (t = ")))
            return Tr(field).append(suffix);
    }
    return name;
}

bool HasChild(const WorkspaceDocument& document, const QString& id, WorkspaceLayerKind kind)
{
    return std::any_of(document.layers().cbegin(), document.layers().cend(),
        [&id, kind](const WorkspaceLayerData& child) { return child.parentId == id && child.kind == kind; });
}

ProjectNodeKind KindOf(const WorkspaceLayerData& layer, const WorkspaceDocument& document)
{
    switch (layer.kind) {
    case WorkspaceLayerKind::Bathymetry: return ProjectNodeKind::Terrain;
    case WorkspaceLayerKind::InputRaster: return ProjectNodeKind::InputRaster;
    case WorkspaceLayerKind::Parameters: return ProjectNodeKind::Parameters;
    case WorkspaceLayerKind::VectorGauges: return ProjectNodeKind::Gauges;
    case WorkspaceLayerKind::Annotation: return ProjectNodeKind::Labels;
    case WorkspaceLayerKind::VectorStructures: return ProjectNodeKind::Structures;
    case WorkspaceLayerKind::ResultField: return ProjectNodeKind::ResultField;
    case WorkspaceLayerKind::TimeFrame: return ProjectNodeKind::TimeFrame;
    case WorkspaceLayerKind::MapOverlay:
        return MapOverlayRole::IsHybrid(layer.datasetId) ? ProjectNodeKind::HybridPart : ProjectNodeKind::DerivedOverlay;
    case WorkspaceLayerKind::Group:
        if (ProjectNode::FolderType(layer) != ProjectObjectType::None) return ProjectNodeKind::Folder;
        if (HasChild(document, layer.id, WorkspaceLayerKind::MapOverlay)) return ProjectNodeKind::HybridOverlay;
        if (HasChild(document, layer.id, WorkspaceLayerKind::ResultField) ||
            HasChild(document, layer.id, WorkspaceLayerKind::TimeFrame)) return ProjectNodeKind::ResultPackage;
        return ProjectNodeKind::Group;
    }
    return ProjectNodeKind::Group;
}

constexpr QLatin1StringView TypeRootPrefix("@objects/");
constexpr struct { ProjectObjectType type; const char* key; const char* name; } Types[] = {
    {ProjectObjectType::Terrain, "terrain", QT_TRANSLATE_NOOP("ObjectTreeWidget", "Terrain (bathymetry)")},
    {ProjectObjectType::Parameters, "parameters", QT_TRANSLATE_NOOP("ObjectTreeWidget", "Calculation parameters")},
    {ProjectObjectType::Results, "results", QT_TRANSLATE_NOOP("ObjectTreeWidget", "Calculation results")},
    {ProjectObjectType::Hybrid, "hybrid", QT_TRANSLATE_NOOP("ObjectTreeWidget", "Computational meshes")},
    {ProjectObjectType::Gauges, "gauges", QT_TRANSLATE_NOOP("ObjectTreeWidget", "Gauges")},
    {ProjectObjectType::Labels, "labels", QT_TRANSLATE_NOOP("ObjectTreeWidget", "Labels")},
    {ProjectObjectType::Buildings, "buildings", QT_TRANSLATE_NOOP("ObjectTreeWidget", "Buildings")},
    {ProjectObjectType::Model, "model", QT_TRANSLATE_NOOP("ObjectTreeWidget", "Models")},
};

ProjectObjectType TypeForKey(const QStringView key)
{
    for (const auto& entry : Types)
        if (key == QLatin1String(entry.key)) return entry.type;
    return ProjectObjectType::None;
}

QString ProjectKey(const Project& project)
{
    // One running program and one project object: ids of another never match.
    return QStringLiteral("%1:%2").arg(QCoreApplication::applicationPid())
        .arg(reinterpret_cast<quintptr>(&project), 0, 16);
}

} // namespace

QString ProjectNode::TypeRootId(const ProjectObjectType type)
{
    if (type == ProjectObjectType::Model) return ModelFolderId;
    for (const auto& entry : Types)
        if (entry.type == type) return QString(TypeRootPrefix).append(QLatin1String(entry.key));
    return {};
}

QString ProjectNode::FolderDatasetId(const ProjectObjectType type)
{
    for (const auto& entry : Types)
        if (entry.type == type) return QString(WorkspaceLayerData::ObjectFolderMarker).append(QLatin1String(entry.key));
    return {};
}

ProjectObjectType ProjectNode::FolderType(const WorkspaceLayerData& layer)
{
    // Schema 7 already stores a dataset identity for each layer. For an
    // organisational group it identifies its type, including when empty.
    return layer.isObjectFolder()
        ? TypeForKey(QStringView(layer.datasetId).sliced(WorkspaceLayerData::ObjectFolderMarker.size()))
        : ProjectObjectType::None;
}

ProjectObjectType ProjectNode::ContainerType(const WorkspaceDocument& document, const QString& id)
{
    if (id == ModelFolderId) return ProjectObjectType::Model;
    if (id.startsWith(TypeRootPrefix)) return TypeForKey(QStringView(id).sliced(TypeRootPrefix.size()));
    const auto* layer = document.layer(id);
    return layer ? FolderType(*layer) : ProjectObjectType::None;
}

ProjectObjectType ProjectNode::ObjectType(const WorkspaceLayerData& layer, const WorkspaceDocument& document)
{
    switch (KindOf(layer, document)) {
    case ProjectNodeKind::Terrain:
    case ProjectNodeKind::InputRaster: return ProjectObjectType::Terrain;
    case ProjectNodeKind::Parameters: return ProjectObjectType::Parameters;
    case ProjectNodeKind::Gauges: return ProjectObjectType::Gauges;
    case ProjectNodeKind::Labels: return ProjectObjectType::Labels;
    case ProjectNodeKind::Structures: return ProjectObjectType::Buildings;
    case ProjectNodeKind::ResultPackage:
    case ProjectNodeKind::ResultField:
    case ProjectNodeKind::TimeFrame:
    case ProjectNodeKind::Group: return ProjectObjectType::Results;
    case ProjectNodeKind::HybridOverlay:
    case ProjectNodeKind::HybridPart: return ProjectObjectType::Hybrid;
    case ProjectNodeKind::DerivedOverlay:
        return layer.datasetId == MapOverlayRole::Shoreline ? ProjectObjectType::Terrain : ProjectObjectType::Parameters;
    case ProjectNodeKind::Folder: return FolderType(layer);
    default: return ProjectObjectType::None;
    }
}

bool ProjectNode::CanMove(const WorkspaceLayerData& layer, const WorkspaceDocument& document)
{
    const auto kind = KindOf(layer, document);
    if (kind == ProjectNodeKind::Folder || kind == ProjectNodeKind::DerivedOverlay || kind == ProjectNodeKind::HybridPart)
        return false;
    return layer.parentId.isEmpty() || ContainerType(document, layer.parentId) != ProjectObjectType::None;
}

QString ProjectNode::DisplayName(const WorkspaceLayerData& layer)
{
    // The document reserves these identities for the primary inputs.
    if (layer.kind == WorkspaceLayerKind::Bathymetry && layer.id == QLatin1String("bathymetry"))
        return DefaultFileName(layer, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Bathymetry"));
    if (layer.kind == WorkspaceLayerKind::Parameters && layer.id == QLatin1String("parameters"))
        return DefaultFileName(layer, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Parameters"));
    if (layer.kind == WorkspaceLayerKind::MapOverlay) {
        static const struct { const QString& id; const QString& role; const char* name; } overlays[] = {
            {WorkspaceDocument::ShorelineLayerId, MapOverlayRole::Shoreline, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Shoreline")},
            {WorkspaceDocument::SourcesLayerId, MapOverlayRole::Sources, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Sources")},
            {WorkspaceDocument::ComputationMaskLayerId, MapOverlayRole::ComputationMask, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Computation mask")},
            {WorkspaceDocument::ComputationalGridLayerId, MapOverlayRole::ComputationalGrid, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Computational grid")},
        };
        for (const auto& overlay : overlays)
            if (layer.id == overlay.id && layer.datasetId == overlay.role && layer.name == QLatin1String(overlay.name))
                return Tr(overlay.name);
        // The import generates these read-only children. The parent holds the user's title.
        if (layer.parentId.startsWith(QLatin1String("mcdg-group-")) && layer.id.startsWith(QLatin1String("mcdg-"))) {
            if (layer.datasetId == MapOverlayRole::HybridLines) return Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Subdomain boundaries"));
            if (layer.datasetId == MapOverlayRole::HybridField) return Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Field on the unstructured mesh"));
            if (layer.datasetId == MapOverlayRole::HybridMesh) return Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Unstructured mesh"));
            if (layer.datasetId == MapOverlayRole::HybridGrid) return Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Structured grid"));
        }
    }
    if (layer.kind == WorkspaceLayerKind::VectorGauges && layer.id == QLatin1String("gauges") && layer.name == QLatin1String("Gauges"))
        return Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Gauges"));
    if (layer.kind == WorkspaceLayerKind::Annotation && layer.id == QLatin1String("annotations") && layer.name == QLatin1String("Annotations"))
        return Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Labels"));
    if (layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) {
        if (layer.id == QLatin1String("result-current") && layer.name == QLatin1String("Current result"))
            return Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Current result"));
        if ((layer.id == QLatin1String("result-current") || layer.id == QLatin1String("result-unnamed")) && layer.name == QLatin1String("Result"))
            return Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Result"));
        if (layer.parentId.startsWith(QLatin1String("result-group-")) && layer.id.startsWith(QLatin1String("result-")))
            return ResultFieldName(layer.name);
    }
    return layer.name;
}

QString ProjectNode::DisplayName(const WorkspaceViewState& view, bool generated)
{
    if (!generated || !view.name.startsWith(QLatin1String("View "))) return view.name;
    return QCoreApplication::translate("MainWindow", "Map %1").arg(view.name.mid(5));
}

QString ProjectNode::DisplayProjectName(const QString& name, bool generated)
{
    if (generated && name == QLatin1String("Untitled"))
        return Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Untitled"));
    return name;
}

QString ProjectNode::DisplayModelName(const WorkspaceModel& model)
{
    return model.defaultNumber > 0
        ? Tr(QT_TRANSLATE_NOOP("ObjectTreeWidget", "Model %1")).arg(model.defaultNumber)
        : model.name;
}

QString ProjectNode::ModelObjectId(const QString& modelId, const QString& page)
{
    return modelId + QLatin1Char(':') + page;
}

QVector<ProjectNode> ProjectNode::Collect(const Project& project, const QString& viewId)
{
    const WorkspaceDocument& document = project.document();
    const WorkspaceViewState* view = project.view(viewId);
    QHash<QString, bool> visible;
    if (view)
        for (const WorkspaceLayerState& state : view->layers) visible.insert(state.layerId, state.visible);

    QVector<ProjectNode> nodes;
    QHash<QString, ProjectObjectType> types;
    for (const auto& entry : Types) {
        ProjectNode root;
        root.id = TypeRootId(entry.type);
        root.name = Tr(entry.name);
        root.kind = entry.type == ProjectObjectType::Model ? ProjectNodeKind::ModelFolder : ProjectNodeKind::TypeRoot;
        root.type = entry.type;
        nodes.push_back(root);
    }
    QString terrain, parameters;
    for (const WorkspaceLayerData& layer : document.layers()) {
        ProjectNode node;
        node.id = layer.id;
        node.parentId = layer.parentId;
        node.name = DisplayName(layer);
        node.sourcePath = layer.sourcePath;
        node.kind = KindOf(layer, document);
        node.type = ObjectType(layer, document);
        node.visible = visible.value(layer.id);
        node.drawable = node.kind != ProjectNodeKind::Parameters && node.kind != ProjectNodeKind::Folder;
        node.readOnly = node.isResult() || node.kind == ProjectNodeKind::DerivedOverlay ||
            node.kind == ProjectNodeKind::HybridPart || node.kind == ProjectNodeKind::HybridOverlay ||
            node.kind == ProjectNodeKind::ResultPackage;
        // Result packages, computational meshes and fields outside a package can be removed;
        // terrain, parameters and their overlays are replaced through the File menu.
        node.removable = CanMove(layer, document) &&
            (layer.kind == WorkspaceLayerKind::Group || node.isResult());
        node.active = view && view->resultSelection.layerId == layer.id;
        if (node.kind == ProjectNodeKind::Terrain) node.unit = QStringLiteral("m");
        if (node.kind == ProjectNodeKind::Terrain && terrain.isEmpty()) terrain = layer.id;
        if (node.kind == ProjectNodeKind::Parameters && parameters.isEmpty()) parameters = layer.id;
        types.insert(node.id, node.type);
        nodes.push_back(node);
    }
    // Derived overlays are shown under the object they come from.
    for (ProjectNode& node : nodes) {
        if (node.kind != ProjectNodeKind::DerivedOverlay || !node.parentId.isEmpty()) continue;
        const WorkspaceLayerData* layer = document.layer(node.id);
        node.parentId = layer && layer->datasetId == MapOverlayRole::Shoreline ? terrain : parameters;
    }
    for (ProjectNode& node : nodes) {
        if (!node.isLayer()) continue;
        if (node.parentId.isEmpty() || types.value(node.parentId) != node.type)
            node.parentId = TypeRootId(node.type);
    }

    // The property pages are bound to the current model, with shared source shortcuts.
    const struct { const QString* id; const char* name; } objects[] = {
        {&DataSourcesId, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Data sources")},
        {&DomainId, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Domain and runup")},
        {&BuildingsId, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Buildings")},
        {&GaugesId, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Gauges")},
        {&ScenarioId, QT_TRANSLATE_NOOP("ObjectTreeWidget", "Scenario")},
    };
    for (const auto& model : document.models()) {
        ProjectNode node;
        node.id = node.modelId = model.id;
        node.parentId = model.parentId.isEmpty() ? ModelFolderId : model.parentId;
        node.name = DisplayModelName(model);
        node.kind = ProjectNodeKind::Model;
        node.type = ProjectObjectType::Model;
        node.active = model.id == document.currentModelId();
        node.removable = document.models().size() > 1;
        nodes.push_back(node);
        for (const auto& object : objects) {
            ProjectNode child;
            child.id = ModelObjectId(model.id, *object.id);
            child.parentId = child.modelId = model.id;
            child.modelPage = *object.id;
            child.name = Tr(object.name);
            child.kind = ProjectNodeKind::ModelObject;
            child.type = ProjectObjectType::Model;
            nodes.push_back(child);
        }
    }

    // The fixed roots are already in order. Within each root retain document order.
    QHash<QString, QVector<const ProjectNode*>> children;
    QVector<const ProjectNode*> top;
    for (const ProjectNode& node : nodes) {
        if (node.parentId.isEmpty()) top.push_back(&node);
        else children[node.parentId].push_back(&node);
    }
    QVector<ProjectNode> ordered;
    ordered.reserve(nodes.size());
    std::function<void(const ProjectNode*, const QString&)> visit = [&](const ProjectNode* node, const QString& path) {
        ProjectNode value = *node;
        value.fullName = path.isEmpty() ? value.name : path + QStringLiteral(" / ") + value.name;
        const QString full = value.fullName;
        ordered.push_back(std::move(value));
        for (const ProjectNode* child : children.value(node->id)) visit(child, full);
    };
    for (const ProjectNode* node : top) visit(node, {});
    return ordered;
}

static QByteArray EncodeNodes(const Project& project, const QStringList& nodeIds)
{
    QJsonObject root;
    root.insert(QStringLiteral("project"), ProjectKey(project));
    root.insert(QStringLiteral("nodes"), QJsonArray::fromStringList(nodeIds));
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QMimeData* ProjectNodeMime::Encode(const Project& project, const QStringList& nodeIds)
{
    auto* data = new QMimeData;
    data->setData(Type, EncodeNodes(project, nodeIds));
    return data;
}

void ProjectNodeMime::AddTreeNodes(QMimeData& data, const Project& project, const QStringList& nodeIds)
{
    data.setData(TreeType, EncodeNodes(project, nodeIds));
}

bool ProjectNodeMime::Has(const QMimeData* data)
{
    return data && data->hasFormat(Type);
}

static QStringList DecodeNodes(const QByteArray& data, const Project& project)
{
    const QJsonObject root = QJsonDocument::fromJson(data).object();
    if (root.value(QStringLiteral("project")).toString() != ProjectKey(project)) return {};
    QStringList ids;
    for (const QJsonValue& value : root.value(QStringLiteral("nodes")).toArray())
        if (value.isString() && !value.toString().isEmpty()) ids.push_back(value.toString());
    return ids;
}

QStringList ProjectNodeMime::Decode(const QMimeData* data, const Project& project)
{
    return Has(data) ? DecodeNodes(data->data(Type), project) : QStringList{};
}

QStringList ProjectNodeMime::DecodeTreeNodes(const QMimeData* data, const Project& project)
{
    return data && data->hasFormat(TreeType) ? DecodeNodes(data->data(TreeType), project) : Decode(data, project);
}
