#include "LegacyWorkspaceJson.h"
#include "WorkspaceScenarioFixtures_p.h"
#include "model/WorkspaceScenarioJson_p.h"

#include <QJsonDocument>
#include <QtTest>
#include <algorithm>

using namespace WorkspaceScenarioFixtures;

namespace {
bool Draft(WorkspaceScenarioDraft& output, QString* error = nullptr)
{
    return WorkspaceScenarioDraft::adoptCanonical("scenario-1", Canonical(), References(), Assets(), output, error);
}
QJsonObject WorkspaceJson(const WorkspaceDocument& document)
{
    return QJsonDocument::fromJson(document.encode()).object();
}
QJsonValue Nested(int containers)
{
    QJsonValue value("leaf");
    for (int index = 0; index < containers; ++index) value = QJsonObject{{"n", value}};
    return value;
}
}

class WorkspaceScenarioDraftTests : public QObject
{
    Q_OBJECT
private slots:
    void importMaterializePreservesUnknownMetadataAndOneTerrainLocator();
    void contradictoryAliasesRejectWithoutChangingOutput_data();
    void contradictoryAliasesRejectWithoutChangingOutput();
    void quantityMismatchCannotRelabelOpaqueAsset();
    void malformedDraftDecodeIsTransactional_data();
    void malformedDraftDecodeIsTransactional();
    void sourceRebaseChangesLocatorWithoutChangingBinding();
    void unfinishedScenarioPersistsButCannotMaterializeForRun();
    void schema6RoundTripPreservesScenarioBindingsAndViewTools();
    void legacyMigrationDoesNotInventOrLoadScenario_data();
    void legacyMigrationDoesNotInventOrLoadScenario();
    void legacySchemaCannotSmuggleNewFields();
    void legacySingleModelKeepsBothFingerprints();
    void scenariosStayWithTheirModel();
    void sourceAndScenarioUpdateIsOnePureValueTransaction();
    void aggregateWorkspaceLimitIsNotAPerFieldAllowance();
    void unrelatedRegisteredPortsRemainLosslessAndUninterpreted();
    void boundedShapeAcceptsBoundaryAndPreservesEscapedMetadata();
    void excessiveTypedAndRawNestingIsRejectedBeforeSerialization();
    void wideJsonNodeAndTextBudgetsRejectTransactionally();
};

void WorkspaceScenarioDraftTests::importMaterializePreservesUnknownMetadataAndOneTerrainLocator()
{
    WorkspaceScenarioDraft draft; QString error; QVERIFY2(Draft(draft, &error), qPrintable(error));
    QVERIFY2(draft.validateBindings(Assets(), &error), qPrintable(error));
    QCOMPARE(draft.rasterInputs.size(), 3);
    for (const auto& value : draft.configuration.value("inputs").toArray()) {
        const auto input = value.toObject(); QCOMPARE(input.value("path"), QJsonValue("")); QCOMPARE(input.value("sha256"), QJsonValue(""));
    }
    QCOMPARE(draft.configuration.value("provider_unknown"), Canonical().value("provider_unknown"));
    QJsonObject materialized; QVERIFY2(draft.materialize(Assets(), materialized, &error), qPrintable(error));
    QCOMPARE(materialized, Canonical());
    WorkspaceScenarioDraft restored; QVERIFY(WorkspaceScenarioDraft::fromJson(draft.toJson(), restored));
    QVERIFY(restored == draft); QCOMPARE(restored.fingerprint(), draft.fingerprint());
    auto reordered = draft; std::reverse(reordered.rasterInputs.begin(), reordered.rasterInputs.end());
    QCOMPARE(reordered.fingerprint(), draft.fingerprint()); // References are a mapping, not presentation order.
}

