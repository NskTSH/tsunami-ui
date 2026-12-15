#include "SolverRunJob.h"

#include "PreparedSolverInput.h"
#include "PreparedSolverPorts.h"
#include "PreparedBuildingGeometry.h"
#include "SolverLibrary.h"
#include "SolverHostProtocol.h"
#include "SolverDispatcher.h"
#include "SolverResultPackage.h"
#include "model/SolverInputSnapshot.h"
#include "model/SolverRunStore.h"
#include "model/SolverRunQueue.h"
#include "model/NativeFilePath.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStringDecoder>

#include <cmath>
#include <algorithm>
#include <exception>
#include <functional>
#include <limits>
#include <thread>
#include <utility>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
constexpr quint64 SnapshotMetadataReserve = 9ULL * 1024 * 1024;
constexpr quint64 JournalGrowthReserve = 4ULL * 1024 * 1024;

class QueuedProviderReadLease final
{
public:
    QueuedProviderReadLease() = default;
    QueuedProviderReadLease(const QueuedProviderReadLease&) = delete;
    QueuedProviderReadLease& operator=(const QueuedProviderReadLease&) = delete;
    ~QueuedProviderReadLease()
    {
#ifdef Q_OS_WIN
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
#endif
    }
    bool acquire(const QString& path, QString* error)
    {
#ifdef Q_OS_WIN
        const QString native = NativeFilePath(path);
        handle_ = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ != INVALID_HANDLE_VALUE) return true;
        if (error) *error = QStringLiteral("Cannot hold the queued provider immutable through library loading (Windows error %1).").arg(GetLastError());
#else
        Q_UNUSED(path);
        if (error) *error = QStringLiteral("Exact queued-provider file leases are not supported on this platform yet. Immediate DLL runs remain available.");
#endif
        return false;
    }
private:
#ifdef Q_OS_WIN
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#endif
};

bool SnapshotBudget(quint64 memoryBytes, quint64 stagingBytes, quint64 evidenceBytes,
                    quint64& budget, QString* error)
{
    if (evidenceBytes > stagingBytes || stagingBytes - evidenceBytes <= SnapshotMetadataReserve) {
        if (error) *error = QStringLiteral("Solver staging byte policy leaves insufficient space for prepared snapshot metadata.");
        return false;
    }
    budget = qMin(memoryBytes, stagingBytes - evidenceBytes - SnapshotMetadataReserve);
    return true;
}

bool JobBytes(const QString& directory, quint64 maximumBytes, quint64& bytes,
              QString* error, const LoadControl& control)
{
    bytes = 0;
    QDirIterator files(directory, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot,
                       QDirIterator::Subdirectories);
    quint64 entries = 0;
    while (files.hasNext()) {
        if (control.isCancelled()) {
            if (error) *error = QStringLiteral("Solver run cancelled.");
            return false;
        }
        files.next();
        const QFileInfo info = files.fileInfo();
        if (++entries > 100000 || info.isSymLink() || info.isJunction() ||
            (!info.isDir() && (!info.isFile() || info.size() < 0))) {
            if (error) *error = QStringLiteral("Solver staging contains unsafe or excessive evidence entries.");
            return false;
        }
        if (!info.isFile()) continue;
        const auto size = static_cast<quint64>(info.size());
        if (size > maximumBytes - qMin(bytes, maximumBytes)) {
            if (error) *error = QStringLiteral("Solver owned evidence exceeds the staging byte policy.");
            return false;
        }
        bytes += size;
    }
    return true;
}

struct Callbacks
{
    const std::thread::id owner = std::this_thread::get_id();
    std::atomic_bool wrongThread{false};
    std::function<bool()> cancelled;
    SolverResultPackage* package = nullptr;
    quint64 steps = 0;
    quint64 snapshotInterval = 1;
    bool nativeOutput = false;
    double stepSeconds = 0;
    std::function<void(quint64, quint64, double)> progress;
    std::function<void(const QString&)> log;
    std::function<bool(quint64, quint64, double, QString*)> persistProgress;
    std::function<bool(const QString&, QString*)> persistLog;
    QString failure;
    bool rejected = false;
    bool sawProgress = false;
    quint64 lastStep = 0;
    double lastTime = 0;
    quint64 logBytes = 0;
    QElapsedTimer progressClock;
    QElapsedTimer logClock;

    bool stopping() const { return rejected || wrongThread.load() || cancelled(); }
    bool ownsThread()
    {
        if (std::this_thread::get_id() == owner) return true;
        wrongThread.store(true); return false;
    }
    void reject(const QString& message) { rejected = true; if (failure.isEmpty()) failure = message; }
};

int32_t NSKTSH_SOLVER_CALL IsCancelled(void* opaque) noexcept
{
    auto& state = *static_cast<Callbacks*>(opaque);
    if (!state.ownsThread()) return 1;
    try { return state.stopping() ? 1 : 0; }
    catch (...) { state.rejected = true; return 1; }
}

int32_t NSKTSH_SOLVER_CALL Progress(void* opaque, uint64_t step, uint64_t total, double time) noexcept
{
    auto& state = *static_cast<Callbacks*>(opaque);
    if (!state.ownsThread()) return 0;
    try {
        if (state.stopping()) return 0;
        const double expected = static_cast<double>(step) * state.stepSeconds;
        const double tolerance = 1e-9 * qMax(1.0, qAbs(expected));
        if (total != state.steps || step > total || !std::isfinite(time) || time < 0 ||
            !std::isfinite(expected) || qAbs(time - expected) > tolerance ||
            (state.sawProgress && (step < state.lastStep || time < state.lastTime))) {
            state.reject(QStringLiteral("Solver returned invalid or decreasing progress."));
            return 0;
        }
        const bool first = !state.sawProgress;
        const bool finalTransition = step == total && (first || state.lastStep != total);
        const bool changed = first || state.lastStep != step || state.lastTime != time;
        state.sawProgress = true; state.lastStep = step; state.lastTime = time;
        if (changed && (first || finalTransition || state.progressClock.elapsed() >= 50)) {
            if (!state.persistProgress(step, total, time, &state.failure)) {
                state.rejected = true; return 0;
            }
            state.progress(step, total, time); state.progressClock.restart();
        }
        return state.stopping() ? 0 : 1;
    } catch (...) {
        state.rejected = true;
        return 0;
    }
}

