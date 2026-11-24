#include "model/SolverRunStore.h"
#include "model/SolverInputSnapshot.h"
#include "model/RunCatalog.h"
#include "model/RunRequest.h"
#include "model/ResultDataset.h"
#include "model/NativeFilePath.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <array>
#include <atomic>
#include <thread>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
QByteArray Bytes(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Encode(const QJsonObject& object)
{ return QJsonDocument(object).toJson(QJsonDocument::Compact); }
QString Sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QJsonObject Object(const QString& path)
{ return QJsonDocument::fromJson(Bytes(path)).object(); }
QString Path(const QString& directory, const QString& file)
{ return QDir(directory).filePath(file); }

#ifdef Q_OS_WIN
class HeldStateHandle final
{
public:
    HeldStateHandle(const QString& path, bool shareDelete)
    {
        const QString native = NativeFilePath(path);
        const DWORD sharing = FILE_SHARE_READ | FILE_SHARE_WRITE | (shareDelete ? FILE_SHARE_DELETE : 0);
        handle_ = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ, sharing,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    ~HeldStateHandle() { close(); }
    bool isOpen() const { return handle_ != INVALID_HANDLE_VALUE; }
    void close() { if (isOpen()) CloseHandle(handle_); handle_ = INVALID_HANDLE_VALUE; }
    QByteArray bytes() const
    {
        LARGE_INTEGER size{}, zero{};
        if (!isOpen() || !GetFileSizeEx(handle_, &size) || size.QuadPart < 0 || size.QuadPart > SolverRunStore::MaximumMetadataBytes ||
            !SetFilePointerEx(handle_, zero, nullptr, FILE_BEGIN)) return {};
        QByteArray bytes(static_cast<qsizetype>(size.QuadPart), Qt::Uninitialized);
        DWORD count = 0;
        if (!ReadFile(handle_, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) || count != static_cast<DWORD>(bytes.size())) return {};
        return bytes;
    }
private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};
#endif

const QByteArray Terrain("ncols 2\nnrows 2\nxllcorner 10\nyllcorner 20\ncellsize 1\nNODATA_value -9999\n-4 -3\n-2 -1\n");

WorkspaceDocument Workspace(const QString& root)
{
    WorkspaceDocument document;
    document.setName("Durable DLL input");
    document.execution().bathymetryFile = Path(root, "terrain.asc");
    RunProfile profile = document.runProfile();
    profile.engine = RunEngine::SolverLibrary;
    profile.solverLibraryPath = Path(root, "deliberately-not-native.dll");
    profile.solverId = "fixture";
    profile.solverVersion = "1.0.0";
    document.setRunProfile(profile);
    Write(document.execution().bathymetryFile, Terrain);
    Write(profile.solverLibraryPath, "Not executable code: no API may try to load this fixture.");
    return document;
}

struct NumericInput {
    std::array<double, 4> depth{4, 3, 2, 1};
    std::array<uint8_t, 4> valid{1, 1, 1, 1};
    QByteArray id = "root";
    QJsonObject coordinates{{"georeferenced", true}, {"horizontal_crs", "EPSG:32654"},
        {"vertical_datum", "MSL"}, {"horizontal_units", "m"}, {"vertical_units", "m"}};
    QByteArray settings = Encode(QJsonObject{{"preparation", "fixture"}});
    nsktsh_solver_grid_v1 grid{};
    nsktsh_solver_input_v1 input{};
    NumericInput()
    {
        grid.struct_size = static_cast<uint32_t>(sizeof(grid)); grid.parent_index = -1;
        grid.id = {id.constData(), static_cast<uint64_t>(id.size())};
        grid.rows = 2; grid.columns = 2; grid.xll_corner = 10; grid.yll_corner = 20;
        grid.spacing_x = 1; grid.spacing_y = 1;
        grid.depth = depth.data(); grid.valid = valid.data(); grid.value_count = depth.size();
        input.abi_version = NSKTSH_SOLVER_ABI_V1; input.struct_size = static_cast<uint32_t>(sizeof(input));
        input.grids = &grid; input.grid_count = 1; input.steps = 2; input.step_seconds = 0.5;
        input.snapshot_interval_steps = 1; input.settings_json = {settings.constData(), static_cast<uint64_t>(settings.size())};
    }
};

nsktsh_solver_input_v2 NumericV2(const NumericInput& numeric)
{
    nsktsh_solver_input_v2 input{};
    input.abi_version = NSKTSH_SOLVER_ABI_V2;
    input.struct_size = static_cast<uint32_t>(sizeof(input));
    input.base = numeric.input;
    input.gauges.struct_size = static_cast<uint32_t>(sizeof(input.gauges));
    input.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
    input.native_output.struct_size = static_cast<uint32_t>(sizeof(input.native_output));
    input.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
    input.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    return input;
}

bool Prepare(SolverRunStore& store, const WorkspaceDocument& workspace, QString* error)
{
    ProjectStorageDocument staged;
    if (!store.stageSources(staged, error)) return false;
    NumericInput input;
    const QString directory = Path(store.jobDirectory(), "prepared-input");
    return SolverInputSnapshot::write(directory, input.input, input.coordinates, error) &&
        store.recordPrepared(Path(directory, "manifest.json"), error) &&
        store.bindExecution("fixture", "1.0.0", workspace.runProfile().solverLibraryPath, NSKTSH_SOLVER_ABI_V1, error);
}

QJsonObject Artifact(const QString& id, const QString& path, const QByteArray& bytes,
                     const QJsonArray& shape, const QString& dtype)
{
    return {{"id", id}, {"path", path}, {"sha256", Sha(bytes)}, {"size_bytes", bytes.size()},
        {"required", true}, {"shape", shape}, {"dtype", dtype}, {"media_type", "application/octet-stream"}};
}

bool Package(const QString& directory, const QString& id, const QJsonObject& binding)
{
    if (!QDir().mkpath(Path(directory, "results"))) return false;
    const QByteArray matrix("1 2\n3 4\n");
    const QByteArray bound = Encode(binding);
    const QByteArray index = QStringLiteral("NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=1\n"
        "dataset.0.id=state_eta\ndataset.0.artifact_id=state_eta\ndataset.0.dataset_type=water_surface_elevation\n"
        "dataset.0.timestep=2\ndataset.0.time_seconds=1\ndataset.0.rows=2\ndataset.0.columns=2\n"
        "dataset.0.orientation=x_rows_y_columns\ndataset.0.dtype=float64\ndataset.0.units=m\n"
        "dataset.0.horizontal_crs=EPSG:32654\ndataset.0.vertical_datum=MSL\ndataset.0.sha256=%2\n").arg(id, Sha(matrix)).toUtf8();
    const QJsonArray artifacts{Artifact("state_eta", "results/eta.txt", matrix, QJsonArray{2, 2}, "float64-text-matrix"),
        Artifact("result_index", "results/index.v1", index, QJsonArray{1}, "result-index-v1"),
        Artifact("host_run_binding", "host_run_binding.json", bound, QJsonArray{1}, "json")};
    const QJsonObject terminal{{"schema_version", 1}, {"run_id", id}, {"started_at_utc", "2026-10-29T00:00:00Z"},
        {"finished_at_utc", "2026-10-29T00:00:01Z"}, {"build", QJsonObject{}}, {"runtime", QJsonObject{}},
        {"effective_config", QJsonObject{}}, {"artifacts", artifacts}, {"terminal_outcome", QJsonObject{
            {"status", "completed"}, {"code", "completed"}, {"message", "fixture completed"}, {"exit_code", 0}, {"details", QJsonArray{}}}}};
    return Write(Path(directory, "results/eta.txt"), matrix) && Write(Path(directory, "results/index.v1"), index) &&
        Write(Path(directory, "host_run_binding.json"), bound) && Write(Path(directory, "run_manifest.json"), Encode(terminal));
}

// Preserve all checksums while declaring a previous process creation token.
// This is a valid PID-reuse/dead-owner record, not a corrupt JSON shortcut.
bool Abandon(const QString& directory)
{
    auto request = Object(Path(directory, "request.json"));
    auto owner = request.value("owner").toObject();
    const quint64 token = owner.value("process_start_token").toString().toULongLong();
    owner.insert("process_start_token", QString::number(token + 1)); request.insert("owner", owner);
    const QByteArray requestBytes = Encode(request);
    if (!Write(Path(directory, "request.json"), requestBytes)) return false;
    auto state = Object(Path(directory, "state.json")); state.insert("request_sha256", Sha(requestBytes));
    if (!state.value("binding_sha256").toString().isEmpty()) {
        auto binding = Object(Path(directory, "execution-binding.json")); binding.insert("request_sha256", Sha(requestBytes));
        if (!Write(Path(directory, "execution-binding.json"), Encode(binding))) return false;
        state.insert("binding_sha256", Sha(Encode(binding)));
    }
    return Write(Path(directory, "state.json"), Encode(state));
}

bool CliRequest(const QString& root, const QString& id)
{
    RunRequest request;
    request.runId = id; request.requestDirectory = Path(root, "requests/" + id);
    request.packageDirectory = Path(root, "runs/" + id);
    request.legacyParametersPath = Path(root, "fixture.par"); request.bathymetryPath = Path(root, "terrain.asc");
    request.toolchain.configExecutable = QCoreApplication::applicationFilePath();
    request.toolchain.runnerExecutable = QCoreApplication::applicationFilePath();
    request.toolchain.backendExecutable = QCoreApplication::applicationFilePath();
    request.dispatcherExecutable = QCoreApplication::applicationFilePath();
    return QDir().mkpath(request.requestDirectory) && Write(request.legacyParametersPath, "fixture") && request.persist(nullptr);
}
} // namespace

class SolverRunStoreTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void beginRecordsIntentWithoutLoadingCode();
    void terminalFailuresAndCancellationSurviveOwnerDestruction();
    void ownedSourcesAndNumericSnapshotSurviveSourceRemoval();
    void sourceReplacementBetweenStagingAndMountIsRejected();
    void preparedReplacementAfterVerificationIsRejected();
    void completedRequiresTheExactValidBinding();
    void terminalOutcomeIsImmutableAndPublishedSuccessWinsLateCancel();
    void liveOwnerAndOldHeartbeatCannotBeRecovered();
    void abandonedJobsRecoverWithAndWithoutPublishedResults();
    void corruptedMetadataAndSnapshotsAreRejected();
    void catalogKeepsEnginesSeparateAndRejectsSharedIdentity();
    void boundedLogsHaveExplicitTruncation();
    void historicalResultDoesNotRequireRemovedInputsOrSolver();
    void historyRejectsSelfConsistentSameIdReplacement();
    void resultVerificationChecksExactHostBinding();
    void resultVerificationCancellationPreservesHistory();
    void resultBindingRejectsAnAlternateManifestEvenWhenRestored();
    void preparedAbiMustMatchExecutionBinding();
    void abiV2JournalAndHistoricalResultRemainAdmissible();
    void cancellationReasonsAreDurableAndFirstWins();
    void legacyAndMalformedCancellationMarkers();
    void timeoutOutcomeRequiresItsTypedCode();
    void abandonedRecoveryPreservesTheFirstStopReason();
    void verifiedPublicationWinsRecoveredTimeout();
    void expectedOwnerIncludesProcessCreationIdentity();
    void concurrentReadersDoNotBlockAtomicStateUpdates();
    void heldReaderWithDeleteSharingRetainsTheOldGeneration();
    void heldReaderWithoutDeleteSharingCannotCauseInPlaceFallback();
};

