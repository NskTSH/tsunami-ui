#include "ApplicationRetirementCoordinator.h"

#include <QScopedValueRollback>
#include <QThread>
#include <limits>
#include <utility>

namespace {
bool Fail(QString* error, const QString& text)
{ if (error) *error = text; return false; }
bool NextAvailable(quint64 next) { return next != std::numeric_limits<quint64>::max(); }
}

bool RetirementProjectToken::isValid() const { return owner_ && id_ != 0; }
bool RetirementViewToken::isValid() const { return owner_ && id_ != 0; }
bool RetirementParticipantToken::isValid() const { return owner_ && id_ != 0; }
bool RetirementProjectToken::operator==(const RetirementProjectToken& other) const
{ return owner_ == other.owner_ && id_ == other.id_; }
bool RetirementViewToken::operator==(const RetirementViewToken& other) const
{ return owner_ == other.owner_ && id_ == other.id_; }
bool RetirementParticipantToken::operator==(const RetirementParticipantToken& other) const
{ return owner_ == other.owner_ && id_ == other.id_; }

ApplicationRetirementCoordinator::ApplicationRetirementCoordinator(QCoreApplication& application)
    : QObject(&application), application_(&application)
{
    if (QThread::currentThread() != application.thread())
        qFatal("Application retirement coordinator requires the application owner thread.");
    qRegisterMetaType<RetirementProjectToken>();
    qRegisterMetaType<RetirementViewToken>();
    qRegisterMetaType<RetirementParticipantToken>();
    pollTimer_.setInterval(PollIntervalMs);
    connect(&pollTimer_, &QTimer::timeout, this, &ApplicationRetirementCoordinator::poll);
}

ApplicationRetirementCoordinator::~ApplicationRetirementCoordinator()
{
    // Never join a native worker or declare a detached destructor safe. The
    // normal owner must retain this coordinator/event loop until stop proof.
    if (!onOwner() || !isStopped())
        qFatal("Application retirement owner destroyed before actual participant stop was observed.");
}

bool ApplicationRetirementCoordinator::onOwner(QString* error) const
{
    return QThread::currentThread() == thread() ||
        Fail(error, QStringLiteral("Retirement coordination requires its application owner thread."));
}
bool ApplicationRetirementCoordinator::valid(const RetirementProjectToken& value) const
{ return value.owner_ == this && projects_.contains(value.id_); }
bool ApplicationRetirementCoordinator::valid(const RetirementViewToken& value) const
{ return value.owner_ == this && views_.contains(value.id_); }
bool ApplicationRetirementCoordinator::valid(const RetirementParticipantToken& value) const
{ return value.owner_ == this && participants_.contains(value.id_); }

bool ApplicationRetirementCoordinator::ensureProject(const QSharedPointer<QObject>& owner,
    RetirementProjectToken& output, QString* error)
{
    if (!onOwner(error)) return false;
    if (!owner || owner->parent() || owner->thread() != thread() || applicationRetiring_)
        return Fail(error, QStringLiteral("Register a parentless shared Project owner before application retirement."));
    for (auto entry = projects_.cbegin(); entry != projects_.cend(); ++entry) if (entry->owner.data() == owner.data()) {
        if (entry->retiring) return Fail(error, QStringLiteral("This Project is retiring; finish its current close operation."));
        RetirementProjectToken token; token.owner_ = this; token.id_ = entry.key(); output = token; return true;
    }
    if (projects_.size() >= MaximumProjects || !NextAvailable(nextProject_))
        return Fail(error, QStringLiteral("The application retirement registry has reached its 16-Project or identity limit."));
    const quint64 id = nextProject_++;
    projects_.insert(id, {owner, QPointer<QObject>(owner.data()), false});
    RetirementProjectToken token; token.owner_ = this; token.id_ = id; output = token;
    pollTimer_.start(); return true;
}

bool ApplicationRetirementCoordinator::attachView(const RetirementProjectToken& project,
    RetirementViewToken& output, QString* error)
{
    if (!onOwner(error)) return false;
    if (!valid(project) || applicationRetiring_ || projects_.value(project.id_).retiring)
        return Fail(error, QStringLiteral("A view requires a live registered Project which is not closing."));
    int count = 0; for (const auto& view : std::as_const(views_)) if (view.project == project.id_) ++count;
    if (count >= MaximumViewsPerProject || !NextAvailable(nextView_))
        return Fail(error, QStringLiteral("This Project has reached its 8-view or identity limit."));
    const quint64 id = nextView_++; ViewEntry entry; entry.project = project.id_; views_.insert(id, entry);
    RetirementViewToken token; token.owner_ = this; token.id_ = id; output = token; return true;
}

