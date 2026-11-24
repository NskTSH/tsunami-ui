#include "model/ProjectAssetPromotion.h"
#include "model/ProjectMountLease.h"
#include "model/ProjectStorage.h"
#include "model/RunRequest.h"
#include "model/ScenarioDocument.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QtTest>

#include <filesystem>

namespace {
QString Path(const QString& root, const QString& name) { return QDir(root).filePath(name); }
bool Write(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.read(1024 * 1024) : QByteArray(); }
QJsonObject Object(const QString& path) { return QJsonDocument::fromJson(Read(path)).object(); }
QByteArray Json(const QJsonObject& object) { return QJsonDocument(object).toJson(QJsonDocument::Indented); }
bool Start(const QString& cache, ProjectMountLease& lease, QString* error)
{ return ProjectMountStore::beginPrivate(cache, QString(64, 'a'), 7, 1024 * 1024, "hdf5", lease, error); }
bool Fixture(const QString& cache, ProjectMountLease& lease, QString* error)
{
    if (!Start(cache, lease, error)) return false;
    const auto root = lease->rootDirectory();
    return Write(Path(root, "inputs/depth.asc"), "depth-original") &&
        Write(Path(root, "inputs/original.par"), "parameter-original") &&
        Write(Path(root, "prepared/prepared_domain.json"), "{\"grid\":\"grid.bin\",\"sha256\":\"unchanged\"}") &&
        Write(Path(root, "prepared/grid.bin"), QByteArray::fromHex("0102030004")) &&
        Write(Path(root, "results/run_manifest.json"), "{\"artifacts\":[{\"path\":\"field.bin\"}],\"original\":true}") &&
        Write(Path(root, "results/field.bin"), QByteArray::fromHex("aabbccdd")) &&
        QDir().mkpath(Path(root, "empty-directory")) && ProjectMountStore::publishVerified(lease, error);
}
WorkspaceDocument Workspace(const QString& root)
{
    WorkspaceDocument doc;
    doc.execution().parameterFile = Path(root, "inputs/original.par");
    doc.execution().bathymetryFile = Path(root, "inputs/depth.asc");
    doc.execution().resultDirectory = Path(root, "results");
    doc.upsertLayer({"parameters", {}, WorkspaceLayerKind::Parameters, "Parameters", doc.execution().parameterFile, {}});
    doc.upsertLayer({"bathymetry", {}, WorkspaceLayerKind::Bathymetry, "Bathymetry", doc.execution().bathymetryFile, {}});
    doc.upsertLayer({"eta", {}, WorkspaceLayerKind::ResultField, "Eta", doc.execution().resultDirectory, "eta"});
    return doc;
}
RunRequest Request(const QString& destination, const QString& root)
{
    RunRequest request; request.runId = "promoted-run";
    request.requestDirectory = destination; request.packageDirectory = Path(destination, "new-results");
    request.legacyParametersPath = Path(root, "inputs/original.par"); request.bathymetryPath = Path(root, "inputs/depth.asc");
    return request;
}
QStringList Generations(const QString& parent)
{ return QDir(parent).entryList({"tsunami-assets-*"}, QDir::Dirs | QDir::NoDotAndDotDot); }
bool AwaitCleanup()
{ return QThreadPool::globalInstance()->waitForDone(10000) && ProjectMountStore::waitForCleanup(10000); }
}

class ProjectAssetPromotionTests : public QObject
{
    Q_OBJECT
private slots:
    void unmanagedLinksStayLinked();
    void externalCopySurvivesLastSourceLease();
    void embeddedPolicies_data();
    void embeddedPolicies();
    void outsideCanonicalClonePreservesPortsAndOriginalBytes();
    void editedScenarioAndPrivateSave();
    void crossPrivateScenarioLinkCannotBeSaved();
    void transactionOwnership_data();
    void transactionOwnership();
    void cancellationRollsBackAndLeavesOutputsUntouched();
    void sourceMutationRejectsMixedCopy();
    void linkAndSecretLocatorsRejected();
    void entryLimitRejectsBeforePublishing();
    void requestGuardAndDurableRoundTrip();
    void capturedCanonicalResolvesOriginalDirectory();
    void stagedCanonicalCannotBeSilentlyRewritten();
    void readOnlyOutputCannotPersist();
    void failedRequestWriteRollsBackUnreferencedCopy();
};

