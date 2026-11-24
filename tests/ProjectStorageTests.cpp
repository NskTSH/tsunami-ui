#include "model/ProjectStorage.h"
#include "model/Hdf5ProjectArchive.h"
#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "model/ScenarioDocument.h"
#include "model/TerminalRunManifest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString Sha(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool ResultPackage(const QString& path)
{
    const QByteArray field("1 2\n3 4\n");
    if (!Write(QDir(path).filePath("results/eta.txt"), field)) return false;
    const QJsonObject artifact{{"id", "state_eta"}, {"path", "results/eta.txt"},
        {"media_type", "text/plain"}, {"dtype", "float64-text-matrix"}, {"required", true},
        {"shape", QJsonArray{2, 2}}, {"size_bytes", field.size()}, {"sha256", Sha(field)}};
    const QJsonObject manifest{{"schema_version", 1}, {"run_id", "storage-fixture"},
        {"artifacts", QJsonArray{artifact}}, {"build", QJsonObject{}}, {"runtime", QJsonObject{}},
        {"effective_config", QJsonObject{}}, {"started_at_utc", "2026-10-28T00:00:00Z"},
        {"finished_at_utc", "2026-10-28T00:00:01Z"},
        {"terminal_outcome", QJsonObject{{"status", "completed"}, {"code", "completed"},
            {"exit_code", 0}, {"message", "fixture"}, {"details", QJsonArray{}}}}};
    return Write(QDir(path).filePath("run_manifest.json"), QJsonDocument(manifest).toJson());
}

WorkspaceDocument Document(const QString& bathymetry, const QString& results = {})
{
    WorkspaceDocument document;
    document.execution().parameterFile = QFileInfo(bathymetry).absoluteDir().filePath("missing-original.par");
    document.execution().bathymetryFile = bathymetry;
    document.execution().resultDirectory = results;
    document.upsertLayer({"bathymetry", {}, WorkspaceLayerKind::Bathymetry, "Bathymetry", bathymetry, {}});
    if (!results.isEmpty()) document.upsertLayer({"eta", {}, WorkspaceLayerKind::ResultField, "Eta", results, "state_eta"});
    return document;
}

const ProjectArchiveFile* EntryForSource(const ProjectStoragePlan& plan, const QString& source)
{
    for (const auto& entry : plan.files)
        if (!entry.sourcePath.isEmpty() && ProjectStorage::sameFilePath(entry.sourcePath, source)) return &entry;
    return nullptr;
}

struct ManifestSource
{
    WorkspaceDocument document;
    QString path;
    QString dependencyPath;
    QByteArray original;
    QByteArray replacement;
};

bool ManifestFixture(const QString& root, bool prepared, ManifestSource& fixture, QString* error)
{
    const QString source = QDir(root).filePath("source.asc");
    const QByteArray grid("ncols 4\nnrows 4\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n"
        "-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n");
    if (!Write(source, grid)) return false;
    if (prepared) {
        LocalDomainPreparationOptions options;
        options.inputPath = source;
        options.outputDirectory = QDir(root).filePath("prepared");
        options.horizontalCrs = "LOCAL_METRES"; options.verticalDatum = "MSL";
        if (!LocalDomainPreparation::prepare(options, &fixture.path, error)) return false;
        const auto admitted = PreparedDomain::load(fixture.path, error);
        if (!admitted) return false;
        fixture.dependencyPath = admitted->gridPath;
        fixture.original = Read(fixture.path);
        auto alternate = QJsonDocument::fromJson(fixture.original).object();
        auto historical = alternate.value("source").toObject();
        historical.insert("path", QDir(root).filePath("edited.asc"));
        alternate.insert("source", historical);
        fixture.replacement = QJsonDocument(alternate).toJson(QJsonDocument::Compact);
        if (fixture.replacement.size() != fixture.original.size() || !Write(fixture.path, fixture.replacement) ||
            !PreparedDomain::load(fixture.path, error) || !Write(fixture.path, fixture.original)) return false;
        auto configuration = ScenarioDocument::newCoastalConfiguration();
        configuration.insert("inputs", QJsonArray{QJsonObject{{"role", "prepared_domain"},
            {"path", fixture.path}, {"sha256", Sha(fixture.original)}}});
        const QString canonical = QDir(root).filePath("scenario.json");
        if (!Write(canonical, QJsonDocument(configuration).toJson())) return false;
        fixture.document = Document(fixture.dependencyPath);
        auto profile = fixture.document.runProfile();
        profile.inputMode = RunInputMode::CanonicalConfig;
        profile.canonicalConfigPath = canonical;
        return fixture.document.setRunProfile(profile, error);
    }
    const QString package = QDir(root).filePath("result-package");
    if (!ResultPackage(package)) return false;
    fixture.path = QDir(package).filePath("run_manifest.json");
    fixture.dependencyPath = QDir(package).filePath("results/eta.txt");
    auto manifest = QJsonDocument::fromJson(Read(fixture.path)).object();
    manifest.insert("build", QJsonObject{{"note", "A"}});
    fixture.original = QJsonDocument(manifest).toJson();
    manifest.insert("build", QJsonObject{{"note", "B"}});
    fixture.replacement = QJsonDocument(manifest).toJson();
    if (fixture.replacement.size() != fixture.original.size() || !Write(fixture.path, fixture.replacement)) return false;
    const auto alternate = TerminalRunManifest::load(package, "storage-fixture");
    if (!alternate.isValid() || !alternate.succeeded() || !Write(fixture.path, fixture.original)) return false;
    fixture.document = Document(source, package);
    return true;
}
}

