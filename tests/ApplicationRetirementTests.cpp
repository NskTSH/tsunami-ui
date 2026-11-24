#include "model/ApplicationRetirementCoordinator.h"
#include "model/ProjectRasterRuntime.h"

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QWeakPointer>
#include <QtTest>
#include <vector>

namespace {
class ManualWorker final : public QObject
{
public:
    bool active = false, finished = true;
    int launches = 0, stopRequests = 0;
    bool launch(ApplicationRetirementCoordinator& coordinator, const RetirementParticipantToken& token)
    {
        if (!coordinator.isAdmissionOpen(token)) return false;
        active = true; finished = false; ++launches; return true;
    }
    void stop() { ++stopRequests; }
    void finish() { active = false; finished = true; }
};

RetirementParticipant Hooks(const QSharedPointer<ManualWorker>& worker, const QString& key)
{
    const QPointer<ManualWorker> observed(worker.data());
    return {key, worker, [observed] { if (observed) observed->stop(); },
        [observed] { return observed && observed->finished && !observed->active; }, {}};
}

struct Harness
{
    ApplicationRetirementCoordinator coordinator{*QCoreApplication::instance()};
    QSharedPointer<QObject> project = QSharedPointer<QObject>::create();
    RetirementProjectToken projectToken;
    std::vector<RetirementViewToken> views;
    std::vector<QSharedPointer<ManualWorker>> workers;
    std::vector<QWeakPointer<ManualWorker>> cleanupWorkers;
    Harness() { if (!coordinator.ensureProject(project, projectToken)) qFatal("Cannot create own test Project registration."); }
    ~Harness()
    {
        for (const auto& weak : cleanupWorkers) if (const auto worker = weak.toStrongRef()) worker->finish();
        for (const auto& view : views) coordinator.abandonView(view);
        coordinator.requestApplicationRetirement();
        QElapsedTimer deadline; deadline.start();
        while (!coordinator.isStopped() && deadline.elapsed() < 2000) QTest::qWait(1);
        if (!coordinator.isStopped()) qFatal("Authored test cleanup did not observe actual participant retirement.");
    }
    bool view(RetirementViewToken& value)
    {
        if (!coordinator.attachView(projectToken, value)) return false;
        views.push_back(value); return true;
    }
    bool worker(const QString& key, QSharedPointer<ManualWorker>& value, RetirementParticipantToken& token)
    {
        value = QSharedPointer<ManualWorker>::create(); workers.push_back(value); cleanupWorkers.push_back(value);
        return coordinator.registerParticipant(projectToken, Hooks(value, key), token);
    }
};
}

class ApplicationRetirementTests final : public QObject
{
    Q_OBJECT
private slots:
    void registeredOwnersSurviveCallerReleaseUntilActualStop();
    void lastViewWaitsForRasterAndEngineering();
    void simultaneousCommittedClosesUseActiveViewCount();
    void staleSettlementCannotReuseQueuedClose();
    void nonLastStaleCloseCanRenewOrCancelWithoutRetiringOtherView();
    void foreignTokensAndUnsettledApplicationQuitDoNotRetire();
    void participantLimitRefusesBeforeLaunchAndExistingCloseStillWorks();
    void projectAndViewLimitsDoNotRetireExistingOwners();
    void runtimeIsSharedAndRetiresThroughRegisteredOwner();
    void reentrantSourceInvalidationDropsRemainingOldBatch();
};

