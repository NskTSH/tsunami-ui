#include "SolverResultPackage.h"

#include "model/ResultDataset.h"
#include "model/TerminalResultIndex.h"
#include "model/TerminalRunManifest.h"
#include "model/SolverGridProvenance.h"
#include "SolverGaugeOutput.h"
#include "SolverNativeOutput.h"
#include "SolverBuildingLoadOutput.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QtEndian>

#include <bit>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace {
constexpr quint64 ReserveBytes = 64ULL * 1024 * 1024;
constexpr quint64 EtaMask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
constexpr quint64 RasterMask = EtaMask | NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X) |
    NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y);

bool Fail(QString* error, const QString& text)
{ if (error) *error = text; return false; }

bool Plain(const QString& text)
{
    if (text.isEmpty() || text.size() > 4096 || text.contains('=') || QString::fromUtf8(text.toUtf8()) != text) return false;
    for (const auto character : text)
        if (character.unicode() < 32 || character.unicode() == 127) return false;
    return true;
}

bool Text(nsktsh_solver_string_v1 value, quint64 maximum, QString& output)
{
    if (!value.data || !value.size || value.size > maximum) return false;
    QStringDecoder decoder(QStringDecoder::Utf8);
    output = decoder.decode(QByteArrayView(value.data, static_cast<qsizetype>(value.size)));
    return !decoder.hasError() && Plain(output);
}

bool SafePath(const QString& path)
{
    const QString absolute = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (path.isEmpty() || absolute.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive)) return false;
    for (const auto& part : absolute.split('/')) {
        const QString lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower.startsWith(QStringLiteral(".env")) ||
            lower.endsWith(QStringLiteral(".pfx")) || lower.endsWith(QStringLiteral(".key")) ||
            lower.endsWith(QStringLiteral(".pem"))) return false;
    }
    QString current = absolute;
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const QString parent = info.absolutePath();
        if (parent == current) return true;
        current = parent;
    }
    return false;
}

QString Sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QString Bits(double value)
{
    char bytes[8];
    qToLittleEndian<quint64>(std::bit_cast<quint64>(value), bytes);
    return QString::fromLatin1(QByteArray(bytes, 8).toHex());
}

QJsonObject Artifact(const QString& id, const QString& relative, const QString& sha,
                     qint64 bytes, const QJsonArray& shape, const QString& dtype)
{
    return {{"id", id}, {"path", relative}, {"sha256", sha}, {"size_bytes", bytes},
        {"shape", shape}, {"dtype", dtype}, {"required", true},
        {"media_type", QStringLiteral("text/plain; charset=utf-8")}};
}

QString Quantity(uint32_t value)
{
    switch (value) {
    case NSKTSH_SOLVER_QUANTITY_ETA: return QStringLiteral("water_surface_elevation");
    case NSKTSH_SOLVER_QUANTITY_DEPTH: return QStringLiteral("water_depth");
    case NSKTSH_SOLVER_QUANTITY_DISCHARGE_X: return QStringLiteral("discharge_x");
    case NSKTSH_SOLVER_QUANTITY_DISCHARGE_Y: return QStringLiteral("discharge_y");
    case NSKTSH_SOLVER_QUANTITY_BED: return QStringLiteral("bed_elevation");
    case NSKTSH_SOLVER_QUANTITY_VELOCITY_X: return QStringLiteral("velocity_u");
    case NSKTSH_SOLVER_QUANTITY_VELOCITY_Y: return QStringLiteral("velocity_v");
    default: return {};
    }
}

QString Units(uint32_t value)
{
    return value == NSKTSH_SOLVER_QUANTITY_DISCHARGE_X || value == NSKTSH_SOLVER_QUANTITY_DISCHARGE_Y
        ? QStringLiteral("m2/s") : value == NSKTSH_SOLVER_QUANTITY_VELOCITY_X || value == NSKTSH_SOLVER_QUANTITY_VELOCITY_Y
        ? QStringLiteral("m/s") : QStringLiteral("m");
}
}

struct SolverResultPackage::State
{
    QString destination;
    QString runId;
    QString solverId;
    QString solverVersion;
    QString crs;
    QString datum;
    quint64 rootRows = 0;
    quint64 rootColumns = 0;
    quint64 steps = 0;
    quint64 interval = 0;
    quint64 requiredRasterMask = EtaMask;
    quint64 baseRequiredCapabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    QMap<QString, quint64> nextSamples;
    QSet<QString> completedQuantities;
    QMap<QString, QString> legacyUnits;
    QMap<QString, quint64> legacyFirstSteps;
    QMap<QString, QString> legacySampling;
    QSet<QString> primaryQuantities;
    nsktsh_solver_grid_v1 root{};
    nsktsh_solver_input_v2 inputV2{};
    bool v2 = false;
    bool v3 = false;
    bool acceptingProjection = false;
    bool writingBathymetry = false;
    bool providerBathymetryMatchesRoot = true;
    uint32_t gaugeEvaluationMethod = 0;
    std::unique_ptr<SolverGaugeOutput> gauges;
    std::unique_ptr<SolverNativeOutput> native;
    std::unique_ptr<SolverBuildingLoadOutput> buildingLoads;
    quint64 gaugeCharged = 0, nativeCharged = 0, buildingCharged = 0;
    double stepSeconds = 0;
    quint64 maximumFrameBytes = 0;
    quint64 maximumStagingBytes = 0;
    quint64 written = 0;
    quint64 lastStep = 0;
    double lastTime = 0;
    bool hasFrame = false;
    bool published = false;
    bool invalid = false;
    LoadControl control;
    std::unique_ptr<QTemporaryDir> staging;
    QJsonArray artifacts;
    QJsonObject hostRunBinding;
    QStringList datasetLines;
    QSet<QString> samples;
    QDateTime started = QDateTime::currentDateTimeUtc();
    int frames = 0;

