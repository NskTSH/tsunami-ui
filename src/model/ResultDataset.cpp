#include "ResultDataset.h"
#include "TerminalResultIndex.h"
#include "TerminalRunManifest.h"
#include "PreparedResultGeometry.h"
#include "NativeResultIndex.h"
#include "SolverGridProvenance.h"
#include "GaugeSeries.h"
#include "BuildingLoadSeries.h"
#include "nsktsh_solver_api_v2.h"

#include <QCryptographicHash>
#include <QDir>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTextStream>
#include <QThread>
#include <QtEndian>
#include <algorithm>
#include <bit>
#include <limits>
#include <cmath>
#include <mutex>
#include <new>

namespace {

bool DecimalCounter(const QJsonValue& value, quint64& output, bool positive = false)
{
    if (!value.isString()) return false;
    const QString text = value.toString();
    if (!QRegularExpression(QStringLiteral("^(0|[1-9][0-9]{0,19})$")).match(text).hasMatch()) return false;
    bool ok = false;
    const quint64 candidate = text.toULongLong(&ok);
    if (!ok || (positive && candidate == 0)) return false;
    output = candidate;
    return true;
}

bool SampleTime(double actual, quint64 step, double dt)
{
    const double expected = static_cast<double>(step) * dt;
    return std::isfinite(actual) && std::isfinite(expected) &&
        std::abs(actual - expected) <= 1e-9 * qMax(1.0, std::abs(expected));
}

bool VerifyLegacyRasters(const QJsonObject& output, const QList<TerminalResultDataset>& datasets,
                         quint64 steps, quint64 interval, double dt, QString* error)
{
    const auto reject = [error](const QString& message) { if (error) *error = message; return false; };
    const auto safeText = [](const QJsonValue& value, qsizetype maximum) {
        if (!value.isString() || value.toString().isEmpty() || value.toString().toUtf8().size() > maximum) return false;
        for (const QChar character : value.toString()) if (character.unicode() < 32 || character.unicode() == 127) return false;
        return true;
    };
    if (!output.value(QStringLiteral("legacy_raster_series")).isArray())
        return reject(QStringLiteral("Legacy solver output series metadata is missing."));
    const auto declared = output.value(QStringLiteral("legacy_raster_series")).toArray();
    if (declared.isEmpty() || declared.size() > 10000)
        return reject(QStringLiteral("Legacy solver output series count is invalid."));
    QSet<QString> quantities;
    bool primary = false;
    for (const auto& value : declared) {
        const auto series = value.toObject();
        quint64 first = 0;
        if (!value.isObject() || series.size() != 4 ||
            !safeText(series.value(QStringLiteral("quantity")), 128) || !safeText(series.value(QStringLiteral("units")), 64) ||
            !DecimalCounter(series.value(QStringLiteral("first_step")), first))
            return reject(QStringLiteral("Legacy solver output series declaration is invalid."));
        const QString quantity = series.value(QStringLiteral("quantity")).toString();
        const QString units = series.value(QStringLiteral("units")).toString();
        const QString sampling = series.value(QStringLiteral("sampling")).toString();
        if (quantities.contains(quantity)) return reject(QStringLiteral("Legacy solver output series is duplicated."));
        quantities.insert(quantity);
        QList<TerminalResultDataset> samples;
        for (const auto& dataset : datasets)
            if (dataset.orientation == QStringLiteral("x_rows_y_columns") && dataset.datasetType == quantity) samples.append(dataset);
        std::sort(samples.begin(), samples.end(), [](const auto& a, const auto& b) { return a.timestep < b.timestep; });
        if (samples.isEmpty() || samples.front().timestep != first)
            return reject(QStringLiteral("Legacy solver result series or its first sample is missing."));
        if (sampling == QStringLiteral("snapshots")) {
            quint64 expected = interval == 0 ? steps : 0;
            bool final = false;
            for (const auto& sample : samples) {
                if (final || sample.timestep != expected || sample.units != units || sample.dtype != QStringLiteral("float64") ||
                    !SampleTime(sample.timeSeconds, expected, dt))
                    return reject(QStringLiteral("Legacy solver raster cadence or units differ from the recorded series."));
                final = expected == steps;
                if (!final) expected = interval > steps - expected ? steps : expected + interval;
            }
            if (!final) return reject(QStringLiteral("Legacy solver result is missing a required snapshot."));
            primary = true;
        } else {
            const bool terminal = sampling == QStringLiteral("terminal") && first == steps;
            const bool singleStatic = sampling == QStringLiteral("static_once") && samples.front().isStatic() && (first == 0 || first == steps);
            if ((!terminal && !singleStatic) || samples.size() != 1 || samples.front().units != units ||
                samples.front().dtype != QStringLiteral("float64") ||
                !SampleTime(samples.front().timeSeconds, first, dt))
                return reject(QStringLiteral("Legacy solver static/terminal series is invalid."));
            if ((terminal || singleStatic) && first == steps && interval == 0) primary = true;
        }
    }
    qsizetype hostBathymetry = 0;
    for (const auto& dataset : datasets) {
        if (dataset.orientation != QStringLiteral("x_rows_y_columns") || quantities.contains(dataset.datasetType)) continue;
        if (!output.value(QStringLiteral("save_bathymetry")).toBool(false) || dataset.datasetType != QStringLiteral("bathymetry_depth") ||
            dataset.timestep != steps || dataset.units != QStringLiteral("m") || dataset.dtype != QStringLiteral("float64") ||
            !SampleTime(dataset.timeSeconds, steps, dt) || ++hostBathymetry != 1)
            return reject(QStringLiteral("Legacy solver result has an undeclared raster series."));
    }
    if (output.value(QStringLiteral("save_bathymetry")).toBool(false) &&
        !quantities.contains(QStringLiteral("bathymetry_depth")) && hostBathymetry != 1)
        return reject(QStringLiteral("Requested host bathymetry output is missing."));
    return primary || reject(QStringLiteral("Legacy solver results have no complete primary snapshot series."));
}

bool VerifyRequestedRasters(const QJsonObject& output, const QList<TerminalResultDataset>& datasets,
                            QString* error)
{
    const auto reject = [error](const QString& message) { if (error) *error = message; return false; };
    quint64 steps = 0, interval = 0, rasterMask = 0, nativeMask = 0, basisMask = 0;
    const auto native = output.value(QStringLiteral("native_request")).toObject();
    const QString dtBits = output.value(QStringLiteral("step_seconds_f64le")).toString();
    constexpr quint64 allowedRaster = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA) |
        NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X) |
        NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y);
    const int abi = output.value(QStringLiteral("abi_version")).toInt(-1);
    if (output.value(QStringLiteral("schema_version")) != QJsonValue(1) ||
        (output.value(QStringLiteral("abi_version")) != QJsonValue(1) && output.value(QStringLiteral("abi_version")) != QJsonValue(2) && output.value(QStringLiteral("abi_version")) != QJsonValue(3)) ||
        (abi == 3 ? !output.value(QStringLiteral("building_load_request")).isObject() : output.contains(QStringLiteral("building_load_request"))) ||
        output.value(QStringLiteral("format")).toString() != QStringLiteral("nsktsh-solver-output-request") ||
        !DecimalCounter(output.value(QStringLiteral("steps")), steps, true) ||
        steps > static_cast<quint64>(std::numeric_limits<int>::max()) ||
        !DecimalCounter(output.value(QStringLiteral("snapshot_interval_steps")), interval) ||
        !DecimalCounter(output.value(QStringLiteral("raster_quantity_mask")), rasterMask) ||
        (abi == 1 ? rasterMask != 0 : !(rasterMask & NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA)) || (rasterMask & ~allowedRaster)) ||
        !output.value(QStringLiteral("native_request")).isObject() ||
        !DecimalCounter(native.value(QStringLiteral("quantity_mask")), nativeMask) ||
        !DecimalCounter(native.value(QStringLiteral("basis_mask")), basisMask) ||
        (nativeMask & ~quint64{127}) || (basisMask & ~quint64{7}) ||
        !native.value(QStringLiteral("allow_dynamic_mesh")).isBool() ||
        !native.value(QStringLiteral("require_dynamic_mesh")).isBool() ||
        (nativeMask == 0 ? basisMask != 0 || native.value(QStringLiteral("allow_dynamic_mesh")).toBool() ||
            native.value(QStringLiteral("require_dynamic_mesh")).toBool() : basisMask == 0 || (nativeMask & rasterMask) != rasterMask) ||
        !output.value(QStringLiteral("gauge_request")).isObject() ||
        !output.value(QStringLiteral("gauge_request")).toObject().value(QStringLiteral("points")).isArray() ||
        !QRegularExpression(QStringLiteral("^[0-9a-f]{16}$")).match(dtBits).hasMatch())
        return reject(QStringLiteral("Solver output request metadata is invalid or unsupported."));
    const QByteArray encoded = QByteArray::fromHex(dtBits.toLatin1());
    const double dt = std::bit_cast<double>(qFromLittleEndian<quint64>(encoded.constData()));
    const double duration = dt * static_cast<double>(steps);
    if (!std::isfinite(dt) || dt <= 0 || !std::isfinite(duration))
        return reject(QStringLiteral("Solver output request time is invalid."));
    const auto gauges = output.value(QStringLiteral("gauge_request")).toObject();
    if (gauges.value(QStringLiteral("steps")) != output.value(QStringLiteral("steps")) ||
        gauges.value(QStringLiteral("step_seconds_f64le")) != output.value(QStringLiteral("step_seconds_f64le")))
        return reject(QStringLiteral("Observation and raster requests have different physical horizons."));
    if (gauges.value(QStringLiteral("points")).toArray().isEmpty() &&
        (gauges.value(QStringLiteral("quantity")).toString() != QStringLiteral("water_surface_elevation") ||
         gauges.value(QStringLiteral("units")).toString() != QStringLiteral("m") ||
         gauges.value(QStringLiteral("sample_interval_steps")) != QJsonValue(QStringLiteral("0")) ||
         !gauges.value(QStringLiteral("evaluation_method")).isDouble() || gauges.value(QStringLiteral("evaluation_method")).toDouble() != 0))
        return reject(QStringLiteral("Disabled solver observation request metadata is invalid."));
    if (abi == 1) {
        if (nativeMask != 0 || !gauges.value(QStringLiteral("points")).toArray().isEmpty())
            return reject(QStringLiteral("ABI v1 result metadata declares unsupported observation/native ports."));
        return VerifyLegacyRasters(output, datasets, steps, interval, dt, error);
    }
    if (output.contains(QStringLiteral("save_bathymetry")) && !output.value(QStringLiteral("save_bathymetry")).isBool())
        return reject(QStringLiteral("Solver bathymetry output policy is invalid."));
    qsizetype bathymetrySamples = 0;
    for (const auto& dataset : datasets) {
        if (dataset.orientation != QStringLiteral("x_rows_y_columns")) continue;
        if (dataset.datasetType == QStringLiteral("bathymetry_depth")) {
            ++bathymetrySamples;
            if (dataset.timestep != steps || !SampleTime(dataset.timeSeconds, steps, dt) ||
                dataset.units != QStringLiteral("m") || dataset.dtype != QStringLiteral("float64"))
                return reject(QStringLiteral("Static input bathymetry has invalid time or units."));
        } else if (dataset.datasetType != QStringLiteral("water_surface_elevation") &&
                   dataset.datasetType != QStringLiteral("velocity_u") && dataset.datasetType != QStringLiteral("velocity_v")) {
            return reject(QStringLiteral("Solver result contains an unsupported typed raster quantity."));
        }
    }
    if (bathymetrySamples != (output.value(QStringLiteral("save_bathymetry")).toBool(false) ? 1 : 0))
        return reject(QStringLiteral("Solver results do not match the requested static bathymetry output."));
    for (const auto& item : {qMakePair(quint64{NSKTSH_SOLVER_QUANTITY_ETA}, QStringLiteral("water_surface_elevation")),
            qMakePair(quint64{NSKTSH_SOLVER_QUANTITY_VELOCITY_X}, QStringLiteral("velocity_u")),
            qMakePair(quint64{NSKTSH_SOLVER_QUANTITY_VELOCITY_Y}, QStringLiteral("velocity_v"))}) {
        QList<TerminalResultDataset> samples;
        for (const auto& dataset : datasets) if (dataset.datasetType == item.second) samples.append(dataset);
        if (!(rasterMask & NSKTSH_SOLVER_QUANTITY_BIT(item.first))) {
            if (!samples.isEmpty()) return reject(QStringLiteral("Solver result contains an unrequested raster quantity."));
            continue;
        }
        std::sort(samples.begin(), samples.end(), [](const auto& a, const auto& b) { return a.timestep < b.timestep; });
        quint64 expected = interval == 0 ? steps : 0;
        bool sawFinal = false;
        for (const auto& sample : samples) {
            const QString expectedUnits = item.first == NSKTSH_SOLVER_QUANTITY_ETA ? QStringLiteral("m") : QStringLiteral("m/s");
            if (sample.units != expectedUnits)
                return reject(QStringLiteral("Solver raster units differ from the requested typed quantity."));
            if (sawFinal || sample.timestep != expected || sample.orientation != QStringLiteral("x_rows_y_columns") ||
                sample.dtype != QStringLiteral("float64") || !SampleTime(sample.timeSeconds, expected, dt))
                return reject(QStringLiteral("Solver raster samples do not cover the requested quantity/time cadence."));
            sawFinal = expected == steps;
            if (!sawFinal) expected = interval > steps - expected ? steps : expected + interval;
        }
        if (!sawFinal) return reject(QStringLiteral("Solver results omit required initial, intermediate or final raster samples."));
    }
    return true;
}