void WorkspaceScenarioDraftTests::contradictoryAliasesRejectWithoutChangingOutput_data()
{
    QTest::addColumn<int>("mutation");
    for (int mutation = 0; mutation < 6; ++mutation) QTest::newRow(qPrintable(QString::number(mutation))) << mutation;
}
void WorkspaceScenarioDraftTests::contradictoryAliasesRejectWithoutChangingOutput()
{
    QFETCH(int, mutation); WorkspaceScenarioDraft sentinel; QVERIFY(Draft(sentinel)); const auto before = sentinel.toJson();
    auto canonical = Canonical(); auto inputs = canonical.value("inputs").toArray();
    if (mutation == 0) { auto input = inputs[3].toObject(); input.insert("path", "/other-terrain.asc"); inputs[3] = input; }
    if (mutation == 1) { auto input = inputs[0].toObject(); input.insert("sha256", QString(64, QLatin1Char('f'))); inputs[0] = input; }
    if (mutation == 2) inputs.append(inputs[0]);
    if (mutation == 3) { auto input = inputs[0].toObject(); input.insert("path", 42); inputs[0] = input; }
    canonical.insert("inputs", inputs);
    if (mutation >= 4) {
        auto coastal = canonical.value("coastal_data").toObject(); auto raster = coastal.value("topobathymetry").toObject();
        auto alias = raster.value("asset").toObject(); alias.insert(mutation == 4 ? "path" : "sha256", mutation == 4 ? "/different.asc" : QString(64, QLatin1Char('e')));
        raster.insert("asset", alias); coastal.insert("topobathymetry", raster); canonical.insert("coastal_data", coastal);
    }
    QString error; QVERIFY(!WorkspaceScenarioDraft::adoptCanonical("scenario-1", canonical, References(), Assets(), sentinel, &error));
    QVERIFY(!error.isEmpty()); QCOMPARE(sentinel.toJson(), before);
}

void WorkspaceScenarioDraftTests::quantityMismatchCannotRelabelOpaqueAsset()
{
    WorkspaceScenarioDraft draft; QVERIFY(Draft(draft));
    auto assets = Assets(); assets[1].binding.quantity = WorkspaceInputQuantity::ImpermeableFaceMask;
    QVERIFY(!draft.validateBindings(assets));
    assets = Assets(); assets[2].binding.quantity = WorkspaceInputQuantity::FluidPlanAreaPorosity;
    QVERIFY(!draft.validateBindings(assets)); // Same source bytes cannot silently change their admitted interpretation.
    auto json = draft.toJson(); auto config = json.value("configuration").toObject(); auto coastal = config.value("coastal_data").toObject();
    auto roughness = coastal.value("roughness").toObject(); roughness.insert("value_semantics", QJsonObject{{"quantity", "manning_coefficient"}, {"units", "m"}});
    coastal.insert("roughness", roughness); config.insert("coastal_data", coastal); json.insert("configuration", config);
    WorkspaceScenarioDraft changed; QVERIFY(WorkspaceScenarioDraft::fromJson(json, changed));
    QVERIFY(!changed.validateBindings(Assets()));
    auto incorrectFormat = draft;
    auto bathymetry = incorrectFormat.configuration.value("bathymetry").toObject(); bathymetry.insert("format", "geotiff");
    incorrectFormat.configuration.insert("bathymetry", bathymetry); QVERIFY(!incorrectFormat.validateBindings(Assets()));
}

void WorkspaceScenarioDraftTests::malformedDraftDecodeIsTransactional_data()
{
    QTest::addColumn<QJsonObject>("json"); WorkspaceScenarioDraft draft; QVERIFY(Draft(draft)); const auto base = draft.toJson();
    const auto row = [&](const char* name, const char* key, const QJsonValue& value) { auto json = base; json.insert(key, value); QTest::newRow(name) << json; };
    row("future-schema", "schema_version", 2); row("unknown-field", "disk_revision", "must-not-enter-Undo");
    row("invalid-id", "scenario_id", "bad/id"); row("nonobject-config", "configuration", false);
    auto references = base.value("raster_inputs").toArray(); references.append(references[0]); row("duplicate-role", "raster_inputs", references);
    references = base.value("raster_inputs").toArray(); references[0] = QJsonObject{{"role", "bathymetry"}, {"layer_id", "terrain-1"}}; row("alias-is-not-second-binding", "raster_inputs", references);
    auto json = base; auto config = json.value("configuration").toObject(); auto inputs = config.value("inputs").toArray(); auto input = inputs[0].toObject();
    input.insert("path", "/competing-locator.asc"); inputs[0] = input; config.insert("inputs", inputs); json.insert("configuration", config); QTest::newRow("competing-persistent-locator") << json;
}
void WorkspaceScenarioDraftTests::malformedDraftDecodeIsTransactional()
{
    QFETCH(QJsonObject, json); WorkspaceScenarioDraft sentinel; QVERIFY(Draft(sentinel)); const auto before = sentinel.toJson(); QString error;
    QVERIFY(!WorkspaceScenarioDraft::fromJson(json, sentinel, &error)); QVERIFY(!error.isEmpty()); QCOMPARE(sentinel.toJson(), before);
}