int32_t NSKTSH_SOLVER_CALL Frame(void* opaque, const nsktsh_solver_frame_v1* frame) noexcept
{
    auto& state = *static_cast<Callbacks*>(opaque);
    if (!state.ownsThread()) return 0;
    try {
        if (state.stopping()) return 0;
        if (state.nativeOutput) {
            state.reject(QStringLiteral("A native-output solver must return native fields, not duplicate root raster callbacks."));
            return 0;
        }
        if (frame && frame->struct_size == sizeof(*frame)) {
            const double expected = static_cast<double>(frame->timestep) * state.stepSeconds;
            const double tolerance = 1e-9 * qMax(1.0, qAbs(expected));
            if (!std::isfinite(expected) || !std::isfinite(frame->time_seconds) || frame->time_seconds < 0 ||
                qAbs(frame->time_seconds - expected) > tolerance) {
                state.reject(QStringLiteral("Solver returned an invalid frame time for its completed step."));
                return 0;
            }
        }
        if (state.snapshotInterval == 0 && frame && frame->struct_size == sizeof(*frame) && frame->timestep != state.steps) {
            state.reject(QStringLiteral("Solver returned a non-final frame for the final-only snapshot policy."));
            return 0;
        }
        if (state.snapshotInterval > 0 && frame && frame->struct_size == sizeof(*frame) &&
            frame->timestep != 0 && frame->timestep != state.steps && frame->timestep % state.snapshotInterval != 0) {
            state.reject(QStringLiteral("Solver returned a frame outside the requested snapshot cadence."));
            return 0;
        }
        if (!frame || !state.package->appendFrame(*frame, &state.failure)) {
            if (frame && state.failure == QStringLiteral("Solver run cancelled.") && state.cancelled()) return 0;
            state.rejected = true;
            if (state.failure.isEmpty()) state.failure = QStringLiteral("Solver returned a missing or invalid frame.");
            return 0;
        }
        return state.stopping() ? 0 : 1;
    } catch (...) {
        state.rejected = true;
        return 0;
    }
}

template<class Payload, class Append>
int32_t AcceptTyped(Callbacks& state, const Payload* payload, const QString& missing,
                    const Append& append) noexcept
{
    if (!state.ownsThread()) return 0;
    try {
        if (state.stopping()) return 0;
        if (!payload || !append(*payload, &state.failure)) {
            // A cooperative writer can observe cancellation in a bounded
            // chunk. Preserve Cancelled without concealing a protocol error
            // that happened at the same time.
            if (payload && state.failure.contains(QStringLiteral("cancel"), Qt::CaseInsensitive) && state.cancelled()) return 0;
            state.reject(state.failure.isEmpty() ? missing : state.failure);
            return 0;
        }
        return state.stopping() ? 0 : 1;
    } catch (...) {
        state.reject(QStringLiteral("Solver typed callback failed while accepting numeric data."));
        return 0;
    }
}

int32_t NSKTSH_SOLVER_CALL Gauge(void* opaque, const nsktsh_solver_gauge_sample_v2* sample) noexcept
{
    auto& state = *static_cast<Callbacks*>(opaque);
    return AcceptTyped(state, sample, QStringLiteral("Solver returned a missing or invalid gauge sample."),
        [&](const auto& value, QString* error) { return state.package->appendGauge(value, error); });
}

int32_t NSKTSH_SOLVER_CALL Geometry(void* opaque, const nsktsh_solver_geometry_v2* geometry) noexcept
{
    auto& state = *static_cast<Callbacks*>(opaque);
    return AcceptTyped(state, geometry, QStringLiteral("Solver returned missing or invalid native geometry."),
        [&](const auto& value, QString* error) { return state.package->appendGeometry(value, error); });
}

int32_t NSKTSH_SOLVER_CALL NativeField(void* opaque, const nsktsh_solver_native_field_v2* field) noexcept
{
    auto& state = *static_cast<Callbacks*>(opaque);
    return AcceptTyped(state, field, QStringLiteral("Solver returned a missing or invalid native field."),
        [&](const auto& value, QString* error) { return state.package->appendNativeField(value, error); });
}

int32_t NSKTSH_SOLVER_CALL ObjectLoad(void* opaque, const nsktsh_solver_object_load_sample_v3* sample) noexcept
{
    auto& state = *static_cast<Callbacks*>(opaque);
    return AcceptTyped(state, sample, QStringLiteral("Solver returned a missing or invalid building load sample."),
        [&](const auto& value, QString* error) { return state.package->appendBuildingLoad(value, error); });
}

void NSKTSH_SOLVER_CALL Log(void* opaque, nsktsh_solver_string_v1 text) noexcept
{
    auto& state = *static_cast<Callbacks*>(opaque);
    if (!state.ownsThread()) return;
    try {
        if (state.stopping()) return;
        if ((!text.data && text.size) || text.size > 4096 ||
            text.size > 1024ULL * 1024 - qMin(state.logBytes, 1024ULL * 1024)) {
            state.reject(QStringLiteral("Solver log exceeded its bounded UTF-8 contract.")); return;
        }
        if (!text.size) return;
        QStringDecoder decoder(QStringDecoder::Utf8);
        const QString message = decoder.decode(QByteArrayView(text.data, static_cast<qsizetype>(text.size)));
        if (decoder.hasError() || message.contains(QChar(0))) {
            state.reject(QStringLiteral("Solver returned an invalid UTF-8 log message.")); return;
        }
        const bool first = state.logBytes == 0;
        state.logBytes += text.size;
        if (!state.persistLog(message, &state.failure)) { state.rejected = true; return; }
        if (first || state.logClock.elapsed() >= 50) {
            state.log(message); state.logClock.restart();
        }
    } catch (...) { state.rejected = true; }
}

