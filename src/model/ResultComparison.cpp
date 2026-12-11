#include "ResultComparison.h"
#include "SolverGridProvenance.h"
#include "solver/PreparedBuildingGeometry.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

QString Number(double value)
{
    return std::isfinite(value) ? QString::number(value, 'g', 17)
                              : QStringLiteral("unknown");
}

QString Csv(QString value)
{
    value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + value + QLatin1Char('"');
}

bool ValidFrame(const FrameData& frame, bool requireFinite = true)
{
    if (frame.rows <= 0 || frame.cols <= 0 ||
        frame.values.size() != static_cast<size_t>(frame.rows) * static_cast<size_t>(frame.cols))
        return false;
    return !requireFinite || std::all_of(frame.values.begin(), frame.values.end(),
                       [](double value) { return std::isfinite(value); });
}

bool ValidInput(const ResultComparisonInput& input)
{
    const auto& m = input.metadata;
    if (!input.frame || m.rows == 0 || m.columns == 0 ||
        m.rows > static_cast<quint64>(std::numeric_limits<int>::max()) ||
        m.columns > static_cast<quint64>(std::numeric_limits<int>::max())) return false;
    // The renderer may have transposed the admitted x-rows/y-columns matrix.
    // Both operands must still have the same displayed shape below.
    const bool admittedShape =
        (input.frame->rows == static_cast<int>(m.rows) && input.frame->cols == static_cast<int>(m.columns)) ||
        (input.frame->rows == static_cast<int>(m.columns) && input.frame->cols == static_cast<int>(m.rows));
    return !input.runId.isEmpty() && !input.gridIdentity.isEmpty() && input.frame &&
        admittedShape && ValidFrame(*input.frame, false) && !m.datasetType.isEmpty() && !m.orientation.isEmpty() &&
        m.dtype == QStringLiteral("float64") && !m.units.isEmpty() &&
        m.units != QStringLiteral("unknown") && !m.horizontalCrs.isEmpty() &&
        !m.verticalDatum.isEmpty() && std::isfinite(m.timeSeconds) && m.timeSeconds >= 0.0 &&
        m.rows > 0 && m.columns > 0 && std::isfinite(input.cellArea) && input.cellArea > 0 &&
        (input.areaUnits == QStringLiteral("m2") || input.areaUnits == QStringLiteral("cell2")) &&
        (!input.validMask || input.validMask->size() == input.frame->values.size());
}
}

AnalysisContext AnalysisContext::fromDataset(const QString& run,
                                              const TerminalResultDataset& metadata,
                                              const QString& identity)
{
    AnalysisContext context;
    context.runId = run;
    context.datasetId = metadata.id;
    context.sourceDatasetId = metadata.id;
    context.field = metadata.datasetType;
    context.units = metadata.units;
    context.horizontalCrs = metadata.horizontalCrs;
    context.verticalDatum = metadata.verticalDatum;
    context.gridIdentity = identity;
    context.timeSeconds = metadata.timeSeconds;
    return context;
}

QString AnalysisContext::caption() const
{
    TerminalResultDataset metadata;
    metadata.datasetType = field;
    const QString time = (metadata.isAccumulated() ? QCoreApplication::translate("AnalysisContext", "accumulated through %1 s")
        : metadata.isStatic() ? QCoreApplication::translate("AnalysisContext", "evidence through %1 s") : QCoreApplication::translate("AnalysisContext", "t=%1 s"))
        .arg(Number(timeSeconds));
    QString caption = QCoreApplication::translate("AnalysisContext", "Run: %1 | %2 [%3] | %4 | Dataset: %5")
        .arg(runId, field, units, time, datasetId);
    if (!referenceRunId.isEmpty()) caption += QCoreApplication::translate("AnalysisContext", " | Reference: %1").arg(referenceRunId);
    if (!operation.isEmpty()) caption += QStringLiteral(" | %1").arg(operation);
    if (!sourceManifestSha256.isEmpty()) caption += QCoreApplication::translate("AnalysisContext", " | Source manifest: %1").arg(sourceManifestSha256);
    if (!referenceManifestSha256.isEmpty()) caption += QCoreApplication::translate("AnalysisContext", " | Reference manifest: %1").arg(referenceManifestSha256);
    if (!comparisonNorms.isEmpty()) caption += QStringLiteral(" | L1=%1 [%2]; L2=%3 [%4]; RMS=%5 [%6]")
        .arg(Number(comparisonNorms.value("l1").toDouble()), comparisonNorms.value("l1_units").toString(),
             Number(comparisonNorms.value("l2").toDouble()), comparisonNorms.value("l2_units").toString(),
             Number(comparisonNorms.value("rms").toDouble()), units);
    caption += QCoreApplication::translate("AnalysisContext", " | CRS: %1 | Datum: %2").arg(horizontalCrs, verticalDatum);
    if (metadata.requiresInundationMask())
        caption += QCoreApplication::translate("AnalysisContext", " | Values apply only where land and inundation-extent masks are 1; zero outside is not an observed value");
    return caption;
}

