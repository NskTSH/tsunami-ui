#include "RunTelemetry.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <cmath>
#include <limits>

namespace {

constexpr qint64 MaximumTelemetryBytes = 64LL * 1024LL;

bool Take(const QByteArray& line, const QByteArray& key, QByteArray* value)
{
    const QByteArray prefix = key + '=';
    if (!line.startsWith(prefix) || line.size() == prefix.size()) return false;
    *value = line.mid(prefix.size());
    return true;
}

std::optional<quint64> Unsigned(const QByteArray& value)
{
    if (value.isEmpty() || (value.size() > 1 && value.startsWith('0')))
        return std::nullopt;
    quint64 result = 0;
    for (const char byte : value) {
        if (byte < '0' || byte > '9') return std::nullopt;
        const quint64 digit = static_cast<quint64>(byte - '0');
        if (result > (std::numeric_limits<quint64>::max() - digit) / 10U)
            return std::nullopt;
        result = result * 10U + digit;
    }
    return result;
}

std::optional<quint64> OptionalUnsigned(
    const QByteArray& value,
    bool* valid)
{
    if (value == "unknown") {
        *valid = true;
        return std::nullopt;
    }
    const auto parsed = Unsigned(value);
    *valid = parsed.has_value();
    return parsed;
}

} // namespace

