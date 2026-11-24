#include "model/ProjectArchive.h"
#include "model/Hdf5ProjectArchive.h"
#include "model/ProjectMountLease.h"
#include "model/ResultDataset.h"
#include "model/ScenarioDocument.h"
#include "model/WorkspaceDocument.h"
#include "io/AsyncGridLoader.h"
#include "io/AsyncPackageLoader.h"
#include "io/AsyncDomainPreparation.h"
#include "ui/AnalysisExport.h"
#include "NativeResultFixture.h"

#include <QCryptographicHash>
#include <QDirIterator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace {
const QByteArray Terrain("ncols 4\nnrows 4\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n"
                         "-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n");
QString Path(const QString& directory, const QString& name) { return QDir(directory).filePath(name); }
bool Write(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray Read(const QString& path) { QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
QString Sha(const QByteArray& bytes) { return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
ProjectArchiveFile File(const QString& path, const QByteArray& bytes)
{ ProjectArchiveFile file; file.archivePath = path; file.bytes = bytes; file.inMemory = true; return file; }
void Codecs()
{ QTest::addColumn<bool>("hdf5"); QTest::newRow("ZIP") << false; QTest::newRow("HDF5") << true; }
QJsonObject Scenario(const QString& terrain)
{
    auto configuration = ScenarioDocument::newCoastalConfiguration();
    configuration.insert("inputs", QJsonArray{QJsonObject{{"role", "bathymetry"}, {"path", terrain}, {"sha256", Sha(Terrain)}}});
    return configuration;
}
QList<ProjectArchiveFile> Sources()
{ return {File("terrain.asc", Terrain), File("scenario.json", QJsonDocument(Scenario("terrain.asc")).toJson())}; }
QJsonObject Artifact(const QString& id, const QString& path, const QByteArray& bytes,
                     const QJsonArray& shape, const QString& dtype)
{
    return {{"id", id}, {"path", path}, {"media_type", "text/plain"}, {"dtype", dtype},
        {"shape", shape}, {"size_bytes", bytes.size()}, {"sha256", Sha(bytes)}, {"required", true}};
}
QList<ProjectArchiveFile> RasterPackage()
{
    const QByteArray matrix("1 2\n3 4\n");
    const QByteArray index = QStringLiteral("NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=mount-consumer\ndataset_count=1\n"
        "dataset.0.id=state_eta\ndataset.0.artifact_id=state_eta\ndataset.0.dataset_type=water_surface_elevation\n"
        "dataset.0.timestep=1\ndataset.0.time_seconds=0.5\ndataset.0.rows=2\ndataset.0.columns=2\n"
        "dataset.0.orientation=x_rows_y_columns\ndataset.0.dtype=float64\ndataset.0.units=m\n"
        "dataset.0.horizontal_crs=cartesian\ndataset.0.vertical_datum=MSL\ndataset.0.sha256=%1\n").arg(Sha(matrix)).toUtf8();
    const QJsonObject manifest{{"schema_version", 1}, {"run_id", "mount-consumer"}, {"build", QJsonObject{}},
        {"runtime", QJsonObject{}}, {"effective_config", QJsonObject{}}, {"started_at_utc", "2026-10-29T00:00:00Z"},
        {"finished_at_utc", "2026-10-29T00:00:01Z"}, {"artifacts", QJsonArray{
            Artifact("state_eta", "results/eta.txt", matrix, {2, 2}, "float64-text-matrix"),
            Artifact("result_index", "results/index.v1", index, {1}, "result-index-v1")}},
        {"terminal_outcome", QJsonObject{{"status", "completed"}, {"code", "completed"}, {"message", "fixture"},
            {"exit_code", 0}, {"details", QJsonArray{}}}}};
    return {File("run/run_manifest.json", QJsonDocument(manifest).toJson()),
        File("run/results/index.v1", index), File("run/results/eta.txt", matrix)};
}
bool Mount(const QString& directory, const QString& name, bool hdf5,
           const QList<ProjectArchiveFile>& files, ProjectArchiveContents& output, QString* error)
{
    WorkspaceDocument document;
    const QString archive = Path(directory, name + (hdf5 ? ".hdf5.tsunamiproj" : ".zip.tsunamiproj"));
    const QByteArray workspace = document.encode(error);
    if (workspace.isEmpty()) return false;
    const bool written = hdf5 ? Hdf5ProjectArchive::write(archive, workspace, "embedded_all", files, error)
                             : ProjectArchive::write(archive, workspace, "embedded_all", files, error);
    if (!written) return false;
    return hdf5 ? Hdf5ProjectArchive::read(archive, output, error, {}, Path(directory, "cache"))
                : ProjectArchive::read(archive, output, error, {}, Path(directory, "cache"));
}
bool Retired(const QString& directory)
{ return ProjectMountStore::waitForCleanup(10000) && !QFileInfo::exists(directory); }
}

class ProjectMountConsumerTests final : public QObject
{
    Q_OBJECT
private slots:
    void gridThreadRetainsBeforeItStarts_data() { Codecs(); }
    void gridThreadRetainsBeforeItStarts();
    void packageAndFrameSurviveTheirOriginalOwner_data() { Codecs(); }
    void packageAndFrameSurviveTheirOriginalOwner();
    void nativeLazyReadsRetainThePackage_data() { Codecs(); }
    void nativeLazyReadsRetainThePackage();
    void domainThreadRetainsBeforeItStarts_data() { Codecs(); }
    void domainThreadRetainsBeforeItStarts();
    void scenarioKeepsItsSourceAndFailedOperations_data() { Codecs(); }
    void scenarioKeepsItsSourceAndFailedOperations();
    void scenarioRetainsRegisteredReferencesOnly_data() { Codecs(); }
    void scenarioRetainsRegisteredReferencesOnly();
    void scenarioExternalSavePromotesItsInputs_data() { Codecs(); }
    void scenarioExternalSavePromotesItsInputs();
    void durableExportRejectsPrivateWorkspace_data() { Codecs(); }
    void durableExportRejectsPrivateWorkspace();
};

void ProjectMountConsumerTests::gridThreadRetainsBeforeItStarts()
{
    QFETCH(bool, hdf5); QTemporaryDir temporary; QString error;
    ProjectArchiveContents opened; QVERIFY2(Mount(temporary.path(), "grid", hdf5, Sources(), opened, &error), qPrintable(error));
    const QString root = opened.directory;
    GridDataset grid;
    auto worker = std::make_unique<AsyncGridLoader>(&grid, Path(root, "terrain.asc"), AsyncGridLoader::ASC);
    opened.mountLease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(root));
    QSignalSpy finished(worker.get(), &AsyncGridLoader::loadFinished);
    worker->start(); QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000);
    QVERIFY2(finished.front().front().toBool(), qPrintable(worker->errorString()));
    QCOMPARE(grid.rows(), 4); QCOMPARE(grid.value(0, 0), 4.0);
    worker.reset(); QVERIFY(Retired(root)); QCOMPARE(grid.value(0, 0), 4.0);
}