QJsonObject AnalysisContext::toJson() const
{
    TerminalResultDataset metadata;
    metadata.datasetType = field;
    return {{QStringLiteral("run_id"), runId},
            {QStringLiteral("source_manifest_sha256"), sourceManifestSha256},
            {QStringLiteral("reference_manifest_sha256"), referenceManifestSha256},
            {QStringLiteral("source_dataset_id"), sourceDatasetId}, {QStringLiteral("reference_dataset_id"), referenceDatasetId},
            {QStringLiteral("distance_units"), distanceUnits}, {QStringLiteral("distance_basis"), distanceBasis},
            {QStringLiteral("analysis_recipe"), recipe}, {QStringLiteral("comparison_norms"), comparisonNorms},
            {QStringLiteral("profile_grid_geometry"), profileGridGeometry},
            {QStringLiteral("reference_run_id"), referenceRunId},
            {QStringLiteral("dataset_id"), datasetId},
            {QStringLiteral("field"), field},
            {QStringLiteral("units"), units},
            {QStringLiteral("horizontal_crs"), horizontalCrs},
            {QStringLiteral("vertical_datum"), verticalDatum},
            {QStringLiteral("grid_identity"), gridIdentity},
            {QStringLiteral("operation"), operation},
            {QStringLiteral("time_semantics"), metadata.isAccumulated() ? QStringLiteral("accumulated_through")
                : metadata.isStatic() ? QStringLiteral("evidence_through") : QStringLiteral("instantaneous")},
            {QStringLiteral("value_support"), metadata.requiresInundationMask()
                ? QStringLiteral("land_mask=1 and inundation_extent_mask=1; zero outside is not an observed value")
                : QStringLiteral("dataset-defined")},
            {QStringLiteral("time_seconds"), std::isfinite(timeSeconds)
                ? QJsonValue(timeSeconds) : QJsonValue(QJsonValue::Null)}};
}

bool InundationSupport::matches(int rows, int columns) const
{
    const auto matchesShape = [rows, columns](const std::shared_ptr<const FrameData>& mask) {
        return mask && mask->rows == rows && mask->cols == columns && ValidFrame(*mask, false);
    };
    return matchesShape(land) && matchesShape(extent);
}

bool InundationSupport::contains(std::size_t sample) const
{
    return land && extent && sample < land->values.size() && sample < extent->values.size() &&
        land->values[sample] == 1.0 && extent->values[sample] == 1.0;
}

std::optional<std::array<QString, 2>> ResultComparison::inundationMaskIds(
    const ResultDataset& dataset, const TerminalResultDataset& field, QString* error)
{
    const std::array types{QStringLiteral("land_mask"), QStringLiteral("inundation_extent_mask")};
    std::array<QString, 2> matches;
    const auto ids = dataset.datasetIds();
    for (std::size_t i = 0; i < types.size(); ++i) {
        QStringList candidates;
        for (const auto& id : ids) {
            const auto mask = dataset.datasetMetadata(id);
            if (mask && mask->datasetType == types[i] && mask->rows == field.rows &&
                mask->columns == field.columns && mask->orientation == field.orientation &&
                mask->horizontalCrs == field.horizontalCrs && mask->verticalDatum == field.verticalDatum &&
                (i == 0 || (mask->timestep == field.timestep && mask->timeSeconds == field.timeSeconds)))
                candidates.append(id);
        }
        if (candidates.size() != 1) {
            Fail(error, QCoreApplication::translate("ResultComparison", "Missing or ambiguous %1 support for %2.")
                .arg(types[i], field.id));
            return std::nullopt;
        }
        matches[i] = candidates.front();
    }
    return matches;
}

