#include "QtThreadRetirementGroup.h"

#include <QScopedValueRollback>
#include <algorithm>
#include <atomic>
#include <limits>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
bool Fail(QString* error, const QString& diagnostic)
{ if (error) *error = diagnostic; return false; }
int Index(QtThreadRetirementGroup::Kind kind)
{
    const int index = static_cast<int>(kind); return index >= 0 && index < 7 ? index : -1;
}
QString Key() { return QStringLiteral("project.legacy.io"); }
}

struct QtThreadRetirementGroup::NativeState
{
    std::atomic_bool entered{false}, failed{false};
    std::atomic<quintptr> handle{0};
    ~NativeState()
    {
#ifdef Q_OS_WIN
        if (const auto owned = handle.load()) CloseHandle(reinterpret_cast<HANDLE>(owned));
#endif
    }
};
struct QtThreadRetirementGroup::Record
{
    quint64 id = 0, generation = 0;
    Kind kind = Kind::Package;
    QThread* address = nullptr; // identity comparison only; observed guards dereference
    QSharedPointer<QThread> owner;
    QPointer<QThread> observed;
    std::shared_ptr<NativeState> native = std::make_shared<NativeState>();
    std::function<void()> cancel, completion;
    bool queued = false, startIssued = false, finishDelivered = false;
    bool nativeExitProved = false, releaseWanted = false, deletionScheduled = false, completionRegistered = false;
    QString fault;
};

QtThreadRetirementGroup::QtThreadRetirementGroup(ApplicationRetirementCoordinator& coordinator,
    const QSharedPointer<QObject>& projectOwner)
    : coordinator_(&coordinator), projectOwner_(projectOwner.data()) {}
QtThreadRetirementGroup::~QtThreadRetirementGroup()
{
    if (!onOwner() || !records_.isEmpty())
        qFatal("Project I/O ownership destroyed before native thread exit and deferred QObject deletion.");
}

bool QtThreadRetirementGroup::attach(ApplicationRetirementCoordinator& coordinator,
    const RetirementProjectToken& project, QSharedPointer<QtThreadRetirementGroup>& output, QString* error)
{
    const auto projectOwner = coordinator.projectOwner(project);
    if (!projectOwner) return Fail(error, QStringLiteral("Project I/O needs its registered shared Project owner."));
    if (const auto existing = coordinator.participantOwner(project, Key())) {
        const auto group = qSharedPointerDynamicCast<QtThreadRetirementGroup>(existing);
        if (!group || !group->isAdmissionOpen()) return Fail(error, QStringLiteral("Project I/O is already retiring."));
        output = group; return true;
    }
    auto group = QSharedPointer<QtThreadRetirementGroup>(new QtThreadRetirementGroup(coordinator, projectOwner));
    const QPointer<QtThreadRetirementGroup> observed(group.data());
    RetirementParticipant participant{Key(), group,
        [observed] { if (observed) observed->beginRetire(); },
        [observed] { return observed && observed->isStopped(); },
        [observed] { if (observed) observed->poll(); }};
    if (!coordinator.registerParticipant(project, participant, group->admission_, error)) return false;
    output = std::move(group); return true;
}
bool QtThreadRetirementGroup::onOwner(QString* error) const
{
    return QThread::currentThread() == thread() || Fail(error, QStringLiteral("Project I/O retirement requires its owner thread."));
}
bool QtThreadRetirementGroup::isAdmissionOpen() const
{ return onOwner() && !retiring_ && coordinator_ && projectOwner_ && coordinator_->isAdmissionOpen(admission_); }