void SolverRunStoreTests::beginRecordsIntentWithoutLoadingCode()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    QVERIFY(!SolverRunStore::begin({}, "bad-root", workspace, {}, &error));
    QVERIFY(!SolverRunStore::begin("relative-root", "bad-root", workspace, {}, &error));
    auto store = SolverRunStore::begin(root.path(), "intent", workspace, "previous", &error);
    QVERIFY2(store, qPrintable(error));
    const auto record = SolverRunStore::readSummary(store->jobDirectory());
    QVERIFY2(record.valid, qPrintable(record.error)); QCOMPARE(record.status, QStringLiteral("preparing"));
    QCOMPARE(record.selectionKey(), QStringLiteral("dll:intent"));
    QCOMPARE(record.request.value("repeated_from").toString(), QStringLiteral("dll:previous"));
    QVERIFY(record.request.value("owner").toObject().value("process_start_token").isString());
    QVERIFY(!record.inputsAvailable); QVERIFY(!record.preparedAvailable); QVERIFY(!record.needsRecovery);
    QVERIFY(!QFileInfo::exists(store->packageDirectory()));
    QVERIFY(!SolverRunStore::begin(root.path(), "intent", workspace, {}, &error));
}

void SolverRunStoreTests::terminalFailuresAndCancellationSurviveOwnerDestruction()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto failed = SolverRunStore::begin(root.path(), "failed", workspace, {}, &error); QVERIFY2(failed, qPrintable(error));
    QVERIFY(failed->appendLog("Failure evidence before loading native code", &error));
    QVERIFY(failed->finish("failed", "input_rejected", "Preparation rejected input", 2, &error));
    const QString directory = failed->jobDirectory(); failed.reset();
    auto record = SolverRunStore::readSummary(directory); QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("failed")); QCOMPARE(record.code, QStringLiteral("input_rejected"));
    QVERIFY(Bytes(Path(directory, "run.log")).contains("Failure evidence"));
    auto cancelled = SolverRunStore::begin(root.path(), "cancelled", workspace, {}, &error); QVERIFY2(cancelled, qPrintable(error));
    QVERIFY(SolverRunStore::requestCancellation(cancelled->jobDirectory(), &error)); QVERIFY(cancelled->cancellationRequested());
    QCOMPARE(SolverRunStore::readSummary(cancelled->jobDirectory()).status, QStringLiteral("cancelling"));
    QVERIFY(cancelled->finish("cancelled", "operator_cancelled", "Cancelled before preparation", 1, &error));
    const QString cancelledDirectory = cancelled->jobDirectory(); cancelled.reset();
    record = SolverRunStore::readSummary(cancelledDirectory); QVERIFY(record.valid); QCOMPARE(record.status, QStringLiteral("cancelled"));
    QVERIFY(!record.inputsAvailable); QVERIFY(!SolverRunStore::requestCancellation(cancelledDirectory, &error));
}

