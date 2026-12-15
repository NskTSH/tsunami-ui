#include "SolverHostProtocol.h"
#include "model/WorkspaceScenarioJson_p.h"
#include "model/ParameterSnapshot.h"
#include "model/RunProfile.h"
#include "model/SolverRunQueue.h"
#include "SolverDispatcher.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUuid>

#include <cmath>
#include <limits>

namespace {
bool Fail(QString* error, const QString& text) { if (error) *error = text; return false; }
bool Keys(const QJsonObject& object, const QStringList& keys)
{ if (object.size() != keys.size()) return false; for (const auto& key : keys) if (!object.contains(key)) return false; return true; }
bool Decimal(const QJsonValue& value, quint64& result)
{
    if (!value.isString()) return false;
    bool ok = false; const QString text = value.toString(); const quint64 n = text.toULongLong(&ok);
    if (!ok || QString::number(n) != text) return false;
    result = n; return true;
}
bool Text(const QString& value, qsizetype maximum, bool empty = true)
{
    if ((!empty && value.isEmpty()) || value.size() > maximum || value.contains(QChar(0))) return false;
    for (const auto c : value) if (c.unicode() < 32 && c != '\n' && c != '\t' && c != '\r') return false;
    return QString::fromUtf8(value.toUtf8()) == value;
}
bool Token(const QString& value)
{ static const QRegularExpression p(QStringLiteral("\\A[0-9a-f]{64}\\z")); return p.match(value).hasMatch(); }
bool Id(const QString& value)
{ static const QRegularExpression p(QStringLiteral("\\A[a-zA-Z0-9][a-zA-Z0-9._-]{0,127}\\z")); return p.match(value).hasMatch(); }

bool SafePath(const QString& path, bool allowEmpty = false)
{
    if (path.isEmpty()) return allowEmpty;
    if (!Text(path, 4096, false) || !QFileInfo(path).isAbsolute()) return false;
    const QString absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    for (const auto& part : absolute.split('/')) {
        const QString lower = part.toCaseFolded();
        if (lower == "secrets" || lower == ".env" || lower.startsWith(".env.") ||
            lower.endsWith(".pem") || lower.endsWith(".key") || lower.endsWith(".pfx")) return false;
    }
    QString current = absolute;
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        if (info.absolutePath() == current) return true;
        current = info.absolutePath();
    }
    return false;
}

QJsonObject OptionsJson(const SolverRunOptions& o)
{
    QJsonObject result{{"application_data_directory", o.applicationDataDirectory}, {"requested_profile", o.requestedProfileJson},
        {"gauges", GaugeDefinitions::toJson(o.gauges)}, {"repeated_from", o.repeatedFrom}, {"parameters", o.parameterSnapshot},
        {"bathymetry_path", o.bathymetryPath}, {"raster_import", o.rasterImport.toJson()},
        {"model_draft", o.modelDraft ? QJsonValue(o.modelDraft->toJson()) : QJsonValue(QJsonValue::Null)},
        {"canonical_config_path", o.canonicalConfigPath}, {"library_path", o.libraryPath},
        {"required_solver_id", o.requiredSolverId}, {"required_solver_version", o.requiredSolverVersion}, {"run_id", o.runId},
        {"package_directory", o.packageDirectory},
        {"snapshot_interval", o.snapshotIntervalOverride ? QJsonValue(QString::number(*o.snapshotIntervalOverride)) : QJsonValue(QJsonValue::Null)},
        {"maximum_memory_bytes", QString::number(o.maximumMemoryBytes)}, {"maximum_staging_bytes", QString::number(o.maximumStagingBytes)},
        {"hard_timeout_seconds", QString::number(o.hardTimeoutSeconds)}, {"cancellation_grace_ms", o.cancellationGraceMilliseconds}};
    if (!o.queuedPreparedInputDirectory.isEmpty() || !o.queuedPreparedManifestSha256.isEmpty() ||
        !o.queuedProviderSha256.isEmpty() || o.queuedAbiVersion != 0) {
        result.insert("queued_input", QJsonObject{{"directory", o.queuedPreparedInputDirectory},
            {"manifest_sha256", o.queuedPreparedManifestSha256}, {"provider_sha256", o.queuedProviderSha256},
            {"abi_version", static_cast<int>(o.queuedAbiVersion)}});
    }
    if(!o.dispatcherAttemptDirectory.isEmpty()||!o.dispatcherIntentSha256.isEmpty())
        result.insert("dispatcher",QJsonObject{{"directory",o.dispatcherAttemptDirectory},{"intent_sha256",o.dispatcherIntentSha256}});
    if (!o.modelId.isEmpty() || !o.modelName.isEmpty())
        result.insert("model", QJsonObject{{"id", o.modelId}, {"name", o.modelName}});
    return result;
}

