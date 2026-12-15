#include "MarigramSeries.h"

#include "GaugeDefinition.h"
#include "GaugeSeries.h"
#include "GridDataset.h"
#include "NativeResultAnalysis.h"
#include "PreparedResultGeometry.h"
#include "SolverGridProvenance.h"
#include "io/Hdf5Raster.h"
#include "nsktsh_solver_api_v2.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonObject>

#include <cmath>
#include <limits>

namespace MarigramSeries {
namespace {
constexpr auto Eta = "water_surface_elevation";
constexpr auto Wet = "wet_dry_mask";
constexpr double Gap = std::numeric_limits<double>::quiet_NaN();

bool sameGrid(const TerminalResultDataset& a, const TerminalResultDataset& b)
{
    return a.rows == b.rows && a.columns == b.columns && a.orientation == b.orientation &&
        a.horizontalCrs == b.horizontalCrs && a.verticalDatum == b.verticalDatum;
}

bool sameTime(double a, double b)
{
    return std::abs(a - b) <= 1e-10 * qMax(1.0, std::abs(a));
}

std::optional<GaugeDefinition> nearbyGauge(const TerminalRunManifest& manifest, const Source& source, QPointF point)
{
    const auto config = manifest.effectiveConfig();
    const auto request = config.value(QStringLiteral("solver_output")).toObject()
        .value(QStringLiteral("gauge_request")).toObject();
    QList<GaugeDefinition> points;
    const auto definitions = request.isEmpty()
        ? config.value(QStringLiteral("output")).toObject().value(QStringLiteral("gauges"))
        : request.value(QStringLiteral("points"));
    if (!GaugeDefinitions::fromJson(definitions, points)) return {};
    std::optional<GaugeDefinition> nearest;
    double best = 1.0;
    for (const auto& gauge : points) {
        const double distance = std::hypot((point.x() - gauge.x) / source.registration.dx,
                                          (point.y() - gauge.y) / source.registration.dy);
        if (distance <= best) { best = distance; nearest = gauge; }
    }
    return nearest;
}

// Text matrices have no offsets or fixed-width columns. Hash the entire
// admitted file in one pass, but tokenize only up to the requested sample.
// Admission already checked the shape and validated every number.
std::optional<double> readTextCell(QFile& file, const ResultDataset::FrameReadRequest& request,
                                   int row, int column, const LoadControl& control)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 bytesRead = 0;
    int currentRow = 0, currentColumn = 0;
    bool inToken = false;
    QByteArray token;
    std::optional<double> result;
    while (bytesRead < request.sizeBytes) {
        if (control.isCancelled()) return {};
        const auto block = file.read(qMin(LoadIo::ChunkBytes, request.sizeBytes - bytesRead));
        if (block.isEmpty()) return {};
        hash.addData(block);
        const qsizetype start = bytesRead == 0 && block.startsWith("\xEF\xBB\xBF") ? 3 : 0;
        bytesRead += block.size();
        for (qsizetype i = start; i < block.size() && !result; ++i) {
            const char ch = block.at(i);
            const bool wanted = row == currentRow && column == currentColumn;
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f') {
                if (inToken) {
                    if (wanted) {
                        bool ok = false;
                        const double value = token.toDouble(&ok);
                        if (!ok) return {};
                        result = value;
                    }
                    ++currentColumn;
                    inToken = false;
                }
                if (ch == '\n' && currentColumn > 0) { ++currentRow; currentColumn = 0; }
            } else {
                inToken = true;
                if (wanted) {
                    if (token.size() >= 128) return {};
                    token.append(ch);
                }
            }
        }
    }
    if (!result && !token.isEmpty()) {
        bool ok = false;
        const double value = token.toDouble(&ok);
        if (ok) result = value;
    }
    if (control.isCancelled() || file.error() != QFile::NoError || file.size() != request.sizeBytes ||
        QString::fromLatin1(hash.result().toHex()) != request.sha256) return {};
    return result;
}
}

