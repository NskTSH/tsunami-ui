#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

class Project;
class QMimeData;
class WorkspaceDocument;
struct WorkspaceLayerData;
struct WorkspaceViewState;
struct WorkspaceModel;

// What an object of the project is to the windows (after INodeObject of the
// PetroGM core): identity and parent, name, unit, kind, and its state in one
// map window. The object tree, the layer list and the drop targets (map
// windows, the layer list, the comparison sources) work with these nodes.
enum class ProjectNodeKind
{
    Terrain,         // bathymetry / topography
    InputRaster,
    Parameters,      // the calculation parameter file
    Gauges,
    Labels,
    Structures,
    ResultPackage,   // a group of result fields
    ResultField,
    TimeFrame,
    DerivedOverlay,  // shoreline, sources, mask, grid: derived from terrain and parameters
    HybridOverlay,   // a computational mesh and its parts
    HybridPart,
    Group,
    Folder,
    TypeRoot,
    ModelFolder,
    Model,
    ModelObject,     // edited in the Properties panel, not drawn as a layer
};

enum class ProjectObjectType { None, Terrain, Parameters, Results, Hybrid, Gauges, Labels, Buildings, Model };

struct ProjectNode
{
    QString id;          // a layer id, or "model:<object>"
    QString parentId;    // the node it is shown under; empty at the top
    QString name;
    QString fullName;    // the names from the top, joined by " / "
    QString unit;
    QString sourcePath;
    ProjectNodeKind kind = ProjectNodeKind::Group;
    ProjectObjectType type = ProjectObjectType::None;
    bool visible = false;    // in the map window the nodes were collected for
    bool drawable = false;   // can be shown in a map window (itself or its parts)
    bool readOnly = false;   // loaded or derived: not edited in place
    bool removable = false;  // can be removed from the project
    bool active = false;     // the selected result of that map window

    bool isLayer() const { return kind != ProjectNodeKind::TypeRoot && kind != ProjectNodeKind::ModelFolder &&
        kind != ProjectNodeKind::Model && kind != ProjectNodeKind::ModelObject; }
    bool isResult() const { return kind == ProjectNodeKind::ResultField || kind == ProjectNodeKind::TimeFrame; }

    // The nodes of the project, parents before their children, in tree order.
    static QVector<ProjectNode> Collect(const Project& project, const QString& viewId);
    static QString TypeRootId(ProjectObjectType type);
    static QString FolderDatasetId(ProjectObjectType type);
    static ProjectObjectType FolderType(const WorkspaceLayerData& layer);
    static ProjectObjectType ContainerType(const WorkspaceDocument& document, const QString& id);
    static ProjectObjectType ObjectType(const WorkspaceLayerData& layer, const WorkspaceDocument& document);
    static bool CanMove(const WorkspaceLayerData& layer, const WorkspaceDocument& document);
    // The name of a layer everywhere in the window (generated names translated).
    static QString DisplayName(const WorkspaceLayerData& layer);
    // The caller knows whether this title was generated when the view was created.
    static QString DisplayName(const WorkspaceViewState& view, bool generated);
    static QString DisplayProjectName(const QString& name, bool generated);

    // Model objects (Properties pages).
    static inline const QString ModelFolderId = QStringLiteral("model");
    static inline const QString DataSourcesId = QStringLiteral("model:data_sources");
    static inline const QString DomainId = QStringLiteral("model:domain");
    static inline const QString BuildingsId = QStringLiteral("model:buildings");
    static inline const QString GaugesId = QStringLiteral("model:gauges");
    static inline const QString ScenarioId = QStringLiteral("model:scenario");
    QString modelId;
    QString modelPage;
    static QString ModelObjectId(const QString& modelId, const QString& page);
    static QString DisplayModelName(const WorkspaceModel& model);
};

// Objects dragged between the windows of this application: the ids of the
// nodes and the project they belong to, so a drop never takes ids of another
// project or program.
namespace ProjectNodeMime
{
inline const QString Type = QStringLiteral("application/x-tsunamiui-project-nodes");
inline const QString TreeType = QStringLiteral("application/x-tsunamiui-tree-nodes");
QMimeData* Encode(const Project& project, const QStringList& nodeIds);
void AddTreeNodes(QMimeData& data, const Project& project, const QStringList& nodeIds);
bool Has(const QMimeData* data);
// The node ids, or nothing when the data comes from another project or program.
QStringList Decode(const QMimeData* data, const Project& project);
QStringList DecodeTreeNodes(const QMimeData* data, const Project& project);
} // namespace ProjectNodeMime
