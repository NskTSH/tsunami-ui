#pragma once

#include "RunnerProcessControl.h"
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <optional>

struct SolverQueuedRunRecord
{
    QString runId, directory, state, error, requestSha256, readySha256;
    QDateTime createdAtUtc;
    QJsonObject request, ready, dispatch, outcome;
    std::optional<RunnerProcessIdentity> creator, dispatcher;
    bool valid = false, needsRecovery = false, unsupportedVersion = false;
};

// Metadata admission only: bounded canonical JSON, paths and process identity.
// No provider inspection, native arrays, input archive mounts or dispatch.
class SolverRunQueueIndex final
{
public:
    static constexpr qint64 MaximumMetadataBytes = 1024 * 1024;
    static constexpr qsizetype MaximumEntries = 4096;
    static constexpr qint64 MaximumScanBytes = 64 * 1024 * 1024;
    static SolverQueuedRunRecord readSummary(const QString& directory);
    static QList<SolverQueuedRunRecord> scan(const QString& applicationRoot);
    static bool completedExecutionBound(const SolverQueuedRunRecord& record);
};
