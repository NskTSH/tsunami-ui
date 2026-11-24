#include "GaugeSeries.h"
#include "GaugeDefinition.h"
#include "TerminalResultIndex.h"
#include "TerminalRunManifest.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStringDecoder>
#include <QtEndian>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace {
bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}
bool FiniteNumber(const QString& text, double& value)
{
    static const QRegularExpression number(
        QStringLiteral("^[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?$"));
    bool ok = false;
    value = text.toDouble(&ok);
    return ok && std::isfinite(value) && number.match(text).hasMatch();
}
bool CloseTime(double actual, double expected)
{
    return std::abs(actual - expected) <= 64.0 * std::numeric_limits<double>::epsilon() *
        std::max({1.0, std::abs(actual), std::abs(expected)});
}

bool Decimal(const QJsonValue& value, quint64& output)
{
    if (!value.isString()) return false;
    const QString text = value.toString();
    static const QRegularExpression integer(QStringLiteral("^(0|[1-9][0-9]*)$"));
    bool valid = false;
    output = text.toULongLong(&valid);
    return valid && integer.match(text).hasMatch();
}

struct ObservationContract
{
    bool present = false;
    QList<GaugeDefinition> points;
    quint64 interval = 0;
    quint64 steps = 0;
    quint64 sampleCount = 0;
    double stepSeconds = 0;
};

bool ReadObservationContract(const TerminalRunManifest& manifest, ObservationContract& result, QString* error)
{
    const QJsonValue outputValue = manifest.effectiveConfig().value(QStringLiteral("solver_output"));
    if (outputValue.isUndefined()) return true;
    if (!outputValue.isObject()) return Fail(error, QStringLiteral("Solver output metadata is invalid."));
    const auto output = outputValue.toObject();
    if (output.value(QStringLiteral("schema_version")).toDouble(-1) != 1 ||
        !output.value(QStringLiteral("gauge_request")).isObject())
        return Fail(error, QStringLiteral("Solver observation contract version or request is unsupported."));
    const auto request = output.value(QStringLiteral("gauge_request")).toObject();
    if (output.value(QStringLiteral("format")).toString() == QStringLiteral("nsktsh-solver-output-request") &&
        (output.value(QStringLiteral("steps")) != request.value(QStringLiteral("steps")) ||
         output.value(QStringLiteral("step_seconds_f64le")) != request.value(QStringLiteral("step_seconds_f64le"))))
        return Fail(error, QStringLiteral("Gauge request horizon differs from the solver output horizon."));
    static const QStringList keys{QStringLiteral("quantity"), QStringLiteral("units"), QStringLiteral("points"),
        QStringLiteral("sample_interval_steps"), QStringLiteral("evaluation_method"), QStringLiteral("steps"),
        QStringLiteral("step_seconds_f64le")};
    if (request.size() != keys.size() || std::any_of(keys.cbegin(), keys.cend(), [&](const auto& key) { return !request.contains(key); }) ||
        request.value(QStringLiteral("quantity")).toString() != QStringLiteral("water_surface_elevation") ||
        request.value(QStringLiteral("units")).toString() != QStringLiteral("m") ||
        !GaugeDefinitions::fromJson(request.value(QStringLiteral("points")), result.points, error) ||
        !Decimal(request.value(QStringLiteral("sample_interval_steps")), result.interval) ||
        !Decimal(request.value(QStringLiteral("steps")), result.steps) || !result.steps)
        return Fail(error, QStringLiteral("Solver observation request identities, units or cadence are invalid."));
    const double method = request.value(QStringLiteral("evaluation_method")).toDouble(-1);
    if (result.points.isEmpty() ? (method != 0 || result.interval != 0)
                               : (result.interval == 0 || (method != 1 && method != 2 && method != 3)))
        return Fail(error, QStringLiteral("Solver observation evaluation method is unsupported."));
    const QString bits = request.value(QStringLiteral("step_seconds_f64le")).toString();
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{16}$"));
    if (!hex.match(bits).hasMatch()) return Fail(error, QStringLiteral("Solver observation time representation is invalid."));
    const QByteArray bytes = QByteArray::fromHex(bits.toLatin1());
    result.stepSeconds = std::bit_cast<double>(qFromLittleEndian<quint64>(bytes.constData()));
    if (!std::isfinite(result.stepSeconds) || result.stepSeconds <= 0 ||
        !std::isfinite(result.stepSeconds * static_cast<double>(result.steps)))
        return Fail(error, QStringLiteral("Solver observation horizon is invalid."));
    if (!result.points.isEmpty()) {
        const quint64 multiples = result.steps / result.interval;
        const quint64 tail = result.steps % result.interval ? 1 : 0;
        if (multiples > std::numeric_limits<quint64>::max() - 1 - tail)
            return Fail(error, QStringLiteral("Solver observation sample count overflows."));
        result.sampleCount = multiples + 1 + tail;
    }
    result.present = true;
    return true;
}
}

