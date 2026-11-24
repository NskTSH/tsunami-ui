#pragma once

#include "model/ApplicationRetirementCoordinator.h"
#include "model/Project.h"
#include "model/ProjectRasterRuntime.h"
#include "model/QtThreadRetirementGroup.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QHash>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QtTest>
#include <functional>
#include <memory>
#include <utility>

// One ordinary fixture member, lazily created for the current test only. The
// fixture's cleanup() runs after automatic windows/widgets leave their scopes,
// including QTest early returns. It observes real native retirement; it never
// rewrites a stop flag or requests application quit. No Widgets linkage is required.
class ProjectRetirementTestOwner
{
public:
    static constexpr int CleanupTimeoutMs = 15000;

    struct ApplicationHooks { std::function<void()> beforeCreate, afterDestroy; };
    explicit ProjectRetirementTestOwner(ApplicationHooks hooks = {}) : hooks_(std::move(hooks)) {}
    ProjectRetirementTestOwner(const ProjectRetirementTestOwner&) = delete;
    ProjectRetirementTestOwner& operator=(const ProjectRetirementTestOwner&) = delete;
    ~ProjectRetirementTestOwner() { finishOrFail(__FILE__, __LINE__); }

    ApplicationRetirementCoordinator* coordinator()
    {
        if (!coordinator_) {
            auto* application = QCoreApplication::instance();
            if (!application) qFatal("Project retirement tests need their real QCoreApplication owner.");
            if (hooks_.beforeCreate) hooks_.beforeCreate();
            faults_.clear(); readyCount_ = 0;
            coordinator_ = std::make_unique<ApplicationRetirementCoordinator>(*application);
            QObject::connect(coordinator_.get(), &ApplicationRetirementCoordinator::retirementFault,
                coordinator_.get(), [this](const QString& diagnostic) { faults_.append(diagnostic); });
            QObject::connect(coordinator_.get(), &ApplicationRetirementCoordinator::readyToQuit,
                coordinator_.get(), [this] { ++readyCount_; });
        }
        return coordinator_.get();
    }

    // Standalone inspector tests still need the same strong Project owner and
    // the real native raster/I/O participants installed by production windows.
    // A private view token models this test's live inspector ownership, and is
    // abandoned before final retirement only after its widgets are destroyed.
    bool installProject(const QSharedPointer<Project>& project, QString* error)
    {
        if (ownedViews_.contains(project.data())) return true;
        auto* owner = coordinator();
        RetirementProjectToken token;
        RetirementViewToken view;
        QSharedPointer<ProjectRasterRuntime> raster;
        QSharedPointer<QtThreadRetirementGroup> io;
        if (!owner->ensureProject(project.staticCast<QObject>(), token, error) ||
            !owner->attachView(token, view, error)) return false;
        if (!ProjectRasterRuntime::ensureRuntime(*owner, token, raster, error) ||
            !QtThreadRetirementGroup::attach(*owner, token, io, error) ||
            !project->installRuntimeOwners(raster, io, error)) {
            owner->abandonView(view);
            return false;
        }
        ownedViews_.insert(project.data(), view);
        return true;
    }

    bool releaseProject(Project* project)
    {
        const auto found = ownedViews_.find(project);
        if (!coordinator_ || found == ownedViews_.end()) return false;
        const auto view = found.value();
        ownedViews_.erase(found);
        coordinator_->abandonView(view);
        return true;
    }

    // Keep the frozen GUI test API as aliases to the same real ownership.
    bool installInspectorProject(const QSharedPointer<Project>& project, QString* error)
    { return installProject(project, error); }
    bool releaseInspectorProject(Project* project) { return releaseProject(project); }

    // Some existing tests remove owned files immediately after resetting their
    // last window. Drain only already-retiring Projects, while a second live
    // Project/window can keep its admission open in the same test.
    bool drainRetired(QString* error)
    {
        if (!coordinator_) return true;
        return waitUntil([this] { return !coordinator_->hasPendingRetirement(); },
            QStringLiteral("Retired UI Projects did not prove native stop within 15 seconds."), error);
    }

    bool finish(QString* error)
    {
        if (!coordinator_) return true;
        for (const auto& view : std::as_const(ownedViews_)) coordinator_->abandonView(view);
        ownedViews_.clear();
        coordinator_->requestApplicationRetirement();
        const auto stopped = [this] {
            return coordinator_->applicationRetirementRequested() && coordinator_->isStopped() && readyCount_ > 0;
        };
        if (!waitUntil(stopped,
                QStringLiteral("UI test cleanup did not prove application/native retirement within 15 seconds."), error))
            return false; // Keep all real owners alive. Caller fails this test process.
        const bool passed = faults_.isEmpty() && readyCount_ == 1;
        if (!passed && error)
            *error = QStringLiteral("Retirement proof fault(s): %1; readyToQuit count=%2.")
                .arg(faults_.join(QLatin1Char('\n'))).arg(readyCount_);
        coordinator_.reset();
        if (hooks_.afterDestroy) hooks_.afterDestroy();
        return passed;
    }

    void finishOrFail(const char* file, int line)
    {
        QString error;
        if (finish(&error)) return;
        QTest::qFail(qPrintable(error), file, line);
        if (coordinator_)
            qFatal("Unproven UI retirement: retaining running owners; refusing unsafe test continuation: %s", qPrintable(error));
    }

private:
    bool waitUntil(const std::function<bool()>& predicate, const QString& timeoutDiagnostic, QString* error)
    {
        if (predicate()) return true;
        QEventLoop loop;
        QTimer tick, deadline;
        tick.setInterval(ApplicationRetirementCoordinator::PollIntervalMs);
        deadline.setSingleShot(true);
        bool expired = false;
        QObject::connect(&tick, &QTimer::timeout, &loop, [&] { if (predicate()) loop.quit(); });
        QObject::connect(&deadline, &QTimer::timeout, &loop, [&] { expired = true; loop.quit(); });
        tick.start(); deadline.start(CleanupTimeoutMs);
        loop.exec(QEventLoop::AllEvents);
        if (!expired && predicate()) return true;
        if (error) *error = timeoutDiagnostic + (faults_.isEmpty() ? QString{} : QLatin1Char('\n') + faults_.join(QLatin1Char('\n')));
        return false;
    }

    std::unique_ptr<ApplicationRetirementCoordinator> coordinator_;
    QHash<Project*, RetirementViewToken> ownedViews_; // Identity keys only.
    QStringList faults_;
    int readyCount_ = 0;
    ApplicationHooks hooks_;
};

