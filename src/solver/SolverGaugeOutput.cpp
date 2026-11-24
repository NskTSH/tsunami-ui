#include "SolverGaugeOutput.h"
#include "model/GaugeDefinition.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>
#include <QStringDecoder>
#include <QtEndian>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace {
bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }

bool Plain(const QString& text)
{
    if (text.isEmpty() || text.size() > 4096 || text.contains(QLatin1Char('='))) return false;
    return std::none_of(text.cbegin(), text.cend(), [](QChar character) {
        return character.unicode() < 32 || character.unicode() == 127;
    });
}

bool SafePath(const QString& path)
{
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) return false;
    QString current = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (current.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive)) return false;
    for (const auto& part : current.split(QLatin1Char('/'))) {
        const auto lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower.startsWith(QStringLiteral(".env")) ||
            lower.endsWith(QStringLiteral(".pem")) || lower.endsWith(QStringLiteral(".key")) ||
            lower.endsWith(QStringLiteral(".pfx"))) return false;
    }
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const auto parent = info.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}

bool CloseTime(double actual, double expected)
{
    return std::isfinite(actual) && std::abs(actual - expected) <=
        64 * std::numeric_limits<double>::epsilon() * std::max({1.0, std::abs(actual), std::abs(expected)});
}

QByteArray Number(double value)
{ return value == 0 && std::signbit(value) ? QByteArrayLiteral("-0") : QByteArray::number(value, 'g', 17); }

QString Bits(double value)
{
    QByteArray bytes(8, Qt::Uninitialized);
    qToLittleEndian<quint64>(std::bit_cast<quint64>(value), bytes.data());
    return QString::fromLatin1(bytes.toHex());
}
} // namespace

struct SolverGaugeOutput::State
{
    QList<GaugeDefinition> points;
    QString crs;
    QString datum;
    QString inputError;
    QString staging;
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    quint64 maximumBytes = SolverGaugeOutput::MaximumBytes;
    quint64 written = 0;
    quint64 steps = 0;
    quint64 interval = 0;
    quint64 expectedRows = 0;
    quint64 rows = 0;
    quint64 nextStep = 0;
    double stepSeconds = 0;
    double lastTime = 0;
    quint32 evaluationMethod = 0;
    bool begun = false;
    bool requested = false;
    bool finished = false;
    bool invalid = false;
    bool finalSeen = false;

    bool write(const QByteArray& bytes, QString* error, const LoadControl& control)
    {
        if (static_cast<quint64>(bytes.size()) > maximumBytes - qMin(written, maximumBytes))
            return Fail(error, QStringLiteral("Gauge output exceeds its staging byte limit."));
        for (qsizetype offset = 0; offset < bytes.size(); offset += LoadIo::ChunkBytes) {
            if (control.isCancelled()) return Fail(error, QStringLiteral("Gauge output was cancelled."));
            const auto count = qMin<qsizetype>(LoadIo::ChunkBytes, bytes.size() - offset);
            QStorageInfo volume(staging);
            volume.refresh();
            constexpr quint64 reserve = 64ULL * 1024 * 1024;
            if (!volume.isValid() || !volume.isReady() || volume.bytesAvailable() < 0 ||
                static_cast<quint64>(volume.bytesAvailable()) < reserve + static_cast<quint64>(count))
                return Fail(error, QStringLiteral("Insufficient disk space for gauge output and its reserve."));
            if (file.write(bytes.constData() + offset, count) != count)
                return Fail(error, QStringLiteral("Cannot persist gauge output: %1").arg(file.errorString()));
            hash.addData(QByteArrayView(bytes.constData() + offset, count));
            written += static_cast<quint64>(count);
            control.report({QStringLiteral("solver_gauges_write"), file.fileName(), written, 0, rows, expectedRows});
            if (control.isCancelled()) return Fail(error, QStringLiteral("Gauge output was cancelled."));
        }
        return true;
    }
};