void SolverRunStoreTests::ownedSourcesAndNumericSnapshotSurviveSourceRemoval()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "owned", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    QVERIFY(store->finish("failed", "native_failed", "Native solver declined this request", 3, &error));
    const QString directory = store->jobDirectory(); store.reset();
    QVERIFY(QFile::remove(workspace.execution().bathymetryFile)); QVERIFY(QFile::remove(workspace.runProfile().solverLibraryPath));
    const auto record = SolverRunStore::readSummary(directory); QVERIFY2(record.valid, qPrintable(record.error));
    QVERIFY(record.inputsAvailable); QVERIFY(record.preparedAvailable);
    ProjectStorageDocument restored; QVERIFY2(SolverRunStore::restoreInputs(directory, restored, &error), qPrintable(error));
    QCOMPARE(Bytes(restored.document.execution().bathymetryFile), Terrain);
    QCOMPARE(restored.document.parameterSnapshot(), workspace.parameterSnapshot());
    QJsonObject numeric; QVERIFY2(SolverRunStore::verifyPrepared(directory, numeric, &error), qPrintable(error));
    QCOMPARE(numeric.value("format").toString(), QStringLiteral("nsktsh-solver-input"));
}

void SolverRunStoreTests::sourceReplacementBetweenStagingAndMountIsRejected()
{
    QTemporaryDir root; auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "source-swap", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    auto alternative = workspace; alternative.setName("A valid different workspace");
    const QString replacement = root.filePath("replacement.tsunamiproj"); ProjectStoragePlan plan;
    QVERIFY(ProjectStorage::prepare(alternative, {}, replacement, ProjectStorageMode::Hdf5EmbeddedInputs, plan, &error));
    QVERIFY(ProjectStorage::write(plan, replacement, &error)); ProjectStorageDocument positive;
    QVERIFY2(ProjectStorage::read(replacement, positive, &error), qPrintable(error));
    bool replaced = false;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase == "solver_job_inputs_staged") replaced = Write(Path(store->jobDirectory(), "inputs.tsunamiproj"), Bytes(replacement));
    }};
    ProjectStorageDocument output; output.document.setName("Keep caller state");
    QVERIFY(!store->stageSources(output, &error, control)); QVERIFY(replaced);
    QCOMPARE(output.document.name(), QStringLiteral("Keep caller state")); QVERIFY(error.contains("changed"));
}

void SolverRunStoreTests::preparedReplacementAfterVerificationIsRejected()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "prepared-swap", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    ProjectStorageDocument staged; QVERIFY(store->stageSources(staged, &error)); NumericInput input;
    const QString prepared = Path(store->jobDirectory(), "prepared-input");
    QVERIFY(SolverInputSnapshot::write(prepared, input.input, input.coordinates, &error));
    input.input.steps = 3; const QString alternate = root.filePath("alternate-numeric");
    QVERIFY(SolverInputSnapshot::write(alternate, input.input, input.coordinates, &error));
    QJsonObject positive; QVERIFY(SolverInputSnapshot::verify(alternate, positive, &error));
    bool replaced = false;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase == "solver_job_prepared_verified") replaced = Write(Path(prepared, "manifest.json"), Bytes(Path(alternate, "manifest.json")));
    }};
    QVERIFY(!store->recordPrepared(Path(prepared, "manifest.json"), &error, control)); QVERIFY(replaced);
    QVERIFY(error.contains("changed")); QVERIFY(SolverInputSnapshot::verify(prepared, positive, &error));
    QVERIFY(!SolverRunStore::readSummary(store->jobDirectory()).preparedAvailable);
}

void SolverRunStoreTests::completedRequiresTheExactValidBinding()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "wrong-binding", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    auto alternative = store->resultBinding(); alternative.insert("library_sha256", QString(64, 'a'));
    QVERIFY(Package(store->packageDirectory(), "wrong-binding", alternative));
    ResultDataset independent; QVERIFY2(independent.loadRunPackage(store->packageDirectory(), "wrong-binding", &error), qPrintable(error));
    QVERIFY(!store->finish("completed", "completed", "Complete", 0, &error)); QVERIFY(error.contains("different"));
    QVERIFY(!QFileInfo::exists(Path(store->jobDirectory(), "outcome.json")));
    QVERIFY(store->finish("failed", "binding_rejected", "Published package had a foreign module binding", 3, &error));
    QCOMPARE(SolverRunStore::readSummary(store->jobDirectory()).status, QStringLiteral("failed"));
}

void SolverRunStoreTests::terminalOutcomeIsImmutableAndPublishedSuccessWinsLateCancel()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "completed", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    QVERIFY(Package(store->packageDirectory(), "completed", store->resultBinding()));
    QVERIFY(SolverRunStore::requestCancellation(store->jobDirectory(), &error));
    QVERIFY2(store->finish("cancelled", "late_cancel", "Cancellation arrived after publication", 1, &error), qPrintable(error));
    const QString outcome = Path(store->jobDirectory(), "outcome.json"); const QByteArray bytes = Bytes(outcome);
    QCOMPARE(SolverRunStore::readSummary(store->jobDirectory()).status, QStringLiteral("completed"));
    QVERIFY(!store->finish("failed", "later_failure", "Do not overwrite success", 3, &error));
    QCOMPARE(Bytes(outcome), bytes); QVERIFY(!store->appendLog("Late overwrite", &error));
}

void SolverRunStoreTests::liveOwnerAndOldHeartbeatCannotBeRecovered()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "live", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    const QString directory = store->jobDirectory(); auto state = Object(Path(directory, "state.json"));
    state.insert("updated_at_utc", "1999-01-01T00:00:00Z"); QVERIFY(Write(Path(directory, "state.json"), Encode(state)));
    auto record = SolverRunStore::readSummary(directory); QVERIFY2(record.valid, qPrintable(record.error));
    QVERIFY(!record.needsRecovery); QCOMPARE(record.status, QStringLiteral("preparing"));
    QVERIFY(!SolverRunStore::recoverAbandoned(directory, &error)); QVERIFY(!QFileInfo::exists(Path(directory, "outcome.json")));
}

void SolverRunStoreTests::abandonedJobsRecoverWithAndWithoutPublishedResults()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto interrupted = SolverRunStore::begin(root.path(), "abandoned", workspace, {}, &error); QVERIFY2(interrupted, qPrintable(error));
    const QString abandoned = interrupted->jobDirectory(); interrupted.reset(); QVERIFY(Abandon(abandoned));
    auto record = SolverRunStore::readSummary(abandoned); QVERIFY2(record.valid, qPrintable(record.error));
    QVERIFY(record.needsRecovery); QVERIFY(!QFileInfo::exists(Path(abandoned, "outcome.json")));
    QVERIFY(SolverRunStore::recoverAbandoned(abandoned, &error)); record = SolverRunStore::readSummary(abandoned);
    QCOMPARE(record.status, QStringLiteral("interrupted")); QVERIFY(!record.needsRecovery);
    auto completed = SolverRunStore::begin(root.path(), "published", workspace, {}, &error); QVERIFY2(completed, qPrintable(error));
    QVERIFY2(Prepare(*completed, workspace, &error), qPrintable(error));
    const QString directory = completed->jobDirectory(), package = completed->packageDirectory(); completed.reset();
    QVERIFY(Abandon(directory)); QVERIFY(Package(package, "published", Object(Path(directory, "execution-binding.json"))));
    QVERIFY2(SolverRunStore::recoverAbandoned(directory, &error), qPrintable(error));
    record = SolverRunStore::readSummary(directory); QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("completed")); QCOMPARE(record.code, QStringLiteral("recovered_completed"));
    QVERIFY(!SolverRunStore::recoverAbandoned(directory, &error));
}

