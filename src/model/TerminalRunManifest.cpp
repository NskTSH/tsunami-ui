#include "TerminalRunManifest.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <cmath>
#include <limits>

namespace {

bool ExactInteger(const QJsonValue& value, qint64& result)
{
    if (!value.isDouble())
        return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || std::floor(number) != number ||
        number < static_cast<double>(std::numeric_limits<qint64>::min()) ||
        number > static_cast<double>(std::numeric_limits<qint64>::max())) {
        return false;
    }
    result = static_cast<qint64>(number);
    return true;
}

bool SafeRelativePath(const QString& path)
{
    if (path.isEmpty() || !QDir::isRelativePath(path) || path.contains(QLatin1Char('\\')))
        return false;
    const auto parts = path.split(QLatin1Char('/'));
    for (const QString& part : parts) {
        if (part.isEmpty() || part == QStringLiteral(".") ||
            part == QStringLiteral("..")) {
            return false;
        }
    }
    return true;
}

bool ExactKeys(const QJsonObject& object, const QSet<QString>& expected)
{
    const QStringList keys = object.keys();
    const QSet<QString> actual(keys.cbegin(), keys.cend());
    return actual == expected;
}

int ExpectedExitCode(const QString& status)
{
    if (status == QStringLiteral("completed")) return 0;
    if (status == QStringLiteral("invalid_config")) return 2;
    if (status == QStringLiteral("invalid_input")) return 3;
    if (status == QStringLiteral("unsupported")) return 4;
    if (status == QStringLiteral("unstable")) return 10;
    if (status == QStringLiteral("non_finite")) return 11;
    if (status == QStringLiteral("io_failed")) return 20;
    if (status == QStringLiteral("cancelled")) return 30;
    if (status == QStringLiteral("timeout")) return 31;
    return 70;
}

} // namespace