void ProjectMountConsumerTests::packageAndFrameSurviveTheirOriginalOwner()
{
    QFETCH(bool, hdf5); QTemporaryDir temporary; QString error;
    ProjectArchiveContents opened; QVERIFY2(Mount(temporary.path(), "result", hdf5, RasterPackage(), opened, &error), qPrintable(error));
    const QString root = opened.directory;
    auto worker = std::make_unique<AsyncPackageLoader>(Path(root, "run"), "mount-consumer", 0, 0);
    opened.mountLease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(root));
    QSignalSpy loaded(worker.get(), &AsyncPackageLoader::loadFinished);
    worker->start(); QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), qsizetype{1}, 10000);
    QVERIFY2(loaded.front().front().toBool(), qPrintable(loaded.front().at(1).toString()));
    ResultDataset model; QVERIFY2(worker->adoptInto(model, &error), qPrintable(error)); worker.reset();
    QVERIFY(!model.sourceLifetime().empty());
    auto request = model.frameReadRequest("state_eta"); QVERIFY(request); QVERIFY(!request->sourceLifetime.empty());
    model.clear();
    QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(root));
    // At this point neither the package model nor a frame worker is alive.
    // The immutable request alone must keep the backing file readable.
    const auto requestFrame = ResultDataset::readFrame(*request);
    QVERIFY(requestFrame); QCOMPARE(requestFrame->value(0, 0), 1.0);
    auto frameWorker = std::make_unique<AsyncResultFrameLoader>(*request);
    request.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(root));
    QSignalSpy frameLoaded(frameWorker.get(), &AsyncResultFrameLoader::loadFinished);
    frameWorker->start(); QTRY_COMPARE_WITH_TIMEOUT(frameLoaded.size(), qsizetype{1}, 10000);
    QVERIFY2(frameLoaded.front().front().toBool(), qPrintable(frameLoaded.front().at(1).toString()));
    auto numericFrame = frameWorker->loadedFrame(); QVERIFY(numericFrame); QCOMPARE(numericFrame->value(0, 0), 1.0);
    frameWorker.reset(); QVERIFY(Retired(root)); QCOMPARE(numericFrame->value(0, 0), 1.0);
}

