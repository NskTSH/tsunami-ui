#pragma once

#include "RunnerProcessControl.h"

#include <QString>

#include <memory>

struct RunDispatchClaimResult;

// Cross-process, crash-recoverable claim for the lightweight config/launch
// phase of one queued request. The heavy runner still owns HostRunLease.
class RunDispatchClaim final
{
public:
    ~RunDispatchClaim();
    RunDispatchClaim(const RunDispatchClaim&) = delete;
    RunDispatchClaim& operator=(const RunDispatchClaim&) = delete;
    RunDispatchClaim(RunDispatchClaim&&) = delete;
    RunDispatchClaim& operator=(RunDispatchClaim&&) = delete;

    const RunnerProcessIdentity& identity() const { return identity_; }

private:
    friend struct RunDispatchClaimResult;
    friend RunDispatchClaimResult AcquireRunDispatchClaim(
        const QString&, const QString&, const QString&, const QString&);
    RunDispatchClaim(QString leasePath,
                     QString controlPath,
                     QByteArray contents,
                     RunnerProcessIdentity identity,
                     void* nativeHandle);

    QString leasePath_;
    QString controlPath_;
    QByteArray contents_;
    RunnerProcessIdentity identity_;
    void* nativeHandle_ = nullptr;
};

struct RunDispatchClaimResult
{
    std::unique_ptr<RunDispatchClaim> claim;
    QString code;
    QString error;

    bool succeeded() const { return claim != nullptr; }
};

RunDispatchClaimResult AcquireRunDispatchClaim(
    const QString& leasePath,
    const QString& controlPath,
    const QString& runId,
    const QString& dispatcherExecutable);