void SolverRunStoreTests::corruptedMetadataAndSnapshotsAreRejected()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "corrupt", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    const QString directory = store->jobDirectory(), manifest = Path(directory, "prepared-input/manifest.json");
    const QByteArray original = Bytes(manifest); auto altered = Object(manifest); altered.insert("unexpected", "A valid JSON object with a different schema");
    QVERIFY(Write(manifest, Encode(altered))); QJsonObject retained{{"keep", true}};
    QVERIFY(!SolverRunStore::verifyPrepared(directory, retained, &error)); QCOMPARE(retained, QJsonObject({{"keep", true}}));
    QVERIFY(Write(manifest, original));
    auto request = Object(Path(directory, "request.json")); request.insert("schema_version", 99);
    QVERIFY(Write(Path(directory, "request.json"), Encode(request)));
    const auto record = SolverRunStore::readSummary(directory); QVERIFY(!record.valid); QVERIFY(record.unsupportedVersion);
    QVERIFY(!SolverRunStore::recoverAbandoned(directory, &error));
}

void SolverRunStoreTests::catalogKeepsEnginesSeparateAndRejectsSharedIdentity()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    QVERIFY(CliRequest(root.path(), "collision"));
    QVERIFY(!SolverRunStore::begin(root.path(), "collision", workspace, {}, &error));
    auto store = SolverRunStore::begin(root.path(), "other", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    auto entries = RunCatalog::scan(root.path()); QCOMPARE(entries.size(), 2);
    QVERIFY(entries[0].selectionKey() != entries[1].selectionKey());
    QVERIFY(CliRequest(root.path(), "other")); entries = RunCatalog::scan(root.path());
    int conflicts = 0;
    for (const auto& entry : entries) if (entry.runId == "other") {
        ++conflicts; QVERIFY(entry.ownershipConflict); QCOMPARE(entry.state, RunCatalogState::Corrupt); QVERIFY(!entry.request);
    }
    QCOMPARE(conflicts, 2); QVERIFY(!SolverRunStore::readSummary(store->jobDirectory()).valid);
}

void SolverRunStoreTests::boundedLogsHaveExplicitTruncation()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "logs", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    for (int index = 0; index < 70; ++index) QVERIFY(store->appendLog(QString(16000, 'x'), &error));
    const auto record = SolverRunStore::readSummary(store->jobDirectory()); QVERIFY2(record.valid, qPrintable(record.error));
    QVERIFY(record.state.value("log_truncated").toBool());
    QVERIFY(QFileInfo(Path(store->jobDirectory(), "run.log")).size() <= static_cast<qint64>(SolverRunStore::MaximumLogBytes));
    QVERIFY(store->finish("failed", "bounded_log", "Bounded diagnostics retained", 3, &error));
}

void SolverRunStoreTests::historicalResultDoesNotRequireRemovedInputsOrSolver()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "historical", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    QVERIFY(Package(store->packageDirectory(), "historical", store->resultBinding()));
    QVERIFY2(store->finish("completed", "completed", "Results published", 0, &error), qPrintable(error));
    const QString directory = store->jobDirectory(); store.reset();
    QVERIFY(QFile::remove(workspace.execution().bathymetryFile));
    QVERIFY(QFile::remove(workspace.runProfile().solverLibraryPath));
    QVERIFY(QFile::remove(Path(directory, "inputs.tsunamiproj")));
    const QString prepared = Path(directory, "prepared-input");
    QVERIFY(QFileInfo(prepared).canonicalFilePath().startsWith(QFileInfo(root.path()).canonicalFilePath() + '/'));
    QVERIFY(QDir(prepared).removeRecursively());
    const auto record = SolverRunStore::readSummary(directory);
    QVERIFY2(record.valid, qPrintable(record.error)); QCOMPARE(record.status, QStringLiteral("completed"));
    QVERIFY(!record.inputsAvailable); QVERIFY(!record.preparedAvailable);
    QVERIFY2(SolverRunStore::verifyResult(directory, &error), qPrintable(error));
    ProjectStorageDocument inputs;
    QVERIFY(!SolverRunStore::restoreInputs(directory, inputs, &error));
    QVERIFY(!SolverRunStore::recoverAbandoned(directory, &error));
}

void SolverRunStoreTests::historyRejectsSelfConsistentSameIdReplacement()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "replaced", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    QVERIFY(Package(store->packageDirectory(), "replaced", store->resultBinding()));
    QVERIFY2(store->finish("completed", "completed", "Results published", 0, &error), qPrintable(error));
    const QString directory = store->jobDirectory(), package = store->packageDirectory();
    const QByteArray outcome = Bytes(Path(directory, "outcome.json"));
    QVERIFY2(SolverRunStore::verifyResult(directory, &error), qPrintable(error));
    const QByteArray replacement("9 8\n7 6\n");
    const QByteArray original = Bytes(Path(package, "results/eta.txt"));
    QByteArray index = Bytes(Path(package, "results/index.v1"));
    QVERIFY(index.contains(Sha(original).toLatin1())); index.replace(Sha(original).toLatin1(), Sha(replacement).toLatin1());
    QVERIFY(Write(Path(package, "results/eta.txt"), replacement)); QVERIFY(Write(Path(package, "results/index.v1"), index));
    auto terminal = Object(Path(package, "run_manifest.json")); auto artifacts = terminal.value("artifacts").toArray();
    for (qsizetype position = 0; position < artifacts.size(); ++position) {
        auto artifact = artifacts[position].toObject(); const QString id = artifact.value("id").toString();
        if (id == "state_eta" || id == "result_index") {
            const QByteArray bytes = id == "state_eta" ? replacement : index;
            artifact.insert("sha256", Sha(bytes)); artifact.insert("size_bytes", bytes.size()); artifacts[position] = artifact;
        }
    }
    terminal.insert("artifacts", artifacts); QVERIFY(Write(Path(package, "run_manifest.json"), Encode(terminal)));
    ResultDataset independent; QVERIFY2(independent.loadRunPackage(package, "replaced", &error), qPrintable(error));
    QVERIFY(!SolverRunStore::verifyResult(directory, &error)); QVERIFY(error.contains("immutable outcome"));
    QCOMPARE(Bytes(Path(directory, "outcome.json")), outcome);
}