class ProjectStorageTests : public QObject
{
    Q_OBJECT
private slots:
    void externalReferencesMoveWithTheProjectDirectory();
    void embeddedAndMixedRoundTripWithoutOriginalInputs_data();
    void embeddedAndMixedRoundTripWithoutOriginalInputs();
    void canonicalPreparedClosurePreservesBytesAndBindings_data();
    void canonicalPreparedClosurePreservesBytesAndBindings();
    void standaloneDatumReportIsIncludedWithoutAnInputAlias_data();
    void standaloneDatumReportIsIncludedWithoutAnInputAlias();
    void wrongHashAndMissingInputsPreserveThePreviousPlan();
    void cancellationPreservesThePlanAndDestination();
    void growingInputIsRejectedAfterItsInitiallyAdmittedSize();
    void invalidArchiveWorkspaceDoesNotLeaveAPublishedMount_data();
    void invalidArchiveWorkspaceDoesNotLeaveAPublishedMount();
    void embeddedToolchainReferencesAreRejected_data();
    void embeddedToolchainReferencesAreRejected();
    void changedDestinationDuringPublicationIsPreserved_data();
    void changedDestinationDuringPublicationIsPreserved();
    void sameSizeEditsCannotPassRevisionChecks();
    void revisionHashingIsBoundedAndCancellable();
    void changedManifestDuringCollectionPreservesThePlan_data();
    void changedManifestDuringCollectionPreservesThePlan();
    void bufferedAlternateResultManifestCannotPassAfterRestore();
    void changedManifestAfterPreparePreservesTheDestination_data();
    void changedManifestAfterPreparePreservesTheDestination();
    void preparedManifestKeepsTheCanonicalExpectedHash();
    void manyResultManifestsRetainReferencesWithoutTheirPayloads();
    void privateProjectDestinationIsRejected();
    void guardedSaveSupportsLongUnicodePaths_data();
    void guardedSaveSupportsLongUnicodePaths();
};

void ProjectStorageTests::changedDestinationDuringPublicationIsPreserved_data()
{
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("cancel");
    for (const auto mode : {ProjectStorageMode::ExternalLinks, ProjectStorageMode::EmbeddedAll, ProjectStorageMode::Hdf5EmbeddedAll}) {
        QTest::newRow(qPrintable(QStringLiteral("%1-external-change").arg(static_cast<int>(mode)))) << static_cast<int>(mode) << false;
        QTest::newRow(qPrintable(QStringLiteral("%1-late-cancel").arg(static_cast<int>(mode)))) << static_cast<int>(mode) << true;
    }
}

void ProjectStorageTests::changedDestinationDuringPublicationIsPreserved()
{
    QFETCH(int, mode);
    QFETCH(bool, cancel);
    QTemporaryDir root;
    const QString path = root.filePath("protected.tsunamiproj");
    WorkspaceDocument original;
    original.setName("Original workspace");
    ProjectStoragePlan initial;
    QString error;
    const auto storageMode = static_cast<ProjectStorageMode>(mode);
    QVERIFY(ProjectStorage::prepare(original, {}, path, storageMode, initial, &error));
    QVERIFY(ProjectStorage::write(initial, path, &error));
    const QByteArray originalBytes = Read(path);
    ProjectFileRevision revision;
    QVERIFY(ProjectStorage::captureRevision(path, revision, &error));
    WorkspaceDocument draft, external;
    draft.setName("Attempted worker save");
    external.setName("Independent external writer");
    ProjectStoragePlan replacement;
    QVERIFY(ProjectStorage::prepare(draft, path, path, storageMode, replacement, &error));
    const QByteArray externallyWritten = external.encode();
    bool interrupted = false;
    bool mutationSucceeded = false;
    bool cancelled = false;
    const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (interrupted || progress.phase != "project_save_publish") return;
        interrupted = true;
        if (cancel) cancelled = true;
        else mutationSucceeded = Write(path, externallyWritten);
    }};
    ProjectFileRevision written{QStringLiteral("unchanged token"), 123, QString(64, 'a')};
    QVERIFY(!ProjectStorage::write(replacement, path, &error, control, revision, &written));
    QVERIFY(interrupted);
    QCOMPARE(written.path, QStringLiteral("unchanged token"));
    if (cancel) {
        QVERIFY2(error.contains("cancelled"), qPrintable(error));
        QCOMPARE(Read(path), originalBytes);
    } else {
        QVERIFY(mutationSucceeded);
        QVERIFY2(error.contains("changed on disk"), qPrintable(error));
        QCOMPARE(Read(path), externallyWritten);
    }
    // Every private staging/lock file is owned and removed on failure.
    QCOMPARE(QDir(root.path()).entryList({QStringLiteral(".nsktsh-project-save-*")},
        QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), qsizetype{0});
}

void ProjectStorageTests::sameSizeEditsCannotPassRevisionChecks()
{
    QTemporaryDir root;
    const QString path = root.filePath("same-size.tsunamiproj");
    const QByteArray before(200000, 'A'), external(200000, 'B');
    QVERIFY(Write(path, before));
    QString error;
    ProjectFileRevision revision;
    QVERIFY(ProjectStorage::captureRevision(path, revision, &error));
    QVERIFY(Write(path, external));
    WorkspaceDocument document;
    ProjectStoragePlan plan;
    QVERIFY(ProjectStorage::prepare(document, {}, path, ProjectStorageMode::ExternalLinks, plan, &error));
    QVERIFY(!ProjectStorage::write(plan, path, &error, {}, revision));
    QVERIFY2(error.contains("changed on disk"), qPrintable(error));
    QCOMPARE(Read(path), external);
}

void ProjectStorageTests::revisionHashingIsBoundedAndCancellable()
{
    QTemporaryDir root;
    const QString path = root.filePath("growing.tsunamiproj");
    QVERIFY(Write(path, QByteArray(200000, 'A')));
    int reports = 0;
    quint64 maximum = 0;
    const LoadControl growing{{}, [&](const LoadProgress& progress) {
        ++reports;
        maximum = qMax(maximum, progress.bytesCompleted);
        QFile file(path);
        if (file.open(QIODevice::WriteOnly | QIODevice::Append)) file.write(QByteArray(8192, 'B'));
    }};
    ProjectFileRevision revision{QStringLiteral("retained"), 10, QString(64, 'c')};
    QString error;
    QVERIFY(!ProjectStorage::captureRevision(path, revision, &error, growing));
    QCOMPARE(reports, 4);
    QCOMPARE(maximum, quint64{200000});
    QCOMPARE(revision.path, QStringLiteral("retained"));
    bool cancelled = false;
    const LoadControl cancelling{[&] { return cancelled; }, [&](const LoadProgress&) { cancelled = true; }};
    QVERIFY(!ProjectStorage::captureRevision(path, revision, &error, cancelling));
    QVERIFY(error.contains("cancelled"));
    QCOMPARE(revision.path, QStringLiteral("retained"));
}