void ApplicationRetirementTests::registeredOwnersSurviveCallerReleaseUntilActualStop()
{
    Harness h; RetirementViewToken view; QVERIFY(h.view(view));
    QSharedPointer<ManualWorker> worker; RetirementParticipantToken token; QVERIFY(h.worker("controlled", worker, token));
    QVERIFY(worker->launch(h.coordinator, token));
    QWeakPointer<QObject> weakProject(h.project); QWeakPointer<ManualWorker> weakWorker(worker);
    h.project.clear(); worker.clear(); h.workers.clear();
    auto retained = qSharedPointerDynamicCast<ManualWorker>(h.coordinator.participantOwner(h.projectToken, "controlled")); QVERIFY(retained);
    QSignalSpy close(&h.coordinator, &ApplicationRetirementCoordinator::closeReady);
    QCOMPARE(h.coordinator.beginViewClose(view, 11), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QCOMPARE(retained->stopRequests, 1); QVERIFY(!weakProject.isNull()); QVERIFY(!weakWorker.isNull());
    QVERIFY(!h.coordinator.completeViewClose(view, 11)); QVERIFY(!h.coordinator.isAdmissionOpen(token));
    QTest::qWait(40); QCOMPARE(close.count(), 0); // Event loop ran, task still active.
    retained->finish();
    QTRY_COMPARE_WITH_TIMEOUT(close.count(), 1, 2000);
    QVERIFY(h.coordinator.completeViewClose(view, 11)); QVERIFY(weakProject.isNull());
    retained.clear(); QVERIFY(weakWorker.isNull());
}

void ApplicationRetirementTests::lastViewWaitsForRasterAndEngineering()
{
    Harness h; RetirementViewToken view; QVERIFY(h.view(view));
    QSharedPointer<ManualWorker> raster, engineering; RetirementParticipantToken rt, et;
    QVERIFY(h.worker("raster", raster, rt)); QVERIFY(h.worker("engineering", engineering, et));
    QVERIFY(raster->launch(h.coordinator, rt)); QVERIFY(engineering->launch(h.coordinator, et));
    QSignalSpy close(&h.coordinator, &ApplicationRetirementCoordinator::closeReady);
    QSignalSpy quit(&h.coordinator, &ApplicationRetirementCoordinator::readyToQuit);
    QCOMPARE(h.coordinator.beginViewClose(view, 1), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QCOMPARE(raster->stopRequests, 1); QCOMPARE(engineering->stopRequests, 1);
    h.coordinator.requestApplicationRetirement(); raster->finish();
    QTest::qWait(40); QCOMPARE(close.count(), 0); QCOMPARE(quit.count(), 0);
    QVERIFY(!h.coordinator.completeViewClose(view, 1)); QVERIFY(!h.coordinator.isStopped());
    engineering->finish(); QTRY_COMPARE_WITH_TIMEOUT(close.count(), 1, 2000);
    QVERIFY(h.coordinator.completeViewClose(view, 1));
    QTRY_COMPARE_WITH_TIMEOUT(quit.count(), 1, 2000); QVERIFY(h.coordinator.isStopped());
    QVERIFY(!raster->launch(h.coordinator, rt)); QVERIFY(!engineering->launch(h.coordinator, et));
}

void ApplicationRetirementTests::simultaneousCommittedClosesUseActiveViewCount()
{
    Harness h; RetirementViewToken first, second; QVERIFY(h.view(first)); QVERIFY(h.view(second));
    QSharedPointer<ManualWorker> worker; RetirementParticipantToken token; QVERIFY(h.worker("controlled", worker, token));
    QVERIFY(worker->launch(h.coordinator, token));
    QVERIFY(!h.coordinator.isLastActiveView(first)); QVERIFY(!h.coordinator.isLastActiveView(second));
    QCOMPARE(h.coordinator.beginViewClose(first, 8), ApplicationRetirementCoordinator::CloseDisposition::Ready);
    QVERIFY(h.coordinator.isLastActiveView(second)); // A has committed, although neither destructor ran.
    QCOMPARE(worker->stopRequests, 0); QVERIFY(h.coordinator.isAdmissionOpen(token));
    // Both close decisions occur before either destructor/complete callback.
    QCOMPARE(h.coordinator.beginViewClose(second, 9), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QCOMPARE(worker->stopRequests, 1);
    QVERIFY(h.coordinator.completeViewClose(first, 8)); QVERIFY(!h.coordinator.completeViewClose(second, 9));
    worker->finish(); QTRY_VERIFY_WITH_TIMEOUT(!h.coordinator.hasPendingRetirement(), 2000);
    QVERIFY(h.coordinator.completeViewClose(second, 9));
}

void ApplicationRetirementTests::staleSettlementCannotReuseQueuedClose()
{
    Harness h; RetirementViewToken view; QVERIFY(h.view(view));
    QSharedPointer<ManualWorker> worker; RetirementParticipantToken token; QVERIFY(h.worker("controlled", worker, token));
    QVERIFY(worker->launch(h.coordinator, token));
    QCOMPARE(h.coordinator.beginViewClose(view, 41), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QVERIFY(!h.coordinator.renewStoppedViewClose(view, 41, 42));
    QCOMPARE(h.coordinator.beginViewClose(view, 42), ApplicationRetirementCoordinator::CloseDisposition::Refused);
    QVERIFY(!h.coordinator.completeViewClose(view, 42));
    worker->finish(); QTRY_VERIFY_WITH_TIMEOUT(!h.coordinator.hasPendingRetirement(), 2000);
    QVERIFY(!h.coordinator.completeViewClose(view, 42)); // Even an already stopped worker cannot certify changed text.
    QVERIFY(h.coordinator.renewStoppedViewClose(view, 41, 42)); // D explicitly completed fresh settlement.
    QVERIFY(!h.coordinator.isAdmissionOpen(token)); QVERIFY(h.coordinator.completeViewClose(view, 42));
}

void ApplicationRetirementTests::nonLastStaleCloseCanRenewOrCancelWithoutRetiringOtherView()
{
    Harness h; RetirementViewToken first, other; QVERIFY(h.view(first)); QVERIFY(h.view(other));
    QSharedPointer<ManualWorker> worker; RetirementParticipantToken token; QVERIFY(h.worker("controlled", worker, token));
    QVERIFY(worker->launch(h.coordinator, token));
    QCOMPARE(h.coordinator.beginViewClose(first, 1), ApplicationRetirementCoordinator::CloseDisposition::Ready);
    QVERIFY(!h.coordinator.completeViewClose(first, 2));
    QVERIFY(h.coordinator.renewViewClose(first, 1, 2)); QVERIFY(h.coordinator.completeViewClose(first, 2));
    QCOMPARE(worker->stopRequests, 0); QVERIFY(h.coordinator.isAdmissionOpen(token));
    RetirementViewToken retry; QVERIFY(h.view(retry));
    QCOMPARE(h.coordinator.beginViewClose(retry, 3), ApplicationRetirementCoordinator::CloseDisposition::Ready);
    QVERIFY(h.coordinator.cancelNonLastViewClose(retry, 3));
    // User cancelled fresh settlement in A. B is no longer the last active
    // view when it closes; A's token has been restored, no shutdown started.
    QCOMPARE(h.coordinator.beginViewClose(other, 4), ApplicationRetirementCoordinator::CloseDisposition::Ready);
    QVERIFY(h.coordinator.completeViewClose(other, 4)); QCOMPARE(worker->stopRequests, 0);
    QCOMPARE(h.coordinator.beginViewClose(retry, 5), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QVERIFY(!h.coordinator.cancelNonLastViewClose(retry, 5)); QCOMPARE(worker->stopRequests, 1);
    worker->finish(); QTRY_VERIFY_WITH_TIMEOUT(!h.coordinator.hasPendingRetirement(), 2000);
    QVERIFY(h.coordinator.completeViewClose(retry, 5));
}

void ApplicationRetirementTests::foreignTokensAndUnsettledApplicationQuitDoNotRetire()
{
    Harness first, second; RetirementViewToken view; QVERIFY(first.view(view));
    QSharedPointer<ManualWorker> worker; RetirementParticipantToken token; QVERIFY(first.worker("controlled", worker, token));
    QVERIFY(worker->launch(first.coordinator, token));
    QVERIFY(!second.coordinator.isAdmissionOpen(token));
    QCOMPARE(second.coordinator.beginViewClose(view, 1), ApplicationRetirementCoordinator::CloseDisposition::Refused);
    first.coordinator.requestApplicationRetirement(); QVERIFY(!first.coordinator.applicationRetirementRequested());
    QCOMPARE(worker->stopRequests, 0); QVERIFY(first.coordinator.isAdmissionOpen(token));
    // Cancel/failed Save/unapplied edits stay in D; with no committed-close
    // call the coordinator has consumed nothing and started no retirement.
}

void ApplicationRetirementTests::participantLimitRefusesBeforeLaunchAndExistingCloseStillWorks()
{
    Harness h; RetirementViewToken view; QVERIFY(h.view(view));
    for (int index = 0; index < ApplicationRetirementCoordinator::MaximumParticipantsPerProject; ++index) {
        QSharedPointer<ManualWorker> worker; RetirementParticipantToken token;
        QVERIFY(h.worker(QString::number(index), worker, token)); QVERIFY(worker->launch(h.coordinator, token));
    }
    auto extra = QSharedPointer<ManualWorker>::create(); RetirementParticipantToken refused; QString error;
    QVERIFY(!h.coordinator.registerParticipant(h.projectToken, Hooks(extra, "beyond-bound"), refused, &error));
    QVERIFY(error.contains("16-participant")); QVERIFY(!refused.isValid());
    QVERIFY(!extra->launch(h.coordinator, refused)); QCOMPARE(extra->launches, 0);
    QCOMPARE(h.coordinator.beginViewClose(view, 1), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    for (const auto& worker : h.workers) { QCOMPARE(worker->stopRequests, 1); worker->finish(); }
    QTRY_VERIFY_WITH_TIMEOUT(!h.coordinator.hasPendingRetirement(), 2000);
    QVERIFY(h.coordinator.completeViewClose(view, 1));
}

void ApplicationRetirementTests::projectAndViewLimitsDoNotRetireExistingOwners()
{
    Harness h;
    for (int index = 0; index < ApplicationRetirementCoordinator::MaximumViewsPerProject; ++index) {
        RetirementViewToken view; QVERIFY(h.view(view));
    }
    RetirementViewToken refusedView; QString error;
    QVERIFY(!h.coordinator.attachView(h.projectToken, refusedView, &error)); QVERIFY(error.contains("8-view"));
    std::vector<RetirementProjectToken> otherProjects;
    for (int index = 1; index < ApplicationRetirementCoordinator::MaximumProjects; ++index) {
        RetirementProjectToken token;
        QVERIFY(h.coordinator.ensureProject(QSharedPointer<QObject>::create(), token, &error)); otherProjects.push_back(token);
    }
    RetirementProjectToken refusedProject;
    QVERIFY(!h.coordinator.ensureProject(QSharedPointer<QObject>::create(), refusedProject, &error)); QVERIFY(error.contains("16-Project"));
    for (const auto& view : h.views) {
        const auto disposition = h.coordinator.beginViewClose(view, 2);
        if (disposition == ApplicationRetirementCoordinator::CloseDisposition::Waiting)
            QTRY_VERIFY_WITH_TIMEOUT(!h.coordinator.hasPendingRetirement(), 2000);
        QVERIFY(h.coordinator.completeViewClose(view, 2));
    }
    // Ownerless-view registrations have no workers; explicit app retirement
    // drains them without relaxing either cap or affecting existing closes.
    h.coordinator.requestApplicationRetirement(); QTRY_VERIFY_WITH_TIMEOUT(h.coordinator.isStopped(), 2000);
}

void ApplicationRetirementTests::runtimeIsSharedAndRetiresThroughRegisteredOwner()
{
#ifndef Q_OS_WIN
    QSKIP("The source runtime starts native readers only with its Windows retirement proof.");
#else
    Harness h; ProjectRasterRuntime::Attachment first, second; QString error;
    QVERIFY2(ProjectRasterRuntime::attach(h.coordinator, h.project, first, &error), qPrintable(error)); h.views.push_back(first.view);
    QVERIFY2(ProjectRasterRuntime::attach(h.coordinator, h.project, second, &error), qPrintable(error)); h.views.push_back(second.view);
    QCOMPARE(first.runtime.data(), second.runtime.data()); QCOMPARE(first.runtime->phase(), ProjectRasterRuntime::Phase::Active);
    const auto old = first.runtime->generation(); QVERIFY(first.runtime->invalidateSources() > old);
    QCOMPARE(h.coordinator.beginViewClose(first.view, 1), ApplicationRetirementCoordinator::CloseDisposition::Ready);
    QVERIFY(h.coordinator.completeViewClose(first.view, 1));
    QCOMPARE(h.coordinator.beginViewClose(second.view, 1), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    RasterSessionOpenRequest request; request.locator = "not-opened-after-close.asc";
    QCOMPARE(second.runtime->enqueueOpen(request, &error), quint64{0}); QVERIFY(error.contains("retir"));
    QTRY_VERIFY_WITH_TIMEOUT(second.runtime->isStopped(), 2000);
    QVERIFY(h.coordinator.completeViewClose(second.view, 1));
#endif
}

void ApplicationRetirementTests::reentrantSourceInvalidationDropsRemainingOldBatch()
{
#ifndef Q_OS_WIN
    QSKIP("The source runtime starts native readers only with its Windows retirement proof.");
#else
    Harness h; ProjectRasterRuntime::Attachment attached; QString error;
    QVERIFY(ProjectRasterRuntime::attach(h.coordinator, h.project, attached, &error)); h.views.push_back(attached.view);
    const auto generation = attached.runtime->generation();
    std::vector<RasterSourceCompletion> batch(2);
    for (std::size_t index = 0; index < batch.size(); ++index) {
        batch[index].generation = generation; batch[index].requestId = static_cast<quint64>(index + 1);
        batch[index].status = RasterSourceCompletion::Status::Ready;
    }
    int published = 0;
    connect(attached.runtime.data(), &ProjectRasterRuntime::completionReady, &h.coordinator,
        [&](const RasterSourceCompletion& completion) {
            QCOMPARE(completion.generation, generation); ++published;
            QVERIFY(attached.runtime->invalidateSources() > generation);
        }, Qt::DirectConnection);
    // Model the actual already-drained batch; first direct receiver changes
    // generation synchronously before the second completion is considered.
    attached.runtime->publishCompletions(batch); QCOMPARE(published, 1);
#endif
}

QTEST_GUILESS_MAIN(ApplicationRetirementTests)
#include "ApplicationRetirementTests.moc"
