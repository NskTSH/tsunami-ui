#include "LegacyWorkspaceJson.h"
#include "SharedScenarioStorageFixtures_p.h"
#include "model/Hdf5ProjectArchive.h"
#include "model/ProjectAssetPromotion.h"
#include "model/ProjectArchive.h"
#include "model/WorkspaceScenarioStorage_p.h"

#include <QJsonDocument>
#include <QStandardPaths>
#include <QThreadPool>
#include <QtTest>

#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#endif

using namespace SharedScenarioStorageFixtures;

class SharedScenarioStorageTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void coldRoundTripPreservesOriginalOpaquePreparedMeshAndResults_data();
    void coldRoundTripPreservesOriginalOpaquePreparedMeshAndResults();
    void embeddedInputsKeepResultsExternal_data();
    void embeddedInputsKeepResultsExternal();
    void externalOfflineSourcesStayRepairableWithExpectedBindings();
    void unfinishedDraftDoesNotRequireCanonicalExport_data();
    void unfinishedDraftDoesNotRequireCanonicalExport();
    void conflictingSameLocatorBindingsFailWithoutPublication();
    void malformedRegisteredPathsAndReportsPreserveOutput_data();
    void malformedRegisteredPathsAndReportsPreserveOutput();
    void embeddedMissingChangedAndWrongSizePreservePlanAndDestination();
    void archivePayloadCannotReplaceWorkspaceExpectedIdentity_data();
    void archivePayloadCannotReplaceWorkspaceExpectedIdentity();
    void sourceRetentionAndDurablePromotionSurviveLastMountOwner();
    void missingManagedTypedSourceCannotBecomeAnOrdinaryExternalLink();
    void managedNonRasterChildFailureIsAtomic_data();
    void managedNonRasterChildFailureIsAtomic();
    void managedNonRasterPostCopyIdentityIsChecked_data();
    void managedNonRasterPostCopyIdentityIsChecked();
    void managedNonRasterWithoutDeclaredHashHasExactPromotedBytes();
    void internalNonRasterArchiveReferenceIsChecked_data();
    void internalNonRasterArchiveReferenceIsChecked();
    void externalTaggedNonRasterRemainsRepairable_data();
    void externalTaggedNonRasterRemainsRepairable();
    void growingManagedSourceStopsAtCapturedFingerprintBound();
    void embeddingBudgetIsDistinctFromOfflineExternalExpectation_data();
    void embeddingBudgetIsDistinctFromOfflineExternalExpectation();
    void legacyAbsentBindingsAndSchemaFiveRemainReadable();
};

void SharedScenarioStorageTests::coldRoundTripPreservesOriginalOpaquePreparedMeshAndResults_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("external-json") << static_cast<int>(ProjectStorageMode::ExternalLinks);
    QTest::newRow("zip64-all") << static_cast<int>(ProjectStorageMode::EmbeddedAll);
    QTest::newRow("hdf5-all") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedAll);
}

void SharedScenarioStorageTests::coldRoundTripPreservesOriginalOpaquePreparedMeshAndResults()
{
    QFETCH(int, mode);
    const auto storage = static_cast<ProjectStorageMode>(mode);
    Root root; Fixture fixture; QString error;
    const QString work = root.path("work"); QVERIFY2(Create(work, fixture, &error), qPrintable(error));
    QVERIFY(!fixture.meshBytes.isEmpty());
    const auto model = fixture.document.modelDraft().fingerprint();
    const QString destination = storage == ProjectStorageMode::ExternalLinks ? QDir(work).filePath("workspace.json") : root.path("workspace.tsunamiproj");
    {
        ProjectStoragePlan plan;
        QVERIFY2(ProjectStorage::prepare(fixture.document, {}, destination, storage, plan, &error), qPrintable(error));
        QVERIFY2(ProjectStorage::write(plan, destination, &error), qPrintable(error));
        QVERIFY(ProjectionSlotsEmpty(plan.publishedDocument));
        for (const auto& file : plan.files) QVERIFY(!file.archivePath.endsWith("source-config.json"));
    }
    QString reopen = destination;
    if (storage == ProjectStorageMode::ExternalLinks) {
        QVERIFY(QDir(root.directory.path()).rename("work", "moved"));
        reopen = root.path("moved/workspace.json");
    } else {
        QVERIFY(QDir(work).removeRecursively());
        QVERIFY(!QFileInfo::exists(fixture.original));
    }
    ProjectStorageDocument loaded;
    QVERIFY2(ProjectStorage::read(reopen, loaded, &error, {}, root.path("cache")), qPrintable(error));
    QVERIFY(loaded.document.scenarioDraft()); QVERIFY(ProjectionSlotsEmpty(loaded.document));
    QCOMPARE(loaded.document.modelDraft().fingerprint(), model);
    for (auto iterator = fixture.bindings.cbegin(); iterator != fixture.bindings.cend(); ++iterator) {
        const auto* layer = loaded.document.layer(iterator.key()); QVERIFY(layer); QVERIFY(layer->rasterSource);
        QCOMPARE(layer->rasterSource->fingerprint(), iterator.value().fingerprint());
        QCOMPARE(Sha(Read(layer->sourcePath)), iterator.value().sourceSha256);
    }
    QCOMPARE(Read(loaded.document.layer("roughness")->sourcePath), fixture.roughnessBytes);
    QCOMPARE(Read(loaded.document.layer("faces")->sourcePath), fixture.facesBytes);
    const auto& configuration = loaded.document.scenarioDraft()->configuration;
    QCOMPARE(configuration.value("provider_unknown"), fixture.document.scenarioDraft()->configuration.value("provider_unknown"));
    QCOMPARE(configuration.value("output").toObject().value("directory"), QJsonValue("unchanged-relative-output"));
    const QString report = configuration.value("coastal_data").toObject().value("vertical_datum_transformations").toArray()[0]
        .toObject().value("report").toObject().value("path").toString();
    QCOMPARE(Read(report), fixture.reportBytes);
    const QString preparedPath = NonRasterPath(loaded.document, "prepared_domain");
    QCOMPARE(Read(preparedPath), fixture.preparedBytes);
    const auto prepared = PreparedDomain::load(preparedPath, &error); QVERIFY2(prepared, qPrintable(error));
    QCOMPARE(prepared->rows, 2); QCOMPARE(prepared->columns, 3);
    QCOMPARE(prepared->sourceSha256, fixture.bindings.value("terrain").sourceSha256);
    QCOMPARE(prepared->sourcePath, fixture.original); // historical provenance is not rewritten
    QCOMPARE(Read(prepared->meshPath), fixture.meshBytes);
    QCOMPARE(loaded.document.layer("terrain")->rasterSource->terrain->metadata.rows, 4);
    QCOMPARE(loaded.document.layer("terrain")->rasterSource->terrain->metadata.columns, 4);
    QVERIFY(!ProjectStorage::sameFilePath(loaded.document.layer("terrain")->sourcePath, prepared->gridPath));
    const auto terminal = TerminalRunManifest::load(loaded.document.execution().resultDirectory, "shared-storage-fixture");
    QVERIFY2(terminal.isValid(), qPrintable(terminal.error())); QCOMPARE(terminal.artifacts().size(), qsizetype{2});
    QCOMPARE(Read(QDir(loaded.document.execution().resultDirectory).filePath("buildings/captured.json")), fixture.buildingBytes);
    loaded = {}; QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

void SharedScenarioStorageTests::embeddedInputsKeepResultsExternal_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("zip64-inputs") << static_cast<int>(ProjectStorageMode::EmbeddedInputs);
    QTest::newRow("hdf5-inputs") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedInputs);
}

