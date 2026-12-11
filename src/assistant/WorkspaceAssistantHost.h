#pragma once

#include "assistant/AssistantToolRegistry.h"

#include <QHash>
#include <QObject>
#include <QPointer>

#include <functional>

class GridViewerWidget;
class Project;

// The assistant's access to one window: a white list of operations on the
// window's project and view, reached through the same entry points as the
// menus, the layer tree and the property grid. Reads run at once; changes are
// previewed for the user's approval and recorded in the project's Undo history.
class WorkspaceAssistantHost final : public QObject
{
    Q_OBJECT

public:
    struct Commands
    {
        // File > Open Result Package for an approved folder, shown in the map
        // window the change was approved for.
        std::function<void(const QString& path, const QString& viewId)> openResultPackage;
    };

    WorkspaceAssistantHost(Project* project, QString viewId, GridViewerWidget* viewer, Commands commands,
                           QObject* parent = nullptr);

    const assistant::AssistantToolRegistry& tools() const { return tools_; }
    // The map window the assistant reads and changes: the active one. A change
    // stays with the map it was previewed for, even if another one is active
    // when the user approves it.
    void setTarget(const QString& viewId, GridViewerWidget* viewer);
    QString targetViewId() const { return viewId_; }
    // A folder the user picked for the assistant; tools refer to it by the
    // returned reference, never by a path written by the model.
    QString addFolderReference(const QString& path);
    QString folderReference(const QString& ref) const { return folders_.value(ref); }
    // What the model is told about this window at the start of a turn.
    QString systemPrompt() const;
    // Identifies the project for the conversation list (file path, or a session id while unsaved).
    QString projectKey() const;

private:
    void registerTools();
    QJsonObject layerJson(const QString& layerId) const;

    QPointer<Project> project_;
    QString viewId_;
    QPointer<GridViewerWidget> viewer_;
    Commands commands_;
    assistant::AssistantToolRegistry tools_;
    QHash<QString, QString> folders_;
    QString unsavedKey_;
    // Change previews by tool and arguments: the map they were made for.
    struct Pinned { QString viewId; QPointer<GridViewerWidget> viewer; };
    QHash<QString, Pinned> pinned_;
};
