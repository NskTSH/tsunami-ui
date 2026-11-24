#include "TerminalResultIndex.h"

#include "TerminalRunManifest.h"

#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace {

bool ParseUnsigned(const QString& value, quint64& result)
{
    static const QRegularExpression digits(QStringLiteral("^(0|[1-9][0-9]*)$"));
    if (!digits.match(value).hasMatch())
        return false;
    bool ok = false;
    result = value.toULongLong(&ok, 10);
    return ok;
}

bool ParseNumber(const QString& value, double& result)
{
    bool ok = false;
    result = QLocale::c().toDouble(value, &ok);
    return ok && std::isfinite(result) && result >= 0.0;
}

bool PlainValue(const QString& value)
{
    return !value.isEmpty() && value.size() <= 4096 &&
        !value.contains(QLatin1Char('\n')) &&
        !value.contains(QLatin1Char('\r')) &&
        !value.contains(QLatin1Char('='));
}

const TerminalArtifact* FindArtifact(
    const TerminalRunManifest& manifest,
    const QString& id)
{
    for (const TerminalArtifact& artifact : manifest.artifacts()) {
        if (artifact.id == id)
            return &artifact;
    }
    return nullptr;
}

} // namespace

TerminalResultIndex TerminalResultIndex::load(const TerminalRunManifest& manifest,
                                              const LoadControl& control)
{
    TerminalResultIndex result;
    if (control.isCancelled()) {
        result.error_ = QStringLiteral("result loading cancelled");
        return result;
    }
    if (!manifest.isValid() || !manifest.artifactsVerified()) {
        result.error_ = QStringLiteral(
            "terminal manifest and artifacts must be verified before indexing results");
        return result;
    }
    const TerminalArtifact* indexArtifact = FindArtifact(
        manifest, QStringLiteral("result_index"));
    if (indexArtifact == nullptr ||
        indexArtifact->dtype != QStringLiteral("result-index-v1") ||
        indexArtifact->shape.size() != 1 || indexArtifact->shape.front() == 0 ||
        indexArtifact->sizeBytes <= 0 ||
        indexArtifact->sizeBytes > MaximumDocumentBytes) {
        result.error_ = QStringLiteral("result_index artifact contract is missing or invalid");
        return result;
    }
    const QString path = manifest.artifactPath(indexArtifact->id);
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile() || info.isSymLink() ||
        info.size() != indexArtifact->sizeBytes) {
        result.error_ = QStringLiteral("result_index artifact changed after manifest admission");
        return result;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error_ = QStringLiteral("result_index cannot be opened: %1")
            .arg(file.errorString());
        return result;
    }
    QByteArray bytes;
    if (!LoadIo::ReadDocument(file, MaximumDocumentBytes, bytes, control,
                              QStringLiteral("index_read")) ||
        bytes.size() != info.size() || !bytes.endsWith('\n')) {
        result.error_ = control.isCancelled() ? QStringLiteral("result loading cancelled")
            : QStringLiteral("result_index is incomplete, changed, or lacks a terminal newline");
        return result;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (qsizetype offset = 0; offset < bytes.size(); offset += LoadIo::ChunkBytes) {
        if (control.isCancelled()) {
            result.error_ = QStringLiteral("result loading cancelled");
            return result;
        }
        hash.addData(QByteArrayView(bytes).sliced(offset,
            qMin(static_cast<qsizetype>(LoadIo::ChunkBytes), bytes.size() - offset)));
    }
    if (QString::fromLatin1(hash.result().toHex()) != indexArtifact->sha256) {
        result.error_ = QStringLiteral("result_index checksum changed after manifest admission");
        return result;
    }
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString document = decoder.decode(bytes);
    if (decoder.hasError()) {
        result.error_ = QStringLiteral("result_index is not valid UTF-8");
        return result;
    }
    QStringList lines = document.split(QLatin1Char('\n'), Qt::KeepEmptyParts);
    lines.removeLast();
    if (lines.isEmpty() || lines.takeFirst() != QStringLiteral("NSKTSH-RESULT-INDEX-V1")) {
        result.error_ = QStringLiteral("result_index magic is missing or unsupported");
        return result;
    }
    QMap<QString, QString> fields;
    for (const QString& line : lines) {
        if (control.isCancelled()) {
            result.error_ = QStringLiteral("result loading cancelled");
            return result;
        }
        const qsizetype equals = line.indexOf(QLatin1Char('='));
        if (line.isEmpty() || line.contains(QLatin1Char('\r')) || equals <= 0 ||
            equals == line.size() - 1 ||
            line.indexOf(QLatin1Char('='), equals + 1) >= 0 ||
            fields.contains(line.left(equals))) {
            result.error_ = QStringLiteral("result_index line or key is invalid");
            return result;
        }
        fields.insert(line.left(equals), line.mid(equals + 1));
    }
    const auto take = [&](const QString& key, QString& value) {
        const auto found = fields.find(key);
        if (found == fields.end())
            return false;
        value = found.value();
        fields.erase(found);
        return true;
    };
    QString schemaText;
    QString countText;
    if (!take(QStringLiteral("schema_version"), schemaText) ||
        !take(QStringLiteral("run_id"), result.runId_) ||
        !take(QStringLiteral("dataset_count"), countText)) {
        result.error_ = QStringLiteral("result_index identity fields are missing");
        return result;
    }
    quint64 schema = 0;
    quint64 count = 0;
    if (!ParseUnsigned(schemaText, schema) || schema != SchemaVersion ||
        !ParseUnsigned(countText, count) || count == 0 || count > 100000 ||
        count != indexArtifact->shape.front() || result.runId_ != manifest.runId()) {
        result.error_ = QStringLiteral("result_index identity does not match the terminal manifest");
        return result;
    }

    QSet<QString> ids;
    QSet<QString> artifactIds;
    static const QRegularExpression shaPattern(QStringLiteral("^[0-9a-f]{64}$"));
    for (quint64 position = 0; position < count; ++position) {
        if (control.isCancelled()) {
            result.error_ = QStringLiteral("result loading cancelled");
            return result;
        }
        const QString prefix = QStringLiteral("dataset.%1.").arg(position);
        TerminalResultDataset dataset;
        QString timestep;
        QString time;
        QString rows;
        QString columns;
        if (!take(prefix + QStringLiteral("id"), dataset.id) ||
            !take(prefix + QStringLiteral("artifact_id"), dataset.artifactId) ||
            !take(prefix + QStringLiteral("dataset_type"), dataset.datasetType) ||
            !take(prefix + QStringLiteral("timestep"), timestep) ||
            !take(prefix + QStringLiteral("time_seconds"), time) ||
            !take(prefix + QStringLiteral("rows"), rows) ||
            !take(prefix + QStringLiteral("columns"), columns) ||
            !take(prefix + QStringLiteral("orientation"), dataset.orientation) ||
            !take(prefix + QStringLiteral("dtype"), dataset.dtype) ||
            !take(prefix + QStringLiteral("units"), dataset.units) ||
            !take(prefix + QStringLiteral("horizontal_crs"), dataset.horizontalCrs) ||
            !take(prefix + QStringLiteral("vertical_datum"), dataset.verticalDatum) ||
            !take(prefix + QStringLiteral("sha256"), dataset.sha256) ||
            !ParseUnsigned(timestep, dataset.timestep) ||
            !ParseNumber(time, dataset.timeSeconds) ||
            !ParseUnsigned(rows, dataset.rows) || dataset.rows == 0 ||
            !ParseUnsigned(columns, dataset.columns) || dataset.columns == 0) {
            result.error_ = QStringLiteral("result_index dataset fields are incomplete or invalid");
            return result;
        }
        const QString plainValues[]{
            dataset.id, dataset.artifactId, dataset.datasetType,
            dataset.orientation, dataset.dtype, dataset.units,
            dataset.horizontalCrs, dataset.verticalDatum};
        if (!std::all_of(std::begin(plainValues), std::end(plainValues), PlainValue) ||
            ids.contains(dataset.id) || artifactIds.contains(dataset.artifactId) ||
            !shaPattern.match(dataset.sha256).hasMatch()) {
            result.error_ = QStringLiteral("result_index dataset identity is invalid or unsupported");
            return result;
        }
        const TerminalArtifact* artifact = FindArtifact(manifest, dataset.artifactId);
        if (artifact == nullptr || artifact->sha256 != dataset.sha256 ||
            artifact->shape.size() != 2 || artifact->shape[0] != dataset.rows ||
            artifact->shape[1] != dataset.columns) {
            result.error_ = QStringLiteral("result_index dataset disagrees with artifact ledger: %1")
                .arg(dataset.id);
            return result;
        }
        const bool rasterContract =
            dataset.orientation == QStringLiteral("x_rows_y_columns") &&
            dataset.dtype == QStringLiteral("float64") &&
            artifact->dtype == QStringLiteral("float64-text-matrix");
        const bool gaugeContract =
            dataset.datasetType == QStringLiteral("point_gauge_timeseries") &&
            dataset.orientation == QStringLiteral("observations_by_column_v1") &&
            dataset.dtype == QStringLiteral("csv_float64") &&
            artifact->dtype == QStringLiteral("point-gauge-timeseries-v1");
        const bool buildingContract =
            dataset.datasetType == QStringLiteral("building_load_timeseries") &&
            dataset.orientation == QStringLiteral("building_loads_by_object_v1") &&
            dataset.dtype == QStringLiteral("csv_float64") &&
            dataset.units == QStringLiteral("time_seconds_force_N_moment_Nm") &&
            artifact->dtype == QStringLiteral("building-load-timeseries-v1") && artifact->required;
        if (!rasterContract && !gaugeContract && !buildingContract) {
            result.error_ = QStringLiteral(
                "result_index dataset representation is unsupported: %1")
                .arg(dataset.id);
            return result;
        }
        if ((dataset.datasetType.contains(QStringLiteral("inundation")) ||
             dataset.datasetType.contains(QStringLiteral("runup"))) &&
            (dataset.horizontalCrs.contains(QStringLiteral("unspecified")) ||
             dataset.verticalDatum.contains(QStringLiteral("unspecified")))) {
            result.error_ = QStringLiteral("coastal result lacks authoritative CRS or vertical datum");
            return result;
        }
        ids.insert(dataset.id);
        artifactIds.insert(dataset.artifactId);
        result.datasets_.append(std::move(dataset));
    }
    if (!fields.isEmpty()) {
        result.error_ = QStringLiteral("result_index contains unknown fields");
        return result;
    }
    return result;
}