void ProjectStorageTests::externalReferencesMoveWithTheProjectDirectory()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString original = root.filePath("original");
    const QString moved = root.filePath("moved");
    const QString bathymetry = QDir(original).filePath(QString::fromUtf8("данные/grid.asc"));
    QVERIFY(Write(bathymetry, "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 2\n3 4\n"));
    const QString path = QDir(original).filePath("workspace.tsunamiproj");
    const auto document = Document(bathymetry);
    ProjectStoragePlan plan;
    QString error;
    QVERIFY2(ProjectStorage::prepare(document, {}, path, ProjectStorageMode::ExternalLinks, plan, &error), qPrintable(error));
    QVERIFY(plan.files.isEmpty());
    const auto json = QJsonDocument::fromJson(plan.workspaceBytes).object();
    QVERIFY(QDir::isRelativePath(json.value("execution").toObject().value("bathymetry_file").toString()));
    QVERIFY(ProjectStorage::write(plan, path, &error));
    QVERIFY(original.startsWith(root.path() + '/') && moved.startsWith(root.path() + '/'));
    QVERIFY(QDir().rename(original, moved));
    ProjectStorageDocument loaded;
    QVERIFY2(ProjectStorage::read(QDir(moved).filePath("workspace.tsunamiproj"), loaded, &error), qPrintable(error));
    QCOMPARE(loaded.mode, ProjectStorageMode::ExternalLinks);
    QCOMPARE(loaded.document.execution().bathymetryFile, QDir(moved).filePath(QString::fromUtf8("данные/grid.asc")));
    QVERIFY(QFileInfo::exists(loaded.document.execution().bathymetryFile));
    QVERIFY(!QFileInfo::exists(loaded.document.execution().parameterFile));
    QVERIFY(loaded.document.hasParameterSnapshot());
}

void ProjectStorageTests::embeddedAndMixedRoundTripWithoutOriginalInputs_data()
{
    QTest::addColumn<bool>("embedResults");
    QTest::addColumn<bool>("hdf5");
    QTest::newRow("zip-inputs-embedded-results-linked") << false << false;
    QTest::newRow("zip-all-data-embedded") << true << false;
    QTest::newRow("hdf5-inputs-embedded-results-linked") << false << true;
    QTest::newRow("hdf5-all-data-embedded") << true << true;
}

void ProjectStorageTests::embeddedAndMixedRoundTripWithoutOriginalInputs()
{
    QFETCH(bool, embedResults);
    QFETCH(bool, hdf5);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString source = root.filePath("inputs/grid.asc");
    const QByteArray grid("ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 2\n3 4\n");
    QVERIFY(Write(source, grid));
    const QString bundle = root.filePath("bundle");
    const QString result = QDir(bundle).filePath("result-package");
    QVERIFY(ResultPackage(result));
    const QByteArray originalManifest = Read(QDir(result).filePath("run_manifest.json"));
    const auto document = Document(source, result);
    ProjectStoragePlan plan;
    QString error;
    const auto mode = hdf5
        ? (embedResults ? ProjectStorageMode::Hdf5EmbeddedAll : ProjectStorageMode::Hdf5EmbeddedInputs)
        : (embedResults ? ProjectStorageMode::EmbeddedAll : ProjectStorageMode::EmbeddedInputs);
    const QString path = QDir(bundle).filePath("workspace.tsunamiproj");
    QVERIFY2(ProjectStorage::prepare(document, {}, path, mode, plan, &error), qPrintable(error));
    if (embedResults) {
        const auto* entry = EntryForSource(plan, QDir(result).filePath("run_manifest.json"));
        QVERIFY(entry); QVERIFY(!entry->inMemory); QVERIFY(entry->bytes.isEmpty());
        QCOMPARE(entry->bytes.capacity(), qsizetype{0});
        QCOMPARE(entry->expectedSha256, Sha(originalManifest));
    }
    QCOMPARE(plan.files.size(), embedResults ? qsizetype{3} : qsizetype{1});
    QVERIFY2(ProjectStorage::write(plan, path, &error), qPrintable(error));
    QVERIFY(hdf5 ? Hdf5ProjectArchive::isArchive(path) : ProjectArchive::isArchive(path));
    QVERIFY(QFile::remove(source));
    if (embedResults) {
        QVERIFY(result.startsWith(root.path() + '/'));
        QVERIFY(QDir(result).removeRecursively());
    }
    const QString moved = root.filePath("relocated");
    QVERIFY(bundle.startsWith(root.path() + '/') && moved.startsWith(root.path() + '/'));
    QVERIFY(QDir().rename(bundle, moved));
    ProjectStorageDocument loaded;
    const QString cache = root.filePath("cache");
    QVERIFY2(ProjectStorage::read(QDir(moved).filePath("workspace.tsunamiproj"), loaded, &error, {}, cache), qPrintable(error));
    QCOMPARE(loaded.mode, mode);
    QCOMPARE(Read(loaded.document.execution().bathymetryFile), grid);
    QCOMPARE(Read(QDir(loaded.document.execution().resultDirectory).filePath("run_manifest.json")), originalManifest);
    QCOMPARE(loaded.document.layer("bathymetry")->sourcePath, loaded.document.execution().bathymetryFile);
    QCOMPARE(loaded.document.layer("eta")->sourcePath, loaded.document.execution().resultDirectory);
    if (embedResults) QVERIFY(loaded.document.execution().resultDirectory.startsWith(loaded.assetDirectory + '/'));
    else QCOMPARE(loaded.document.execution().resultDirectory, QDir(moved).filePath("result-package"));
    const QString mounted = loaded.document.execution().bathymetryFile;
    loaded = {};
    // Queue requests may still refer to these inputs after the document closes.
    QVERIFY(QFileInfo::exists(mounted));
}

void ProjectStorageTests::canonicalPreparedClosurePreservesBytesAndBindings_data()
{
    QTest::addColumn<bool>("hdf5");
    QTest::newRow("zip64") << false;
    QTest::newRow("hdf5") << true;
}