// Even a rejected policy has a durable intent. Invalid optional metadata is
// reported after begin(), without making an invalid WorkspaceDocument the wire
// format of the journal. Normal UI options contain an already validated profile.
WorkspaceDocument Intent(const SolverRunOptions& options, QString& admissionError)
{
    WorkspaceDocument workspace;
    workspace.setName(QStringLiteral("Solver run %1").arg(options.runId));
    workspace.execution().bathymetryFile = options.bathymetryPath;
    // The editor owns the embedded parameter snapshot. A canonical JSON is a
    // RunProfile input, never the PAR import/export locator of a restored draft.
    RunProfile profile;
    if (!options.requestedProfileJson.isEmpty() &&
        !RunProfile::fromJson(options.requestedProfileJson, &profile, &admissionError))
        profile = RunProfile{};
    profile.engine = RunEngine::SolverLibrary;
    profile.solverLibraryPath = options.libraryPath;
    profile.inputMode = options.canonicalConfigPath.isEmpty() ? RunInputMode::LegacyParameters : RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = options.canonicalConfigPath;
    if (!options.requiredSolverId.isEmpty()) profile.solverId = options.requiredSolverId;
    if (!options.requiredSolverVersion.isEmpty()) profile.solverVersion = options.requiredSolverVersion;
    if (options.maximumMemoryBytes) profile.maximumMemoryBytes = options.maximumMemoryBytes;
    if (options.maximumStagingBytes) profile.maximumStagingBytes = options.maximumStagingBytes;
    if (options.hardTimeoutSeconds) profile.hardTimeoutSeconds = options.hardTimeoutSeconds;
    if (options.snapshotIntervalOverride && *options.snapshotIntervalOverride <= 9007199254740991ULL)
        profile.snapshotIntervalSteps = *options.snapshotIntervalOverride;
    QString validation;
    if (!workspace.setRunProfile(profile, &validation) && admissionError.isEmpty()) admissionError = validation;
    if (!options.parameterSnapshot.isEmpty() && !workspace.setParameterSnapshot(options.parameterSnapshot, &validation) && admissionError.isEmpty())
        admissionError = validation;
    if (!workspace.setGauges(options.gauges, &validation) && admissionError.isEmpty()) admissionError = validation;
    if (!options.rasterImport.validate(&validation) && admissionError.isEmpty()) admissionError = validation;
    bool matchingDraftSource = false;
    RasterImportOptions storedImport;
    if (options.modelDraft) {
        if (!workspace.setModelDraft(*options.modelDraft, &validation) && admissionError.isEmpty()) admissionError = validation;
        const auto& domain = options.modelDraft->domainPreparation;
        matchingDraftSource = !domain.isEmpty() && ProjectStorage::sameFilePath(
            domain.value(QStringLiteral("source_path")).toString(), options.bathymetryPath);
        if (matchingDraftSource && domain.contains(QStringLiteral("raster_import")) &&
            !RasterImportOptions::fromJson(domain.value(QStringLiteral("raster_import")).toObject(), storedImport, &validation) && admissionError.isEmpty())
            admissionError = validation;
    }
    if (options.canonicalConfigPath.isEmpty() && admissionError.isEmpty() &&
        ((matchingDraftSource && !(storedImport == options.rasterImport)) ||
            (!(options.rasterImport == RasterImportOptions{}) && !matchingDraftSource)))
        admissionError = QStringLiteral("Raster import options require the matching complete model draft so owned input history can restore their interpretation.");
    if (!options.modelId.isEmpty() || !options.modelName.isEmpty()) {
        auto model = workspace.currentModel();
        model.id = options.modelId;
        model.name = options.modelName;
        model.defaultNumber = 0;
        model.bathymetryPath = workspace.execution().bathymetryFile;
        if (!workspace.replaceModels({model}, &validation) && admissionError.isEmpty()) admissionError = validation;
    }
    return workspace;
}
QStringList RawSourceLocators(const SolverRunOptions& options)
{
    QStringList paths{options.bathymetryPath,options.canonicalConfigPath,options.libraryPath};
    if(options.modelDraft){const auto& domain=options.modelDraft->domainPreparation;paths.append(domain.value("source_path").toString());paths.append(domain.value("prepared_manifest_path").toString());}
    return paths;
}
QStringList SourceLocators(const SolverRunOptions& options)
{
    auto paths=RawSourceLocators(options);
    paths.removeAll(QString());
    for(auto& path:paths)path=QDir::cleanPath(QDir::fromNativeSeparators(path));
    std::sort(paths.begin(),paths.end());paths.removeDuplicates();return paths;
}
}

SolverRunJob::SolverRunJob(SolverRunOptions options, QObject* parent)
    : QThread(parent), options_(std::move(options))
{
    if(options_.retainedSources){
        if(options_.retainedSources->locators_!=SourceLocators(options_)){sourceAdmissionError_=QStringLiteral("Retained solver sources do not match the exact immutable locator set.");return;}
        options_.sourceLifetime.insert(options_.sourceLifetime.end(),options_.retainedSources->leases_.begin(),options_.retainedSources->leases_.end());
        return;
    }
    ProjectMountLeaseSet sources;
    QStringList paths{options_.bathymetryPath, options_.canonicalConfigPath, options_.libraryPath};
    if (options_.modelDraft) {
        const auto& domain = options_.modelDraft->domainPreparation;
        paths.append(domain.value(QStringLiteral("source_path")).toString());
        paths.append(domain.value(QStringLiteral("prepared_manifest_path")).toString());
    }
    if (ProjectMountStore::retainPaths(paths, sources, &sourceAdmissionError_)) {
        options_.sourceLifetime.insert(options_.sourceLifetime.end(), sources.begin(), sources.end());
    }
}
bool SolverRunJob::retainSourcesForDispatch(SolverRunOptions& options,QString* error)
{
    const auto locators=SourceLocators(options);
    if(options.retainedSources){
        if(options.retainedSources->locators_==locators)return true;
        if(error)*error=QStringLiteral("Retained source snapshot belongs to another locator set.");return false;
    }
    ProjectMountLeaseSet retained;
    if(!ProjectMountStore::retainPaths(RawSourceLocators(options),retained,error))return false;
    auto snapshot=std::shared_ptr<SolverRunSourceSnapshot>(new SolverRunSourceSnapshot);
    snapshot->locators_=locators;snapshot->leases_=options.sourceLifetime;
    snapshot->leases_.insert(snapshot->leases_.end(),retained.begin(),retained.end());options.retainedSources=std::move(snapshot);return true;
}