void SharedScenarioStorageTests::embeddedInputsKeepResultsExternal()
{
    QFETCH(int, mode);
    Root root; Fixture fixture; QString error;
    QVERIFY2(Create(root.path("work"), fixture, &error), qPrintable(error));
    const QString destination = root.path("inputs.tsunamiproj");
    {
        ProjectStoragePlan plan;
        QVERIFY2(ProjectStorage::prepare(fixture.document, {}, destination, static_cast<ProjectStorageMode>(mode), plan, &error), qPrintable(error));
        for (const auto& file : plan.files) QVERIFY(!ProjectStorage::sameFilePath(file.sourcePath, QDir(fixture.results).filePath("run_manifest.json")));
        QVERIFY2(ProjectStorage::write(plan, destination, &error), qPrintable(error));
    }
    QVERIFY(QDir(QDir(fixture.root).filePath("inputs")).removeRecursively());
    QVERIFY(QDir(QDir(fixture.root).filePath("prepared")).removeRecursively());
    QVERIFY(QDir(QDir(fixture.root).filePath("reports")).removeRecursively());
    ProjectStorageDocument loaded;
    QVERIFY2(ProjectStorage::read(destination, loaded, &error, {}, root.path("cache")), qPrintable(error));
    QCOMPARE(Read(loaded.document.layer("roughness")->sourcePath), fixture.roughnessBytes);
    QCOMPARE(loaded.document.execution().resultDirectory, fixture.results);
    QVERIFY(TerminalRunManifest::load(fixture.results, "shared-storage-fixture").isValid());
    QVERIFY(PreparedDomain::load(NonRasterPath(loaded.document, "prepared_domain"), &error));
    loaded = {}; QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

void SharedScenarioStorageTests::externalOfflineSourcesStayRepairableWithExpectedBindings()
{
    Root root; Fixture fixture; QString error;
    QVERIFY2(Create(root.path("work"), fixture, &error, false), qPrintable(error));
    QVERIFY(QDir(fixture.root).removeRecursively());
    ProjectStoragePlan plan; const QString destination = root.path("offline.json");
    QVERIFY2(ProjectStorage::prepare(fixture.document, {}, destination, ProjectStorageMode::ExternalLinks, plan, &error), qPrintable(error));
    QVERIFY(plan.files.isEmpty()); QVERIFY2(ProjectStorage::write(plan, destination, &error), qPrintable(error));
    ProjectStorageDocument loaded;
    QVERIFY2(ProjectStorage::read(destination, loaded, &error), qPrintable(error));
    QVERIFY(loaded.document.scenarioDraft()); QVERIFY(ProjectionSlotsEmpty(loaded.document));
    for (auto iterator = fixture.bindings.cbegin(); iterator != fixture.bindings.cend(); ++iterator) {
        const auto* layer = loaded.document.layer(iterator.key()); QVERIFY(layer); QVERIFY(layer->rasterSource);
        QVERIFY(!QFileInfo::exists(layer->sourcePath));
        QCOMPARE(layer->rasterSource->fingerprint(), iterator.value().fingerprint());
    }
    // Metadata survival is not fresh file/numerical admission. No reader was
    // used to replace missing opaque bytes with zeros, defaults or terrain.
}

void SharedScenarioStorageTests::unfinishedDraftDoesNotRequireCanonicalExport_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("external") << static_cast<int>(ProjectStorageMode::ExternalLinks);
    QTest::newRow("zip64") << static_cast<int>(ProjectStorageMode::EmbeddedInputs);
    QTest::newRow("hdf5") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedInputs);
}

