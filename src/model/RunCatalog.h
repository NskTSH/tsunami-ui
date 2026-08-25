#pragma once

#include <QDateTime>
#include <QList>
#include <QString>

#include "RunnerProcessControl.h"
#include "RunRequest.h"
#include "RunTelemetry.h"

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
    RunCatalogState state = RunCatalogState::Queued;
};

class RunCatalog
{
public:
    static QList<RunCatalogEntry> scan(const QString& applicationDataDirectory);
    static QString stateText(RunCatalogState state);
};