quint64 FrameBytes(const std::shared_ptr<FrameData>& frame)
{
    return frame ? static_cast<quint64>(frame->values.capacity()) * sizeof(double) : 0;
}

bool CheckedFrameBytes(const int rows, const int columns,
                        const quint64 maximumBytes, quint64& bytes)
{
    if (rows <= 0 || columns <= 0) return false;
    const quint64 rowCount = static_cast<quint64>(rows);
    const quint64 columnCount = static_cast<quint64>(columns);
    const quint64 maximumCells = qMin(maximumBytes / sizeof(double),
        static_cast<quint64>(std::vector<double>().max_size()));
    if (rowCount > maximumCells / columnCount) return false;
    bytes = rowCount * columnCount * sizeof(double);
    return true;
}

// Tokenize in fixed-size chunks. Even one very long matrix row cannot cause
// a QStringList/vector-of-rows allocation. The manifest shape permits exactly
// one output allocation; standalone files first scan shape without retaining
// values, then fill the same single allocation on a second pass.
bool ParseMatrix(QFile& file, const int requiredRows, const int requiredColumns,
                 const quint64 maximumBytes, FrameData* output,
                 const bool transpose, const bool flipRows, const LoadControl& control,
                 const QString& phase, int& parsedRows, int& parsedColumns,
                 const qint64 expectedSize, QString& decodedSha256)
{
    if (expectedSize < 0 || file.pos() != 0) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 bytesRead = 0;
    QByteArray token;
    token.reserve(128);
    int row = 0;
    int column = 0;
    int columns = 0;
    quint64 values = 0;
    bool firstBlock = true;
    const auto finishToken = [&]() {
        if (token.isEmpty()) return true;
        if (column == std::numeric_limits<int>::max() ||
            (requiredColumns > 0 && column >= requiredColumns) ||
            (requiredRows > 0 && row >= requiredRows) ||
            values >= maximumBytes / sizeof(double)) return false;
        bool ok = false;
        const double value = token.toDouble(&ok);
        if (!ok || !std::isfinite(value)) return false;
        if (output) {
            const int outputRow = transpose ? column : row;
            const int outputColumn = transpose ? row : column;
            const auto destination = static_cast<std::size_t>(flipRows ? output->rows - 1 - outputRow : outputRow) *
                static_cast<std::size_t>(output->cols) + static_cast<std::size_t>(outputColumn);
            if (destination >= output->values.size()) return false;
            output->values[destination] = value;
            output->minVal = qMin(output->minVal, value);
            output->maxVal = qMax(output->maxVal, value);
        }
        ++column;
        ++values;
        token.clear();
        return true;
    };
    const auto finishRow = [&]() {
        if (!finishToken()) return false;
        if (column == 0) return !control.isCancelled();
        if (row == std::numeric_limits<int>::max() ||
            (columns > 0 && column != columns) ||
            (requiredColumns > 0 && column != requiredColumns)) return false;
        columns = column;
        column = 0;
        ++row;
        return !control.isCancelled();
    };
    while (bytesRead < expectedSize) {
        if (control.isCancelled()) return false;
        const QByteArray block = file.read(qMin(LoadIo::ChunkBytes, expectedSize - bytesRead));
        if (block.isEmpty()) return false;
        // Hash the exact raw bytes being parsed, before BOM/whitespace handling.
        hash.addData(block);
        bytesRead += block.size();
        qsizetype start = 0;
        if (firstBlock && block.startsWith("\xEF\xBB\xBF")) start = 3;
        firstBlock = false;
        for (qsizetype position = start; position < block.size(); ++position) {
            const char value = block.at(position);
            if (value == '\n') {
                if (!finishRow()) return false;
            } else if (value == ' ' || value == '\t' || value == '\r' || value == '\v' || value == '\f') {
                if (!finishToken()) return false;
            } else {
                if (token.size() >= 128) return false;
                token.append(value);
            }
        }
        control.report({phase, file.fileName(), static_cast<quint64>(bytesRead),
                        static_cast<quint64>(expectedSize), 0, 0});
        if (control.isCancelled()) return false;
    }
    if (!finishRow() || file.error() != QFile::NoError || row == 0 ||
        (requiredRows > 0 && row != requiredRows) || file.size() != expectedSize ||
        !file.read(1).isEmpty() || file.error() != QFile::NoError || control.isCancelled()) return false;
    parsedRows = row;
    parsedColumns = columns;
    decodedSha256 = QString::fromLatin1(hash.result().toHex());
    return true;
}