void SharedScenarioStorageTests::unfinishedDraftDoesNotRequireCanonicalExport()
{
    QFETCH(int, mode);
    Root root; QString error; WorkspaceDocument document;
    QVERIFY(document.setParameterSnapshot(DefaultParameterSnapshot(), &error));
    WorkspaceScenarioDraft draft; draft.scenarioId = "unfinished"; draft.configuration = ScenarioDocument::newCoastalConfiguration();
    QVERIFY2(document.setScenarioDraft(draft, &error), qPrintable(error));
    auto profile = document.runProfile(); profile.inputMode = RunInputMode::CanonicalConfig;
    // Defense during old/new UI transition. Production B adoption clears this
    // field; C must not traverse an unused origin when shared authoring exists.
    profile.canonicalConfigPath = root.path("missing-previous-origin.json");
    QVERIFY(document.setRunProfile(profile, &error));
    ProjectStoragePlan plan; const QString destination = root.path("unfinished.tsunamiproj");
    QVERIFY2(ProjectStorage::prepare(document, {}, destination, static_cast<ProjectStorageMode>(mode), plan, &error), qPrintable(error));
    QVERIFY2(ProjectStorage::write(plan, destination, &error), qPrintable(error));
    ProjectStorageDocument loaded;
    QVERIFY2(ProjectStorage::read(destination, loaded, &error, {}, root.path("cache")), qPrintable(error));
    QVERIFY(loaded.document.scenarioDraft()); QVERIFY(loaded.document.scenarioDraft()->rasterInputs.isEmpty());
    QJsonObject execution;
    QVERIFY(!loaded.document.scenarioDraft()->materialize({}, execution, &error)); // still incomplete for Run
    loaded = {}; QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

void SharedScenarioStorageTests::conflictingSameLocatorBindingsFailWithoutPublication()
{
    Root root; Fixture fixture; QString error;
    QVERIFY2(Create(root.path("work"), fixture, &error, false), qPrintable(error));
    auto alias = *fixture.document.layer("terrain"); alias.id = "conflicting-terrain"; alias.name = alias.id;
    alias.rasterSource->terrain->horizontalCrs = "A different explicit declaration";
    QVERIFY(fixture.document.upsertLayer(alias, &error));
    QVERIFY(fixture.document.validate(&error)); // pure type validity is distinct from same-locator storage alias safety
    ProjectStoragePlan output; output.workspaceBytes = "keep previous plan";
    const QString destination = root.path("keep.json"); QVERIFY(Write(destination, "keep destination"));
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, destination, ProjectStorageMode::ExternalLinks, output, &error));
    QVERIFY(error.contains("conflicting")); QCOMPARE(output.workspaceBytes, QByteArray("keep previous plan"));
    QCOMPARE(Read(destination), QByteArray("keep destination"));
}

void SharedScenarioStorageTests::malformedRegisteredPathsAndReportsPreserveOutput_data()
{
    QTest::addColumn<QString>("mutation");
    QTest::newRow("path-type") << QStringLiteral("path-type");
    QTest::newRow("sha-shape") << QStringLiteral("sha-shape");
    QTest::newRow("path-budget") << QStringLiteral("path-budget");
    QTest::newRow("report-type") << QStringLiteral("report-type");
}

void SharedScenarioStorageTests::malformedRegisteredPathsAndReportsPreserveOutput()
{
    QFETCH(QString, mutation);
    Root root; Fixture fixture; QString error;
    QVERIFY2(Create(root.path("work"), fixture, &error, false), qPrintable(error));
    auto draft = *fixture.document.scenarioDraft();
    if (mutation == "report-type") {
        auto coastal = draft.configuration.value("coastal_data").toObject();
        coastal.insert("vertical_datum_transformations", QJsonArray{QJsonObject{{"report", QJsonArray{1, 2}}}});
        draft.configuration.insert("coastal_data", coastal);
    } else {
        auto inputs = draft.configuration.value("inputs").toArray();
        QJsonObject input{{"role", "support_report"}, {"path", fixture.report}, {"sha256", Sha(fixture.reportBytes)}};
        if (mutation == "path-type") input.insert("path", QJsonArray{fixture.report});
        else if (mutation == "sha-shape") input.insert("sha256", "not-a-digest");
        else input.insert("path", QString(4097, QLatin1Char('p')));
        inputs.append(input); draft.configuration.insert("inputs", inputs);
    }
    QVERIFY2(fixture.document.setScenarioDraft(draft, &error), qPrintable(error));
    const auto before = fixture.document.encode(&error); QVERIFY(!before.isEmpty());
    ProjectStoragePlan output; output.workspaceBytes = "previous plan";
    const QString destination = root.path("kept.json"); QVERIFY(Write(destination, "previous destination"));
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, destination, ProjectStorageMode::ExternalLinks, output, &error));
    QVERIFY(!error.isEmpty()); QCOMPARE(output.workspaceBytes, QByteArray("previous plan"));
    QCOMPARE(Read(destination), QByteArray("previous destination")); QCOMPARE(fixture.document.encode(), before);
}