void ProjectAssetPromotionTests::unmanagedLinksStayLinked()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error;
    const auto input = Path(temporary.path(), "depth.asc"); QVERIFY(Write(input, "external"));
    WorkspaceDocument source; source.execution().bathymetryFile = input;
    WorkspaceDocument result; std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY2(ProjectAssetPromotion::prepareWorkspace(source, {}, Path(temporary.path(), "project.json"),
        ProjectStorageMode::ExternalLinks, result, promotion, &error), qPrintable(error));
    QCOMPARE(result.execution().bathymetryFile, input); QVERIFY(promotion->directory().isEmpty());
    QVERIFY(Generations(temporary.path()).isEmpty());
    RunRequest request = Request(temporary.path(), temporary.path());
    QVERIFY2(request.persist(&error), qPrintable(error));
    QCOMPARE(request.toJson().value("schema_version").toInt(), 7);
}

void ProjectAssetPromotionTests::externalCopySurvivesLastSourceLease()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    const auto root = lease->rootDirectory(); const auto source = Workspace(root);
    const auto prepared = Read(Path(root, "prepared/prepared_domain.json"));
    const auto manifest = Read(Path(root, "results/run_manifest.json"));
    WorkspaceDocument result; std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY2(ProjectAssetPromotion::prepareWorkspace(source, {}, Path(temporary.path(), "saved.json"),
        ProjectStorageMode::ExternalLinks, result, promotion, &error), qPrintable(error));
    QVERIFY(!promotion->directory().isEmpty());
    const auto ownedRoot = QFileInfo(result.execution().bathymetryFile).absoluteDir().absolutePath() + "/..";
    QCOMPARE(Read(result.execution().bathymetryFile), QByteArray("depth-original"));
    QCOMPARE(Read(Path(result.execution().resultDirectory, "run_manifest.json")), manifest);
    QCOMPARE(Read(Path(ownedRoot, "prepared/prepared_domain.json")), prepared);
    QCOMPARE(Read(Path(ownedRoot, "prepared/grid.bin")), QByteArray::fromHex("0102030004"));
    QVERIFY(QFileInfo(Path(ownedRoot, "empty-directory")).isDir());
    QCOMPARE(result.execution().parameterFile, result.layer("parameters")->sourcePath);
    QCOMPARE(source.execution().bathymetryFile, Path(root, "inputs/depth.asc"));
    promotion->beginPublication(); promotion->commit(); promotion.reset(); lease.reset();
    QVERIFY(AwaitCleanup()); QVERIFY(!QFileInfo::exists(root));
    QCOMPARE(Read(result.execution().bathymetryFile), QByteArray("depth-original"));
    QCOMPARE(Read(Path(result.execution().resultDirectory, "run_manifest.json")), manifest);
}

void ProjectAssetPromotionTests::embeddedPolicies_data()
{
    QTest::addColumn<int>("mode"); QTest::addColumn<bool>("linkedResults");
    QTest::newRow("zip-inputs") << int(ProjectStorageMode::EmbeddedInputs) << true;
    QTest::newRow("hdf5-inputs") << int(ProjectStorageMode::Hdf5EmbeddedInputs) << true;
    QTest::newRow("zip-all") << int(ProjectStorageMode::EmbeddedAll) << false;
    QTest::newRow("hdf5-all") << int(ProjectStorageMode::Hdf5EmbeddedAll) << false;
}
void ProjectAssetPromotionTests::embeddedPolicies()
{
    QFETCH(int, mode); QFETCH(bool, linkedResults);
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    const auto source = Workspace(lease->rootDirectory()); WorkspaceDocument result;
    std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY2(ProjectAssetPromotion::prepareWorkspace(source, {}, Path(temporary.path(), "saved.project"),
        static_cast<ProjectStorageMode>(mode), result, promotion, &error), qPrintable(error));
    // These historical locators are not embedded by Collector, even in All.
    QVERIFY(result.execution().parameterFile != source.execution().parameterFile);
    QCOMPARE(result.layer("parameters")->sourcePath, result.execution().parameterFile);
    QCOMPARE(result.execution().bathymetryFile, source.execution().bathymetryFile);
    QCOMPARE(result.layer("bathymetry")->sourcePath, source.layer("bathymetry")->sourcePath);
    QCOMPARE(result.execution().resultDirectory != source.execution().resultDirectory, linkedResults);
    QCOMPARE(result.layer("eta")->sourcePath, result.execution().resultDirectory);
    const auto directory = promotion->directory(); promotion.reset(); QVERIFY(AwaitCleanup());
    QVERIFY(!QFileInfo::exists(directory));
}