void WorkspaceScenarioDraftTests::sourceRebaseChangesLocatorWithoutChangingBinding()
{
    WorkspaceScenarioDraft draft; QVERIFY(Draft(draft)); const auto before = draft.fingerprint();
    auto rebased = Assets(); const auto identity = rebased[0].binding.fingerprint(); rebased[0].sourcePath = "external:portable/terrain.asc";
    QJsonObject materialized; QVERIFY(draft.materialize(rebased, materialized));
    QCOMPARE(materialized.value("inputs").toArray()[0].toObject().value("path"), QJsonValue("external:portable/terrain.asc"));
    QCOMPARE(materialized.value("inputs").toArray()[3].toObject().value("path"), QJsonValue("external:portable/terrain.asc"));
    QCOMPARE(rebased[0].binding.fingerprint(), identity); QCOMPARE(draft.fingerprint(), before);
    // external: is a storage locator, not a worker-ready absolute file path.
    // This pure projection does not authorize opening it or launching a solver.
}

void WorkspaceScenarioDraftTests::unfinishedScenarioPersistsButCannotMaterializeForRun()
{
    WorkspaceScenarioDraft draft; draft.scenarioId = "unfinished"; draft.configuration = ScenarioDocument::newCoastalConfiguration();
    QVERIFY(draft.validate()); WorkspaceScenarioDraft restored; QVERIFY(WorkspaceScenarioDraft::fromJson(draft.toJson(), restored));
    QJsonObject sentinel{{"keep", true}}; QString error; QVERIFY(!restored.materialize({}, sentinel, &error));
    QCOMPARE(sentinel, QJsonObject({{"keep", true}})); QVERIFY(error.contains("incomplete"));
    WorkspaceDocument document; QVERIFY(document.setScenarioDraft(restored)); QVERIFY(document.scenarioDraft());
}

void WorkspaceScenarioDraftTests::schema6RoundTripPreservesScenarioBindingsAndViewTools()
{
    WorkspaceScenarioDraft draft; QVERIFY(Draft(draft)); WorkspaceDocument workspace; QString error;
    QVERIFY2(workspace.applyScenarioInputs(draft, Layers(), &error), qPrintable(error));
    WorkspaceAnalysisRecipe analysis; analysis.profilePolyline = {{0, 0}, {2, 1}};
    QVERIFY(workspace.setAnalysisRecipe("view-1", analysis));
    WorkspaceNativeAnalysisRecipe native; QVERIFY(workspace.setNativeAnalysisRecipe("view-1", native));
    WorkspacePlaybackSettings playback; playback.speed = 2; QVERIFY(workspace.setPlaybackSettings("view-1", playback));
    const auto bytes = workspace.encode(&error); QVERIFY2(!bytes.isEmpty(), qPrintable(error));
    QCOMPARE(QJsonDocument::fromJson(bytes).object().value("schema_version"), QJsonValue(WorkspaceDocument::CurrentSchemaVersion));
    WorkspaceDocument reopened; bool migrated = true;
    QVERIFY2(WorkspaceDocument::decode(bytes, &reopened, &migrated, &error), qPrintable(error));
    QVERIFY(!migrated); QCOMPARE(reopened.encode(), bytes); QVERIFY(reopened.scenarioDraft());
    QCOMPARE(reopened.scenarioDraft()->fingerprint(), draft.fingerprint());
    QCOMPARE(reopened.scenarioAssets().size(), 3); QVERIFY(reopened.view("view-1")->analysisRecipe);
    QVERIFY(reopened.view("view-1")->nativeAnalysisRecipe); QCOMPARE(reopened.view("view-1")->playback.speed, 2.0);
}

