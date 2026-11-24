// TASK-ONLY AUTHORED TESTS. NOT COMPILED / NOT EXECUTED / NOT INTEGRATED.
#include "SharedScenarioStorageFixtures_p.h"
#include "model/EngineeringAuthoring.h"
#include "model/ModelDraftJson_p.h"
#include "model/Hdf5ProjectArchive.h"
#include "model/Project.h"
#include "model/ProjectScenarioAdmission.h"
#include "model/ProjectStorage.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest>
#include <optional>
#include <type_traits>
#include <utility>

namespace {
using SharedScenarioStorageFixtures::Root;
using SharedScenarioStorageFixtures::Read;
using SharedScenarioStorageFixtures::Write;
using SharedScenarioStorageFixtures::Sha;

template<class Function>
auto OnWorker(Root& root, Function function) -> std::optional<std::invoke_result_t<Function>>
{
    auto future = QtConcurrent::run(std::move(function));
    QElapsedTimer timer; timer.start();
    while (!future.isFinished() && timer.elapsed() < 10000) QTest::qWait(5);
    if (!future.isFinished()) { root.preserve(); return {}; }
    return future.result();
}

BuildingModel Building(const QString& id = QStringLiteral("house-a"))
{
    BuildingModel value; value.id = id; value.name = "Synthetic storage fixture";
    value.horizontalCrs = "EPSG:32654"; value.verticalDatum = "MSL";
    value.footprint = {{0, 0}, {4, 0}, {4, 3}, {0, 3}};
    return value;
}

const QByteArray StructuralBytes = "{\"synthetic_storage_only\":true}\n";
const QByteArray SnapshotBytes = "SYNTHETIC_STORAGE_BYTES_NOT_AN_ADMITTED_LOAD_PACKAGE";

ModelDraft Model(const QString& structural, const QString& snapshot)
{
    ModelDraft value; const auto building = Building(); value.buildings = {building};
    RfDesignCase rf; rf.id = "wave-a"; rf.name = "Artificial recorded metadata";
    value.rfProfile.cases = {rf};
    StructuralModelAssetRef model;
    model.assetId = "asset-a"; model.modelId = "model-a"; model.modelRevision = "r1";
    model.asset = {structural, Sha(StructuralBytes), static_cast<quint64>(StructuralBytes.size())};
    EngineeringRecordedLoadSource recorded;
    const auto fake = [](char ch) { return QString(64, QLatin1Char(ch)); };
    recorded.runId = "synthetic-run"; recorded.runManifestSha256 = fake('a');
    recorded.datasetId = "building-loads"; recorded.objectId = building.id;
    recorded.geometrySha256 = fake('b'); recorded.rootBindingSha256 = fake('c');
    recorded.geometryArtifactSha256 = fake('d'); recorded.loadsArtifactSha256 = fake('e');
    recorded.authoringGeometrySha256 = QString::fromLatin1(engineeringGeometrySha256(building));
    recorded.horizontalCrs = building.horizontalCrs; recorded.verticalDatum = building.verticalDatum;
    recorded.timeGridSha256 = QString::fromLatin1(engineeringTimeGridSha256({0, 1, 2}, {0, 0.25, 1}));
    recorded.referenceXyzM = {2, 1.5, 0}; recorded.sampleCount = 3;
    recorded.firstCompletedStep = 0; recorded.lastCompletedStep = 2; recorded.firstTimeS = 0; recorded.lastTimeS = 1;
    EngineeringCaseBinding wave;
    wave.id = "wave"; wave.rfCaseId = rf.id; wave.kind = "recorded_object_loads";
    wave.actionId = "synthetic-action"; wave.basis = "Storage metadata test; no provider execution.";
    wave.loadSnapshot = EngineeringAssetLocator{snapshot, Sha(SnapshotBytes), static_cast<quint64>(SnapshotBytes.size())};
    wave.recorded = recorded;
    EngineeringObjectPlan plan; plan.objectId = building.id; plan.modelAssetId = model.assetId;
    plan.caseBindings = {wave};
    EngineeringDraft engineering; engineering.models = {model}; engineering.plans = {plan};
    value.engineering = engineering;
    return value;
}

QJsonObject RawModel(const ModelDraft& value)
{
    QJsonArray buildings; for (const auto& building : value.buildings) buildings.append(building.toJson());
    QJsonObject raw{{"schema_version", 1}, {"domain_preparation", value.domainPreparation},
        {"buildings", buildings}, {"rf_profile", value.rfProfile.toJson()}};
    if (value.engineering) raw.insert("engineering", value.engineering->toJson());
    return raw;
}
QByteArray Bytes(const QJsonObject& value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }

struct Prepared { std::shared_ptr<const ProjectScenarioCandidate> value; QString error; };
std::optional<Prepared> Prepare(Root& root, Project& project, const ModelDraft& model)
{
    QString error; const auto capture = project.captureScenarioEdit(&error);
    if (!capture) return Prepared{{}, error};
    return OnWorker(root, [capture, model] {
        Prepared result;
        result.value = ProjectScenarioAdmission::prepare(capture, capture->document().scenarioDraft(), {}, model, &result.error);
        return result;
    });
}

struct Saved { bool passed = false; QString error; ProjectStoragePlan plan; };
struct Opened { bool passed = false; QString error; ProjectStorageDocument storage; };
}

