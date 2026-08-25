#pragma once

#include <QString>

#include <optional>

struct RunnerProcessIdentity
{
    quint64 processId = 0;
    quint64 processStartToken = 0;
    QString executablePath;

    bool isValid() const {
        return processId != 0 && processStartToken != 0 &&
            !executablePath.isEmpty();
    }
};

struct RunnerControlLoadResult
{
    std::optional<RunnerProcessIdentity> identity;
    QString error;

    bool isValid() const { return identity.has_value(); }
};

// Authenticates the ephemeral runner-control record against the operating
// system's live process table. PID alone is never sufficient because it can be
// reused; every operation rechecks creation identity and executable path.
class RunnerProcessControl
{
public:
    static RunnerControlLoadResult loadAndVerify(
        const QString& controlFile,
        const QString& expectedRunId,
        const QString& expectedExecutable,
        const QString& expectedRole = QStringLiteral("runner"));

    static std::optional<RunnerProcessIdentity> inspectProcess(
        quint64 processId,
        const QString& expectedExecutable,
        QString* error = nullptr);
    static bool isAlive(const RunnerProcessIdentity& identity);
    static bool waitForFinished(
        const RunnerProcessIdentity& identity,
        int timeoutMilliseconds);
    static bool terminate(
        const RunnerProcessIdentity& identity,
        quint32 exitCode,
        QString* error = nullptr);
};
