#include "DiagnosticBundle.h"

#include "RunCatalog.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSysInfo>

#include <algorithm>

namespace {

constexpr qint64 MaximumFingerprintBytes = 16LL * 1024LL * 1024LL;
constexpr qint64 MaximumLogTailBytes = 8LL * 1024LL;

QString Decimal(const quint64 value)
{
    return QString::number(value);
}

QString Decimal(const qint64 value)
{
    return QString::number(value);
}

QJsonObject FingerprintKnownFile(
    const QString& path,
    const QString& role,
    const bool includeTail)
{
    QJsonObject result{{QStringLiteral("role"), role}};
    const QFileInfo info(path);
    if (!info.exists()) {
        result.insert(QStringLiteral("state"), QStringLiteral("absent"));
        return result;
    }
    if (!info.isFile() || info.isSymLink() || info.size() < 0 ||
        info.size() > MaximumFingerprintBytes) {
        result.insert(QStringLiteral("state"), QStringLiteral("unsafe_or_oversized"));
        return result;
    }
    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        result.insert(QStringLiteral("state"), QStringLiteral("unreadable"));
        return result;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray tail;
    while (!file.atEnd()) {
        const QByteArray chunk = file.read(64 * 1024);
        if (chunk.isEmpty() && file.error() != QFileDevice::NoError) {
            result.insert(QStringLiteral("state"), QStringLiteral("read_failed"));
            return result;
        }
        hash.addData(QByteArrayView(chunk));
        if (includeTail) {
            tail += chunk;
            if (tail.size() > MaximumLogTailBytes)
                tail = tail.right(MaximumLogTailBytes);
        }
    }
    result.insert(QStringLiteral("state"), QStringLiteral("present"));
    result.insert(QStringLiteral("size_bytes"), Decimal(info.size()));
    result.insert(QStringLiteral("sha256"), QString::fromLatin1(hash.result().toHex()));
    result.insert(QStringLiteral("modified_at_utc"),
                  info.lastModified().toUTC().toString(Qt::ISODate));
    if (includeTail)
        result.insert(QStringLiteral("tail_utf8"), QString::fromUtf8(tail));
    return result;
}

QJsonObject TelemetryObject(const RunTelemetry& telemetry)
{
    QJsonObject result{
        {QStringLiteral("sequence"), Decimal(telemetry.sequence())},
        {QStringLiteral("phase"), telemetry.phase()},
        {QStringLiteral("elapsed_milliseconds"),
            Decimal(telemetry.elapsedMilliseconds())},
        {QStringLiteral("working_set_bytes"),
            Decimal(telemetry.workingSetBytes())},
        {QStringLiteral("peak_working_set_bytes"),
            Decimal(telemetry.peakWorkingSetBytes())},
        {QStringLiteral("staging_bytes"),
            Decimal(telemetry.stagingBytes())},
        {QStringLiteral("last_checkpoint_step"),
            Decimal(telemetry.lastCheckpointStep())},
        {QStringLiteral("health"), telemetry.health()},
        {QStringLiteral("terminal_status"), telemetry.terminalStatus()},
        {QStringLiteral("terminal_code"), telemetry.terminalCode()},
        {QStringLiteral("updated_at_utc"),
            telemetry.updatedAtUtc().toString(Qt::ISODate)},
    };
    if (telemetry.progressBasisPoints()) {
        result.insert(QStringLiteral("progress_basis_points"),
                      Decimal(static_cast<quint64>(
                          *telemetry.progressBasisPoints())));
    }
    if (telemetry.etaMilliseconds()) {
        result.insert(QStringLiteral("eta_milliseconds"),
                      Decimal(*telemetry.etaMilliseconds()));
    }
    if (telemetry.maxCflObserved())
        result.insert(QStringLiteral("max_cfl_observed"), *telemetry.maxCflObserved());
    return result;
}

} // namespace