QString HashFrameExact(QFile& file, const qint64 expectedSize, const LoadControl& control)
{
    if (expectedSize < 0 || file.pos() != 0) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 bytesRead = 0;
    while (bytesRead < expectedSize) {
        if (control.isCancelled()) return {};
        const QByteArray block = file.read(qMin(LoadIo::ChunkBytes, expectedSize - bytesRead));
        if (block.isEmpty()) return {};
        hash.addData(block);
        bytesRead += block.size();
        control.report({QStringLiteral("frame_hash"), file.fileName(), static_cast<quint64>(bytesRead),
                        static_cast<quint64>(expectedSize), 0, 0});
    }
    if (control.isCancelled() || file.size() != expectedSize || !file.read(1).isEmpty() ||
        file.error() != QFile::NoError) return {};
    return QString::fromLatin1(hash.result().toHex());
}

template <typename Index>
QString DefaultDatasetId(const Index& index)
{
    for (auto entry = index.cbegin(); entry != index.cend(); ++entry) {
        if (entry->metadata.datasetType == QStringLiteral("maximum_inundation_depth")) return entry.key();
    }
    if (index.contains(QStringLiteral("state_eta"))) return QStringLiteral("state_eta");
    return index.isEmpty() ? QString() : index.firstKey();
}

QStringList SeriesKey(const TerminalResultDataset& dataset)
{
    return {dataset.datasetType, dataset.units, dataset.horizontalCrs,
            dataset.verticalDatum, QString::number(dataset.rows),
            QString::number(dataset.columns), dataset.orientation, dataset.dtype};
}

} // namespace

ResultDataset::ResultDataset(QObject* parent)
    : QObject(parent)
{
}