std::shared_ptr<QtThreadRetirementGroup::Record> QtThreadRetirementGroup::find(QThread* value) const
{
    for (const auto& record : records_) if (record->address == value) return record;
    return {};
}
bool QtThreadRetirementGroup::adoptBeforeStart(QThread* loader, Kind kind,
    std::function<void()> cancel, QString* error)
{
    if (!onOwner(error)) return false;
#ifndef Q_OS_WIN
    Q_UNUSED(loader); Q_UNUSED(kind); Q_UNUSED(cancel);
    return Fail(error, QStringLiteral("Exact Project I/O retirement currently requires the Windows native-thread ownership backend."));
#else
    if (!isAdmissionOpen() || !loader || Index(kind) < 0 || !cancel || loader->parent() ||
        loader->thread() != thread() || loader->isRunning() || loader->isFinished() || find(loader))
        return Fail(error, QStringLiteral("Adopt an unstarted parentless loader into its registered Project I/O owner before launch."));
    if (records_.size() >= MaximumRetainedJobs || nextRecord_ == std::numeric_limits<quint64>::max())
        return Fail(error, QStringLiteral("64 retained Project I/O jobs, including retiring generations, occupy the budget; retry after cancellation finishes."));
    if (generation(kind) == std::numeric_limits<quint64>::max())
        return Fail(error, QStringLiteral("The Project I/O generation counter is exhausted; reopen the Project before launching another load."));
    auto record = std::make_shared<Record>(); record->id = nextRecord_++; record->kind = kind;
    record->generation = generations_[static_cast<std::size_t>(Index(kind))]; record->address = loader; record->observed = loader;
    const QPointer<QThread> observed(loader);
    record->owner = QSharedPointer<QThread>(loader, [observed](QThread*) { if (observed) observed->deleteLater(); });
    record->cancel = std::move(cancel);
    const auto state = record->native;
    // This callback executes inside the actual new thread, before run(). It
    // touches only native APIs/atomics and never a Project/QWidget/QObject.
    connect(loader, &QThread::started, loader, [state] {
        HANDLE owned = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &owned,
                SYNCHRONIZE | THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0)) state->failed = true;
        else state->handle.store(reinterpret_cast<quintptr>(owned), std::memory_order_release);
        state->entered.store(true, std::memory_order_release);
    }, Qt::DirectConnection);
    const quint64 id = record->id;
    connect(loader, &QThread::finished, this, [this, id] {
        // Queue a second owner turn behind already-posted finished consumers.
        // They first register afterNativeExit callbacks; a timer between the
        // original finished slots cannot release/delete the loader too early.
        QMetaObject::invokeMethod(this, [this, id] {
            const auto record = records_.value(id); if (!record) return;
            record->finishDelivered = true; record->releaseWanted = true;
        }, Qt::QueuedConnection);
        // A native TLS tail may still be active; no deletion or stopped proof
        // follows merely from QThread::finished or isFinished().
    }, Qt::QueuedConnection);
    connect(loader, &QObject::destroyed, this, [this, id] {
        const auto record = records_.value(id); if (!record) return;
        if (!record->deletionScheduled || (record->startIssued && !record->nativeExitProved)) {
            recordFault(record, QStringLiteral("A Project loader disappeared before actual native exit was proved.")); return;
        }
        records_.remove(id); queueCapacityChanged();
    });
    records_.insert(id, std::move(record)); return true;
#endif
}

