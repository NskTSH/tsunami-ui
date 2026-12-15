#pragma once

#include <QHash>
#include <QPointer>
#include <QString>
#include <QTreeWidget>

#include <optional>

class Project;
class QMenu;
struct ProjectNode;
struct WorkspaceLayerData;

// The objects of the project (top left): terrain with its shoreline, the
// calculation parameters with their sources, mask and grid, result packages
// with their fields, computational meshes, and the model objects edited in the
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
    QWidget* createPanel(QWidget* parent);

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

    // Drawables travel to maps; movable objects also travel within the tree.
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override;

signals:
    void layerSelected(const QString& layerId);
    void modelObjectSelected(ObjectTreeWidget::ModelObject object);
    // A result package, computational mesh or other removable object.
    void removeRequested(const QString& layerId);
    void closePreviewRequested();
    void loadRequested(const QString& targetId, const QStringList& paths);
    void statusMessage(const QString& message);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void rebuild();
    QHash<QString, bool> expansionState();
    void setFilter(const QString& text);
    void filterRows();
    void sortObjects();
    void refreshChecks();
    void onItemChanged(QTreeWidgetItem* item, int column);
    void addObjectActions(QMenu& menu, QTreeWidgetItem* selected);
    void showContextMenu(const QPoint& position);
    void setItemVisibility(QTreeWidgetItem* item, bool visible);
    void editModelName(const QString& id);
    void editFolderName(const QString& id, bool create);
    QTreeWidgetItem* itemOf(const QString& nodeId) const;

    QPointer<Project> project_;
    QString viewId_;
    QString preview_;
    QString filter_;
    QHash<QString, bool> searchExpansion_;
    std::optional<Qt::SortOrder> sortOrder_;
    bool syncing_ = false;
    bool rebuildQueued_ = false;
};