std::optional<ResultComparisonOutput> ResultComparison::subtract(
    const ResultComparisonInput& a, const ResultComparisonInput& b, QString* error)
{
    if (error) error->clear();
    if (!ValidInput(a) || !ValidInput(b)) {
        Fail(error, QCoreApplication::translate("ResultComparison", "Comparison requires finite raster data, known time/units and explicit grid identity."));
        return std::nullopt;
    }
    const auto& x = a.metadata;
    const auto& y = b.metadata;
    if (a.gridIdentity != b.gridIdentity || x.datasetType != y.datasetType ||
        x.rows != y.rows || x.columns != y.columns || x.orientation != y.orientation ||
        x.dtype != y.dtype || x.units != y.units || x.horizontalCrs != y.horizontalCrs ||
        x.verticalDatum != y.verticalDatum || x.timeSeconds != y.timeSeconds ||
        a.frame->rows != b.frame->rows || a.frame->cols != b.frame->cols || a.cellArea != b.cellArea || a.areaUnits != b.areaUnits) {
        Fail(error, QCoreApplication::translate("ResultComparison", "Incompatible fields: grid, shape, representation, units, CRS, datum and physical time must match exactly; no resampling is performed."));
        return std::nullopt;
    }
    const bool requiresInundationSupport = x.requiresInundationMask();
    if (requiresInundationSupport &&
        (!a.inundationSupport.matches(a.frame->rows, a.frame->cols) ||
         !b.inundationSupport.matches(b.frame->rows, b.frame->cols))) {
        Fail(error, QCoreApplication::translate("ResultComparison", "Both fields require matching inundation support masks."));
        return std::nullopt;
    }
    ResultComparisonOutput output;
    output.frame.rows = a.frame->rows;
    output.frame.cols = a.frame->cols;
    output.frame.timestep = a.frame->timestep;
    output.frame.values.reserve(a.frame->values.size());
    output.validMask.reserve(a.frame->values.size());
    long double l1 = 0;
    double l2 = 0;
    for (size_t i = 0; i < a.frame->values.size(); ++i) {
        if ((a.validMask && (*a.validMask)[i] > 1) || (b.validMask && (*b.validMask)[i] > 1)) {
            Fail(error, QCoreApplication::translate("ResultComparison", "Comparison masks must contain only zero or one.")); return std::nullopt;
        }
        const bool valid = (!a.validMask || (*a.validMask)[i]) && (!b.validMask || (*b.validMask)[i]) &&
            (!requiresInundationSupport || (a.inundationSupport.contains(i) && b.inundationSupport.contains(i))) &&
            std::isfinite(a.frame->values[i]) && std::isfinite(b.frame->values[i]);
        output.validMask.push_back(valid ? 1 : 0);
        if (!valid) { output.frame.values.push_back(0); ++output.norms.excludedSamples; continue; }
        const double value = a.frame->values[i] - b.frame->values[i];
        if (!std::isfinite(value)) {
            Fail(error, QCoreApplication::translate("ResultComparison", "Comparison overflowed; no derived field was published."));
            return std::nullopt;
        }
        output.frame.values.push_back(value);
        ++output.norms.validSamples;
        l1 += static_cast<long double>(a.cellArea) * std::abs(value);
        l2 = std::hypot(l2, std::sqrt(a.cellArea) * value);
        output.norms.maximumAbsolute = std::max(output.norms.maximumAbsolute, std::abs(value));
        if (output.norms.validSamples == 1) output.frame.minVal = output.frame.maxVal = value;
        else { output.frame.minVal = std::min(output.frame.minVal, value); output.frame.maxVal = std::max(output.frame.maxVal, value); }
    }
    auto& norms = output.norms;
    norms.l1 = static_cast<double>(l1); norms.l2 = l2;
    norms.supportArea = static_cast<double>(norms.validSamples) * a.cellArea;
    norms.rms = l2 / std::sqrt(norms.supportArea);
    if (!norms.validSamples || !std::isfinite(norms.l1) || !std::isfinite(norms.l2) ||
        !std::isfinite(norms.supportArea) || !std::isfinite(norms.rms)) {
        Fail(error, QCoreApplication::translate("ResultComparison", "Comparison has no shared finite valid support or its norms overflowed.")); return std::nullopt;
    }
    norms.fieldUnits = x.units; norms.areaUnits = a.areaUnits;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArrayView(reinterpret_cast<const char*>(output.validMask.data()), static_cast<qsizetype>(output.validMask.size())));
    norms.supportMaskSha256 = QString::fromLatin1(hash.result().toHex());
    output.context = AnalysisContext::fromDataset(a.runId, x, a.gridIdentity);
    output.context.referenceRunId = b.runId;
    output.context.referenceDatasetId = y.id;
    output.context.sourceManifestSha256 = a.manifestSha256; output.context.referenceManifestSha256 = b.manifestSha256;
    output.context.comparisonNorms = norms.toJson();
    output.context.datasetId = x.id + QStringLiteral(" - ") + y.id;
    output.context.operation = QStringLiteral("A - B (exact grid/time)");
    return output;
}