void ProjectStorageTests::canonicalPreparedClosurePreservesBytesAndBindings()
{
    QFETCH(bool, hdf5);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString directory = root.filePath("prepared");
    const QByteArray grid("ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n-1 -1\n-1 -1\n");
    const QByteArray child("ncols 2\nnrows 2\nxllcorner 0.5\nyllcorner 0.5\ncellsize .5\n-1 -1\n-1 -1\n");
    const QByteArray mesh("$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$Nodes\n4\n1 0 0 0\n2 2 0 0\n3 2 2 0\n4 0 2 0\n$EndNodes\n$Elements\n2\n1 2 2 5 5 1 2 3\n2 2 2 5 5 1 3 4\n$EndElements\n");
    const QString gridPath = QDir(directory).filePath("grid.asc");
    const QString meshPath = QDir(directory).filePath("mesh.msh");
    const QString preparedPath = QDir(directory).filePath("prepared-domain.json");
    QVERIFY(Write(gridPath, grid));
    QVERIFY(Write(QDir(directory).filePath("grids/child.asc"), child));
    QVERIFY(Write(meshPath, mesh));
    const QString historicalSource = root.filePath("not-present-original.asc");
    const QJsonObject childRecord{{"id", "child"},
        {"grid", QJsonObject{{"path", "grids/child.asc"}, {"sha256", Sha(child)}}}};
    const QJsonObject hierarchy{{"levels", QJsonArray{childRecord}}};
    const QJsonObject manifest{{"schema_version", 2}, {"kind", "nsktsh-prepared-domain"},
        {"source", QJsonObject{{"path", historicalSource}, {"sha256", Sha("historical")}}},
        {"grid", QJsonObject{{"path", "grid.asc"}, {"sha256", Sha(grid)}}},
        {"mesh", QJsonObject{{"path", "mesh.msh"}, {"sha256", Sha(mesh)}}},
        {"hierarchy", hierarchy}};
    const QByteArray preparedBytes = QJsonDocument(manifest).toJson();
    QVERIFY(Write(preparedPath, preparedBytes));
    auto configuration = ScenarioDocument::newCoastalConfiguration();
    configuration.insert("inputs", QJsonArray{
        QJsonObject{{"role", "bathymetry"}, {"path", gridPath}, {"sha256", Sha(grid)}},
        QJsonObject{{"role", "prepared_domain"}, {"path", preparedPath}, {"sha256", Sha(preparedBytes)}},
        QJsonObject{{"role", "prepared_mesh"}, {"path", meshPath}, {"sha256", Sha(mesh)}},
        QJsonObject{{"role", "topobathymetry"}, {"path", gridPath}, {"sha256", Sha(grid)}}});
    auto coastal = configuration.value("coastal_data").toObject();
    auto raster = coastal.value("topobathymetry").toObject();
    raster.insert("asset", QJsonObject{{"role", "topobathymetry"}, {"path", gridPath}, {"sha256", Sha(grid)}});
    coastal.insert("topobathymetry", raster);
    configuration.insert("coastal_data", coastal);
    auto output = configuration.value("output").toObject();
    output.insert("directory", "new-runs");
    configuration.insert("output", output);
    const QString configPath = root.filePath("scenario.json");
    QVERIFY(Write(configPath, QJsonDocument(configuration).toJson()));
    auto document = Document(gridPath);
    auto profile = document.runProfile();
    profile.inputMode = RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = configPath;
    QVERIFY(document.setRunProfile(profile));
    ProjectStoragePlan plan;
    QString error;
    const QString path = root.filePath("portable.tsunamiproj");
    QVERIFY2(ProjectStorage::prepare(document, {}, path,
        hdf5 ? ProjectStorageMode::Hdf5EmbeddedInputs : ProjectStorageMode::EmbeddedInputs, plan, &error), qPrintable(error));
    QCOMPARE(plan.files.size(), qsizetype{5});
    const auto* preparedEntry = EntryForSource(plan, preparedPath);
    QVERIFY(preparedEntry); QVERIFY(!preparedEntry->inMemory); QVERIFY(preparedEntry->bytes.isEmpty());
    QCOMPARE(preparedEntry->bytes.capacity(), qsizetype{0});
    QCOMPARE(preparedEntry->expectedSha256, Sha(preparedBytes));
    int inMemoryEntries = 0;
    for (const auto& entry : plan.files) if (entry.inMemory) {
        ++inMemoryEntries;
        QVERIFY(entry.archivePath.endsWith("/scenario.json"));
        QVERIFY(!entry.bytes.isEmpty());
    }
    QCOMPARE(inMemoryEntries, 1); // Only the relocated canonical JSON needs new bytes.
    int gridCopies = 0;
    for (const auto& file : plan.files) if (file.sourcePath == gridPath) ++gridCopies;
    QCOMPARE(gridCopies, 1);
    QVERIFY(ProjectStorage::write(plan, path, &error));
    QVERIFY(directory.startsWith(root.path() + '/'));
    QVERIFY(QDir(directory).removeRecursively());
    QVERIFY(QFile::remove(configPath));
    ProjectStorageDocument loaded;
    QVERIFY2(ProjectStorage::read(path, loaded, &error, {}, root.filePath("cache")), qPrintable(error));
    const QString mountedConfig = loaded.document.runProfile().canonicalConfigPath;
    const auto archivedConfig = QJsonDocument::fromJson(Read(mountedConfig)).object();
    const auto resolved = ScenarioDocument::resolveInputPaths(archivedConfig, QFileInfo(mountedConfig).absolutePath());
    const auto inputs = resolved.value("inputs").toArray();
    QCOMPARE(inputs.at(0).toObject().value("path"), inputs.at(3).toObject().value("path"));
    QCOMPARE(resolved.value("coastal_data").toObject().value("topobathymetry").toObject().value("asset").toObject().value("path"),
        inputs.at(0).toObject().value("path"));
    for (const auto& value : inputs) {
        const auto input = value.toObject();
        QCOMPARE(Sha(Read(input.value("path").toString())), input.value("sha256").toString());
    }
    const QString mountedPrepared = inputs.at(1).toObject().value("path").toString();
    QCOMPARE(Read(mountedPrepared), preparedBytes);
    QCOMPARE(Read(QFileInfo(mountedPrepared).absoluteDir().filePath("grids/child.asc")), child);
    QCOMPARE(archivedConfig.value("output").toObject().value("directory").toString(), QStringLiteral("new-runs"));
    QCOMPARE(QJsonDocument::fromJson(Read(mountedPrepared)).object().value("source").toObject().value("path").toString(), historicalSource);
}