SolverRunJob::~SolverRunJob() { cancel(); wait(); }
WorkspaceDocument SolverRunJob::workspaceIntent(const SolverRunOptions& options, QString& error)
{ return Intent(options, error); }
void SolverRunJob::cancel() { cancelRequested_.store(true); }

void SolverRunJob::run()
{
    try { if (options_.isolatedProcess) runIsolated(); else runDirect(); }
    catch (const std::exception& e) { succeeded_ = false; error_ = QStringLiteral("Solver worker failed: %1").arg(QString::fromUtf8(e.what())); }
    catch (...) { succeeded_ = false; error_ = QStringLiteral("Solver worker failed before a terminal response."); }
}

void SolverRunJob::runIsolated()
{
    const QString directory = QDir(options_.applicationDataDirectory).filePath(QStringLiteral("solver-jobs/") + options_.runId);
    const QString expectedPackage = QDir(options_.applicationDataDirectory).filePath(QStringLiteral("runs/") + options_.runId);
    if (QFileInfo::exists(directory) || QFileInfo::exists(expectedPackage)) {
        error_ = QStringLiteral("Solver job identity already exists; select a new run ID."); return;
    }
    const bool destinationConflict = !options_.packageDirectory.isEmpty() && !ProjectStorage::sameFilePath(options_.packageDirectory, expectedPackage);
    options_.packageDirectory = expectedPackage;
    bool stopping = false, timedOut = false, markerWritten = false;
    std::optional<RunnerProcessIdentity> childIdentity;
    QString lineageFailure;
    const auto ownedByChild = [&](const SolverRunRecord& record) {
        return record.valid && record.owner && childIdentity &&
            record.owner->processId == childIdentity->processId &&
            record.owner->processStartToken == childIdentity->processStartToken &&
            ProjectStorage::sameFilePath(record.owner->executablePath, childIdentity->executablePath);
    };
    QElapsedTimer poll; poll.start();
    const auto persistStop = [&] {
        if (!stopping || markerWritten) return;
        const auto record = SolverRunStore::readSummary(directory);
        if (ownedByChild(record) && record.outcome.isEmpty()) {
            QString ignored;
            markerWritten = SolverRunStore::requestCancellation(directory, &ignored,
                timedOut ? QStringLiteral("timeout") : QStringLiteral("cancelled"), childIdentity);
        }
    };
    const auto cancellation = [&] {
        persistStop();
        if (cancelRequested_.load()) return true;
        if (poll.elapsed() < 50) return false;
        poll.restart();
        const auto record = SolverRunStore::readSummary(directory);
        if (ownedByChild(record) && record.status == QStringLiteral("cancelling")) { cancelRequested_.store(true); return true; }
        return false;
    };
    SolverHostProcessResult process;
    if (destinationConflict) process.error = QStringLiteral("Solver result destination must be the durable application runs/<id> directory.");
    else if (!sourceAdmissionError_.isEmpty()) process.error = sourceAdmissionError_;
    else if (cancelRequested_.load()) { process.cancelled = true; process.error = QStringLiteral("Solver run cancelled before host startup."); }
    else process = SolverHostProtocol::execute(options_, cancellation, [&](bool timeout) {
        stopping = true; timedOut = timeout; persistStop();
    }, [this](quint64 step, quint64 total, double time) { emit runProgress(step, total, time); },
       [this](const QString& text) { emit runLog(text); },
       [&](const RunnerProcessIdentity& identity) {
           childIdentity = identity;
           if (options_.onHostStarted && !options_.onHostStarted(identity, &lineageFailure)) {
               if (lineageFailure.isEmpty()) lineageFailure = QStringLiteral("Cannot bind the launched host to its queued origin.");
               cancelRequested_.store(true);
           }
       });
    timedOut = process.timedOut;
    cancelled_ = process.cancelled;
    error_ = process.error;
    auto record = SolverRunStore::readSummary(directory);
    if (record.valid && !ownedByChild(record)) {
        error_ = QStringLiteral("Solver journal owner differs from the launched application host.");
        cancelled_ = false; return;
    }
    if (record.valid && record.outcome.isEmpty() && record.needsRecovery) {
        QElapsedTimer recovery; recovery.start();
        const LoadControl boundedRecovery{[&] { return recovery.elapsed() > 5000; }, {}};
        QString recoveryError;
        const QString disposition = timedOut ? QStringLiteral("timeout") : cancelled_ ? QStringLiteral("cancelled") : QStringLiteral("interrupted");
        const QString code = timedOut ? QStringLiteral("hard_timeout") : cancelled_ ? QStringLiteral("cancelled")
            : process.protocolFailed ? QStringLiteral("host_protocol_failed") : QStringLiteral("host_crashed");
        if (!SolverRunStore::recoverAbandoned(directory, &recoveryError, boundedRecovery, disposition, code, error_, childIdentity)) {
            error_ = QStringLiteral("Solver host exited; durable recovery remains pending: %1").arg(recoveryError);
        }
        record = SolverRunStore::readSummary(directory);
        if (record.valid && !ownedByChild(record)) {
            error_ = QStringLiteral("Solver journal owner changed during recovery."); cancelled_ = false; return;
        }
    }
    if (!record.valid && !QFileInfo::exists(directory)) {
        // Failed launch and pre-start cancellation still leave a durable intent.
        // This fallback owns no native module and never claims a child journal.
        QString admissionError;
        const auto workspace = Intent(options_, admissionError);
        QString journalError;
        const auto store = SolverRunStore::begin(options_.applicationDataDirectory, options_.runId, workspace, options_.repeatedFrom, &journalError);
        if (store) {
            const QString status = timedOut ? QStringLiteral("timeout") : cancelled_ ? QStringLiteral("cancelled") : QStringLiteral("failed");
            const QString code = timedOut ? QStringLiteral("hard_timeout") : cancelled_ ? QStringLiteral("cancelled") : QStringLiteral("host_start_failed");
            (void)store->finish(status, code, error_.isEmpty() ? admissionError : error_, -1, &journalError);
            record = SolverRunStore::readSummary(directory);
        }
        if (!journalError.isEmpty()) error_ += QStringLiteral(" Journal: ") + journalError;
    }
    if (!lineageFailure.isEmpty()) { error_ = lineageFailure; cancelled_ = false; return; }
    if (record.valid && !record.outcome.isEmpty()) {
        if (record.status == QStringLiteral("completed")) {
            QElapsedTimer verification; verification.start();
            const LoadControl boundedVerification{[&] { return verification.elapsed() > 5000; }, {}};
            QString verificationError;
            if (SolverRunStore::verifyResult(directory, &verificationError, boundedVerification, childIdentity)) {
                succeeded_ = true; cancelled_ = false; error_.clear(); return;
            }
            error_ = QStringLiteral("The solver host claimed completion but its bound package was rejected: %1").arg(verificationError);
            cancelled_ = false; return;
        }
        cancelled_ = record.status == QStringLiteral("cancelled");
        error_ = record.error.isEmpty() ? error_ : record.error;
    }
    if (error_.isEmpty()) error_ = QStringLiteral("Solver host did not publish an admitted terminal outcome.");
}