void WorkspaceScenarioDraftTests::legacyMigrationDoesNotInventOrLoadScenario_data()
{
    QTest::addColumn<int>("version"); for (int version = 1; version <= 5; ++version) QTest::newRow(qPrintable(QString::number(version))) << version;
}
void WorkspaceScenarioDraftTests::legacyMigrationDoesNotInventOrLoadScenario()
{
    QFETCH(int, version); WorkspaceDocument original; auto profile = original.runProfile();
    profile.canonicalConfigPath = "/does-not-exist/no-GUI-file-read.json"; QVERIFY(original.setRunProfile(profile));
    auto json = WorkspaceJson(original); DropSchemaEightFields(json); json.insert("schema_version", version); json.remove("scenario_draft");
    if (version < 5) json.remove("model_draft");
    if (version < 4) { json.remove("run_profile"); json.remove("gauges"); json.remove("annotations_grid"); }
    if (version < 2) json.remove("parameter_snapshot");
    auto views = json.value("views").toArray();
    for (qsizetype index = 0; index < views.size(); ++index) {
        auto view = views[index].toObject(); if (version < 4) view.remove("profile_polyline_grid"); if (version < 3) view.remove("result_selection"); views[index] = view;
    }
    json.insert("views", views); WorkspaceDocument decoded; bool migrated = false; QString error;
    QVERIFY2(WorkspaceDocument::decode(QJsonDocument(json).toJson(), &decoded, &migrated, &error), qPrintable(error));
    QVERIFY(migrated); QVERIFY(!decoded.scenarioDraft()); QVERIFY(decoded.scenarioAssets().isEmpty());
    if (version >= 4) QCOMPARE(decoded.runProfile().canonicalConfigPath, profile.canonicalConfigPath);
}

void WorkspaceScenarioDraftTests::legacySchemaCannotSmuggleNewFields()
{
    WorkspaceDocument base; auto old = WorkspaceJson(base); DropSchemaEightFields(old); old.insert("schema_version", 5); old.remove("scenario_draft");
    WorkspaceDocument sentinel; sentinel.setName("Keep this document"); const auto before = sentinel.encode(); QString error;
    auto injected = old; injected.insert("scenario_draft", QJsonValue(QJsonValue::Null));
    QVERIFY(!WorkspaceDocument::decode(QJsonDocument(injected).toJson(), &sentinel, nullptr, &error)); QCOMPARE(sentinel.encode(), before);
    injected = old; injected.insert("schema_version", WorkspaceDocument::CurrentSchemaVersion + 1); QVERIFY(!WorkspaceDocument::decode(QJsonDocument(injected).toJson(), &sentinel)); QCOMPARE(sentinel.encode(), before);
    WorkspaceDocument legacyWithLayer; WorkspaceLayerData legacyLayer;
    legacyLayer.id = "legacy-terrain"; legacyLayer.kind = WorkspaceLayerKind::Bathymetry;
    legacyLayer.name = "Legacy terrain"; legacyLayer.sourcePath = "terrain.asc";
    QVERIFY(legacyWithLayer.upsertLayer(legacyLayer));
    injected = WorkspaceJson(legacyWithLayer); DropSchemaSevenFields(injected); injected.insert("schema_version", 5); injected.remove("scenario_draft");
    auto layers = injected.value("layers").toArray(); auto layer = layers[0].toObject(); layer.remove("raster_source");
    layers[0] = layer; injected.insert("layers", layers);
    WorkspaceDocument control; QVERIFY(WorkspaceDocument::decode(QJsonDocument(injected).toJson(), &control));
    layer.insert("raster_source", Terrain().toJson()); layers[0] = layer; injected.insert("layers", layers);
    QVERIFY(!WorkspaceDocument::decode(QJsonDocument(injected).toJson(), &sentinel, nullptr, &error));
    QVERIFY(error.contains("raster_source")); QCOMPARE(sentinel.encode(), before);
}