class EngineeringProjectIntegrationTests final : public QObject
{
    Q_OBJECT
private slots:
    void scalarAndKeyCounterMatchesQtCompactWriter_data();
    void scalarAndKeyCounterMatchesQtCompactWriter();
    void oversizedEscapedLeafNeverNeedsWholeLeafWriter();
    void absentEngineeringKeepsLegacyBytesAndPresentNullIsAtomic();
    void combinedFourMiBBoundaryIsExactAndHasNoSecondAllowance();
    void deepTypedDomainIsRefusedBeforeAnyModelWriter();
    void authoringProjectionPreservesStaleEngineeringUntilExplicitDetach();
    void typedVisitorKeepsIdentityAndFailsAtomically();
    void legacyFirstAdoptionAndSamePathIdentityCannotBypassWorker();
    void engineeringRemovalKeepsUndoAndReleasesAfterHistoryEviction();
    void bothCodecsColdOpenAfterOriginalSourcesAndOwnersAreGone_data();
    void bothCodecsColdOpenAfterOriginalSourcesAndOwnersAreGone();
    void managedEngineeringMismatchIsAtomic_data();
    void managedEngineeringMismatchIsAtomic();
    void validCodecCannotOmitOrReplaceInternalEngineeringChild_data();
    void validCodecCannotOmitOrReplaceInternalEngineeringChild();
    void ordinaryOfflineExternalEngineeringRemainsRepairable();
};

