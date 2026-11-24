#pragma once

#include <QDateTime>
#include <QList>
#include <QString>

#include "RunnerProcessControl.h"
#include "RunRequest.h"
#include "RunTelemetry.h"
#include "SolverRunStore.h"
#include "SolverRunQueueIndex.h"
#include "SolverDispatcherIndex.h"
#include "LoadControl.h"

enum class RunCatalogSourceKind { CommandLine, SolverLibrary };

enum class RunCatalogState {
    Queued,
    Preparing,
    Active,
    Cancelling,
    Completed,
    Failed,
    Cancelled,
    Interrupted,
    UnsupportedVersion,
    Corrupt
};

struct RunCatalogEntry
{
    RunCatalogSourceKind sourceKind = RunCatalogSourceKind::CommandLine;
    bool ownershipConflict = false;
    QString runId;
    QString requestDirectory;
    QString packageDirectory;
    QString terminalStatus;
    QString terminalCode;
    QString error;
    QString telemetryError;
    QDateTime updatedAtUtc;
    std::optional<RunnerProcessIdentity> runnerProcess;
    std::optional<RunnerProcessIdentity> dispatcherProcess;
    std::optional<RunRequest> request;
    std::optional<RunTelemetry> telemetry;
    std::optional<SolverRunRecord> solverJob;
    std::optional<SolverQueuedRunRecord> solverQueue;
    std::optional<SolverDispatcherRecord> dispatcherAttempt;
    RunCatalogState state = RunCatalogState::Queued;
    QString selectionKey() const;
};

class RunCatalog
{
public:
    static QList<RunCatalogEntry> scan(const QString& applicationDataDirectory,
        QString* error = nullptr, const LoadControl& control = {});
    static QString stateText(RunCatalogState state);
};