void SolverRunStoreTests::resultVerificationChecksExactHostBinding()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "foreign-binding", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    QVERIFY(Package(store->packageDirectory(), "foreign-binding", store->resultBinding()));
    QVERIFY2(store->finish("completed", "completed", "Results published", 0, &error), qPrintable(error));
    auto different = store->resultBinding(); different.insert("library_sha256", QString(64, 'c'));
    QVERIFY(Package(store->packageDirectory(), "foreign-binding", different));
    ResultDataset independent; QVERIFY2(independent.loadRunPackage(store->packageDirectory(), "foreign-binding", &error), qPrintable(error));
    // Isolate the second guard: make the manifest checksum declaration agree,
    // while retaining the job's original immutable execution binding.
    const QString outcomePath = Path(store->jobDirectory(), "outcome.json");
    auto outcome = Object(outcomePath); outcome.insert("package_manifest_sha256", Sha(Bytes(Path(store->packageDirectory(), "run_manifest.json"))));
    QVERIFY(Write(outcomePath, Encode(outcome))); QVERIFY(SolverRunStore::readSummary(store->jobDirectory()).valid);
    QVERIFY(!SolverRunStore::verifyResult(store->jobDirectory(), &error)); QVERIFY(error.contains("different solver inputs or module"));
}

void SolverRunStoreTests::resultVerificationCancellationPreservesHistory()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "verify-cancel", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    QVERIFY(Package(store->packageDirectory(), "verify-cancel", store->resultBinding()));
    QVERIFY2(store->finish("completed", "completed", "Results published", 0, &error), qPrintable(error));
    const QByteArray outcome = Bytes(Path(store->jobDirectory(), "outcome.json"));
    const LoadControl before{[] { return true; }, {}};
    QVERIFY(!SolverRunStore::verifyResult(store->jobDirectory(), &error, before)); QVERIFY(error.contains("cancelled"));
    bool cancelled = false; int callbacks = 0;
    const LoadControl during{[&] { return cancelled; }, [&](const LoadProgress&) { ++callbacks; cancelled = true; }};
    QVERIFY(!SolverRunStore::verifyResult(store->jobDirectory(), &error, during)); QVERIFY(cancelled); QVERIFY(callbacks > 0);
    QCOMPARE(Bytes(Path(store->jobDirectory(), "outcome.json")), outcome);
    QVERIFY2(SolverRunStore::verifyResult(store->jobDirectory(), &error), qPrintable(error));
}

void SolverRunStoreTests::resultBindingRejectsAnAlternateManifestEvenWhenRestored()
{
    QTemporaryDir root; const auto workspace = Workspace(root.path()); QString error;
    auto store = SolverRunStore::begin(root.path(), "binding-aba", workspace, {}, &error); QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    const QString package = store->packageDirectory();
    const QString manifestPath = Path(package, "run_manifest.json"), bindingPath = Path(package, "host_run_binding.json");
    QVERIFY(Package(package, "binding-aba", store->resultBinding()));
    QVERIFY2(store->finish("completed", "completed", "Results published", 0, &error), qPrintable(error));
    const QByteArray correctManifest = Bytes(manifestPath), correctBinding = Bytes(bindingPath);
    ResultDataset validCorrect; QVERIFY2(validCorrect.loadRunPackage(package, "binding-aba", &error), qPrintable(error));
    auto wrongBinding = store->resultBinding(); wrongBinding.insert("library_sha256", QString(64, 'd'));
    QVERIFY(Package(package, "binding-aba", wrongBinding));
    const QByteArray originalManifest = Bytes(manifestPath);
    ResultDataset validAlternative; QVERIFY2(validAlternative.loadRunPackage(package, "binding-aba", &error), qPrintable(error));
    QVERIFY(correctManifest != originalManifest);
    const QString outcomePath = Path(store->jobDirectory(), "outcome.json");
    auto outcome = Object(outcomePath); outcome.insert("package_manifest_sha256", Sha(originalManifest));
    QVERIFY(Write(outcomePath, Encode(outcome)));
    const QByteArray stableOutcome = Bytes(outcomePath);
    bool swapped = false, restored = false;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (!swapped && progress.phase == "dataset_complete") {
            swapped = Write(manifestPath, correctManifest) && Write(bindingPath, correctBinding);
        } else if (swapped && !restored && progress.phase == "manifest_read" && progress.bytesCompleted == progress.bytesTotal) {
            // B has already been read into the parser's byte buffer. Restore A
            // on disk; a before/after file hash alone would miss this change.
            restored = Write(manifestPath, originalManifest);
        }
    }};
    const bool accepted = SolverRunStore::verifyResult(store->jobDirectory(), &error, control);
    QVERIFY(swapped); QVERIFY(restored); QVERIFY(!accepted);
    QVERIFY(error.contains("manifest changed during result binding verification"));
    QCOMPARE(Bytes(manifestPath), originalManifest); QCOMPARE(Bytes(outcomePath), stableOutcome);
}

void SolverRunStoreTests::preparedAbiMustMatchExecutionBinding()
{
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    NumericInput numeric;
    const auto input = NumericV2(numeric);
    for (const quint32 abi : {NSKTSH_SOLVER_ABI_V1, NSKTSH_SOLVER_ABI_V2}) {
        auto store = SolverRunStore::begin(root.path(), "abi-" + QString::number(abi), workspace, {}, &error);
        QVERIFY2(store, qPrintable(error));
        ProjectStorageDocument staged;
        QVERIFY2(store->stageSources(staged, &error), qPrintable(error));
        const QString prepared = Path(store->jobDirectory(), "prepared-input");
        QVERIFY(abi == NSKTSH_SOLVER_ABI_V2
            ? SolverInputSnapshot::writeV2(prepared, input, numeric.coordinates, &error)
            : SolverInputSnapshot::write(prepared, numeric.input, numeric.coordinates, &error));
        QVERIFY2(store->recordPrepared(Path(prepared, "manifest.json"), &error), qPrintable(error));
        const quint32 different = abi == NSKTSH_SOLVER_ABI_V1 ? NSKTSH_SOLVER_ABI_V2 : NSKTSH_SOLVER_ABI_V1;
        QVERIFY(!store->bindExecution("fixture", "1.0.0", workspace.runProfile().solverLibraryPath, different, &error));
        QVERIFY(error.contains("ABI differs"));
        QVERIFY(!QFileInfo::exists(Path(store->jobDirectory(), "execution-binding.json")));
        QVERIFY(!store->bindExecution("fixture", "1.0.0", workspace.runProfile().solverLibraryPath, 3, &error));
        QVERIFY2(store->bindExecution("fixture", "1.0.0", workspace.runProfile().solverLibraryPath, abi, &error), qPrintable(error));
        const auto record = SolverRunStore::readSummary(store->jobDirectory());
        QVERIFY2(record.valid, qPrintable(record.error));
        QCOMPARE(store->resultBinding().value("abi_version"), QJsonValue(static_cast<int>(abi)));
        QJsonObject manifest;
        QVERIFY2(SolverRunStore::verifyPrepared(store->jobDirectory(), manifest, &error), qPrintable(error));
        QCOMPARE(manifest.value("abi_version"), QJsonValue(static_cast<int>(abi)));
        auto binding = Object(Path(store->jobDirectory(), "execution-binding.json"));
        binding.insert("abi_version", static_cast<int>(different));
        QVERIFY(Write(Path(store->jobDirectory(), "execution-binding.json"), Encode(binding)));
        auto state = Object(Path(store->jobDirectory(), "state.json"));
        state.insert("binding_sha256", Sha(Encode(binding)));
        QVERIFY(Write(Path(store->jobDirectory(), "state.json"), Encode(state)));
        QJsonObject unchanged{{"keep", true}};
        QVERIFY(!SolverRunStore::verifyPrepared(store->jobDirectory(), unchanged, &error));
        QVERIFY(error.contains("snapshot ABI differs"));
        QCOMPARE(unchanged, QJsonObject({{"keep", true}}));
    }
}