SolverGaugeOutput::SolverGaugeOutput(const nsktsh_solver_input_v2& input, quint32 evaluationMethod,
    QString horizontalCrs, QString verticalDatum, quint64 maximumBytes)
    : state_(std::make_unique<State>())
{
    auto& value = *state_;
    value.crs = std::move(horizontalCrs);
    value.datum = std::move(verticalDatum);
    value.maximumBytes = qMin(maximumBytes, MaximumBytes);
    value.steps = input.base.steps;
    value.stepSeconds = input.base.step_seconds;
    value.interval = input.gauges.sample_interval_steps;
    value.evaluationMethod = input.gauges.point_count ? evaluationMethod : 0;
    value.requested = input.gauges.point_count != 0;
    const auto reject = [&](const QString& message) { value.inputError = message; };
    if (input.abi_version != NSKTSH_SOLVER_ABI_V2 || input.struct_size != sizeof(input) ||
        input.base.abi_version != NSKTSH_SOLVER_ABI_V1 || input.base.struct_size != sizeof(input.base) ||
        input.gauges.struct_size != sizeof(input.gauges) || input.gauges.quantity != NSKTSH_SOLVER_QUANTITY_ETA ||
        input.gauges.point_count > static_cast<quint64>(GaugeDefinitions::MaximumCount) ||
        (input.gauges.point_count && !input.gauges.points) || !value.steps ||
        !std::isfinite(value.stepSeconds) || value.stepSeconds <= 0 ||
        !std::isfinite(value.stepSeconds * static_cast<double>(value.steps)) ||
        !Plain(value.crs) || !Plain(value.datum) ||
        (input.gauges.point_count ? value.interval == 0 : value.interval != 0)) {
        reject(QStringLiteral("Gauge request ABI, time, coordinates or cadence are invalid.")); return;
    }
    if (input.gauges.point_count && evaluationMethod != NSKTSH_SOLVER_GAUGE_REGULAR_STATE &&
        evaluationMethod != NSKTSH_SOLVER_GAUGE_FINEST_GRID_STATE && evaluationMethod != NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE) {
        reject(QStringLiteral("Gauge evaluation must name the provider's actual state method.")); return;
    }
    for (quint64 index = 0; index < input.gauges.point_count; ++index) {
        const auto& point = input.gauges.points[index];
        if (point.struct_size != sizeof(point) || point.reserved || !point.id.data || !point.id.size || point.id.size > 256) {
            reject(QStringLiteral("Gauge point identity or ABI is invalid.")); return;
        }
        QStringDecoder decoder(QStringDecoder::Utf8);
        const auto id = decoder.decode(QByteArrayView(point.id.data, static_cast<qsizetype>(point.id.size)));
        if (decoder.hasError()) { reject(QStringLiteral("Gauge point ID is not UTF-8.")); return; }
        value.points.append({id, point.x_m, point.y_m});
    }
    value.inputError = GaugeDefinitions::validate(value.points);
    if (!value.inputError.isEmpty() || value.points.isEmpty()) return;
    const quint64 multiples = value.steps / value.interval;
    const quint64 tail = value.steps % value.interval ? 1 : 0;
    if (multiples > std::numeric_limits<quint64>::max() - 1 - tail) {
        reject(QStringLiteral("Gauge sample count overflows the supported range.")); return;
    }
    value.expectedRows = multiples + 1 + tail;
    const quint64 minimumRowBytes = 4 + 2 * static_cast<quint64>(value.points.size());
    if (value.expectedRows > MaximumBytes / minimumRowBytes)
        reject(QStringLiteral("Gauge schedule cannot fit the bounded observation table."));
}

SolverGaugeOutput::~SolverGaugeOutput() = default;
bool SolverGaugeOutput::enabled() const { return state_->requested; }
quint64 SolverGaugeOutput::bytesWritten() const { return state_->written; }
void SolverGaugeOutput::setByteLimit(quint64 maximumBytes) { state_->maximumBytes = qMin(maximumBytes, MaximumBytes); }

