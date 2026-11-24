#include "RunDiagnostics.h"
#include "TerminalRunManifest.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <cmath>
#include <utility>

namespace {
bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool Count(const QJsonValue& value)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    return std::isfinite(number) && number >= 0 && number <= 9007199254740991.0 &&
        std::floor(number) == number;
}
}

std::optional<double> RunDiagnostics::number(const QString& key) const
{
    const auto value = values.value(key);
    if (!value.isDouble() || !std::isfinite(value.toDouble())) return std::nullopt;
    return value.toDouble();
}

QString RunDiagnostics::text(const QString& key) const
{
    return values.value(key).toString();
}

bool RunDiagnostics::load(const TerminalRunManifest& manifest, RunDiagnostics& output,
                          QString* error, const LoadControl& control)
{
    RunDiagnostics candidate;
    const TerminalArtifact* selected = nullptr;
    for (const auto& artifact : manifest.artifacts()) {
        if (artifact.id != QStringLiteral("diagnostics_summary") &&
            artifact.id != QStringLiteral("hierarchy_diagnostics")) continue;
        if (selected) return Fail(error, QStringLiteral("Result package has ambiguous run diagnostics."));
        selected = &artifact;
    }
    if (!selected) {
        candidate.unavailableReason = QStringLiteral("This package does not publish run diagnostics.");
        output = std::move(candidate);
        return true;
    }
    if (!manifest.artifactsVerified())
        return Fail(error, QStringLiteral("Run diagnostics require a verified terminal artifact ledger."));
    candidate.artifactId = selected->id;
    const QString path = manifest.artifactPath(selected->id);
    const QFileInfo info(path);
    if (selected->sizeBytes <= 0 || selected->sizeBytes > MaximumBytes ||
        !info.isFile() || info.isSymLink() || info.size() != selected->sizeBytes)
        return Fail(error, QStringLiteral("Run diagnostics artifact is unsafe or exceeds 1 MiB."));
    QFile file(path);
    QByteArray bytes;
    if (!file.open(QIODevice::ReadOnly) ||
        !LoadIo::ReadDocument(file, MaximumBytes, bytes, control, QStringLiteral("run_diagnostics_read")) ||
        bytes.size() != selected->sizeBytes ||
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) != selected->sha256)
        return Fail(error, control.isCancelled() ? QStringLiteral("Run diagnostics loading cancelled.")
            : QStringLiteral("Run diagnostics artifact failed checksum verification."));
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return Fail(error, QStringLiteral("Run diagnostics must be a JSON object."));
    const auto object = document.object();
    if (!Count(object.value(QStringLiteral("schema_version"))))
        return Fail(error, QStringLiteral("Run diagnostics schema version is invalid."));
    if (object.value(QStringLiteral("schema_version")).toDouble() != 1.0) {
        candidate.unavailableReason = QStringLiteral("This run diagnostics schema is not supported.");
        output = std::move(candidate);
        return true;
    }
    for (const auto* key : {"accepted_steps", "accepted_internal_steps", "completed_steps", "internal_steps",
             "rejected_steps", "rejected_trial_steps", "rejected_internal_steps", "total_grid_updates",
             "initial_elements", "maximum_elements", "final_elements", "elements", "nodes",
             "mesh_epochs", "refined_parents", "coarsened_parents", "degrees_of_freedom", "level_count",
             "active_leaf_count", "temporal_order"}) {
        const auto value = object.value(QLatin1String(key));
        if (!value.isUndefined() && !value.isNull() && !Count(value))
            return Fail(error, QStringLiteral("Run diagnostics count is invalid: %1").arg(QLatin1String(key)));
    }
    for (const auto* key : {"time_seconds", "max_cfl_observed", "initial_volume_m3", "final_volume_m3",
             "relative_volume_error", "maximum_relative_volume_error", "volume_delta_m3",
             "maximum_regrid_volume_delta_m3", "maximum_mass_balance_error_m3", "maximum_interface_flux_residual_m3"}) {
        const auto value = object.value(QLatin1String(key));
        if (!value.isUndefined() && !value.isNull() &&
            (!value.isDouble() || !std::isfinite(value.toDouble())))
            return Fail(error, QStringLiteral("Run diagnostics measurement is invalid: %1").arg(QLatin1String(key)));
    }
    for (const auto* key : {"time_seconds", "max_cfl_observed", "initial_volume_m3", "final_volume_m3",
             "maximum_relative_volume_error", "maximum_regrid_volume_delta_m3", "maximum_mass_balance_error_m3",
             "maximum_interface_flux_residual_m3"}) {
        const auto value = object.value(QLatin1String(key));
        if (value.isDouble() && value.toDouble() < 0.0)
            return Fail(error, QStringLiteral("Run diagnostics measurement must be nonnegative: %1").arg(QLatin1String(key)));
    }
    const auto levels = object.value(QStringLiteral("per_level_steps"));
    if (!levels.isUndefined() && !levels.isNull()) {
        if (!levels.isArray() || levels.toArray().size() > 32)
            return Fail(error, QStringLiteral("Run diagnostics level updates are invalid."));
        QSet<QString> ids;
        for (const auto& value : levels.toArray()) {
            const auto level = value.toObject();
            const QString id = level.value(QStringLiteral("level_id")).toString();
            if (!value.isObject() || id.isEmpty() || id.size() > 64 || ids.contains(id) ||
                !Count(level.value(QStringLiteral("steps"))))
                return Fail(error, QStringLiteral("Run diagnostics level update is invalid."));
            ids.insert(id);
        }
    }
    candidate.values = object;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Run diagnostics loading cancelled."));
    output = std::move(candidate);
    return true;
}