void ProjectAssetPromotionTests::outsideCanonicalClonePreservesPortsAndOriginalBytes()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    const auto root = lease->rootDirectory(), sourceConfig = Path(temporary.path(), "original/config.json");
    QVERIFY(Write(Path(temporary.path(), "original/external.asc"), "user-linked"));
    const auto prepared = Path(root, "prepared/prepared_domain.json");
    const QJsonObject asset{{"path", prepared}, {"sha256", "same-hash"}};
    const QJsonObject report{{"path", Path(root, "prepared/grid.bin")}};
    const QJsonObject coastalData{
        {"topobathymetry", QJsonObject{{"asset", asset}}},
        {"vertical_datum_transformations", QJsonArray{QJsonObject{{"report", report}}}}};
    const QJsonObject config{
        {"inputs", QJsonArray{asset, QJsonObject{{"path", "external.asc"}}}},
        {"coastal_data", coastalData},
        {"source", QJsonObject{{"path", "historical/private/provenance.asc"}}},
        {"output", QJsonObject{{"directory", "untouched-results"}}}};
    const auto original = Json(config); QVERIFY(Write(sourceConfig, original));
    WorkspaceDocument source; auto profile = source.runProfile(); profile.inputMode = RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = sourceConfig; QVERIFY(source.setRunProfile(profile, &error));
    WorkspaceDocument result; std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY2(ProjectAssetPromotion::prepareWorkspace(source, {}, Path(temporary.path(), "saved.project"),
        ProjectStorageMode::ExternalLinks, result, promotion, &error), qPrintable(error));
    QVERIFY(result.runProfile().canonicalConfigPath != sourceConfig);
    QCOMPARE(Read(sourceConfig), original);
    const auto clone = Object(result.runProfile().canonicalConfigPath);
    const auto inputs = clone.value("inputs").toArray();
    const auto copiedPrepared = inputs.at(0).toObject().value("path").toString();
    QCOMPARE(Read(copiedPrepared), Read(prepared));
    QCOMPARE(inputs.at(0).toObject().value("sha256").toString(), QString("same-hash"));
    QCOMPARE(inputs.at(1).toObject().value("path").toString(), Path(temporary.path(), "original/external.asc"));
    QCOMPARE(clone.value("source"), config.value("source")); QCOMPARE(clone.value("output"), config.value("output"));
    const auto coastal = clone.value("coastal_data").toObject();
    QCOMPARE(coastal.value("topobathymetry").toObject().value("asset").toObject().value("path").toString(), copiedPrepared);
    QCOMPARE(Read(coastal.value("vertical_datum_transformations").toArray().at(0).toObject().value("report").toObject().value("path").toString()),
        Read(Path(root, "prepared/grid.bin")));
    promotion->commit();
}