    ~State()
    {
        // Close any streaming handles before QTemporaryDir removes unpublished
        // files on Windows. Declaration order must not leave open gauge files.
        native.reset();
        gauges.reset();
        buildingLoads.reset();
    }

    quint64 remaining() const { return maximumStagingBytes - qMin(written, maximumStagingBytes); }
    bool charge(quint64 bytes, quint64& charged, QString* error)
    {
        if (bytes < charged || bytes - charged > remaining())
            return Fail(error, QStringLiteral("Solver result stream exceeded the shared staging byte limit."));
        written += bytes - charged; charged = bytes;
        return true;
    }

    bool write(QFile& file, const QByteArray& bytes, QString* error)
    {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Solver run cancelled."));
        if (static_cast<quint64>(bytes.size()) > maximumStagingBytes - qMin(written, maximumStagingBytes))
            return Fail(error, QStringLiteral("Solver results exceed the staging byte limit."));
        QStorageInfo volume(staging->path());
        volume.refresh();
        if (!volume.isValid() || !volume.isReady() || volume.bytesAvailable() < 0 ||
            static_cast<quint64>(volume.bytesAvailable()) < ReserveBytes + static_cast<quint64>(bytes.size()))
            return Fail(error, QStringLiteral("Insufficient disk space for solver results and reserve."));
        if (file.write(bytes) != bytes.size()) return Fail(error, file.errorString());
        written += static_cast<quint64>(bytes.size());
        return true;
    }

    bool document(const QString& relative, const QByteArray& bytes, QString* error)
    {
        QFile file(QDir(staging->path()).filePath(relative));
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Fail(error, file.errorString());
        if (!write(file, bytes, error)) return false;
        return file.flush() || Fail(error, file.errorString());
    }
};

SolverResultPackage::SolverResultPackage(QString destination, QString runId, QString solverId,
    QString solverVersion, QString horizontalCrs, QString verticalDatum,
    const nsktsh_solver_input_v1& input, quint64 maximumFrameBytes,
    quint64 maximumStagingBytes, LoadControl control)
    : state_(std::make_unique<State>())
{
    auto& value = *state_;
    value.destination = QFileInfo(destination).absoluteFilePath();
    value.runId = std::move(runId); value.solverId = std::move(solverId);
    value.solverVersion = std::move(solverVersion);
    value.crs = std::move(horizontalCrs); value.datum = std::move(verticalDatum);
    if (input.grids && input.grid_count) {
        value.rootRows = input.grids[0].rows; value.rootColumns = input.grids[0].columns;
        value.root = input.grids[0];
    }
    value.steps = input.steps; value.stepSeconds = input.step_seconds;
    value.interval = input.snapshot_interval_steps;
    if (input.grid_count > 1) value.baseRequiredCapabilities |= NSKTSH_SOLVER_CAP_GRID_HIERARCHY;
    if (input.mesh_count) value.baseRequiredCapabilities |= NSKTSH_SOLVER_CAP_TRIANGLE_MESH;
    value.maximumFrameBytes = maximumFrameBytes;
    value.maximumStagingBytes = maximumStagingBytes; value.control = std::move(control);
}

SolverResultPackage::SolverResultPackage(QString destination, QString runId, QString solverId,
    QString solverVersion, QString horizontalCrs, QString verticalDatum,
    const nsktsh_solver_input_v2& input, uint32_t gaugeEvaluationMethod,
    quint64 maximumFrameBytes, quint64 maximumStagingBytes, LoadControl control)
    : SolverResultPackage(std::move(destination), std::move(runId), std::move(solverId), std::move(solverVersion),
        std::move(horizontalCrs), std::move(verticalDatum), input.base, maximumFrameBytes, maximumStagingBytes, std::move(control))
{
    auto& value = *state_;
    value.v2 = true; value.inputV2 = input; value.gaugeEvaluationMethod = gaugeEvaluationMethod;
    value.requiredRasterMask = input.raster_quantity_mask;
    value.nextSamples.clear();
    for (uint32_t quantity : {NSKTSH_SOLVER_QUANTITY_ETA, NSKTSH_SOLVER_QUANTITY_VELOCITY_X, NSKTSH_SOLVER_QUANTITY_VELOCITY_Y})
        if (input.raster_quantity_mask & NSKTSH_SOLVER_QUANTITY_BIT(quantity))
            value.nextSamples.insert(Quantity(quantity), value.interval ? 0 : value.steps);
    value.gauges = std::make_unique<SolverGaugeOutput>(input, input.gauges.point_count ? gaugeEvaluationMethod : 0, value.crs, value.datum, maximumStagingBytes);
    if (input.native_output.quantity_mask)
        value.native = std::make_unique<SolverNativeOutput>(input, value.crs, value.datum, maximumFrameBytes, maximumStagingBytes);
}