bool ResultDataset::loadRunPackage(const QString& dirPath,
                                   const QString& expectedRunId,
                                   QString* error,
                                   const LoadControl& control,
                                   const QString& expectedManifestSha256)
{
    if (!expectedManifestSha256.isEmpty() &&
        !QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(expectedManifestSha256).hasMatch()) {
        if (error) *error = QStringLiteral("Expected result manifest checksum is invalid.");
        return false;
    }
    ResultLoadStatistics statistics;
    ProjectMountLeaseSet sourceLifetime;
    if (!ProjectMountStore::retainPaths({dirPath}, sourceLifetime, error, control)) return false;
    QString previousOperation;
    quint64 previousOperationBytes = 0;
    quint64 totalBytes = 0;
    quint64 completedDatasets = 0;
    quint64 totalDatasets = 0;
    const LoadControl admissionControl{control.cancelled, [&](const LoadProgress& progress) {
        const QString operation = progress.phase + QLatin1Char('\n') + progress.item;
        if (previousOperation != operation) {
            previousOperation = operation;
            previousOperationBytes = 0;
        }
        if (progress.bytesCompleted >= previousOperationBytes) {
            statistics.bytesRead += progress.bytesCompleted - previousOperationBytes;
        }
        previousOperationBytes = progress.bytesCompleted;
        control.report({progress.phase, progress.item, statistics.bytesRead, totalBytes,
                        completedDatasets, totalDatasets});
    }};
    const TerminalRunManifest manifest =
        TerminalRunManifest::load(dirPath, expectedRunId,
                                  ManifestVerification::VerifyArtifacts, admissionControl);
    if (!manifest.isValid()) {
        if (error) *error = manifest.error();
        return false;
    }
    // Bind the bytes actually parsed, rather than a separate filesystem read.
    // History verification and this worker may be separated by a package swap.
    if (!expectedManifestSha256.isEmpty() && manifest.manifestSha256() != expectedManifestSha256) {
        if (error) *error = QStringLiteral("Result manifest checksum differs from the recorded run.");
        return false;
    }
    if (!manifest.succeeded()) {
        if (error) {
            *error = QStringLiteral("result package is not completed: %1 (%2)")
                .arg(manifest.status(), manifest.code());
        }
        return false;
    }

    const TerminalResultIndex resultIndex = TerminalResultIndex::load(manifest, admissionControl);
    if (!resultIndex.isValid()) {
        if (error) *error = resultIndex.error();
        return false;
    }
    // Native fields and observation tables are independently typed streams.
    // Validate their declared completeness before publishing any raster model.
    std::shared_ptr<const NativeResultIndex> nativeResults;
    if (!NativeResultIndex::load(manifest, nativeResults, error, admissionControl)) return false;
    SolverGridProvenance provenance;
    if (!SolverGridProvenance::load(manifest, provenance, error, admissionControl)) return false;
    const auto effectiveOutput = manifest.effectiveConfig().value(QStringLiteral("solver_output")).toObject();
    const auto indexedDatasets = resultIndex.datasets();
    if (manifest.effectiveConfig().contains(QStringLiteral("solver_output")) &&
        (!manifest.effectiveConfig().value(QStringLiteral("solver_output")).isObject() ||
         !provenance.isValid() || !VerifyRequestedRasters(effectiveOutput, indexedDatasets, error))) {
        if (error && error->isEmpty()) *error = QStringLiteral("Solver output request or root-grid provenance is unavailable.");
        return false;
    }
    if (!effectiveOutput.isEmpty() &&
        (effectiveOutput.value(QStringLiteral("grid_identity")).toString() != provenance.gridIdentity() ||
         effectiveOutput.value(QStringLiteral("raster_projection")).toString() !=
             (nativeResults ? QStringLiteral("root_cell_center_lagrange_v1") : QStringLiteral("provider_root_raster_v1")))) {
        if (error) *error = QStringLiteral("Solver output grid identity or projection declaration differs from admitted provenance.");
        return false;
    }
    const auto nativeRequest = effectiveOutput.value(QStringLiteral("native_request")).toObject();
    bool nativeMaskValid = false;
    const quint64 nativeMask = nativeRequest.value(QStringLiteral("quantity_mask")).toString().toULongLong(&nativeMaskValid);
    if (nativeMaskValid && nativeMask != 0 && (!nativeResults || !provenance.isValid())) {
        if (error) *error = QStringLiteral("Requested native results or their host root-grid provenance are missing.");
        return false;
    }
    if (nativeResults && provenance.isValid() &&
        (nativeResults->rows() != provenance.rows() || nativeResults->columns() != provenance.columns() ||
         nativeResults->xllCorner() != provenance.xllCorner() || nativeResults->yllCorner() != provenance.yllCorner() ||
         nativeResults->spacingX() != provenance.spacingX() || nativeResults->spacingY() != provenance.spacingY() ||
         nativeResults->horizontalCrs() != provenance.horizontalCrs() || nativeResults->verticalDatum() != provenance.verticalDatum())) {
        if (error) *error = QStringLiteral("Native results disagree with the host root-grid provenance.");
        return false;
    }
    const auto gaugeRequest = effectiveOutput.value(QStringLiteral("gauge_request")).toObject();
    const bool hasGaugeDataset = std::any_of(indexedDatasets.cbegin(), indexedDatasets.cend(),
        [](const TerminalResultDataset& dataset) { return dataset.orientation == QStringLiteral("observations_by_column_v1"); });
    if (hasGaugeDataset || !gaugeRequest.value(QStringLiteral("points")).toArray().isEmpty()) {
        GaugeSeries gauges;
        if (!gauges.load(manifest, error, {}, admissionControl)) return false;
    }
    std::shared_ptr<const BuildingLoadSeries> buildingLoads;
    const bool hasBuildingDataset = std::any_of(indexedDatasets.cbegin(), indexedDatasets.cend(),
        [](const TerminalResultDataset& dataset) { return dataset.datasetType == QStringLiteral("building_load_timeseries"); });
    if (hasBuildingDataset || effectiveOutput.contains(QStringLiteral("building_load_request"))) {
        auto loads = std::make_shared<BuildingLoadSeries>();
        if (!loads->load(manifest, error, {}, admissionControl)) return false;
        if (loads->isLoaded()) buildingLoads = std::move(loads);
    }
    std::shared_ptr<const PreparedResultGeometryTimeline> geometryTimeline;
    if (!PreparedResultGeometryTimeline::load(manifest, geometryTimeline, error, admissionControl)) return false;
    if (nativeResults) {
        if (!geometryTimeline || geometryTimeline->epochs().size() != nativeResults->epochs().size()) {
            if (error) *error = QStringLiteral("Native fields and prepared geometry have different epoch timelines.");
            return false;
        }
        for (qsizetype epoch = 0; epoch < nativeResults->epochs().size(); ++epoch) {
            const auto& native = nativeResults->epochs().at(epoch);
            const auto& projected = geometryTimeline->epochs().at(epoch);
            if (!projected.geometry || native.firstStep != projected.firstStep || native.timeSeconds != projected.timeSeconds ||
                native.meshArtifactId != projected.geometry->sourceArtifactId() || native.meshSha256 != projected.geometry->sourceSha256()) {
                if (error) *error = QStringLiteral("Prepared geometry is not bound to the native field epoch.");
                return false;
            }
        }
    }
    auto geometry = geometryTimeline ? geometryTimeline->finalGeometry() : nullptr;
    RunDiagnostics diagnostics;
    if (!RunDiagnostics::load(manifest, diagnostics, error, admissionControl)) return false;
    quint64 latestRasterStep = 0;
    QMap<int, QString> index;
    QMap<QString, DatasetIndexEntry> datasetIndex;
    QMap<QStringList, QList<TerminalResultDataset>> series;
    QMap<QPair<quint32, quint64>, qsizetype> nativeFields;
    if (nativeResults) {
        for (qsizetype fieldIndex = 0; fieldIndex < nativeResults->fields().size(); ++fieldIndex) {
            const auto& field = nativeResults->fields().at(fieldIndex);
            nativeFields.insert(qMakePair(field.quantity, field.step), fieldIndex);
        }
    }
    for (const TerminalResultDataset& dataset : resultIndex.datasets()) {
        if (control.isCancelled()) {
            if (error) *error = QStringLiteral("result loading cancelled");
            return false;
        }
        // Non-raster datasets (currently strict point-gauge CSV) remain part
        // of the admitted result index but are consumed by their dedicated
        // vector/timeseries tools, not decoded as raster frames here.
        if (dataset.orientation != QStringLiteral("x_rows_y_columns") ||
            dataset.dtype != QStringLiteral("float64")) {
            continue;
        }
        if (dataset.timestep > static_cast<quint64>(std::numeric_limits<int>::max()) ||
            dataset.rows > static_cast<quint64>(std::numeric_limits<int>::max()) ||
            dataset.columns > static_cast<quint64>(std::numeric_limits<int>::max()) ||
            datasetIndex.contains(dataset.id)) {
            if (error) *error = QStringLiteral("result artifact index or matrix shape is invalid");
            return false;
        }
        const TerminalArtifact* artifact = nullptr;
        if (provenance.isValid() &&
            (dataset.rows != provenance.columns() || dataset.columns != provenance.rows() ||
             dataset.horizontalCrs != provenance.horizontalCrs() || dataset.verticalDatum != provenance.verticalDatum())) {
            if (error) *error = QStringLiteral("Result raster differs from its host root-grid provenance.");
            return false;
        }
        if (geometry && (dataset.rows != static_cast<quint64>(geometry->columns()) ||
                         dataset.columns != static_cast<quint64>(geometry->rows()))) {
            if (error) *error = QStringLiteral("Result raster shape differs from its prepared geometry registration.");
            return false;
        }
        if (geometryTimeline && !geometryTimeline->acceptsSample(dataset.timestep, dataset.timeSeconds)) {
            if (error) *error = QStringLiteral("Result raster physical time disagrees with its prepared mesh epoch.");
            return false;
        }
        latestRasterStep = qMax(latestRasterStep, dataset.timestep);
        for (const TerminalArtifact& candidate : manifest.artifacts()) {
            if (candidate.id == dataset.artifactId) {
                artifact = &candidate;
                break;
            }
        }
        if (artifact == nullptr) {
            if (error) *error = QStringLiteral("result artifact disappeared from terminal ledger");
            return false;
        }
        const FrameIndexEntry entry{
            manifest.artifactPath(dataset.artifactId),
            static_cast<int>(dataset.rows),
            static_cast<int>(dataset.columns),
            artifact->sizeBytes,
            dataset.sha256,
            true, geometry && geometry->rasterSouthToNorth()};
        const int timestep = static_cast<int>(dataset.timestep);
        datasetIndex.insert(dataset.id, {dataset, entry});
        if (!dataset.isStatic()) {
            series[SeriesKey(dataset)].append(dataset);
        }
        if (dataset.datasetType == QStringLiteral("water_surface_elevation")) {
            if (index.contains(timestep)) {
                if (error) {
                    *error = QStringLiteral(
                        "water-surface animation contains duplicate timestep %1")
                        .arg(timestep);
                }
                return false;
            }
            index.insert(timestep, dataset.id);
        }
    }
    if (datasetIndex.isEmpty()) {
        if (error) *error = QStringLiteral("completed package has no indexed raster artifacts");
        return false;
    }
    if (geometryTimeline && geometryTimeline->epochs().back().firstStep > latestRasterStep) {
        if (error) *error = QStringLiteral("Prepared mesh timeline extends beyond the final indexed raster step.");
        return false;
    }
    for (auto& datasets : series) {
        std::sort(datasets.begin(), datasets.end(), [](const auto& left, const auto& right) {
            return left.timestep < right.timestep;
        });
        for (qsizetype position = 1; position < datasets.size(); ++position) {
            const auto& previous = datasets.at(position - 1);
            const auto& current = datasets.at(position);
            if (current.timestep == previous.timestep ||
                current.timeSeconds <= previous.timeSeconds) {
                if (error) {
                    *error = QStringLiteral(
                        "result series %1 contains duplicate timesteps or non-increasing physical time")
                        .arg(current.datasetType);
                }
                return false;
            }
        }
    }

    // Package admission is transactional. A hash-valid text artifact can still
    // contain malformed, non-finite, ragged, or shape-inconsistent numeric
    // data. Decode every visual frame before publishing any part of the new
    // index so callers never observe a half-admitted result layer.
    int expectedRows = 0;
    int expectedCols = 0;
    int admissionCapacity = 1;
    quint64 admissionByteBudget = 0;
    quint64 maximumFrameBytes = 0;
    quint64 admissionGeneration = 0;
    {
        QMutexLocker lock(&mutex_);
        expectedRows = expectedGridRows_;
        expectedCols = expectedGridCols_;
        admissionCapacity = cacheCapacity_;
        admissionByteBudget = cacheByteBudget_;
        maximumFrameBytes = maximumFrameBytes_;
        admissionGeneration = generation_;
    }
    QMap<QString, std::shared_ptr<FrameData>> verifiedDatasets;
    QStringList verifiedOrder;
    quint64 verifiedBytes = 0;
    totalDatasets = static_cast<quint64>(datasetIndex.size());
    totalBytes = statistics.bytesRead;
    for (const auto& entry : datasetIndex) {
        const quint64 fileBytes = static_cast<quint64>(entry.frame.sizeBytes);
        if (fileBytes > (std::numeric_limits<quint64>::max() - totalBytes) / 2) {
            if (error) *error = QStringLiteral("result package byte count exceeds supported limits");
            return false;
        }
        totalBytes += fileBytes * 2; // Frame checksum and numeric decoding.
    }
    for (auto iterator = datasetIndex.cbegin(); iterator != datasetIndex.cend(); ++iterator) {
        if (control.isCancelled()) {
            if (error) *error = QStringLiteral("result loading cancelled");
            return false;
        }
        quint64 decodedBytes = 0;
        if (!CheckedFrameBytes(iterator.value().frame.manifestRows,
                                iterator.value().frame.manifestCols,
                                maximumFrameBytes, decodedBytes)) {
            if (error) *error = QStringLiteral("indexed visualization dataset %1 exceeds the decoded frame byte limit")
                .arg(iterator.key());
            return false;
        }
        // Do not retain every decoded frame until the final commit. Only the
        // configured number survives in this staging cache; every raster is
        // still read, hash checked and numerically validated transactionally.
        while ((verifiedDatasets.size() >= admissionCapacity ||
                decodedBytes > admissionByteBudget - qMin(verifiedBytes, admissionByteBudget)) &&
               !verifiedOrder.isEmpty()) {
            verifiedBytes -= FrameBytes(verifiedDatasets.take(verifiedOrder.takeFirst()));
        }
        if (decodedBytes > std::numeric_limits<quint64>::max() - verifiedBytes) {
            if (error) *error = QStringLiteral("decoded result byte count exceeds supported limits");
            return false;
        }
        statistics.peakFrameBytes = qMax(statistics.peakFrameBytes, decodedBytes);
        statistics.peakDecodedBytes = qMax(statistics.peakDecodedBytes, verifiedBytes + decodedBytes);
        auto frame = loadFrame(
            iterator.value().frame, static_cast<int>(iterator.value().metadata.timestep),
            expectedRows, expectedCols, maximumFrameBytes, admissionControl);
        if (!frame) {
            if (error) {
                *error = control.isCancelled() ? QStringLiteral("result loading cancelled") : QStringLiteral(
                    "indexed visualization dataset %1 failed numeric or shape validation")
                    .arg(iterator.key());
            }
            return false;
        }
        if (provenance.isValid() && effectiveOutput.value(QStringLiteral("save_bathymetry")).toBool(false) &&
            iterator.value().metadata.datasetType == QStringLiteral("bathymetry_depth") &&
            !provenance.verifyDepth(manifest, frame->values, error, admissionControl)) return false;
        if (nativeResults) {
            const QString& type = iterator.value().metadata.datasetType;
            const quint32 quantity = type == QStringLiteral("water_surface_elevation") ? NSKTSH_SOLVER_QUANTITY_ETA
                : type == QStringLiteral("velocity_u") ? NSKTSH_SOLVER_QUANTITY_VELOCITY_X
                : type == QStringLiteral("velocity_v") ? NSKTSH_SOLVER_QUANTITY_VELOCITY_Y : 0;
            if (quantity) {
                const auto native = nativeFields.constFind(qMakePair(quantity, iterator.value().metadata.timestep));
                std::vector<double> projection;
                if (native == nativeFields.cend() || !nativeResults->projectField(native.value(), projection, error, admissionControl) ||
                    frame->rows != static_cast<int>(nativeResults->rows()) || frame->cols != static_cast<int>(nativeResults->columns()) ||
                    projection.size() != frame->values.size()) {
                    if (error && error->isEmpty()) *error = QStringLiteral("Native field projection does not match its indexed raster.");
                    return false;
                }
                for (std::size_t cell = 0; cell < projection.size(); ++cell) {
                    if ((cell & 4095U) == 0 && control.isCancelled()) {
                        if (error) *error = QStringLiteral("Native projection verification cancelled.");
                        return false;
                    }
                    const double scale = std::max({1.0, std::abs(projection[cell]), std::abs(frame->values[cell])});
                    if (!std::isfinite(projection[cell]) || std::abs(frame->values[cell] - projection[cell]) > 1e-12 * scale) {
                        if (error) *error = QStringLiteral("Indexed raster values differ from their declared native polynomial projection.");
                        return false;
                    }
                }
                const quint64 projectedBytes = static_cast<quint64>(projection.capacity()) * sizeof(double);
                const quint64 frameBytes = FrameBytes(frame);
                if (frameBytes > std::numeric_limits<quint64>::max() - verifiedBytes ||
                    projectedBytes > std::numeric_limits<quint64>::max() - verifiedBytes - frameBytes) {
                    if (error) *error = QStringLiteral("Native projection decoded byte count exceeds supported limits.");
                    return false;
                }
                statistics.peakDecodedBytes = qMax(statistics.peakDecodedBytes, verifiedBytes + frameBytes + projectedBytes);
            }
        }
        ++completedDatasets;
        ++statistics.decodedDatasets;
        const quint64 actualFrameBytes = FrameBytes(frame);
        statistics.peakFrameBytes = qMax(statistics.peakFrameBytes, actualFrameBytes);
        statistics.peakDecodedBytes = qMax(statistics.peakDecodedBytes, verifiedBytes + actualFrameBytes);
        if (actualFrameBytes <= admissionByteBudget) {
            while (actualFrameBytes > admissionByteBudget - verifiedBytes && !verifiedOrder.isEmpty()) {
                verifiedBytes -= FrameBytes(verifiedDatasets.take(verifiedOrder.takeFirst()));
            }
            verifiedBytes += actualFrameBytes;
            verifiedDatasets.insert(iterator.key(), std::move(frame));
            verifiedOrder.append(iterator.key());
        }
        control.report({QStringLiteral("dataset_complete"), iterator.key(),
                        statistics.bytesRead, totalBytes, completedDatasets, totalDatasets});
    }

    if (control.isCancelled()) {
        if (error) *error = QStringLiteral("result loading cancelled");
        return false;
    }
    auto gridProvenance = provenance.isValid()
        ? std::make_shared<const SolverGridProvenance>(std::move(provenance))
        : std::shared_ptr<const SolverGridProvenance>{};
    QMutexLocker lock(&mutex_);
    if (generation_ != admissionGeneration) {
        if (error) {
            *error = QStringLiteral(
                "result grid interpretation changed during package validation");
        }
        return false;
    }
    frameIndex_ = std::move(index);
    datasetIndex_ = std::move(datasetIndex);
    datasetCache_ = std::move(verifiedDatasets);
    datasetCacheOrder_ = std::move(verifiedOrder);
    cachedBytes_ = verifiedBytes;
    while (datasetCacheOrder_.size() > cacheCapacity_ || cachedBytes_ > cacheByteBudget_) {
        cachedBytes_ -= FrameBytes(datasetCache_.take(datasetCacheOrder_.takeFirst()));
    }
    statistics.retainedCacheBytes = cachedBytes_;
    loadStatistics_ = statistics;
    preparedGeometry_ = std::move(geometry);
    preparedGeometryTimeline_ = std::move(geometryTimeline);
    nativeResults_ = std::move(nativeResults);
    buildingLoads_ = std::move(buildingLoads);
    gridProvenance_ = std::move(gridProvenance);
    runDiagnostics_ = std::move(diagnostics);
    ++generation_;
    dirPath_ = QFileInfo(dirPath).absoluteFilePath();
    runId_ = resultIndex.runId();
    manifestSha256_ = manifest.manifestSha256();
    sourceLifetime_ = std::move(sourceLifetime);
    const int count = frameIndex_.size();
    lock.unlock();
    emit directoryScanned(count);
    return true;
}

