#include "model/GridDataset.h"
#include "model/ProjectAssetPromotion.h"
#include "model/ProjectStorage.h"
#include "model/ResultDataset.h"
#include "model/RunCatalog.h"
#include "model/SolverRunStore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <QTextStream>

#include <cstdio>
#include <memory>
#include <utility>

namespace {

constexpr qint64 MaximumUserFileBytes = 32LL * 1024 * 1024;
constexpr qsizetype MaximumFiles = 128;
const QString RunId = QStringLiteral("installer-lifecycle-fixture");
const QString HistoryId = QStringLiteral("installer-lifecycle-history");
const QString ManifestName = QStringLiteral("fixture-manifest.json");
const QString ExternalProject = QStringLiteral("documents/external.tsunamiproj");
const QString PortableProject = QStringLiteral("documents/portable.tsunamiproj");
const QString GridPath = QStringLiteral("documents/input/grid.asc");
const QString ResultsPath = QStringLiteral("documents/results");
const QString HistoryPath = QStringLiteral("solver-jobs/installer-lifecycle-history");

// Diagnostics never enter the fixture inventory. A timeout can leave this
// bounded append-only trace incomplete without making its last phase a PASS.
class FixtureDiagnostics final
{
public:
    bool open(const QString& path, const QString& root, bool create, QString* error)
    {
        if (path.isEmpty()) return true;
        const QString native = QDir::fromNativeSeparators(path);
        if (native.size() > 4096) return fail(error);
#ifdef Q_OS_WIN
        if (!QRegularExpression(QStringLiteral("^[A-Za-z]:/")).match(native).hasMatch() ||
            native.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive))
            return fail(error);
#else
        if (!native.startsWith('/') || native.startsWith(QStringLiteral("//"))) return fail(error);
#endif
        const auto parts = native.split('/');
        const QRegularExpression device(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
                                        QRegularExpression::CaseInsensitiveOption);
        for (qsizetype index = 0; index < parts.size(); ++index) {
            const auto& part = parts[index];
            const QString lower = part.toCaseFolded();
            if ((index > 0 && part.isEmpty()) || part == QStringLiteral(".") || part == QStringLiteral("..") ||
                part.endsWith('.') || part.endsWith(' ') ||
                lower == QStringLiteral("secrets") || lower == QStringLiteral("secret") ||
                lower.startsWith(QStringLiteral(".env")) || lower.endsWith(QStringLiteral(".p12")) ||
                lower.endsWith(QStringLiteral(".pfx")) || lower.endsWith(QStringLiteral(".pem")) ||
                lower.endsWith(QStringLiteral(".key")) || device.match(part).hasMatch() ||
                part.contains('\\') || part.contains('*') || part.contains('?') || part.contains('"') ||
                part.contains('<') || part.contains('>') || part.contains('|') ||
                (part.contains(':') && !(index == 0 && part.size() == 2 && part[1] == ':')))
                return fail(error);
            for (const QChar character : part)
                if (character.unicode() < 0x20) return fail(error);
        }
        const QString absolute = QDir::cleanPath(native);
        const QString fixtureRoot = QDir::cleanPath(root);
#ifdef Q_OS_WIN
        constexpr auto pathCase = Qt::CaseInsensitive;
#else
        constexpr auto pathCase = Qt::CaseSensitive;
#endif
        if (absolute.compare(fixtureRoot, pathCase) == 0 ||
            absolute.startsWith(fixtureRoot + '/', pathCase) ||
            fixtureRoot.startsWith(absolute + '/', pathCase) ||
            (!absolute.endsWith(QStringLiteral(".jsonl"), Qt::CaseInsensitive) &&
             !absolute.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) ||
            !QFileInfo(absolute).absoluteDir().exists() ||
            !ProjectAssetPromotion::validatePath(absolute, true, error) ||
            !ProjectAssetPromotion::validatePath(fixtureRoot, create, error))
            return fail(error);
        file_.setFileName(absolute);
        if (!file_.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return fail(error);
        enabled_ = true;
        clock_.start();
        mode_ = create ? QStringLiteral("create") : QStringLiteral("verify");
        record(QStringLiteral("process_body"), QStringLiteral("begin"));
        return good_ || fail(error);
    }