void SolverRunStoreTests::abiV2JournalAndHistoricalResultRemainAdmissible()
{
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto store = SolverRunStore::begin(root.path(), "v2-history", workspace, {}, &error);
    QVERIFY2(store, qPrintable(error));
    ProjectStorageDocument staged;
    QVERIFY2(store->stageSources(staged, &error), qPrintable(error));
    NumericInput numeric;
    const auto input = NumericV2(numeric);
    const QString directory = store->jobDirectory(), prepared = Path(directory, "prepared-input");
    QVERIFY2(SolverInputSnapshot::writeV2(prepared, input, numeric.coordinates, &error), qPrintable(error));
    QVERIFY2(store->recordPrepared(Path(prepared, "manifest.json"), &error), qPrintable(error));
    QVERIFY2(store->bindExecution("fixture", "1.0.0", workspace.runProfile().solverLibraryPath, NSKTSH_SOLVER_ABI_V2, &error), qPrintable(error));
    QVERIFY(Package(store->packageDirectory(), "v2-history", store->resultBinding()));
    QVERIFY2(store->finish("completed", "completed", "Typed v2 input completed", 0, &error), qPrintable(error));
    store.reset();
    const auto record = SolverRunStore::readSummary(directory);
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("completed"));
    QVERIFY2(SolverRunStore::verifyResult(directory, &error), qPrintable(error));
    const auto resolved = QFileInfo(prepared).canonicalFilePath();
    QVERIFY(!resolved.isEmpty() && resolved.startsWith(QFileInfo(root.path()).canonicalFilePath() + '/'));
    QVERIFY(QDir(resolved).removeRecursively());
    QVERIFY(QFile::remove(workspace.runProfile().solverLibraryPath));
    QVERIFY2(SolverRunStore::verifyResult(directory, &error), qPrintable(error));
    QJsonObject unchanged{{"keep", true}};
    QVERIFY(!SolverRunStore::verifyPrepared(directory, unchanged, &error));
    QCOMPARE(unchanged, QJsonObject({{"keep", true}}));
}

void SolverRunStoreTests::cancellationReasonsAreDurableAndFirstWins()
{
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto timed = SolverRunStore::begin(root.path(), "timeout-marker", workspace, {}, &error);
    QVERIFY2(timed, qPrintable(error));
    QVERIFY(timed->cancellationReason().isEmpty());
    QVERIFY(!timed->cancellationRequested());
    QVERIFY2(SolverRunStore::requestCancellation(timed->jobDirectory(), &error, "timeout"), qPrintable(error));
    QVERIFY(timed->cancellationRequested());
    QCOMPARE(timed->cancellationReason(), QStringLiteral("timeout"));
    const QString path = Path(timed->jobDirectory(), "cancel.request");
    const QByteArray first = Bytes(path);
    QCOMPARE(Object(path).value("reason").toString(), QStringLiteral("timeout"));
    QVERIFY2(SolverRunStore::requestCancellation(timed->jobDirectory(), &error), qPrintable(error));
    QCOMPARE(Bytes(path), first);
    QCOMPARE(timed->cancellationReason(), QStringLiteral("timeout"));

    auto cancelled = SolverRunStore::begin(root.path(), "cancel-marker", workspace, {}, &error);
    QVERIFY2(cancelled, qPrintable(error));
    QVERIFY(SolverRunStore::requestCancellation(cancelled->jobDirectory(), &error));
    const QByteArray cancelFirst = Bytes(Path(cancelled->jobDirectory(), "cancel.request"));
    QVERIFY(SolverRunStore::requestCancellation(cancelled->jobDirectory(), &error, "timeout"));
    QCOMPARE(cancelled->cancellationReason(), QStringLiteral("cancelled"));
    QCOMPARE(Bytes(Path(cancelled->jobDirectory(), "cancel.request")), cancelFirst);
}

void SolverRunStoreTests::legacyAndMalformedCancellationMarkers()
{
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto store = SolverRunStore::begin(root.path(), "legacy-cancel", workspace, {}, &error);
    QVERIFY2(store, qPrintable(error));
    const QString path = Path(store->jobDirectory(), "cancel.request");
    QVERIFY(!SolverRunStore::requestCancellation(store->jobDirectory(), &error, "unsupported"));
    QVERIFY(!QFileInfo::exists(path));
    QVERIFY(SolverRunStore::requestCancellation(store->jobDirectory(), &error));
    QJsonObject legacy = Object(path);
    legacy.remove("reason");
    QCOMPARE(legacy.size(), qsizetype{5});
    QVERIFY(Write(path, Encode(legacy)));
    QVERIFY(store->cancellationRequested());
    QCOMPARE(store->cancellationReason(), QStringLiteral("cancelled"));
    const QByteArray legacyBytes = Bytes(path);
    QVERIFY(SolverRunStore::requestCancellation(store->jobDirectory(), &error, "timeout"));
    QCOMPARE(Bytes(path), legacyBytes);
    QCOMPARE(store->cancellationReason(), QStringLiteral("cancelled"));

    for (const QJsonValue& badReason : {QJsonValue("unknown"), QJsonValue(1), QJsonValue(QJsonValue::Null)}) {
        auto malformed = legacy;
        malformed.insert("reason", badReason);
        QVERIFY(Write(path, Encode(malformed)));
        QVERIFY(!store->cancellationRequested());
        QVERIFY(store->cancellationReason().isEmpty());
        QVERIFY(!SolverRunStore::requestCancellation(store->jobDirectory(), &error, "timeout"));
        QVERIFY(!error.isEmpty());
    }
    QVERIFY(Write(path, legacyBytes));
    QVERIFY(store->cancellationRequested());
}

void SolverRunStoreTests::timeoutOutcomeRequiresItsTypedCode()
{
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto store = SolverRunStore::begin(root.path(), "typed-timeout", workspace, {}, &error);
    QVERIFY2(store, qPrintable(error));
    QVERIFY(!store->finish("timeout", "operator_cancelled", "Wrong typed code", -1, &error));
    QVERIFY(!QFileInfo::exists(Path(store->jobDirectory(), "outcome.json")));
    QVERIFY2(store->finish("timeout", "hard_timeout", "Application deadline expired", -1, &error), qPrintable(error));
    const auto record = SolverRunStore::readSummary(store->jobDirectory());
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("timeout"));
    QCOMPARE(record.code, QStringLiteral("hard_timeout"));
    QVERIFY(!record.needsRecovery);
    auto changed = Object(Path(store->jobDirectory(), "outcome.json"));
    changed.insert("code", "untyped_timeout");
    QVERIFY(Write(Path(store->jobDirectory(), "outcome.json"), Encode(changed)));
    const auto invalid = SolverRunStore::readSummary(store->jobDirectory());
    QVERIFY(!invalid.valid);
    QVERIFY(!invalid.error.isEmpty());
}

