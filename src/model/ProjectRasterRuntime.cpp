#include "ProjectRasterRuntime.h"

#include <QThread>
#include <exception>
#include <utility>

namespace {
bool Fail(QString* error, const QString& diagnostic)
{ if (error) *error = diagnostic; return false; }
}

QString ProjectRasterRuntime::ParticipantKey() { return QStringLiteral("raster.source.runtime"); }
ProjectRasterRuntime::ProjectRasterRuntime(ApplicationRetirementCoordinator& coordinator, const QSharedPointer<QObject>& projectOwner)
    : coordinator_(&coordinator), projectOwner_(projectOwner.data())
{ qRegisterMetaType<RasterSourceCompletion>(); }

ProjectRasterRuntime::~ProjectRasterRuntime()
{
    if (!onOwner() || (worker_ && !worker_->isStopped()))
        qFatal("Raster runtime destroyed before its registered worker actually stopped.");
}

bool ProjectRasterRuntime::attach(ApplicationRetirementCoordinator& coordinator,
    const QSharedPointer<QObject>& projectOwner, Attachment& output, QString* error)
{
    Attachment candidate;
    if (!coordinator.ensureProject(projectOwner, candidate.project, error) ||
        !coordinator.attachView(candidate.project, candidate.view, error)) return false;
    if (!ensureRuntime(coordinator, candidate.project, candidate.runtime, error)) {
        coordinator.abandonView(candidate.view); return false;
    }
    output = std::move(candidate); return true;
}

bool ProjectRasterRuntime::ensureRuntime(ApplicationRetirementCoordinator& coordinator,
    const RetirementProjectToken& project, QSharedPointer<ProjectRasterRuntime>& output, QString* error)
{
    const auto projectOwner = coordinator.projectOwner(project);
    if (!projectOwner) return Fail(error, QStringLiteral("A raster runtime requires its exact registered Project owner."));
    const auto existing = coordinator.participantOwner(project, ParticipantKey());
    QSharedPointer<ProjectRasterRuntime> runtime;
    if (existing) {
        runtime = qSharedPointerDynamicCast<ProjectRasterRuntime>(existing);
        if (!runtime || !runtime->admission(error)) {
            return Fail(error, QStringLiteral("The Project's registered raster runtime is unavailable or retiring."));
        }
    } else {
        runtime = QSharedPointer<ProjectRasterRuntime>(new ProjectRasterRuntime(coordinator, projectOwner));
        const QPointer<ProjectRasterRuntime> observed(runtime.data());
        RetirementParticipant participant;
        participant.key = ParticipantKey(); participant.lifetimeOwner = runtime;
        participant.beginRetire = [observed] { if (observed) observed->requestStop(); };
        participant.isStopped = [observed] { return observed && observed->isStopped(); };
        participant.poll = [observed] { if (observed) observed->poll(); };
        if (!coordinator.registerParticipant(project, participant, runtime->admission_, error)) return false;
        if (!runtime->start(error)) return false;
    }
    output = std::move(runtime); return true;
}

bool ProjectRasterRuntime::onOwner(QString* error) const
{
    return QThread::currentThread() == thread() ||
        Fail(error, QStringLiteral("Raster runtime requests require the Project owner thread."));
}
bool ProjectRasterRuntime::admission(QString* error) const
{
    return onOwner(error) && ((coordinator_ && coordinator_->isAdmissionOpen(admission_)) ||
        Fail(error, QStringLiteral("Raster source admission is closed while this Project/application retires.")));
}
bool ProjectRasterRuntime::isAdmissionOpen() const
{ return onOwner() && projectOwner_ && phase_ == Phase::Active && coordinator_ && coordinator_->isAdmissionOpen(admission_); }
bool ProjectRasterRuntime::start(QString* error)
{
    if (!admission(error) || phase_ != Phase::Dormant) return false;
#ifndef Q_OS_WIN
    phase_ = Phase::Stopped;
    return Fail(error, QStringLiteral("The source runtime currently requires Windows native retirement support; no reader was started."));
#else
    try {
        // The registry already strongly owns this runtime and Project before
        // RasterSourceWorker starts any native thread.
        worker_ = std::make_unique<RasterSourceWorker>(); phase_ = Phase::Active;
        emit phaseChanged(phase_); return true;
    } catch (const std::exception&) {
        phase_ = Phase::Stopped;
        return Fail(error, QStringLiteral("The registered raster worker could not be started."));
    }
#endif
}
quint64 ProjectRasterRuntime::enqueueOpen(const RasterSessionOpenRequest& request, QString* error)
{ return admission(error) && phase_ == Phase::Active ? worker_->enqueueOpen(request, error) : 0; }
quint64 ProjectRasterRuntime::enqueueExact(const RasterSourceSession& session,
    const RasterWindowSelection& selection, QString* error)
{ return admission(error) && phase_ == Phase::Active ? worker_->enqueueExact(session, selection, error) : 0; }
quint64 ProjectRasterRuntime::enqueueDisplay(const RasterSourceSession& session,
    const RasterDisplayRequest& request, QString* error)
{ return admission(error) && phase_ == Phase::Active ? worker_->enqueueDisplay(session, request, error) : 0; }
bool ProjectRasterRuntime::cancel(quint64 requestId)
{ return onOwner() && worker_ && worker_->cancel(requestId); }
quint64 ProjectRasterRuntime::invalidateSources(QString* error)
{ return admission(error) && worker_ && phase_ == Phase::Active ? worker_->advanceGeneration() : 0; }
quint64 ProjectRasterRuntime::generation() const { return onOwner() && worker_ ? worker_->generation() : 0; }
RasterSourceWorkerStats ProjectRasterRuntime::stats() const
{ return onOwner() && worker_ ? worker_->stats() : RasterSourceWorkerStats{}; }
bool ProjectRasterRuntime::isStopped() const
{ return onOwner() && (phase_ == Phase::Dormant || (phase_ == Phase::Stopped && (!worker_ || worker_->isStopped()))); }

void ProjectRasterRuntime::requestStop()
{
    if (!onOwner() || phase_ == Phase::Retiring || phase_ == Phase::Stopped) return;
    if (!worker_) phase_ = Phase::Stopped;
    else { phase_ = Phase::Retiring; worker_->requestStop(); }
    emit phaseChanged(phase_);
}
void ProjectRasterRuntime::poll()
{
    if (!onOwner() || !worker_) return;
    // takeCompletions rechecks native request generation before publication.
    // The view/controller still checks captured Project/source/camera epochs.
    const auto completions = worker_->takeCompletions();
    publishCompletions(completions);
    if (phase_ == Phase::Retiring && worker_->isStopped()) {
        phase_ = Phase::Stopped; emit phaseChanged(phase_);
    }
}
void ProjectRasterRuntime::publishCompletions(const std::vector<RasterSourceCompletion>& completions)
{
    for (const auto& completion : completions) if (phase_ == Phase::Active &&
        completion.generation == worker_->generation())
        emit completionReady(completion);
}
