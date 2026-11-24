#include "model/QtThreadRetirementGroup.h"

#include <QElapsedTimer>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTimer>
#include <QWeakPointer>
#include <QtTest>
#include <atomic>
#include <memory>
#include <vector>

namespace {
struct Control
{
    QSemaphore beforeHandleGate, runGate, tailGate;
    std::atomic_bool beforeHandle{false}, runEntered{false}, tailEntered{false}, finishedSignal{false}, destroyed{false}, cancelled{false};
};
struct NativeTail
{
    std::shared_ptr<Control> control;
    ~NativeTail() { if (control) { control->tailEntered = true; control->tailGate.acquire(); } }
};
class ControlledThread final : public QThread
{
public:
    ControlledThread(std::shared_ptr<Control> control, bool holdTail, bool holdBeforeHandle = false)
        : control_(std::move(control)), holdTail_(holdTail)
    {
        if (holdBeforeHandle) connect(this, &QThread::started, this, [state = control_] {
            // Connected before group adoption, so the actual thread is started
            // but the group's native DuplicateHandle callback has not run yet.
            state->beforeHandle = true; state->beforeHandleGate.acquire();
        }, Qt::DirectConnection);
        connect(this, &QThread::finished, this, [state = control_] { state->finishedSignal = true; }, Qt::DirectConnection);
        connect(this, &QObject::destroyed, [state = control_] { state->destroyed = true; });
    }
protected:
    void run() override
    {
        if (holdTail_) { thread_local NativeTail tail; tail.control = control_; }
        control_->runEntered = true; control_->runGate.acquire();
    }
private:
    std::shared_ptr<Control> control_;
    bool holdTail_ = false;
};
struct Harness
{
    ApplicationRetirementCoordinator owner{*QCoreApplication::instance()};
    QSharedPointer<QObject> project = QSharedPointer<QObject>::create();
    RetirementProjectToken projectToken; RetirementViewToken view;
    QSharedPointer<QtThreadRetirementGroup> group;
    std::vector<std::shared_ptr<Control>> controls;
    Harness()
    {
        if (!owner.ensureProject(project, projectToken) || !owner.attachView(projectToken, view) ||
            !QtThreadRetirementGroup::attach(owner, projectToken, group)) qFatal("Cannot register own native I/O test group.");
    }
    ~Harness()
    {
        for (const auto& state : controls) { state->beforeHandleGate.release(); state->runGate.release(); state->tailGate.release(); }
        owner.abandonView(view); owner.requestApplicationRetirement();
        QElapsedTimer deadline; deadline.start();
        while (!owner.isStopped() && deadline.elapsed() < 5000) QTest::qWait(1);
        if (!owner.isStopped()) qFatal("Actual native I/O test worker exit was not proved; static teardown refused.");
    }
    ControlledThread* make(QtThreadRetirementGroup::Kind kind, std::shared_ptr<Control>& state,
        bool tail = false, bool beforeHandle = false)
    {
        state = std::make_shared<Control>(); controls.push_back(state);
        auto* task = new ControlledThread(state, tail, beforeHandle);
        // Deliberately keep the test cancel hook atomic-only while a started
        // direct slot is held; it must not depend on Qt's internal thread mutex.
        if (!group->adoptBeforeStart(task, kind, [state] { state->cancelled = true; })) {
            task->deleteLater(); return nullptr;
        }
        return task;
    }
};
}

class QtThreadRetirementTests final : public QObject
{
    Q_OBJECT
private slots:
    void nativeTlsTailMustExitBeforeProjectOwnerRelease();
    void retiringGenerationsStillOccupyOriginalReaderCeiling();
    void queuedNeverStartedJobCanRetireWithoutPretendNativeHandle();
    void startIssuedWithoutNativeHandleIsUnknownUntilAcquiredAndExited();
};