bool ApplicationRetirementCoordinator::registerParticipant(const RetirementProjectToken& project,
    const RetirementParticipant& participant, RetirementParticipantToken& output, QString* error)
{
    if (!onOwner(error)) return false;
    if (!valid(project) || applicationRetiring_ || projects_.value(project.id_).retiring ||
        participant.key.isEmpty() || participant.key.size() > 128 || participant.key.contains(QChar::Null) ||
        !participant.lifetimeOwner || participant.lifetimeOwner->parent() ||
        participant.lifetimeOwner->thread() != thread() || !participant.beginRetire || !participant.isStopped)
        return Fail(error, QStringLiteral("Register bounded retirement hooks with a parentless shared QObject before starting work."));
    int count = 0;
    for (const auto& entry : std::as_const(participants_)) {
        if (entry.hooks.lifetimeOwner.data() == participant.lifetimeOwner.data())
            return Fail(error, QStringLiteral("This worker owner is already registered; reuse its original admission token."));
        if (entry.project != project.id_) continue;
        ++count;
        if (entry.hooks.key == participant.key)
            return Fail(error, QStringLiteral("A retirement participant with this key already belongs to this Project."));
    }
    if (count >= MaximumParticipantsPerProject || !NextAvailable(nextParticipant_))
        return Fail(error, QStringLiteral("This Project has reached its 16-participant or identity limit."));
    const quint64 id = nextParticipant_++; ParticipantEntry entry;
    entry.project = project.id_; entry.hooks = participant; entry.observed = participant.lifetimeOwner.data();
    participants_.insert(id, std::move(entry));
    RetirementParticipantToken token; token.owner_ = this; token.id_ = id; output = token; return true;
}

QSharedPointer<QObject> ApplicationRetirementCoordinator::participantOwner(
    const RetirementProjectToken& project, const QString& key) const
{
    if (!onOwner() || !valid(project)) return {};
    for (const auto& entry : participants_)
        if (entry.project == project.id_ && entry.hooks.key == key) return entry.hooks.lifetimeOwner;
    return {};
}
bool ApplicationRetirementCoordinator::isAdmissionOpen(const RetirementParticipantToken& participant) const
{
    if (!onOwner() || !valid(participant) || applicationRetiring_) return false;
    const auto& entry = participants_[participant.id_];
    const auto project = projects_.constFind(entry.project);
    return entry.observed && entry.fault.isEmpty() && !entry.retirementRequested &&
        project != projects_.cend() && project->observed && !project->retiring;
}
QSharedPointer<QObject> ApplicationRetirementCoordinator::projectOwner(const RetirementProjectToken& project) const
{ return onOwner() && valid(project) ? projects_.value(project.id_).owner : QSharedPointer<QObject>{}; }

bool ApplicationRetirementCoordinator::hasActiveView(quint64 project) const
{
    for (const auto& view : views_) if (view.project == project && !view.closing) return true;
    return false;
}
bool ApplicationRetirementCoordinator::isLastActiveView(const RetirementViewToken& token, QString* error) const
{
    if (error) error->clear();
    if (!onOwner(error)) return false;
    if (!valid(token)) return Fail(error, QStringLiteral("The last-view decision needs this coordinator's live exact view token."));
    const auto project = views_.value(token.id_).project;
    for (auto entry = views_.cbegin(); entry != views_.cend(); ++entry)
        if (entry.key() != token.id_ && entry->project == project && !entry->closing) return false;
    return true;
}
bool ApplicationRetirementCoordinator::hasAnyView(quint64 project) const
{
    for (const auto& view : views_) if (view.project == project) return true;
    return false;
}
bool ApplicationRetirementCoordinator::projectStopped(quint64 project) const
{
    const auto entry = projects_.constFind(project);
    if (entry == projects_.cend() || !entry->observed || !entry->retiring) return false;
    for (const auto& participant : participants_) if (participant.project == project &&
        (!participant.observed || !participant.retirementRequested || !participant.provenStopped || !participant.fault.isEmpty())) return false;
    return true;
}