void SharedScenarioStorageTests::embeddedMissingChangedAndWrongSizePreservePlanAndDestination()
{
    Root root; Fixture fixture; QString error;
    QVERIFY2(Create(root.path("work"), fixture, &error, false), qPrintable(error));
    const QString destination = root.path("keep.tsunamiproj"); QVERIFY(Write(destination, "kept destination"));
    for (const QString& mutation : {QStringLiteral("missing"), QStringLiteral("sha"), QStringLiteral("size")}) {
        QVERIFY(QFile::remove(fixture.roughness));
        if (mutation != "missing") {
            QByteArray replacement = fixture.roughnessBytes;
            if (mutation == "sha") replacement[0] = static_cast<char>(replacement[0] ^ 1);
            else replacement.append('X');
            QVERIFY(Write(fixture.roughness, replacement));
        }
        ProjectStoragePlan output; output.workspaceBytes = "kept plan";
        QVERIFY(!ProjectStorage::prepare(fixture.document, {}, destination, ProjectStorageMode::Hdf5EmbeddedInputs, output, &error));
        QCOMPARE(output.workspaceBytes, QByteArray("kept plan")); QCOMPARE(Read(destination), QByteArray("kept destination"));
        if (QFileInfo::exists(fixture.roughness)) QVERIFY(QFile::remove(fixture.roughness));
        QVERIFY(Write(fixture.roughness, fixture.roughnessBytes));
    }
}

void SharedScenarioStorageTests::archivePayloadCannotReplaceWorkspaceExpectedIdentity_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("zip64") << static_cast<int>(ProjectStorageMode::EmbeddedInputs);
    QTest::newRow("hdf5") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedInputs);
}

void SharedScenarioStorageTests::archivePayloadCannotReplaceWorkspaceExpectedIdentity()
{
    QFETCH(int, mode);
    Root root; Fixture fixture; QString error;
    QVERIFY2(Create(root.path("work"), fixture, &error, false), qPrintable(error));
    const QString destination = root.path("wrong-binding.tsunamiproj");
    ProjectStoragePlan plan;
    QVERIFY2(ProjectStorage::prepare(fixture.document, {}, destination, static_cast<ProjectStorageMode>(mode), plan, &error), qPrintable(error));
    auto object = QJsonDocument::fromJson(plan.workspaceBytes).object();
    auto layers = object.value("layers").toArray();
    bool mutated = false;
    for (qsizetype index = 0; index < layers.size(); ++index) if (layers[index].toObject().value("id") == QJsonValue("roughness")) {
        auto layer = layers[index].toObject(); auto binding = layer.value("raster_source").toObject();
        binding.insert("source_sha256", QString(64, QLatin1Char('f'))); layer.insert("raster_source", binding); layers[index] = layer; mutated = true;
    }
    QVERIFY(mutated); object.insert("layers", layers); plan.workspaceBytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    QVERIFY2(ProjectStorage::write(plan, destination, &error), qPrintable(error)); // own container manifests remain internally consistent
    ProjectStorageDocument output; output.document.setName("kept document");
    QVERIFY(!ProjectStorage::read(destination, output, &error, {}, root.path("cache")));
    QVERIFY(error.contains("SHA")); QCOMPARE(output.document.name(), QStringLiteral("kept document"));
    plan = {}; QVERIFY(ProjectMountStore::waitForCleanup(10000));
    const QDir store(root.path("cache/.nsktsh-project-mounts-v1/workspaces"));
    QVERIFY(store.entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
}

void SharedScenarioStorageTests::sourceRetentionAndDurablePromotionSurviveLastMountOwner()
{
    Root root; QString error; ProjectMountLease lease;
    QVERIFY2(ProjectMountStore::beginPrivate(root.path("cache"), QString(64, QLatin1Char('a')), 1, 1024 * 1024,
        "hdf5", lease, &error), qPrintable(error));
    const QString mounted = lease->rootDirectory(); Fixture fixture;
    QVERIFY2(Create(mounted, fixture, &error, false), qPrintable(error));
    QVERIFY(ProjectMountStore::publishVerified(lease, &error));
    ProjectMountLeaseSet retained;
    QVERIFY2(ProjectStorage::retainDocumentSources(fixture.document, {}, retained, &error), qPrintable(error));
    lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(fixture.faces));
    const QString destination = root.path("durable.json");
    ProjectStoragePlan plan;
    QVERIFY2(ProjectStorage::prepare(fixture.document, {}, destination, ProjectStorageMode::ExternalLinks, plan, &error), qPrintable(error));
    QVERIFY2(ProjectStorage::write(plan, destination, &error), qPrintable(error));
    QVERIFY(plan.promotion); QVERIFY(!plan.promotion->directory().isEmpty());
    const auto expected = fixture.bindings.value("faces").fingerprint();
    plan = {}; retained.clear(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(!QFileInfo::exists(mounted));
    ProjectStorageDocument loaded;
    QVERIFY2(ProjectStorage::read(destination, loaded, &error), qPrintable(error));
    QCOMPARE(Read(loaded.document.layer("faces")->sourcePath), fixture.facesBytes);
    QCOMPARE(loaded.document.layer("faces")->rasterSource->fingerprint(), expected);
    QVERIFY(!loaded.document.layer("faces")->sourcePath.startsWith(mounted + '/'));
    QVERIFY(ProjectionSlotsEmpty(loaded.document));
}

void SharedScenarioStorageTests::missingManagedTypedSourceCannotBecomeAnOrdinaryExternalLink()
{
    Root root; QString error; ProjectMountLease lease;
    QVERIFY(ProjectMountStore::beginPrivate(root.path("cache"), QString(64, QLatin1Char('b')), 1, 1024 * 1024, "hdf5", lease, &error));
    Fixture fixture; QVERIFY2(Create(lease->rootDirectory(), fixture, &error, false), qPrintable(error));
    QVERIFY(ProjectMountStore::publishVerified(lease, &error)); QVERIFY(QFile::remove(fixture.faces));
    ProjectStoragePlan output; output.workspaceBytes = "unchanged";
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, root.path("must-not-publish.json"), ProjectStorageMode::ExternalLinks, output, &error));
    QCOMPARE(output.workspaceBytes, QByteArray("unchanged")); QVERIFY(!QFileInfo::exists(root.path("must-not-publish.json")));
    lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