bool SolverGaugeOutput::begin(const QString& stagingDirectory, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    auto& value = *state_;
    if (value.begun || value.invalid || !value.inputError.isEmpty())
        return Fail(error, value.inputError.isEmpty() ? QStringLiteral("Gauge output has already begun or failed.") : value.inputError);
    value.invalid = true;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Gauge output was cancelled."));
    if (!SafePath(stagingDirectory) || !QFileInfo(stagingDirectory).isDir())
        return Fail(error, QStringLiteral("Gauge output requires a safe private staging directory."));
    value.staging = QFileInfo(stagingDirectory).absoluteFilePath();
    if (enabled()) {
        const QString results = QDir(value.staging).filePath(QStringLiteral("results"));
        const QString path = QDir(results).filePath(QStringLiteral("gauges.csv"));
        if (!SafePath(results) || (!QFileInfo::exists(results) && !QDir(value.staging).mkdir(QStringLiteral("results"))) ||
            !QFileInfo(results).isDir() || !SafePath(path) || QFileInfo::exists(path))
            return Fail(error, QStringLiteral("Gauge result destination is unsafe or already exists."));
        value.file.setFileName(path);
        if (!value.file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return Fail(error, QStringLiteral("Cannot create gauge output: %1").arg(value.file.errorString()));
        QByteArray header("completed_step,time_seconds");
        for (const auto& point : std::as_const(value.points)) header += ',' + point.id.toUtf8() + "_eta_m";
        header += '\n';
        if (!value.write(header, error, control)) return false;
    }
    value.begun = true;
    value.invalid = false;
    return true;
}

bool SolverGaugeOutput::append(const nsktsh_solver_gauge_sample_v2& sample, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    auto& value = *state_;
    if (!value.begun || value.finished || value.invalid)
        return Fail(error, QStringLiteral("Gauge output is not active or has rejected a sample."));
    value.invalid = true;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Gauge output was cancelled."));
    if (!enabled() || value.finalSeen || sample.struct_size != sizeof(sample) || sample.quantity != NSKTSH_SOLVER_QUANTITY_ETA ||
        !sample.values || sample.value_count != static_cast<quint64>(value.points.size()) ||
        sample.completed_step != value.nextStep || sample.time_seconds < 0 ||
        (value.rows && sample.time_seconds <= value.lastTime) ||
        !CloseTime(sample.time_seconds, static_cast<double>(sample.completed_step) * value.stepSeconds))
        return Fail(error, QStringLiteral("Gauge sample omitted, duplicated or changed its requested quantity, shape, cadence or time."));
    QByteArray row = QByteArray::number(sample.completed_step) + ',' + Number(sample.time_seconds);
    for (quint64 index = 0; index < sample.value_count; ++index) {
        if (!std::isfinite(sample.values[index]))
            return Fail(error, QStringLiteral("Gauge sample contains a non-finite ETA."));
        row += ',' + Number(sample.values[index]);
    }
    row += '\n';
    if (!value.write(row, error, control)) return false;
    ++value.rows;
    value.lastTime = sample.time_seconds;
    value.finalSeen = sample.completed_step == value.steps;
    if (!value.finalSeen)
        value.nextStep = value.interval >= value.steps - sample.completed_step ? value.steps : sample.completed_step + value.interval;
    value.invalid = false;
    return true;
}

bool SolverGaugeOutput::finish(QJsonArray& artifacts, QStringList& datasetLines, int datasetIndex,
    QJsonObject& observationMetadata, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    auto& value = *state_;
    if (!value.begun || value.finished || value.invalid || datasetIndex < 0 || value.written > value.maximumBytes)
        return Fail(error, QStringLiteral("Gauge output is not ready for final admission."));
    value.invalid = true;
    if (control.isCancelled()) return Fail(error, QStringLiteral("Gauge output was cancelled."));
    if (enabled() && (!value.finalSeen || value.rows != value.expectedRows))
        return Fail(error, QStringLiteral("Solver completed without the full requested gauge schedule."));
    const QJsonObject request{{QStringLiteral("quantity"), QStringLiteral("water_surface_elevation")},
        {QStringLiteral("units"), QStringLiteral("m")}, {QStringLiteral("points"), GaugeDefinitions::toJson(value.points)},
        {QStringLiteral("sample_interval_steps"), QString::number(value.interval)},
        {QStringLiteral("evaluation_method"), static_cast<int>(value.evaluationMethod)},
        {QStringLiteral("steps"), QString::number(value.steps)}, {QStringLiteral("step_seconds_f64le"), Bits(value.stepSeconds)}};
    QJsonArray newArtifacts;
    QStringList newLines;
    if (enabled()) {
        if (!value.file.flush() || value.file.size() < 0 || static_cast<quint64>(value.file.size()) != value.written)
            return Fail(error, QStringLiteral("Gauge output could not be flushed completely."));
        value.file.close();
        const QString hash = QString::fromLatin1(value.hash.result().toHex());
        const quint64 columns = static_cast<quint64>(value.points.size()) + 2;
        newArtifacts.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("gauge_timeseries")},
            {QStringLiteral("path"), QStringLiteral("results/gauges.csv")},
            {QStringLiteral("sha256"), hash}, {QStringLiteral("size_bytes"), static_cast<qint64>(value.written)},
            {QStringLiteral("shape"), QJsonArray{static_cast<qint64>(value.rows), static_cast<qint64>(columns)}},
            {QStringLiteral("dtype"), QStringLiteral("point-gauge-timeseries-v1")},
            {QStringLiteral("required"), true}, {QStringLiteral("media_type"), QStringLiteral("text/csv; charset=utf-8")}});
        const QString prefix = QStringLiteral("dataset.%1.").arg(datasetIndex);
        newLines = {prefix + QStringLiteral("id=gauge_timeseries"), prefix + QStringLiteral("artifact_id=gauge_timeseries"),
            prefix + QStringLiteral("dataset_type=point_gauge_timeseries"), prefix + QStringLiteral("timestep=") + QString::number(value.steps),
            prefix + QStringLiteral("time_seconds=") + QString::number(static_cast<double>(value.steps) * value.stepSeconds, 'g', 17),
            prefix + QStringLiteral("rows=") + QString::number(value.rows), prefix + QStringLiteral("columns=") + QString::number(columns),
            prefix + QStringLiteral("orientation=observations_by_column_v1"), prefix + QStringLiteral("dtype=csv_float64"),
            prefix + QStringLiteral("units=time_seconds_and_water_surface_elevation_m"),
            prefix + QStringLiteral("horizontal_crs=") + value.crs, prefix + QStringLiteral("vertical_datum=") + value.datum,
            prefix + QStringLiteral("sha256=") + hash};
    }
    if (control.isCancelled()) return Fail(error, QStringLiteral("Gauge output was cancelled."));
    for (const auto& artifact : newArtifacts) artifacts.append(artifact);
    datasetLines += newLines;
    observationMetadata = {{QStringLiteral("schema_version"), 1}, {QStringLiteral("gauge_request"), request}};
    value.finished = true;
    value.invalid = false;
    return true;
}