QPointF Source::center(int row, int column) const
{
    return registration.registered()
        ? QPointF(registration.xll + (column + 0.5) * registration.dx,
                  registration.yll + (rows - row - 0.5) * registration.dy)
        : QPointF(column + 0.5, row + 0.5);
}

Source prepare(const ResultDataset& results, const QString& selectedId,
               const FrameData& current, const GridDataset* terrain)
{
    Source source;
    const auto selected = results.datasetMetadata(selectedId);
    if (!selected || !std::isfinite(selected->timeSeconds) || selected->units != QStringLiteral("m")) return source;
    const bool isEta = selected->datasetType == QLatin1String(Eta);
    if (!isEta && selected->datasetType != QStringLiteral("maximum_water_surface_elevation") &&
        selected->datasetType != QStringLiteral("segment_maximum_water_surface_elevation")) return source;

    QMap<quint64, TerminalResultDataset> masks, depths;
    QString etaId = isEta ? selectedId : QString();
    for (const auto& id : results.datasetIds()) {
        const auto metadata = results.datasetMetadata(id);
        if (!metadata || !sameGrid(*selected, *metadata)) continue;
        if (metadata->datasetType == QLatin1String(Wet) && metadata->units == QStringLiteral("1"))
            masks.insert(metadata->timestep, *metadata);
        if (metadata->datasetType == QStringLiteral("water_depth") && metadata->units == QStringLiteral("m"))
            depths.insert(metadata->timestep, *metadata);
        if (etaId.isEmpty() && metadata->datasetType == QLatin1String(Eta) && metadata->units == QStringLiteral("m"))
            etaId = id;
    }
    if (etaId.isEmpty()) return source;
    const auto ids = results.seriesDatasetIds(etaId);
    double previousTime = -1;
    for (const auto& id : ids) {
        const auto metadata = results.datasetMetadata(id);
        const auto request = results.frameReadRequest(id);
        if (!metadata || !request || !std::isfinite(metadata->timeSeconds) || metadata->timeSeconds <= previousTime)
            return {};
        previousTime = metadata->timeSeconds;
        const auto mask = masks.constFind(metadata->timestep);
        auto wet = mask != masks.cend() && sameTime(mask->timeSeconds, metadata->timeSeconds)
            ? results.frameReadRequest(mask->id) : std::nullopt;
        const auto depth = depths.constFind(metadata->timestep);
        const bool wetIsDepth = !wet && depth != depths.cend() && sameTime(depth->timeSeconds, metadata->timeSeconds);
        if (wetIsDepth) wet = results.frameReadRequest(depth->id);
        source.frames.append({*metadata, *request, wet, wetIsDepth});
    }
    if (source.frames.isEmpty()) return source;
    source.directory = results.directory();
    source.runId = results.runId();
    source.manifestSha256 = results.manifestSha256();
    source.crs = selected->horizontalCrs;
    source.datum = selected->verticalDatum;
    source.rows = current.rows;
    source.columns = current.cols;
    const auto provenance = results.gridProvenance();
    const auto native = results.nativeResults();
    const auto geometry = results.preparedGeometry();
    if (provenance && provenance->rows() == static_cast<quint64>(current.rows) &&
        provenance->columns() == static_cast<quint64>(current.cols)) {
        source.registration = {provenance->xllCorner(), provenance->yllCorner(), provenance->spacingX(), provenance->spacingY()};
        source.validMask = provenance->validMask();
    } else if (geometry && geometry->rows() == current.rows && geometry->columns() == current.cols) {
        source.registration = {geometry->xllCorner(), geometry->yllCorner(), geometry->spacingX(), geometry->spacingY()};
    } else if (native && native->rows() == static_cast<quint64>(current.rows) &&
               native->columns() == static_cast<quint64>(current.cols)) {
        source.registration = {native->xllCorner(), native->yllCorner(), native->spacingX(), native->spacingY()};
    }
    if (terrain && terrain->rows() == current.rows && terrain->cols() == current.cols) {
        if (!source.registration.registered() && terrain->isGeoreferenced())
            source.registration = {terrain->xllCorner(), terrain->yllCorner(), terrain->cellSize(), terrain->cellSize()};
        if (terrain->hasNoData()) source.noData = terrain->nodataValue();
    }
    source.native = native && native->horizontalCrs() == source.crs && native->verticalDatum() == source.datum &&
        source.registration == Grid{native->xllCorner(), native->yllCorner(), native->spacingX(), native->spacingY()} &&
        native->rows() == static_cast<quint64>(current.rows) && native->columns() == static_cast<quint64>(current.cols);
    return source;
}