void SharedScenarioStorageTests::managedNonRasterChildFailureIsAtomic_data()
{
    QTest::addColumn<QString>("role"); QTest::addColumn<QString>("mutation");
    for (const QString& role : {QStringLiteral("datum_report"), QStringLiteral("support_report")})
        for (const QString& mutation : {QStringLiteral("missing-child"), QStringLiteral("same-size-change"),
                QStringLiteral("directory-child"), QStringLiteral("declared-sha")})
            QTest::newRow(qPrintable(role + '-' + mutation)) << role << mutation;
}

void SharedScenarioStorageTests::managedNonRasterChildFailureIsAtomic()
{
    QFETCH(QString, role); QFETCH(QString, mutation);
    Root root; QString error; ProjectMountLease lease;
    QVERIFY(ProjectMountStore::beginPrivate(root.path("cache"), QString(64, QLatin1Char('d')), 1, 1024 * 1024, "hdf5", lease, &error));
    const QString mounted = lease->rootDirectory();
    std::weak_ptr<const ProjectMountHandle> observed = lease;
    Fixture fixture; QVERIFY2(Create(mounted, fixture, &error, false), qPrintable(error));
    QString support; QByteArray supportBytes; QVERIFY(AddSupportFile(fixture, support, supportBytes, &error));
    QVERIFY(ProjectMountStore::publishVerified(lease, &error));
    const QString child = RegisteredFilePath(fixture.document, role);
    const QByteArray bytes = role == "datum_report" ? fixture.reportBytes : supportBytes;
    if (mutation == "declared-sha")
        QVERIFY(SetRegisteredFile(fixture.document, role, child, QString(64, QLatin1Char('f')), &error));
    else {
        QVERIFY(QFile::remove(child));
        if (mutation == "same-size-change") { auto replacement = bytes; replacement[0] = static_cast<char>(replacement[0] ^ 1); QVERIFY(Write(child, replacement)); }
        else if (mutation == "directory-child") QVERIFY(QDir().mkdir(child));
    }
    // The root and all typed inputs are still live. This is specifically the
    // missing/changed registered child case, not a missing-root/raster test.
    QVERIFY(QFileInfo(mounted).isDir());
    for (const auto& layer : fixture.document.layers()) if (layer.rasterSource) {
        QVERIFY(QFileInfo(layer.sourcePath).isFile()); QCOMPARE(Sha(Read(layer.sourcePath)), layer.rasterSource->sourceSha256);
    }
    const auto before = fixture.document.encode(&error); QVERIFY(!before.isEmpty());
    const QString destination = root.path("kept.json"); QVERIFY(Write(destination, "previous destination"));
    QVERIFY(Write(root.path("tsunami-assets-preexisting/foreign.txt"), "previous generation"));
    const auto generations = QDir(root.path()).entryList({"tsunami-assets-*"}, QDir::Dirs | QDir::NoDotAndDotDot);
    ProjectStoragePlan output; output.workspaceBytes = "previous plan";
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, destination, ProjectStorageMode::ExternalLinks, output, &error));
    QVERIFY(!error.isEmpty()); QCOMPARE(output.workspaceBytes, QByteArray("previous plan"));
    QVERIFY(output.sourceLifetime.empty()); QVERIFY(!output.promotion);
    QCOMPARE(Read(destination), QByteArray("previous destination")); QCOMPARE(fixture.document.encode(), before);
    QVERIFY(QThreadPool::globalInstance()->waitForDone(10000));
    QCOMPARE(QDir(root.path()).entryList({"tsunami-assets-*"}, QDir::Dirs | QDir::NoDotAndDotDot), generations);
    QCOMPARE(Read(root.path("tsunami-assets-preexisting/foreign.txt")), QByteArray("previous generation"));
    QVERIFY(QFileInfo(mounted).isDir()); QCOMPARE(Read(fixture.faces), fixture.facesBytes);
    lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(observed.expired());
}

void SharedScenarioStorageTests::managedNonRasterPostCopyIdentityIsChecked_data()
{
    QTest::addColumn<QString>("role"); QTest::addColumn<bool>("declaredHash"); QTest::addColumn<bool>("growth");
    for (const QString& role : {QStringLiteral("datum_report"), QStringLiteral("support_report")})
        for (const bool declaredHash : {false, true}) for (const bool growth : {false, true})
            QTest::newRow(qPrintable(role + (declaredHash ? "-declared" : "-captured") + (growth ? "-growth" : "-same-size")))
                << role << declaredHash << growth;
}