void SolverRunStoreTests::abandonedRecoveryPreservesTheFirstStopReason()
{
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto timed = SolverRunStore::begin(root.path(), "abandoned-timeout", workspace, {}, &error);
    QVERIFY2(timed, qPrintable(error));
    const QString timeoutDirectory = timed->jobDirectory();
    timed.reset();
    QVERIFY(Abandon(timeoutDirectory));
    QVERIFY(SolverRunStore::requestCancellation(timeoutDirectory, &error, "timeout"));
    QVERIFY(SolverRunStore::requestCancellation(timeoutDirectory, &error, "cancelled"));
    QVERIFY2(SolverRunStore::recoverAbandoned(timeoutDirectory, &error, {}, "cancelled", "cancelled", "Late user cancel"), qPrintable(error));
    auto record = SolverRunStore::readSummary(timeoutDirectory);
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("timeout"));
    QCOMPARE(record.code, QStringLiteral("hard_timeout"));
    QVERIFY(!record.needsRecovery);

    auto cancelled = SolverRunStore::begin(root.path(), "abandoned-cancel", workspace, {}, &error);
    QVERIFY2(cancelled, qPrintable(error));
    const QString cancelledDirectory = cancelled->jobDirectory();
    cancelled.reset();
    QVERIFY(Abandon(cancelledDirectory));
    QVERIFY(SolverRunStore::requestCancellation(cancelledDirectory, &error));
    QVERIFY2(SolverRunStore::recoverAbandoned(cancelledDirectory, &error, {}, "timeout", "hard_timeout", "Later deadline"), qPrintable(error));
    record = SolverRunStore::readSummary(cancelledDirectory);
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("cancelled"));
    QCOMPARE(record.code, QStringLiteral("cancelled"));

    auto interrupted = SolverRunStore::begin(root.path(), "abandoned-crash", workspace, {}, &error);
    QVERIFY2(interrupted, qPrintable(error));
    const QString interruptedDirectory = interrupted->jobDirectory();
    interrupted.reset();
    QVERIFY(Abandon(interruptedDirectory));
    QVERIFY2(SolverRunStore::recoverAbandoned(interruptedDirectory, &error, {}, "interrupted", "host_crashed", "Host native fault"), qPrintable(error));
    record = SolverRunStore::readSummary(interruptedDirectory);
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("interrupted"));
    QCOMPARE(record.code, QStringLiteral("host_crashed"));
}

void SolverRunStoreTests::verifiedPublicationWinsRecoveredTimeout()
{
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto store = SolverRunStore::begin(root.path(), "published-before-timeout", workspace, {}, &error);
    QVERIFY2(store, qPrintable(error));
    QVERIFY2(Prepare(*store, workspace, &error), qPrintable(error));
    const QString directory = store->jobDirectory(), package = store->packageDirectory();
    store.reset();
    QVERIFY(Abandon(directory));
    QVERIFY(Package(package, "published-before-timeout", Object(Path(directory, "execution-binding.json"))));
    QVERIFY(SolverRunStore::requestCancellation(directory, &error, "timeout"));
    QVERIFY2(SolverRunStore::recoverAbandoned(directory, &error, {}, "timeout", "hard_timeout", "Host deadline"), qPrintable(error));
    const auto record = SolverRunStore::readSummary(directory);
    QVERIFY2(record.valid, qPrintable(record.error));
    QCOMPARE(record.status, QStringLiteral("completed"));
    QCOMPARE(record.code, QStringLiteral("recovered_completed"));
    QVERIFY(!record.needsRecovery);
    QVERIFY2(SolverRunStore::verifyResult(directory, &error), qPrintable(error));
}

void SolverRunStoreTests::expectedOwnerIncludesProcessCreationIdentity()
{
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto live = SolverRunStore::begin(root.path(), "owner-guard-cancel", workspace, {}, &error);
    QVERIFY2(live, qPrintable(error));
    const auto liveRecord = SolverRunStore::readSummary(live->jobDirectory());
    QVERIFY(liveRecord.valid && liveRecord.owner.has_value());
    auto wrongLiveOwner = liveRecord.owner;
    ++wrongLiveOwner->processStartToken;
    const QByteArray liveState = Bytes(Path(live->jobDirectory(), "state.json"));
    QVERIFY(!SolverRunStore::requestCancellation(live->jobDirectory(), &error, "cancelled", wrongLiveOwner));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(Path(live->jobDirectory(), "cancel.request")));
    QCOMPARE(Bytes(Path(live->jobDirectory(), "state.json")), liveState);
    QVERIFY2(SolverRunStore::requestCancellation(live->jobDirectory(), &error, "cancelled", liveRecord.owner), qPrintable(error));

    auto dead = SolverRunStore::begin(root.path(), "owner-guard-recover", workspace, {}, &error);
    QVERIFY2(dead, qPrintable(error));
    const QString deadDirectory = dead->jobDirectory();
    dead.reset();
    QVERIFY(Abandon(deadDirectory));
    const auto deadRecord = SolverRunStore::readSummary(deadDirectory);
    QVERIFY(deadRecord.valid && deadRecord.needsRecovery && deadRecord.owner.has_value());
    auto wrongDeadOwner = deadRecord.owner;
    ++wrongDeadOwner->processStartToken;
    const QByteArray deadState = Bytes(Path(deadDirectory, "state.json"));
    QVERIFY(!SolverRunStore::recoverAbandoned(deadDirectory, &error, {}, "interrupted", "host_crashed", "Wrong launch", wrongDeadOwner));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(Path(deadDirectory, "outcome.json")));
    QCOMPARE(Bytes(Path(deadDirectory, "state.json")), deadState);
    QVERIFY2(SolverRunStore::recoverAbandoned(deadDirectory, &error, {}, "interrupted", "host_crashed", "Correct launch", deadRecord.owner), qPrintable(error));

    auto completed = SolverRunStore::begin(root.path(), "owner-guard-result", workspace, {}, &error);
    QVERIFY2(completed, qPrintable(error));
    QVERIFY2(Prepare(*completed, workspace, &error), qPrintable(error));
    QVERIFY(Package(completed->packageDirectory(), "owner-guard-result", completed->resultBinding()));
    QVERIFY2(completed->finish("completed", "completed", "Published by owner", 0, &error), qPrintable(error));
    const auto completedRecord = SolverRunStore::readSummary(completed->jobDirectory());
    QVERIFY(completedRecord.valid && completedRecord.owner.has_value());
    auto wrongCompletedOwner = completedRecord.owner;
    ++wrongCompletedOwner->processStartToken;
    const QByteArray outcome = Bytes(Path(completed->jobDirectory(), "outcome.json"));
    QVERIFY(!SolverRunStore::verifyResult(completed->jobDirectory(), &error, {}, wrongCompletedOwner));
    QVERIFY(!error.isEmpty());
    QCOMPARE(Bytes(Path(completed->jobDirectory(), "outcome.json")), outcome);
    QVERIFY2(SolverRunStore::verifyResult(completed->jobDirectory(), &error, {}, completedRecord.owner), qPrintable(error));
}