std::optional<double> readCell(const ResultDataset::FrameReadRequest& request,
                              int row, int column, const LoadControl& control)
{
    if (control.isCancelled() || row < 0 || column < 0) return {};
    const QFileInfo info(request.path);
    if (!info.isFile() || info.isSymLink() || (request.sizeBytes >= 0 && info.size() != request.sizeBytes)) return {};
    const bool hdf5 = Hdf5Raster::isHdf5File(request.path);
    if (hdf5 || (request.transposeToRowMajor && request.manifestRows > 0 && request.manifestColumns > 0 &&
                 request.sizeBytes >= 0 && !request.sha256.isEmpty())) {
        const int rows = request.transposeToRowMajor ? request.manifestColumns : request.manifestRows;
        const int columns = request.transposeToRowMajor ? request.manifestRows : request.manifestColumns;
        if ((rows > 0 && row >= rows) || (columns > 0 && column >= columns) ||
            (request.flipRows && rows <= 0)) return {};
        const int effectiveRow = request.flipRows ? rows - 1 - row : row;
        const int fileRow = request.transposeToRowMajor ? column : effectiveRow;
        const int fileColumn = request.transposeToRowMajor ? effectiveRow : column;
        if (!hdf5) {
            QFile file(request.path);
            return file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)
                ? readTextCell(file, request, fileRow, fileColumn, control) : std::nullopt;
        }
        if (!request.sha256.isEmpty()) {
            QFile file(request.path);
            if (!file.open(QIODevice::ReadOnly) ||
                LoadIo::HashFile(file, control, QStringLiteral("marigram_hdf5_hash")) != request.sha256) return {};
        }
        Hdf5RasterData data;
        if (!Hdf5Raster::readWindow(request.path, fileRow, fileColumn, 1, 1, data, nullptr, control, sizeof(double)))
            return {};
        const double value = data.values.front();
        return value == data.metadata.nodataValue ? Gap : value;
    }
    const auto frame = ResultDataset::readFrame(request, control);
    if (!frame || row >= frame->rows || column >= frame->cols) return {};
    return frame->value(row, column);
}