bool DecodeOptions(const QJsonObject& j, SolverRunOptions& output, QString* error)
{
    QStringList keys{"application_data_directory", "requested_profile", "gauges", "repeated_from", "parameters", "bathymetry_path",
        "raster_import", "model_draft", "canonical_config_path", "library_path", "required_solver_id", "required_solver_version",
        "run_id", "package_directory", "snapshot_interval", "maximum_memory_bytes", "maximum_staging_bytes", "hard_timeout_seconds", "cancellation_grace_ms"};
    if (j.contains("queued_input")) keys.append(QStringLiteral("queued_input"));
    if (j.contains("dispatcher")) keys.append(QStringLiteral("dispatcher"));
    if (j.contains("model")) keys.append(QStringLiteral("model"));
    if (!Keys(j, keys))
        return Fail(error, QStringLiteral("Host request option fields are missing or unknown."));
    for (const auto* key : {"application_data_directory", "repeated_from", "bathymetry_path", "canonical_config_path", "library_path",
        "required_solver_id", "required_solver_version", "run_id", "package_directory"})
        if (!j.value(key).isString() || !Text(j.value(key).toString(), 4096)) return Fail(error, QStringLiteral("Host request text is malformed."));
    if (!j.value("requested_profile").isObject() || !j.value("parameters").isObject() || !j.value("raster_import").isObject() ||
        (!j.value("model_draft").isNull() && !j.value("model_draft").isObject())) return Fail(error, QStringLiteral("Host request typed snapshot is malformed."));
    SolverRunOptions o;
    if (j.contains("model")) {
        const auto model = j.value("model").toObject();
        o.modelId = model.value("id").toString();
        o.modelName = model.value("name").toString();
        if (!Keys(model, {"id", "name"}) || !WorkspaceScenarioJson::Identifier(o.modelId) ||
            !WorkspaceScenarioJson::Text(o.modelName, 256, false))
            return Fail(error, QCoreApplication::translate("SolverHostProtocol", "Host request model identity is invalid."));
    }
    o.isolatedProcess = false;
    o.applicationDataDirectory = j.value("application_data_directory").toString();
    o.requestedProfileJson = j.value("requested_profile").toObject(); o.parameterSnapshot = j.value("parameters").toObject();
    o.repeatedFrom = j.value("repeated_from").toString(); o.bathymetryPath = j.value("bathymetry_path").toString();
    o.canonicalConfigPath = j.value("canonical_config_path").toString(); o.libraryPath = j.value("library_path").toString();
    o.requiredSolverId = j.value("required_solver_id").toString(); o.requiredSolverVersion = j.value("required_solver_version").toString();
    o.runId = j.value("run_id").toString(); o.packageDirectory = j.value("package_directory").toString();
    quint64 grace = 0;
    if (!Decimal(j.value("maximum_memory_bytes"), o.maximumMemoryBytes) || !o.maximumMemoryBytes ||
        !Decimal(j.value("maximum_staging_bytes"), o.maximumStagingBytes) || !o.maximumStagingBytes ||
        !Decimal(j.value("hard_timeout_seconds"), o.hardTimeoutSeconds) || o.hardTimeoutSeconds < 1 || o.hardTimeoutSeconds > 604800 ||
        !j.value("cancellation_grace_ms").isDouble() || !std::isfinite(j.value("cancellation_grace_ms").toDouble()) ||
        j.value("cancellation_grace_ms").toDouble() < 100 || j.value("cancellation_grace_ms").toDouble() > 10000 ||
        std::floor(j.value("cancellation_grace_ms").toDouble()) != j.value("cancellation_grace_ms").toDouble())
        return Fail(error, QStringLiteral("Host resource/time policy is malformed."));
    grace = static_cast<quint64>(j.value("cancellation_grace_ms").toDouble());
    o.cancellationGraceMilliseconds = static_cast<int>(grace);
    if (!j.value("snapshot_interval").isNull()) {
        quint64 interval = 0;
        if (!Decimal(j.value("snapshot_interval"), interval) || interval > 9007199254740991ULL) return Fail(error, QStringLiteral("Host snapshot cadence is invalid."));
        o.snapshotIntervalOverride = interval;
    }
    if (!Id(o.runId) || !SafePath(o.applicationDataDirectory) || !SafePath(o.libraryPath) ||
        !SafePath(o.bathymetryPath, true) || !SafePath(o.canonicalConfigPath, true) || !SafePath(o.packageDirectory, true) ||
        QDir::fromNativeSeparators(o.applicationDataDirectory).startsWith("W:/", Qt::CaseInsensitive))
        return Fail(error, QStringLiteral("Host request identity or source locator is unsafe."));
    const QString destination = QDir(o.applicationDataDirectory).filePath("runs/" + o.runId);
    if (!o.packageDirectory.isEmpty() && QDir::cleanPath(o.packageDirectory) != QDir::cleanPath(destination))
        return Fail(error, QStringLiteral("Host package destination differs from the owned run directory."));
    if (!GaugeDefinitions::fromJson(j.value("gauges"), o.gauges, error) || !RasterImportOptions::fromJson(j.value("raster_import").toObject(), o.rasterImport, error)) return false;
    if (!j.value("model_draft").isNull()) {
        ModelDraft draft;
        if (!ModelDraft::fromJson(j.value("model_draft"), draft, error)) return false;
        for (const auto* field : {"source_path", "output_directory", "prepared_manifest_path"})
            if (!SafePath(draft.domainPreparation.value(field).toString(), true)) return Fail(error, QStringLiteral("Host model-draft locator is unsafe."));
        o.modelDraft = std::move(draft);
    }
    if (!o.requestedProfileJson.isEmpty()) { RunProfile profile; if (!RunProfile::fromJson(o.requestedProfileJson, &profile, error)) return false; }
    if (!o.parameterSnapshot.isEmpty() && !ValidateParameterSnapshot(o.parameterSnapshot, error)) return false;
    if (j.contains("queued_input")) {
        if (!j.value("queued_input").isObject()) return Fail(error, QStringLiteral("Queued host input must be a typed object."));
        const auto queued = j.value("queued_input").toObject();
        if (!Keys(queued, {"directory", "manifest_sha256", "provider_sha256", "abi_version"}) ||
            !queued.value("directory").isString() || !queued.value("manifest_sha256").isString() ||
            !queued.value("provider_sha256").isString() || !Token(queued.value("manifest_sha256").toString()) ||
            !Token(queued.value("provider_sha256").toString()) || !queued.value("abi_version").isDouble() ||
            queued.value("abi_version").toDouble() < 1 || queued.value("abi_version").toDouble() > 3 ||
            queued.value("abi_version").toDouble() != queued.value("abi_version").toInt())
            return Fail(error, QStringLiteral("Queued host input hashes or ABI are malformed."));
        o.queuedPreparedInputDirectory = queued.value("directory").toString();
        o.queuedPreparedManifestSha256 = queued.value("manifest_sha256").toString();
        o.queuedProviderSha256 = queued.value("provider_sha256").toString();
        o.queuedAbiVersion = static_cast<quint32>(queued.value("abi_version").toInt());
        const QString expected = QDir(o.applicationDataDirectory).filePath(QStringLiteral("solver-queue/") + o.runId + QStringLiteral("/prepared-input"));
        if (!SafePath(o.queuedPreparedInputDirectory) || !ProjectStorage::sameFilePath(expected, o.queuedPreparedInputDirectory))
            return Fail(error, QStringLiteral("Queued host snapshot must belong to this exact queue run."));
    }
    if(j.contains("dispatcher")){
        if(!j.value("dispatcher").isObject())return Fail(error,QStringLiteral("Private dispatcher must be a typed object."));
        const auto dispatch=j.value("dispatcher").toObject();
        if(!Keys(dispatch,{"directory","intent_sha256"})||!dispatch.value("directory").isString()||!dispatch.value("intent_sha256").isString()||!Token(dispatch.value("intent_sha256").toString()))
            return Fail(error,QStringLiteral("Private dispatcher fields or digest are malformed."));
        o.dispatcherAttemptDirectory=dispatch.value("directory").toString();o.dispatcherIntentSha256=dispatch.value("intent_sha256").toString();
        const QString expected=QDir(o.applicationDataDirectory).filePath("dispatcher-attempts/"+o.runId);
        if(!SafePath(o.dispatcherAttemptDirectory)||!ProjectStorage::sameFilePath(expected,o.dispatcherAttemptDirectory))return Fail(error,QStringLiteral("Private dispatcher path does not belong to this exact run."));
    }
    if(!o.queuedPreparedInputDirectory.isEmpty()&&o.dispatcherAttemptDirectory.isEmpty())return Fail(error,QStringLiteral("Queued input requires its common dispatcher intent."));
    output = std::move(o); return true;
}