SolverResultPackage::SolverResultPackage(QString destination, QString runId, QString solverId,
    QString solverVersion, QString horizontalCrs, QString verticalDatum,
    const nsktsh_solver_input_v3& input, uint32_t gaugeEvaluationMethod,
    quint64 maximumFrameBytes, quint64 maximumStagingBytes, LoadControl control)
    : SolverResultPackage(std::move(destination), std::move(runId), std::move(solverId), std::move(solverVersion),
        std::move(horizontalCrs), std::move(verticalDatum), input.base, gaugeEvaluationMethod,
        maximumFrameBytes, maximumStagingBytes, std::move(control))
{
    auto& value = *state_; value.v3 = true;
    value.buildingLoads = std::make_unique<SolverBuildingLoadOutput>(input, value.crs, value.datum, maximumStagingBytes);
    // Persist the immutable copy, independent of borrowed provider inputs.
    if (value.buildingLoads->enabled()) value.root = value.buildingLoads->root();
}

SolverResultPackage::~SolverResultPackage() = default;
int SolverResultPackage::frameCount() const { return state_->frames; }

bool SolverResultPackage::begin(QString* error)
{
    auto& value = *state_;
    if (error) error->clear();
    static const QRegularExpression id(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,47}$"));
    const QFileInfo destination(value.destination);
    if (value.staging || !id.match(value.runId).hasMatch() || !SafePath(value.destination) ||
        destination.exists() || !Plain(value.crs) || !Plain(value.datum) ||
        value.rootRows == 0 || value.rootColumns == 0 ||
        value.maximumFrameBytes == 0 || value.maximumStagingBytes == 0 || value.steps == 0 ||
        !std::isfinite(value.stepSeconds) || value.stepSeconds <= 0 || !std::isfinite(value.stepSeconds * static_cast<double>(value.steps)) ||
        (value.v2 && (value.inputV2.abi_version != NSKTSH_SOLVER_ABI_V2 || value.inputV2.struct_size != sizeof(value.inputV2) ||
            value.inputV2.base.abi_version != NSKTSH_SOLVER_ABI_V1 || value.inputV2.base.struct_size != sizeof(value.inputV2.base) ||
            (value.requiredRasterMask & EtaMask) == 0 || (value.requiredRasterMask & ~RasterMask) != 0 ||
            (value.native && (value.inputV2.native_output.quantity_mask & value.requiredRasterMask) != value.requiredRasterMask))))
        return Fail(error, QStringLiteral("Solver result destination or package identity is invalid or already exists."));
    if (value.control.isCancelled()) return Fail(error, QStringLiteral("Solver run cancelled."));
    if (!QDir().mkpath(destination.absolutePath()) || !SafePath(value.destination) || QFileInfo::exists(value.destination))
        return Fail(error, QStringLiteral("Cannot create a safe application-owned solver result directory."));
    value.staging = std::make_unique<QTemporaryDir>(destination.absoluteDir().filePath(QStringLiteral(".solver-run-XXXXXX")));
    if (!value.staging->isValid() || !SafePath(value.staging->path()) ||
        !QDir(value.staging->path()).mkdir(QStringLiteral("results")))
        return Fail(error, QStringLiteral("Cannot create private solver result staging."));
    if (value.gauges) {
        value.gauges->setByteLimit(value.remaining());
        if (!value.gauges->begin(value.staging->path(), error, value.control) ||
            !value.charge(value.gauges->bytesWritten(), value.gaugeCharged, error)) { value.invalid = true; return false; }
    }
    if (value.native && (!value.native->setRemainingBudget(value.remaining(), error) ||
        !value.native->begin(value.staging->path(), error, value.control) ||
        !value.charge(value.native->bytesWritten(), value.nativeCharged, error))) { value.invalid = true; return false; }
    if (value.buildingLoads) {
        value.buildingLoads->setByteLimit(value.remaining());
        if (!value.buildingLoads->begin(value.staging->path(), error, value.control) ||
            !value.charge(value.buildingLoads->bytesWritten(), value.buildingCharged, error)) { value.invalid = true; return false; }
    }
    return true;
}