void ProjectAssetPromotionTests::editedScenarioAndPrivateSave()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    const auto root = lease->rootDirectory(), source = Path(root, "config.json");
    QJsonObject edited{{"inputs", QJsonArray{QJsonObject{{"path", "inputs/depth.asc"}}}}, {"editor_value", 73},
        {"provenance", QJsonObject{{"path", "unfollowed/history.asc"}}}};
    QJsonObject result; std::shared_ptr<ProjectAssetPromotion> privateSave;
    QVERIFY2(ProjectAssetPromotion::prepareScenario(edited, source, Path(root, "edited.json"), result, privateSave, &error), qPrintable(error));
    QCOMPARE(result, edited); QVERIFY(privateSave->directory().isEmpty());
    QJsonObject durable; std::shared_ptr<ProjectAssetPromotion> exported;
    QVERIFY2(ProjectAssetPromotion::prepareScenario(edited, source, Path(temporary.path(), "export.json"), durable, exported, &error), qPrintable(error));
    QCOMPARE(durable.value("editor_value").toInt(), 73); QCOMPARE(durable.value("provenance"), edited.value("provenance"));
    const auto promoted = durable.value("inputs").toArray().at(0).toObject().value("path").toString();
    QCOMPARE(Read(promoted), QByteArray("depth-original"));
    exported->commit(); exported.reset(); lease.reset(); QVERIFY(AwaitCleanup());
    QVERIFY(QFileInfo::exists(root)); // Private editor save still owns its source.
    privateSave.reset(); QVERIFY(AwaitCleanup()); QVERIFY(!QFileInfo::exists(root));
    QCOMPARE(Read(promoted), QByteArray("depth-original"));
}

void ProjectAssetPromotionTests::crossPrivateScenarioLinkCannotBeSaved()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error;
    const auto cache = Path(temporary.path(), "cache");
    ProjectMountLease source, destination;
    QVERIFY2(Fixture(cache, source, &error), qPrintable(error));
    QVERIFY2(Fixture(cache, destination, &error), qPrintable(error));
    const auto sourceConfig = Path(source->rootDirectory(), "source.json");
    const auto target = Path(destination->rootDirectory(), "target.json");
    const QJsonObject input{{"inputs", QJsonArray{QJsonObject{{"path", "inputs/depth.asc"}}}}};
    const QJsonObject original{{"value", 1}};
    auto result = original;
    std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY(!ProjectAssetPromotion::prepareScenario(input, sourceConfig, target, result, promotion, &error));
    QVERIFY(error.contains("another private workspace"));
    QVERIFY(!promotion);
    QCOMPARE(result, original);
    QVERIFY(!QFileInfo::exists(target));
}

void ProjectAssetPromotionTests::transactionOwnership_data()
{
    QTest::addColumn<int>("action"); QTest::addColumn<bool>("retained");
    QTest::newRow("ordinary-unpublished-failure") << 0 << false;
    QTest::newRow("ambiguous-publication-attempt") << 1 << true;
    QTest::newRow("committed-generation") << 2 << true;
    QTest::newRow("user-edited-new-generation") << 3 << true;
}
void ProjectAssetPromotionTests::transactionOwnership()
{
    QFETCH(int, action); QFETCH(bool, retained);
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    WorkspaceDocument result; std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY2(ProjectAssetPromotion::prepareWorkspace(Workspace(lease->rootDirectory()), {}, Path(temporary.path(), "saved.json"),
        ProjectStorageMode::ExternalLinks, result, promotion, &error), qPrintable(error));
    const auto directory = promotion->directory();
    if (action == 1) promotion->beginPublication();
    if (action == 2) promotion->commit();
    if (action == 3) QVERIFY(Write(result.execution().bathymetryFile, "user-edit"));
    promotion.reset(); QVERIFY(AwaitCleanup()); QCOMPARE(QFileInfo::exists(directory), retained);
    QCOMPARE(Read(Path(lease->rootDirectory(), "inputs/depth.asc")), QByteArray("depth-original"));
}