QJsonObject Parent(const RunnerProcessIdentity& p)
{ return {{"process_id", QString::number(p.processId)}, {"start_token", QString::number(p.processStartToken)}, {"executable", p.executablePath}}; }

SolverHostProcessResult RunChild(const QString& operation, const SolverRunOptions& options, const QString& library,
    const QString& hostPath, int timeoutMs, int graceMs, const std::function<bool()>& cancelled,
    const std::function<void(bool)>& stop, const std::function<void(quint64, quint64, double)>& progress,
    const std::function<void(const QString&)>& log,
    const std::function<void(const RunnerProcessIdentity&)>& hostStarted)
{
    SolverHostProcessResult result;
    if (!SafePath(hostPath) || !QFileInfo(hostPath).isFile()) { result.error = QStringLiteral("The application solver host executable is unavailable."); return result; }
    QString identityError;
    const auto parent = RunnerProcessControl::inspectProcess(static_cast<quint64>(QCoreApplication::applicationPid()), QCoreApplication::applicationFilePath(), &identityError);
    if (!parent) { result.error = identityError; return result; }
    const QString temporaryRoot = QDir::tempPath();
    if (!SafePath(temporaryRoot) || QDir::fromNativeSeparators(temporaryRoot).startsWith("W:/", Qt::CaseInsensitive)) {
        result.error = QStringLiteral("The solver-host temporary root is unsafe."); return result;
    }
    QTemporaryDir directory(temporaryRoot + QStringLiteral("/nsktsh-solver-host-XXXXXX"));
    if (!directory.isValid() || !SafePath(directory.path())) { result.error = QStringLiteral("Cannot reserve the private solver-host request directory."); return result; }
    const QString token = QUuid::createUuid().toString(QUuid::Id128) + QUuid::createUuid().toString(QUuid::Id128);
    const QJsonObject request{{"format", "nsktsh-solver-host-request"}, {"schema_version", 1}, {"token", token},
        {"parent", Parent(*parent)}, {"operation", operation}, {"options", operation == "run" ? QJsonValue(OptionsJson(options)) : QJsonValue(QJsonValue::Null)},
        {"library_path", library}};
    const QByteArray bytes = QJsonDocument(request).toJson(QJsonDocument::Compact);
    if (bytes.size() > SolverHostProtocol::MaximumRequestBytes) { result.error = QStringLiteral("Solver host request exceeds its byte budget."); return result; }
    const QString requestPath = directory.filePath(QStringLiteral("request.json"));
    QSaveFile file(requestPath);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) { result.error = QStringLiteral("Cannot publish solver-host request."); return result; }
    QFile::setPermissions(requestPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    QProcess child;
    QObject::connect(&child, &QProcess::started, &child, [&] {
        result.started = true; result.processId = static_cast<quint64>(child.processId());
        QString failure;
        result.childIdentity = RunnerProcessControl::inspectProcess(result.processId, hostPath, &failure);
        if (!result.childIdentity) {
            result.protocolFailed = true;
            result.error = QStringLiteral("Cannot authenticate the launched solver host: %1").arg(failure);
            child.kill();
            return;
        }
        if (hostStarted) hostStarted(*result.childIdentity);
    }, Qt::DirectConnection);
    child.setProgram(hostPath); child.setArguments({QStringLiteral("--request"), requestPath, token});
    child.setWorkingDirectory(directory.path()); child.setProcessChannelMode(QProcess::SeparateChannels);
#ifdef Q_OS_WIN
    child.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) { args->flags |= 0x08000000; }); // CREATE_NO_WINDOW