void SolverRunJob::runDirect()
{
    if((!options_.queuedPreparedInputDirectory.isEmpty()||!options_.dispatcherIntentSha256.isEmpty())&&options_.dispatcherAttemptDirectory.isEmpty()){
        error_=QStringLiteral("Private queued or dispatcher identity requires an admitted common dispatcher attempt.");return;
    }
    if(!options_.dispatcherAttemptDirectory.isEmpty()&&!SolverDispatcher::validateExecutionAdmission(options_,&error_))return;
    std::unique_ptr<SolverRunStore> store;
    bool published = false;
    bool cancellationRecorded = false;
    bool timedOut = false;
    int32_t nativeStatus = NSKTSH_SOLVER_FAILED;
    QString persistenceFailure;
    QElapsedTimer cancellationClock;
    cancellationClock.start();
    QElapsedTimer hardClock; hardClock.start();
    const auto cancellation = [&]() {
        if (!store || published) return !published && cancelRequested_.load();
        if (!cancelRequested_.load() && options_.hardTimeoutSeconds > 0 &&
            static_cast<quint64>(hardClock.elapsed()) >= options_.hardTimeoutSeconds * 1000) {
            timedOut = true; cancelRequested_.store(true);
        }
        if (cancelRequested_.load() && !cancellationRecorded) {
            QString error;
            if (!SolverRunStore::requestCancellation(store->jobDirectory(), &error,
                    timedOut ? QStringLiteral("timeout") : QStringLiteral("cancelled"))) {
                if (persistenceFailure.isEmpty()) persistenceFailure = error;
                return true;
            }
            cancellationRecorded = true;
            timedOut = store->cancellationReason() == QStringLiteral("timeout");
        }
        if (!cancelRequested_.load() && cancellationClock.elapsed() >= 50) {
            cancellationClock.restart();
            if (store->cancellationRequested()) {
                timedOut = store->cancellationReason() == QStringLiteral("timeout");
                cancellationRecorded = true;
                cancelRequested_.store(true);
            }
        }
        return cancelRequested_.load() || !persistenceFailure.isEmpty();
    };
    const LoadControl control{cancellation, {}};
    try {
        QString admissionError;
        const auto workspace = Intent(options_, admissionError);
        store = SolverRunStore::begin(options_.applicationDataDirectory, options_.runId,
            workspace, options_.repeatedFrom, &error_);
        if (!store) return; // No journal can be claimed when its root is unavailable.
        const auto execute = [&]() {
        const QString destination = store->packageDirectory();
        if (!options_.packageDirectory.isEmpty() &&
            !ProjectStorage::sameFilePath(options_.packageDirectory, destination)) {
            error_ = QStringLiteral("Solver result destination must be the durable application runs/<id> directory."); return;
        }
        options_.packageDirectory = destination;
        if (!sourceAdmissionError_.isEmpty()) { error_ = sourceAdmissionError_; return; }
        if (!admissionError.isEmpty()) { error_ = admissionError; return; }
        if (control.isCancelled()) {
            cancelled_ = true; error_ = QStringLiteral("Solver run cancelled before preparation."); return;
        }
        if (options_.maximumMemoryBytes == 0 || options_.maximumStagingBytes == 0 ||
            (options_.snapshotIntervalOverride && *options_.snapshotIntervalOverride > 9007199254740991ULL)) {
            error_ = QStringLiteral("Solver run resource policy is invalid."); return;
        }
        if (!options_.canonicalConfigPath.isEmpty() && options_.snapshotIntervalOverride) {
            error_ = QStringLiteral("Canonical RunConfig owns the snapshot interval; a profile override is not permitted."); return;
        }
        const auto phase = [&](const QString& name) {
            return store->updateState(name, 0, 0, 0, &error_);
        };
        const auto log = [&](const QString& message) {
            if (!store->appendLog(message, &error_)) return false;
            emit runLog(message); return true;
        };
        if (!phase(QStringLiteral("preparing_inputs")) ||
            !log(QStringLiteral("Saving immutable solver inputs in application history…"))) return;
        ProjectStorageDocument staged;
        if (!store->stageSources(staged, &error_, control)) { cancelled_ = control.isCancelled(); return; }
        if (!phase(QStringLiteral("preparing_numeric")) ||
            !log(QStringLiteral("Preparing numerical input in the application…"))) return;
        const quint64 maximumFrameBytes = qMin(options_.maximumMemoryBytes, 512ULL * 1024 * 1024);
        std::shared_ptr<SolverInputSnapshot> queued;
        std::shared_ptr<PreparedSolverInput> prepared;
        std::shared_ptr<PreparedSolverPorts> ports;
        nsktsh_solver_input_v2 inputV2{};
        std::shared_ptr<PreparedBuildingGeometry> buildings;
        nsktsh_solver_input_v3 inputV3{};
        QJsonObject coordinates;
        QJsonObject queuedOutput;
        QJsonObject queuedProvider;
        QueuedProviderReadLease providerLease;
        if (!options_.queuedPreparedInputDirectory.isEmpty()) {
            if (!providerLease.acquire(options_.libraryPath, &error_)) return;
            const QString expected = QDir(options_.applicationDataDirectory).filePath(QStringLiteral("solver-queue/") + options_.runId + QStringLiteral("/prepared-input"));
            const auto record = SolverRunQueue::readSummary(QFileInfo(expected).absolutePath());
            ProjectFileRevision provider;
            if (!ProjectStorage::sameFilePath(expected, options_.queuedPreparedInputDirectory) ||
                !record.valid || record.state != QStringLiteral("dispatched") ||
                record.ready.value("prepared_manifest_sha256").toString() != options_.queuedPreparedManifestSha256 ||
                record.ready.value("provider_sha256").toString() != options_.queuedProviderSha256 ||
                !ProjectStorage::captureRevision(options_.libraryPath, provider, &error_, control) ||
                provider.sha256 != options_.queuedProviderSha256) {
                error_ = QStringLiteral("Queued provider or dispatch identity changed before execution."); return;
            }
            queued = SolverInputSnapshot::load(expected, &error_, control, maximumFrameBytes);
            if (!queued || queued->manifestSha256() != options_.queuedPreparedManifestSha256 ||
                queued->manifest().value("abi_version") != QJsonValue(static_cast<int>(options_.queuedAbiVersion))) {
                if (error_.isEmpty()) error_ = QStringLiteral("Queued native snapshot or ABI changed before execution."); return;
            }
            inputV2.abi_version = 2; inputV2.struct_size = sizeof(inputV2);
            inputV2.base = queued->abi();
            if (queued->abiV2()) inputV2 = *queued->abiV2();
            if (queued->abiV3()) inputV3 = *queued->abiV3();
            coordinates = queued->coordinates();
            queuedOutput = record.ready.value("effective_output").toObject();
            queuedProvider = record.ready.value("provider").toObject();
            if (!log(QStringLiteral("Using the exact owned queued numerical snapshot; authoring inputs are not re-prepared."))) return;
        } else {
        prepared = PreparedSolverInput::prepare(staged.document.parameterSnapshot(),
            staged.document.execution().bathymetryFile, staged.document.runProfile().canonicalConfigPath,
            &error_, control, maximumFrameBytes,
            options_.canonicalConfigPath.isEmpty() ? options_.rasterImport : RasterImportOptions{});
        if (!prepared) { cancelled_ = control.isCancelled(); return; }
        // Points and settings are owned by ports; grid/mesh buffers remain
        // owned by prepared. Both outlive every synchronous native callback.
        ports = PreparedSolverPorts::prepare(*prepared, staged.document.gauges(),
            staged.document.runProfile(), &error_, control, maximumFrameBytes);
        if (!ports) { cancelled_ = control.isCancelled(); return; }
        inputV2 = ports->abi();
        inputV3.abi_version = NSKTSH_SOLVER_ABI_V3;
        inputV3.struct_size = static_cast<uint32_t>(sizeof(inputV3));
        inputV3.structures.struct_size = static_cast<uint32_t>(sizeof(inputV3.structures));
        if (!staged.document.modelDraft().buildings.isEmpty()) {
            buildings = PreparedBuildingGeometry::prepare(staged.document.modelDraft(), *prepared,
                &error_, control, maximumFrameBytes);
            if (!buildings) { cancelled_ = control.isCancelled(); return; }
            inputV3.structures = buildings->abi();
            inputV3.structures.sample_interval_steps = inputV2.base.snapshot_interval_steps;
        }
        inputV3.base = inputV2;
        coordinates = {{"georeferenced", prepared->isGeoreferenced()},
            {"horizontal_crs", prepared->horizontalCrs()}, {"vertical_datum", prepared->verticalDatum()},
            {"horizontal_units", "m"}, {"vertical_units", "m"}};
        }
        const nsktsh_solver_input_v1& input = inputV2.base;
        if (!std::isfinite(input.step_seconds) || input.step_seconds <= 0 || !input.steps ||
            input.steps > static_cast<quint64>(std::numeric_limits<int>::max()) ||
            !std::isfinite(input.step_seconds * static_cast<double>(input.steps))) {
            error_ = QStringLiteral("Solver time control is outside the supported visualization range."); return;
        }
        if (control.isCancelled()) { cancelled_ = true; error_ = QStringLiteral("Solver run cancelled."); return; }
        QJsonParseError parseError;
        const QJsonDocument settingsDocument = QJsonDocument::fromJson(QByteArray(input.settings_json.data,
            static_cast<qsizetype>(input.settings_json.size)), &parseError);
        if (parseError.error != QJsonParseError::NoError || !settingsDocument.isObject()) {
            error_ = QStringLiteral("Prepared solver settings are invalid."); return;
        }
        QJsonObject settings = settingsDocument.object();
        settings.insert(QStringLiteral("solver_output"), queued ? queuedOutput : ports->effectiveOutput());
        // Preserve the fully normalized numerical request before executing any
        // native descriptor query. The later snapshot records the negotiated
        // ABI actually passed to solve, without changing these owned arrays.
        quint64 evidenceBytes = 0;
        if (!JobBytes(store->jobDirectory(), options_.maximumStagingBytes, evidenceBytes, &error_, control)) {
            cancelled_ = control.isCancelled(); return;
        }
        const QString requestedDirectory = QDir(store->jobDirectory()).filePath(QStringLiteral("prepared-request"));
        quint64 requestBudget = 0;
        if (!SnapshotBudget(maximumFrameBytes, options_.maximumStagingBytes, evidenceBytes, requestBudget, &error_)) return;
        const bool requestWritten = queued && options_.queuedAbiVersion == 1
            ? SolverInputSnapshot::write(requestedDirectory, input, coordinates, &error_, control, requestBudget)
            : (queued && options_.queuedAbiVersion == 3) || buildings
            ? SolverInputSnapshot::writeV3(requestedDirectory, inputV3, coordinates, &error_, control, requestBudget)
            : SolverInputSnapshot::writeV2(requestedDirectory, inputV2, coordinates, &error_, control, requestBudget);
        if (!requestWritten ||
            !JobBytes(store->jobDirectory(), options_.maximumStagingBytes, evidenceBytes, &error_, control)) {
            cancelled_ = control.isCancelled(); return;
        }
        if (!phase(QStringLiteral("loading_solver")) ||
            !log(QStringLiteral("Prepared numerical request saved; checking the selected solver API…"))) return;
        if (control.isCancelled()) {
            cancelled_ = true; error_ = QStringLiteral("Solver run cancelled before loading the selected library."); return;
        }
        auto library = SolverLibrary::load(options_.libraryPath, &error_, options_.requiredSolverId);
        if (!library) return;
        if (!options_.requiredSolverVersion.isEmpty() && library->version() != options_.requiredSolverVersion) {
            error_ = QStringLiteral("Solver library version differs from the selected run profile."); return;
        }
        const bool useV3 = library->supportsV3();
        const bool useV2 = library->supportsV2() || useV3;
        if (queued && library->abiVersion() != options_.queuedAbiVersion) {
            error_ = QStringLiteral("Queued solver ABI differs from the selected module."); return;
        }
        if (queued) {
            const QJsonObject actual{{"id", library->id()}, {"version", library->version()},
                {"abi_version", static_cast<int>(library->abiVersion())}, {"capabilities", QString::number(library->capabilities())},
                {"gauge_evaluation_method", static_cast<int>(library->gaugeEvaluationMethod())},
                {"native_basis_mask", QString::number(library->nativeBasisMask())},
                {"raster_quantity_mask", QString::number(library->rasterQuantityMask())}};
            if (actual != queuedProvider) { error_ = QStringLiteral("Queued provider descriptor changed before execution."); return; }
        }
        if (buildings && !useV3) {
            error_ = QStringLiteral("Buildings require solver ABI v3 with rigid-cell geometry and object-load capabilities. The selected module cannot run this model.");
            return;
        }
        if (!useV2 && ports && ports->requiresV2()) {
            error_ = QStringLiteral("The selected solver supports ABI v1 only; requested gauges, native mesh fields or additional raster quantities require ABI v2.");
            return;
        }
        if (!(useV3 ? library->validateCapabilities(inputV3, &error_)
                    : useV2 ? library->validateCapabilities(inputV2, &error_) : library->validateCapabilities(input, &error_))) return;
        if (useV2 && inputV2.native_output.quantity_mask) {
            // The request records choices the application can consume. The
            // effective input is their intersection with the actual provider,
            // so callback admission cannot accept an unadvertised basis.
            inputV2.native_output.basis_mask &= library->nativeBasisMask();
            inputV2.native_output.allow_dynamic_mesh = inputV2.native_output.allow_dynamic_mesh &&
                (library->capabilities() & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) ? 1U : 0U;
            auto output = settings.value(QStringLiteral("solver_output")).toObject();
            auto native = output.value(QStringLiteral("native_request")).toObject();
            native.insert(QStringLiteral("basis_mask"), QString::number(inputV2.native_output.basis_mask));
            native.insert(QStringLiteral("allow_dynamic_mesh"), inputV2.native_output.allow_dynamic_mesh != 0);
            output.insert(QStringLiteral("native_request"), native);
            settings.insert(QStringLiteral("solver_output"), output);
        }
        const QString preparedDirectory = QDir(store->jobDirectory()).filePath(QStringLiteral("prepared-input"));
        quint64 effectiveBudget = 0;
        if (!SnapshotBudget(maximumFrameBytes, options_.maximumStagingBytes, evidenceBytes, effectiveBudget, &error_)) return;
        inputV3.base = inputV2;
        const bool snapshotWritten = useV3
            ? SolverInputSnapshot::writeV3(preparedDirectory, inputV3, coordinates, &error_, control, effectiveBudget)
            : useV2
            ? SolverInputSnapshot::writeV2(preparedDirectory, inputV2, coordinates, &error_, control, effectiveBudget)
            : SolverInputSnapshot::write(preparedDirectory, input, coordinates, &error_, control, effectiveBudget);
        if (!snapshotWritten ||
            !store->recordPrepared(QDir(preparedDirectory).filePath(QStringLiteral("manifest.json")), &error_, control)) {
            cancelled_ = control.isCancelled(); return;
        }
        if (queued) {
            ProjectFileRevision manifest, provider;
            if (!ProjectStorage::captureRevision(QDir(preparedDirectory).filePath(QStringLiteral("manifest.json")), manifest, &error_, control) ||
                manifest.sha256 != options_.queuedPreparedManifestSha256 ||
                !ProjectStorage::captureRevision(options_.libraryPath, provider, &error_, control) || provider.sha256 != options_.queuedProviderSha256) {
                error_ = QStringLiteral("Queued numerical snapshot or provider bytes changed at dispatch admission."); return;
            }
        }
        if (!store->bindExecution(library->id(), library->version(), options_.libraryPath,
                useV3 ? NSKTSH_SOLVER_ABI_V3 : useV2 ? NSKTSH_SOLVER_ABI_V2 : NSKTSH_SOLVER_ABI_V1, &error_, control)) { cancelled_ = control.isCancelled(); return; }
        if (!JobBytes(store->jobDirectory(), options_.maximumStagingBytes, evidenceBytes, &error_, control)) {
            cancelled_ = control.isCancelled(); return;
        }
        if (options_.maximumStagingBytes - evidenceBytes <= JournalGrowthReserve) {
            error_ = QStringLiteral("Solver staging byte policy leaves no space for result artifacts and terminal journal growth."); return;
        }
        const quint64 resultBudget = options_.maximumStagingBytes - evidenceBytes - JournalGrowthReserve;
        if (!phase(QStringLiteral("preparing_results")) ||
            !log(QStringLiteral("Preparing result package for solver output…"))) return;
        std::unique_ptr<SolverResultPackage> package;
        if (useV3) package = std::make_unique<SolverResultPackage>(options_.packageDirectory, options_.runId,
            library->id(), library->version(), coordinates.value("horizontal_crs").toString(), coordinates.value("vertical_datum").toString(), inputV3,
            library->gaugeEvaluationMethod(), maximumFrameBytes, resultBudget, control);
        else if (useV2) package = std::make_unique<SolverResultPackage>(options_.packageDirectory, options_.runId,
            library->id(), library->version(), coordinates.value("horizontal_crs").toString(), coordinates.value("vertical_datum").toString(), inputV2,
            library->gaugeEvaluationMethod(), maximumFrameBytes, resultBudget, control);
        else package = std::make_unique<SolverResultPackage>(options_.packageDirectory, options_.runId,
            library->id(), library->version(), coordinates.value("horizontal_crs").toString(), coordinates.value("vertical_datum").toString(), input,
            maximumFrameBytes, resultBudget, control);
        if (!package->begin(&error_)) {
            cancelled_ = error_.contains(QStringLiteral("cancel"), Qt::CaseInsensitive) && control.isCancelled();
            return;
        }
        if (!package->setHostRunBinding(store->resultBinding(), &error_)) return;
        Callbacks callbacks;
        callbacks.cancelled = cancellation; callbacks.package = package.get();
        callbacks.steps = input.steps; callbacks.stepSeconds = input.step_seconds;
        callbacks.snapshotInterval = input.snapshot_interval_steps;
        callbacks.nativeOutput = useV2 && inputV2.native_output.quantity_mask != 0;
        callbacks.progress = [this](quint64 step, quint64 total, double time) { emit runProgress(step, total, time); };
        callbacks.log = [this](const QString& message) { emit runLog(message); };
        callbacks.persistProgress = [&](quint64 step, quint64 total, double time, QString* error) {
            return store->updateState(QStringLiteral("running"), step, total, time, error);
        };
        callbacks.persistLog = [&](const QString& message, QString* error) { return store->appendLog(message, error); };
        callbacks.progressClock.start(); callbacks.logClock.start();
        const nsktsh_solver_host_v1 host{NSKTSH_SOLVER_ABI_V1, static_cast<uint32_t>(sizeof(nsktsh_solver_host_v1)), &callbacks,
            IsCancelled, Progress, Frame, Log};
        if (!log(QStringLiteral("Running %1 %2…").arg(library->id(), library->version()))) return;
        if (useV2) {
            const nsktsh_solver_host_v2 hostV2{NSKTSH_SOLVER_ABI_V2,
                static_cast<uint32_t>(sizeof(nsktsh_solver_host_v2)), host, Gauge, Geometry, NativeField};
            if (useV3) {
                const nsktsh_solver_host_v3 hostV3{NSKTSH_SOLVER_ABI_V3,
                    static_cast<uint32_t>(sizeof(nsktsh_solver_host_v3)), hostV2, ObjectLoad};
                nativeStatus = library->solve(inputV3, hostV3, &error_);
            } else nativeStatus = library->solve(inputV2, hostV2, &error_);
        } else nativeStatus = library->solve(input, host, &error_);
        if (callbacks.wrongThread.load()) {
            error_ = QStringLiteral("Solver invoked a host callback from a thread other than the solve caller."); return;
        }
        if (callbacks.rejected) {
            error_ = callbacks.failure.isEmpty() ? QStringLiteral("Solver callback failed.") : callbacks.failure; return;
        }
        if (control.isCancelled() || nativeStatus == NSKTSH_SOLVER_CANCELLED) {
            cancelled_ = true; error_ = QStringLiteral("Solver run cancelled."); return;
        }
        if (nativeStatus != NSKTSH_SOLVER_OK) {
            if (error_.isEmpty()) error_ = QStringLiteral("Solver library reported a failed run.");
            return;
        }
        if (!callbacks.sawProgress || callbacks.lastStep != callbacks.steps) {
            error_ = QStringLiteral("Solver returned success without reporting completion of the requested steps."); return;
        }
        if (!store->updateState(QStringLiteral("publishing"), callbacks.lastStep, callbacks.steps,
                callbacks.lastTime, &error_)) return;
        if (!package->finish(settings, &error_)) {
            cancelled_ = error_.contains(QStringLiteral("cancel"), Qt::CaseInsensitive) && control.isCancelled();
            return;
        }
        published = true;
        if (!log(QStringLiteral("Solver results validated and published by the application."))) {
            persistenceFailure = error_; return;
        }
        };
        execute();
    } catch (const std::exception& exception) {
        error_ = QStringLiteral("Solver host failed: %1").arg(QString::fromUtf8(exception.what()));
        cancelled_ = cancelRequested_.load();
    } catch (...) {
        error_ = QStringLiteral("Solver host failed while preparing or accepting data.");
        cancelled_ = cancelRequested_.load();
    }
    if (!store) return;
    // Poll/persist an atomic cancellation even when a resource failure returned
    // before the numerical loader had a chance to call the control callback.
    if (!published) {
        try { (void)cancellation(); }
        catch (...) { persistenceFailure = QStringLiteral("Cancellation request could not be persisted."); }
    }
    if (!persistenceFailure.isEmpty()) {
        cancelled_ = false;
        error_ = published
            ? QStringLiteral("Solver results were published; the final journal log could not be appended: %1").arg(persistenceFailure)
            : QStringLiteral("Solver journal persistence failed: %1").arg(persistenceFailure);
    }
    const QString status = published ? QStringLiteral("completed") : timedOut ? QStringLiteral("timeout")
        : cancelled_ ? QStringLiteral("cancelled") : QStringLiteral("failed");
    const QString code = published ? QStringLiteral("completed")
        : timedOut ? QStringLiteral("hard_timeout") : cancelled_ ? QStringLiteral("cancelled") : QStringLiteral("host_failed");
    if (timedOut && !published) { cancelled_ = false; error_ = QStringLiteral("Solver host exceeded its hard timeout."); }
    QString outcomeError;
    bool outcomeWritten = false;
    try {
        outcomeWritten = store->finish(status, code, error_, nativeStatus, &outcomeError);
    } catch (const std::exception& exception) {
        outcomeError = QString::fromUtf8(exception.what());
    } catch (...) {
        outcomeError = QStringLiteral("unknown journal write exception");
    }
    if (!outcomeWritten) {
        succeeded_ = false; cancelled_ = false;
        error_ = published
            ? QStringLiteral("Solver results were published to %1, but the terminal outcome could not be persisted: %2. The package was preserved for recovery.")
                .arg(options_.packageDirectory, outcomeError)
            : QStringLiteral("Solver terminal outcome could not be persisted: %1").arg(outcomeError);
        return;
    }
    succeeded_ = published;
    if (published) {
        cancelled_ = false;
        // Publication is the commit point. A final log write can leave a
        // diagnostic in the completed outcome, but cannot turn it into failure.
        if (!persistenceFailure.isEmpty()) emit runLog(error_);
        error_.clear();
    }
}
