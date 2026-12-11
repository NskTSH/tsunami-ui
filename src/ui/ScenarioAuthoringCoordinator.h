#pragma once

#include "model/ProjectScenarioAdmission.h"
#include "model/ApplicationRetirementCoordinator.h"
#include "model/QtThreadRetirementGroup.h"
#include <QObject>
#include <QPointer>
#include <QSharedPointer>
#include <functional>
#include <atomic>
#include <memory>

class Project;
class ScenarioEditor;
class QWidget;

struct ScenarioModelEdit
{
    enum class Terrain { Independent, Source, SourceOrPrepared };
    ModelDraft base, proposed;
    quint64 generation = 0;
    Terrain terrain = Terrain::Independent;
};

// A worker may replace registered sources or engineering references in this
// immutable merged capture. The raw model is shape/4MiB bounded before calling
// it; final typed/cross validation follows the transform, before B admission.
struct ScenarioAuthoringWorkerValues
{
    std::optional<WorkspaceScenarioDraft> scenario;
    QJsonObject model;
    QVector<WorkspaceLayerData> sourceUpdates;
    ProjectMountLeaseSet temporaryLifetime; // Worker-owned import/support backing.
};

class ScenarioAuthoringCoordinator final : public QObject
{
    Q_OBJECT
public:
    enum class StartResult { Rejected, Completed, Pending };
    using WorkerTransform = std::function<bool(
        const WorkspaceDocument& accepted, ScenarioAuthoringWorkerValues& values,
        QString* error, const LoadControl& control)>;
    using CaptureModel = std::function<bool(ScenarioModelEdit&, QString*)>;
    using ModelGeneration = std::function<quint64()>;
    using AcceptModel = std::function<void(const ModelDraft&)>;
    // Owner-only, tied to this invocation. Invoked exactly once ONLY when
    // settle returned Pending, after native exit + deletion. Completed and
    // Rejected return synchronously and never enqueue/deliver this callback.
    using AsyncCompletion = std::function<void(bool, const QString&)>;

    // Caller keeps Project alive while this coordinator is in use. A worker
    // owns only its immutable capture, never the Project or a UI QObject.
    explicit ScenarioAuthoringCoordinator(Project* project);
    ~ScenarioAuthoringCoordinator() override;
    static ScenarioAuthoringCoordinator* forProject(Project* project);
    // Temporary view projection of the sole Workspace layer catalog.
    static QJsonObject envelope(const WorkspaceDocument& document);
    void attach(ScenarioEditor*);
    void detach(ScenarioEditor*);
    bool registerModelView(QObject* lifetime, CaptureModel, ModelGeneration,
                           AcceptModel, QString* error = nullptr);
    void unregisterModelView(QObject* lifetime);
    bool attachRetirement(ApplicationRetirementCoordinator* owner,
                          const RetirementProjectToken&, QString* error = nullptr);

    bool validatePending(QString* error = nullptr) const;
    StartResult settle(QString* error = nullptr, WorkerTransform transform = {},
                       AsyncCompletion completed = {});
    bool settleAndWait(QWidget* parent, QString* error = nullptr,
                       WorkerTransform transform = {});
    bool importCanonical(const QString& path, QWidget* parent,
                         QString* error = nullptr);
    void cancel();
    bool isBusy() const;
    bool hasScenarioIntent() const; // Accepted draft or first pending scenario in any view; no I/O.
    quint64 viewEpoch() const { return viewEpoch_; }
    void noteViewEdit();
    Project* project() const;

signals:
    void settled(bool success, const QString& error);
    void busyChanged(bool busy);
    void exportRequested();

private:
    struct ModelParticipant;
    struct Pending;
    struct WorkerResult;
    struct WorkerThread;
    bool collect(Pending& output, QString* error, bool allowTransientModel = false) const;
    void refreshViews();
    bool sameViews(const Pending&) const;
    void acceptViews(const Pending* captured = nullptr);
    QPointer<Project> project_;
    QPointer<ApplicationRetirementCoordinator> retirement_;
    RetirementProjectToken projectToken_;
    QSharedPointer<QtThreadRetirementGroup> workerOwner_;
    QVector<QPointer<ScenarioEditor>> views_;
    QVector<std::shared_ptr<ModelParticipant>> models_;
    std::shared_ptr<std::atomic_bool> cancellation_;
    quint64 operation_ = 0;
    quint64 viewEpoch_ = 1;
    bool publishing_ = false;
    bool finishing_ = false;
};