#endif
    child.start();
    QElapsedTimer clock; clock.start();
    while (child.state() == QProcess::Starting && clock.elapsed() < qMin(3000, timeoutMs)) {
        child.waitForStarted(25);
        if (cancelled && cancelled()) { result.cancelled = true; break; }
    }
    if (!result.started) {
        child.kill(); child.waitForFinished(1000);
        result.error = result.cancelled ? QStringLiteral("Solver run cancelled before host startup.") : QStringLiteral("Cannot start the solver host: %1").arg(child.errorString());
        return result;
    }
    QByteArray pending;
    quint64 sequence = 0, lastStep = 0, lastTotal = 0;
    double lastTime = 0;
    bool sawProgress = false, stopping = false, terminal = false;
    qint64 stopAt = 0;
    const auto reject = [&](const QString& message) { result.protocolFailed = true; if (result.error.isEmpty()) result.error = message; };
    const auto consume = [&](const QByteArray& line) {
        if (result.protocolFailed) return;
        if (line.isEmpty() || line.size() > SolverHostProtocol::MaximumLineBytes) { reject(QStringLiteral("Solver host protocol line is empty or oversized.")); return; }
        QJsonParseError parse;
        const auto document = QJsonDocument::fromJson(line, &parse);
        if (parse.error != QJsonParseError::NoError || !document.isObject()) { reject(QStringLiteral("Solver host returned malformed JSON.")); return; }
        const auto j = document.object(); quint64 wireSequence = 0;
        if (!Keys(j, {"format", "schema_version", "token", "sequence", "kind", "payload"}) || j.value("format") != QJsonValue("nsktsh-solver-host-message") ||
            j.value("schema_version") != QJsonValue(1) || j.value("token") != QJsonValue(token) || !Decimal(j.value("sequence"), wireSequence) ||
            wireSequence != ++sequence || !j.value("kind").isString() || !j.value("payload").isObject() || terminal) {
            reject(QStringLiteral("Solver host message identity, order or schema is invalid.")); return;
        }
        const QString kind = j.value("kind").toString(); const auto p = j.value("payload").toObject();
        if (kind == "started") {
            quint64 pid = 0;
            if (sequence != 1 || !Keys(p, {"process_id"}) || !Decimal(p.value("process_id"), pid) || pid != result.processId)
                reject(QStringLiteral("Solver host process identity differs from the launched child."));
        } else if (sequence == 1) reject(QStringLiteral("Solver host omitted its process handshake."));
        else if (kind == "progress" && operation == "run") {
            quint64 step = 0, total = 0;
            const double time = p.value("time_seconds").toDouble(-1);
            if (!Keys(p, {"step", "total", "time_seconds"}) || !Decimal(p.value("step"), step) || !Decimal(p.value("total"), total) ||
                total == 0 || step > total || !p.value("time_seconds").isDouble() || !std::isfinite(time) || time < 0 ||
                (sawProgress && (total != lastTotal || step < lastStep || time < lastTime))) { reject(QStringLiteral("Solver host progress is invalid or decreases.")); return; }
            sawProgress = true; lastStep = step; lastTotal = total; lastTime = time;
            if (progress) progress(step, total, time);
        } else if (kind == "log" && operation == "run") {
            if (!Keys(p, {"text"}) || !p.value("text").isString() || !Text(p.value("text").toString(), 16384)) reject(QStringLiteral("Solver host log is invalid."));
            else if (log) log(p.value("text").toString());
        } else if ((kind == "finished" && operation == "run") || (kind == "inspection" && operation == "inspect")) {
            if (kind == "finished" && (!Keys(p, {"succeeded", "cancelled", "error", "run_id", "package_directory"}) ||
                !p.value("succeeded").isBool() || !p.value("cancelled").isBool() || !p.value("error").isString() ||
                (p.value("succeeded").toBool() && (p.value("cancelled").toBool() || !p.value("error").toString().isEmpty())) ||
                !Text(p.value("error").toString(), 16384) || p.value("run_id") != QJsonValue(options.runId) ||
                p.value("package_directory") != QJsonValue(QDir(options.applicationDataDirectory).filePath("runs/" + options.runId)))) {
                reject(QStringLiteral("Solver host terminal message is invalid.")); return;
            }
            terminal = true; result.finalPayload = p;
        } else reject(QStringLiteral("Solver host message kind is unsupported."));
    };
    while (child.state() != QProcess::NotRunning) {
        child.waitForReadyRead(20);
        child.setReadChannel(QProcess::StandardOutput);
        pending.append(child.read(SolverHostProtocol::MaximumLineBytes + 1));
        child.setReadChannel(QProcess::StandardError);
        const QByteArray diagnostics = child.read(SolverHostProtocol::MaximumLineBytes + 1);
        if (diagnostics.size() > SolverHostProtocol::MaximumLineBytes || child.bytesAvailable() > 0) reject(QStringLiteral("Solver host diagnostic output is excessive."));
        child.setReadChannel(QProcess::StandardOutput);
        for (;;) {
            const auto newline = pending.indexOf('\n');
            if (newline < 0) break;
            const QByteArray line = pending.left(newline); pending.remove(0, newline + 1); consume(line);
        }
        if (pending.size() > SolverHostProtocol::MaximumLineBytes) reject(QStringLiteral("Solver host partial JSON line exceeds its budget."));
        const bool requestedCancellation = cancelled && cancelled();
        if (result.protocolFailed) { child.kill(); child.waitForFinished(1000); break; }
        if (!stopping && (requestedCancellation || clock.elapsed() >= timeoutMs)) {
            stopping = true; stopAt = clock.elapsed();
            result.timedOut = !result.protocolFailed && clock.elapsed() >= timeoutMs;
            result.cancelled = !result.protocolFailed && !result.timedOut;
            if (stop) stop(result.timedOut);
        }
        if (stopping && clock.elapsed() - stopAt >= graceMs) { child.kill(); child.waitForFinished(1000); break; }
    }
    // Drain the last bounded messages after process exit; no unbounded wait.
    child.setReadChannel(QProcess::StandardOutput);
    pending.append(child.read(SolverHostProtocol::MaximumLineBytes + 1));
    if (child.bytesAvailable() > 0) reject(QStringLiteral("Solver host final output exceeds its budget."));
    for (;;) { const auto newline = pending.indexOf('\n'); if (newline < 0) break; consume(pending.left(newline)); pending.remove(0, newline + 1); }
    if (!pending.isEmpty()) reject(QStringLiteral("Solver host exited with a partial JSON message."));
    result.crashed = child.exitStatus() == QProcess::CrashExit || child.exitCode() != 0;
    if (child.state() != QProcess::NotRunning) { child.kill(); child.waitForFinished(1000); result.error = QStringLiteral("Solver host could not be reaped after forced termination."); }
    if (result.error.isEmpty()) {
        if (result.timedOut) result.error = QStringLiteral("Solver host exceeded its hard timeout.");
        else if (result.cancelled) result.error = QStringLiteral("Solver run cancelled.");
        else if (!terminal || result.crashed) result.error = QStringLiteral("Solver host exited or crashed before a complete response.");
    }
    return result;
}
} // namespace