void SharedScenarioStorageTests::managedNonRasterPostCopyIdentityIsChecked()
{
    QFETCH(QString, role); QFETCH(bool, declaredHash); QFETCH(bool, growth);
    Root root; QString error; ProjectMountLease lease;
    QVERIFY(ProjectMountStore::beginPrivate(root.path("cache"), QString(64, QLatin1Char('e')), 1, 1024 * 1024, "hdf5", lease, &error));
    const QString mounted = lease->rootDirectory(); std::weak_ptr<const ProjectMountHandle> observed = lease;
    Fixture fixture; QVERIFY2(Create(mounted, fixture, &error, false), qPrintable(error));
    QString support; QByteArray supportBytes; QVERIFY(AddSupportFile(fixture, support, supportBytes, &error));
    const QString child = RegisteredFilePath(fixture.document, role);
    const QByteArray bytes = role == "datum_report" ? fixture.reportBytes : supportBytes;
    QVERIFY(SetRegisteredFile(fixture.document, role, child, declaredHash ? Sha(bytes) : QString(), &error));
    QVERIFY(ProjectMountStore::publishVerified(lease, &error));
    bool mutated = false; QString copied; quint64 callbacks = 0;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase != "project_registered_source_hash" || ProjectStorage::sameFilePath(progress.item, child) ||
            QFileInfo(progress.item).fileName() != QFileInfo(child).fileName()) return;
        ++callbacks;
        if (mutated) return;
        copied = progress.item;
        auto replacement = bytes;
        if (growth) replacement.append('!'); else replacement[0] = static_cast<char>(replacement[0] ^ 1);
        const QDateTime previous = QFileInfo(copied).lastModified();
        mutated = Write(copied, replacement, false);
        // Make the same-size mutation observable even on millisecond stamps.
        QFile stamp(copied);
        mutated = mutated && stamp.open(QIODevice::ReadWrite) &&
            stamp.setFileTime(previous.addSecs(5), QFileDevice::FileModificationTime);
    }};
    const auto before = fixture.document.encode(&error); const QString destination = root.path("kept.json");
    QVERIFY(Write(destination, "previous destination"));
    QVERIFY(Write(root.path("tsunami-assets-preexisting/foreign.txt"), "previous generation"));
    ProjectStoragePlan output; output.workspaceBytes = "previous plan";
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, destination, ProjectStorageMode::ExternalLinks, output, &error, control));
    QVERIFY(mutated); QCOMPARE(callbacks, quint64{1}); QVERIFY(!error.isEmpty());
    QCOMPARE(output.workspaceBytes, QByteArray("previous plan")); QVERIFY(!output.promotion); QVERIFY(output.sourceLifetime.empty());
    QCOMPARE(Read(destination), QByteArray("previous destination")); QCOMPARE(fixture.document.encode(), before);
    QCOMPARE(Read(child), bytes); QCOMPARE(Read(fixture.faces), fixture.facesBytes);
    QVERIFY(QThreadPool::globalInstance()->waitForDone(10000));
    // Rollback cannot delete a generation whose bytes changed after copying.
    // It preserves that uncertain owned tree, and never publishes its locator.
    QVERIFY(QFileInfo(copied).isFile()); QVERIFY(Read(copied) != bytes);
    QCOMPARE(Read(root.path("tsunami-assets-preexisting/foreign.txt")), QByteArray("previous generation"));
    lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(observed.expired());
}

void SharedScenarioStorageTests::managedNonRasterWithoutDeclaredHashHasExactPromotedBytes()
{
    Root root; QString error; ProjectMountLease lease;
    QVERIFY(ProjectMountStore::beginPrivate(root.path("cache"), QString(64, QLatin1Char('9')), 1, 1024 * 1024, "hdf5", lease, &error));
    const QString mounted = lease->rootDirectory(); Fixture fixture;
    QVERIFY2(Create(mounted, fixture, &error, false), qPrintable(error));
    QString support; QByteArray supportBytes; QVERIFY(AddSupportFile(fixture, support, supportBytes, &error));
    QVERIFY(SetRegisteredFile(fixture.document, "datum_report", fixture.report, {}, &error));
    QVERIFY(SetRegisteredFile(fixture.document, "support_report", support, {}, &error));
    QVERIFY(ProjectMountStore::publishVerified(lease, &error));
    ProjectStoragePlan plan; const QString destination = root.path("promoted.json");
    QVERIFY2(ProjectStorage::prepare(fixture.document, {}, destination, ProjectStorageMode::ExternalLinks, plan, &error), qPrintable(error));
    QVERIFY2(ProjectStorage::write(plan, destination, &error), qPrintable(error));
    plan = {}; lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(!QFileInfo::exists(mounted));
    ProjectStorageDocument loaded; QVERIFY2(ProjectStorage::read(destination, loaded, &error), qPrintable(error));
    QCOMPARE(Read(RegisteredFilePath(loaded.document, "datum_report")), fixture.reportBytes);
    QCOMPARE(Read(RegisteredFilePath(loaded.document, "support_report")), supportBytes);
    QVERIFY(ProjectionSlotsEmpty(loaded.document));
}

void SharedScenarioStorageTests::internalNonRasterArchiveReferenceIsChecked_data()
{
    QTest::addColumn<int>("mode"); QTest::addColumn<QString>("role"); QTest::addColumn<QString>("mutation");
    for (const auto mode : {ProjectStorageMode::EmbeddedInputs, ProjectStorageMode::Hdf5EmbeddedInputs})
        for (const QString& role : {QStringLiteral("datum_report"), QStringLiteral("support_report")})
            for (const QString& mutation : {QStringLiteral("missing-child"), QStringLiteral("changed-payload"), QStringLiteral("declared-sha")})
                QTest::newRow(qPrintable((mode == ProjectStorageMode::Hdf5EmbeddedInputs ? QStringLiteral("hdf5-") : QStringLiteral("zip64-")) +
                    role + '-' + mutation)) << static_cast<int>(mode) << role << mutation;
}

