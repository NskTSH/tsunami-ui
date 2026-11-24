#include "model/ResultDataset.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdio>
#include <memory>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace {

constexpr int FrameCount = 32;
constexpr int Rows = 1024;
constexpr int Columns = 1024;
constexpr quint64 MiB = 1024ULL * 1024ULL;
constexpr quint64 FrameBytes = static_cast<quint64>(Rows) * Columns * sizeof(double);
constexpr quint64 CacheBudget = 32ULL * MiB;
constexpr quint64 MaximumFrameBytes = 16ULL * MiB;
constexpr quint64 ExtraMemoryThreshold = 256ULL * MiB;

struct MemorySample {
    quint64 workingSet = 0;
    quint64 peakWorkingSet = 0;
    quint64 privateBytes = 0;
};

bool ReadMemory(MemorySample& sample, QString& error)
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = static_cast<DWORD>(sizeof(counters));
    if (!GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), static_cast<DWORD>(sizeof(counters)))) {
        error = QStringLiteral("GetProcessMemoryInfo failed: %1").arg(GetLastError());
        return false;
    }
    sample.workingSet = static_cast<quint64>(counters.WorkingSetSize);
    sample.peakWorkingSet = static_cast<quint64>(counters.PeakWorkingSetSize);
    sample.privateBytes = static_cast<quint64>(counters.PrivateUsage);
    return true;
#else
    Q_UNUSED(sample);
    error = QStringLiteral("This probe requires Windows GetProcessMemoryInfo.");
    return false;
#endif
}

QJsonObject MemoryJson(const MemorySample& sample)
{
    return {{QStringLiteral("working_set_bytes"), static_cast<qint64>(sample.workingSet)},
            {QStringLiteral("process_peak_working_set_bytes"), static_cast<qint64>(sample.peakWorkingSet)},
            {QStringLiteral("private_usage_bytes"), static_cast<qint64>(sample.privateBytes)}};
}

bool WriteBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QJsonObject Artifact(const QString& id, const QString& path, const qint64 size,
                     const QString& sha256, const QJsonArray& shape,
                     const QString& dtype)
{
    return {{QStringLiteral("id"), id},
            {QStringLiteral("path"), path},
            {QStringLiteral("media_type"), QStringLiteral("text/plain; charset=utf-8")},
            {QStringLiteral("required"), true},
            {QStringLiteral("sha256"), sha256},
            {QStringLiteral("shape"), shape},
            {QStringLiteral("dtype"), dtype},
            {QStringLiteral("size_bytes"), size}};
}

QString DatasetId(const int frame)
{
    return frame == 0 ? QStringLiteral("state_eta")
                      : QStringLiteral("eta_%1").arg(frame, 6, 10, QLatin1Char('0'));
}