void ProjectMountConsumerTests::nativeLazyReadsRetainThePackage()
{
    QFETCH(bool, hdf5); QTemporaryDir temporary; QString error;
    const QString source = Path(temporary.path(), "native");
    QVERIFY2(NativeFixture::Package(source, true, 3, &error), qPrintable(error));
    QList<ProjectArchiveFile> files;
    QDirIterator iterator(source, QDir::Files, QDirIterator::Subdirectories);
    while (iterator.hasNext()) { const QString path = iterator.next(); files.append(File("run/" + QDir(source).relativeFilePath(path), Read(path))); }
    ProjectArchiveContents opened; QVERIFY2(Mount(temporary.path(), "native-project", hdf5, files, opened, &error), qPrintable(error));
    const QString root = opened.directory;
    const auto manifest = TerminalRunManifest::load(Path(root, "run"), "native-fixture"); QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    std::shared_ptr<const NativeResultIndex> index;
    QVERIFY2(NativeResultIndex::load(manifest, index, &error), qPrintable(error)); QVERIFY(index);
    opened.mountLease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(root));
    NativeGeometryData geometry; std::vector<double> field;
    QVERIFY2(index->readGeometry(1, geometry, &error), qPrintable(error));
    QVERIFY2(index->readField(2, field, &error), qPrintable(error)); QVERIFY(!field.empty());
    index.reset(); QVERIFY(Retired(root)); QVERIFY(!geometry.xy.empty()); QVERIFY(!field.empty());
}

void ProjectMountConsumerTests::domainThreadRetainsBeforeItStarts()
{
    QFETCH(bool, hdf5); QTemporaryDir temporary; QString error;
    ProjectArchiveContents opened; QVERIFY2(Mount(temporary.path(), "domain", hdf5, Sources(), opened, &error), qPrintable(error));
    const QString root = opened.directory;
    LocalDomainPreparationOptions options;
    options.inputPath = Path(root, "terrain.asc"); options.outputDirectory = Path(temporary.path(), "prepared");
    options.horizontalCrs = "LOCAL_METRES"; options.verticalDatum = "MSL";
    auto worker = std::make_unique<AsyncDomainPreparation>(options);
    opened.mountLease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(root));
    QSignalSpy finished(worker.get(), &QThread::finished);
    worker->start(); QTRY_COMPARE_WITH_TIMEOUT(finished.size(), qsizetype{1}, 10000); worker->wait();
    QVERIFY2(worker->succeeded(), qPrintable(worker->errorString())); QVERIFY(QFileInfo::exists(worker->manifestPath()));
    worker.reset(); QVERIFY(Retired(root));
}

void ProjectMountConsumerTests::scenarioKeepsItsSourceAndFailedOperations()
{
    QFETCH(bool, hdf5); QTemporaryDir temporary; QString error;
    ProjectArchiveContents opened; QVERIFY2(Mount(temporary.path(), "scenario", hdf5, Sources(), opened, &error), qPrintable(error));
    const QString root = opened.directory;
    ScenarioDocument scenario; QVERIFY2(scenario.load(Path(root, "scenario.json"), &error), qPrintable(error));
    const auto configuration = scenario.configuration(); const QString source = scenario.filePath();
    opened.mountLease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(root));
    QVERIFY(!scenario.load(Path(temporary.path(), "missing.json"), &error));
    QVERIFY(!scenario.save(Path(temporary.path(), "absent-parent/scenario.json"), &error));
    QCOMPARE(scenario.configuration(), configuration); QCOMPARE(scenario.filePath(), source);
    QVERIFY(!scenario.sourceLifetime().empty());
    QVERIFY(scenario.setValue("time.steps", 3, &error));
    const auto edited = scenario.configuration();
    const QByteArray original = Read(source);
    QVERIFY(!original.isEmpty());
    bool cancelled = false;
    const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (progress.phase == QStringLiteral("scenario_write") && progress.bytesCompleted > 0) cancelled = true;
    }};
    QVERIFY(!scenario.save(source, &error, control));
    QVERIFY(cancelled); QVERIFY(error.contains("cancel", Qt::CaseInsensitive));
    QCOMPARE(Read(source), original);
    QCOMPARE(scenario.configuration(), edited);
    QCOMPARE(scenario.filePath(), source);
    QVERIFY(scenario.isDirty()); QVERIFY(!scenario.sourceLifetime().empty());
    QVERIFY2(scenario.save(source, &error), qPrintable(error));
    QVERIFY(Read(source) != original); QVERIFY(!scenario.isDirty());
    auto captured = scenario.sourceLifetime(); scenario = ScenarioDocument{};
    QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(root));
    captured.clear(); QVERIFY(Retired(root));
}