void EngineeringProjectIntegrationTests::scalarAndKeyCounterMatchesQtCompactWriter_data()
{
    QTest::addColumn<QJsonValue>("value");
    QString text(4095, QLatin1Char('x'));
    text += QChar(0xd83d); text += QChar(0xde03); // Pair straddles the4096-unit boundary.
    text += QStringLiteral("\"\\\b\f\n\r\t"); text += QChar(0x2028); text += QChar(0x4e2d);
    text += QChar(0xd800); text += QLatin1Char('q'); text += QChar(0xdc00); // Qt's exact unpaired policy.
    QTest::newRow("surrogate-and-escaping-leaf") << QJsonValue(text);
    QTest::newRow("escaped-key") << QJsonValue(QJsonObject{{text, QJsonArray{1.25, true, QJsonValue(QJsonValue::Null), text}}});
    QTest::newRow("empty") << QJsonValue(QString());
    QTest::newRow("control") << QJsonValue(QString(8193, QChar(1)));
}
void EngineeringProjectIntegrationTests::scalarAndKeyCounterMatchesQtCompactWriter()
{
    QFETCH(QJsonValue, value);
    const qsizetype reference = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact).size() - 2;
    qsizetype counted = -1; QString error;
    QVERIFY2(ModelDraftJson::CountCompact(value, reference, counted, &error), qPrintable(error));
    QCOMPARE(counted, reference);
    counted = 777;
    QVERIFY(!ModelDraftJson::CountCompact(value, reference - 1, counted, &error));
    QCOMPARE(counted, qsizetype{777});
}
void EngineeringProjectIntegrationTests::oversizedEscapedLeafNeverNeedsWholeLeafWriter()
{
    const QJsonValue huge(QString(1024 * 1024, QChar(1)));
    qsizetype untouched = 91; QString error;
    QVERIFY(!ModelDraftJson::CountCompact(huge, ModelDraft::MaximumDocumentBytes, untouched, &error));
    QCOMPARE(untouched, qsizetype{91});
    // Unknown typed domain key/value is also rejected on the guarded API.
    ModelDraft draft; draft.domainPreparation.insert(QString(8193, QLatin1Char('"')), huge);
    QVERIFY(!draft.validate(&error)); QVERIFY(draft.toJson().isEmpty()); QVERIFY(draft.fingerprint().isEmpty());
}
void EngineeringProjectIntegrationTests::absentEngineeringKeepsLegacyBytesAndPresentNullIsAtomic()
{
    ModelDraft legacy; const auto expected = Bytes(RawModel(legacy));
    QCOMPARE(Bytes(legacy.toJson()), expected);
    QCOMPARE(legacy.fingerprint(), QCryptographicHash::hash(expected, QCryptographicHash::Sha256).toHex());
    ModelDraft output; output.engineering = EngineeringDraft{}; QString error;
    QVERIFY2(output.validate(&error), qPrintable(error));
    const auto before = output.fingerprint(); auto broken = RawModel(legacy); broken.insert("engineering", QJsonValue(QJsonValue::Null));
    QVERIFY(!ModelDraft::fromJson(broken, output, &error)); QCOMPARE(output.fingerprint(), before);
    QVERIFY2(ModelDraft::fromJson(RawModel(legacy), output, &error), qPrintable(error));
    QVERIFY(!output.engineering); QCOMPARE(output.fingerprint(), legacy.fingerprint());
}
void EngineeringProjectIntegrationTests::combinedFourMiBBoundaryIsExactAndHasNoSecondAllowance()
{
    ModelDraft model; model.engineering = EngineeringDraft{};
    for (int i = 0; i < 1024; ++i) {
        model.buildings.append(Building(QStringLiteral("house-%1").arg(i)));
        StructuralModelAssetRef ref;
        ref.assetId = QStringLiteral("asset-%1").arg(i); ref.modelId = QStringLiteral("model-%1").arg(i); ref.modelRevision = "r1";
        ref.asset = {QStringLiteral("models/") + QString(1024, QLatin1Char('x')) + QString::number(i), QString(64, QLatin1Char('a')), 1};
        model.engineering->models.append(ref);
    }
    QString error; QVERIFY2(model.validate(&error), qPrintable(error));
    qsizetype missing = ModelDraft::MaximumDocumentBytes - Bytes(RawModel(model)).size();
    QVERIFY(missing > 0); QVERIFY(missing < 4096 * model.buildings.size());
    for (auto& building : model.buildings) {
        const qsizetype take = qMin<qsizetype>(4096, missing);
        building.notes = QString(take, QLatin1Char('x')); missing -= take;
    }
    QCOMPARE(missing, qsizetype{0}); QCOMPARE(Bytes(RawModel(model)).size(), ModelDraft::MaximumDocumentBytes);
    QVERIFY2(model.validate(&error), qPrintable(error));
    ModelDraft restored; QVERIFY2(ModelDraft::fromJson(RawModel(model), restored, &error), qPrintable(error));
    QCOMPARE(restored.fingerprint(), model.fingerprint());
    model.buildings.back().notes += QLatin1Char('x');
    QCOMPARE(Bytes(RawModel(model)).size(), ModelDraft::MaximumDocumentBytes + 1);
    QVERIFY(model.engineering->validate(&error)); // Separate valid section grants no extra allowance.
    QVERIFY(!model.validate(&error)); QVERIFY(model.toJson().isEmpty());
}
void EngineeringProjectIntegrationTests::deepTypedDomainIsRefusedBeforeAnyModelWriter()
{
    QJsonValue nested("leaf"); for (int i = 0; i < 1500; ++i) nested = QJsonObject{{"nested", nested}};
    ModelDraft model; model.domainPreparation = {{"unexpected", nested}}; QString error;
    QVERIFY(!model.validate(&error)); QVERIFY(!ModelDraft::validateDomainPreparation(model.domainPreparation, &error));
    QVERIFY(model.toJson().isEmpty()); QVERIFY(model.fingerprint().isEmpty());
}
void EngineeringProjectIntegrationTests::authoringProjectionPreservesStaleEngineeringUntilExplicitDetach()
{
    Root root; Project project; QString error;
    const auto accepted = Model(root.path("offline/model.json"), root.path("offline/load.bin"));
    auto baseline = Prepare(root, project, accepted); QVERIFY(baseline); QVERIFY2(baseline->value, qPrintable(baseline->error));
    QVERIFY2(project.applyScenarioEdit(baseline->value, &error), qPrintable(error)); baseline.reset();
    auto pending = accepted; pending.buildings[0].height += 1;
    QVERIFY(!pending.validate(&error)); QVERIFY(pending.toJson().isEmpty());
    const auto projected = pending.toAuthoringJson(&error); QVERIFY2(!projected.isEmpty(), qPrintable(error));
    QCOMPARE(projected.value("engineering"), QJsonValue(accepted.engineering->toJson()));
    QCOMPARE(projected.value("buildings").toArray()[0].toObject().value("height").toDouble(), pending.buildings[0].height);
    auto secondPending = pending; secondPending.buildings[0].height += 1;
    QVERIFY(secondPending.toJson().isEmpty()); // Both are invalid accepted values.
    const auto secondProjection = secondPending.toAuthoringJson(&error);
    QVERIFY2(!secondProjection.isEmpty(), qPrintable(error));
    QVERIFY(secondProjection != projected); // Pending identity must never compare strict{}=={}.
    QCOMPARE(secondProjection.value("engineering"), projected.value("engineering"));
    QCOMPARE(secondProjection.value("buildings").toArray()[0].toObject().value("height").toDouble(), secondPending.buildings[0].height);
    ModelDraft restored; QVERIFY2(ModelDraft::fromAuthoringJson(projected, restored, &error), qPrintable(error));
    QCOMPARE(Bytes(restored.toAuthoringJson()), Bytes(projected)); QVERIFY(!restored.validate(&error));
    auto unchanged = accepted; const auto before = unchanged.fingerprint();
    QVERIFY(!ModelDraft::fromJson(projected, unchanged, &error)); QCOMPARE(unchanged.fingerprint(), before);
    const auto revision = project.authoringRevision();
    auto refused = Prepare(root, project, restored); QVERIFY(refused); QVERIFY(!refused->value);
    QCOMPARE(project.authoringRevision(), revision); QCOMPARE(project.document().modelDraft().fingerprint(), before); refused.reset();
    // A caller must make the detach/rebind decision explicitly. It is never
    // hidden in the authoring codec or in a mutable admission flag.
    restored.engineering.reset();
    QSignalSpy changedSignal(&project, &Project::modelDraftChanged);
    auto detached = Prepare(root, project, restored); QVERIFY(detached); QVERIFY2(detached->value, qPrintable(detached->error));
    QVERIFY2(project.applyScenarioEdit(detached->value, &error), qPrintable(error)); detached.reset();
    QCOMPARE(changedSignal.count(), 1);
    QVERIFY(!project.document().modelDraft().engineering);
    QCOMPARE(project.document().modelDraft().buildings[0].height, pending.buildings[0].height);
    QVERIFY(project.undo()); QCOMPARE(project.document().modelDraft().fingerprint(), before);
}
void EngineeringProjectIntegrationTests::typedVisitorKeepsIdentityAndFailsAtomically()
{
    auto model = Model("C:/synthetic/model.json", "C:/synthetic/load.bin");
    auto draft = *model.engineering; const auto original = draft.metadataFingerprint(); int visited = 0; bool identitiesValid = true;
    QVERIFY(!draft.visitAssetReferences([&](QString& path, EngineeringAssetRole role, const QString& hash, quint64 size) {
        identitiesValid = identitiesValid && !hash.isEmpty() && size > 0; Q_UNUSED(role);
        path += ".rewritten"; return ++visited < 2;
    }));
    QVERIFY(identitiesValid); QCOMPARE(visited, 2); QCOMPARE(draft.metadataFingerprint(), original);
    const auto content = draft.contentFingerprint();
    QVERIFY(draft.visitAssetReferences([](QString& path, EngineeringAssetRole, const QString&, quint64) { path += ".moved"; return true; }));
    QVERIFY(draft.metadataFingerprint() != original); QCOMPARE(draft.contentFingerprint(), content);
}
void EngineeringProjectIntegrationTests::legacyFirstAdoptionAndSamePathIdentityCannotBypassWorker()
{
    Root root; Project project; auto model = Model(root.path("missing-model.json"), root.path("missing-load.bin"));
    QString error; const auto revision = project.authoringRevision();
    QVERIFY(!project.setModelDraft(model, &error)); QCOMPARE(project.authoringRevision(), revision); QVERIFY(!project.document().modelDraft().engineering);
    auto prepared = Prepare(root, project, model); QVERIFY(prepared); QVERIFY2(prepared->value, qPrintable(prepared->error));
    QVERIFY2(project.applyScenarioEdit(prepared->value, &error), qPrintable(error)); prepared.reset();
    const auto accepted = project.document().modelDraft().fingerprint(); const auto captured = project.authoringRevision();
    auto changed = model; changed.engineering->models[0].asset.expectedSha256 = QString(64, QLatin1Char('f'));
    QVERIFY(!project.setModelDraft(changed, &error)); QCOMPARE(project.authoringRevision(), captured); QCOMPARE(project.document().modelDraft().fingerprint(), accepted);
    changed = model; ++changed.engineering->models[0].asset.sizeBytes;
    QVERIFY(!project.setModelDraft(changed, &error)); QCOMPARE(project.authoringRevision(), captured);
    // Explicit worker can retain a changed EXPECTATION for an ordinary offline
    // link. This deliberately proves no false fresh-file readiness assumption.
    prepared = Prepare(root, project, changed); QVERIFY(prepared); QVERIFY2(prepared->value, qPrintable(prepared->error));
    QVERIFY2(project.applyScenarioEdit(prepared->value, &error), qPrintable(error)); prepared.reset();
    changed.buildings[0].notes = "Pure owner edit; offline file not reopened.";
    QVERIFY2(project.setModelDraft(changed, &error), qPrintable(error));
}