void SolverRunStoreTests::concurrentReadersDoNotBlockAtomicStateUpdates()
{
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto store = SolverRunStore::begin(root.path(), "atomic-state-readers", workspace, {}, &error);
    QVERIFY2(store, qPrintable(error));
    const QString directory = store->jobDirectory();
    const quint64 initialSequence = Object(Path(directory, "state.json")).value("sequence").toString().toULongLong();
    std::atomic_bool start{false}, stop{false};
    std::atomic_int ready{0}, firstRead{0}, invalidSummaries{0};
    std::array<std::atomic<quint64>, 3> reads{};
    std::array<QString, 3> readerErrors;
    std::vector<std::thread> readers;
    readers.reserve(3);
    for (std::size_t index = 0; index < 3; ++index) readers.emplace_back([&, index] {
        ready.fetch_add(1);
        while (!start.load()) std::this_thread::yield();
        bool first = true;
        while (!stop.load()) {
            const auto record = SolverRunStore::readSummary(directory);
            if (!record.valid) {
                invalidSummaries.fetch_add(1);
                if (readerErrors[index].isEmpty()) readerErrors[index] = record.error;
            }
            reads[index].fetch_add(1);
            if (first) { firstRead.fetch_add(1); first = false; }
        }
    });
    QElapsedTimer barrier;
    barrier.start();
    while (ready.load() < 3 && barrier.elapsed() < 5000) std::this_thread::yield();
    start.store(true);
    while (firstRead.load() < 3 && barrier.elapsed() < 5000) std::this_thread::yield();
    const bool allReadersStarted = firstRead.load() == 3;
    int failedWrites = 0;
    QString firstWriteError;
    if (allReadersStarted) for (quint64 step = 1; step <= 128; ++step) {
        QString writeError;
        if (!store->updateState("running", step, 128, static_cast<double>(step) * .01, &writeError)) {
            ++failedWrites;
            if (firstWriteError.isEmpty()) firstWriteError = writeError;
        }
    }
    stop.store(true);
    for (auto& reader : readers) reader.join();
    // All test assertions happen after joins; failure cannot strand readers.
    QVERIFY(allReadersStarted);
    QVERIFY2(failedWrites == 0, qPrintable(firstWriteError));
    const QString diagnostic = readerErrors[0] + '\n' + readerErrors[1] + '\n' + readerErrors[2];
    QVERIFY2(invalidSummaries.load() == 0, qPrintable(diagnostic));
    for (const auto& count : reads) QVERIFY(count.load() > 0);
    const auto final = SolverRunStore::readSummary(directory);
    QVERIFY2(final.valid, qPrintable(final.error));
    QCOMPARE(final.state.value("sequence").toString().toULongLong(), initialSequence + 128);
    QCOMPARE(final.state.value("step").toString(), QStringLiteral("128"));
    QCOMPARE(final.status, QStringLiteral("running"));
    QVERIFY(!QFileInfo::exists(Path(directory, "outcome.json")));
}

void SolverRunStoreTests::heldReaderWithDeleteSharingRetainsTheOldGeneration()
{
#ifndef Q_OS_WIN
    QSKIP("Windows FILE_SHARE_DELETE replacement semantics");
#else
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto store = SolverRunStore::begin(root.path(), "shared-delete-reader", workspace, {}, &error);
    QVERIFY2(store, qPrintable(error));
    const QString statePath = Path(store->jobDirectory(), "state.json");
    const QByteArray original = Bytes(statePath);
    const QByteArray request = Bytes(Path(store->jobDirectory(), "request.json"));
    const quint64 sequence = QJsonDocument::fromJson(original).object().value("sequence").toString().toULongLong();
    HeldStateHandle held(statePath, true);
    QVERIFY(held.isOpen());
    QCOMPARE(held.bytes(), original);
    QVERIFY2(store->updateState("running", 1, 2, .5, &error), qPrintable(error));
    const QByteArray replacement = Bytes(statePath);
    QVERIFY(replacement != original);
    QCOMPARE(QJsonDocument::fromJson(replacement).object().value("sequence").toString().toULongLong(), sequence + 1);
    // A real atomic replacement leaves an already opened handle on its old
    // generation; an overwrite-in-place would change these bytes too.
    QCOMPARE(held.bytes(), original);
    QCOMPARE(Bytes(Path(store->jobDirectory(), "request.json")), request);
    QVERIFY(!QFileInfo::exists(Path(store->jobDirectory(), "outcome.json")));
    QVERIFY(QDir(store->jobDirectory()).entryList({QStringLiteral(".journal-*.tmp")}, QDir::Files | QDir::Hidden).isEmpty());
#endif
}

void SolverRunStoreTests::heldReaderWithoutDeleteSharingCannotCauseInPlaceFallback()
{
#ifndef Q_OS_WIN
    QSKIP("Windows FILE_SHARE_DELETE replacement semantics");
#else
    QTemporaryDir root;
    const auto workspace = Workspace(root.path());
    QString error;
    auto store = SolverRunStore::begin(root.path(), "denied-delete-reader", workspace, {}, &error);
    QVERIFY2(store, qPrintable(error));
    const QString statePath = Path(store->jobDirectory(), "state.json");
    const QByteArray original = Bytes(statePath);
    const QByteArray request = Bytes(Path(store->jobDirectory(), "request.json"));
    const quint64 sequence = QJsonDocument::fromJson(original).object().value("sequence").toString().toULongLong();
    HeldStateHandle held(statePath, false);
    QVERIFY(held.isOpen());
    QElapsedTimer timer;
    timer.start();
    const bool replaced = store->updateState("running", 1, 2, .5, &error);
    const qint64 elapsed = timer.elapsed();
    QVERIFY(!replaced);
    QVERIFY(!error.isEmpty());
    QVERIFY2(elapsed < 5000, qPrintable(QStringLiteral("Blocked replacement waited %1 ms").arg(elapsed)));
    QCOMPARE(held.bytes(), original);
    QCOMPARE(Bytes(statePath), original);
    QCOMPARE(Bytes(Path(store->jobDirectory(), "request.json")), request);
    QVERIFY(!QFileInfo::exists(Path(store->jobDirectory(), "outcome.json")));
    QVERIFY(QDir(store->jobDirectory()).entryList({QStringLiteral(".journal-*.tmp")}, QDir::Files | QDir::Hidden).isEmpty());
    held.close();
    QVERIFY2(store->updateState("running", 1, 2, .5, &error), qPrintable(error));
    const auto next = Object(statePath);
    QCOMPARE(next.value("sequence").toString().toULongLong(), sequence + 1);
    QCOMPARE(next.value("step").toString(), QStringLiteral("1"));
    QVERIFY2(SolverRunStore::readSummary(store->jobDirectory()).valid, qPrintable(error));
    QVERIFY(QDir(store->jobDirectory()).entryList({QStringLiteral(".journal-*.tmp")}, QDir::Files | QDir::Hidden).isEmpty());
#endif
}

QTEST_GUILESS_MAIN(SolverRunStoreTests)
#include "SolverRunStoreTests.moc"