bool DiagnosticBundle::write(
    const QString& applicationDataDirectory,
    const QString& destination,
    const QString& applicationVersion,
    QString* error)
{
    const QFileInfo destinationInfo(destination);
    if (!destinationInfo.isAbsolute() || destinationInfo.isSymLink()) {
        if (error) *error = QStringLiteral("diagnostic destination must be absolute and safe");
        return false;
    }

    QJsonArray runs;
    const QList<RunCatalogEntry> entries = RunCatalog::scan(applicationDataDirectory);
    const qsizetype count = std::min<qsizetype>(entries.size(), 50);
    for (qsizetype index = 0; index < count; ++index) {
        const RunCatalogEntry& entry = entries[index];
        QJsonObject run{
            {QStringLiteral("run_id"), entry.runId},
            {QStringLiteral("state"), RunCatalog::stateText(entry.state)},
            {QStringLiteral("terminal_status"), entry.terminalStatus},
            {QStringLiteral("terminal_code"), entry.terminalCode},
            {QStringLiteral("catalog_error"), entry.error},
            {QStringLiteral("telemetry_error"), entry.telemetryError},
            {QStringLiteral("updated_at_utc"), entry.updatedAtUtc.toString(Qt::ISODate)},
        };
        if (entry.runnerProcess) {
            run.insert(QStringLiteral("runner_process_id"),
                       Decimal(entry.runnerProcess->processId));
            run.insert(QStringLiteral("runner_process_start_token"),
                       Decimal(entry.runnerProcess->processStartToken));
        }
        if (entry.dispatcherProcess) {
            run.insert(QStringLiteral("dispatcher_process_id"),
                       Decimal(entry.dispatcherProcess->processId));
            run.insert(QStringLiteral("dispatcher_process_start_token"),
                       Decimal(entry.dispatcherProcess->processStartToken));
        }
        if (entry.telemetry)
            run.insert(QStringLiteral("telemetry"), TelemetryObject(*entry.telemetry));

        QJsonArray files;
        const QDir request(entry.requestDirectory);
        const QDir package(entry.packageDirectory);
        files.append(FingerprintKnownFile(
            request.filePath(QStringLiteral("run-request.json")),
            QStringLiteral("run_request"), false));
        files.append(FingerprintKnownFile(
            request.filePath(QStringLiteral("run-config.json")),
            QStringLiteral("run_config"), false));
        files.append(FingerprintKnownFile(
            request.filePath(QStringLiteral("run-telemetry.v1")),
            QStringLiteral("run_telemetry"), false));
        files.append(FingerprintKnownFile(
            request.filePath(QStringLiteral("dispatch-outcome.v1")),
            QStringLiteral("dispatch_outcome"), false));
        files.append(FingerprintKnownFile(
            package.filePath(QStringLiteral("run_manifest.json")),
            QStringLiteral("terminal_manifest"), false));
        files.append(FingerprintKnownFile(
            package.filePath(QStringLiteral("logs/events.jsonl")),
            QStringLiteral("structured_events"), true));
        files.append(FingerprintKnownFile(
            package.filePath(QStringLiteral("logs/stdout.log")),
            QStringLiteral("solver_stdout"), true));
        files.append(FingerprintKnownFile(
            package.filePath(QStringLiteral("logs/stderr.log")),
            QStringLiteral("solver_stderr"), true));
        run.insert(QStringLiteral("known_files"), files);
        runs.append(run);
    }

    QJsonObject root{
        {QStringLiteral("format"), QStringLiteral("NSKTSH-UI-DIAGNOSTIC-BUNDLE-V2")},
        {QStringLiteral("schema_version"), SchemaVersion},
        {QStringLiteral("generated_at_utc"),
            QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {QStringLiteral("application"), QJsonObject{
            {QStringLiteral("name"), QCoreApplication::applicationName()},
            {QStringLiteral("version"), applicationVersion},
            {QStringLiteral("qt_version"), QString::fromLatin1(qVersion())},
        }},
        {QStringLiteral("platform"), QJsonObject{
            {QStringLiteral("pretty_product_name"), QSysInfo::prettyProductName()},
            {QStringLiteral("kernel_type"), QSysInfo::kernelType()},
            {QStringLiteral("kernel_version"), QSysInfo::kernelVersion()},
            {QStringLiteral("current_cpu_architecture"),
                QSysInfo::currentCpuArchitecture()},
            {QStringLiteral("build_cpu_architecture"), QSysInfo::buildCpuArchitecture()},
        }},
        {QStringLiteral("catalog_entry_count"), entries.size()},
        {QStringLiteral("included_entry_count"), count},
        {QStringLiteral("runs"), runs},
    };

    QSaveFile file(destinationInfo.absoluteFilePath());
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QByteArray document = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(document) != document.size() || !file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}