QString SolverHostProtocol::defaultHostPath()
{
#ifdef Q_OS_WIN
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("NskTshSolverHost.exe"));
#else
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("NskTshSolverHost"));
#endif
}

bool SolverHostProtocol::readRequest(const QString& path, const QString& token, SolverHostRequest& output, QString* error)
{
    if (error) error->clear();
    const QFileInfo info(path);
    if (!Token(token) || !SafePath(path) || info.fileName() != "request.json" || !info.dir().dirName().startsWith("nsktsh-solver-host-") ||
        !info.isFile() || info.size() <= 0 || info.size() > MaximumRequestBytes) return Fail(error, QStringLiteral("Host request path/token/byte budget is invalid."));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return Fail(error, QStringLiteral("Cannot open host request."));
    const QByteArray bytes = file.read(MaximumRequestBytes + 1);
    QJsonParseError parse; const auto document = QJsonDocument::fromJson(bytes, &parse);
    if (bytes.size() != info.size() || file.error() != QFile::NoError || !file.atEnd() || parse.error != QJsonParseError::NoError || !document.isObject() ||
        document.toJson(QJsonDocument::Compact) != bytes)
        return Fail(error, QStringLiteral("Host request is incomplete or malformed."));
    const auto j = document.object();
    if (!Keys(j, {"format", "schema_version", "token", "parent", "operation", "options", "library_path"}) ||
        j.value("format") != QJsonValue("nsktsh-solver-host-request") || j.value("schema_version") != QJsonValue(1) ||
        j.value("token") != QJsonValue(token) || !j.value("parent").isObject() || !j.value("operation").isString() || !j.value("library_path").isString())
        return Fail(error, QStringLiteral("Host request identity or schema is invalid."));
    SolverHostRequest result; result.token = token; result.operation = j.value("operation").toString();
    const auto p = j.value("parent").toObject();
    if (!Keys(p, {"process_id", "start_token", "executable"}) || !Decimal(p.value("process_id"), result.parent.processId) ||
        !Decimal(p.value("start_token"), result.parent.processStartToken) || !p.value("executable").isString() || !SafePath(p.value("executable").toString()))
        return Fail(error, QStringLiteral("Host parent identity is invalid."));
    result.parent.executablePath = p.value("executable").toString();
    if (!RunnerProcessControl::isAlive(result.parent)) return Fail(error, QStringLiteral("Host parent process identity is no longer alive."));
    if (result.operation == "run") {
        if (!j.value("options").isObject() || !j.value("library_path").toString().isEmpty() || !DecodeOptions(j.value("options").toObject(), result.options, error)) return false;
        if (!result.options.queuedPreparedInputDirectory.isEmpty() && !SolverRunQueue::verifyDispatch(result.options, result.parent, error)) return false;
        if (!result.options.dispatcherAttemptDirectory.isEmpty() && !SolverDispatcher::verifyAdmission(result.options, result.parent, error)) return false;
    } else if (result.operation == "inspect") {
        result.libraryPath = j.value("library_path").toString();
        if (!j.value("options").isNull() || !SafePath(result.libraryPath)) return Fail(error, QStringLiteral("Host inspection path is invalid."));
    } else return Fail(error, QStringLiteral("Host operation is unsupported."));
    output = std::move(result); return true;
}