ApplicationRetirementCoordinator::CloseDisposition ApplicationRetirementCoordinator::beginViewClose(
    const RetirementViewToken& token, quint64 settlementGeneration, QString* error)
{
    if (!onOwner(error) || !valid(token)) {
        if (error && error->isEmpty()) *error = QStringLiteral("This close token belongs to another owner or a completed view.");
        return CloseDisposition::Refused;
    }
    auto& view = views_[token.id_];
    if (view.closing && view.settlement != settlementGeneration) {
        Fail(error, QStringLiteral("Project or pending edits changed after close settlement. Resolve the current changes before closing."));
        return CloseDisposition::Refused;
    }
    const quint64 project = view.project;
    if (!view.closing) {
        view.closing = true; view.settlement = settlementGeneration;
        view.mayCloseWithoutStop = hasActiveView(project);
    }
    const bool nonLast = view.mayCloseWithoutStop;
    if (!hasActiveView(project)) retireProject(project);
    return nonLast || projectStopped(project) ? CloseDisposition::Ready : CloseDisposition::Waiting;
}

bool ApplicationRetirementCoordinator::completeViewClose(const RetirementViewToken& token,
    quint64 currentSettlementGeneration, QString* error)
{
    if (!onOwner(error)) return false;
    if (!valid(token)) return Fail(error, QStringLiteral("Cannot complete an unregistered or foreign close token."));
    const auto view = views_.value(token.id_);
    if (!view.closing || view.settlement != currentSettlementGeneration)
        return Fail(error, QStringLiteral("Close settlement changed; the previous close decision cannot be reused."));
    if (!view.mayCloseWithoutStop && !projectStopped(view.project))
        return Fail(error, QStringLiteral("Source workers are still retiring; keep the window and event loop alive."));
    views_.remove(token.id_); pruneStoppedProjects(); return true;
}

bool ApplicationRetirementCoordinator::renewStoppedViewClose(const RetirementViewToken& token,
    quint64 previousSettlementGeneration, quint64 newlySettledGeneration, QString* error)
{
    if (!onOwner(error)) return false;
    if (!valid(token)) return Fail(error, QStringLiteral("Cannot renew an unregistered or foreign close token."));
    auto& view = views_[token.id_];
    if (!view.closing || view.settlement != previousSettlementGeneration || !projectStopped(view.project))
        return Fail(error, QStringLiteral("Resolve close settlement after all retiring workers have stopped before renewing this close."));
    return renewViewClose(token, previousSettlementGeneration, newlySettledGeneration, error);
}

bool ApplicationRetirementCoordinator::renewViewClose(const RetirementViewToken& token,
    quint64 previousSettlementGeneration, quint64 newlySettledGeneration, QString* error)
{
    if (!onOwner(error)) return false;
    if (!valid(token)) return Fail(error, QStringLiteral("Cannot renew an unregistered or foreign close token."));
    auto& view = views_[token.id_];
    const auto project = projects_.constFind(view.project);
    const bool safeNonLast = view.mayCloseWithoutStop && hasActiveView(view.project) &&
        project != projects_.cend() && !project->retiring;
    if (!view.closing || view.settlement != previousSettlementGeneration || (!safeNonLast && !projectStopped(view.project)))
        return Fail(error, QStringLiteral("Renew this explicit close decision while another view remains active or after all workers stop."));
    view.settlement = newlySettledGeneration; view.readyQueued = false;
    return true;
}

bool ApplicationRetirementCoordinator::cancelNonLastViewClose(const RetirementViewToken& token,
    quint64 expectedSettlementGeneration, QString* error)
{
    if (!onOwner(error)) return false;
    if (!valid(token)) return Fail(error, QStringLiteral("Cannot cancel an unregistered or foreign close token."));
    auto& view = views_[token.id_]; const auto project = projects_.constFind(view.project);
    if (!view.closing || view.settlement != expectedSettlementGeneration || !view.mayCloseWithoutStop ||
        project == projects_.cend() || project->retiring || !hasActiveView(view.project))
        return Fail(error, QStringLiteral("Final worker retirement cannot be cancelled; keep the pending close until stop is proved."));
    view.closing = false; view.readyQueued = false; view.mayCloseWithoutStop = false; view.settlement = 0;
    return true;
}

void ApplicationRetirementCoordinator::abandonView(const RetirementViewToken& token)
{
    if (!onOwner() || !valid(token)) return;
    const quint64 project = views_.take(token.id_).project;
    if (!hasActiveView(project)) retireProject(project);
    pruneStoppedProjects();
}

void ApplicationRetirementCoordinator::fault(quint64 id, const QString& diagnostic)
{
    auto entry = participants_.find(id); if (entry == participants_.end() || !entry->fault.isEmpty()) return;
    entry->fault = diagnostic;
    QMetaObject::invokeMethod(this, [this, diagnostic] { emit retirementFault(diagnostic); }, Qt::QueuedConnection);
}