void ProjectStorageTests::standaloneDatumReportIsIncludedWithoutAnInputAlias_data()
{
    QTest::addColumn<bool>("hdf5");
    QTest::newRow("zip64") << false;
    QTest::newRow("hdf5") << true;
}

void ProjectStorageTests::standaloneDatumReportIsIncludedWithoutAnInputAlias()
{
    QFETCH(bool, hdf5);
    QTemporaryDir root;
    const QString gridPath = root.filePath("grid.asc");
    const QByteArray grid("ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 2\n3 4\n");
    const QString reportPath = root.filePath("datum-report.json");
    const QByteArray report("{\"residual_max_abs_meters\":0.05}\n");
    QVERIFY(Write(gridPath, grid));
    QVERIFY(Write(reportPath, report));
    auto config = ScenarioDocument::newCoastalConfiguration();
    config.insert("inputs", QJsonArray{QJsonObject{{"role", "topobathymetry"}, {"path", gridPath}, {"sha256", Sha(grid)}}});
    auto coastal = config.value("coastal_data").toObject();
    auto raster = coastal.value("topobathymetry").toObject();
    raster.insert("asset", QJsonObject{{"role", "topobathymetry"}, {"path", gridPath}, {"sha256", Sha(grid)}});
    coastal.insert("topobathymetry", raster);
    coastal.insert("vertical_datum_transformations", QJsonArray{QJsonObject{
        {"source_vertical_datum", "NAVD88"}, {"target_vertical_datum", "MSL"},
        {"report", QJsonObject{{"role", "vertical_datum_report"}, {"path", reportPath}, {"sha256", Sha(report)}}}}});
    config.insert("coastal_data", coastal);
    const QString configPath = root.filePath("scenario.json");
    QVERIFY(Write(configPath, QJsonDocument(config).toJson()));
    auto document = Document(gridPath);
    auto profile = document.runProfile();
    profile.inputMode = RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = configPath;
    QVERIFY(document.setRunProfile(profile));
    ProjectStoragePlan plan;
    QString error;
    const QString destination = root.filePath("project.tsunamiproj");
    QVERIFY2(ProjectStorage::prepare(document, {}, destination,
        hdf5 ? ProjectStorageMode::Hdf5EmbeddedInputs : ProjectStorageMode::EmbeddedInputs, plan, &error), qPrintable(error));
    QCOMPARE(plan.files.size(), qsizetype{3});
    QVERIFY(ProjectStorage::write(plan, destination, &error));
    QVERIFY(QFile::remove(reportPath));
    ProjectStorageDocument loaded;
    QVERIFY2(ProjectStorage::read(destination, loaded, &error, {}, root.filePath("cache")), qPrintable(error));
    const QString mountedConfig = loaded.document.runProfile().canonicalConfigPath;
    const auto resolved = ScenarioDocument::resolveInputPaths(QJsonDocument::fromJson(Read(mountedConfig)).object(), QFileInfo(mountedConfig).absolutePath());
    QCOMPARE(resolved.value("inputs").toArray().size(), qsizetype{1});
    const auto boundReport = resolved.value("coastal_data").toObject().value("vertical_datum_transformations").toArray().first().toObject().value("report").toObject();
    QCOMPARE(Read(boundReport.value("path").toString()), report);
    QCOMPARE(boundReport.value("sha256").toString(), Sha(report));
}

void ProjectStorageTests::wrongHashAndMissingInputsPreserveThePreviousPlan()
{
    QTemporaryDir root;
    const QString source = root.filePath("grid.asc");
    QVERIFY(Write(source, "old grid"));
    auto document = Document(source);
    auto config = ScenarioDocument::newCoastalConfiguration();
    config.insert("inputs", QJsonArray{QJsonObject{{"role", "topobathymetry"}, {"path", source}, {"sha256", Sha("different bytes")}}});
    const QString configPath = root.filePath("scenario.json");
    QVERIFY(Write(configPath, QJsonDocument(config).toJson()));
    auto profile = document.runProfile();
    profile.canonicalConfigPath = configPath;
    QVERIFY(document.setRunProfile(profile));
    ProjectStoragePlan plan;
    plan.workspaceBytes = "untouched";
    QString error;
    QVERIFY(!ProjectStorage::prepare(document, {}, root.filePath("project.tsunamiproj"), ProjectStorageMode::EmbeddedInputs, plan, &error));
    QVERIFY2(error.contains("SHA-256"), qPrintable(error));
    QCOMPARE(plan.workspaceBytes, QByteArray("untouched"));
    profile.canonicalConfigPath.clear();
    QVERIFY(document.setRunProfile(profile));
    QVERIFY(QFile::remove(source));
    QVERIFY(!ProjectStorage::prepare(document, {}, root.filePath("project.tsunamiproj"), ProjectStorageMode::EmbeddedInputs, plan, &error));
    QCOMPARE(plan.workspaceBytes, QByteArray("untouched"));
}

void ProjectStorageTests::cancellationPreservesThePlanAndDestination()
{
    QTemporaryDir root;
    const QString source = root.filePath("grid.asc");
    QVERIFY(Write(source, QByteArray(200000, 'x')));
    const auto document = Document(source);
    bool cancelled = false;
    LoadControl control;
    control.cancelled = [&] { return cancelled; };
    control.progress = [&](const LoadProgress& progress) { if (progress.phase == QStringLiteral("project_asset_hash")) cancelled = true; };
    ProjectStoragePlan plan;
    plan.workspaceBytes = "untouched";
    QString error;
    const QString path = root.filePath("project.tsunamiproj");
    QVERIFY(!ProjectStorage::prepare(document, {}, path, ProjectStorageMode::EmbeddedInputs, plan, &error, control));
    QCOMPARE(plan.workspaceBytes, QByteArray("untouched"));
    QVERIFY(Write(path, "original destination"));
    plan.mode = ProjectStorageMode::ExternalLinks;
    QVERIFY(!ProjectStorage::write(plan, path, &error, control));
    QCOMPARE(Read(path), QByteArray("original destination"));
}