QByteArray SolverHostProtocol::message(const QString& token, quint64 sequence, const QString& kind, const QJsonObject& payload)
{
    return QJsonDocument(QJsonObject{{"format", "nsktsh-solver-host-message"}, {"schema_version", 1}, {"token", token},
        {"sequence", QString::number(sequence)}, {"kind", kind}, {"payload", payload}}).toJson(QJsonDocument::Compact) + '\n';
}

SolverHostProcessResult SolverHostProtocol::execute(const SolverRunOptions& options, const std::function<bool()>& cancelled,
    const std::function<void(bool)>& stop, const std::function<void(quint64, quint64, double)>& progress, const std::function<void(const QString&)>& log,
    const std::function<void(const RunnerProcessIdentity&)>& hostStarted)
{
    SolverHostProcessResult invalid;
    if (options.hardTimeoutSeconds < 1 || options.hardTimeoutSeconds > 604800 || options.cancellationGraceMilliseconds < 100 || options.cancellationGraceMilliseconds > 10000) {
        invalid.error = QStringLiteral("Solver process timeout/grace policy is outside supported bounds."); return invalid;
    }
    // RunChild accepts an int deadline; the supported week-long bound fits.
    return RunChild(QStringLiteral("run"), options, {}, options.hostExecutablePath.isEmpty() ? defaultHostPath() : options.hostExecutablePath,
        static_cast<int>(options.hardTimeoutSeconds * 1000), options.cancellationGraceMilliseconds, cancelled, stop, progress, log, hostStarted);
}