void WorkspaceScenarioDraftTests::legacySingleModelKeepsBothFingerprints()
{
    WorkspaceScenarioDraft scenario;
    QVERIFY(Draft(scenario));
    WorkspaceDocument original;
    QVERIFY(original.applyScenarioInputs(scenario, Layers()));
    auto model = original.modelDraft();
    model.rfProfile.applicationBasis = QStringLiteral("Legacy RF profile");
    QVERIFY(original.setModelDraft(model));
    QVERIFY(original.setGauges({{QStringLiteral("harbor"), 10, 20}}));
    auto fixture = WorkspaceJson(original);
    DropSchemaEightFields(fixture);
    fixture.insert(QStringLiteral("schema_version"), 7);
    WorkspaceDocument opened;
    bool migrated = false;
    QString error;
    QVERIFY2(WorkspaceDocument::decode(QJsonDocument(fixture).toJson(), &opened, &migrated, &error), qPrintable(error));
    QVERIFY(migrated);
    QCOMPARE(opened.models().size(), 1);
    QCOMPARE(opened.currentModel().name, QStringLiteral("Model 1"));
    QCOMPARE(opened.modelDraft().fingerprint(), model.fingerprint());
    QVERIFY(opened.scenarioDraft());
    QCOMPARE(opened.scenarioDraft()->fingerprint(), scenario.fingerprint());
    QCOMPARE(opened.gauges(), original.gauges());
    QCOMPARE(opened.encode(), original.encode());
}

void WorkspaceScenarioDraftTests::scenariosStayWithTheirModel()
{
    WorkspaceScenarioDraft scenario;
    QVERIFY(Draft(scenario));
    WorkspaceDocument document;
    QVERIFY(document.applyScenarioInputs(scenario, Layers()));
    const auto first = document.currentModelId();
    auto second = document.currentModel();
    second.id = QStringLiteral("workspace-model-second");
    second.name = QStringLiteral("Second");
    second.defaultNumber = 0;
    QVERIFY(document.replaceModels({document.currentModel(), second}));
    QVERIFY(document.setCurrentModel(second.id));
    auto changed = *document.scenarioDraft();
    changed.scenarioId = QStringLiteral("alternate");
    QVERIFY(document.setScenarioDraft(changed));
    WorkspaceDocument reopened;
    QVERIFY(WorkspaceDocument::decode(document.encode(), &reopened));
    QCOMPARE(reopened.currentModelId(), second.id);
    QCOMPARE(reopened.scenarioDraft()->fingerprint(), changed.fingerprint());
    QVERIFY(reopened.setCurrentModel(first));
    QCOMPARE(reopened.scenarioDraft()->fingerprint(), scenario.fingerprint());
    QCOMPARE(reopened.scenarioAssets().size(), 3);
}

void WorkspaceScenarioDraftTests::sourceAndScenarioUpdateIsOnePureValueTransaction()
{
    WorkspaceScenarioDraft before; QVERIFY(Draft(before)); WorkspaceDocument document; QVERIFY(document.applyScenarioInputs(before, Layers()));
    const auto original = document.encode(); auto assets = Assets(); assets[2].sourcePath = "/never-opened/porosity.asc";
    assets[2].binding = Opaque(WorkspaceInputQuantity::FluidPlanAreaPorosity); assets[2].binding.sourceSha256 = QString(64, QLatin1Char('c'));
    auto canonical = Canonical(); auto coastal = canonical.value("coastal_data").toObject(); auto structures = coastal.value("structures").toObject();
    structures.insert("value_semantics", QJsonObject{{"quantity", "fluid_plan_area_porosity"}, {"units", "dimensionless"}});
    structures.insert("asset", QJsonObject{{"role", "structures"}, {"path", assets[2].sourcePath}, {"sha256", assets[2].binding.sourceSha256}});
    coastal.insert("structures", structures); canonical.insert("coastal_data", coastal);
    auto inputs = canonical.value("inputs").toArray(); auto input = inputs[2].toObject(); input.insert("path", assets[2].sourcePath); input.insert("sha256", assets[2].binding.sourceSha256); inputs[2] = input; canonical.insert("inputs", inputs);
    WorkspaceScenarioDraft after; QVERIFY(WorkspaceScenarioDraft::adoptCanonical("scenario-1", canonical, References(), assets, after));
    auto layer = Layers()[2]; layer.sourcePath = assets[2].sourcePath; layer.rasterSource = assets[2].binding;
    QVERIFY(!document.setScenarioDraft(after)); QCOMPARE(document.encode(), original);
    QVERIFY(!document.upsertLayer(layer)); QCOMPARE(document.encode(), original);
    QVERIFY(document.applyScenarioInputs(after, {layer})); QVERIFY(document.scenarioDraft());
    QCOMPARE(document.scenarioDraft()->fingerprint(), after.fingerprint());
    QCOMPARE(document.layer("structures-1")->sourcePath, assets[2].sourcePath);
    // This is Workspace value atomicity only, NOT a Project Undo/lease proof.
    WorkspaceDocument protectedGroup; auto group = Layers()[0]; group.kind = WorkspaceLayerKind::Group;
    group.rasterSource.reset(); group.sourcePath.clear(); QVERIFY(protectedGroup.upsertLayer(group));
    const auto untouched = protectedGroup.encode();
    QVERIFY(!protectedGroup.applyScenarioInputs(before, Layers())); QCOMPARE(protectedGroup.encode(), untouched);
}

