#include "RunnerProcessControl.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QThread>

#include <limits>
#include <memory>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#endif

namespace {

constexpr qint64 MaximumControlBytes = 4096;

QString NormalPath(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool SameExecutable(const QString& left, const QString& right)
{
#ifdef Q_OS_WIN
    return NormalPath(left).compare(NormalPath(right), Qt::CaseInsensitive) == 0;
#else
    return NormalPath(left) == NormalPath(right);
#endif
}

std::optional<quint64> ExactUnsigned(const QByteArray& bytes)
{
    if (bytes.isEmpty() || (bytes.size() > 1 && bytes.front() == '0'))
        return std::nullopt;
    bool ok = false;
    const quint64 value = bytes.toULongLong(&ok, 10);
    if (!ok || QByteArray::number(value) != bytes)
        return std::nullopt;
    return value;
}

#ifdef Q_OS_WIN

struct HandleCloser
{
    void operator()(void* handle) const {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
            CloseHandle(static_cast<HANDLE>(handle));
    }
};

using UniqueHandle = std::unique_ptr<void, HandleCloser>;

UniqueHandle OpenVerifiedProcess(
    const RunnerProcessIdentity& expected,
    const DWORD extraAccess,
    QString* error)
{
    if (!expected.isValid() ||
        expected.processId > static_cast<quint64>(std::numeric_limits<DWORD>::max())) {
        if (error) *error = QStringLiteral("runner process identity is invalid");
        return {};
    }
    UniqueHandle handle(OpenProcess(
        PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | extraAccess,
        FALSE, static_cast<DWORD>(expected.processId)));
    if (!handle) {
        if (error) *error = QStringLiteral("runner process is not accessible");
        return {};
    }
    if (WaitForSingleObject(static_cast<HANDLE>(handle.get()), 0) != WAIT_TIMEOUT) {
        if (error) *error = QStringLiteral("runner process has exited");
        return {};
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(
            static_cast<HANDLE>(handle.get()), &created, &exited, &kernel, &user) == FALSE) {
        if (error) *error = QStringLiteral("runner creation identity is unavailable");
        return {};
    }
    ULARGE_INTEGER start{};
    start.LowPart = created.dwLowDateTime;
    start.HighPart = created.dwHighDateTime;
    if (start.QuadPart != expected.processStartToken) {
        if (error) *error = QStringLiteral("runner PID was reused by another process");
        return {};
    }
    std::wstring path(32768U, L'\0');
    DWORD pathSize = static_cast<DWORD>(path.size());
    if (QueryFullProcessImageNameW(
            static_cast<HANDLE>(handle.get()), 0, path.data(), &pathSize) == FALSE ||
        pathSize == 0U ||
        !SameExecutable(QString::fromWCharArray(path.data(), static_cast<qsizetype>(pathSize)),
                        expected.executablePath)) {
        if (error) *error = QStringLiteral("runner executable identity does not match request");
        return {};
    }
    return handle;
}

#elif defined(Q_OS_LINUX)

std::optional<quint64> LinuxStartToken(const quint64 processId)
{
    QFile statFile(QStringLiteral("/proc/%1/stat").arg(processId));
    if (!statFile.open(QIODevice::ReadOnly) || statFile.size() > 1024 * 1024)
        return std::nullopt;
    const QByteArray stat = statFile.readAll();
    const qsizetype close = stat.lastIndexOf(')');
    if (close < 0 || close + 2 >= stat.size())
        return std::nullopt;
    const QList<QByteArray> fields = stat.mid(close + 2).split(' ');
    QList<QByteArray> compact;
    for (const QByteArray& field : fields) {
        if (!field.isEmpty()) compact.append(field);
    }
    // The slice starts at proc stat field 3; process start time is field 22.
    return compact.size() > 19 ? ExactUnsigned(compact.at(19)) : std::nullopt;
}

#endif

} // namespace

RunnerControlLoadResult RunnerProcessControl::loadAndVerify(
    const QString& controlFile,
    const QString& expectedRunId,
    const QString& expectedExecutable,
    const QString& expectedRole)
{
    RunnerControlLoadResult result;
    static const QRegularExpression runIdPattern(
        QStringLiteral("^[a-z0-9][a-z0-9._-]{0,47}$"));
    const QFileInfo controlInfo(controlFile);
    const QFileInfo executableInfo(expectedExecutable);
    if (!runIdPattern.match(expectedRunId).hasMatch() ||
        (expectedRole != QStringLiteral("runner") &&
         expectedRole != QStringLiteral("dispatcher")) ||
        !controlInfo.isAbsolute() || !controlInfo.exists() ||
        !controlInfo.isFile() || controlInfo.isSymLink() ||
        controlInfo.size() <= 0 || controlInfo.size() > MaximumControlBytes ||
        !executableInfo.isAbsolute() || !executableInfo.exists() ||
        !executableInfo.isFile() || executableInfo.isSymLink()) {
        result.error = QStringLiteral("runner control inputs are missing, unsafe, or invalid");
        return result;
    }
    QFile file(controlInfo.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = file.errorString();
        return result;
    }
    const QByteArray bytes = file.read(MaximumControlBytes + 1);
    if (bytes.contains('\r') || !bytes.endsWith('\n')) {
        result.error = QStringLiteral("runner control framing is invalid");
        return result;
    }
    const QList<QByteArray> lines = bytes.split('\n');
    if (lines.size() != 7 || !lines.back().isEmpty() ||
        lines.at(0) != "NSKTSH-PROCESS-CONTROL-V1" ||
        lines.at(1) != "schema_version=1" ||
        lines.at(2) != QByteArray("role=") + expectedRole.toLatin1() ||
        !lines.at(3).startsWith("run_id=") ||
        !lines.at(4).startsWith("process_id=") ||
        !lines.at(5).startsWith("process_start_token=")) {
        result.error = QStringLiteral("runner control contract is invalid");
        return result;
    }
    const QString runId = QString::fromLatin1(lines.at(3).mid(7));
    const auto processId = ExactUnsigned(lines.at(4).mid(11));
    const auto startToken = ExactUnsigned(lines.at(5).mid(20));
    if (runId != expectedRunId || !processId || *processId == 0 ||
        !startToken || *startToken == 0) {
        result.error = QStringLiteral("runner control identity does not match request");
        return result;
    }
    QString inspectError;
    const auto live = inspectProcess(*processId, expectedExecutable, &inspectError);
    if (!live || live->processStartToken != *startToken) {
        result.error = live
            ? QStringLiteral("runner control creation token is stale")
            : inspectError;
        return result;
    }
    result.identity = live;
    return result;
}

std::optional<RunnerProcessIdentity> RunnerProcessControl::inspectProcess(
    const quint64 processId,
    const QString& expectedExecutable,
    QString* error)
{
#ifdef Q_OS_WIN
    if (processId == 0 ||
        processId > static_cast<quint64>(std::numeric_limits<DWORD>::max())) {
        if (error) *error = QStringLiteral("runner PID is out of range");
        return std::nullopt;
    }
    RunnerProcessIdentity probe{processId, 1U, NormalPath(expectedExecutable)};
    UniqueHandle handle(OpenProcess(
        PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
        FALSE, static_cast<DWORD>(processId)));
    if (!handle ||
        WaitForSingleObject(static_cast<HANDLE>(handle.get()), 0) != WAIT_TIMEOUT) {
        if (error) *error = QStringLiteral("runner process is not alive");
        return std::nullopt;
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(
            static_cast<HANDLE>(handle.get()), &created, &exited, &kernel, &user) == FALSE) {
        if (error) *error = QStringLiteral("runner creation identity is unavailable");
        return std::nullopt;
    }
    ULARGE_INTEGER start{};
    start.LowPart = created.dwLowDateTime;
    start.HighPart = created.dwHighDateTime;
    probe.processStartToken = start.QuadPart;
    std::wstring path(32768U, L'\0');
    DWORD pathSize = static_cast<DWORD>(path.size());
    if (QueryFullProcessImageNameW(
            static_cast<HANDLE>(handle.get()), 0, path.data(), &pathSize) == FALSE ||
        pathSize == 0U ||
        !SameExecutable(QString::fromWCharArray(path.data(), static_cast<qsizetype>(pathSize)),
                        probe.executablePath)) {
        if (error) *error = QStringLiteral("runner executable identity does not match request");
        return std::nullopt;
    }
    return probe;
#elif defined(Q_OS_LINUX)
    if (processId == 0 ||
        processId > static_cast<quint64>(std::numeric_limits<pid_t>::max())) {
        if (error) *error = QStringLiteral("runner PID is out of range");
        return std::nullopt;
    }
    errno = 0;
    if (kill(static_cast<pid_t>(processId), 0) != 0 && errno != EPERM) {
        if (error) *error = QStringLiteral("runner process is not alive");
        return std::nullopt;
    }
    const QString actual = QFileInfo(
        QStringLiteral("/proc/%1/exe").arg(processId)).symLinkTarget();
    const auto token = LinuxStartToken(processId);
    if (actual.isEmpty() || !SameExecutable(actual, expectedExecutable) || !token) {
        if (error) *error = QStringLiteral("runner process identity does not match request");
        return std::nullopt;
    }
    return RunnerProcessIdentity{processId, *token, NormalPath(expectedExecutable)};
#else
    Q_UNUSED(processId)
    Q_UNUSED(expectedExecutable)
    if (error) *error = QStringLiteral("runner reattachment is unsupported on this platform");
    return std::nullopt;
#endif
}

bool RunnerProcessControl::isAlive(const RunnerProcessIdentity& identity)
{
#ifdef Q_OS_WIN
    return static_cast<bool>(OpenVerifiedProcess(identity, 0, nullptr));
#else
    const auto inspected = inspectProcess(identity.processId, identity.executablePath);
    return inspected && inspected->processStartToken == identity.processStartToken;
#endif
}

bool RunnerProcessControl::waitForFinished(
    const RunnerProcessIdentity& identity,
    const int timeoutMilliseconds)
{
    if (timeoutMilliseconds < 0) return false;
#ifdef Q_OS_WIN
    auto handle = OpenVerifiedProcess(identity, 0, nullptr);
    if (!handle) return true;
    const DWORD timeout = static_cast<DWORD>(timeoutMilliseconds);
    return WaitForSingleObject(static_cast<HANDLE>(handle.get()), timeout) == WAIT_OBJECT_0;
#else
    QElapsedTimer timer;
    timer.start();
    while (isAlive(identity)) {
        if (timer.elapsed() >= timeoutMilliseconds) return false;
        QThread::msleep(25);
    }
    return true;
#endif
}

bool RunnerProcessControl::terminate(
    const RunnerProcessIdentity& identity,
    const quint32 exitCode,
    QString* error)
{
#ifdef Q_OS_WIN
    auto handle = OpenVerifiedProcess(identity, PROCESS_TERMINATE, error);
    if (!handle) return false;
    if (TerminateProcess(static_cast<HANDLE>(handle.get()), exitCode) == FALSE) {
        if (error) *error = QStringLiteral("runner process termination failed");
        return false;
    }
    return true;
#elif defined(Q_OS_LINUX)
    if (!isAlive(identity)) return true;
    if (kill(static_cast<pid_t>(identity.processId), SIGKILL) != 0) {
        if (error) *error = QStringLiteral("runner process termination failed");
        return false;
    }
    Q_UNUSED(exitCode)
    return true;
#else
    Q_UNUSED(identity)
    Q_UNUSED(exitCode)
    if (error) *error = QStringLiteral("runner termination is unsupported on this platform");
    return false;
#endif
}
