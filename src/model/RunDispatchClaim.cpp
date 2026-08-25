#include "RunDispatchClaim.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace {

constexpr qint64 MaximumControlBytes = 4096;

void ReleaseLease(void* handle, const QString& leasePath)
{
#ifdef Q_OS_WIN
    Q_UNUSED(leasePath)
    if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
        CloseHandle(static_cast<HANDLE>(handle));
#else
    if (handle != nullptr) {
        const int descriptor = static_cast<int>(reinterpret_cast<qintptr>(handle)) - 1;
        flock(descriptor, LOCK_UN);
        close(descriptor);
        QFile::remove(leasePath);
    }
#endif
}

void* AcquireLease(const QString& path, QString* error)
{
    const QFileInfo info(path);
    if (!info.isAbsolute() || !info.absoluteDir().exists() ||
        info.absoluteDir().isRoot()) {
        if (error) *error = QStringLiteral("dispatch lease path is invalid");
        return nullptr;
    }
#ifdef Q_OS_WIN
    const HANDLE handle = CreateFileW(
        reinterpret_cast<LPCWSTR>(path.utf16()),
        GENERIC_READ | GENERIC_WRITE | DELETE,
        0, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        if (error) *error = QStringLiteral("dispatch lease is owned by another UI");
        return nullptr;
    }
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    if (GetFileInformationByHandleEx(
            handle, FileAttributeTagInfo, &attributes, sizeof(attributes)) == FALSE ||
        (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U) {
        CloseHandle(handle);
        if (error) *error = QStringLiteral("dispatch lease is unsafe");
        return nullptr;
    }
    return handle;
#else
    const QByteArray native = QFile::encodeName(path);
    const int descriptor = open(
        native.constData(), O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    if (descriptor < 0 || flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
        if (descriptor >= 0) close(descriptor);
        if (error) *error = QStringLiteral("dispatch lease is owned by another UI");
        return nullptr;
    }
    return reinterpret_cast<void*>(static_cast<qintptr>(descriptor + 1));
#endif
}

} // namespace

RunDispatchClaim::RunDispatchClaim(
    QString leasePath,
    QString controlPath,
    QByteArray contents,
    RunnerProcessIdentity identity,
    void* nativeHandle)
    : leasePath_(std::move(leasePath)),
      controlPath_(std::move(controlPath)),
      contents_(std::move(contents)),
      identity_(std::move(identity)),
      nativeHandle_(nativeHandle)
{
}

RunDispatchClaim::~RunDispatchClaim()
{
    QFile control(controlPath_);
    QByteArray current;
    if (control.open(QIODevice::ReadOnly) && control.size() <= MaximumControlBytes)
        current = control.readAll();
    control.close();
    if (current == contents_)
        QFile::remove(controlPath_);
    ReleaseLease(nativeHandle_, leasePath_);
}

RunDispatchClaimResult AcquireRunDispatchClaim(
    const QString& leasePath,
    const QString& controlPath,
    const QString& runId,
    const QString& dispatcherExecutable)
{
    RunDispatchClaimResult result;
    static const QRegularExpression runIdPattern(
        QStringLiteral("^[a-z0-9][a-z0-9._-]{0,47}$"));
    if (!runIdPattern.match(runId).hasMatch()) {
        result.code = QStringLiteral("dispatch_identity_invalid");
        result.error = QStringLiteral("queued run identity is invalid");
        return result;
    }
    void* lease = AcquireLease(leasePath, &result.error);
    if (lease == nullptr) {
        result.code = QStringLiteral("dispatch_lease_unavailable");
        return result;
    }
    QString identityError;
    const auto identity = RunnerProcessControl::inspectProcess(
        static_cast<quint64>(QCoreApplication::applicationPid()),
        dispatcherExecutable, &identityError);
    if (!identity) {
        ReleaseLease(lease, leasePath);
        result.code = QStringLiteral("dispatch_process_identity_unavailable");
        result.error = identityError;
        return result;
    }
    const QFileInfo existing(controlPath);
    if (existing.exists()) {
        if (!existing.isFile() || existing.isSymLink() ||
            existing.size() <= 0 || existing.size() > MaximumControlBytes ||
            !QFile::remove(controlPath)) {
            ReleaseLease(lease, leasePath);
            result.code = QStringLiteral("dispatch_control_unsafe");
            result.error = QStringLiteral("stale dispatch control cannot be replaced safely");
            return result;
        }
    }
    const QByteArray contents = QStringLiteral(
        "NSKTSH-PROCESS-CONTROL-V1\n"
        "schema_version=1\n"
        "role=dispatcher\n"
        "run_id=%1\n"
        "process_id=%2\n"
        "process_start_token=%3\n")
        .arg(runId)
        .arg(identity->processId)
        .arg(identity->processStartToken)
        .toLatin1();
    QFile control(controlPath);
    if (!control.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        control.write(contents) != contents.size() || !control.flush()) {
        control.close();
        QFile::remove(controlPath);
        ReleaseLease(lease, leasePath);
        result.code = QStringLiteral("dispatch_control_publish_failed");
        result.error = QStringLiteral("dispatch control record could not be published");
        return result;
    }
    control.close();
    result.claim = std::unique_ptr<RunDispatchClaim>(new RunDispatchClaim(
        leasePath, controlPath, contents, *identity, lease));
    result.code = QStringLiteral("dispatch_claimed");
    return result;
}