bool ResultDataset::loadSingleFile(const QString& filePath, const LoadControl& control)
{
    ProjectMountLeaseSet sourceLifetime;
    if (!ProjectMountStore::retainPaths({filePath}, sourceLifetime, nullptr, control)) return false;
    const QFileInfo info(filePath);
    if (!info.exists() || !info.isFile() || info.isSymLink())
        return false;
    QMutexLocker lock(&mutex_);
    const int expectedRows = expectedGridRows_;
    const int expectedCols = expectedGridCols_;
    const quint64 maximumFrameBytes = maximumFrameBytes_;
    const quint64 generation = generation_;
    const FrameIndexEntry entry{info.absoluteFilePath(), 0, 0, -1, {}};
    lock.unlock();
    auto loaded = loadFrame(entry, 0, expectedRows, expectedCols, maximumFrameBytes, control);
    if (!loaded) return false;
    lock.relock();
    if (generation != generation_ || control.isCancelled()) return false;

    frameIndex_.clear();
    datasetIndex_.clear();
    datasetCache_.clear();
    datasetCacheOrder_.clear();
    cachedBytes_ = 0;
    ++generation_;
    dirPath_ = QFileInfo(filePath).absolutePath();
    runId_.clear();
    manifestSha256_.clear();
    sourceLifetime_ = std::move(sourceLifetime);
    runDiagnostics_ = {};
    preparedGeometry_.reset();
    preparedGeometryTimeline_.reset();
    nativeResults_.reset();
    buildingLoads_.reset();
    gridProvenance_.reset();

    TerminalResultDataset metadata;
    metadata.id = QStringLiteral("single-file");
    metadata.artifactId = metadata.id;
    metadata.datasetType = QStringLiteral("unclassified_raster");
    metadata.timeSeconds = std::numeric_limits<double>::quiet_NaN();
    metadata.rows = static_cast<quint64>(loaded->rows);
    metadata.columns = static_cast<quint64>(loaded->cols);
    metadata.orientation = QStringLiteral("row_major");
    metadata.dtype = QStringLiteral("float64");
    metadata.units = QStringLiteral("unknown");
    metadata.horizontalCrs = QStringLiteral("unknown");
    metadata.verticalDatum = QStringLiteral("unknown");
    frameIndex_[0] = metadata.id;
    datasetIndex_.insert(metadata.id, {metadata, entry});
    loadStatistics_ = {};
    loadStatistics_.decodedDatasets = 1;
    loadStatistics_.peakFrameBytes = FrameBytes(loaded);
    loadStatistics_.peakDecodedBytes = FrameBytes(loaded);
    if (FrameBytes(loaded) <= cacheByteBudget_) {
        cachedBytes_ = FrameBytes(loaded);
        datasetCache_.insert(metadata.id, std::move(loaded));
        datasetCacheOrder_.append(metadata.id);
    }
    loadStatistics_.retainedCacheBytes = cachedBytes_;

    int count = 1;
    lock.unlock();
    emit directoryScanned(count);
    return true;
}

