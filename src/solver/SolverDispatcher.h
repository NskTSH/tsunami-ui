#pragma once

#include "model/SolverDispatcherIndex.h"
#include <functional>
#include <memory>
#include <mutex>

class QLockFile;
struct SolverRunOptions;

// Native ownership is private to the application, never part of the solver ABI.
class SolverDispatcherLease final
{
public:
    ~SolverDispatcherLease();
    SolverDispatcherLease(const SolverDispatcherLease&) = delete;
    SolverDispatcherLease& operator=(const SolverDispatcherLease&) = delete;
private:
    friend class SolverDispatcher;
    friend class SolverDispatchAttempt;
    SolverDispatcherLease(QString root, std::unique_ptr<QLockFile> lock);
    void release();
    void retainForProcessLifetime();
    QString root_;
    std::unique_ptr<QLockFile> lock_;
    std::mutex mutex_;
    bool attemptCreated_ = false;
};

class SolverDispatchAttempt final
{
public:
    using Finalizer = std::function<bool(QString*)>;
    ~SolverDispatchAttempt();
    const SolverDispatcherRecord& record() const { return record_; }
    bool bindHost(const RunnerProcessIdentity& host, QString* error = nullptr);
    bool finish(QString* error = nullptr, const Finalizer& beforeRelease = {});
    bool revokeBeforeStart(QString* error = nullptr, const Finalizer& beforeRelease = {});
private:
    friend class SolverDispatcher;
    SolverDispatcherRecord record_;
    std::shared_ptr<SolverDispatcherLease> lease_;
    std::optional<RunnerProcessIdentity> observedHost_;
    Finalizer abandonBeforeHost_;
    std::mutex lifecycleMutex_;
};

// Filesystem operations below belong on application workers; bindOptions only
// copies immutable bindings. History workers use SolverDispatcherIndex only.
// Inspect/capability children do not consume the solve slot.
class SolverDispatcher final
{
public:
    static std::shared_ptr<SolverDispatcherLease> acquire(const QString& applicationRoot,
        QString* error = nullptr);
    static std::shared_ptr<SolverDispatchAttempt> create(
        const std::shared_ptr<SolverDispatcherLease>& lease, const SolverRunOptions& options,
        const QJsonObject& queueOrigin = {}, const SolverDispatchAttempt::Finalizer& abandonBeforeHost = {},
        QString* error = nullptr);
    static std::shared_ptr<SolverDispatchAttempt> claimImmediate(SolverRunOptions& options,
        QString* error = nullptr);
    static void bindOptions(SolverRunOptions& options,
        const std::shared_ptr<SolverDispatchAttempt>& attempt);
    static bool recoverAbandoned(const QString& directory, QString* error = nullptr);
    static bool verifyAdmission(const SolverRunOptions& options,
        const RunnerProcessIdentity& parent, QString* error = nullptr);
    static bool validateExecutionAdmission(const SolverRunOptions& options,
        QString* error = nullptr);
};