void ProjectStorageTests::growingInputIsRejectedAfterItsInitiallyAdmittedSize()
{
    QTemporaryDir root;
    const QString source = root.filePath("growing-grid.asc");
    constexpr qint64 InitialSize = 200000;
    QVERIFY(Write(source, QByteArray(InitialSize, 'x')));
    const QString destination = root.filePath("project.tsunamiproj");
    QVERIFY(Write(destination, "previous destination"));
    ProjectStoragePlan plan;
    plan.workspaceBytes = "previous plan";
    quint64 maximumReportedBytes = 0;
    int hashCallbacks = 0;
    bool appended = true;
    LoadControl control;
    control.progress = [&](const LoadProgress& progress) {
        if (progress.phase != QStringLiteral("project_asset_hash")) return;
        maximumReportedBytes = qMax(maximumReportedBytes, progress.bytesCompleted);
        ++hashCallbacks;
        QFile growing(source);
        const QByteArray append(8192, 'y');
        appended = appended && growing.open(QIODevice::WriteOnly | QIODevice::Append) &&
            growing.write(append) == append.size();
    };
    QString error;
    QVERIFY(!ProjectStorage::prepare(Document(source), {}, destination,
        ProjectStorageMode::EmbeddedInputs, plan, &error, control));
    QVERIFY(appended);
    QVERIFY2(error.contains("changed while hashing"), qPrintable(error));
    QCOMPARE(maximumReportedBytes, static_cast<quint64>(InitialSize));
    QCOMPARE(hashCallbacks, 4); // ceil(200000 / 65536), independent of appended bytes.
    QCOMPARE(plan.workspaceBytes, QByteArray("previous plan"));
    QCOMPARE(Read(destination), QByteArray("previous destination"));
}

void ProjectStorageTests::invalidArchiveWorkspaceDoesNotLeaveAPublishedMount_data()
{
    QTest::addColumn<bool>("hdf5");
    QTest::newRow("zip64") << false;
    QTest::newRow("hdf5") << true;
}

void ProjectStorageTests::invalidArchiveWorkspaceDoesNotLeaveAPublishedMount()
{
    QFETCH(bool, hdf5);
    QTemporaryDir root;
    const QString source = root.filePath("grid.asc");
    QVERIFY(Write(source, "grid"));
    const auto invalidForArchive = Document(source).encode();
    const QString path = root.filePath("invalid-reference.tsunamiproj");
    QString error;
    const auto writeArchive = hdf5 ? Hdf5ProjectArchive::write : ProjectArchive::write;
    QVERIFY2(writeArchive(path, invalidForArchive, "embedded_all", {}, &error, {}), qPrintable(error));
    ProjectStorageDocument output;
    output.assetDirectory = "unchanged";
    const QString cache = root.filePath("cache");
    QVERIFY(!ProjectStorage::read(path, output, &error, {}, cache));
    QCOMPARE(output.assetDirectory, QStringLiteral("unchanged"));
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    const QDir store(QDir(cache).filePath(QStringLiteral(".nsktsh-project-mounts-v1")));
    for (const auto& name : {QStringLiteral("workspaces"), QStringLiteral("trash")})
        QVERIFY(QDir(store.filePath(name)).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
}

void ProjectStorageTests::embeddedToolchainReferencesAreRejected_data()
{
    QTest::addColumn<bool>("hdf5");
    QTest::newRow("zip64") << false;
    QTest::newRow("hdf5") << true;
}

void ProjectStorageTests::embeddedToolchainReferencesAreRejected()
{
    QFETCH(bool, hdf5);
    const auto writeArchive = hdf5 ? Hdf5ProjectArchive::write : ProjectArchive::write;
    QTemporaryDir root;
    const QString cache = root.filePath("cache");
    int sequence = 0;
    for (const QString& tool : {QStringLiteral("data/engine.exe"), QStringLiteral("external:engine.exe")}) {
        WorkspaceDocument document;
        document.execution().simulatorExecutable = tool;
        auto profile = document.runProfile();
        profile.toolchain = {tool, tool, tool};
        QVERIFY(document.setRunProfile(profile));
        const QString path = root.filePath(QStringLiteral("invalid-tool-%1.tsunamiproj").arg(++sequence));
        QString error;
        QVERIFY2(writeArchive(path, document.encode(), "embedded_all", {}, &error, {}), qPrintable(error));
        ProjectStorageDocument output;
        QVERIFY(!ProjectStorage::read(path, output, &error, {}, cache));
        QVERIFY2(error.contains("reference"), qPrintable(error));
        QVERIFY(ProjectMountStore::waitForCleanup(5000));
        const QDir store(QDir(cache).filePath(QStringLiteral(".nsktsh-project-mounts-v1")));
        for (const auto& name : {QStringLiteral("workspaces"), QStringLiteral("trash")})
            QVERIFY(QDir(store.filePath(name)).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
    }
    WorkspaceDocument document;
    document.execution().simulatorExecutable = QStringLiteral("C:/foreign-workstation/tsunami-cpu.exe");
    const QString path = root.filePath("foreign-absolute-tool.tsunamiproj");
    QString error;
    QVERIFY(writeArchive(path, document.encode(), "embedded_all", {}, &error, {}));
    ProjectStorageDocument output;
    QVERIFY2(ProjectStorage::read(path, output, &error, {}, cache), qPrintable(error));
    QCOMPARE(output.document.execution().simulatorExecutable, document.execution().simulatorExecutable);
}

void ProjectStorageTests::changedManifestDuringCollectionPreservesThePlan_data()
{
    QTest::addColumn<bool>("prepared");
    QTest::newRow("prepared-manifest") << true;
    QTest::newRow("result-manifest") << false;
}

void ProjectStorageTests::changedManifestDuringCollectionPreservesThePlan()
{
    QFETCH(bool, prepared);
    QTemporaryDir root;
    ManifestSource fixture;
    QString error;
    QVERIFY2(ManifestFixture(root.path(), prepared, fixture, &error), qPrintable(error));
    const QString destination = root.filePath("untouched.tsunamiproj");
    const QByteArray previous("previous destination"); QVERIFY(Write(destination, previous));
    ProjectStoragePlan plan; plan.workspaceBytes = "previous plan";
    bool attempted = false, replaced = false;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (attempted || progress.phase != "project_asset_hash" || progress.item != fixture.dependencyPath) return;
        attempted = true;
        replaced = Write(fixture.path, fixture.replacement);
    }};
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, destination,
        ProjectStorageMode::EmbeddedAll, plan, &error, control));
    QVERIFY(attempted); QVERIFY(replaced);
    QVERIFY2(error.contains("SHA-256"), qPrintable(error));
    QCOMPARE(plan.workspaceBytes, QByteArray("previous plan"));
    QCOMPARE(Read(destination), previous);
}