void WorkspaceScenarioDraftTests::aggregateWorkspaceLimitIsNotAPerFieldAllowance()
{
    WorkspaceScenarioDraft draft; QVERIFY(Draft(draft));
    const qsizetype base = QJsonDocument(draft.toJson()).toJson(QJsonDocument::Compact).size();
    draft.configuration.insert("large_unexposed_metadata", QString(WorkspaceScenarioDraft::MaximumDocumentBytes - base - 256, QLatin1Char('x')));
    QVERIFY(draft.validate());
    WorkspaceDocument document; const auto before = document.encode(); QString error;
    QVERIFY(!document.applyScenarioInputs(draft, Layers(), &error)); QVERIFY(!error.isEmpty()); QCOMPARE(document.encode(), before);
    draft.configuration.insert("large_unexposed_metadata", QString(WorkspaceScenarioDraft::MaximumDocumentBytes, QLatin1Char('x')));
    QVERIFY(!draft.validate());
    QCOMPARE(ModelDraft::MaximumDocumentBytes, qsizetype(4 * 1024 * 1024));
    QCOMPARE(WorkspaceDocument::MaximumDocumentBytes, qsizetype(16 * 1024 * 1024));
}

void WorkspaceScenarioDraftTests::unrelatedRegisteredPortsRemainLosslessAndUninterpreted()
{
    auto canonical = Canonical(); auto inputs = canonical.value("inputs").toArray();
    const QJsonObject prepared{{"role", "prepared_domain"}, {"path", "prepared/domain_manifest.json"}, {"sha256", QString(64, QLatin1Char('d'))},
        {"provider_private", QJsonObject{{"path", "metadata-is-not-a-new-dependency"}}}};
    inputs.append(prepared); canonical.insert("inputs", inputs);
    WorkspaceScenarioDraft draft; QVERIFY(WorkspaceScenarioDraft::adoptCanonical("scenario-1", canonical, References(), Assets(), draft));
    QJsonObject materialized; QVERIFY(draft.materialize(Assets(), materialized));
    QCOMPARE(materialized, canonical); QCOMPARE(materialized.value("inputs").toArray().last(), QJsonValue(prepared));
}

void WorkspaceScenarioDraftTests::boundedShapeAcceptsBoundaryAndPreservesEscapedMetadata()
{
    auto canonical = Canonical();
    // Configuration root0 -> provider_unknown object1 ->59containers ->leaf60.
    canonical.insert("provider_unknown", Nested(59));
    WorkspaceScenarioDraft draft; QString error;
    QVERIFY2(WorkspaceScenarioDraft::adoptCanonical("boundary", canonical, References(), Assets(), draft, &error), qPrintable(error));
    WorkspaceDocument workspace; QVERIFY2(workspace.applyScenarioInputs(draft, Layers(), &error), qPrintable(error));
    WorkspaceDocument reopened; QVERIFY2(WorkspaceDocument::decode(workspace.encode(), &reopened, nullptr, &error), qPrintable(error));
    canonical.insert("provider_unknown", Nested(60)); const auto before = draft.toJson();
    QVERIFY(!WorkspaceScenarioDraft::adoptCanonical("too-deep", canonical, References(), Assets(), draft, &error));
    QCOMPARE(draft.toJson(), before);
    canonical = Canonical(); const QString escaped = QStringLiteral("line\n\t") + QChar(0) + QStringLiteral("tail");
    canonical.insert("unexposed_escaped", escaped);
    QVERIFY(WorkspaceScenarioDraft::adoptCanonical("escaped", canonical, References(), Assets(), draft));
    QJsonObject projected; QVERIFY(draft.materialize(Assets(), projected));
    QCOMPARE(projected.value("unexposed_escaped").toString(), escaped);
}