void EngineeringProjectIntegrationTests::engineeringRemovalKeepsUndoAndReleasesAfterHistoryEviction()
{
    Root root; QString error; ProjectMountLease lease;
    QVERIFY2(ProjectMountStore::beginPrivate(root.path("managed-cache"), QString(64, QLatin1Char('a')), 1, 4096, "hdf5", lease, &error), qPrintable(error));
    const QString directory = lease->rootDirectory(); const QString structural = QDir(directory).filePath("model.json");
    const QString snapshot = QDir(directory).filePath("loads.bin"); QVERIFY(Write(structural, StructuralBytes)); QVERIFY(Write(snapshot, SnapshotBytes));
    QVERIFY2(ProjectMountStore::publishVerified(lease, &error), qPrintable(error));
    Project project; auto model = Model(structural, snapshot); auto prepared = Prepare(root, project, model);
    QVERIFY(prepared); QVERIFY2(prepared->value, qPrintable(prepared->error)); QVERIFY2(project.applyScenarioEdit(prepared->value, &error), qPrintable(error));
    prepared.reset(); lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(directory));
    auto removed = model; removed.engineering.reset(); prepared = Prepare(root, project, removed);
    QVERIFY(prepared); QVERIFY2(prepared->value, qPrintable(prepared->error)); QVERIFY2(project.applyScenarioEdit(prepared->value, &error), qPrintable(error)); prepared.reset();
    QVERIFY(project.undo()); QVERIFY(project.document().modelDraft().engineering); QCOMPARE(Read(structural), StructuralBytes);
    QVERIFY(project.redo()); QVERIFY(!project.document().modelDraft().engineering); QVERIFY(QFileInfo::exists(directory));
    for (int i = 0; i < 33; ++i) { removed.buildings[0].notes = QString::number(i); QVERIFY2(project.setModelDraft(removed, &error), qPrintable(error)); }
    QVERIFY(ProjectMountStore::waitForCleanup(10000)); QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(directory), 10000);
}