std::shared_ptr<FrameData> ResultDataset::frame(int timestep)
{
    return frameImpl({}, timestep);
}

QStringList ResultDataset::datasetIds() const
{
    QMutexLocker lock(&mutex_);
    return datasetIndex_.keys();
}

QString ResultDataset::defaultDatasetId() const
{
    QMutexLocker lock(&mutex_);
    return DefaultDatasetId(datasetIndex_);
}

std::optional<TerminalResultDataset> ResultDataset::datasetMetadata(const QString& datasetId) const
{
    QMutexLocker lock(&mutex_);
    const auto found = datasetIndex_.constFind(datasetId);
    if (found == datasetIndex_.cend()) return std::nullopt;
    return found->metadata;
}

std::shared_ptr<const PreparedResultGeometry> ResultDataset::preparedGeometryForTimestep(const quint64 timestep) const
{
    QMutexLocker lock(&mutex_);
    return preparedGeometryTimeline_ ? preparedGeometryTimeline_->atStep(timestep) : nullptr;
}

QStringList ResultDataset::seriesDatasetIds(const QString& datasetId) const
{
    QMutexLocker lock(&mutex_);
    const auto selected = datasetIndex_.constFind(datasetId);
    if (selected == datasetIndex_.cend()) return {};
    if (selected->metadata.isStatic()) return {datasetId};
    const QStringList key = SeriesKey(selected->metadata);
    QMap<quint64, QString> ordered;
    for (auto entry = datasetIndex_.cbegin(); entry != datasetIndex_.cend(); ++entry) {
        if (SeriesKey(entry->metadata) == key) {
            ordered.insert(entry->metadata.timestep, entry.key());
        }
    }
    return ordered.values();
}