void ApplicationRetirementCoordinator::retireProject(quint64 project)
{
    auto entry = projects_.find(project); if (entry == projects_.end() || entry->retiring) return;
    entry->retiring = true;
    const auto ids = participants_.keys();
    for (const quint64 id : ids) {
        auto participant = participants_.find(id);
        if (participant == participants_.end() || participant->project != project || participant->retirementRequested) continue;
        participant->retirementRequested = true;
        const auto owner = participant->hooks.lifetimeOwner;
        const auto stop = participant->hooks.beginRetire;
        if (!participant->observed || !owner) { fault(id, QStringLiteral("A registered worker owner disappeared before its actual stop was proved.")); continue; }
        try { stop(); }
        catch (...) { fault(id, QStringLiteral("A registered worker failed to begin retirement; application close remains pending.")); }
    }
    pollTimer_.start();
}

void ApplicationRetirementCoordinator::poll()
{
    if (polling_ || !onOwner()) return;
    const QScopedValueRollback<bool> guard(polling_, true);
    const auto ids = participants_.keys();
    for (const quint64 id : ids) {
        auto entry = participants_.find(id); if (entry == participants_.end() || !entry->fault.isEmpty()) continue;
        const auto project = projects_.constFind(entry->project);
        if (project == projects_.cend() || !project->observed) {
            fault(id, QStringLiteral("A Project owner disappeared before native retirement; deferred Project callbacks are refused."));
            continue;
        }
        const auto owner = entry->hooks.lifetimeOwner;
        const auto hooks = entry->hooks;
        if (!entry->observed || !owner) { fault(id, QStringLiteral("A participant QObject disappeared without a stop proof.")); continue; }
        try {
            if (hooks.poll) hooks.poll();
            entry = participants_.find(id); if (entry == participants_.end()) continue;
            if (entry->retirementRequested) {
                const bool stopped = hooks.isStopped();
                if (entry->provenStopped && !stopped)
                    fault(id, QStringLiteral("A retired participant resumed work after stop proof; application close refused."));
                else entry->provenStopped = stopped;
            }
        } catch (...) { fault(id, QStringLiteral("A retirement observer failed; application close remains pending.")); }
    }
    const auto viewIds = views_.keys();
    for (const quint64 id : viewIds) {
        auto view = views_.find(id);
        if (view == views_.end() || !view->closing || view->readyQueued || !projectStopped(view->project)) continue;
        view->readyQueued = true; const quint64 settlement = view->settlement;
        RetirementViewToken token; token.owner_ = this; token.id_ = id;
        QMetaObject::invokeMethod(this, [this, token, settlement] {
            if (!valid(token)) return;
            const auto current = views_.value(token.id_);
            if (current.closing && current.settlement == settlement && projectStopped(current.project))
                emit closeReady(token, settlement);
        }, Qt::QueuedConnection);
    }
    pruneStoppedProjects();
    if (applicationRetiring_ && views_.isEmpty() && isStopped() && !quitReadyEmitted_) {
        quitReadyEmitted_ = true; pollTimer_.stop();
        QMetaObject::invokeMethod(this, [this] { emit readyToQuit(); }, Qt::QueuedConnection);
    }
}

void ApplicationRetirementCoordinator::pruneStoppedProjects()
{
    const auto ids = projects_.keys();
    for (const quint64 id : ids) if (!hasAnyView(id) && projectStopped(id)) {
        const auto participantIds = participants_.keys();
        for (const quint64 participant : participantIds)
            if (participants_.value(participant).project == id) participants_.remove(participant);
        projects_.remove(id); // actual stop observed before releasing Project
    }
}

void ApplicationRetirementCoordinator::requestApplicationRetirement()
{
    if (!onOwner() || applicationRetiring_) return;
    for (const auto& view : std::as_const(views_)) if (!view.closing) {
        QMetaObject::invokeMethod(this, [this] {
            emit retirementFault(QStringLiteral("Settle all open windows before requesting application retirement."));
        }, Qt::QueuedConnection);
        return;
    }
    applicationRetiring_ = true;
    const auto ids = projects_.keys(); for (const quint64 id : ids) retireProject(id);
    pollTimer_.start();
}

bool ApplicationRetirementCoordinator::isStopped() const
{
    if (!onOwner()) return false;
    for (auto entry = projects_.cbegin(); entry != projects_.cend(); ++entry)
        if (!projectStopped(entry.key())) return false;
    return true;
}
bool ApplicationRetirementCoordinator::hasPendingRetirement() const
{
    if (!onOwner()) return true;
    for (auto entry = projects_.cbegin(); entry != projects_.cend(); ++entry)
        if (entry->retiring && !projectStopped(entry.key())) return true;
    return false;
}