void EngineeringProjectIntegrationTests::bothCodecsColdOpenAfterOriginalSourcesAndOwnersAreGone_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("zip-inputs") << static_cast<int>(ProjectStorageMode::EmbeddedInputs);
    QTest::newRow("zip-all") << static_cast<int>(ProjectStorageMode::EmbeddedAll);
    QTest::newRow("hdf-inputs") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedInputs);
    QTest::newRow("hdf-all") << static_cast<int>(ProjectStorageMode::Hdf5EmbeddedAll);
}
void EngineeringProjectIntegrationTests::bothCodecsColdOpenAfterOriginalSourcesAndOwnersAreGone()
{
    QFETCH(int, mode); Root root; Project project; QString error;
    const auto structural = root.path("original/model.json"), snapshot = root.path("original/load.bin");
    QVERIFY(Write(structural, StructuralBytes)); QVERIFY(Write(snapshot, SnapshotBytes));
    const auto model = Model(structural, snapshot); auto prepared = Prepare(root, project, model);
    QVERIFY(prepared); QVERIFY2(prepared->value, qPrintable(prepared->error)); QVERIFY2(project.applyScenarioEdit(prepared->value, &error), qPrintable(error)); prepared.reset();
    WorkspaceDocument document; QVERIFY2(project.captureProjectSave(document, &error), qPrintable(error));
    const auto destination = root.path("cold-project.tsunamiproj");
    auto saved = OnWorker(root, [document, destination, mode] {
        Saved result; result.passed = ProjectStorage::prepare(document, {}, destination, static_cast<ProjectStorageMode>(mode), result.plan, &result.error) &&
            ProjectStorage::write(result.plan, destination, &result.error); return result;
    });
    QVERIFY(saved); QVERIFY2(saved->passed, qPrintable(saved->error)); saved.reset(); document = {};
    project.createNew("Release all authoring owners"); QVERIFY(ProjectMountStore::waitForCleanup(10000));
    QVERIFY(QFile::remove(structural)); QVERIFY(QFile::remove(snapshot));
    auto opened = OnWorker(root, [destination, cache = root.path("cold-cache")] {
        Opened result; result.passed = ProjectStorage::read(destination, result.storage, &result.error, {}, cache); return result;
    });
    QVERIFY(opened); QVERIFY2(opened->passed, qPrintable(opened->error));
    const auto& engineering = *opened->storage.document.modelDraft().engineering;
    QCOMPARE(Read(engineering.models[0].asset.path), StructuralBytes);
    QCOMPARE(Read(engineering.plans[0].caseBindings[0].loadSnapshot->path), SnapshotBytes);
    QCOMPARE(engineering.contentFingerprint(), model.engineering->contentFingerprint());
    QVERIFY(engineering.models[0].asset.path != structural);
    Project cold;
    QVERIFY2(cold.adoptProjectStorage(destination, std::move(opened->storage), &error, true), qPrintable(error)); opened.reset();
    auto coldModel = cold.document().modelDraft(); coldModel.buildings[0].notes = "Cold value edit needs the initial private retention seed.";
    const auto coldRevision = cold.authoringRevision();
    QVERIFY(!cold.setModelDraft(coldModel, &error)); QCOMPARE(cold.authoringRevision(), coldRevision);
    auto seed = Prepare(root, cold, cold.document().modelDraft()); QVERIFY(seed); QVERIFY2(seed->value, qPrintable(seed->error));
    QVERIFY2(cold.applyScenarioEdit(seed->value, &error), qPrintable(error)); seed.reset();
    QCOMPARE(cold.authoringRevision(), coldRevision); QVERIFY(!cold.isDirty());
    QVERIFY2(cold.setModelDraft(coldModel, &error), qPrintable(error));
    cold.createNew("Release cold project"); QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

void EngineeringProjectIntegrationTests::managedEngineeringMismatchIsAtomic_data()
{
    QTest::addColumn<int>("mutation");
    QTest::newRow("missing") << 0; QTest::newRow("wrong-size") << 1; QTest::newRow("wrong-sha") << 2;
}
void EngineeringProjectIntegrationTests::managedEngineeringMismatchIsAtomic()
{
    QFETCH(int, mutation); Root root; QString error; ProjectMountLease lease;
    QVERIFY2(ProjectMountStore::beginPrivate(root.path("managed-cache"), QString(64, QLatin1Char('b')), 1, 4096, "hdf5", lease, &error), qPrintable(error));
    const auto structural = QDir(lease->rootDirectory()).filePath("model.json"), snapshot = QDir(lease->rootDirectory()).filePath("load.bin");
    QVERIFY(Write(structural, StructuralBytes)); QVERIFY(Write(snapshot, SnapshotBytes)); QVERIFY2(ProjectMountStore::publishVerified(lease, &error), qPrintable(error));
    const auto model = Model(structural, snapshot); Project project; const auto before = project.document().encode(); const auto revision = project.authoringRevision();
    if (mutation == 0) QVERIFY(QFile::remove(structural));
    else if (mutation == 1) QVERIFY(Write(structural, StructuralBytes + "changed", false));
    else { auto changed = StructuralBytes; changed[0] = '['; QVERIFY(Write(structural, changed, false)); }
    auto prepared = Prepare(root, project, model); QVERIFY(prepared); QVERIFY(!prepared->value);
    QCOMPARE(project.authoringRevision(), revision); QCOMPARE(project.document().encode(), before); QVERIFY(!project.canUndo());
    prepared.reset(); lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

void EngineeringProjectIntegrationTests::ordinaryOfflineExternalEngineeringRemainsRepairable()
{
    Root root; Project project; QString error;
    const auto model = Model(root.path("offline/model.json"), root.path("offline/load.bin"));
    auto prepared = Prepare(root, project, model); QVERIFY(prepared); QVERIFY2(prepared->value, qPrintable(prepared->error));
    QVERIFY2(project.applyScenarioEdit(prepared->value, &error), qPrintable(error)); prepared.reset();
    WorkspaceDocument document; QVERIFY2(project.captureProjectSave(document, &error), qPrintable(error));
    const auto destination = root.path("repairable.json");
    auto saved = OnWorker(root, [document, destination] {
        Saved result; result.passed = ProjectStorage::prepare(document, {}, destination, ProjectStorageMode::ExternalLinks, result.plan, &result.error) &&
            ProjectStorage::write(result.plan, destination, &result.error); return result;
    });
    QVERIFY(saved); QVERIFY2(saved->passed, qPrintable(saved->error)); saved.reset();
    auto opened = OnWorker(root, [destination] { Opened result; result.passed = ProjectStorage::read(destination, result.storage, &result.error); return result; });
    QVERIFY(opened); QVERIFY2(opened->passed, qPrintable(opened->error));
    QCOMPARE(opened->storage.document.modelDraft().engineering->contentFingerprint(), model.engineering->contentFingerprint());
    QVERIFY(!QFileInfo::exists(opened->storage.document.modelDraft().engineering->models[0].asset.path));
    opened.reset();
}

void EngineeringProjectIntegrationTests::validCodecCannotOmitOrReplaceInternalEngineeringChild_data()
{
    QTest::addColumn<bool>("hdf"); QTest::addColumn<int>("mutation");
    for (const bool hdf : {false, true}) for (int mutation = 0; mutation < 3; ++mutation)
        QTest::newRow(qPrintable(QStringLiteral("%1-%2").arg(hdf ? "hdf" : "zip").arg(mutation))) << hdf << mutation;
}
void EngineeringProjectIntegrationTests::validCodecCannotOmitOrReplaceInternalEngineeringChild()
{
    QFETCH(bool, hdf); QFETCH(int, mutation); Root root; Project project; QString error;
    WorkspaceDocument document; QVERIFY2(project.captureProjectSave(document, &error), qPrintable(error));
    QVERIFY2(document.setModelDraft(Model("models/model.json", "loads/load.bin"), &error), qPrintable(error));
    QList<ProjectArchiveFile> entries;
    const auto entry = [](const QString& path, const QByteArray& bytes) {
        ProjectArchiveFile value; value.archivePath = path; value.bytes = bytes; value.inMemory = true; value.expectedSha256 = Sha(bytes); return value;
    };
    entries.append(entry("loads/load.bin", SnapshotBytes));
    if (mutation != 0) {
        auto changed = StructuralBytes;
        if (mutation == 1) changed[0] = '['; else changed += "growth";
        entries.append(entry("models/model.json", changed));
    }
    const auto destination = root.path("valid-codec-invalid-engineering.tsunamiproj");
    const auto workspace = document.encode(&error); QVERIFY2(!workspace.isEmpty(), qPrintable(error));
    const auto codec = OnWorker(root, [destination, workspace, entries, hdf] {
        QString codecError;
        const bool passed = hdf ? Hdf5ProjectArchive::write(destination, workspace, "embedded_all", entries, &codecError)
                                : ProjectArchive::write(destination, workspace, "embedded_all", entries, &codecError);
        return std::pair<bool, QString>{passed, codecError};
    });
    QVERIFY(codec); QVERIFY2(codec->first, qPrintable(codec->second));
    auto opened = OnWorker(root, [destination, document, cache = root.path("cold-cache")] {
        Opened result; result.storage.document = document; result.storage.assetDirectory = "unchanged-sentinel";
        result.passed = ProjectStorage::read(destination, result.storage, &result.error, {}, cache); return result;
    });
    QVERIFY(opened); QVERIFY(!opened->passed);
    QCOMPARE(opened->storage.assetDirectory, QStringLiteral("unchanged-sentinel"));
    QCOMPARE(opened->storage.document.encode(), document.encode());
    opened.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QCoreApplication::setOrganizationName("NskTshEngineeringIntegrationTests");
    QCoreApplication::setApplicationName(QStringLiteral("EngineeringIntegration-") + QUuid::createUuid().toString(QUuid::Id128));
    QSettings::setDefaultFormat(QSettings::IniFormat); QStandardPaths::setTestModeEnabled(true);
    EngineeringProjectIntegrationTests test; return QTest::qExec(&test, argc, argv);
}
#include "EngineeringProjectIntegrationTests.moc"
