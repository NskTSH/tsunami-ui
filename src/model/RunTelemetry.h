#pragma once

#include "VersionedDocumentAdmission.h"

#include <QDateTime>
#include <QString>

#include <optional>

// Strict reader for the simulator-owned operational telemetry sidecar. This
// data may drive progress displays, but never replaces the terminal manifest
// as the authoritative run outcome or artifact ledger.
class RunTelemetry
{
public:
    static RunTelemetry load(const QString& path, const QString& expectedRunId);

    bool isValid() const { return error_.isEmpty(); }
    VersionedDocumentAdmission admission() const { return admission_; }
    QString error() const { return error_; }
    QString runId() const { return runId_; }
    quint64 sequence() const { return sequence_; }
    QString phase() const { return phase_; }
    std::optional<quint32> progressBasisPoints() const { return progressBasisPoints_; }
    std::optional<quint64> etaMilliseconds() const { return etaMilliseconds_; }
    quint64 elapsedMilliseconds() const { return elapsedMilliseconds_; }
    quint64 workingSetBytes() const { return workingSetBytes_; }
    quint64 peakWorkingSetBytes() const { return peakWorkingSetBytes_; }
    quint64 stagingBytes() const { return stagingBytes_; }
    quint64 lastCheckpointStep() const { return lastCheckpointStep_; }
    std::optional<double> maxCflObserved() const { return maxCflObserved_; }
    QString health() const { return health_; }
    QString terminalStatus() const { return terminalStatus_; }
    QString terminalCode() const { return terminalCode_; }
    QDateTime updatedAtUtc() const { return updatedAtUtc_; }

private:
    VersionedDocumentAdmission admission_ =
        VersionedDocumentAdmission::Corrupt;
    QString error_;
    QString runId_;
    quint64 sequence_ = 0;
    QString phase_;
    std::optional<quint32> progressBasisPoints_;
    std::optional<quint64> etaMilliseconds_;
    quint64 elapsedMilliseconds_ = 0;
    quint64 workingSetBytes_ = 0;
    quint64 peakWorkingSetBytes_ = 0;
    quint64 stagingBytes_ = 0;
    quint64 lastCheckpointStep_ = 0;
    std::optional<double> maxCflObserved_;
    QString health_;
    QString terminalStatus_;
    QString terminalCode_;
    QDateTime updatedAtUtc_;
};
