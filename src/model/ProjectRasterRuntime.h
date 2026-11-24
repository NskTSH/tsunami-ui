#pragma once

#include "ApplicationRetirementCoordinator.h"
#include "RasterSourceSession.h"

#include <memory>

// One instance is registered per shared Project, before its native worker
// starts. The application registry holds both Project and runtime, so loss of
// the last window/reference cannot detach a live HDF reader from app lifetime.
class ProjectRasterRuntime final : public QObject
{
    Q_OBJECT
public:
    enum class Phase { Dormant, Active, Retiring, Stopped };
    Q_ENUM(Phase)
    struct Attachment {
        RetirementProjectToken project;
        RetirementViewToken view;
        QSharedPointer<ProjectRasterRuntime> runtime;
    };
    static bool attach(ApplicationRetirementCoordinator& coordinator,
        const QSharedPointer<QObject>& projectOwner, Attachment& output, QString* error = nullptr);
    // D already owns its registered view token. Reuse that Project's runtime
    // without attaching a second view or changing committed-close counts.
    static bool ensureRuntime(ApplicationRetirementCoordinator& coordinator,
        const RetirementProjectToken& project, QSharedPointer<ProjectRasterRuntime>& output,
        QString* error = nullptr);
    ~ProjectRasterRuntime() override;

    quint64 enqueueOpen(const RasterSessionOpenRequest& request, QString* error = nullptr);
    quint64 enqueueExact(const RasterSourceSession& session, const RasterWindowSelection& selection,
        QString* error = nullptr);
    quint64 enqueueDisplay(const RasterSourceSession& session, const RasterDisplayRequest& request,
        QString* error = nullptr);
    bool cancel(quint64 requestId);
    quint64 invalidateSources(QString* error = nullptr);
    quint64 generation() const;
    RasterSourceWorkerStats stats() const;
    QObject* projectOwner() const { return projectOwner_.data(); }
    bool isAdmissionOpen() const;
    Phase phase() const { return phase_; }
    bool isStopped() const;

signals:
    void completionReady(const RasterSourceCompletion& completion);
    void phaseChanged(ProjectRasterRuntime::Phase phase);

private:
    friend class ApplicationRetirementTests;
    ProjectRasterRuntime(ApplicationRetirementCoordinator& coordinator, const QSharedPointer<QObject>& projectOwner);
    bool onOwner(QString* error = nullptr) const;
    bool admission(QString* error = nullptr) const;
    bool start(QString* error);
    void requestStop();
    void poll();
    void publishCompletions(const std::vector<RasterSourceCompletion>& completions);
    static QString ParticipantKey();

    QPointer<ApplicationRetirementCoordinator> coordinator_;
    QPointer<QObject> projectOwner_;
    RetirementParticipantToken admission_;
    std::unique_ptr<RasterSourceWorker> worker_;
    Phase phase_ = Phase::Dormant;
};

Q_DECLARE_METATYPE(RasterSourceCompletion)
