#pragma once

#include <QPointer>
#include <QString>
#include <QTreeWidget>

class Project;
struct ProjectNode;
struct WorkspaceLayerData;

// The objects of the project (top left): terrain with its shoreline, the
// calculation parameters with their sources, mask and grid, result packages
// with their fields, MC/DG overlays, and the model objects edited in the
// Properties panel. The tree is built from the project's nodes (ProjectNode)
// by their parents. A check box shows or hides the object in the active map
// window; selecting an object shows its properties; drawable objects are
// dragged to a map window, a map tab or the layer list.
class ObjectTreeWidget final : public QTreeWidget
{
    Q_OBJECT

public:
    // Objects of the model that are not map layers.
    enum class ModelObject { None, DataSources, Domain, Buildings, Gauges, Scenario };
    Q_ENUM(ModelObject)

    explicit ObjectTreeWidget(QWidget* parent = nullptr);

    // The map window whose visibility the check boxes show and change.
    void bind(Project* project, const QString& viewId);
    QString viewId() const { return viewId_; }

    QString currentLayerId() const;
    QString currentNodeId() const;
    ModelObject currentModelObject() const;
    void selectLayer(const QString& layerId);
    void selectModelObject(ModelObject object);

    // An unsaved preview shown in the active map window (File > Open Result File).
    void setPreview(const QString& title);

    // Text used for a layer everywhere in the window (tree and layer list).
    static QString displayName(const WorkspaceLayerData& layer);
    static ModelObject modelObjectOf(const QString& nodeId);

    // Drag: the drawable objects among the items, for this project only.
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override;

signals:
    void layerSelected(const QString& layerId);
    void modelObjectSelected(ObjectTreeWidget::ModelObject object);
    // A result package, MC/DG overlay or other removable object.
    void removeRequested(const QString& layerId);
    void closePreviewRequested();

private:
    void rebuild();
    void refreshChecks();
    void onItemChanged(QTreeWidgetItem* item, int column);
    void showContextMenu(const QPoint& position);
    void setVisibility(const QStringList& layerIds, bool visible);
    QTreeWidgetItem* itemOf(const QString& nodeId) const;

    QPointer<Project> project_;
    QString viewId_;
    QString preview_;
    bool syncing_ = false;
    bool rebuildQueued_ = false;
};