QJsonObject ComparisonNorms::toJson() const
{
    return {{"schema_version", 1}, {"l1", l1}, {"l2", l2}, {"rms", rms}, {"maximum_absolute", maximumAbsolute},
        {"valid_samples", QString::number(validSamples)}, {"excluded_samples", QString::number(excludedSamples)},
        {"support_area", supportArea}, {"cell_area", validSamples ? supportArea / static_cast<double>(validSamples) : 0.0},
        {"area_units", areaUnits}, {"support_mask_sha256", supportMaskSha256},
        {"l1_units", fieldUnits + "*" + areaUnits}, {"l2_units", fieldUnits + "*sqrt(" + areaUnits + ")"},
        {"rms_units", fieldUnits}, {"l1_definition", "sum(w*abs(A-B))"}, {"l2_definition", "sqrt(sum(w*(A-B)^2))"},
        {"rms_definition", "sqrt(sum(w*(A-B)^2)/sum(w))"},
        {"support", "Intersection of finite A/B, any terrain masks and the required land and extent masks of both inundation fields. Excluded difference cells contain zero, not observations."},
        {"weights", areaUnits == "m2" ? "Uniform verified Cartesian cell area, m2" : "Unit cell weights; physical area is unverified"},
        {"alignment", "Exact grid identity, shape, units, CRS, datum and physical time; no resampling"}};
}

std::optional<ProfileGridGeometry> ResultComparison::metricProfileGeometry(const FrameData& frame,
    const SolverGridProvenance& provenance, QString* error)
{
    if (error) error->clear();
    if (!provenance.isValid() || !PreparedBuildingGeometry::metricCrsSupported(provenance.horizontalCrs()) ||
        provenance.verticalDatum().trimmed().isEmpty() || frame.rows <= 0 || frame.cols <= 0 ||
        static_cast<quint64>(frame.rows) != provenance.rows() || static_cast<quint64>(frame.cols) != provenance.columns() ||
        !std::isfinite(provenance.spacingX()) || !std::isfinite(provenance.spacingY()) ||
        provenance.spacingX() <= 0 || provenance.spacingY() <= 0) {
        Fail(error, QCoreApplication::translate("ResultComparison", "Physical profile axes require verified metric root registration matching the displayed north-first raster."));
        return std::nullopt;
    }
    ProfileGridGeometry geometry;
    geometry.origin = {provenance.xllCorner() + provenance.spacingX() * 0.5,
        provenance.yllCorner() + (static_cast<double>(frame.rows) - 0.5) * provenance.spacingY()};
    geometry.columnStep = provenance.spacingX(); geometry.rowStep = -provenance.spacingY(); geometry.coordinateUnits = "m";
    geometry.validMask = provenance.validMask();
    if (!std::isfinite(geometry.origin.x()) || !std::isfinite(geometry.origin.y())) {
        Fail(error, QCoreApplication::translate("ResultComparison", "Physical profile coordinates overflowed.")); return std::nullopt;
    }
    return geometry;
}