Outcome read(const Source& source, int row, int column, bool terrainValid, const LoadControl& control)
{
    Outcome outcome;
    if (source.frames.isEmpty() || row < 0 || row >= source.rows || column < 0 || column >= source.columns) {
        outcome.error = QCoreApplication::translate("MarigramSeries", "Choose a cell inside the result grid.");
        return outcome;
    }
    const QPointF point = source.center(row, column);
    const auto offset = static_cast<std::size_t>(row) * static_cast<std::size_t>(source.columns) +
        static_cast<std::size_t>(column);
    const bool valid = source.validMask ? offset < source.validMask->size() && source.validMask->at(offset) != 0 : terrainValid;
    const auto total = static_cast<quint64>(source.frames.size());
    QMap<quint64, NativeAnalysisSample> native;
    if ((valid && source.native) || source.registration.registered()) {
        // Discover the saved gauge positions from the run contract, since
        // project gauges may have moved or been deleted since this run.
        auto manifest = TerminalRunManifest::load(source.directory, source.runId, ManifestVerification::ContractOnly, control);
        const bool bound = manifest.isValid() && manifest.manifestSha256() == source.manifestSha256;
        const auto gauge = bound && source.registration.registered() ? nearbyGauge(manifest, source, point) : std::nullopt;
        if (control.isCancelled()) return {};
        if (gauge || (valid && source.native)) {
            manifest = TerminalRunManifest::load(source.directory, source.runId, ManifestVerification::VerifyArtifacts, control);
            if (!manifest.isValid() || manifest.manifestSha256() != source.manifestSha256) {
                outcome.error = QCoreApplication::translate("MarigramSeries", "The result package changed or can no longer be verified.");
                return outcome;
            }
        }
        if (valid && source.native) {
            std::shared_ptr<const NativeResultAnalysis> analysis;
            NativeAnalysisSamples samples;
            QString error;
            const NativePointQuery query{point, NativeBoundaryPolicy::LowestElementIndex, {}, {}};
            const LoadControl nativeControl{control.cancelled, [&control](const LoadProgress& progress) {
                if (progress.phase == QStringLiteral("native_time_series"))
                    control.report({QStringLiteral("native"), {}, 0, 0, progress.datasetsCompleted, progress.datasetsTotal});
            }};
            if (!NativeResultAnalysis::load(manifest, analysis, &error, control) ||
                !analysis->pointTimeSeries(NSKTSH_SOLVER_QUANTITY_ETA, query, samples, &error, nativeControl)) {
                outcome.error = QCoreApplication::translate("MarigramSeries", "Could not read native DG samples: %1").arg(error);
                return outcome;
            }
            for (const auto& sample : samples.samples) native.insert(sample.step, sample);
        }
        if (gauge) {
            GaugeSeries series;
            QString error;
            if (series.load(manifest, &error, {}, control) && series.horizontalCrs() == source.crs &&
                series.verticalDatum() == source.datum && series.gaugeIds().contains(gauge->id)) {
                Trace trace;
                trace.method = Method::Recorded;
                trace.gaugeId = gauge->id;
                trace.gaugePosition = {gauge->x, gauge->y};
                const auto values = series.etaValues(gauge->id);
                for (qsizetype i = 0; i < values.size(); ++i)
                    trace.samples.append({series.timeSeconds().at(i), values.at(i)});
                outcome.recorded = std::move(trace);
            } else if (!error.isEmpty()) {
                outcome.warning = QCoreApplication::translate("MarigramSeries", "Recorded gauge unavailable: %1").arg(error);
            }
        }
    }
    bool usedNative = false, usedRaster = false;
    outcome.point.samples.reserve(source.frames.size());
    for (const auto& frame : source.frames) {
        if (control.isCancelled()) return {};
        const auto wet = valid && frame.wet ? readCell(*frame.wet, row, column, control) : std::optional<double>{1.0};
        if (!wet) {
            outcome.error = QCoreApplication::translate("MarigramSeries", "Could not read wet/dry field %1.").arg(frame.wet->datasetId);
            return outcome;
        }
        double value = Gap;
        const bool isWet = frame.wet ? (frame.wetIsDepth ? *wet > 0.0 && *wet != source.noData : *wet == 1.0) : true;
        if (valid && isWet) {
            const auto sample = native.constFind(frame.metadata.timestep);
            if (sample != native.cend() && sameTime(frame.metadata.timeSeconds, sample->timeSeconds) &&
                (sample->isValid() || sample->status == NativeSampleStatus::Masked)) {
                usedNative = true;
                if (sample->isValid()) value = sample->value;
            } else {
                const auto raster = readCell(frame.eta, row, column, control);
                if (!raster) {
                    outcome.error = QCoreApplication::translate("MarigramSeries", "Could not read frame %1.").arg(frame.eta.datasetId);
                    return outcome;
                }
                if (std::isfinite(*raster) && *raster != source.noData && *raster != -9999.0) value = *raster;
                usedRaster = true;
            }
        }
        outcome.point.samples.append({frame.metadata.timeSeconds, value});
        control.report({QStringLiteral("raster"), {}, 0, 0, static_cast<quint64>(outcome.point.samples.size()), total});
    }
    outcome.point.method = usedNative ? (usedRaster ? Method::NativeAndRaster : Method::Native) : Method::Raster;
    return outcome;
}

} // namespace MarigramSeries