void ProjectStorageTests::bufferedAlternateResultManifestCannotPassAfterRestore()
{
    QTemporaryDir root;
    ManifestSource fixture;
    QString error;
    QVERIFY2(ManifestFixture(root.path(), false, fixture, &error), qPrintable(error));
    ProjectStoragePlan plan; plan.workspaceBytes = "previous plan";
    bool alternateWritten = false, originalRestored = false;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.item != fixture.path) return;
        if (progress.phase == "project_metadata_read" && !alternateWritten)
            alternateWritten = Write(fixture.path, fixture.replacement);
        else if (progress.phase == "manifest_read" && alternateWritten && !originalRestored)
            originalRestored = Write(fixture.path, fixture.original);
    }};
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, root.filePath("unpublished.tsunamiproj"),
        ProjectStorageMode::EmbeddedAll, plan, &error, control));
    QVERIFY(alternateWritten); QVERIFY(originalRestored);
    QVERIFY2(error.contains("Result manifest changed"), qPrintable(error));
    QCOMPARE(Read(fixture.path), fixture.original);
    QCOMPARE(plan.workspaceBytes, QByteArray("previous plan"));
    const auto current = TerminalRunManifest::load(QFileInfo(fixture.path).absolutePath(), "storage-fixture");
    QVERIFY2(current.isValid() && current.succeeded(), qPrintable(current.error()));
}

void ProjectStorageTests::changedManifestAfterPreparePreservesTheDestination_data()
{
    QTest::addColumn<bool>("prepared");
    QTest::addColumn<bool>("hdf5");
    QTest::newRow("prepared-zip") << true << false;
    QTest::newRow("prepared-hdf5") << true << true;
    QTest::newRow("result-zip") << false << false;
    QTest::newRow("result-hdf5") << false << true;
}

void ProjectStorageTests::changedManifestAfterPreparePreservesTheDestination()
{
    QFETCH(bool, prepared);
    QFETCH(bool, hdf5);
    QTemporaryDir root;
    ManifestSource fixture;
    QString error;
    QVERIFY2(ManifestFixture(root.path(), prepared, fixture, &error), qPrintable(error));
    const auto mode = hdf5 ? ProjectStorageMode::Hdf5EmbeddedAll : ProjectStorageMode::EmbeddedAll;
    const QString destination = root.filePath("protected.tsunamiproj");
    WorkspaceDocument previousDocument; previousDocument.setName("Previous valid project");
    ProjectStoragePlan previousPlan;
    QVERIFY2(ProjectStorage::prepare(previousDocument, {}, destination, mode, previousPlan, &error), qPrintable(error));
    ProjectFileRevision previousRevision;
    QVERIFY2(ProjectStorage::write(previousPlan, destination, &error, {}, {}, &previousRevision), qPrintable(error));
    const QByteArray previousBytes = Read(destination);
    ProjectStoragePlan plan;
    QVERIFY2(ProjectStorage::prepare(fixture.document, {}, destination, mode, plan, &error), qPrintable(error));
    const auto* manifest = EntryForSource(plan, fixture.path);
    QVERIFY(manifest); QVERIFY(!manifest->inMemory); QCOMPARE(manifest->bytes.capacity(), qsizetype{0});
    QCOMPARE(manifest->expectedSha256, Sha(fixture.original));
    QVERIFY(Write(fixture.path, fixture.replacement));
    QCOMPARE(Read(fixture.path).size(), fixture.original.size()); // Same-size replacement must fail too.
    ProjectFileRevision written{QStringLiteral("retained output revision"), 123, QString(64, 'c')};
    QVERIFY(!ProjectStorage::write(plan, destination, &error, {}, previousRevision, &written));
    QVERIFY2(error.contains("SHA-256"), qPrintable(error));
    QCOMPARE(written.path, QStringLiteral("retained output revision"));
    QCOMPARE(Read(destination), previousBytes);
}

void ProjectStorageTests::preparedManifestKeepsTheCanonicalExpectedHash()
{
    QTemporaryDir root;
    ManifestSource fixture;
    QString error;
    QVERIFY2(ManifestFixture(root.path(), true, fixture, &error), qPrintable(error));
    const QString canonical = fixture.document.runProfile().canonicalConfigPath;
    auto config = QJsonDocument::fromJson(Read(canonical)).object();
    auto inputs = config.value("inputs").toArray();
    auto prepared = inputs.at(0).toObject(); prepared.insert("sha256", QString(64, '0')); inputs[0] = prepared;
    config.insert("inputs", inputs); QVERIFY(Write(canonical, QJsonDocument(config).toJson()));
    ProjectStoragePlan plan; plan.workspaceBytes = "previous plan";
    int dependencyHashes = 0;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase == "project_asset_hash") ++dependencyHashes;
    }};
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, root.filePath("unpublished.tsunamiproj"),
        ProjectStorageMode::EmbeddedInputs, plan, &error, control));
    QVERIFY2(error.contains("SHA-256"), qPrintable(error));
    QCOMPARE(dependencyHashes, 0); // Reject the mismatched manifest before following its dependencies.
    QCOMPARE(plan.workspaceBytes, QByteArray("previous plan"));
    QCOMPARE(Read(fixture.path), fixture.original);
}