bool QtThreadRetirementGroup::requestStart(QThread* loader, QString* error)
{
    if (!onOwner(error)) return false;
    const auto record = find(loader);
    if (!isAdmissionOpen() || !record || !record->observed || record->releaseWanted || !record->fault.isEmpty() ||
        record->generation != generation(record->kind))
        return Fail(error, QStringLiteral("This loader no longer belongs to the active Project I/O generation."));
    if (record->queued || record->startIssued) return true;
    record->queued = true; return true;
}
bool QtThreadRetirementGroup::afterNativeExit(QThread* loader, std::function<void()> completion, QString* error)
{
    if (!onOwner(error)) return false;
    const auto record = find(loader);
    if (!record || !record->observed || !completion || record->completionRegistered || !record->startIssued)
        return Fail(error, QStringLiteral("A loader completion requires its unique retained native I/O record."));
    record->completionRegistered = true; record->completion = std::move(completion); return true;
}
void QtThreadRetirementGroup::releaseAfterExit(QThread* loader)
{
    if (!onOwner()) return;
    const auto record = find(loader); if (!record) return;
    record->queued = false; record->releaseWanted = true;
    if (record->observed) { try { record->cancel(); } catch (...) { recordFault(record, QStringLiteral("A Project loader cancellation failed.")); } }
}
void QtThreadRetirementGroup::retireKind(Kind kind)
{
    if (!onOwner() || Index(kind) < 0) return;
    auto& value = generations_[static_cast<std::size_t>(Index(kind))];
    if (value != std::numeric_limits<quint64>::max()) ++value;
    const auto records = records_.values();
    for (const auto& record : records) if (record->kind == kind) {
        record->queued = false; record->releaseWanted = true;
        if (record->observed) { try { record->cancel(); } catch (...) { recordFault(record, QStringLiteral("A retiring Project I/O generation could not be cancelled.")); } }
    }
}
quint64 QtThreadRetirementGroup::generation(Kind kind) const
{ return onOwner() && Index(kind) >= 0 ? generations_[static_cast<std::size_t>(Index(kind))] : 0; }
int QtThreadRetirementGroup::activeReaders(Kind kind) const
{
    if (!onOwner() || Index(kind) < 0) return 0;
    int count = 0;
    // Keep the slot occupied through deferred QObject/capture destruction too;
    // old generations cannot overlap a fresh job's retained allocation tail.
    for (const auto& record : records_) if (record->kind == kind && record->startIssued) ++count;
    return count;
}
int QtThreadRetirementGroup::retainedJobs() const { return onOwner() ? static_cast<int>(records_.size()) : MaximumRetainedJobs; }
bool QtThreadRetirementGroup::hasStarted(QThread* loader) const
{ const auto record = onOwner() ? find(loader) : nullptr; return record && record->startIssued; }
bool QtThreadRetirementGroup::owns(QThread* loader) const
{ return onOwner() && static_cast<bool>(find(loader)); }
bool QtThreadRetirementGroup::isStopped() const { return onOwner() && retiring_ && records_.isEmpty(); }
bool QtThreadRetirementGroup::canStart(Kind kind) const
{
    if (kind == Kind::Grid) return activeReaders(Kind::Grid) < MaximumGridReaders;
    if (kind == Kind::Authoring) return activeReaders(Kind::Authoring) < MaximumAuthoringWorkers;
    if (kind == Kind::Inspection) return activeReaders(Kind::Inspection) < MaximumInspectionWorkers;
    if (kind == Kind::Preparation) return activeReaders(Kind::Preparation) < MaximumPreparationWorkers;
    if (kind == Kind::DomainInspection) return activeReaders(Kind::DomainInspection) < MaximumDomainInspectionWorkers;
    return activeReaders(Kind::Package) + activeReaders(Kind::Frame) < MaximumResultReaders &&
        (kind != Kind::Package || activeReaders(Kind::Package) < MaximumPackageReaders);
}
void QtThreadRetirementGroup::recordFault(const std::shared_ptr<Record>& record, const QString& diagnostic)
{
    if (!record->fault.isEmpty()) return;
    record->fault = diagnostic;
    QMetaObject::invokeMethod(this, [this, diagnostic] { emit retirementFault(diagnostic); }, Qt::QueuedConnection);
}
bool QtThreadRetirementGroup::nativeExited(const std::shared_ptr<Record>& record)
{
    if (record->nativeExitProved) return true;
    if (!record->startIssued) return !record->queued;
    if (!record->native->entered.load(std::memory_order_acquire)) return false;
    if (record->native->failed.load()) { recordFault(record, QStringLiteral("Native Project I/O thread ownership could not be acquired; stop remains unknown.")); return false; }
#ifdef Q_OS_WIN
    const auto owned = record->native->handle.load(std::memory_order_acquire);
    if (!owned) { recordFault(record, QStringLiteral("A started Project I/O thread has no retained native handle.")); return false; }
    const DWORD status = WaitForSingleObject(reinterpret_cast<HANDLE>(owned), 0);
    if (status == WAIT_OBJECT_0) { record->nativeExitProved = true; return true; }
    if (status != WAIT_TIMEOUT) recordFault(record, QStringLiteral("Native Project I/O thread exit could not be proved."));
#endif
    return false;
}
void QtThreadRetirementGroup::beginRetire()
{
    if (!onOwner() || retiring_) return;
    retiring_ = true; // close admission before any direct Project signal
    emit retirementBeginning();
    retireKind(Kind::Package); retireKind(Kind::Frame); retireKind(Kind::Grid); retireKind(Kind::Authoring); retireKind(Kind::Inspection);
    retireKind(Kind::Preparation); retireKind(Kind::DomainInspection);
}
void QtThreadRetirementGroup::queueCapacityChanged()
{
    if (capacityQueued_) return;
    capacityQueued_ = true;
    QMetaObject::invokeMethod(this, [this] { capacityQueued_ = false; emit capacityChanged(); }, Qt::QueuedConnection);
}
void QtThreadRetirementGroup::poll()
{
    if (!onOwner() || polling_) return;
    const QScopedValueRollback<bool> guard(polling_, true);
    auto ids = records_.keys(); std::sort(ids.begin(), ids.end());
    for (const quint64 id : ids) {
        auto record = records_.value(id); if (!record || !record->fault.isEmpty()) continue;
        if (!record->observed) {
            if (!record->deletionScheduled)
                recordFault(record, QStringLiteral("A retained Project loader vanished; native stop remains unknown."));
            continue;
        }
        if (!nativeExited(record) || (record->startIssued && !record->finishDelivered)) continue;
        if (record->completion) {
            auto completion = std::move(record->completion);
            try { completion(); } catch (...) { recordFault(record, QStringLiteral("A deferred Project loader completion failed.")); }
        }
        if (record->fault.isEmpty() && record->releaseWanted && !record->deletionScheduled) {
            record->deletionScheduled = true; record->owner.clear(); // posts deleteLater; never synchronous delete/wait
        }
    }
    if (!isAdmissionOpen()) return;
    for (const quint64 id : ids) {
        const auto record = records_.value(id);
        if (!record || !record->observed || !record->queued || record->releaseWanted ||
            !record->fault.isEmpty() || !canStart(record->kind)) continue;
        if (record->generation != generation(record->kind)) { record->queued = false; record->releaseWanted = true; continue; }
        record->queued = false; record->startIssued = true; record->observed->start();
    }
}