void QtThreadRetirementTests::nativeTlsTailMustExitBeforeProjectOwnerRelease()
{
#ifndef Q_OS_WIN
    QSKIP("Native handle/tail proof is Windows-only in this candidate.");
#else
    Harness h; std::shared_ptr<Control> state;
    auto* task = h.make(QtThreadRetirementGroup::Kind::Frame, state, true); QVERIFY(task);
    QVERIFY(h.group->requestStart(task)); QTRY_VERIFY_WITH_TIMEOUT(state->runEntered.load(), 2000);
    state->runGate.release(); QTRY_VERIFY_WITH_TIMEOUT(state->tailEntered.load(), 2000);
    QVERIFY(state->finishedSignal.load()); QVERIFY(!state->destroyed.load());
    QWeakPointer<QObject> project(h.project); h.project.clear();
    QSignalSpy close(&h.owner, &ApplicationRetirementCoordinator::closeReady);
    QCOMPARE(h.owner.beginViewClose(h.view, 9), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QVERIFY(!h.group->isStopped()); QVERIFY(!h.owner.isStopped()); QVERIFY(!project.isNull());
    int heartbeats = 0; QTimer pulse; pulse.setInterval(0);
    connect(&pulse, &QTimer::timeout, &h.owner, [&] { ++heartbeats; }); pulse.start();
    QTRY_VERIFY_WITH_TIMEOUT(heartbeats >= 2, 2000); QCOMPARE(close.count(), 0);
    state->tailGate.release(); QTRY_COMPARE_WITH_TIMEOUT(close.count(), 1, 2000);
    QVERIFY(state->destroyed.load()); QCOMPARE(h.group->retainedJobs(), 0);
    QVERIFY(h.owner.completeViewClose(h.view, 9)); QVERIFY(project.isNull());
#endif
}
void QtThreadRetirementTests::retiringGenerationsStillOccupyOriginalReaderCeiling()
{
#ifndef Q_OS_WIN
    QSKIP("Native handle/tail proof is Windows-only in this candidate.");
#else
    Harness h; std::shared_ptr<Control> package, oldFrame, newFrame;
    auto* first = h.make(QtThreadRetirementGroup::Kind::Package, package);
    auto* old = h.make(QtThreadRetirementGroup::Kind::Frame, oldFrame, true); QVERIFY(first && old);
    QVERIFY(h.group->requestStart(first)); QVERIFY(h.group->requestStart(old));
    QTRY_VERIFY_WITH_TIMEOUT(package->runEntered.load() && oldFrame->runEntered.load(), 2000);
    const auto previousGeneration = h.group->generation(QtThreadRetirementGroup::Kind::Frame);
    int oldPublications = 0;
    connect(old, &QThread::finished, &h.owner, [&] {
        h.group->afterNativeExit(old, [&] {
            if (h.group->generation(QtThreadRetirementGroup::Kind::Frame) == previousGeneration) ++oldPublications;
        });
    });
    h.group->retireKind(QtThreadRetirementGroup::Kind::Frame);
    auto* replacement = h.make(QtThreadRetirementGroup::Kind::Frame, newFrame); QVERIFY(replacement);
    QVERIFY(h.group->requestStart(replacement));
    QTest::qWait(40); QVERIFY(!newFrame->runEntered.load()); QCOMPARE(h.group->activeReaders(QtThreadRetirementGroup::Kind::Frame), 1);
    oldFrame->runGate.release(); QTRY_VERIFY_WITH_TIMEOUT(oldFrame->tailEntered.load(), 2000);
    QTest::qWait(40); QVERIFY(!newFrame->runEntered.load()); QVERIFY(!oldFrame->destroyed.load());
    oldFrame->tailGate.release(); QTRY_VERIFY_WITH_TIMEOUT(newFrame->runEntered.load(), 2000);
    QVERIFY(oldFrame->destroyed.load()); QCOMPARE(oldPublications, 0);
    QCOMPARE(h.group->activeReaders(QtThreadRetirementGroup::Kind::Package) + h.group->activeReaders(QtThreadRetirementGroup::Kind::Frame), 2);
#endif
}
void QtThreadRetirementTests::queuedNeverStartedJobCanRetireWithoutPretendNativeHandle()
{
#ifndef Q_OS_WIN
    QSKIP("Native handle/tail proof is Windows-only in this candidate.");
#else
    Harness h; std::shared_ptr<Control> package, frame, queued;
    auto* first = h.make(QtThreadRetirementGroup::Kind::Package, package);
    auto* second = h.make(QtThreadRetirementGroup::Kind::Frame, frame);
    auto* pending = h.make(QtThreadRetirementGroup::Kind::Frame, queued); QVERIFY(first && second && pending);
    QVERIFY(h.group->requestStart(first)); QVERIFY(h.group->requestStart(second)); QVERIFY(h.group->requestStart(pending));
    QTRY_VERIFY_WITH_TIMEOUT(package->runEntered.load() && frame->runEntered.load(), 2000);
    QVERIFY(!h.group->hasStarted(pending)); QVERIFY(!queued->runEntered.load());
    h.group->releaseAfterExit(pending); QTRY_VERIFY_WITH_TIMEOUT(queued->destroyed.load(), 2000);
    QCOMPARE(h.group->retainedJobs(), 2); QVERIFY(!h.owner.isStopped());
#endif
}
void QtThreadRetirementTests::startIssuedWithoutNativeHandleIsUnknownUntilAcquiredAndExited()
{
#ifndef Q_OS_WIN
    QSKIP("Native handle/tail proof is Windows-only in this candidate.");
#else
    Harness h; std::shared_ptr<Control> state;
    auto* task = h.make(QtThreadRetirementGroup::Kind::Grid, state, false, true); QVERIFY(task);
    QVERIFY(h.group->requestStart(task)); QTRY_VERIFY_WITH_TIMEOUT(state->beforeHandle.load(), 2000);
    QVERIFY(h.group->hasStarted(task)); QVERIFY(!state->runEntered.load());
    QCOMPARE(h.owner.beginViewClose(h.view, 1), ApplicationRetirementCoordinator::CloseDisposition::Waiting);
    QVERIFY(state->cancelled.load());
    QTest::qWait(40); QVERIFY(!h.group->isStopped()); QVERIFY(!state->destroyed.load());
    state->beforeHandleGate.release(); state->runGate.release();
    QTRY_VERIFY_WITH_TIMEOUT(h.group->isStopped(), 2000); QVERIFY(state->destroyed.load());
    QVERIFY(h.owner.completeViewClose(h.view, 1));
#endif
}

QTEST_GUILESS_MAIN(QtThreadRetirementTests)
#include "QtThreadRetirementTests.moc"