std::optional<QVector<ProfileSample>> ResultComparison::samplePolyline(
    const FrameData& frame, const ProfileGridGeometry& geometry,
    const QVector<QPointF>& vertices, int sampleCount,
    ProfileInterpolation interpolation, QString* error)
{
    if (error) error->clear();
    const auto finitePoint = [](const QPointF& p) { return std::isfinite(p.x()) && std::isfinite(p.y()); };
    if (!ValidFrame(frame) || vertices.size() < 2 || sampleCount < 2 || sampleCount > 1000000 ||
        geometry.coordinateUnits.isEmpty() || !finitePoint(geometry.origin) ||
        !std::isfinite(geometry.columnStep) || geometry.columnStep == 0.0 ||
        !std::isfinite(geometry.rowStep) || geometry.rowStep == 0.0 ||
        (geometry.validMask && geometry.validMask->size() != frame.values.size()) ||
        (interpolation != ProfileInterpolation::Nearest && interpolation != ProfileInterpolation::Bilinear)) {
        Fail(error, QCoreApplication::translate("ResultComparison", "Invalid raster, explicit grid geometry, polyline or sample count (2..1000000)."));
        return std::nullopt;
    }
    if (geometry.inundationSupport && !geometry.inundationSupport->matches(frame.rows, frame.cols)) {
        Fail(error, QCoreApplication::translate("ResultComparison", "Profile requires matching inundation support masks."));
        return std::nullopt;
    }
    QVector<double> distances;
    distances.reserve(vertices.size());
    double total = 0.0;
    for (qsizetype i = 0; i < vertices.size(); ++i) {
        const QPointF& point = vertices.at(i);
        const double col = (point.x() - geometry.origin.x()) / geometry.columnStep;
        const double row = (point.y() - geometry.origin.y()) / geometry.rowStep;
        // Converting an exact grid sample to a large physical origin and back
        // may differ by a few ULPs. Admit only bounded floating roundoff, never
        // a meaningful extrapolation beyond the sample-centre domain.
        const double colTolerance = std::min(1e-6, 8 * std::numeric_limits<double>::epsilon() *
            std::max({1.0, std::abs(point.x()), std::abs(geometry.origin.x())}) / std::abs(geometry.columnStep));
        const double rowTolerance = std::min(1e-6, 8 * std::numeric_limits<double>::epsilon() *
            std::max({1.0, std::abs(point.y()), std::abs(geometry.origin.y())}) / std::abs(geometry.rowStep));
        if (!finitePoint(point) || !std::isfinite(col) || !std::isfinite(row) ||
            col < -colTolerance || row < -rowTolerance || col > frame.cols - 1 + colTolerance || row > frame.rows - 1 + rowTolerance) {
            Fail(error, QCoreApplication::translate("ResultComparison", "Polyline leaves raster sample-center bounds; extrapolation is disabled."));
            return std::nullopt;
        }
        if (i > 0) total += std::hypot(point.x() - vertices.at(i - 1).x(),
                                      point.y() - vertices.at(i - 1).y());
        distances.append(total);
    }
    if (!std::isfinite(total) || total <= 0.0) {
        Fail(error, QCoreApplication::translate("ResultComparison", "Polyline must have a positive finite length."));
        return std::nullopt;
    }
    QVector<ProfileSample> samples;
    samples.reserve(sampleCount);
    const auto valueAt = [&](int row, int column) {
        return frame.values[static_cast<size_t>(row) * static_cast<size_t>(frame.cols) +
                            static_cast<size_t>(column)];
    };
    const auto validAt = [&](int row, int column) {
        const auto sample = static_cast<std::size_t>(row) * static_cast<std::size_t>(frame.cols) +
            static_cast<std::size_t>(column);
        return (!geometry.validMask || (*geometry.validMask)[sample] == 1) &&
            (!geometry.inundationSupport || geometry.inundationSupport->contains(sample));
    };
    qsizetype segment = 1;
    for (int i = 0; i < sampleCount; ++i) {
        const double distance = total * (static_cast<double>(i) / static_cast<double>(sampleCount - 1));
        while (segment < distances.size() - 1 &&
               (distances.at(segment) < distance || distances.at(segment) == distances.at(segment - 1))) ++segment;
        const double length = distances.at(segment) - distances.at(segment - 1);
        const double fraction = length > 0.0 ? (distance - distances.at(segment - 1)) / length : 0.0;
        const QPointF p = vertices.at(segment - 1) * (1.0 - fraction) + vertices.at(segment) * fraction;
        const double col = std::clamp((p.x() - geometry.origin.x()) / geometry.columnStep, 0.0, static_cast<double>(frame.cols - 1));
        const double row = std::clamp((p.y() - geometry.origin.y()) / geometry.rowStep, 0.0, static_cast<double>(frame.rows - 1));
        double value = 0.0;
        if (interpolation == ProfileInterpolation::Nearest) {
            if (!validAt(static_cast<int>(std::round(row)), static_cast<int>(std::round(col)))) {
                Fail(error, QCoreApplication::translate("ResultComparison", "Profile crosses an area without valid field support.")); return std::nullopt;
            }
            value = valueAt(static_cast<int>(std::round(row)), static_cast<int>(std::round(col)));
        } else {
            const int r0 = static_cast<int>(std::floor(row));
            const int c0 = static_cast<int>(std::floor(col));
            const int r1 = std::min(r0 + 1, frame.rows - 1);
            const int c1 = std::min(c0 + 1, frame.cols - 1);
            const double u = col - c0;
            const double v = row - r0;
            if (((1 - u) * (1 - v) > 0 && !validAt(r0, c0)) || (u * (1 - v) > 0 && !validAt(r0, c1)) ||
                ((1 - u) * v > 0 && !validAt(r1, c0)) || (u * v > 0 && !validAt(r1, c1))) {
                Fail(error, QCoreApplication::translate("ResultComparison", "Profile interpolation crosses an area without valid field support.")); return std::nullopt;
            }
            value = (valueAt(r0, c0) * (1.0 - u) + valueAt(r0, c1) * u) * (1.0 - v) +
                    (valueAt(r1, c0) * (1.0 - u) + valueAt(r1, c1) * u) * v;
        }
        if (!std::isfinite(value)) {
            Fail(error, QCoreApplication::translate("ResultComparison", "Profile interpolation overflowed."));
            return std::nullopt;
        }
        samples.append({distance, p.x(), p.y(), value});
    }
    return samples;
}