void SharedScenarioStorageTests::internalNonRasterArchiveReferenceIsChecked()
{
    QFETCH(int, mode); QFETCH(QString, role); QFETCH(QString, mutation);
    Root root; Fixture fixture; QString error;
    QVERIFY2(Create(root.path("work"), fixture, &error, false), qPrintable(error));
    QString support; QByteArray supportBytes; QVERIFY(AddSupportFile(fixture, support, supportBytes, &error));
    const QString destination = root.path("invalid-reference.tsunamiproj"); ProjectStoragePlan plan;
    QVERIFY2(ProjectStorage::prepare(fixture.document, {}, destination, static_cast<ProjectStorageMode>(mode), plan, &error), qPrintable(error));
    WorkspaceDocument stored; QVERIFY(WorkspaceDocument::decode(plan.workspaceBytes, &stored, nullptr, &error));
    const QString internal = RegisteredFilePath(stored, role); QVERIFY(QDir::isRelativePath(internal)); QVERIFY(!internal.startsWith("external:"));
    bool found = false;
    for (qsizetype index = 0; index < plan.files.size(); ++index) if (plan.files[index].archivePath == internal) {
        found = true;
        if (mutation == "missing-child") plan.files.removeAt(index);
        else if (mutation == "changed-payload") {
            auto& entry = plan.files[index]; entry.bytes = role == "datum_report" ? fixture.reportBytes : supportBytes;
            entry.bytes[0] = static_cast<char>(entry.bytes[0] ^ 1);
            entry.inMemory = true; entry.sourcePath.clear(); entry.expectedSha256 = Sha(entry.bytes);
        }
        break;
    }
    QVERIFY(found);
    if (mutation == "declared-sha") {
        QVERIFY(SetRegisteredFile(stored, role, internal, QString(64, QLatin1Char('f')), &error));
        plan.workspaceBytes = stored.encode(&error); QVERIFY(!plan.workspaceBytes.isEmpty());
    }
    // Both writer/codec manifests are self-consistent. Only Workspace's own
    // registered child or expected SHA is inconsistent with that payload.
    QVERIFY2(ProjectStorage::write(plan, destination, &error), qPrintable(error));
    ProjectStorageDocument output; output.document.setName("previous document");
    QVERIFY(!ProjectStorage::read(destination, output, &error, {}, root.path("cache")));
    QVERIFY(!error.isEmpty()); QCOMPARE(output.document.name(), QStringLiteral("previous document"));
    QVERIFY(output.sourceLifetime.empty()); QVERIFY(output.assetDirectory.isEmpty());
    plan = {}; QVERIFY(ProjectMountStore::waitForCleanup(10000));
    const QDir store(root.path("cache/.nsktsh-project-mounts-v1/workspaces"));
    QVERIFY(store.entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
}

void SharedScenarioStorageTests::externalTaggedNonRasterRemainsRepairable_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("zip64") << static_cast<int>(ProjectStorageMode::EmbeddedInputs);
    QTest::newRow("hdf5") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedInputs);
}

void SharedScenarioStorageTests::externalTaggedNonRasterRemainsRepairable()
{
    QFETCH(int, mode);
    Root root; Fixture fixture; QString error;
    QVERIFY2(Create(root.path("work"), fixture, &error, false), qPrintable(error));
    const QString destination = root.path("external-report.tsunamiproj"); ProjectStoragePlan plan;
    QVERIFY(ProjectStorage::prepare(fixture.document, {}, destination, static_cast<ProjectStorageMode>(mode), plan, &error));
    WorkspaceDocument stored; QVERIFY(WorkspaceDocument::decode(plan.workspaceBytes, &stored, nullptr, &error));
    const QString offline = root.path("offline/missing-report.bin");
    QVERIFY(SetRegisteredFile(stored, "datum_report", "external:" + offline, QString(64, QLatin1Char('f')), &error));
    QVERIFY(SetRegisteredFile(stored, "support_report", "external:" + offline, {}, &error));
    plan.workspaceBytes = stored.encode(&error); QVERIFY(!plan.workspaceBytes.isEmpty());
    QVERIFY(ProjectStorage::write(plan, destination, &error));
    ProjectStorageDocument loaded; QVERIFY2(ProjectStorage::read(destination, loaded, &error, {}, root.path("cache")), qPrintable(error));
    QCOMPARE(RegisteredFilePath(loaded.document, "datum_report"), offline);
    QCOMPARE(RegisteredFilePath(loaded.document, "support_report"), offline); QVERIFY(!QFileInfo::exists(offline));
    loaded = {}; plan = {}; QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

void SharedScenarioStorageTests::growingManagedSourceStopsAtCapturedFingerprintBound()
{
    Root root; QString error; ProjectMountLease lease;
    QVERIFY(ProjectMountStore::beginPrivate(root.path("cache"), QString(64, QLatin1Char('c')), 1, 1024 * 1024, "hdf5", lease, &error));
    Fixture fixture; QVERIFY2(Create(lease->rootDirectory(), fixture, &error, false), qPrintable(error));
    QVERIFY(ProjectMountStore::publishVerified(lease, &error));
    bool grew = false; quint64 hashCallbacks = 0;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase != "asset-promotion-hash" || progress.item != fixture.faces) return;
        ++hashCallbacks;
        if (!grew) {
            QFile file(fixture.faces);
            grew = file.open(QIODevice::WriteOnly | QIODevice::Append) && file.write("unexpected-growth", 17) == 17 && file.flush();
        }
    }};
    ProjectStoragePlan output; output.workspaceBytes = "kept";
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, root.path("growing.json"), ProjectStorageMode::ExternalLinks, output, &error, control));
    QVERIFY(grew); QCOMPARE(hashCallbacks, quint64{1}); QCOMPARE(output.workspaceBytes, QByteArray("kept"));
    QVERIFY(error.contains("grew")); lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

void SharedScenarioStorageTests::embeddingBudgetIsDistinctFromOfflineExternalExpectation_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("zip64") << static_cast<int>(ProjectStorageMode::EmbeddedInputs);
    QTest::newRow("hdf5") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedInputs);
}