void ProjectStorageTests::manyResultManifestsRetainReferencesWithoutTheirPayloads()
{
    QTemporaryDir root;
    constexpr int PackageCount = 32;
    constexpr qsizetype PaddingBytes = 32768;
    WorkspaceDocument document;
    QHash<QString, QString> manifestHashes;
    quint64 manifestBytes = 0;
    for (int index = 0; index < PackageCount; ++index) {
        const QString package = root.filePath(QStringLiteral("result-%1").arg(index));
        const QString id = QStringLiteral("storage-bounded-%1").arg(index);
        QVERIFY(ResultPackage(package));
        const QString path = QDir(package).filePath("run_manifest.json");
        auto manifest = QJsonDocument::fromJson(Read(path)).object();
        manifest.insert("run_id", id);
        manifest.insert("build", QJsonObject{{"retained_metadata_witness", QString(PaddingBytes, 'm')}});
        const QByteArray bytes = QJsonDocument(manifest).toJson();
        QVERIFY(Write(path, bytes));
        const auto admitted = TerminalRunManifest::load(package, id);
        QVERIFY2(admitted.isValid() && admitted.succeeded(), qPrintable(admitted.error()));
        manifestBytes += static_cast<quint64>(bytes.size());
        manifestHashes.insert(QFileInfo(path).canonicalFilePath(), Sha(bytes));
        QVERIFY(document.upsertLayer({QStringLiteral("layer-%1").arg(index), {}, WorkspaceLayerKind::ResultField,
            id, package, "state_eta"}));
    }
    ProjectStoragePlan plan;
    QString error;
    QVERIFY2(ProjectStorage::prepare(document, {}, root.filePath("many.tsunamiproj"),
        ProjectStorageMode::EmbeddedAll, plan, &error), qPrintable(error));
    QCOMPARE(plan.files.size(), qsizetype{PackageCount * 2});
    quint64 retainedPayloadCapacity = 0;
    int manifestReferences = 0;
    for (const auto& entry : plan.files) {
        QVERIFY(!entry.inMemory);
        retainedPayloadCapacity += static_cast<quint64>(entry.bytes.capacity());
        if (QFileInfo(entry.sourcePath).fileName() != "run_manifest.json") continue;
        ++manifestReferences;
        QCOMPARE(entry.expectedSha256, manifestHashes.value(QFileInfo(entry.sourcePath).canonicalFilePath()));
    }
    QCOMPARE(manifestReferences, PackageCount);
    QVERIFY(manifestBytes > 1024ULL * 1024);
    QCOMPARE(retainedPayloadCapacity, quint64{0});
    QVERIFY(static_cast<quint64>(plan.workspaceBytes.size()) < manifestBytes / 4);
}

void ProjectStorageTests::privateProjectDestinationIsRejected()
{
    QTemporaryDir root;
    ProjectMountLease lease;
    QString error;
    QVERIFY2(ProjectMountStore::beginPrivate(root.path(), QString(64, 'a'), 1, 1024,
        QStringLiteral("hdf5"), lease, &error), qPrintable(error));
    const QString privatePath = QDir(lease->rootDirectory()).filePath(QStringLiteral("kept.tsunamiproj"));
    QVERIFY(Write(privatePath, "kept project bytes"));
    QVERIFY2(ProjectMountStore::publishVerified(lease, &error), qPrintable(error));
    ProjectStoragePlan unchanged;
    unchanged.workspaceBytes = "unchanged plan";
    WorkspaceDocument document;
    QVERIFY(!ProjectStorage::prepare(document, {}, privatePath, ProjectStorageMode::ExternalLinks,
        unchanged, &error));
    QVERIFY2(error.contains("private workspace"), qPrintable(error));
    QCOMPARE(unchanged.workspaceBytes, QByteArray("unchanged plan"));
    ProjectStoragePlan direct;
    direct.workspaceBytes = document.encode();
    direct.mode = ProjectStorageMode::ExternalLinks;
    QVERIFY(!ProjectStorage::write(direct, privatePath, &error));
    QVERIFY2(error.contains("private workspace"), qPrintable(error));
    QCOMPARE(Read(privatePath), QByteArray("kept project bytes"));
    const QString mount = lease->rootDirectory();
    lease.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(mount));
}

void ProjectStorageTests::guardedSaveSupportsLongUnicodePaths_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("external") << static_cast<int>(ProjectStorageMode::ExternalLinks);
    QTest::newRow("zip64") << static_cast<int>(ProjectStorageMode::EmbeddedAll);
    QTest::newRow("hdf5") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedAll);
}

void ProjectStorageTests::guardedSaveSupportsLongUnicodePaths()
{
    QFETCH(int, mode);
    QTemporaryDir root;
    const QString relative = QString(60, QChar(0x6d77)) + '/' + QString(60, QChar(0x043c)) + '/' +
        QString(60, QLatin1Char('x')) + '/' + QString(60, QLatin1Char('y'));
    const QString parent = root.filePath(relative);
    QVERIFY(QDir().mkpath(parent));
    const QString path = QDir(parent).filePath(QStringLiteral("long-project.tsunamiproj"));
    QVERIFY(path.size() > 260);
    WorkspaceDocument document;
    document.setName(QStringLiteral("First long-path revision"));
    ProjectStoragePlan first;
    QString error;
    const auto storageMode = static_cast<ProjectStorageMode>(mode);
    QVERIFY2(ProjectStorage::prepare(document, {}, path, storageMode, first, &error), qPrintable(error));
    ProjectFileRevision revision;
    QVERIFY2(ProjectStorage::write(first, path, &error, {}, {}, &revision), qPrintable(error));
    document.setName(QStringLiteral("Second long-path revision"));
    ProjectStoragePlan second;
    QVERIFY2(ProjectStorage::prepare(document, {}, path, storageMode, second, &error), qPrintable(error));
    ProjectFileRevision updated;
    QVERIFY2(ProjectStorage::write(second, path, &error, {}, revision, &updated), qPrintable(error));
    QVERIFY(updated.sha256 != revision.sha256);
    QVERIFY(QDir(parent).entryList({QStringLiteral(".nsktsh-project-save-*.lock")},
        QDir::Files | QDir::Hidden).isEmpty());
    ProjectStorageDocument reopened;
    QVERIFY2(ProjectStorage::read(path, reopened, &error, {}, root.filePath(QStringLiteral("reopen-cache"))), qPrintable(error));
    QCOMPARE(reopened.document.name(), document.name());
    reopened = {};
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
}

QTEST_GUILESS_MAIN(ProjectStorageTests)
#include "ProjectStorageTests.moc"