bool GaugeSeries::loadRunPackage(const QString& packageDirectory,
                                 const QString& expectedRunId, QString* error,
                                 const QString& datasetId, const LoadControl& control,
                                 const QString& expectedManifestSha256)
{
    static const QRegularExpression hash(QStringLiteral("^[0-9a-f]{64}$"));
    if (!expectedManifestSha256.isEmpty() && !hash.match(expectedManifestSha256).hasMatch())
        return Fail(error, QStringLiteral("Expected gauge result manifest checksum is invalid."));
    const auto manifest = TerminalRunManifest::load(packageDirectory, expectedRunId,
        ManifestVerification::VerifyArtifacts, control);
    if (!manifest.isValid()) return Fail(error, manifest.error());
    if (!expectedManifestSha256.isEmpty() && manifest.manifestSha256() != expectedManifestSha256)
        return Fail(error, QStringLiteral("Gauge result manifest differs from the selected result package."));
    return load(manifest, error, datasetId, control);
}

bool GaugeSeries::load(const TerminalRunManifest& manifest, QString* error,
                       const QString& datasetId, const LoadControl& control)
{
    if (control.isCancelled()) return Fail(error, QStringLiteral("Gauge loading was cancelled."));
    if (!manifest.isValid()) return Fail(error, manifest.error());
    if (!manifest.succeeded() || !manifest.artifactsVerified())
        return Fail(error, QStringLiteral("Gauge results require a verified completed run."));
    ObservationContract observation;
    if (!ReadObservationContract(manifest, observation, error)) return false;
    const TerminalResultIndex index = TerminalResultIndex::load(manifest, control);
    if (!index.isValid()) return Fail(error, index.error());
    QList<TerminalResultDataset> candidates;
    qsizetype gaugeTableCount = 0;
    for (const auto& item : index.datasets()) {
        if (item.datasetType == QStringLiteral("point_gauge_timeseries")) ++gaugeTableCount;
        if (item.datasetType == QStringLiteral("point_gauge_timeseries") &&
            (datasetId.isEmpty() || item.id == datasetId)) candidates.append(item);
    }
    if (observation.present && observation.points.isEmpty())
        return Fail(error, gaugeTableCount ? QStringLiteral("Solver emitted an unsolicited gauge table for a disabled observation request.")
                                          : QStringLiteral("This run requested no gauge observations."));
    if (observation.present && gaugeTableCount != 1)
        return Fail(error, QStringLiteral("A typed observation request requires exactly one complete gauge table."));
    if (candidates.size() != 1)
        return Fail(error, QStringLiteral("Select exactly one indexed point-gauge time series."));
    const auto& metadata = candidates.front();
    if (metadata.orientation != QStringLiteral("observations_by_column_v1") ||
        metadata.dtype != QStringLiteral("csv_float64") ||
        metadata.units != QStringLiteral("time_seconds_and_water_surface_elevation_m") ||
        metadata.columns < 3 || metadata.columns > static_cast<quint64>(GaugeDefinitions::MaximumCount + 2))
        return Fail(error, QStringLiteral("Gauge series representation or units are unsupported."));
    const TerminalArtifact* artifact = nullptr;
    for (const auto& item : manifest.artifacts())
        if (item.id == metadata.artifactId) artifact = &item;
    if (!artifact || artifact->sizeBytes <= 0 || artifact->sizeBytes > MaximumCsvBytes)
        return Fail(error, QStringLiteral("Gauge series CSV is missing, empty or oversized."));
    QFile file(manifest.artifactPath(artifact->id));
    const QFileInfo info(file);
    if (!info.isFile() || info.isSymLink() || info.size() != artifact->sizeBytes ||
        !file.open(QIODevice::ReadOnly))
        return Fail(error, QStringLiteral("Gauge series artifact changed or cannot be read."));
    QByteArray bytes;
    if (!LoadIo::ReadDocument(file, MaximumCsvBytes, bytes, control, QStringLiteral("gauge-series")))
        return Fail(error, QStringLiteral("Gauge series read failed or was cancelled."));
    if (bytes.size() != artifact->sizeBytes || file.error() != QFile::NoError ||
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) != metadata.sha256)
        return Fail(error, QStringLiteral("Gauge series artifact hash or size mismatch."));
    if (!bytes.endsWith('\n') || bytes.contains('\r'))
        return Fail(error, QStringLiteral("Gauge series CSV must have canonical newlines."));
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString document = decoder.decode(bytes);
    if (decoder.hasError()) return Fail(error, QStringLiteral("Gauge series CSV is not UTF-8."));
    QStringList lines = document.split(QLatin1Char('\n'), Qt::KeepEmptyParts);
    lines.removeLast();
    if (lines.size() < 2 || static_cast<quint64>(lines.size() - 1) != metadata.rows)
        return Fail(error, QStringLiteral("Gauge series row count differs from its index."));
    const auto header = lines.takeFirst().split(QLatin1Char(','), Qt::KeepEmptyParts);
    if (static_cast<quint64>(header.size()) != metadata.columns ||
        header.at(0) != QStringLiteral("completed_step") || header.at(1) != QStringLiteral("time_seconds"))
        return Fail(error, QStringLiteral("Gauge series CSV header differs from its index."));
    GaugeSeries candidate;
    QList<GaugeDefinition> definitions;
    for (qsizetype column = 2; column < header.size(); ++column) {
        if (!header.at(column).endsWith(QStringLiteral("_eta_m")))
            return Fail(error, QStringLiteral("Only eta_m gauge columns are supported."));
        const QString id = header.at(column).chopped(6);
        definitions.append({id, 0.0, 0.0});
        candidate.gaugeIds_.append(id);
        candidate.values_.insert(id, {});
    }
    const QString definitionError = GaugeDefinitions::validate(definitions);
    if (!definitionError.isEmpty()) return Fail(error, definitionError);
    if (observation.present) {
        QStringList requestedIds;
        for (const auto& point : std::as_const(observation.points)) requestedIds.append(point.id);
        if (requestedIds != candidate.gaugeIds_ || observation.steps != metadata.timestep ||
            observation.sampleCount != static_cast<quint64>(lines.size()) ||
            !CloseTime(metadata.timeSeconds, static_cast<double>(observation.steps) * observation.stepSeconds))
            return Fail(error, QStringLiteral("Gauge table does not match its requested points, sample count or horizon."));
    }
    static const QRegularExpression integer(QStringLiteral("^(0|[1-9][0-9]*)$"));
    const double stepSeconds = observation.present ? observation.stepSeconds : metadata.timestep > 0
        ? metadata.timeSeconds / static_cast<double>(metadata.timestep) : 0.0;
    quint64 nextRequestedStep = 0;
    for (const auto& line : lines) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Gauge loading was cancelled."));
        const auto fields = line.split(QLatin1Char(','), Qt::KeepEmptyParts);
        if (fields.size() != header.size())
            return Fail(error, QStringLiteral("Gauge series CSV contains a truncated or oversized row."));
        bool stepOk = false;
        const quint64 step = fields.at(0).toULongLong(&stepOk);
        double seconds = 0.0;
        if (!stepOk || !integer.match(fields.at(0)).hasMatch() ||
            !FiniteNumber(fields.at(1), seconds) || seconds < 0.0 || step > metadata.timestep ||
            !CloseTime(seconds, static_cast<double>(step) * stepSeconds) ||
            (!candidate.completedSteps_.isEmpty() &&
             (step <= candidate.completedSteps_.last() || seconds <= candidate.timeSeconds_.last())))
            return Fail(error, QStringLiteral("Gauge series steps and physical times are inconsistent."));
        if (observation.present && step != nextRequestedStep)
            return Fail(error, QStringLiteral("Gauge series omitted or changed a requested sample step."));
        if (observation.present && step < observation.steps)
            nextRequestedStep = observation.interval >= observation.steps - step ? observation.steps : step + observation.interval;
        candidate.completedSteps_.append(step);
        candidate.timeSeconds_.append(seconds);
        for (qsizetype column = 2; column < fields.size(); ++column) {
            double value = 0.0;
            if (!FiniteNumber(fields.at(column), value))
                return Fail(error, QStringLiteral("Gauge series contains a non-finite or invalid eta."));
            candidate.values_[candidate.gaugeIds_.at(column - 2)].append(value);
        }
    }
    if (candidate.completedSteps_.last() != metadata.timestep ||
        !CloseTime(candidate.timeSeconds_.last(), metadata.timeSeconds))
        return Fail(error, QStringLiteral("Gauge series does not reach its indexed terminal state."));
    candidate.runId_ = manifest.runId();
    candidate.manifestSha256_ = manifest.manifestSha256();
    candidate.datasetId_ = metadata.id;
    candidate.horizontalCrs_ = metadata.horizontalCrs;
    candidate.verticalDatum_ = metadata.verticalDatum;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Gauge loading was cancelled."));
    *this = std::move(candidate);
    if (error) error->clear();
    return true;
}