TerminalRunManifest TerminalRunManifest::load(const QString& packageDirectory,
                                              const QString& expectedRunId,
                                              const ManifestVerification verification,
                                              const LoadControl& control)
{
    TerminalRunManifest result;
    if (control.isCancelled()) {
        result.error_ = QStringLiteral("result loading cancelled");
        return result;
    }
    result.packageDirectory_ = QFileInfo(packageDirectory).absoluteFilePath();
    const QString manifestPath =
        QDir(result.packageDirectory_).filePath(QStringLiteral("run_manifest.json"));
    const QFileInfo info(manifestPath);
    if (!info.exists() || !info.isFile() || info.isSymLink() ||
        info.size() <= 0 || info.size() > MaximumDocumentBytes) {
        result.admission_ = info.exists()
            ? VersionedDocumentAdmission::Unsafe
            : VersionedDocumentAdmission::Missing;
        result.error_ = QStringLiteral("terminal manifest is missing, unsafe, empty, or oversized");
        return result;
    }

    QFile file(manifestPath);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error_ = QStringLiteral("terminal manifest cannot be opened: %1")
            .arg(file.errorString());
        return result;
    }
    QByteArray bytes;
    if (!LoadIo::ReadDocument(file, MaximumDocumentBytes, bytes, control,
                              QStringLiteral("manifest_read")) || bytes.size() != info.size()) {
        result.error_ = control.isCancelled() ? QStringLiteral("result loading cancelled")
            : QStringLiteral("terminal manifest could not be read completely");
        return result;
    }
    result.manifestSha256_ = QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        result.error_ = QStringLiteral("terminal manifest JSON is invalid: %1")
            .arg(parseError.errorString());
        return result;
    }
    const QJsonObject root = document.object();
    qint64 schemaVersion = 0;
    if (!ExactInteger(root.value(QStringLiteral("schema_version")), schemaVersion)) {
        result.error_ = QStringLiteral("terminal manifest schema version is invalid");
        return result;
    }
    result.admission_ = ClassifySchemaVersion(schemaVersion, SchemaVersion);
    if (IsUnsupportedVersion(result.admission_)) {
        result.error_ = QStringLiteral("terminal manifest schema version %1 is %2 than supported version %3")
            .arg(schemaVersion)
            .arg(schemaVersion > SchemaVersion
                     ? QStringLiteral("newer") : QStringLiteral("older"))
            .arg(SchemaVersion);
        return result;
    }
    result.admission_ = VersionedDocumentAdmission::Corrupt;
    if (!ExactKeys(root, {
            QStringLiteral("artifacts"), QStringLiteral("build"),
            QStringLiteral("effective_config"), QStringLiteral("finished_at_utc"),
            QStringLiteral("run_id"), QStringLiteral("runtime"),
            QStringLiteral("schema_version"), QStringLiteral("started_at_utc"),
            QStringLiteral("terminal_outcome")})) {
        result.error_ = QStringLiteral("terminal manifest root fields do not match schema v1");
        return result;
    }
    if (!root.value(QStringLiteral("run_id")).isString()) {
        result.error_ = QStringLiteral("terminal manifest run_id is missing");
        return result;
    }
    if (!root.value(QStringLiteral("effective_config")).isObject()) {
        result.error_ = QStringLiteral("terminal manifest effective_config is not an object");
        return result;
    }
    result.effectiveConfig_ = root.value(QStringLiteral("effective_config")).toObject();
    // Recognized v2/v3 producers cannot opt into legacy admission by deleting or
    // relabelling their typed request. Check the same immutable parsed bytes
    // here so the rule applies to raster, gauge and native readers alike.
    const auto producerInterface = root.value(QStringLiteral("build")).toObject().value(QStringLiteral("interface")).toString();
    if (producerInterface == QStringLiteral("nsktsh-solver-c-abi-v2") || producerInterface == QStringLiteral("nsktsh-solver-c-abi-v3")) {
        const int abi = producerInterface == QStringLiteral("nsktsh-solver-c-abi-v3") ? 3 : 2;
        const auto policy = result.effectiveConfig_.value(QStringLiteral("solver_output"));
        const auto output = policy.toObject();
        if (!policy.isObject() || output.value(QStringLiteral("format")).toString() !=
                QStringLiteral("nsktsh-solver-output-request") ||
            output.value(QStringLiteral("schema_version")) != QJsonValue(1) ||
            output.value(QStringLiteral("abi_version")) != QJsonValue(abi) ||
            (abi == 3 && !output.value(QStringLiteral("building_load_request")).isObject()) ||
            (abi == 2 && output.contains(QStringLiteral("building_load_request")))) {
            result.error_ = QStringLiteral("Solver ABI v%1 result is missing its valid typed output request.").arg(abi);
            return result;
        }
    }
    result.runId_ = root.value(QStringLiteral("run_id")).toString();
    static const QRegularExpression runIdPattern(
        QStringLiteral("^[a-z0-9][a-z0-9._-]{0,47}$"));
    if (!runIdPattern.match(result.runId_).hasMatch()) {
        result.error_ = QStringLiteral("terminal manifest run_id is invalid");
        return result;
    }
    if (!expectedRunId.isEmpty() && result.runId_ != expectedRunId) {
        result.error_ = QStringLiteral("terminal manifest run_id does not match the request");
        return result;
    }

    const QJsonValue outcomeValue = root.value(QStringLiteral("terminal_outcome"));
    if (!outcomeValue.isObject()) {
        result.error_ = QStringLiteral("terminal outcome is missing");
        return result;
    }
    const QJsonObject outcome = outcomeValue.toObject();
    if (!ExactKeys(outcome, {
            QStringLiteral("code"), QStringLiteral("details"),
            QStringLiteral("exit_code"), QStringLiteral("message"),
            QStringLiteral("status")})) {
        result.error_ = QStringLiteral("terminal outcome fields do not match schema v1");
        return result;
    }
    if (!outcome.value(QStringLiteral("status")).isString() ||
        !outcome.value(QStringLiteral("code")).isString() ||
        !outcome.value(QStringLiteral("message")).isString()) {
        result.error_ = QStringLiteral("terminal outcome text fields are invalid");
        return result;
    }
    result.status_ = outcome.value(QStringLiteral("status")).toString();
    result.code_ = outcome.value(QStringLiteral("code")).toString();
    result.message_ = outcome.value(QStringLiteral("message")).toString();
    qint64 exitCode = 0;
    if (!ExactInteger(outcome.value(QStringLiteral("exit_code")), exitCode) ||
        exitCode < std::numeric_limits<int>::min() ||
        exitCode > std::numeric_limits<int>::max()) {
        result.error_ = QStringLiteral("terminal outcome exit_code is invalid");
        return result;
    }
    result.exitCode_ = static_cast<int>(exitCode);
    static const QSet<QString> admittedStatuses{
        QStringLiteral("completed"), QStringLiteral("invalid_config"),
        QStringLiteral("invalid_input"),
        QStringLiteral("unsupported"), QStringLiteral("unstable"),
        QStringLiteral("non_finite"), QStringLiteral("io_failed"),
        QStringLiteral("cancelled"), QStringLiteral("timeout"),
        QStringLiteral("internal_error"),
    };
    if (!admittedStatuses.contains(result.status_)) {
        result.error_ = QStringLiteral("terminal outcome status is unknown");
        return result;
    }
    if (result.exitCode_ != ExpectedExitCode(result.status_)) {
        result.error_ = QStringLiteral("terminal outcome status and exit_code disagree");
        return result;
    }
    if (result.code_.isEmpty() || result.message_.isEmpty() ||
        (result.status_ == QStringLiteral("completed") &&
         result.code_ != QStringLiteral("completed"))) {
        result.error_ = QStringLiteral("terminal outcome code or message is invalid");
        return result;
    }

    const QJsonValue artifactsValue = root.value(QStringLiteral("artifacts"));
    if (!artifactsValue.isArray()) {
        result.error_ = QStringLiteral("terminal artifact ledger is missing");
        return result;
    }
    static const QRegularExpression shaPattern(QStringLiteral("^[0-9a-f]{64}$"));
    QSet<QString> ids;
    QSet<QString> paths;
    for (const QJsonValue& value : artifactsValue.toArray()) {
        if (control.isCancelled()) {
            result.error_ = QStringLiteral("result loading cancelled");
            return result;
        }
        if (!value.isObject()) {
            result.error_ = QStringLiteral("terminal artifact entry is not an object");
            return result;
        }
        const QJsonObject object = value.toObject();
        if (!ExactKeys(object, {
                QStringLiteral("dtype"), QStringLiteral("id"),
                QStringLiteral("media_type"), QStringLiteral("path"),
                QStringLiteral("required"), QStringLiteral("sha256"),
                QStringLiteral("shape"), QStringLiteral("size_bytes")})) {
            result.error_ = QStringLiteral("terminal artifact fields do not match schema v1");
            return result;
        }
        if (!object.value(QStringLiteral("id")).isString() ||
            !object.value(QStringLiteral("path")).isString() ||
            !object.value(QStringLiteral("media_type")).isString() ||
            !object.value(QStringLiteral("sha256")).isString() ||
            !object.value(QStringLiteral("shape")).isArray() ||
            !object.value(QStringLiteral("dtype")).isString() ||
            !object.value(QStringLiteral("required")).isBool()) {
            result.error_ = QStringLiteral("terminal artifact fields are invalid");
            return result;
        }
        TerminalArtifact artifact;
        artifact.id = object.value(QStringLiteral("id")).toString();
        artifact.relativePath = object.value(QStringLiteral("path")).toString();
        artifact.mediaType = object.value(QStringLiteral("media_type")).toString();
        artifact.sha256 = object.value(QStringLiteral("sha256")).toString();
        artifact.dtype = object.value(QStringLiteral("dtype")).toString();
        artifact.required = object.value(QStringLiteral("required")).toBool();
        if (artifact.id.isEmpty() || ids.contains(artifact.id) ||
            paths.contains(artifact.relativePath) ||
            !SafeRelativePath(artifact.relativePath) ||
            artifact.mediaType.isEmpty() || artifact.dtype.isEmpty() ||
            !shaPattern.match(artifact.sha256).hasMatch()) {
            result.error_ = QStringLiteral("terminal artifact identity is invalid or duplicated");
            return result;
        }
        qint64 size = 0;
        if (!ExactInteger(object.value(QStringLiteral("size_bytes")), size) || size < 0) {
            result.error_ = QStringLiteral("terminal artifact size is invalid");
            return result;
        }
        artifact.sizeBytes = size;
        for (const QJsonValue& dimensionValue :
             object.value(QStringLiteral("shape")).toArray()) {
            qint64 dimension = 0;
            if (!ExactInteger(dimensionValue, dimension) || dimension <= 0) {
                result.error_ = QStringLiteral("terminal artifact shape is invalid");
                return result;
            }
            artifact.shape.append(static_cast<quint64>(dimension));
        }
        if (artifact.shape.isEmpty() || (artifact.required && artifact.sizeBytes == 0)) {
            result.error_ = QStringLiteral("terminal artifact shape or required size is invalid");
            return result;
        }
        ids.insert(artifact.id);
        paths.insert(artifact.relativePath);
        if (verification == ManifestVerification::VerifyArtifacts) {
            const QFileInfo artifactInfo(
                QDir(result.packageDirectory_).filePath(artifact.relativePath));
            if (!artifactInfo.exists() || !artifactInfo.isFile() ||
                artifactInfo.isSymLink() || artifactInfo.size() != artifact.sizeBytes) {
                result.error_ = QStringLiteral("terminal artifact is missing or its size changed: %1")
                    .arg(artifact.id);
                return result;
            }
            QFile artifactFile(artifactInfo.absoluteFilePath());
            if (!artifactFile.open(QIODevice::ReadOnly) ||
                LoadIo::HashFile(artifactFile, control, QStringLiteral("artifact_hash")) != artifact.sha256) {
                result.error_ = control.isCancelled() ? QStringLiteral("result loading cancelled")
                    : QStringLiteral("terminal artifact hash changed: %1").arg(artifact.id);
                return result;
            }
        }
        result.artifacts_.append(artifact);
    }
    if (control.isCancelled()) {
        result.error_ = QStringLiteral("result loading cancelled");
        return result;
    }
    result.artifactsVerified_ =
        verification == ManifestVerification::VerifyArtifacts;
    result.admission_ = VersionedDocumentAdmission::Valid;
    return result;
}

bool TerminalRunManifest::succeeded() const
{
    return isValid() && status_ == QStringLiteral("completed") && exitCode_ == 0;
}

QString TerminalRunManifest::artifactPath(const QString& id) const
{
    for (const TerminalArtifact& artifact : artifacts_) {
        if (artifact.id == id)
            return QDir(packageDirectory_).filePath(artifact.relativePath);
    }
    return {};
}