void SharedScenarioStorageTests::embeddingBudgetIsDistinctFromOfflineExternalExpectation()
{
    QFETCH(int, mode);
#ifndef Q_OS_WIN
    Q_UNUSED(mode);
    QSKIP("This fixture requires an explicitly sparse Windows file; no huge normal file is created.");
#else
    Root root; Fixture fixture; QString error;
    QVERIFY2(Create(root.path("work"), fixture, &error, false), qPrintable(error));
    const QString native = QDir::toNativeSeparators(fixture.original);
    HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(file != INVALID_HANDLE_VALUE);
    DWORD returned = 0; BY_HANDLE_FILE_INFORMATION attributes{};
    if (!DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) ||
        !GetFileInformationByHandle(file, &attributes) || !(attributes.dwFileAttributes & FILE_ATTRIBUTE_SPARSE_FILE)) {
        CloseHandle(file); QSKIP("Sparse-file support was not proven before extending the fixture.");
    }
    LARGE_INTEGER end{}; end.QuadPart = 17LL * 1024 * 1024 * 1024;
    const bool extended = SetFilePointerEx(file, end, nullptr, FILE_BEGIN) && SetEndOfFile(file);
    FILE_STANDARD_INFO standard{};
    const bool queried = GetFileInformationByHandleEx(file, FileStandardInfo, &standard, sizeof(standard));
    CloseHandle(file);
    QVERIFY(extended); QVERIFY(queried); QCOMPARE(standard.EndOfFile.QuadPart, end.QuadPart);
    QVERIFY(standard.AllocationSize.QuadPart <= 1024 * 1024); // physically tiny; no 17GiB resource/throughput claim
    auto layer = *fixture.document.layer("terrain"); layer.rasterSource->encodedBytes = static_cast<quint64>(end.QuadPart);
    // This is a deliberately stale/expected authoring identity. External Save
    // must preserve it, not claim fresh admission of these sparse file bytes.
    QVERIFY(fixture.document.upsertLayer(layer, &error));
    quint64 payloadCallbacks = 0;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (ProjectStorage::sameFilePath(progress.item, fixture.original) &&
            (progress.phase == "project_asset_hash" || progress.phase == "project_typed_source_hash")) ++payloadCallbacks;
    }};
    ProjectStoragePlan external;
    QVERIFY2(ProjectStorage::prepare(fixture.document, {}, root.path("large-expectation.json"),
        ProjectStorageMode::ExternalLinks, external, &error, control), qPrintable(error));
    QVERIFY(ProjectStorage::write(external, root.path("large-expectation.json"), &error));
    QCOMPARE(payloadCallbacks, quint64{0});
    ProjectStorageDocument loaded; QVERIFY(ProjectStorage::read(root.path("large-expectation.json"), loaded, &error));
    QCOMPARE(loaded.document.layer("terrain")->rasterSource->encodedBytes, static_cast<quint64>(end.QuadPart));
    ProjectStoragePlan unchanged; unchanged.workspaceBytes = "keep";
    QVERIFY(!ProjectStorage::prepare(fixture.document, {}, root.path("oversized-embedded.tsunamiproj"),
        static_cast<ProjectStorageMode>(mode), unchanged, &error, control));
    QCOMPARE(unchanged.workspaceBytes, QByteArray("keep")); QCOMPARE(payloadCallbacks, quint64{0});
    QVERIFY(error.contains("per-file size limit"));
#endif
}

void SharedScenarioStorageTests::legacyAbsentBindingsAndSchemaFiveRemainReadable()
{
    Root root; QString error; const QString path = root.path("source.asc");
    QVERIFY(Write(path, "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 2\n3 4\n"));
    WorkspaceDocument document; QVERIFY(document.setParameterSnapshot(DefaultParameterSnapshot(), &error));
    document.execution().bathymetryFile = path;
    WorkspaceLayerData layer; layer.id = "legacy-terrain"; layer.name = "Legacy"; layer.kind = WorkspaceLayerKind::Bathymetry; layer.sourcePath = path;
    QVERIFY(document.upsertLayer(layer, &error));
    auto encoded = QJsonDocument::fromJson(document.encode(&error)).object(); DropSchemaSevenFields(encoded); encoded.insert("schema_version", 5); encoded.remove("scenario_draft");
    auto layers = encoded.value("layers").toArray();
    for (qsizetype index = 0; index < layers.size(); ++index) { auto value = layers[index].toObject(); value.remove("raster_source"); layers[index] = value; }
    encoded.insert("layers", layers); const QString legacy = root.path("legacy.json"); QVERIFY(Write(legacy, QJsonDocument(encoded).toJson()));
    ProjectStorageDocument loaded; QVERIFY2(ProjectStorage::read(legacy, loaded, &error), qPrintable(error));
    QVERIFY(!loaded.document.scenarioDraft()); QVERIFY(!loaded.document.layer("legacy-terrain")->rasterSource);
    ProjectStoragePlan plan;
    QVERIFY2(ProjectStorage::prepare(loaded.document, legacy, root.path("legacy-copy.h5"), ProjectStorageMode::Hdf5EmbeddedInputs, plan, &error), qPrintable(error));
    QVERIFY(ProjectStorage::write(plan, root.path("legacy-copy.h5"), &error));
    loaded = {}; QVERIFY(ProjectStorage::read(root.path("legacy-copy.h5"), loaded, &error, {}, root.path("cache")));
    QCOMPARE(Read(loaded.document.execution().bathymetryFile), Read(path)); QVERIFY(!loaded.document.scenarioDraft());
    loaded = {}; plan = {}; QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

QTEST_GUILESS_MAIN(SharedScenarioStorageTests)
#include "SharedScenarioStorageTests.moc"