bool ResultComparison::writeProfileCsv(const QString& path,
                                      const QVector<ProfileSample>& samples,
                                      const AnalysisContext& context,
                                      const QString& coordinateUnits,
                                      QString* error)
{
    if (error) error->clear();
    if (samples.isEmpty() || coordinateUnits.isEmpty())
        return Fail(error, QCoreApplication::translate("ResultComparison", "A nonempty profile and coordinate units are required."));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    const QByteArray header = "run_id,reference_run_id,dataset_id,field,time_seconds,value_units,horizontal_crs,vertical_datum,grid_identity,operation,distance,coordinate_units,x,y,value,analysis_context_sha256,analysis_context_json\r\n";
    if (file.write(header) != header.size()) return Fail(error, file.errorString());
    const QStringList prefix{Csv(context.runId), Csv(context.referenceRunId), Csv(context.datasetId),
        Csv(context.field), Number(context.timeSeconds), Csv(context.units), Csv(context.horizontalCrs),
        Csv(context.verticalDatum), Csv(context.gridIdentity), Csv(context.operation)};
    const auto metadata = QJsonDocument(context.toJson()).toJson(QJsonDocument::Compact);
    const auto metadataHash = QString::fromLatin1(QCryptographicHash::hash(metadata, QCryptographicHash::Sha256).toHex());
    bool first = true;
    for (const ProfileSample& sample : samples) {
        if (!std::isfinite(sample.distance) || !std::isfinite(sample.x) ||
            !std::isfinite(sample.y) || !std::isfinite(sample.value))
            return Fail(error, QCoreApplication::translate("ResultComparison", "CSV export rejected a non-finite profile sample."));
        QStringList row = prefix;
        row.append({Number(sample.distance), Csv(coordinateUnits), Number(sample.x), Number(sample.y), Number(sample.value)});
        row.append({Csv(metadataHash), Csv(first ? QString::fromUtf8(metadata) : QString())}); first = false;
        const QByteArray bytes = (row.join(QLatin1Char(',')) + QStringLiteral("\r\n")).toUtf8();
        if (file.write(bytes) != bytes.size()) return Fail(error, file.errorString());
    }
    return file.commit() || Fail(error, file.errorString());
}
