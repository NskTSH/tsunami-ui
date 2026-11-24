#pragma once

#include "solver/SolverRunJob.h"
#include "SolverRunQueueIndex.h"
#include "ProjectStorage.h"
#include "solver/SolverDispatcher.h"
#include <QDateTime>
#include <QJsonObject>
#include <memory>
#include <mutex>

class SolverQueueDispatch final
{
public:
    const SolverRunOptions& options() const { return options_; }
    const SolverQueuedRunRecord& record() const { return record_; }
    // A premature finish fails without giving up the global slot. Only the
    // exact host observed at startup being proven exited permits its release.
    bool finish(QString* error = nullptr);
    bool cancelBeforeStart(QString* error = nullptr);
    bool bindHost(const RunnerProcessIdentity& host, QString* error = nullptr);
private:
    friend class SolverRunQueue;
    SolverRunOptions options_;
    SolverQueuedRunRecord record_;
    ProjectStorageDocument inputs_;
    std::shared_ptr<SolverDispatchAttempt> attempt_;
};

// All filesystem methods run on application workers. Metadata-only index
// scans and project opening never inspect/load a provider. Queue
// progress uses immutable one-time receipts; normal execution keeps the
// existing SolverRunStore journal and result contract unchanged.
class SolverRunQueue final
{
public:
    static constexpr qint64 MaximumMetadataBytes = SolverRunQueueIndex::MaximumMetadataBytes;
    static constexpr qsizetype MaximumEntries = SolverRunQueueIndex::MaximumEntries;
    static bool prepare(const SolverRunOptions& options, SolverQueuedRunRecord& output,
                        QString* error = nullptr, const LoadControl& control = {});
    static SolverQueuedRunRecord readSummary(const QString& directory);
    static QList<SolverQueuedRunRecord> scan(const QString& applicationRoot);
    static bool cancelQueued(const QString& directory, QString* error = nullptr);
    static std::shared_ptr<SolverDispatcherLease> acquireDispatcher(
        const QString& applicationRoot, QString* error = nullptr);
    static std::shared_ptr<SolverQueueDispatch> claimNext(const QString& applicationRoot,
        QString* error = nullptr, const LoadControl& control = {});
    static bool recoverAbandoned(const QString& directory, QString* error = nullptr);
    static bool restoreInputs(const QString& directory, ProjectStorageDocument& output,
                              QString* error = nullptr, const LoadControl& control = {});
    static bool verifyDispatch(const SolverRunOptions& options, const RunnerProcessIdentity& parent,
                               QString* error = nullptr);
};