void ProjectMountConsumerTests::scenarioRetainsRegisteredReferencesOnly()
{
    QFETCH(bool, hdf5); QTemporaryDir temporary; QString error;
    ProjectArchiveContents registered, unrelated;
    QVERIFY2(Mount(temporary.path(), "registered", hdf5, Sources(), registered, &error), qPrintable(error));
    QVERIFY2(Mount(temporary.path(), "unrelated", hdf5, Sources(), unrelated, &error), qPrintable(error));
    const QString owned = registered.directory, ignored = unrelated.directory;
    auto configuration = Scenario(Path(owned, "terrain.asc"));
    configuration.insert("extensions", QJsonObject{{"arbitrary_path", Path(ignored, "terrain.asc")}});
    const QString external = Path(temporary.path(), "outside.json");
    QVERIFY(Write(external, QJsonDocument(configuration).toJson()));
    ScenarioDocument scenario; QVERIFY2(scenario.load(external, &error), qPrintable(error));
    registered.mountLease.reset(); unrelated.mountLease.reset();
    QVERIFY(Retired(ignored)); QVERIFY(QFileInfo::exists(owned));
    scenario = ScenarioDocument{}; QVERIFY(Retired(owned));
}

void ProjectMountConsumerTests::scenarioExternalSavePromotesItsInputs()
{
    QFETCH(bool, hdf5); QTemporaryDir temporary; QString error;
    ProjectArchiveContents opened; QVERIFY2(Mount(temporary.path(), "promotion", hdf5, Sources(), opened, &error), qPrintable(error));
    const QString root = opened.directory;
    ScenarioDocument scenario; QVERIFY2(scenario.load(Path(root, "scenario.json"), &error), qPrintable(error));
    const QString saved = Path(temporary.path(), "saved.json");
    QVERIFY2(scenario.save(saved, &error), qPrintable(error));
    opened.mountLease.reset(); scenario = ScenarioDocument{}; QVERIFY(Retired(root));
    ScenarioDocument reopened; QVERIFY2(reopened.load(saved, &error), qPrintable(error));
    const auto resolved = ScenarioDocument::resolveInputPaths(reopened.configuration(), QFileInfo(saved).absolutePath());
    const QString durable = resolved.value("inputs").toArray().first().toObject().value("path").toString();
    QVERIFY(!QDir::cleanPath(durable).startsWith(QDir::cleanPath(root) + '/'));
    QCOMPARE(Read(durable), Terrain);
}

void ProjectMountConsumerTests::durableExportRejectsPrivateWorkspace()
{
    QFETCH(bool, hdf5); QTemporaryDir temporary; QString error;
    ProjectArchiveContents opened;
    QVERIFY2(Mount(temporary.path(), "export", hdf5, Sources(), opened, &error), qPrintable(error));
    const QString root = opened.directory;
    const QString inside = Path(root, "curves.csv");
    const QString outside = Path(temporary.path(), "curves.csv");
    const QVector<AnalysisCurve> curves{{QStringLiteral("fixture"), {QPointF(0.0, 1.0)}}};
    QVERIFY(!AnalysisExport::writeGraphCsv(inside, curves, "x", "m", {}, &error));
    QVERIFY(error.contains("temporary workspace"));
    QVERIFY(!QFileInfo::exists(inside));
    QVERIFY2(AnalysisExport::writeGraphCsv(outside, curves, "x", "m", {}, &error), qPrintable(error));
    opened.mountLease.reset();
    QVERIFY(Retired(root));
    QVERIFY(Read(outside).contains("fixture"));
}

QTEST_GUILESS_MAIN(ProjectMountConsumerTests)
#include "ProjectMountConsumerTests.moc"