std::optional<SolverHostInspection> SolverHostProtocol::inspect(const QString& path, QString* error, int timeoutMs, const QString& hostPath,
    const std::function<bool()>& cancelled)
{
    if (error) error->clear();
    if (timeoutMs < 100 || timeoutMs > 60000 || !SafePath(path)) { Fail(error, QStringLiteral("Solver inspection path or timeout is invalid.")); return {}; }
    if (cancelled && cancelled()) { Fail(error, QStringLiteral("Solver inspection cancelled.")); return {}; }
    const auto result = RunChild(QStringLiteral("inspect"), {}, path, hostPath.isEmpty() ? defaultHostPath() : hostPath, timeoutMs, 100, cancelled, {}, {}, {}, {});
    if (!result.error.isEmpty()) { Fail(error, result.error); return {}; }
    const auto j = result.finalPayload; quint64 capabilities = 0, bases = 0, rasters = 0;
    if (!Keys(j, {"ok", "id", "version", "display_name", "capabilities", "abi_version", "error", "gauge_evaluation_method", "native_basis_mask", "raster_quantity_mask"}) || !j.value("ok").isBool() ||
        !j.value("id").isString() || !j.value("version").isString() || !j.value("display_name").isString() || !j.value("error").isString() ||
        !Text(j.value("id").toString(), 256) || !Text(j.value("version").toString(), 256) || !Text(j.value("display_name").toString(), 1024) ||
        !Text(j.value("error").toString(), 16384) || !Decimal(j.value("capabilities"), capabilities) ||
        !Decimal(j.value("native_basis_mask"), bases) || !Decimal(j.value("raster_quantity_mask"), rasters) ||
        !j.value("gauge_evaluation_method").isDouble() || j.value("gauge_evaluation_method").toDouble() < 0 ||
        j.value("gauge_evaluation_method").toDouble() > 3 ||
        j.value("gauge_evaluation_method").toDouble() != j.value("gauge_evaluation_method").toInt() ||
        !j.value("abi_version").isDouble() || j.value("abi_version").toDouble() != j.value("abi_version").toInt()) {
        Fail(error, QStringLiteral("Solver inspection descriptor is malformed.")); return {};
    }
    if (!j.value("ok").toBool()) { Fail(error, j.value("error").toString().isEmpty() ? QStringLiteral("Solver host inspection failed without a diagnostic.") : j.value("error").toString()); return {}; }
    const int abi = j.value("abi_version").toInt();
    if (abi < 1 || abi > 3 || j.value("id").toString().isEmpty() || j.value("version").toString().isEmpty()) { Fail(error, QStringLiteral("Solver inspection descriptor identity is invalid.")); return {}; }
    return SolverHostInspection{j.value("id").toString(), j.value("version").toString(), j.value("display_name").toString(), capabilities, static_cast<quint32>(abi),
        static_cast<quint32>(j.value("gauge_evaluation_method").toInt()), bases, rasters};
}