std::shared_ptr<FrameData> ResultDataset::frame(const QString& datasetId)
{
    return frameImpl(datasetId, std::nullopt);
}

std::shared_ptr<FrameData> ResultDataset::cachedFrame(const QString& datasetId) const
{
    QMutexLocker lock(&mutex_);
    const QString id = datasetId.isEmpty() ? DefaultDatasetId(datasetIndex_) : datasetId;
    return datasetCache_.value(id);
}

std::optional<ResultDataset::FrameReadRequest> ResultDataset::frameReadRequest(const QString& datasetId) const
{
    QMutexLocker lock(&mutex_);
    const QString id = datasetId.isEmpty() ? DefaultDatasetId(datasetIndex_) : datasetId;
    const auto entry = datasetIndex_.constFind(id);
    if (entry == datasetIndex_.cend()) return std::nullopt;
    return FrameReadRequest{id, entry->frame.path, entry->frame.manifestRows,
        entry->frame.manifestCols, entry->frame.sizeBytes, entry->frame.sha256,
        static_cast<int>(entry->metadata.timestep), expectedGridRows_, expectedGridCols_,
        maximumFrameBytes_, generation_, entry->frame.transposeToRowMajor, entry->frame.flipRows, sourceLifetime_};
}

std::shared_ptr<FrameData> ResultDataset::readFrame(
    const FrameReadRequest& request, const LoadControl& control)
{
    ProjectMountLeaseSet lifetime = request.sourceLifetime;
    if (lifetime.empty() && !ProjectMountStore::retainPaths({request.path}, lifetime, nullptr, control)) return {};
    const FrameIndexEntry entry{request.path, request.manifestRows,
        request.manifestColumns, request.sizeBytes, request.sha256, request.transposeToRowMajor, request.flipRows};
    return loadFrame(entry, request.timestep, request.expectedRows, request.expectedColumns,
                     request.maximumFrameBytes, control);
}

bool ResultDataset::publishFrame(const FrameReadRequest& request,
                                  const std::shared_ptr<FrameData>& frame,
                                  QString* error)
{
    if (QThread::currentThread() != thread()) {
        if (error) *error = QStringLiteral("frame publication requires the dataset owner thread");
        return false;
    }
    QMutexLocker lock(&mutex_);
    const auto entry = datasetIndex_.constFind(request.datasetId);
    if (!frame || generation_ != request.generation || entry == datasetIndex_.cend() ||
        entry->frame.path != request.path || entry->frame.sha256 != request.sha256 ||
        entry->frame.transposeToRowMajor != request.transposeToRowMajor ||
        entry->frame.flipRows != request.flipRows ||
        frame->timestep != request.timestep) {
        if (error) *error = QStringLiteral("frame request is stale or invalid");
        return false;
    }
    const quint64 frameBytes = FrameBytes(frame);
    if (!datasetCache_.contains(request.datasetId) && frameBytes <= cacheByteBudget_) {
        evictDatasetCache(frameBytes);
        datasetCache_.insert(request.datasetId, frame);
        datasetCacheOrder_.append(request.datasetId);
        cachedBytes_ += frameBytes;
    } else if (datasetCache_.contains(request.datasetId)) {
        datasetCacheOrder_.removeOne(request.datasetId);
        datasetCacheOrder_.append(request.datasetId);
    }
    lock.unlock();
    emit frameLoaded(request.timestep);
    return true;
}

std::shared_ptr<FrameData> ResultDataset::frameImpl(
    const QString& datasetId, const std::optional<int> timestep)
{
    QMutexLocker lock(&mutex_);
    QString resolvedId = datasetId;
    if (timestep) {
        const auto found = frameIndex_.constFind(*timestep);
        if (found == frameIndex_.cend()) return nullptr;
        resolvedId = found.value();
    } else if (resolvedId.isEmpty()) {
        resolvedId = DefaultDatasetId(datasetIndex_);
    }
    if (resolvedId.isEmpty() || !datasetIndex_.contains(resolvedId)) {
        return nullptr;
    }
    if (datasetCache_.contains(resolvedId)) {
        datasetCacheOrder_.removeOne(resolvedId);
        datasetCacheOrder_.append(resolvedId);
        return datasetCache_.value(resolvedId);
    }

    const DatasetIndexEntry entry = datasetIndex_.value(resolvedId);
    const int expectedRows = expectedGridRows_;
    const int expectedCols = expectedGridCols_;
    const quint64 maximumFrameBytes = maximumFrameBytes_;
    const quint64 generation = generation_;
    const auto lifetime = sourceLifetime_;
    lock.unlock();
    auto loaded = loadFrame(
        entry.frame, static_cast<int>(entry.metadata.timestep), expectedRows, expectedCols,
        maximumFrameBytes);
    if (!loaded) return nullptr;
    lock.relock();
    if (generation != generation_) return loaded;
    if (datasetCache_.contains(resolvedId)) {
        return datasetCache_.value(resolvedId);
    }
    const quint64 loadedBytes = FrameBytes(loaded);
    if (loadedBytes <= cacheByteBudget_) {
        evictDatasetCache(loadedBytes);
        datasetCache_.insert(resolvedId, loaded);
        datasetCacheOrder_.append(resolvedId);
        cachedBytes_ += loadedBytes;
    }
    lock.unlock();
    emit frameLoaded(loaded->timestep);
    return loaded;
}

void ResultDataset::setCacheCapacity(const int n)
{
    QMutexLocker lock(&mutex_);
    cacheCapacity_ = std::max(1, n);
    while (datasetCache_.size() > cacheCapacity_ && !datasetCacheOrder_.isEmpty()) {
        cachedBytes_ -= FrameBytes(datasetCache_.take(datasetCacheOrder_.takeFirst()));
    }
}

void ResultDataset::setCacheByteBudget(const quint64 bytes)
{
    QMutexLocker lock(&mutex_);
    cacheByteBudget_ = bytes;
    while (cachedBytes_ > cacheByteBudget_ && !datasetCacheOrder_.isEmpty()) {
        cachedBytes_ -= FrameBytes(datasetCache_.take(datasetCacheOrder_.takeFirst()));
    }
}

void ResultDataset::setMaximumFrameBytes(const quint64 bytes)
{
    QMutexLocker lock(&mutex_);
    if (maximumFrameBytes_ == bytes) return;
    maximumFrameBytes_ = bytes;
    datasetCache_.clear();
    datasetCacheOrder_.clear();
    cachedBytes_ = 0;
    ++generation_;
}