RunTelemetry RunTelemetry::load(
    const QString& path,
    const QString& expectedRunId)
{
    RunTelemetry result;
    const QFileInfo info(path);
    if (!info.isAbsolute()) {
        result.admission_ = VersionedDocumentAdmission::Unsafe;
        result.error_ = QStringLiteral("telemetry path is not absolute");
        return result;
    }
    if (!info.exists()) {
        result.admission_ = VersionedDocumentAdmission::Missing;
        result.error_ = QStringLiteral("telemetry file is missing");
        return result;
    }
    if (!info.isFile() || info.isSymLink() || info.size() <= 0 ||
        info.size() > MaximumTelemetryBytes) {
        result.admission_ = VersionedDocumentAdmission::Unsafe;
        result.error_ = QStringLiteral("telemetry file is missing, unsafe, or oversized");
        return result;
    }
    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        result.error_ = file.errorString();
        return result;
    }
    const QByteArray bytes = file.read(MaximumTelemetryBytes + 1);
    const QList<QByteArray> lines = bytes.split('\n');
    if (bytes.contains('\r') || lines.size() < 3 || !lines.back().isEmpty()) {
        result.error_ = QStringLiteral("telemetry envelope is invalid");
        return result;
    }
    constexpr auto HeaderPrefix = "NSKTSH-RUN-TELEMETRY-V";
    if (!lines.at(0).startsWith(HeaderPrefix)) {
        result.error_ = QStringLiteral("telemetry envelope is invalid");
        return result;
    }
    const auto headerVersion = Unsigned(
        lines.at(0).mid(static_cast<qsizetype>(qstrlen(HeaderPrefix))));
    QByteArray schemaToken;
    const bool hasSchema = Take(lines.at(1), "schema_version", &schemaToken);
    const auto schemaVersion = hasSchema
        ? Unsigned(schemaToken) : std::optional<quint64>{};
    if (!headerVersion || !schemaVersion || *headerVersion != *schemaVersion ||
        *schemaVersion > static_cast<quint64>(std::numeric_limits<qint64>::max())) {
        result.error_ = QStringLiteral("telemetry schema version is invalid");
        return result;
    }
    result.admission_ = ClassifySchemaVersion(
        static_cast<qint64>(*schemaVersion), 1);
    if (IsUnsupportedVersion(result.admission_)) {
        result.error_ = QStringLiteral(
            "telemetry schema version %1 is %2 than supported version 1")
            .arg(*schemaVersion)
            .arg(*schemaVersion > 1U
                     ? QStringLiteral("newer") : QStringLiteral("older"));
        return result;
    }
    result.admission_ = VersionedDocumentAdmission::Corrupt;
    if (lines.size() != 18 || lines.at(0) != "NSKTSH-RUN-TELEMETRY-V1") {
        result.error_ = QStringLiteral("telemetry envelope is invalid");
        return result;
    }

    QByteArray runId;
    QByteArray sequence;
    QByteArray phase;
    QByteArray progress;
    QByteArray eta;
    QByteArray elapsed;
    QByteArray working;
    QByteArray peak;
    QByteArray staging;
    QByteArray checkpoint;
    QByteArray maxCfl;
    QByteArray health;
    QByteArray terminalStatus;
    QByteArray terminalCode;
    QByteArray updatedAt;
    if (!Take(lines.at(2), "run_id", &runId) ||
        !Take(lines.at(3), "sequence", &sequence) ||
        !Take(lines.at(4), "phase", &phase) ||
        !Take(lines.at(5), "progress_basis_points", &progress) ||
        !Take(lines.at(6), "eta_milliseconds", &eta) ||
        !Take(lines.at(7), "elapsed_milliseconds", &elapsed) ||
        !Take(lines.at(8), "working_set_bytes", &working) ||
        !Take(lines.at(9), "peak_working_set_bytes", &peak) ||
        !Take(lines.at(10), "staging_bytes", &staging) ||
        !Take(lines.at(11), "last_checkpoint_step", &checkpoint) ||
        !Take(lines.at(12), "max_cfl_observed", &maxCfl) ||
        !Take(lines.at(13), "health", &health) ||
        !Take(lines.at(14), "terminal_status", &terminalStatus) ||
        !Take(lines.at(15), "terminal_code", &terminalCode) ||
        !Take(lines.at(16), "updated_at_utc", &updatedAt)) {
        result.error_ = QStringLiteral("telemetry field set or order is invalid");
        return result;
    }

    static const QRegularExpression idPattern(
        QStringLiteral("^[a-z0-9][a-z0-9._-]{0,47}$"));
    result.runId_ = QString::fromLatin1(runId);
    if (!idPattern.match(result.runId_).hasMatch() ||
        result.runId_ != expectedRunId) {
        result.error_ = QStringLiteral("telemetry run identity does not match request");
        return result;
    }
    const auto parsedSequence = Unsigned(sequence);
    const auto parsedElapsed = Unsigned(elapsed);
    const auto parsedWorking = Unsigned(working);
    const auto parsedPeak = Unsigned(peak);
    const auto parsedStaging = Unsigned(staging);
    const auto parsedCheckpoint = Unsigned(checkpoint);
    if (!parsedSequence || *parsedSequence == 0 || !parsedElapsed ||
        !parsedWorking || !parsedPeak || !parsedStaging || !parsedCheckpoint ||
        *parsedPeak < *parsedWorking) {
        result.error_ = QStringLiteral("telemetry integer fields are invalid");
        return result;
    }
    result.sequence_ = *parsedSequence;
    result.elapsedMilliseconds_ = *parsedElapsed;
    result.workingSetBytes_ = *parsedWorking;
    result.peakWorkingSetBytes_ = *parsedPeak;
    result.stagingBytes_ = *parsedStaging;
    result.lastCheckpointStep_ = *parsedCheckpoint;

    result.phase_ = QString::fromLatin1(phase);
    static const QSet<QString> phases{
        QStringLiteral("validating"), QStringLiteral("executing"),
        QStringLiteral("finalizing"), QStringLiteral("terminal")};
    if (!phases.contains(result.phase_)) {
        result.error_ = QStringLiteral("telemetry phase is invalid");
        return result;
    }
    bool progressValid = false;
    const auto parsedProgress = OptionalUnsigned(progress, &progressValid);
    bool etaValid = false;
    result.etaMilliseconds_ = OptionalUnsigned(eta, &etaValid);
    if (!progressValid || !etaValid ||
        (parsedProgress && *parsedProgress > 10000U)) {
        result.error_ = QStringLiteral("telemetry progress or ETA is invalid");
        return result;
    }
    if (parsedProgress)
        result.progressBasisPoints_ = static_cast<quint32>(*parsedProgress);

    if (maxCfl != "unknown") {
        static const QRegularExpression numberPattern(QStringLiteral(
            "^(?:0|[1-9][0-9]*)(?:\\.[0-9]+)?(?:[eE][+-]?[0-9]+)?$"));
        const QString token = QString::fromLatin1(maxCfl);
        bool converted = false;
        const double value = token.toDouble(&converted);
        if (!numberPattern.match(token).hasMatch() || !converted ||
            !std::isfinite(value) || value < 0.0) {
            result.error_ = QStringLiteral("telemetry CFL is invalid");
            return result;
        }
        result.maxCflObserved_ = value;
    }

    result.health_ = QString::fromLatin1(health);
    static const QSet<QString> healthStates{
        QStringLiteral("unknown"), QStringLiteral("nominal"),
        QStringLiteral("warning"), QStringLiteral("failed")};
    result.terminalStatus_ = QString::fromLatin1(terminalStatus);
    static const QSet<QString> terminalStates{
        QStringLiteral("none"), QStringLiteral("completed"),
        QStringLiteral("invalid_config"), QStringLiteral("invalid_input"),
        QStringLiteral("unsupported"), QStringLiteral("unstable"),
        QStringLiteral("non_finite"), QStringLiteral("io_failed"),
        QStringLiteral("cancelled"), QStringLiteral("timeout"),
        QStringLiteral("internal_error")};
    static const QRegularExpression codePattern(
        QStringLiteral("^(?:none|[a-z][a-z0-9_]{0,63})$"));
    result.terminalCode_ = QString::fromLatin1(terminalCode);
    if (!healthStates.contains(result.health_) ||
        !terminalStates.contains(result.terminalStatus_) ||
        !codePattern.match(result.terminalCode_).hasMatch() ||
        (result.phase_ == QStringLiteral("terminal")) !=
            (result.terminalStatus_ != QStringLiteral("none")) ||
        (result.terminalStatus_ == QStringLiteral("none")) !=
            (result.terminalCode_ == QStringLiteral("none"))) {
        result.error_ = QStringLiteral("telemetry health or terminal state is invalid");
        return result;
    }
    if (result.terminalStatus_ == QStringLiteral("completed") &&
        (!result.progressBasisPoints_ || *result.progressBasisPoints_ != 10000U ||
         !result.etaMilliseconds_ || *result.etaMilliseconds_ != 0U)) {
        result.error_ = QStringLiteral("completed telemetry is not at terminal progress");
        return result;
    }

    const QString timestamp = QString::fromLatin1(updatedAt);
    static const QRegularExpression utcPattern(
        QStringLiteral("^\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}Z$"));
    result.updatedAtUtc_ = QDateTime::fromString(timestamp, Qt::ISODate);
    if (!utcPattern.match(timestamp).hasMatch() || !result.updatedAtUtc_.isValid() ||
        result.updatedAtUtc_.timeSpec() != Qt::UTC) {
        result.error_ = QStringLiteral("telemetry UTC timestamp is invalid");
        return result;
    }
    result.admission_ = VersionedDocumentAdmission::Valid;
    return result;
}