bool WriteFixture(const QString& package, qint64& artifactTextBytes, QString& error)
{
    if (!QDir().mkpath(QDir(package).filePath(QStringLiteral("results")))) {
        error = QStringLiteral("Cannot create temporary result directory.");
        return false;
    }
    QJsonArray artifacts;
    QStringList indexLines{QStringLiteral("NSKTSH-RESULT-INDEX-V1"),
                           QStringLiteral("schema_version=1"),
                           QStringLiteral("run_id=q1-large-memory"),
                           QStringLiteral("dataset_count=%1").arg(FrameCount)};
    artifactTextBytes = 0;
    for (int frame = 0; frame < FrameCount; ++frame) {
        const QString id = DatasetId(frame);
        const QString relative = QStringLiteral("results/%1.txt").arg(id);
        QFile file(QDir(package).filePath(relative));
        if (!file.open(QIODevice::WriteOnly)) {
            error = file.errorString();
            return false;
        }
        // Hold one 2 KiB row, never all fixture matrices, while writing.
        const char digit = static_cast<char>('0' + frame % 10);
        QByteArray pair;
        pair.append(digit);
        pair.append(' ');
        QByteArray row = pair.repeated(Columns);
        row[row.size() - 1] = '\n';
        QCryptographicHash hash(QCryptographicHash::Sha256);
        for (int position = 0; position < Rows; ++position) {
            if (file.write(row) != row.size()) {
                error = file.errorString();
                return false;
            }
            hash.addData(row);
        }
        if (!file.flush()) {
            error = file.errorString();
            return false;
        }
        const qint64 size = file.size();
        artifactTextBytes += size;
        file.close();
        const QString sha256 = QString::fromLatin1(hash.result().toHex());
        artifacts.append(Artifact(id, relative, size, sha256, {Rows, Columns},
                                  QStringLiteral("float64-text-matrix")));
        const QString prefix = QStringLiteral("dataset.%1.").arg(frame);
        indexLines.append({prefix + QStringLiteral("id=") + id,
                           prefix + QStringLiteral("artifact_id=") + id,
                           prefix + QStringLiteral("dataset_type=water_surface_elevation"),
                           prefix + QStringLiteral("timestep=%1").arg(frame * 10),
                           prefix + QStringLiteral("time_seconds=%1").arg(frame * 0.25, 0, 'g', 17),
                           prefix + QStringLiteral("rows=%1").arg(Rows),
                           prefix + QStringLiteral("columns=%1").arg(Columns),
                           prefix + QStringLiteral("orientation=x_rows_y_columns"),
                           prefix + QStringLiteral("dtype=float64"),
                           prefix + QStringLiteral("units=m"),
                           prefix + QStringLiteral("horizontal_crs=local_cartesian_unspecified"),
                           prefix + QStringLiteral("vertical_datum=simulation_input_unspecified"),
                           prefix + QStringLiteral("sha256=") + sha256});
    }
    const QByteArray index = (indexLines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    const QString indexPath = QStringLiteral("results/index.v1");
    if (!WriteBytes(QDir(package).filePath(indexPath), index)) {
        error = QStringLiteral("Cannot write fixture result index.");
        return false;
    }
    artifacts.append(Artifact(QStringLiteral("result_index"), indexPath, index.size(),
        QString::fromLatin1(QCryptographicHash::hash(index, QCryptographicHash::Sha256).toHex()),
        {FrameCount}, QStringLiteral("result-index-v1")));
    const QJsonObject manifest{
        {QStringLiteral("artifacts"), artifacts},
        {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("effective_config"), QJsonObject{}},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-09-22T00:00:01Z")},
        {QStringLiteral("run_id"), QStringLiteral("q1-large-memory")},
        {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-09-22T00:00:00Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{
            {QStringLiteral("code"), QStringLiteral("completed")},
            {QStringLiteral("details"), QJsonArray{}},
            {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("deterministic memory fixture")},
            {QStringLiteral("status"), QStringLiteral("completed")}}}};
    if (!WriteBytes(QDir(package).filePath(QStringLiteral("run_manifest.json")),
                    QJsonDocument(manifest).toJson(QJsonDocument::Compact))) {
        error = QStringLiteral("Cannot write fixture terminal manifest.");
        return false;
    }
    return true;
}

bool WriteReport(const QString& output, const QJsonObject& report)
{
    const QByteArray bytes = QJsonDocument(report).toJson(QJsonDocument::Indented);
    const bool printed = std::fwrite(bytes.constData(), 1, static_cast<std::size_t>(bytes.size()), stdout)
        == static_cast<std::size_t>(bytes.size());
    if (output.isEmpty()) return printed;
    const QString absolute = QFileInfo(output).absoluteFilePath();
    QString normalized = absolute;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (normalized.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive) ||
        normalized.startsWith(QStringLiteral("//?/W:/"), Qt::CaseInsensitive)) return false;
    if (!QDir().mkpath(QFileInfo(absolute).absolutePath())) return false;
    return WriteBytes(absolute, bytes);
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiLargeResultMemoryProbe"));
    const QStringList arguments = application.arguments();
    if (arguments.size() > 2) {
        std::fputs("Usage: TsunamiUiLargeResultMemoryProbe [report.json]\n", stderr);
        return 2;
    }
    const QString output = arguments.size() == 2 ? arguments.at(1) : QString();
    QJsonObject report{
        {QStringLiteral("probe"), QStringLiteral("q1-large-result-memory-v1")},
        {QStringLiteral("passed"), false},
        {QStringLiteral("scope"), QStringLiteral("Windows console model probe; synthetic rasters; no UI or solver acceptance")},
        {QStringLiteral("fixture"), QJsonObject{
            {QStringLiteral("frame_count"), FrameCount},
            {QStringLiteral("rows"), Rows},
            {QStringLiteral("columns"), Columns},
            {QStringLiteral("decoded_frame_bytes"), static_cast<qint64>(FrameBytes)},
            {QStringLiteral("decoded_all_frames_bytes"), static_cast<qint64>(FrameCount * FrameBytes)}}},
        {QStringLiteral("limits"), QJsonObject{
            {QStringLiteral("cache_byte_budget"), static_cast<qint64>(CacheBudget)},
            {QStringLiteral("maximum_frame_bytes"), static_cast<qint64>(MaximumFrameBytes)},
            {QStringLiteral("maximum_extra_process_peak_bytes"), static_cast<qint64>(ExtraMemoryThreshold)},
            {QStringLiteral("maximum_extra_sampled_private_bytes"), static_cast<qint64>(ExtraMemoryThreshold)}}}};
    const auto fail = [&](const QString& error) {
        report.insert(QStringLiteral("error"), error);
        WriteReport(output, report);
        return 1;
    };
    QTemporaryDir temporary;
    if (!temporary.isValid()) return fail(QStringLiteral("Cannot create temporary fixture directory."));
    QString error;
    qint64 fixtureBytes = 0;
    if (!WriteFixture(temporary.path(), fixtureBytes, error)) return fail(error);
    report.insert(QStringLiteral("raster_text_bytes"), fixtureBytes);

    ResultDataset results;
    results.setCacheCapacity(50);
    results.setCacheByteBudget(CacheBudget);
    results.setMaximumFrameBytes(MaximumFrameBytes);
    MemorySample baseline;
    if (!ReadMemory(baseline, error)) return fail(error);
    report.insert(QStringLiteral("baseline_after_fixture_and_limits"), MemoryJson(baseline));
    MemorySample latest = baseline;
    quint64 sampledPeakPrivate = baseline.privateBytes;
    quint64 sampledPeakWorkingSet = baseline.workingSet;
    quint64 sampleCount = 1;
    bool samplingOk = true;
    const auto sample = [&] {
        MemorySample value;
        if (!ReadMemory(value, error)) {
            samplingOk = false;
            return;
        }
        latest = value;
        sampledPeakPrivate = std::max(sampledPeakPrivate, value.privateBytes);
        sampledPeakWorkingSet = std::max(sampledPeakWorkingSet, value.workingSet);
        ++sampleCount;
    };
    const LoadControl control{[&] { return !samplingOk; }, [&](const LoadProgress&) { sample(); }};
    QElapsedTimer elapsed;
    elapsed.start();
    if (!results.loadRunPackage(temporary.path(), QStringLiteral("q1-large-memory"), &error, control))
        return fail(error);
    const qint64 admissionMilliseconds = elapsed.elapsed();
    sample();
    report.insert(QStringLiteral("after_admission"), MemoryJson(latest));
    const ResultLoadStatistics statistics = results.loadStatistics();
    report.insert(QStringLiteral("admission"), QJsonObject{
        {QStringLiteral("elapsed_milliseconds"), admissionMilliseconds},
        {QStringLiteral("bytes_read"), static_cast<qint64>(statistics.bytesRead)},
        {QStringLiteral("decoded_datasets"), static_cast<qint64>(statistics.decodedDatasets)},
        {QStringLiteral("peak_frame_bytes"), static_cast<qint64>(statistics.peakFrameBytes)},
        {QStringLiteral("peak_decoded_bytes"), static_cast<qint64>(statistics.peakDecodedBytes)},
        {QStringLiteral("retained_cache_bytes"), static_cast<qint64>(statistics.retainedCacheBytes)}});
    if (results.datasetCount() != FrameCount || statistics.decodedDatasets != static_cast<quint64>(FrameCount) ||
        statistics.peakFrameBytes != FrameBytes || statistics.peakDecodedBytes > CacheBudget ||
        statistics.retainedCacheBytes > CacheBudget || results.cachedBytes() > CacheBudget)
        return fail(QStringLiteral("Admission count or decoded/cache byte bound failed."));

    int cacheMisses = 0;
    int verifiedFrames = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int position = 0; position < FrameCount; ++position) {
            // 13 is coprime to 32: the second pass is a deterministic permutation.
            const int frameIndex = pass == 0 ? position : (position * 13 + 7) % FrameCount;
            const QString id = DatasetId(frameIndex);
            std::shared_ptr<FrameData> frame = results.cachedFrame(id);
            if (!frame) {
                ++cacheMisses;
                const auto request = results.frameReadRequest(id);
                if (!request) return fail(QStringLiteral("A reread request disappeared."));
                frame = ResultDataset::readFrame(*request, control);
                if (!frame || !results.publishFrame(*request, frame, &error))
                    return fail(error.isEmpty() ? QStringLiteral("Reread failed.") : error);
            }
            sample();
            const double expected = static_cast<double>(frameIndex % 10);
            if (!samplingOk || frame->rows != Rows || frame->cols != Columns ||
                frame->values.size() != static_cast<std::size_t>(Rows) * Columns ||
                frame->minVal != expected || frame->maxVal != expected ||
                frame->values.front() != expected || frame->values.back() != expected ||
                results.cachedBytes() > CacheBudget)
                return fail(error.isEmpty() ? QStringLiteral("Reread values or cache bound failed.") : error);
            ++verifiedFrames;
        }
    }
    sample();
    if (!samplingOk) return fail(error);
    const quint64 extraPeak = latest.peakWorkingSet > baseline.workingSet
        ? latest.peakWorkingSet - baseline.workingSet : 0;
    const quint64 extraPrivate = sampledPeakPrivate > baseline.privateBytes
        ? sampledPeakPrivate - baseline.privateBytes : 0;
    report.insert(QStringLiteral("after_sequential_and_permuted_rereads"), MemoryJson(latest));
    report.insert(QStringLiteral("rereads"), QJsonObject{
        {QStringLiteral("verified_frames"), verifiedFrames},
        {QStringLiteral("cache_misses_decoded"), cacheMisses},
        {QStringLiteral("cache_bytes_at_finish"), static_cast<qint64>(results.cachedBytes())},
        {QStringLiteral("decoded_payload_bound_cache_plus_one_frame"), static_cast<qint64>(CacheBudget + FrameBytes)},
        {QStringLiteral("strategy"), QStringLiteral("cachedFrame or immutable frameReadRequest/readFrame/publishFrame")}});
    report.insert(QStringLiteral("measurement"), QJsonObject{
        {QStringLiteral("elapsed_milliseconds_total"), elapsed.elapsed()},
        {QStringLiteral("sample_count"), static_cast<qint64>(sampleCount)},
        {QStringLiteral("sampled_peak_working_set_bytes"), static_cast<qint64>(sampledPeakWorkingSet)},
        {QStringLiteral("sampled_peak_private_usage_bytes"), static_cast<qint64>(sampledPeakPrivate)},
        {QStringLiteral("extra_process_peak_working_set_bytes"), static_cast<qint64>(extraPeak)},
        {QStringLiteral("extra_sampled_private_usage_bytes"), static_cast<qint64>(extraPrivate)},
        {QStringLiteral("process_peak_definition"), QStringLiteral("OS PeakWorkingSetSize after work minus baseline WorkingSetSize")},
        {QStringLiteral("private_peak_definition"), QStringLiteral("maximum sampled PrivateUsage minus baseline PrivateUsage; sampled each read/decode chunk")}});
    const bool passed = extraPeak <= ExtraMemoryThreshold && extraPrivate <= ExtraMemoryThreshold &&
        verifiedFrames == FrameCount * 2 && cacheMisses > FrameCount;
    report.insert(QStringLiteral("passed"), passed);
    if (!passed) report.insert(QStringLiteral("error"), QStringLiteral("Measured memory threshold or reread coverage failed."));
    if (!WriteReport(output, report)) return 2;
    return passed ? 0 : 1;
}