void ProjectAssetPromotionTests::cancellationRollsBackAndLeavesOutputsUntouched()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    bool cancelled = false; LoadControl control;
    control.cancelled = [&] { return cancelled; };
    control.progress = [&](const LoadProgress& progress) { if (progress.phase == "asset-promotion-copy") cancelled = true; };
    WorkspaceDocument result; result.setName("unchanged-result"); std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY(!ProjectAssetPromotion::prepareWorkspace(Workspace(lease->rootDirectory()), {}, Path(temporary.path(), "saved.json"),
        ProjectStorageMode::ExternalLinks, result, promotion, &error, control));
    QVERIFY(error.contains("cancel", Qt::CaseInsensitive)); QCOMPARE(result.name(), QString("unchanged-result")); QVERIFY(!promotion);
    QVERIFY(AwaitCleanup()); QVERIFY(Generations(temporary.path()).isEmpty());
    QCOMPARE(Read(Path(lease->rootDirectory(), "inputs/depth.asc")), QByteArray("depth-original"));
}

void ProjectAssetPromotionTests::sourceMutationRejectsMixedCopy()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    bool changed = false; LoadControl control;
    const auto source = Path(lease->rootDirectory(), "inputs/depth.asc");
    control.progress = [&](const LoadProgress& progress) {
        if (!changed && progress.phase == "asset-promotion-copy") { changed = true; Write(source, "depth-mutated!"); }
    };
    WorkspaceDocument result; std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY(!ProjectAssetPromotion::prepareWorkspace(Workspace(lease->rootDirectory()), {}, Path(temporary.path(), "saved.json"),
        ProjectStorageMode::ExternalLinks, result, promotion, &error, control));
    QVERIFY(changed); QVERIFY(!promotion); QVERIFY(AwaitCleanup()); QVERIFY(Generations(temporary.path()).isEmpty());
    QCOMPARE(Read(source), QByteArray("depth-mutated!"));
}

void ProjectAssetPromotionTests::linkAndSecretLocatorsRejected()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    auto source = Workspace(lease->rootDirectory());
    source.execution().bathymetryFile = Path(lease->rootDirectory(), "secrets/never-created.asc");
    WorkspaceDocument result; std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY(!ProjectAssetPromotion::prepareWorkspace(source, {}, Path(temporary.path(), "saved.json"),
        ProjectStorageMode::ExternalLinks, result, promotion, &error));
    QVERIFY(error.contains("secret")); QVERIFY(Generations(temporary.path()).isEmpty());
    const auto link = Path(lease->rootDirectory(), "linked-inputs"); std::error_code linkError;
    std::filesystem::create_directory_symlink(std::filesystem::path(Path(lease->rootDirectory(), "inputs").toStdWString()),
        std::filesystem::path(link.toStdWString()), linkError);
    if (linkError) QSKIP("This host does not permit creating directory symlinks.");
    source = Workspace(lease->rootDirectory());
    QVERIFY(!ProjectAssetPromotion::prepareWorkspace(source, {}, Path(temporary.path(), "saved.json"),
        ProjectStorageMode::ExternalLinks, result, promotion, &error));
    QVERIFY(!promotion); QVERIFY(Generations(temporary.path()).isEmpty());
    QVERIFY(QFile::remove(link) || QDir().rmdir(link));
}

void ProjectAssetPromotionTests::entryLimitRejectsBeforePublishing()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Start(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    // The payload and its three generated entries fit exactly. Adding a
    // relocated canonical clone and its directories must fail before copying.
    QVERIFY(Write(Path(lease->rootDirectory(), "depth.asc"), "depth-original"));
    for (quint64 index = 0; index < ProjectAssetPromotion::MaximumEntries - 4; ++index)
        QVERIFY(QDir().mkdir(Path(lease->rootDirectory(), QString::number(index))));
    QVERIFY2(ProjectMountStore::publishVerified(lease, &error), qPrintable(error));
    WorkspaceDocument source; source.execution().resultDirectory = lease->rootDirectory();
    auto profile = source.runProfile();
    profile.inputMode = RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = Path(temporary.path(), "scenario.json");
    QVERIFY(Write(profile.canonicalConfigPath,
        Json(QJsonObject{{"inputs", QJsonArray{QJsonObject{{"path", Path(lease->rootDirectory(), "depth.asc")}}}}})));
    QVERIFY(source.setRunProfile(profile, &error));
    bool copied = false;
    LoadControl control;
    control.progress = [&](const LoadProgress& progress) {
        if (progress.phase == "asset-promotion-copy") copied = true;
    };
    WorkspaceDocument result; std::shared_ptr<ProjectAssetPromotion> promotion;
    QVERIFY(!ProjectAssetPromotion::prepareWorkspace(source, {}, Path(temporary.path(), "saved.json"),
        ProjectStorageMode::ExternalLinks, result, promotion, &error, control));
    QVERIFY(error.contains("limit")); QVERIFY(!copied);
    QVERIFY(AwaitCleanup()); QVERIFY(Generations(temporary.path()).isEmpty());
}