bool SolverResultPackage::appendFrame(const nsktsh_solver_frame_v1& frame, QString* error)
{
    auto& value = *state_;
    if (!value.staging || value.published || value.invalid) return Fail(error, QStringLiteral("Solver result staging is not active or has rejected a frame."));
    // Latch every failed append. A caller cannot ignore a rejected frame and
    // subsequently publish a successful package containing only earlier data.
    value.invalid = true;
    if (value.control.isCancelled()) return Fail(error, QStringLiteral("Solver run cancelled."));
    QString quantity;
    QString units;
    const double duration = value.stepSeconds * static_cast<double>(value.steps);
    const double expectedTime = static_cast<double>(frame.timestep) * value.stepSeconds;
    const double tolerance = 1e-9 * qMax(1.0, qAbs(expectedTime));
    const double durationTolerance = 1e-9 * qMax(1.0, qAbs(duration));
    if (frame.struct_size != sizeof(nsktsh_solver_frame_v1) || frame.grid_index != 0 ||
        !Text(frame.quantity, 128, quantity) || !Text(frame.units, 64, units) ||
        !frame.values || frame.rows != value.rootRows || frame.columns != value.rootColumns ||
        frame.rows == 0 || frame.columns == 0 ||
        frame.rows > value.maximumFrameBytes / sizeof(double) / frame.columns ||
        frame.value_count != frame.rows * frame.columns ||
        frame.rows > static_cast<quint64>(std::numeric_limits<int>::max()) ||
        frame.columns > static_cast<quint64>(std::numeric_limits<int>::max()) ||
        frame.timestep > value.steps || frame.timestep > static_cast<quint64>(std::numeric_limits<int>::max()) ||
        !std::isfinite(frame.time_seconds) || frame.time_seconds < 0 || !std::isfinite(duration) ||
        frame.time_seconds > duration + durationTolerance ||
        qAbs(frame.time_seconds - expectedTime) > tolerance ||
        (value.hasFrame && (frame.timestep < value.lastStep || frame.time_seconds + tolerance < value.lastTime)) ||
        value.frames >= 10000)
        return Fail(error, QStringLiteral("Solver returned an invalid, oversized or unsupported root-grid frame."));
    if (value.native && !value.acceptingProjection && !value.writingBathymetry)
        return Fail(error, QStringLiteral("Native output must be supplied as typed polynomial fields, not duplicate raster callbacks."));
    if (!value.v2 && !value.writingBathymetry) {
        if (!value.nextSamples.contains(quantity)) {
            // ABI v1 did not declare a fixed quantity enum. Keep arbitrary
            // safe quantity/unit pairs, full snapshot series, known static
            // fields at the start/end and optional terminal diagnostics.
            if (frame.timestep != value.steps && (value.interval == 0 || frame.timestep != 0))
                return Fail(error, QStringLiteral("Solver raster output is outside its requested cadence."));
            TerminalResultDataset metadata; metadata.datasetType = quantity;
            const QString sampling = metadata.isStatic() ? QStringLiteral("static_once")
                : frame.timestep == value.steps ? QStringLiteral("terminal") : QStringLiteral("snapshots");
            value.nextSamples.insert(quantity, frame.timestep);
            value.legacyUnits.insert(quantity, units);
            value.legacyFirstSteps.insert(quantity, frame.timestep);
            value.legacySampling.insert(quantity, sampling);
            if (sampling == QStringLiteral("snapshots") || (!value.interval && frame.timestep == value.steps))
                value.primaryQuantities.insert(quantity);
        } else if (value.legacyUnits.value(quantity) != units) {
            return Fail(error, QStringLiteral("Solver changed the units of an existing raster quantity."));
        }
        // A known static field beginning at zero may also be emitted as a full
        // snapshot series. Promote it only when the next scheduled sample is
        // actually supplied; one static-at-zero sample alone remains optional.
        if (value.legacySampling.value(quantity) == QStringLiteral("static_once") &&
            value.legacyFirstSteps.value(quantity) == 0 && value.completedQuantities.contains(quantity)) {
            value.legacySampling[quantity] = QStringLiteral("snapshots");
            value.completedQuantities.remove(quantity); value.primaryQuantities.insert(quantity);
        }
    }
    const bool scheduled = value.nextSamples.contains(quantity) && !value.writingBathymetry;
    if (scheduled && (value.completedQuantities.contains(quantity) || frame.timestep != value.nextSamples.value(quantity)))
        return Fail(error, QStringLiteral("Solver raster output is missing, duplicated or outside its requested cadence."));
    if (value.v2 && !value.writingBathymetry && !scheduled)
        return Fail(error, QStringLiteral("Solver returned an unrequested raster quantity."));
    if (value.v2 && !value.writingBathymetry && units != (quantity == QStringLiteral("water_surface_elevation") ? QStringLiteral("m") : QStringLiteral("m/s")))
        return Fail(error, QStringLiteral("Solver returned raster units inconsistent with the typed output request."));
    const QString sample = quantity + QLatin1Char('\n') + QString::number(frame.timestep);
    if (value.samples.contains(sample)) return Fail(error, QStringLiteral("Solver returned a duplicate quantity/timestep frame."));
    const QString artifactId = QStringLiteral("field_%1").arg(value.frames, 6, 10, QLatin1Char('0'));
    const QString relative = QStringLiteral("results/%1.txt").arg(artifactId);
    QFile file(QDir(value.staging->path()).filePath(relative));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Fail(error, file.errorString());
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray block;
    block.reserve(static_cast<qsizetype>(LoadIo::ChunkBytes + 64));
    const auto flush = [&]() {
        if (block.isEmpty()) return true;
        if (!value.write(file, block, error)) return false;
        hash.addData(block); block.clear();
        return true;
    };
    // The durable raster contract is x-rows/y-columns. Callback data is
    // north-first row-major; transpose here, never inside the solver DLL.
    for (quint64 column = 0; column < frame.columns; ++column) {
        for (quint64 row = 0; row < frame.rows; ++row) {
            const double number = frame.values[static_cast<std::size_t>(row * frame.columns + column)];
            if (!std::isfinite(number)) return Fail(error, QStringLiteral("Solver returned a non-finite frame value."));
            if (quantity == QStringLiteral("bathymetry_depth") && !value.writingBathymetry) {
                const quint64 index = row * frame.columns + column;
                if (!value.root.depth || index >= value.root.value_count || !std::isfinite(value.root.depth[index]) || number != value.root.depth[index])
                    value.providerBathymetryMatchesRoot = false;
            }
            block += QByteArray::number(number, 'g', 17);
            block += row + 1 == frame.rows ? '\n' : ' ';
            if (block.size() >= LoadIo::ChunkBytes && !flush()) return false;
        }
    }
    if (!flush() || !file.flush()) return Fail(error, error && !error->isEmpty() ? *error : file.errorString());
    const qint64 size = file.size();
    file.close();
    const QString sha = QString::fromLatin1(hash.result().toHex());
    value.artifacts.append(Artifact(artifactId, relative, sha, size,
        {static_cast<qint64>(frame.columns), static_cast<qint64>(frame.rows)}, QStringLiteral("float64-text-matrix")));
    const QString prefix = QStringLiteral("dataset.%1.").arg(value.frames);
    value.datasetLines.append({prefix + QStringLiteral("id=") + artifactId,
        prefix + QStringLiteral("artifact_id=") + artifactId,
        prefix + QStringLiteral("dataset_type=") + quantity,
        prefix + QStringLiteral("timestep=") + QString::number(frame.timestep),
        prefix + QStringLiteral("time_seconds=") + QString::number(frame.time_seconds, 'g', 17),
        prefix + QStringLiteral("rows=") + QString::number(frame.columns),
        prefix + QStringLiteral("columns=") + QString::number(frame.rows),
        prefix + QStringLiteral("orientation=x_rows_y_columns"), prefix + QStringLiteral("dtype=float64"),
        prefix + QStringLiteral("units=") + units, prefix + QStringLiteral("horizontal_crs=") + value.crs,
        prefix + QStringLiteral("vertical_datum=") + value.datum, prefix + QStringLiteral("sha256=") + sha});
    value.samples.insert(sample); ++value.frames;
    value.lastStep = frame.timestep; value.lastTime = frame.time_seconds; value.hasFrame = true;
    if (value.control.isCancelled()) return Fail(error, QStringLiteral("Solver run cancelled."));
    if (scheduled) {
        if (frame.timestep == value.steps || (!value.v2 && value.legacySampling.value(quantity) != QStringLiteral("snapshots")))
            value.completedQuantities.insert(quantity);
        if (frame.timestep != value.steps)
            value.nextSamples[quantity] = value.interval > value.steps - frame.timestep ? value.steps : frame.timestep + value.interval;
    }
    value.invalid = false;
    return true;
}

