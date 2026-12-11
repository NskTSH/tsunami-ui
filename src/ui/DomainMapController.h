#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include "model/ModelDraft.h"
#include <functional>
#include <optional>
#include <QRect>

class Project;
class DomainBuilderWidget;
class GridViewerWidget;
class DataSourceInspector;
class DomainMapTools;

// Source-only authoring transactions. A region edit invalidates prepared data;
// it never executes geometry preparation or numerical evolution.
class DomainMapController final : public QObject
{
    Q_OBJECT
public:
    DomainMapController(Project*, DomainBuilderWidget*, GridViewerWidget*, DataSourceInspector*, QObject* parent = nullptr);
    ~DomainMapController() override;
    bool hasPendingEdits() const;
    bool commitPendingEdits(QString* error = nullptr);
    void setSharedAuthoringCommit(std::function<bool(QString*)> callback) { sharedCommit_=std::move(callback); }
    bool capturePendingModel(ModelDraft& base,ModelDraft& proposed,QString* error) const;
    quint64 authoringEditGeneration() const { return authoringGeneration_; }
    void acceptSharedModel(const ModelDraft&);
    void discardPendingEdits();
    void cancelBackgroundWork();
    void refreshContext();
    bool editingAvailable() const { return ready_; }
    QString statusText() const { return status_; }
signals:
    void prepareModelMutation(bool* allowed, QString* error);
    void pendingEditsChanged(bool);
    void statusChanged(const QString&);
    void showHierarchyRequested();
private:
    bool context(QByteArray&, QString*) const;
    bool candidate(const QString&, const QRect&, QJsonObject&, QString*) const;
    void publish(const QString&, const QRect&, const QRect&);
    void reject(const QString&);
    void selectMapRegion(const QString& id);
    void mapRegionSelected(const QString& id);
    std::function<bool(QString*)> sharedCommit_;
    quint64 authoringGeneration_=1;
    QPointer<Project> project_;
    QPointer<DomainBuilderWidget> builder_;
    QPointer<GridViewerWidget> viewer_;
    QPointer<DataSourceInspector> inspector_;
    QPointer<DomainMapTools> tools_;
    QJsonObject originalDraft_;
    QByteArray originalContext_;
    QString status_, mutationError_;
    QString mapSelection_;
    bool synchronizingSelection_ = false;
    bool ready_ = false, publishing_ = false, destroying_ = false;
};
