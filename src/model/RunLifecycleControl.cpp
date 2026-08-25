#include "RunLifecycleControl.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

namespace {

RunLifecycleWriteResult PersistExact(
    const QString& path,
    const QByteArray& contents,
    const QString& successCode)
{
    const QFileInfo existing(path);
    if (existing.exists()) {
        if (!existing.isFile() || existing.isSymLink() ||
            existing.size() != contents.size()) {
            return {false, QStringLiteral("lifecycle_file_conflict"),
                    QStringLiteral("existing lifecycle file is unsafe")};
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) ||
            file.read(contents.size() + 1) != contents) {
            return {false, QStringLiteral("lifecycle_file_conflict"),
                    QStringLiteral("existing lifecycle file has different contents")};
        }
        return {true, successCode, {}};
    }

    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(contents) != contents.size() || !file.commit()) {
        return {false, QStringLiteral("lifecycle_file_write_failed"),
                file.errorString()};
    }
    return {true, successCode, {}};
}

} // namespace

RunLifecycleWriteResult RunLifecycleControl::requestCancellation(
    const RunRequest& request)
{
    return PersistExact(
        request.cancellationPath(), QByteArray("cancel\n"),
        QStringLiteral("cancellation_requested"));
}

RunLifecycleWriteResult RunLifecycleControl::writeDispatchOutcome(
    const RunRequest& request,
    const bool cancelled,
    const QString& code)
{
    if (QFileInfo::exists(request.terminalManifestPath())) {
        return {true, QStringLiteral("terminal_manifest_exists"), {}};
    }
    static const QRegularExpression codePattern(
        QStringLiteral("^[a-z][a-z0-9_]{0,63}$"));
    if (!codePattern.match(code).hasMatch()) {
        return {false, QStringLiteral("dispatch_outcome_code_invalid"),
                QStringLiteral("dispatch outcome code is invalid")};
    }
    const QByteArray contents = QStringLiteral(
        "NSKTSH-DISPATCH-OUTCOME-V1\n"
        "schema_version=1\n"
        "run_id=%1\n"
        "status=%2\n"
        "code=%3\n")
        .arg(request.runId,
             cancelled ? QStringLiteral("cancelled") : QStringLiteral("failed"),
             code)
        .toLatin1();
    return PersistExact(
        request.dispatchOutcomePath(), contents,
        QStringLiteral("dispatch_outcome_persisted"));
}

RunLifecycleWriteResult RunLifecycleControl::cancelQueued(
    const RunRequest& request)
{
    const RunLifecycleWriteResult cancellation = requestCancellation(request);
    if (!cancellation.succeeded) return cancellation;
    return writeDispatchOutcome(
        request, true, QStringLiteral("queued_cancelled"));
}