bool SolverResultPackage::appendGauge(const nsktsh_solver_gauge_sample_v2& sample, QString* error)
{
    auto& value = *state_;
    if (!value.staging || value.published || value.invalid)
        return Fail(error, QStringLiteral("Solver gauge output staging is not active or has rejected data."));
    value.invalid = true;
    if (!value.gauges || !value.gauges->enabled())
        return Fail(error, QStringLiteral("Solver gauge output is not active or was not requested."));
    value.gauges->setByteLimit(value.gauges->bytesWritten() + value.remaining());
    if (!value.gauges->append(sample, error, value.control) ||
        !value.charge(value.gauges->bytesWritten(), value.gaugeCharged, error)) return false;
    value.invalid = false;
    return true;
}

bool SolverResultPackage::appendGeometry(const nsktsh_solver_geometry_v2& geometry, QString* error)
{
    auto& value = *state_;
    if (!value.staging || value.published || value.invalid)
        return Fail(error, QStringLiteral("Solver native geometry staging is not active or has rejected data."));
    value.invalid = true;
    if (!value.native)
        return Fail(error, QStringLiteral("Solver native geometry is not active or was not requested."));
    if (!value.native->setRemainingBudget(value.remaining(), error) ||
        !value.native->appendGeometry(geometry, error, value.control) ||
        !value.charge(value.native->bytesWritten(), value.nativeCharged, error)) return false;
    value.invalid = false;
    return true;
}

bool SolverResultPackage::appendNativeField(const nsktsh_solver_native_field_v2& field, QString* error)
{
    auto& value = *state_;
    if (!value.staging || value.published || value.invalid)
        return Fail(error, QStringLiteral("Solver native field staging is not active or has rejected data."));
    value.invalid = true;
    if (!value.native)
        return Fail(error, QStringLiteral("Solver native field output is not active or was not requested."));
    QList<NativeRasterProjection> projections;
    if (!value.native->setRemainingBudget(value.remaining(), error) ||
        !value.native->appendField(field, projections, error, value.control) ||
        !value.charge(value.native->bytesWritten(), value.nativeCharged, error)) return false;
    value.invalid = false;
    value.acceptingProjection = true;
    for (const auto& projection : projections) {
        if (projection.quantity < NSKTSH_SOLVER_QUANTITY_ETA || projection.quantity > NSKTSH_SOLVER_QUANTITY_VELOCITY_Y ||
            !(value.requiredRasterMask & NSKTSH_SOLVER_QUANTITY_BIT(projection.quantity))) continue;
        const QByteArray quantity = Quantity(projection.quantity).toUtf8();
        const QByteArray units = Units(projection.quantity).toUtf8();
        nsktsh_solver_frame_v1 frame{};
        frame.struct_size = static_cast<uint32_t>(sizeof(frame));
        frame.quantity = {quantity.constData(), static_cast<uint64_t>(quantity.size())};
        frame.units = {units.constData(), static_cast<uint64_t>(units.size())};
        frame.timestep = projection.step; frame.time_seconds = projection.timeSeconds;
        frame.rows = projection.rows; frame.columns = projection.columns;
        frame.values = projection.values.data(); frame.value_count = static_cast<uint64_t>(projection.values.size());
        if (!appendFrame(frame, error)) { value.acceptingProjection = false; return false; }
    }
    value.acceptingProjection = false;
    if (value.control.isCancelled()) { value.invalid = true; return Fail(error, QStringLiteral("Solver run cancelled.")); }
    return true;
}

