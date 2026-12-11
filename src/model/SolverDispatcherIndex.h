#pragma once

#include "RunnerProcessControl.h"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <optional>

// Ownership metadata only. Numerical input and result lineage remain in the
// queue and ordinary solver journals; this record never loads a provider.
struct SolverDispatcherRecord
{
    QString runId, directory, intentSha256, state, error;
    QDateTime createdAtUtc;
    QJsonObject intent, hostReceipt, admission, revocation;
    std::optional<RunnerProcessIdentity> dispatcher, host;
    bool valid = false;
    bool unsupportedVersion = false;
    bool needsRecovery = false;
};

struct SolverDispatcherScan
{
    QList<SolverDispatcherRecord> records;
    // Accounting includes regular files encountered before a partial failure.
    qint64 metadataBytes = 0;
    qsizetype fileEntries = 0;
    // An incomplete result is never sufficient to admit another solve.
    bool complete = true;
    QString error;
};

class SolverDispatcherIndex final
{
public:
    enum class ScanPurpose { Admission, NewAttempt, History };

    static constexpr qint64 MaximumMetadataBytes = 1024 * 1024;
    static constexpr qsizetype MaximumEntries = 4096;
    static constexpr qint64 MaximumScanBytes = 64 * 1024 * 1024;

    static bool entryPath(const QString& directory);
    static SolverDispatcherRecord readSummary(const QString& directory);
    static SolverDispatcherScan scan(const QString& applicationRoot,
                                    ScanPurpose purpose = ScanPurpose::Admission);
};