bool GaugeSeries::exportCsv(const QString& path, const QStringList& selectedIds,
                            QString* error) const
{
    if (!isLoaded() || selectedIds.isEmpty())
        return Fail(error, QStringLiteral("Select one or more loaded gauge traces to export."));
    QSet<QString> unique;
    for (const QString& id : selectedIds) {
        if (!values_.contains(id) || unique.contains(id))
            return Fail(error, QStringLiteral("Gauge export selection is invalid or duplicated."));
        unique.insert(id);
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    QByteArray header("run_id,completed_step,time_seconds");
    for (const QString& id : selectedIds) header += ',' + id.toUtf8() + "_eta_m";
    header += '\n';
    if (file.write(header) != header.size()) return Fail(error, file.errorString());
    for (qsizetype row = 0; row < timeSeconds_.size(); ++row) {
        QByteArray line = runId_.toUtf8() + ',' + QByteArray::number(completedSteps_.at(row)) + ',' +
            QByteArray::number(timeSeconds_.at(row), 'g', 17);
        for (const QString& id : selectedIds)
            line += ',' + QByteArray::number(values_.value(id).at(row), 'g', 17);
        line += '\n';
        if (file.write(line) != line.size()) return Fail(error, file.errorString());
    }
    if (!file.commit()) return Fail(error, file.errorString());
    if (error) error->clear();
    return true;
}