bool SolverResultPackage::appendBuildingLoad(const nsktsh_solver_object_load_sample_v3& sample, QString* error)
{
    auto& value = *state_;
    if (!value.staging || value.published || value.invalid) return Fail(error, QStringLiteral("Building load result staging is inactive or has failed."));
    value.invalid = true;
    if (!value.buildingLoads || !value.buildingLoads->enabled()) return Fail(error, QStringLiteral("Building load callback was not requested."));
    value.buildingLoads->setByteLimit(value.buildingLoads->bytesWritten() + value.remaining());
    if (!value.buildingLoads->append(sample, error, value.control) ||
        !value.charge(value.buildingLoads->bytesWritten(), value.buildingCharged, error)) return false;
    value.invalid = false; return true;
}

bool SolverResultPackage::finish(const QJsonObject& settings, QString* error)
{
    auto& value = *state_;
    if (!value.staging || value.published || value.invalid)
        return Fail(error, QStringLiteral("Solver completed without any admissible result frames."));
    value.invalid = true;
    if (value.frames == 0)
        return Fail(error, QStringLiteral("Solver completed without any admissible result frames."));
    for (auto it = value.nextSamples.cbegin(); it != value.nextSamples.cend(); ++it)
        if (!value.completedQuantities.contains(it.key()))
            return Fail(error, QStringLiteral("Solver completed without every requested raster sample and final quantity."));
    if (!value.v2) {
        bool completePrimary = false;
        for (const auto& quantity : value.primaryQuantities)
            completePrimary = completePrimary || value.completedQuantities.contains(quantity);
        if (!completePrimary) return Fail(error, QStringLiteral("Solver completed without a complete primary raster series."));
    }
    QJsonObject effective = settings;
    if (effective.contains(QStringLiteral("solver_output")) && !effective.value(QStringLiteral("solver_output")).isObject())
        return Fail(error, QStringLiteral("Solver effective output request is not an object."));
    QJsonObject output = effective.value(QStringLiteral("solver_output")).toObject();
    if (!value.v3 && output.contains(QStringLiteral("building_load_request")))
        return Fail(error, QStringLiteral("Building load requests require solver ABI v3."));
    if (output.contains(QStringLiteral("save_bathymetry")) && !output.value(QStringLiteral("save_bathymetry")).isBool())
        return Fail(error, QStringLiteral("Solver bathymetry output policy is not a boolean."));
    if (output.contains(QStringLiteral("save_velocities")) && !output.value(QStringLiteral("save_velocities")).isBool())
        return Fail(error, QStringLiteral("Solver velocity output policy is not a boolean."));
    const bool existingBathymetry = !value.v2 && value.legacyUnits.contains(QStringLiteral("bathymetry_depth"));
    if (existingBathymetry && output.value(QStringLiteral("save_bathymetry")).toBool(false) &&
        value.legacyUnits.value(QStringLiteral("bathymetry_depth")) != QStringLiteral("m"))
        return Fail(error, QStringLiteral("Requested bathymetry output requires metre units."));
    if (existingBathymetry && output.value(QStringLiteral("save_bathymetry")).toBool(false) && !value.providerBathymetryMatchesRoot)
        return Fail(error, QStringLiteral("Requested host bathymetry differs from solver-returned bathymetry values."));
    if (output.value(QStringLiteral("save_bathymetry")).toBool(false) && !existingBathymetry) {
        // Static numerical input is owned by the application. It is not an
        // additional solver stream and does not alter requested time cadence.
        nsktsh_solver_frame_v1 bathymetry{};
        bathymetry.struct_size = static_cast<uint32_t>(sizeof(bathymetry));
        bathymetry.quantity = {"bathymetry_depth", 16}; bathymetry.units = {"m", 1};
        bathymetry.timestep = value.steps; bathymetry.time_seconds = value.stepSeconds * static_cast<double>(value.steps);
        bathymetry.rows = value.rootRows; bathymetry.columns = value.rootColumns;
        bathymetry.values = value.root.depth; bathymetry.value_count = value.root.value_count;
        value.invalid = false; value.writingBathymetry = true;
        const bool appended = appendFrame(bathymetry, error);
        value.writingBathymetry = false; value.invalid = true;
        if (!appended) return false;
        if (!value.v2) {
            value.legacyUnits.insert(QStringLiteral("bathymetry_depth"), QStringLiteral("m"));
            value.legacyFirstSteps.insert(QStringLiteral("bathymetry_depth"), value.steps);
            value.legacySampling.insert(QStringLiteral("bathymetry_depth"), QStringLiteral("static_once"));
        }
    }
    QJsonObject observations;
    if (value.gauges) {
        QJsonArray gaugeArtifacts;
        QStringList gaugeLines;
        value.gauges->setByteLimit(value.gauges->bytesWritten() + value.remaining());
        if (!value.gauges->finish(gaugeArtifacts, gaugeLines, value.frames, observations, error, value.control) ||
            !value.charge(value.gauges->bytesWritten(), value.gaugeCharged, error)) return false;
        for (const auto& artifact : gaugeArtifacts) value.artifacts.append(artifact);
        value.datasetLines += gaugeLines;
        for (auto it = observations.constBegin(); it != observations.constEnd(); ++it) output.insert(it.key(), it.value());
    }
    QJsonObject nativeMetadata;
    if (value.native) {
        QJsonArray nativeArtifacts;
        if (!value.native->setRemainingBudget(value.remaining(), error) ||
            !value.native->finish(nativeArtifacts, nativeMetadata, error, value.control) ||
            !value.charge(value.native->bytesWritten(), value.nativeCharged, error)) return false;
        for (const auto& artifact : nativeArtifacts) value.artifacts.append(artifact);
        output.insert(QStringLiteral("native_output"), nativeMetadata);
    }
    if (value.buildingLoads) {
        QJsonObject metadata;
        value.buildingLoads->setByteLimit(value.buildingLoads->bytesWritten() + value.remaining());
        const int datasetIndex = value.frames + (value.gauges && value.gauges->enabled() ? 1 : 0);
        if (!value.buildingLoads->finish(value.artifacts, value.datasetLines, datasetIndex, metadata, error, value.control) ||
            !value.charge(value.buildingLoads->bytesWritten(), value.buildingCharged, error)) return false;
        for (auto it = metadata.constBegin(); it != metadata.constEnd(); ++it) output.insert(it.key(), it.value());
    }
    SolverGridProvenance provenance;
    if (!SolverGridProvenance::write(value.staging->path(), value.root, value.crs, value.datum,
        value.artifacts, provenance, error, value.control, value.remaining())) return false;
    value.written += provenance.bytesWritten();
    if (value.v2 || !output.isEmpty()) {
        if (!value.v2) {
            const auto gauge = output.value(QStringLiteral("gauge_request")).toObject();
            const auto native = output.value(QStringLiteral("native_request")).toObject();
            if (!gauge.value(QStringLiteral("points")).toArray().isEmpty() ||
                (!native.value(QStringLiteral("quantity_mask")).toString().isEmpty() && native.value(QStringLiteral("quantity_mask")).toString() != QStringLiteral("0")) ||
                (!output.value(QStringLiteral("raster_quantity_mask")).toString().isEmpty() && output.value(QStringLiteral("raster_quantity_mask")).toString() != QStringLiteral("1") &&
                    output.value(QStringLiteral("raster_quantity_mask")).toString() != QStringLiteral("0")) ||
                output.value(QStringLiteral("save_velocities")).toBool(false))
                return Fail(error, QStringLiteral("ABI v1 cannot publish requested observation, native or additional typed raster streams."));
            output.insert(QStringLiteral("gauge_request"), QJsonObject{{"quantity", "water_surface_elevation"}, {"units", "m"},
                {"points", QJsonArray{}}, {"sample_interval_steps", "0"}, {"steps", QString::number(value.steps)},
                {"step_seconds_f64le", Bits(value.stepSeconds)}, {"evaluation_method", 0}});
            QJsonArray series;
            for (auto it = value.legacyUnits.cbegin(); it != value.legacyUnits.cend(); ++it)
                series.append(QJsonObject{{"quantity", it.key()}, {"units", it.value()},
                    {"sampling", value.legacySampling.value(it.key())}, {"first_step", QString::number(value.legacyFirstSteps.value(it.key()))}});
            output.insert(QStringLiteral("legacy_raster_series"), series);
        }
        output.insert(QStringLiteral("format"), QStringLiteral("nsktsh-solver-output-request"));
        if (!output.contains(QStringLiteral("source"))) output.insert(QStringLiteral("source"), QStringLiteral("application_request"));
        output.insert(QStringLiteral("schema_version"), 1);
        output.insert(QStringLiteral("abi_version"), value.v3 ? 3 : value.v2 ? 2 : 1);
        output.insert(QStringLiteral("raster_quantity_mask"), QString::number(value.v2 ? value.requiredRasterMask : 0));
        output.insert(QStringLiteral("save_bathymetry"), output.value(QStringLiteral("save_bathymetry")).toBool(false));
        if (!output.contains(QStringLiteral("save_velocities")))
            output.insert(QStringLiteral("save_velocities"), value.v2 && (value.requiredRasterMask & (RasterMask & ~EtaMask)) == (RasterMask & ~EtaMask));
        output.insert(QStringLiteral("snapshot_interval_steps"), QString::number(value.interval));
        output.insert(QStringLiteral("steps"), QString::number(value.steps));
        output.insert(QStringLiteral("step_seconds_f64le"), Bits(value.stepSeconds));
        output.insert(QStringLiteral("required_capabilities"), QString::number(value.v2 ? value.inputV2.required_capabilities : value.baseRequiredCapabilities));
        output.insert(QStringLiteral("native_request"), QJsonObject{
            {"quantity_mask", QString::number(value.inputV2.native_output.quantity_mask)},
            {"basis_mask", QString::number(value.inputV2.native_output.basis_mask)},
            {"allow_dynamic_mesh", value.inputV2.native_output.allow_dynamic_mesh == 1},
            {"require_dynamic_mesh", (value.inputV2.required_capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) != 0}});
        output.insert(QStringLiteral("grid_identity"), provenance.gridIdentity());
        output.insert(QStringLiteral("raster_projection"), value.native ? QStringLiteral("root_cell_center_lagrange_v1") : QStringLiteral("provider_root_raster_v1"));
        effective.insert(QStringLiteral("solver_output"), output);
    }
    if (!value.hostRunBinding.isEmpty()) {
        const QByteArray binding = QJsonDocument(value.hostRunBinding).toJson(QJsonDocument::Compact);
        if (!value.document(QStringLiteral("host_run_binding.json"), binding, error)) return false;
        auto artifact = Artifact(QStringLiteral("host_run_binding"), QStringLiteral("host_run_binding.json"),
            Sha(binding), binding.size(), {1}, QStringLiteral("json"));
        artifact.insert(QStringLiteral("media_type"), QStringLiteral("application/json"));
        value.artifacts.append(artifact);
    }
    const int datasetCount = value.frames + (value.gauges && value.gauges->enabled() ? 1 : 0) +
        (value.buildingLoads && value.buildingLoads->enabled() ? 1 : 0);
    QStringList lines{QStringLiteral("NSKTSH-RESULT-INDEX-V1"), QStringLiteral("schema_version=1"),
        QStringLiteral("run_id=") + value.runId,
        QStringLiteral("dataset_count=%1").arg(datasetCount)};
    lines += value.datasetLines;
    const QByteArray index = (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    if (index.size() > TerminalResultIndex::MaximumDocumentBytes)
        return Fail(error, QStringLiteral("Solver result index exceeds the metadata limit."));
    if (!value.document(QStringLiteral("results/index.v1"), index, error)) return false;
    value.artifacts.append(Artifact(QStringLiteral("result_index"), QStringLiteral("results/index.v1"), Sha(index),
        index.size(), {datasetCount}, QStringLiteral("result-index-v1")));
    const QJsonObject root{{"schema_version", 1}, {"run_id", value.runId},
        {"started_at_utc", value.started.toString(Qt::ISODateWithMs)},
        {"finished_at_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"build", QJsonObject{{"interface", value.v3 ? QStringLiteral("nsktsh-solver-c-abi-v3") : value.v2 ? QStringLiteral("nsktsh-solver-c-abi-v2") : QStringLiteral("nsktsh-solver-c-abi-v1")}, {"solver_id", value.solverId}, {"solver_version", value.solverVersion}}},
        {"runtime", QJsonObject{{"host", "tsunami-ui"}, {"storage_owner", "application"}}},
        {"effective_config", effective}, {"artifacts", value.artifacts},
        {"terminal_outcome", QJsonObject{{"status", "completed"}, {"code", "completed"},
            {"message", "Solver DLL completed and host validated all returned frames."}, {"exit_code", 0}, {"details", QJsonArray{}}}}};
    const QByteArray manifestBytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (manifestBytes.size() > TerminalRunManifest::MaximumDocumentBytes)
        return Fail(error, QStringLiteral("Solver result manifest exceeds the metadata limit."));
    if (!value.document(QStringLiteral("run_manifest.json"), manifestBytes, error)) return false;
    const auto manifest = TerminalRunManifest::load(value.staging->path(), value.runId, ManifestVerification::VerifyArtifacts, value.control);
    if (!manifest.isValid() || !manifest.succeeded()) return Fail(error, manifest.error());
    const auto indexCheck = TerminalResultIndex::load(manifest, value.control);
    if (!indexCheck.isValid()) return Fail(error, indexCheck.error());
    ResultDataset admitted;
    admitted.setCacheCapacity(1);
    admitted.setCacheByteBudget(qMin(value.maximumFrameBytes, 8ULL * 1024 * 1024));
    admitted.setMaximumFrameBytes(value.maximumFrameBytes);
    if (!admitted.loadRunPackage(value.staging->path(), value.runId, error, value.control)) return false;
    if (value.control.isCancelled()) return Fail(error, QStringLiteral("Solver run cancelled."));
    if (!SafePath(value.destination) || QFileInfo::exists(value.destination) ||
        !QDir().rename(value.staging->path(), value.destination))
        return Fail(error, QStringLiteral("Cannot atomically publish the new solver result package; destination was preserved."));
    value.staging->setAutoRemove(false); value.published = true;
    return true;
}

bool SolverResultPackage::setHostRunBinding(const QJsonObject& binding, QString* error)
{
    auto& value = *state_;
    if (!value.staging || value.published || value.invalid || !value.hostRunBinding.isEmpty() ||
        binding.isEmpty() || binding.value(QStringLiteral("run_id")).toString() != value.runId ||
        binding.value(QStringLiteral("solver_id")).toString() != value.solverId ||
        binding.value(QStringLiteral("solver_version")).toString() != value.solverVersion ||
        QJsonDocument(binding).toJson(QJsonDocument::Compact).size() > 64 * 1024)
        return Fail(error, QStringLiteral("Solver result journal binding is missing, invalid or already fixed."));
    value.hostRunBinding = binding;
    return true;
}