bool ResultDataset::moveAdmittedDataFrom(ResultDataset& source, QString* error)
{
    if (QThread::currentThread() != thread() || &source == this) {
        if (error) *error = QStringLiteral("result adoption requires a distinct destination on its owner thread");
        return false;
    }
    int count = 0;
    {
        std::scoped_lock lock(mutex_, source.mutex_);
        if (source.datasetIndex_.isEmpty()) {
            if (error) *error = QStringLiteral("result adoption requires a completely admitted source");
            return false;
        }
        frameIndex_ = std::move(source.frameIndex_);
        datasetIndex_ = std::move(source.datasetIndex_);
        datasetCache_ = std::move(source.datasetCache_);
        datasetCacheOrder_ = std::move(source.datasetCacheOrder_);
        dirPath_ = std::move(source.dirPath_);
        runId_ = std::move(source.runId_);
        manifestSha256_ = std::move(source.manifestSha256_);
        sourceLifetime_ = std::move(source.sourceLifetime_);
        runDiagnostics_ = std::move(source.runDiagnostics_);
        expectedGridRows_ = source.expectedGridRows_;
        expectedGridCols_ = source.expectedGridCols_;
        cacheCapacity_ = source.cacheCapacity_;
        cacheByteBudget_ = source.cacheByteBudget_;
        maximumFrameBytes_ = source.maximumFrameBytes_;
        cachedBytes_ = source.cachedBytes_;
        loadStatistics_ = source.loadStatistics_;
        preparedGeometry_ = std::move(source.preparedGeometry_);
        preparedGeometryTimeline_ = std::move(source.preparedGeometryTimeline_);
        nativeResults_ = std::move(source.nativeResults_);
        buildingLoads_ = std::move(source.buildingLoads_);
        gridProvenance_ = std::move(source.gridProvenance_);
        // Qt containers may implement move assignment by swapping. Explicitly
        // clear the consumed source so it cannot expose the old destination.
        source.frameIndex_.clear();
        source.datasetIndex_.clear();
        source.datasetCache_.clear();
        source.datasetCacheOrder_.clear();
        source.dirPath_.clear();
        source.runId_.clear();
        source.manifestSha256_.clear();
        source.sourceLifetime_.clear();
        source.runDiagnostics_ = {};
        source.cachedBytes_ = 0;
        source.loadStatistics_ = {};
        source.preparedGeometry_.reset();
        source.preparedGeometryTimeline_.reset();
        source.nativeResults_.reset();
        source.buildingLoads_.reset();
        source.gridProvenance_.reset();
        ++source.generation_;
        ++generation_;
        count = frameIndex_.size();
    }
    emit directoryScanned(count);
    return true;
}

void ResultDataset::setExpectedGridDims(int gridRows, int gridCols)
{
    // Held across the whole update: the dimensions and the cache they govern
    // have to change together, or a frame read under the old dimensions can land
    // in the cache after it was invalidated.
    QMutexLocker lock(&mutex_);

    if (expectedGridRows_ == gridRows && expectedGridCols_ == gridCols) {
        return;
    }

    expectedGridRows_ = gridRows;
    expectedGridCols_ = gridCols;
    // Invalidate cache — frames need re-reading with new transpose logic
    datasetCache_.clear();
    datasetCacheOrder_.clear();
    cachedBytes_ = 0;
    ++generation_;
}

void ResultDataset::clear()
{
    QMutexLocker lock(&mutex_);
    frameIndex_.clear();
    datasetIndex_.clear();
    datasetCache_.clear();
    datasetCacheOrder_.clear();
    cachedBytes_ = 0;
    loadStatistics_ = {};
    preparedGeometry_.reset();
    runDiagnostics_ = {};
    preparedGeometryTimeline_.reset();
    nativeResults_.reset();
    buildingLoads_.reset();
    gridProvenance_.reset();
    ++generation_;
    dirPath_.clear();
    runId_.clear();
    manifestSha256_.clear();
    sourceLifetime_.clear();
    expectedGridRows_ = 0;
    expectedGridCols_ = 0;
}

std::shared_ptr<FrameData> ResultDataset::loadFrame(
    const FrameIndexEntry& entry,
    const int timestep,
    const int expectedRows,
    const int expectedCols,
    const quint64 maximumFrameBytes,
    const LoadControl& control)
{
    if (control.isCancelled()) return nullptr;
    const QFileInfo info(entry.path);
    if (!info.exists() || !info.isFile() || info.isSymLink() ||
        (entry.sizeBytes >= 0 && info.size() != entry.sizeBytes)) {
        return nullptr;
    }
    const qint64 expectedSize = entry.sizeBytes >= 0 ? entry.sizeBytes : info.size();
    QFile file(entry.path);
    // Hash the exact durable bytes first. QIODevice::Text would normalize CRLF
    // on Windows and make a correct manifest checksum look corrupt.
    if (expectedSize < 0 || !file.open(QIODevice::ReadOnly | QIODevice::Unbuffered))
        return nullptr;
    QString expectedSha256 = entry.sha256;
    if (!expectedSha256.isEmpty()) {
        if (HashFrameExact(file, expectedSize, control) != expectedSha256 || !file.seek(0))
            return nullptr;
    }
    int fileRows = entry.manifestRows;
    int fileCols = entry.manifestCols;
    if (fileRows <= 0 || fileCols <= 0) {
        QString scannedSha256;
        if (!ParseMatrix(file, 0, 0, maximumFrameBytes, nullptr, false, false,
                         control, QStringLiteral("frame_scan"), fileRows, fileCols, expectedSize, scannedSha256) ||
            !file.seek(0)) return nullptr;
        if (!expectedSha256.isEmpty() && expectedSha256 != scannedSha256) return nullptr;
        expectedSha256 = scannedSha256;
    }
    quint64 decodedBytes = 0;
    if (!CheckedFrameBytes(fileRows, fileCols, maximumFrameBytes, decodedBytes)) return nullptr;

    // Indexed matrices explicitly store x rows and y columns; normalize them
    // into UI row-major storage even for square grids or absent bathymetry.
    // Preserve legacy y index order: legacy ASC maps j=0 to the northern input
    // row. Only a verified prepared-geometry descriptor authorizes flipRows;
    // a universal y flip would corrupt legacy packages.
    // Standalone files lack orientation metadata and retain the old heuristic.
    bool doTranspose = entry.transposeToRowMajor;
    if (expectedRows > 0 && expectedCols > 0) {
        bool matchesDirect = (fileRows == expectedRows) &&
                             (fileCols == expectedCols || static_cast<qint64>(fileCols) == static_cast<qint64>(expectedCols) + 1);
        bool matchesTransposed = (fileRows == expectedCols || static_cast<qint64>(fileRows) == static_cast<qint64>(expectedCols) + 1) &&
                                 (fileCols == expectedRows || static_cast<qint64>(fileCols) == static_cast<qint64>(expectedRows) + 1);
        if (entry.transposeToRowMajor) {
            if (!matchesTransposed) return nullptr;
        } else {
            if (!matchesDirect && !matchesTransposed) return nullptr;
            if (!matchesDirect && matchesTransposed) doTranspose = true;
        }
    }

    try {
        auto frame = std::make_shared<FrameData>();
        frame->timestep = timestep;
        frame->rows = doTranspose ? fileCols : fileRows;
        frame->cols = doTranspose ? fileRows : fileCols;
        if (control.isCancelled()) return nullptr;
        frame->values.resize(static_cast<std::size_t>(decodedBytes / sizeof(double)));
        frame->minVal = std::numeric_limits<double>::max();
        frame->maxVal = std::numeric_limits<double>::lowest();
        int parsedRows = 0;
        int parsedColumns = 0;
        QString decodedSha256;
        if (!ParseMatrix(file, fileRows, fileCols, maximumFrameBytes, frame.get(),
                         doTranspose, entry.flipRows, control, QStringLiteral("frame_decode"),
                          parsedRows, parsedColumns, expectedSize, decodedSha256) ||
            (!expectedSha256.isEmpty() && decodedSha256 != expectedSha256)) return nullptr;
        return frame;
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void ResultDataset::evictDatasetCache(const quint64 incomingBytes)
{
    // Called with mutex held.
    while ((static_cast<int>(datasetCache_.size()) >= cacheCapacity_ ||
            cachedBytes_ > cacheByteBudget_ ||
            incomingBytes > cacheByteBudget_ - qMin(cachedBytes_, cacheByteBudget_)) &&
           !datasetCacheOrder_.isEmpty()) {
        cachedBytes_ -= FrameBytes(datasetCache_.take(datasetCacheOrder_.takeFirst()));
    }
}