void WorkspaceScenarioDraftTests::excessiveTypedAndRawNestingIsRejectedBeforeSerialization()
{
    WorkspaceScenarioDraft sentinel; QVERIFY(Draft(sentinel)); const auto before = sentinel.toJson();
    auto bad = sentinel; bad.configuration.insert("provider_unknown", Nested(1500)); QString error;
    QVERIFY(!bad.validate(&error)); QVERIFY(error.contains("depth"));
    QVERIFY(!WorkspaceScenarioDraft::fromJson(bad.toJson(), sentinel, &error)); QCOMPARE(sentinel.toJson(), before);
    WorkspaceDocument workspace; const auto saved = workspace.encode();
    QVERIFY(!workspace.applyScenarioInputs(bad, Layers(), &error)); QCOMPARE(workspace.encode(), saved);
    auto badModel = workspace.modelDraft(); badModel.domainPreparation = QJsonObject{{"unknown", Nested(1500)}};
    QVERIFY(!workspace.setModelDraft(badModel, &error)); QVERIFY(error.contains("depth")); QCOMPARE(workspace.encode(), saved);

    // A standalone document just below Qt's container nesting limit can be
    // parsed, but wrapping it into a workspace scenario configuration
    // exceeds that parser limit. Admission must reject it BEFORE our writer.
    auto canonical = Canonical(); canonical.insert("provider_unknown", "NESTING_MARKER_7B38");
    QByteArray raw = QJsonDocument(canonical).toJson(QJsonDocument::Compact);
    QByteArray nested;
    for (int index = 0; index < 1022; ++index) nested += "{\"n\":";
    nested += "0"; nested += QByteArray(1022, '}');
    raw.replace("\"NESTING_MARKER_7B38\"", nested);
    QJsonParseError parse; const auto standalone = QJsonDocument::fromJson(raw, &parse);
    QCOMPARE(parse.error, QJsonParseError::NoError); QVERIFY(standalone.isObject());
    QVERIFY(!WorkspaceScenarioDraft::adoptCanonical("raw", standalone.object(), References(), Assets(), sentinel, &error));
    QCOMPARE(sentinel.toJson(), before);
    const QByteArray wrapped = "{\"models\":[{\"scenario_draft\":{\"configuration\":" + raw + "}}]}";
    QVERIFY(QJsonDocument::fromJson(wrapped, &parse).isNull()); QCOMPARE(parse.error, QJsonParseError::DeepNesting);
    QVERIFY(!WorkspaceDocument::decode(wrapped, &workspace, nullptr, &error)); QCOMPARE(workspace.encode(), saved);
}

void WorkspaceScenarioDraftTests::wideJsonNodeAndTextBudgetsRejectTransactionally()
{
    WorkspaceScenarioDraft sentinel; QVERIFY(Draft(sentinel)); const auto before = sentinel.toJson();
    QJsonArray wide;
    for (qsizetype index = 0; index < WorkspaceScenarioJson::MaximumNodes; ++index) wide.append(0);
    auto canonical = Canonical(); canonical.insert("provider_unknown", wide);
    QVERIFY(!WorkspaceScenarioDraft::adoptCanonical("wide", canonical, References(), Assets(), sentinel)); QCOMPARE(sentinel.toJson(), before);
    canonical = Canonical(); canonical.insert("provider_unknown", QString(WorkspaceScenarioJson::MaximumCharacters + 1, QLatin1Char('x')));
    QVERIFY(!WorkspaceScenarioDraft::adoptCanonical("text", canonical, References(), Assets(), sentinel)); QCOMPARE(sentinel.toJson(), before);
    auto binding = Terrain(); const auto original = binding.toJson(); auto malformed = original; malformed.insert("unknown", Nested(1500));
    QVERIFY(!WorkspaceSourceBinding::fromJson(malformed, binding)); QCOMPARE(binding.toJson(), original);
}

QTEST_APPLESS_MAIN(WorkspaceScenarioDraftTests)
#include "WorkspaceScenarioDraftTests.moc"