void ProjectAssetPromotionTests::requestGuardAndDurableRoundTrip()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    const auto root = lease->rootDirectory(); auto request = Request(temporary.path(), root);
    request.restartFromPackage = Path(root, "results");
    const auto restartManifest = Read(Path(request.restartFromPackage, "run_manifest.json"));
    QVERIFY(!request.persist(&error)); QVERIFY(error.contains("prepare", Qt::CaseInsensitive));
    QVERIFY(!QFileInfo::exists(request.requestDocumentPath()));
    QVERIFY2(request.prepareDurableInputs(&error), qPrintable(error));
    QVERIFY(request.bathymetryPath != Path(root, "inputs/depth.asc"));
    QVERIFY(request.restartFromPackage != Path(root, "results"));
    const auto wire = request.toJson(); QCOMPARE(wire.value("schema_version").toInt(), 7);
    QVERIFY2(request.persist(&error), qPrintable(error));
    RunRequest loaded; QVERIFY2(RunRequest::fromJson(Object(request.requestDocumentPath()), &loaded, &error), qPrintable(error));
    QCOMPARE(loaded.toJson(), wire); QVERIFY2(loaded.persist(&error), qPrintable(error));
    request = {}; lease.reset(); QVERIFY(AwaitCleanup()); QVERIFY(!QFileInfo::exists(root));
    QCOMPARE(Read(loaded.bathymetryPath), QByteArray("depth-original"));
    QCOMPARE(Read(loaded.legacyParametersPath), QByteArray("parameter-original"));
    QCOMPARE(Read(Path(loaded.restartFromPackage, "run_manifest.json")), restartManifest);
    QCOMPARE(Read(Path(loaded.restartFromPackage, "field.bin")), QByteArray::fromHex("aabbccdd"));
}

void ProjectAssetPromotionTests::capturedCanonicalResolvesOriginalDirectory()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    const auto root = lease->rootDirectory();
    const auto requestDirectory = Path(temporary.path(), "requests/new");
    const auto outsideInput = Path(temporary.path(), "external.asc");
    QVERIFY(Write(outsideInput, "external-original"));
    auto request = Request(requestDirectory, root);
    request.inputMode = RunInputMode::CanonicalConfig;
    request.legacyParametersPath.clear();
    request.bathymetryPath.clear();
    const auto capture = Path(requestDirectory, "source-config.json");
    request.canonicalConfigPath = capture;
    const auto config = QJsonObject{{"inputs", QJsonArray{
        QJsonObject{{"path", "prepared/prepared_domain.json"}},
        QJsonObject{{"path", QDir(root).relativeFilePath(outsideInput)}}}},
        {"output", QJsonObject{{"run_id", "old"}, {"directory", "old"}}}};
    const auto original = Json(config);
    QVERIFY(Write(capture, original));
    QVERIFY2(request.prepareDurableInputs(&error, {}, root), qPrintable(error));
    QVERIFY(request.canonicalConfigPath != capture);
    const auto promoted = Object(request.canonicalConfigPath).value("inputs").toArray();
    const auto prepared = promoted.at(0).toObject().value("path").toString();
    QCOMPARE(Read(prepared), Read(Path(root, "prepared/prepared_domain.json")));
    QCOMPARE(Read(Path(QFileInfo(prepared).absolutePath(), "grid.bin")), QByteArray::fromHex("0102030004"));
    QCOMPARE(promoted.at(1).toObject().value("path").toString(), outsideInput);
    QVERIFY2(request.stageCanonicalConfig(&error), qPrintable(error));
    QCOMPARE(Object(request.configPath()).value("inputs").toArray(), promoted);
    QVERIFY2(request.persist(&error), qPrintable(error));
    QCOMPARE(Read(capture), original);
    request = {}; lease.reset();
    QVERIFY(AwaitCleanup()); QVERIFY(!QFileInfo::exists(root));
    QVERIFY(QFileInfo(prepared).isFile());
}