    qint64 elapsed() const { return enabled_ ? clock_.elapsed() : 0; }
    bool good() const { return good_; }
    void record(const QString& phase, const QString& event, qint64 duration = -1, bool cleanup = false)
    {
        if (!enabled_ || !good_) return;
        QJsonObject entry{{"format", "nsktsh-installer-fixture-diagnostics"}, {"schema_version", 1},
            {"sequence", sequence_}, {"mode", mode_}, {"elapsed_ms", clock_.elapsed()},
            {"phase", phase}, {"event", event}};
        if (duration >= 0) entry.insert(QStringLiteral("phase_elapsed_ms"), duration);
        if (cleanup) entry.insert(QStringLiteral("cleanup"), cleanupSnapshot());
        QByteArray line = QJsonDocument(entry).toJson(QJsonDocument::Compact);
        line.append('\n');
        if (sequence_ >= MaximumEvents || line.size() > MaximumEventBytes ||
            bytes_ > MaximumBytes - line.size()) { good_ = false; return; }
        // Drain Qt's userspace buffer by phase so partial traces are visible.
        // There is no per-record fsync/FlushFileBuffers or QSaveFile commit.
        if (file_.write(line) != line.size() || !file_.flush()) { good_ = false; return; }
        ++sequence_;
        bytes_ += line.size();
    }
    bool close()
    {
        if (!enabled_) return true;
        if (file_.isOpen()) {
            if (!file_.flush()) good_ = false;
            file_.close();
        }
        return good_;
    }

private:
    static bool fail(QString* error)
    {
        if (error) *error = QStringLiteral("Fixture diagnostics require a new safe local .json or .jsonl file outside user data with an existing parent.");
        return false;
    }
    static QJsonObject cleanupSnapshot()
    {
        const auto source = ProjectMountStore::cleanupDiagnostics();
        QJsonObject result;
        for (const auto* name : {"pending", "active", "task_elapsed_ms", "stage_elapsed_ms", "progress_count",
                "completed_tasks", "failed_tasks", "waits_timed_out", "last_completed_task_ms"}) {
            const auto value = source.value(QLatin1String(name));
            if (value.isDouble()) result.insert(QLatin1String(name), value);
        }
        const QRegularExpression token(QStringLiteral("^[A-Za-z0-9_.-]{0,128}$"));
        for (const auto* name : {"operation", "stage", "last_error", "last_completed_operation", "last_completed_stage"}) {
            const auto value = source.value(QLatin1String(name));
            if (value.isString()) result.insert(QLatin1String(name), token.match(value.toString()).hasMatch()
                    ? value.toString() : QStringLiteral("unavailable"));
        }
        return result;
    }
    static constexpr int MaximumEvents = 128;
    static constexpr qint64 MaximumEventBytes = 4096;
    static constexpr qint64 MaximumBytes = 64 * 1024;
    QFile file_;
    QElapsedTimer clock_;
    QString mode_;
    int sequence_ = 0;
    qint64 bytes_ = 0;
    bool enabled_ = false;
    bool good_ = true;
};

class FixturePhase final
{
public:
    FixturePhase(FixtureDiagnostics& diagnostics, QString phase, bool cleanup = false)
        : diagnostics_(diagnostics), phase_(std::move(phase)), started_(diagnostics.elapsed()), cleanup_(cleanup)
    { diagnostics_.record(phase_, QStringLiteral("begin"), -1, cleanup_); }
    ~FixturePhase()
    {
        if (!completed_) diagnostics_.record(phase_, QStringLiteral("aborted"), diagnostics_.elapsed() - started_, cleanup_);
    }
    void complete(bool passed = true)
    {
        diagnostics_.record(phase_, passed ? QStringLiteral("pass") : QStringLiteral("fail"),
                            diagnostics_.elapsed() - started_, cleanup_);
        completed_ = true;
    }
private:
    FixtureDiagnostics& diagnostics_;
    QString phase_;
    qint64 started_;
    bool cleanup_;
    bool completed_ = false;
};

class VerificationCache final
{
public:
    explicit VerificationCache(FixtureDiagnostics& diagnostics) : diagnostics_(diagnostics)
    { directory_.setAutoRemove(false); }
    ~VerificationCache()
    {
        if (!finalized_ && directory_.isValid())
            diagnostics_.record(QStringLiteral("verify_cache"), QStringLiteral("preserved"), -1, true);
    }
    bool isValid() const { return directory_.isValid(); }
    QString path() const { return directory_.path(); }
    bool finish(QString* error)
    {
        FixturePhase wait(diagnostics_, QStringLiteral("verify_cleanup_wait"), true);
        const bool drained = ProjectMountStore::waitForCleanup(10000);
        wait.complete(drained);
        if (!drained) {
            diagnostics_.record(QStringLiteral("verify_cache"), QStringLiteral("preserved"), -1, true);
            finalized_ = true;
            if (error) *error = QStringLiteral("Fixture verification cache release did not finish; owned cache preserved.");
            return false;
        }
        FixturePhase remove(diagnostics_, QStringLiteral("verify_temp_directory_remove"), true);
        const bool removed = directory_.remove();
        remove.complete(removed);
        finalized_ = true;
        if (!removed && error) *error = QStringLiteral("Fixture verification cache removal did not finish; remaining owned cache preserved.");
        return removed;
    }
private:
    FixtureDiagnostics& diagnostics_;
    QTemporaryDir directory_;
    bool finalized_ = false;
};

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

QString Path(const QString& root, const QString& relative)
{
    return QDir(root).filePath(relative);
}

QString Sha(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QByteArray Encode(const QJsonObject& object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

bool Write(const QString& path, const QByteArray& bytes, QString* error)
{
    if (!ProjectAssetPromotion::validatePath(path, true, error)) return false;
    if (QFileInfo::exists(path) || !QDir().mkpath(QFileInfo(path).absolutePath()))
        return Fail(error, QStringLiteral("Fixture output already exists or its directory is unavailable."));
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return Fail(error, QStringLiteral("Cannot write fixture file %1: %2").arg(path, file.errorString()));
    return true;
}

bool FileHash(const QString& path, QString& sha256, qint64& size, QString* error)
{
    if (!ProjectAssetPromotion::validatePath(path, false, error)) return false;
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) ||
        file.size() < 0 || file.size() > MaximumUserFileBytes)
        return Fail(error, QStringLiteral("Fixture file is missing, unavailable or oversized: %1").arg(path));
    size = file.size();
    sha256 = LoadIo::HashFile(file, {}, QStringLiteral("installer-fixture-hash"));
    return (!sha256.isEmpty() && file.size() == size && file.pos() == size) ||
        Fail(error, QStringLiteral("Fixture file changed while being hashed: %1").arg(path));
}

bool OwnedPath(const QString& root, const QString& relative, QString& absolute, QString* error)
{
    if (relative.isEmpty() || relative.size() > 1024 || QDir::isAbsolutePath(relative) ||
        relative.contains('\\') || relative.contains(':') || relative.split('/').contains(QStringLiteral("..")))
        return Fail(error, QStringLiteral("Fixture manifest contains an unsafe relative path."));
    absolute = QDir::cleanPath(Path(root, relative));
    const QString prefix = root + '/';
#ifdef Q_OS_WIN
    if (!absolute.startsWith(prefix, Qt::CaseInsensitive))
#else
    if (!absolute.startsWith(prefix))
#endif
        return Fail(error, QStringLiteral("Fixture manifest path escaped its root."));
    return ProjectAssetPromotion::validatePath(absolute, false, error);
}

bool Inventory(const QString& root, QJsonArray& files, QString* error)
{
    QDirIterator iterator(root, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    QStringList paths;
    while (iterator.hasNext()) {
        const QString path = iterator.next();
        if (QDir(root).relativeFilePath(path) == ManifestName) continue;
        if (paths.size() >= MaximumFiles) return Fail(error, QStringLiteral("Fixture contains too many files."));
        paths.append(path);
    }
    paths.sort();
    for (const auto& path : paths) {
        QString digest;
        qint64 size = 0;
        if (!FileHash(path, digest, size, error)) return false;
        files.append(QJsonObject{{"path", QDir(root).relativeFilePath(path)},
            {"size_bytes", QString::number(size)}, {"sha256", digest}});
    }
    return true;
}

QJsonObject Artifact(const QString& id, const QString& path, const QByteArray& bytes,
                     const QJsonArray& shape, const QString& dtype)
{
    return {{"id", id}, {"path", path}, {"sha256", Sha(bytes)}, {"size_bytes", bytes.size()},
        {"shape", shape}, {"dtype", dtype}, {"media_type", "text/plain"}, {"required", true}};
}

bool CreateResult(const QString& directory, QString* error)
{
    const QByteArray matrix("11 14\n12 15\n13 16\n");
    const QByteArray index = QStringLiteral("NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=1\n"
        "dataset.0.id=state_eta\ndataset.0.artifact_id=state_eta\ndataset.0.dataset_type=water_surface_elevation\n"
        "dataset.0.timestep=2\ndataset.0.time_seconds=1\ndataset.0.rows=3\ndataset.0.columns=2\n"
        "dataset.0.orientation=x_rows_y_columns\ndataset.0.dtype=float64\ndataset.0.units=m\n"
        "dataset.0.horizontal_crs=LOCAL_METRES\ndataset.0.vertical_datum=MSL\ndataset.0.sha256=%2\n")
        .arg(RunId, Sha(matrix)).toUtf8();
    const QJsonObject manifest{{"schema_version", 1}, {"run_id", RunId}, {"build", QJsonObject{}},
        {"runtime", QJsonObject{}}, {"effective_config", QJsonObject{}},
        {"started_at_utc", "2026-11-05T00:00:00Z"}, {"finished_at_utc", "2026-11-05T00:00:01Z"},
        {"artifacts", QJsonArray{Artifact("state_eta", "results/eta.txt", matrix, {3, 2}, "float64-text-matrix"),
            Artifact("result_index", "results/index.v1", index, {1}, "result-index-v1")}},
        {"terminal_outcome", QJsonObject{{"status", "completed"}, {"code", "completed"}, {"exit_code", 0},
            {"message", "Synthetic installer lifecycle data fixture"}, {"details", QJsonArray{}}}}};
    return Write(Path(directory, "results/eta.txt"), matrix, error) &&
        Write(Path(directory, "results/index.v1"), index, error) &&
        Write(Path(directory, "run_manifest.json"), Encode(manifest), error);
}

bool VerifyGrid(const QString& path, QString* error)
{
    GridDataset grid;
    if (!grid.loadFile(path, error)) return false;
    if (grid.rows() != 2 || grid.cols() != 3 || !grid.isGeoreferenced() ||
        grid.xllCorner() != 10 || grid.yllCorner() != 20 || grid.cellSize() != 1)
        return Fail(error, QStringLiteral("Fixture grid dimensions or registration changed."));
    for (int row = 0; row < 2; ++row)
        for (int column = 0; column < 3; ++column)
            if (grid.value(row, column) != 1 + row * 3 + column)
                return Fail(error, QStringLiteral("Fixture grid numerical samples changed."));
    return true;
}

bool VerifyResult(const QString& directory, QString* error)
{
    ResultDataset results;
    results.setExpectedGridDims(2, 3);
    if (!results.loadRunPackage(directory, RunId, error)) return false;
    const auto frame = results.frame(QStringLiteral("state_eta"));
    const auto metadata = results.datasetMetadata(QStringLiteral("state_eta"));
    if (results.frameCount() != 1 || results.datasetCount() != 1 || !frame || !metadata ||
        frame->rows != 2 || frame->cols != 3 || frame->timestep != 2 || metadata->timeSeconds != 1)
        return Fail(error, QStringLiteral("Fixture result index or numerical frame changed."));
    for (int row = 0; row < 2; ++row)
        for (int column = 0; column < 3; ++column)
            if (frame->value(row, column) != 11 + row * 3 + column)
                return Fail(error, QStringLiteral("Fixture result numerical samples changed."));
    return true;
}

bool VerifyWorkspace(const WorkspaceDocument& workspace, QString* error)
{
    if (!workspace.validate(error)) return false;
    const auto* bathymetry = workspace.layer(QStringLiteral("bathymetry"));
    const auto* eta = workspace.layer(QStringLiteral("eta"));
    if (workspace.name() != QStringLiteral("Installer lifecycle fixture") || !bathymetry || !eta ||
        bathymetry->sourcePath != workspace.execution().bathymetryFile ||
        eta->sourcePath != workspace.execution().resultDirectory || eta->datasetId != QStringLiteral("state_eta") ||
        workspace.views().isEmpty() || workspace.views().front().resultSelection.datasetId != QStringLiteral("state_eta"))
        return Fail(error, QStringLiteral("Fixture workspace layers or selection changed."));
    return VerifyGrid(workspace.execution().bathymetryFile, error) && VerifyResult(workspace.execution().resultDirectory, error);
}

bool Create(const QString& root, FixtureDiagnostics& diagnostics, QString* error)
{
    FixturePhase create(diagnostics, QStringLiteral("create"));
    if (!ProjectAssetPromotion::validatePath(root, true, error)) return false;
    if (QFileInfo::exists(root) || !QFileInfo(QFileInfo(root).absolutePath()).isDir() || !QDir().mkdir(root))
        return Fail(error, QStringLiteral("Create requires a new fixture root with an existing parent."));
    const QByteArray terrain("ncols 3\nnrows 2\nxllcorner 10\nyllcorner 20\ncellsize 1\nNODATA_value -9999\n"
                             "-1 -2 -3\n-4 -5 -6\n");
    {
        FixturePhase phase(diagnostics, QStringLiteral("create_grid_and_result"));
        if (!Write(Path(root, GridPath), terrain, error) || !CreateResult(Path(root, ResultsPath), error)) return false;
        phase.complete();
    }
    WorkspaceDocument workspace;
    workspace.setName(QStringLiteral("Installer lifecycle fixture"));
    workspace.execution().bathymetryFile = Path(root, GridPath);
    workspace.execution().resultDirectory = Path(root, ResultsPath);
    if (!workspace.upsertLayer({"bathymetry", {}, WorkspaceLayerKind::Bathymetry, "Fixture bathymetry", Path(root, GridPath), {}}, error) ||
        !workspace.upsertLayer({"eta", {}, WorkspaceLayerKind::ResultField, "Fixture result", Path(root, ResultsPath), "state_eta"}, error) ||
        !workspace.setResultSelection(workspace.views().front().id, {"eta", "state_eta"}, error)) return false;
    for (const auto mode : {ProjectStorageMode::ExternalLinks, ProjectStorageMode::Hdf5EmbeddedAll}) {
        const QString destination = Path(root, mode == ProjectStorageMode::ExternalLinks ? ExternalProject : PortableProject);
        ProjectStoragePlan plan;
        const QString label = mode == ProjectStorageMode::ExternalLinks ? QStringLiteral("external") : QStringLiteral("hdf5");
        {
            FixturePhase phase(diagnostics, QStringLiteral("create_") + label + QStringLiteral("_prepare"));
            if (!ProjectStorage::prepare(workspace, {}, destination, mode, plan, error)) return false;
            phase.complete();
        }
        {
            FixturePhase phase(diagnostics, QStringLiteral("create_") + label + QStringLiteral("_write"));
            if (!ProjectStorage::write(plan, destination, error)) return false;
            phase.complete();
        }
    }
    std::unique_ptr<SolverRunStore> history;
    {
        FixturePhase phase(diagnostics, QStringLiteral("create_history_begin"));
        history = SolverRunStore::begin(root, HistoryId, workspace, {}, error);
        if (!history) return false;
        phase.complete();
    }
    ProjectStorageDocument staged;
    {
        FixturePhase phase(diagnostics, QStringLiteral("create_history_stage"), true);
        if (!history->stageSources(staged, error)) return false;
        phase.complete();
    }
    {
        FixturePhase phase(diagnostics, QStringLiteral("create_history_verify"));
        if (!VerifyWorkspace(staged.document, error)) return false;
        phase.complete();
    }
    {
        FixturePhase phase(diagnostics, QStringLiteral("create_history_log"));
        if (!history->appendLog(QStringLiteral("Synthetic installer lifecycle journal. No solver was loaded."), error)) return false;
        phase.complete();
    }
    {
        FixturePhase phase(diagnostics, QStringLiteral("create_history_finish"));
        if (!history->finish("cancelled", "installer_fixture", "Synthetic journal retained before solver execution.", 1, error)) return false;
        phase.complete();
    }
    {
        FixturePhase phase(diagnostics, QStringLiteral("create_cleanup_wait"), true);
        staged = {};
        history.reset();
        const bool drained = ProjectMountStore::waitForCleanup(10000);
        phase.complete(drained);
        if (!drained) return Fail(error, QStringLiteral("Fixture cache release did not finish."));
    }
    QJsonArray files;
    {
        FixturePhase phase(diagnostics, QStringLiteral("create_inventory"));
        if (!Inventory(root, files, error)) return false;
        phase.complete();
    }
    const QJsonObject manifest{{"schema_version", 1}, {"format", "nsktsh-installer-lifecycle-fixture"}, {"files", files},
        {"projects", QJsonArray{QJsonObject{{"path", ExternalProject}, {"mode", "external_links"}},
            QJsonObject{{"path", PortableProject}, {"mode", "hdf5_embedded_all"}}}},
        {"result_package", QJsonObject{{"directory", ResultsPath}, {"run_id", RunId}}},
        {"history", QJsonObject{{"directory", HistoryPath}, {"status", "cancelled"}, {"code", "installer_fixture"}}}};
    FixturePhase manifestPhase(diagnostics, QStringLiteral("create_manifest"));
    const bool written = Write(Path(root, ManifestName), Encode(manifest), error);
    manifestPhase.complete(written);
    create.complete(written);
    return written;
}

bool Verify(const QString& root, FixtureDiagnostics& diagnostics, QString* error)
{
    FixturePhase verify(diagnostics, QStringLiteral("verify"));
    if (!ProjectAssetPromotion::validatePath(root, false, error) || !QFileInfo(root).isDir())
        return Fail(error, QStringLiteral("Fixture verification root is unavailable."));
    FixturePhase manifestPhase(diagnostics, QStringLiteral("verify_manifest"));
    QFile manifestFile(Path(root, ManifestName));
    if (!ProjectAssetPromotion::validatePath(manifestFile.fileName(), false, error) ||
        !manifestFile.open(QIODevice::ReadOnly) || manifestFile.size() > 1024 * 1024)
        return Fail(error, QStringLiteral("Fixture manifest is unavailable or oversized."));
    QJsonParseError parseError;
    const auto parsed = QJsonDocument::fromJson(manifestFile.readAll(), &parseError);
    const auto manifest = parsed.object();
    const auto files = manifest.value("files").toArray();
    if (parseError.error != QJsonParseError::NoError || !parsed.isObject() ||
        manifest.value("schema_version") != QJsonValue(1) ||
        manifest.value("format") != QJsonValue("nsktsh-installer-lifecycle-fixture") || files.isEmpty() || files.size() > MaximumFiles)
        return Fail(error, QStringLiteral("Fixture manifest is invalid."));
    const QJsonArray expectedProjects{QJsonObject{{"path", ExternalProject}, {"mode", "external_links"}},
        QJsonObject{{"path", PortableProject}, {"mode", "hdf5_embedded_all"}}};
    if (manifest.value("projects").toArray() != expectedProjects ||
        manifest.value("result_package").toObject() != QJsonObject{{"directory", ResultsPath}, {"run_id", RunId}} ||
        manifest.value("history").toObject() != QJsonObject{{"directory", HistoryPath}, {"status", "cancelled"}, {"code", "installer_fixture"}})
        return Fail(error, QStringLiteral("Fixture manifest project or history identity changed."));
    manifestPhase.complete();
    FixturePhase inventoryPhase(diagnostics, QStringLiteral("verify_inventory"));
    QSet<QString> supplied;
    for (const auto& value : files) {
        const auto entry = value.toObject();
        const QString relative = entry.value("path").toString();
        QString path;
        QString digest;
        qint64 size = 0;
        if (supplied.contains(relative) || !OwnedPath(root, relative, path, error) || !FileHash(path, digest, size, error))
            return Fail(error, QStringLiteral("Fixture manifest file is duplicated, unsafe or unavailable."));
        if (entry.value("size_bytes").toString() != QString::number(size) || entry.value("sha256").toString() != digest)
            return Fail(error, QStringLiteral("Preserved user data changed: %1").arg(relative));
        supplied.insert(relative);
    }
    QJsonArray actual;
    if (!Inventory(root, actual, error) || actual != files)
        return Fail(error, QStringLiteral("Fixture file inventory changed."));
    inventoryPhase.complete();
    VerificationCache cache(diagnostics);
    if (!cache.isValid()) return Fail(error, QStringLiteral("Fixture verification cache is unavailable."));
    // Destroy every document/lease before the bounded drain. A failed drain
    // preserves this new private directory instead of racing the cleanup worker
    // through QTemporaryDir's implicit recursive destructor.
    const bool verified = [&] {
        for (const auto& relative : {ExternalProject, PortableProject}) {
            const QString label = relative == ExternalProject ? QStringLiteral("external") : QStringLiteral("hdf5");
            {
                FixturePhase phase(diagnostics, QStringLiteral("verify_") + label + QStringLiteral("_read"), true);
                ProjectStorageDocument project;
                if (!ProjectStorage::read(Path(root, relative), project, error, {}, cache.path()) ||
                    project.mode != (relative == ExternalProject ? ProjectStorageMode::ExternalLinks : ProjectStorageMode::Hdf5EmbeddedAll) ||
                    !VerifyWorkspace(project.document, error)) return false;
                const auto& execution = project.document.execution();
                if (relative == PortableProject) {
                    if (project.assetDirectory.isEmpty() || !execution.bathymetryFile.startsWith(project.assetDirectory + '/') ||
                        !execution.resultDirectory.startsWith(project.assetDirectory + '/'))
                        return Fail(error, QStringLiteral("Portable fixture dependencies are not contained in its admitted workspace."));
                } else if (!ProjectStorage::sameFilePath(execution.bathymetryFile, Path(root, GridPath)) ||
                           !ProjectStorage::sameFilePath(execution.resultDirectory, Path(root, ResultsPath))) {
                    return Fail(error, QStringLiteral("External fixture references no longer point to their original user files."));
                }
                phase.complete();
            }
            diagnostics.record(QStringLiteral("verify_") + label + QStringLiteral("_release"), QStringLiteral("observed"), -1, true);
        }
        const QString journal = Path(root, HistoryPath);
        {
            FixturePhase phase(diagnostics, QStringLiteral("verify_history_summary"));
            const auto history = SolverRunStore::readSummary(journal);
            if (!history.valid || history.runId != HistoryId || history.status != QStringLiteral("cancelled") ||
                history.code != QStringLiteral("installer_fixture") || !history.inputsAvailable || history.needsRecovery)
                return Fail(error, QStringLiteral("Durable fixture history was not admitted: %1").arg(history.error));
            phase.complete();
        }
        ProjectStorageDocument restored;
        {
            FixturePhase phase(diagnostics, QStringLiteral("verify_history_restore"), true);
            if (!SolverRunStore::restoreInputs(journal, restored, error) || !VerifyWorkspace(restored.document, error)) return false;
            phase.complete();
        }
        {
            FixturePhase phase(diagnostics, QStringLiteral("verify_catalog"));
            const auto catalog = RunCatalog::scan(root);
            bool discovered = false;
            for (const auto& entry : catalog)
                if (entry.selectionKey() == QStringLiteral("dll:") + HistoryId && entry.state == RunCatalogState::Cancelled)
                    discovered = true;
            if (!discovered) return Fail(error, QStringLiteral("Normal history discovery did not find the fixture journal."));
            phase.complete();
        }
        restored = {};
        diagnostics.record(QStringLiteral("verify_history_release"), QStringLiteral("observed"), -1, true);
        return true;
    }();
    QString cleanupError;
    const bool cleaned = cache.finish(&cleanupError);
    if (!cleaned && error) *error = error->isEmpty() ? cleanupError : *error + QStringLiteral("; ") + cleanupError;
    verify.complete(verified && cleaned);
    return verified && cleaned;
}

} // namespace

int main(int argc, char* argv[])
{
    FixtureDiagnostics diagnostics;
    auto application = std::make_unique<QCoreApplication>(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("PostGS"));
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiInstallerLifecycleFixture"));
    QTextStream output(stdout);
    QTextStream errors(stderr);
    const auto arguments = application->arguments();
    if ((arguments.size() != 3 && arguments.size() != 5) ||
        (arguments[1] != QStringLiteral("--create") && arguments[1] != QStringLiteral("--verify")) ||
        !QFileInfo(arguments[2]).isAbsolute() ||
        (arguments.size() == 5 && (arguments[3] != QStringLiteral("--diagnostics") || !QFileInfo(arguments[4]).isAbsolute()))) {
        errors << "Usage: TsunamiUiInstallerLifecycleFixture --create|--verify ABSOLUTE_ROOT [--diagnostics ABSOLUTE_PATH]\n";
        return 64;
    }
    const QString root = QDir::fromNativeSeparators(QDir::cleanPath(arguments[2]));
    const bool create = arguments[1] == QStringLiteral("--create");
    QString error;
    if (!diagnostics.open(arguments.size() == 5 ? arguments[4] : QString(), root, create, &error)) {
        errors << "INSTALLER_LIFECYCLE_FIXTURE status=FAIL " << error << '\n';
        return 2;
    }
    int exitCode = 0;
    try {
        if ((create && !Create(root, diagnostics, &error)) || !Verify(root, diagnostics, &error)) exitCode = 2;
    } catch (...) {
        error = QStringLiteral("unexpected exception");
        exitCode = 2;
    }
    if (!diagnostics.good()) { error = QStringLiteral("Fixture diagnostics could not be completed within their output bound."); exitCode = 2; }
    if (exitCode != 0) { errors << "INSTALLER_LIFECYCLE_FIXTURE status=FAIL " << error << '\n'; errors.flush(); }

    // The cleanup queue's Qt post routine joins its worker. Keep the trace
    // alive across that destructor so a timeout identifies teardown as well.
    const qint64 teardownStarted = diagnostics.elapsed();
    diagnostics.record(QStringLiteral("application_teardown"), QStringLiteral("begin"), -1, true);
    application.reset();
    diagnostics.record(QStringLiteral("application_teardown"), QStringLiteral("pass"), diagnostics.elapsed() - teardownStarted, true);
    diagnostics.record(QStringLiteral("process_body"), exitCode == 0 ? QStringLiteral("pass") : QStringLiteral("fail"));
    if (!diagnostics.close()) {
        if (exitCode == 0) errors << "INSTALLER_LIFECYCLE_FIXTURE status=FAIL Fixture diagnostics could not be completed within their output bound.\n";
        return 2;
    }
    if (exitCode != 0) return exitCode;
    output << "INSTALLER_LIFECYCLE_FIXTURE status=PASS mode=" << (create ? "create" : "verify")
           << " projects=2 grid_samples=6 result_samples=6 history=cancelled\n";
    return 0;
}
