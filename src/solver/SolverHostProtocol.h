#pragma once

#include "SolverRunJob.h"
#include "model/RunnerProcessControl.h"
#include "nsktsh_solver_api_v3.h"
#include <functional>

struct SolverHostInspection {
    QString id, version, displayName;
    quint64 capabilities = 0;
    quint32 abiVersion = 0;
    quint32 gaugeEvaluationMethod = 0;
    quint64 nativeBasisMask = 0;
    quint64 rasterQuantityMask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
};

struct SolverHostRequest {
    QString token, operation, libraryPath;
    RunnerProcessIdentity parent;
    SolverRunOptions options;
};

struct SolverHostProcessResult {
    bool started = false, timedOut = false, cancelled = false, protocolFailed = false;
    bool crashed = false;
    quint64 processId = 0;
    std::optional<RunnerProcessIdentity> childIdentity;
    QString error;
    QJsonObject finalPayload;
};

// Application-private control protocol. Numeric arrays still cross only the
// public solver ABI inside the host, never a project/HDF5 protocol to the DLL.
class SolverHostProtocol final {
public:
    static constexpr qint64 MaximumRequestBytes = 8 * 1024 * 1024;
    static constexpr qint64 MaximumLineBytes = 64 * 1024;
    static QString defaultHostPath();
    static bool readRequest(const QString& path, const QString& token,
                            SolverHostRequest& output, QString* error = nullptr);
    static QByteArray message(const QString& token, quint64 sequence,
                              const QString& kind, const QJsonObject& payload);
    static SolverHostProcessResult execute(const SolverRunOptions& options,
        const std::function<bool()>& cancelled,
        const std::function<void(bool timedOut)>& requestStop,
        const std::function<void(quint64, quint64, double)>& progress,
        const std::function<void(const QString&)>& log,
        const std::function<void(const RunnerProcessIdentity&)>& hostStarted = {});
    static std::optional<SolverHostInspection> inspect(const QString& libraryPath,
        QString* error = nullptr, int timeoutMilliseconds = 5000,
        const QString& hostExecutablePath = {},
        const std::function<bool()>& cancelled = {});
};