void ProjectAssetPromotionTests::stagedCanonicalCannotBeSilentlyRewritten()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    auto request = Request(temporary.path(), lease->rootDirectory()); request.inputMode = RunInputMode::CanonicalConfig;
    const auto managedInput = request.bathymetryPath;
    request.legacyParametersPath.clear();
    request.bathymetryPath.clear();
    const auto sourceConfig = Path(temporary.path(), "source.json");
    request.canonicalConfigPath = sourceConfig;
    const auto original = Json(QJsonObject{{"inputs", QJsonArray{QJsonObject{{"path", managedInput}}}},
        {"output", QJsonObject{{"run_id", "old"}, {"directory", "old"}}}});
    QVERIFY(Write(request.canonicalConfigPath, original)); QVERIFY(Write(request.configPath(), original));
    QVERIFY(!request.prepareDurableInputs(&error)); QVERIFY(error.contains("before staging"));
    QCOMPARE(Read(request.configPath()), original); QCOMPARE(Read(sourceConfig), original);
    QVERIFY(!request.persist(&error)); QVERIFY(Generations(temporary.path()).isEmpty());
    QVERIFY(QFile::remove(request.configPath()));
    QVERIFY2(request.prepareDurableInputs(&error), qPrintable(error));
    QVERIFY2(request.stageCanonicalConfig(&error), qPrintable(error));
    const auto staged = Object(request.configPath());
    QCOMPARE(staged.value("output").toObject().value("run_id").toString(), request.runId);
    QCOMPARE(staged.value("output").toObject().value("directory").toString(), request.packageDirectory);
    const auto path = staged.value("inputs").toArray().at(0).toObject().value("path").toString();
    QCOMPARE(Read(path), QByteArray("depth-original")); QVERIFY(path != Path(lease->rootDirectory(), "inputs/depth.asc"));
    QVERIFY2(request.persist(&error), qPrintable(error));
    QCOMPARE(Read(sourceConfig), original);
    QCOMPARE(Object(request.canonicalConfigPath).value("inputs").toArray(), staged.value("inputs").toArray());
}

void ProjectAssetPromotionTests::readOnlyOutputCannotPersist()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error;
    auto request = Request(temporary.path(), temporary.path());
    request.packageDirectory = QStringLiteral("W:/uncreated-nsktsh-result");
    // The request itself writes only to the temporary directory even if this
    // guard regresses, so the test never attempts a write on the shared drive.
    QVERIFY(!request.persist(&error));
#ifdef Q_OS_WIN
    QVERIFY(error.contains("read-only"));
#endif
    QVERIFY(!QFileInfo::exists(request.requestDocumentPath()));
}

void ProjectAssetPromotionTests::failedRequestWriteRollsBackUnreferencedCopy()
{
    QTemporaryDir temporary; QVERIFY(temporary.isValid()); QString error; ProjectMountLease lease;
    QVERIFY2(Fixture(Path(temporary.path(), "cache"), lease, &error), qPrintable(error));
    {
        auto request = Request(temporary.path(), lease->rootDirectory());
        QVERIFY2(request.prepareDurableInputs(&error), qPrintable(error));
        QCOMPARE(Generations(temporary.path()).size(), 1);
        QVERIFY(QDir().mkdir(request.requestDocumentPath())); QVERIFY(!request.persist(&error));
    }
    QVERIFY(AwaitCleanup()); QVERIFY(Generations(temporary.path()).isEmpty());
    QCOMPARE(Read(Path(lease->rootDirectory(), "inputs/depth.asc")), QByteArray("depth-original"));
}

QTEST_GUILESS_MAIN(ProjectAssetPromotionTests)
#include "ProjectAssetPromotionTests.moc"
