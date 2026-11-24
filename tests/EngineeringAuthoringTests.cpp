// STAGED QTEST CANDIDATE. NOT COMPILED / NOT EXECUTED.
#include "model/EngineeringAuthoring.h"
#include "model/StrictEngineeringJson.h"
#include "model/BuildingLoadSeries.h"
#include "model/ModelDraft.h"
#include "model/ResultDataset.h"
#include "solver/PreparedBuildingGeometry.h"
#include "solver/SolverResultPackage.h"
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <limits>
#include <algorithm>

namespace {
QString Sha(char c) { return QString(64, QLatin1Char(c)); }
QByteArray Json(const QJsonObject& value)
{ return QJsonDocument(value).toJson(QJsonDocument::Compact); }
BuildingModel Building()
{
    BuildingModel b;
    b.id = "house-a"; b.name = "House A";
    b.horizontalCrs = "EPSG:32654"; b.verticalDatum = "MSL";
    b.footprint = {{0, 0}, {4, 0}, {4, 3}, {0, 3}};
    b.baseElevation = 0; b.height = 10;
    return b;
}
RfDesignProfile Profile()
{
    RfDesignProfile p;
    p.references.clear(); p.cases.clear();
    RfNormativeReference reference;
    reference.id = "basis-a"; reference.designation = "ARTIFICIAL TEST REFERENCE";
    reference.edition = "fixture-v1"; reference.clauses = {"fixture-clause"};
    p.references.append(reference);
    RfDesignCase wave; wave.id = "wave-a"; wave.name = "Recorded test action";
    RfDesignCase permanent; permanent.id = "permanent-a"; permanent.name = "Declared static test action";
    p.cases = {wave, permanent};
    return p;
}
StructuralModelAsset Model()
{
    const auto b = Building(); StructuralModelAsset model;
    model.modelId = "model-a"; model.modelRevision = "r1"; model.objectId = b.id;
    model.authoringGeometrySha256 = QString::fromLatin1(engineeringGeometrySha256(b));
    model.horizontalCrs = b.horizontalCrs; model.verticalDatum = b.verticalDatum;
    model.supportPolygonXyM = b.footprint; model.supportZM = 0;
    // Deliberately leave every property unknown. A valid draft is not readiness.
    model.propertyBasis = {{"mass_kg", "basis-a", "ARTIFICIAL declared test basis; value not supplied."}};
    return model;
}
StructuralModelAssetRef ModelRef()
{
    StructuralModelAssetRef ref;
    ref.assetId = "asset-a"; ref.modelId = "model-a"; ref.modelRevision = "r1";
    ref.asset = {"models/model-a.json", Sha('a'), 100};
    return ref;
}
EngineeringRecordedLoadSource Recorded()
{
    const auto b = Building(); EngineeringRecordedLoadSource source;
    source.runId = "run-a"; source.runManifestSha256 = Sha('b'); source.datasetId = "building-loads";
    source.objectId = b.id; source.geometrySha256 = Sha('c'); source.rootBindingSha256 = Sha('d');
    source.geometryArtifactSha256 = Sha('e'); source.loadsArtifactSha256 = Sha('f');
    source.authoringGeometrySha256 = QString::fromLatin1(engineeringGeometrySha256(b));
    source.horizontalCrs = b.horizontalCrs; source.verticalDatum = b.verticalDatum;
    source.timeGridSha256 = QString::fromLatin1(engineeringTimeGridSha256({0, 1, 2}, {0, 0.25, 1}));
    source.referenceXyzM = {2, 1.5, 0}; source.sampleCount = 3;
    source.firstCompletedStep = 0; source.lastCompletedStep = 2;
    source.firstTimeS = 0; source.lastTimeS = 1;
    return source;
}
EngineeringCaseBinding Wave()
{
    EngineeringCaseBinding c;
    c.id = "wave"; c.rfCaseId = "wave-a"; c.kind = "recorded_object_loads";
    c.actionId = "hydro-a"; c.basis = "Exact immutable recorded test history.";
    c.loadSnapshot = EngineeringAssetLocator{"loads/wave/manifest.json", Sha('1'), 200};
    c.recorded = Recorded(); return c;
}
EngineeringCaseBinding Static()
{
    EngineeringCaseBinding c;
    c.id = "dead"; c.rfCaseId = "permanent-a"; c.kind = "declared_static_resultant";
    c.actionId = "declared-weight"; c.basis = "Explicit ARTIFICIAL vector, not derived from mass.";
    EngineeringStaticResultant value;
    value.horizontalCrs = Building().horizontalCrs; value.verticalDatum = Building().verticalDatum;
    value.referenceXyzM = Recorded().referenceXyzM; value.values = {0, 0, -100, 0, 0, 0};
    c.staticResultant = value; return c;
}
EngineeringCombinationTerm Term(const QString& caseId)
{
    EngineeringCombinationTerm t;
    t.caseBindingId = caseId; t.coefficient = 1; t.purpose = "Explicit fixture coefficient";
    t.basisReferenceId = "basis-a"; t.clauses = {"fixture-clause"};
    return t;
}
EngineeringRequestedCheck Check()
{
    EngineeringRequestedCheck c;
    c.checkId = "check-a"; c.combinationIds = {"comb-a"};
    c.methodId = "fixture.external"; c.methodVersion = "1";
    c.basisKind = "artificial_contract_test"; c.justification = "ARTIFICIAL, no engineering conclusion.";
    c.requiredPropertyIds = {"mass_kg", "friction_coefficient"};
    return c;
}
EngineeringDraft Draft()
{
    EngineeringDraft d; d.models = {ModelRef()};
    EngineeringObjectPlan plan; plan.objectId = Building().id; plan.modelAssetId = "asset-a";
    plan.caseBindings = {Wave(), Static()};
    EngineeringCombination combination;
    combination.id = "comb-a"; combination.name = "ARTIFICIAL history plus static term";
    combination.terms = {Term("wave"), Term("dead")};
    plan.combinations = {combination}; plan.requestedChecks = {Check()}; d.plans = {plan};
    return d;
}
}

class EngineeringAuthoringTests final : public QObject
{
    Q_OBJECT
private slots:
    void propertiesKeepUnknownDistinctFromZero();
    void assetCodecIsStrictAndTransactional();
    void exactGeometryAndTimeGoldens();
    void geometryBindingIgnoresDescriptionsButRejectsPhysicalEdits();
    void admittedAssetChecksExactBytesRevisionAndObject();
    void optionalFieldPreservesLegacyFingerprint();
    void completeDraftRoundTripAndUnfinishedDraft();
    void crossReferencesMustExist();
    void staticAndRecordedActionsHaveDistinctProvenance();
    void noImplicitStaticVectorOrCoefficient();
    void caseUnionRejectsAmbiguity();
    void independentRecordedHistoriesNeverCombine();
    void staticFrameAndMomentPointMustMatchExactly();
    void duplicateActionsAndUnknownEvaluationRejected();
    void scalarScheduleAndMatrixBounds();
    void requestedCheckBasisAndCompletenessAreSeparate();
    void knownLocatorVisitorIsTransactional();
    void locatorRebaseChangesCasButNotContentIdentity();
    void unknownSchemaAndFieldsDoNotMutateOutput();
    void unloadedSeriesCannotFabricateSource();
    void rawJsonAdmissionPrecedesSerialization();
    void rawDecodedDuplicateKeysAreRejected();
    void rawUtf8AndSyntaxBoundaries();
    void typedUtf16IdentityIsLossless();
    void canonicalMatchesPreparedRecordedGeometry_data();
    void canonicalMatchesPreparedRecordedGeometry();
    void typedAggregateBudgetPrecedesWholeSerialization();
    void nearBudgetContentIdentityNeverDependsOnLocatorLength();
};

void EngineeringAuthoringTests::propertiesKeepUnknownDistinctFromZero()
{
    StructuralModelProperties unknown, parsed; QString error;
    QVERIFY(unknown.validate(&error));
    const auto json = unknown.toJson();
    QCOMPARE(json.size(), 5);
    for (auto it = json.constBegin(); it != json.constEnd(); ++it) QVERIFY(it.value().isNull());
    QVERIFY(StructuralModelProperties::fromJson(json, parsed, &error));
    QVERIFY(!parsed.massKg); QVERIFY(!parsed.centreOfMassXyzM); QVERIFY(!parsed.frictionCoefficient);
    auto declared = unknown; declared.frictionCoefficient = 0; declared.tieDownCapacityN = 0;
    QVERIFY(declared.validate(&error)); QVERIFY(declared.hasProperty("friction_coefficient"));
    QVERIFY(declared.toJson().value("friction_coefficient").isDouble());
    declared.frictionCoefficient = 1.5; QVERIFY(declared.validate(&error));
    declared.massKg = 0; QVERIFY(!declared.validate(&error));
    declared.massKg = std::numeric_limits<double>::infinity(); QVERIFY(!declared.validate(&error));
    auto wrong = json; wrong.insert("mass_kg", "10");
    QVERIFY(!StructuralModelProperties::fromJson(wrong, parsed, &error)); QVERIFY(!parsed.massKg);
    wrong = json; wrong.remove("mass_kg"); QVERIFY(!StructuralModelProperties::fromJson(wrong, parsed, &error));
}

void EngineeringAuthoringTests::assetCodecIsStrictAndTransactional()
{
    const auto input = Model(); StructuralModelAsset output; QString error;
    QVERIFY2(input.validateBasis(Profile(), &error), qPrintable(error));
    QVERIFY2(StructuralModelAsset::fromJson(input.toJson(), output, &error), qPrintable(error));
    QCOMPARE(Json(output.toJson()), Json(input.toJson()));
    const auto before = Json(output.toJson()); auto broken = input.toJson();
    broken.insert("representation", "fea_unknown");
    QVERIFY(!StructuralModelAsset::fromJson(broken, output, &error)); QCOMPARE(Json(output.toJson()), before);
    broken = input.toJson(); broken.insert("capacity_kn", 100);
    QVERIFY(!StructuralModelAsset::fromJson(broken, output, &error)); QCOMPARE(Json(output.toJson()), before);
    broken = input.toJson(); broken.insert("support_polygon_xy_m", QJsonArray{QJsonArray{0, 0}, QJsonArray{1, 1}, QJsonArray{0, 1}, QJsonArray{1, 0}});
    QVERIFY(!StructuralModelAsset::fromJson(broken, output, &error));
    auto invalid = input; invalid.propertyBasis.append(invalid.propertyBasis.first());
    QVERIFY(!invalid.validate(&error));
    invalid = input; invalid.propertyBasis[0].referenceId = "missing";
    QVERIFY(invalid.validate(&error)); QVERIFY(!invalid.validateBasis(Profile(), &error));
}

void EngineeringAuthoringTests::exactGeometryAndTimeGoldens()
{
    // Constants independently generated by .NET BinaryWriter + SHA256 over the
    // specified length-prefixed UTF8/U64LE/F64LE stream, not by this candidate.
    QCOMPARE(engineeringGeometrySha256(Building()), QByteArray("bca221fe4122f7d834541678d6eaea9b83ac3215c713f849aa6e19f1b6346144"));
    QCOMPARE(engineeringTimeGridSha256({0, 1, 2}, {0, 0.25, 1}), QByteArray("2205348039a50ccf832c6d611c2c38d33575cf4e9c4f677e0b354c61ee09edcc"));
    auto b = Building(); b.footprint[0] = QPointF(-0.0, -0.0); b.baseElevation = -0.0;
    QCOMPARE(engineeringGeometrySha256(b), engineeringGeometrySha256(Building()));
    QVERIFY(engineeringTimeGridSha256({0, 1}, {0, 0}).isEmpty());
    QVERIFY(engineeringTimeGridSha256({0, 0}, {0, 1}).isEmpty());
    QVERIFY(engineeringTimeGridSha256({0}, {0, 1}).isEmpty());
    QVERIFY(engineeringTimeGridSha256({0}, {std::numeric_limits<double>::quiet_NaN()}).isEmpty());
    auto impossible = Recorded(); impossible.lastCompletedStep = 1;
    QVERIFY(!impossible.validate()); // Three strictly increasing integer steps cannot fit [0,1].
}

void EngineeringAuthoringTests::geometryBindingIgnoresDescriptionsButRejectsPhysicalEdits()
{
    const auto original = Building(); const auto digest = engineeringGeometrySha256(original);
    auto b = original; b.name = "renamed"; b.notes = "path:models/no-dependency"; b.orientationDegrees = 45;
    QCOMPARE(engineeringGeometrySha256(b), digest);
    b.height += 1; QVERIFY(engineeringGeometrySha256(b) != digest);
    b = original; b.baseElevation += 1; QVERIFY(engineeringGeometrySha256(b) != digest);
    b = original; b.footprint[0].setX(-1); QVERIFY(engineeringGeometrySha256(b) != digest);
    b = original; b.horizontalCrs = "LOCAL_METRES"; QVERIFY(engineeringGeometrySha256(b) != digest);
    b = original; b.id = "other-house"; QVERIFY(engineeringGeometrySha256(b) != digest);
}

void EngineeringAuthoringTests::admittedAssetChecksExactBytesRevisionAndObject()
{
    auto ref = ModelRef(); auto model = Model(); auto building = Building(); QString error;
    const auto admittedBytes = Json(model.toJson());
    const auto admittedSha = QString::fromLatin1(QCryptographicHash::hash(admittedBytes, QCryptographicHash::Sha256).toHex());
    const auto admittedSize = static_cast<quint64>(admittedBytes.size());
    ref.asset.expectedSha256 = admittedSha; ref.asset.sizeBytes = admittedSize;
    QVERIFY(ref.validateAgainst(model, building, admittedSha, admittedSize, &error));
    QVERIFY(!ref.validateAgainst(model, building, Sha('b'), admittedSize, &error));
    QVERIFY(!ref.validateAgainst(model, building, admittedSha, admittedSize - 1, &error));
    model.modelRevision = "r2"; QVERIFY(!ref.validateAgainst(model, building, admittedSha, admittedSize, &error));
    model = Model(); model.objectId = "other"; QVERIFY(!ref.validateAgainst(model, building, admittedSha, admittedSize, &error));
    model = Model(); building.height = 11; QVERIFY(!ref.validateAgainst(model, building, admittedSha, admittedSize, &error));
    building = Building(); model = Model(); model.verticalDatum = "other";
    QVERIFY(!ref.validateAgainst(model, building, admittedSha, admittedSize, &error));
}

void EngineeringAuthoringTests::optionalFieldPreservesLegacyFingerprint()
{
    ModelDraft legacy; const auto original = legacy.toJson(); const auto bytes = Json(original);
    auto root = original; EngineeringDraft::writeOptionalField(root, std::nullopt);
    QCOMPARE(Json(root), bytes); QCOMPARE(legacy.fingerprint(), QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    std::optional<EngineeringDraft> optional = Draft(); QString error;
    QVERIFY(EngineeringDraft::readOptionalField(root, optional, &error)); QVERIFY(!optional);
    EngineeringDraft::writeOptionalField(root, Draft()); QVERIFY(root.contains("engineering"));
    QVERIFY(EngineeringDraft::readOptionalField(root, optional, &error)); QVERIFY(optional);
    const auto before = optional->metadataFingerprint(); root.insert("engineering", QJsonValue(QJsonValue::Null));
    QVERIFY(!EngineeringDraft::readOptionalField(root, optional, &error)); QVERIFY(optional);
    QCOMPARE(optional->metadataFingerprint(), before);
    // This does not assert current production ModelDraft accepts engineering:
    // that integration is explicitly pending and absent here.
}

void EngineeringAuthoringTests::completeDraftRoundTripAndUnfinishedDraft()
{
    auto draft = Draft(); QString error; EngineeringDraft output;
    QVERIFY2(draft.crossValidate({Building()}, Profile(), &error), qPrintable(error));
    QVERIFY(EngineeringDraft::fromJson(draft.toJson(), output, &error));
    QCOMPARE(output.metadataFingerprint(), draft.metadataFingerprint());
    draft.plans[0].caseBindings.clear(); draft.plans[0].combinations.clear(); draft.plans[0].requestedChecks.clear();
    QVERIFY(draft.crossValidate({Building()}, Profile(), &error));
    QVERIFY(Model().properties.validate());
    QCOMPARE(Check().missingProperties(Model().properties), QStringList({"mass_kg", "friction_coefficient"}));
}

void EngineeringAuthoringTests::crossReferencesMustExist()
{
    auto draft = Draft(); auto profile = Profile(); QString error;
    draft.plans[0].caseBindings[0].rfCaseId = "missing";
    QVERIFY(!draft.crossValidate({Building()}, profile, &error));
    draft = Draft(); draft.plans[0].modelAssetId = "missing"; QVERIFY(!draft.validate(&error));
    draft = Draft(); draft.plans[0].objectId = "missing"; QVERIFY(!draft.crossValidate({Building()}, profile, &error));
    draft = Draft(); profile.cases.removeFirst(); QVERIFY(!draft.crossValidate({Building()}, profile, &error));
    profile = Profile(); profile.references.clear(); QVERIFY(!Draft().crossValidate({Building()}, profile, &error));
    profile = Profile(); profile.references[0].clauses.clear(); QVERIFY(!Draft().crossValidate({Building()}, profile, &error));
    auto b = Building(); b.height += 1; QVERIFY(!Draft().crossValidate({b}, Profile(), &error));
    draft = Draft(); draft.models.append(draft.models.first()); QVERIFY(!draft.validate(&error));
    draft = Draft(); draft.plans.append(draft.plans.first()); QVERIFY(!draft.validate(&error));
}

void EngineeringAuthoringTests::staticAndRecordedActionsHaveDistinctProvenance()
{
    auto recorded = Recorded().toJson(); auto declared = Static().staticResultant->toJson();
    QCOMPARE(recorded.value("action").toString(), QStringLiteral("fluid_on_building"));
    QCOMPARE(declared.value("action").toString(), QStringLiteral("declared_action_on_building"));
    EngineeringStaticResultant s; EngineeringRecordedLoadSource r; QString error;
    QVERIFY(EngineeringStaticResultant::fromJson(declared, s, &error));
    declared.insert("action", "fluid_on_building"); QVERIFY(!EngineeringStaticResultant::fromJson(declared, s, &error));
    recorded.insert("action", "declared_action_on_building"); QVERIFY(!EngineeringRecordedLoadSource::fromJson(recorded, r, &error));
}

void EngineeringAuthoringTests::noImplicitStaticVectorOrCoefficient()
{
    QVERIFY(!EngineeringStaticResultant{}.validate()); QVERIFY(!EngineeringCombinationTerm{}.validate());
    auto json = Term("wave").toJson(); json.remove("coefficient");
    EngineeringCombinationTerm term = Term("dead"); const auto before = Json(term.toJson()); QString error;
    QVERIFY(!EngineeringCombinationTerm::fromJson(json, term, &error)); QCOMPARE(Json(term.toJson()), before);
    json = Term("wave").toJson(); json.insert("coefficient", "1");
    QVERIFY(!EngineeringCombinationTerm::fromJson(json, term, &error));
    json = Static().staticResultant->toJson(); json.insert("values", QJsonArray{0, 0, -100});
    EngineeringStaticResultant value; QVERIFY(!EngineeringStaticResultant::fromJson(json, value, &error));
    json = Static().staticResultant->toJson(); json.insert("force_units", "kN");
    QVERIFY(!EngineeringStaticResultant::fromJson(json, value, &error));
    json = Static().staticResultant->toJson(); json.insert("component_order", QJsonArray{"Fy", "Fx", "Fz", "Mx", "My", "Mz"});
    QVERIFY(!EngineeringStaticResultant::fromJson(json, value, &error));
}

void EngineeringAuthoringTests::caseUnionRejectsAmbiguity()
{
    auto wave = Wave(); wave.staticResultant = *Static().staticResultant; QVERIFY(!wave.validate());
    wave = Wave(); wave.loadSnapshot.reset(); QVERIFY(!wave.validate());
    auto declared = Static(); declared.recorded = Recorded(); QVERIFY(!declared.validate());
    EngineeringCaseBinding output = Wave(); auto json = Static().toJson(); json.insert("source", QJsonValue(QJsonValue::Null));
    QVERIFY(!EngineeringCaseBinding::fromJson(json, output)); QCOMPARE(output.kind, QStringLiteral("recorded_object_loads"));
}

void EngineeringAuthoringTests::independentRecordedHistoriesNeverCombine()
{
    auto d = Draft(); auto second = Wave(); second.id = "wave-b"; second.actionId = "hydro-b";
    second.recorded->runId = "run-b"; second.recorded->runManifestSha256 = Sha('2');
    d.plans[0].caseBindings.append(second); d.plans[0].combinations[0].terms.append(Term("wave-b"));
    QVERIFY(!d.validate()); // Rejected even when exact time-grid SHA happens to match.
    d.plans[0].caseBindings.last().recorded->timeGridSha256 = Sha('3'); QVERIFY(!d.validate());
    d = Draft(); d.plans[0].combinations[0].terms = {Term("dead")}; QVERIFY(!d.validate());
    auto json = Recorded().toJson(); json.insert("time_policy", "linear_interpolation");
    EngineeringRecordedLoadSource output; QVERIFY(!EngineeringRecordedLoadSource::fromJson(json, output));
}

void EngineeringAuthoringTests::staticFrameAndMomentPointMustMatchExactly()
{
    auto d = Draft(); d.plans[0].caseBindings[1].staticResultant->referenceXyzM[0] += 1e-12; QVERIFY(!d.validate());
    d = Draft(); d.plans[0].caseBindings[1].staticResultant->horizontalCrs = "LOCAL_METRES"; QVERIFY(!d.validate());
    d = Draft(); d.plans[0].caseBindings[1].staticResultant->verticalDatum = "other"; QVERIFY(!d.validate());
    d = Draft(); d.plans[0].caseBindings[1].staticResultant->values[5] = std::numeric_limits<double>::quiet_NaN(); QVERIFY(!d.validate());
}

void EngineeringAuthoringTests::duplicateActionsAndUnknownEvaluationRejected()
{
    auto d = Draft(); d.plans[0].caseBindings[1].actionId = d.plans[0].caseBindings[0].actionId; QVERIFY(!d.validate());
    d = Draft(); d.plans[0].combinations[0].terms.append(Term("wave")); QVERIFY(!d.validate());
    auto json = Draft().plans[0].combinations[0].toJson(); json.insert("evaluation", "sum_component_peaks");
    EngineeringCombination output; QVERIFY(!EngineeringCombination::fromJson(json, output));
    json = Draft().plans[0].combinations[0].toJson(); json.insert("action_policy", "automatic_self_weight");
    QVERIFY(!EngineeringCombination::fromJson(json, output));
}

void EngineeringAuthoringTests::scalarScheduleAndMatrixBounds()
{
    auto d = Draft(); d.plans[0].caseBindings.clear(); d.plans[0].combinations.clear(); d.plans[0].requestedChecks.clear();
    for (int i = 0; i < 7; ++i) {
        auto c = Wave(); c.id = QStringLiteral("wave-%1").arg(i); c.actionId = c.id;
        c.recorded->sampleCount = 100000; c.recorded->lastCompletedStep = 99999; c.recorded->lastTimeS = 99999;
        d.plans[0].caseBindings.append(c);
    }
    QVERIFY(!d.validate()); d.plans[0].caseBindings.removeLast(); QVERIFY(d.validate());
    d = Draft(); d.plans[0].requestedChecks.clear();
    for (int i = 0; i < 32; ++i) { auto c = Check(); c.checkId = QStringLiteral("check-%1").arg(i); d.plans[0].requestedChecks.append(c); }
    QVERIFY(d.validate()); auto c = Check(); c.checkId = "check-33"; d.plans[0].requestedChecks.append(c); QVERIFY(!d.validate());
    auto oversized = Draft().plans[0]; oversized.caseBindings.fill(Wave(), 17); QVERIFY(!oversized.validate());
    auto locator = ModelRef().asset; locator.sizeBytes = StructuralModelAsset::MaximumBytes + 1;
    auto ref = ModelRef(); ref.asset = locator; QVERIFY(!ref.validate());
}

void EngineeringAuthoringTests::requestedCheckBasisAndCompletenessAreSeparate()
{
    auto c = Check(); StructuralModelProperties properties;
    QVERIFY(c.validate()); QCOMPARE(c.missingProperties(properties).size(), 2);
    properties.massKg = 100; QCOMPARE(c.missingProperties(properties), QStringList{"friction_coefficient"});
    c.applicability = "not_applicable"; c.justification.clear(); QVERIFY(!c.validate());
    c = Check(); c.referenceId = "basis-a"; c.clauses = {"fixture-clause"}; QVERIFY(!c.validate());
    c = Check(); c.basisKind = "normative_reference"; c.referenceId = "basis-a"; c.clauses = {"fixture-clause"}; QVERIFY(c.validate());
    c.clauses.clear(); QVERIFY(!c.validate());
    auto json = Check().toJson(); json.insert("status", "PASS");
    EngineeringRequestedCheck output; QVERIFY(!EngineeringRequestedCheck::fromJson(json, output));
    QCOMPARE(Profile().toJson().value("status").toString(), QStringLiteral("draft"));
}

void EngineeringAuthoringTests::knownLocatorVisitorIsTransactional()
{
    auto d = Draft(); const auto before = d.metadataFingerprint(); QStringList visited; QString error;
    QVERIFY(d.visitAssetLocators([&](QString& path, EngineeringAssetRole role) {
        visited.append(path);
        if (role == EngineeringAssetRole::StructuralModelInput) path = "external:models/rebased.json";
        else path = "loads/rebased/manifest.json";
        return true;
    }, &error));
    QCOMPARE(visited, QStringList({"models/model-a.json", "loads/wave/manifest.json"}));
    QCOMPARE(d.plans[0].caseBindings[0].basis, Draft().plans[0].caseBindings[0].basis);
    QVERIFY(d.metadataFingerprint() != before);
    const auto after = d.metadataFingerprint(); int count = 0;
    QVERIFY(!d.visitAssetLocators([&](QString& path, EngineeringAssetRole) { path = "temporary"; return ++count < 2; }, &error));
    QCOMPARE(d.metadataFingerprint(), after);
    QVERIFY(!d.visitAssetLocators([](QString& path, EngineeringAssetRole) { path = QStringLiteral("bad\npath"); return true; }, &error));
    QCOMPARE(d.metadataFingerprint(), after);
}

void EngineeringAuthoringTests::locatorRebaseChangesCasButNotContentIdentity()
{
    auto d = Draft(); const auto metadata = d.metadataFingerprint(); const auto content = d.contentFingerprint();
    QVERIFY(!metadata.isEmpty()); QVERIFY(!content.isEmpty());
    QVERIFY(d.visitAssetLocators([](QString& path, EngineeringAssetRole) { path = QStringLiteral("external:/other/") + path; return true; }));
    QVERIFY(d.metadataFingerprint() != metadata); QCOMPARE(d.contentFingerprint(), content);
    d.models[0].asset.expectedSha256 = Sha('9'); QVERIFY(d.contentFingerprint() != content);
    auto json = ModelRef().asset.toJson(); json.insert("size_bytes", "0100"); EngineeringAssetLocator locator;
    QVERIFY(!EngineeringAssetLocator::fromJson(json, locator));
    json = ModelRef().asset.toJson(); json.insert("expected_sha256", Sha('a').toUpper());
    QVERIFY(!EngineeringAssetLocator::fromJson(json, locator));
    // A literal locator is accepted without touching or canonicalizing a file.
    locator = {"external:../literal.json", Sha('a'), 100}; QVERIFY(locator.validate(1024));
}

void EngineeringAuthoringTests::unknownSchemaAndFieldsDoNotMutateOutput()
{
    auto output = Draft(); const auto before = output.metadataFingerprint(); auto json = Draft().toJson();
    json.insert("schema_version", 2); QVERIFY(!EngineeringDraft::fromJson(json, output)); QCOMPARE(output.metadataFingerprint(), before);
    json = Draft().toJson(); json.insert("certified", true); QVERIFY(!EngineeringDraft::fromJson(json, output)); QCOMPARE(output.metadataFingerprint(), before);
    json = Draft().toJson(); json.insert("plans", QJsonValue(QJsonValue::Null)); QVERIFY(!EngineeringDraft::fromJson(json, output)); QCOMPARE(output.metadataFingerprint(), before);
    auto model = ModelRef().toJson(); model.insert("format_version", "1"); StructuralModelAssetRef ref;
    QVERIFY(!StructuralModelAssetRef::fromJson(model, ref));
}

void EngineeringAuthoringTests::unloadedSeriesCannotFabricateSource()
{
    BuildingLoadSeries unloaded; auto output = Recorded(); const auto before = Json(output.toJson()); QString error;
    QVERIFY(!EngineeringRecordedLoadSource::fromSeries(unloaded, "house-a", Sha('e'), Sha('f'), output, &error));
    QVERIFY(!error.isEmpty()); QCOMPARE(Json(output.toJson()), before);
    QVERIFY(!output.matchesSeries(unloaded, Sha('e'), Sha('f'), &error));
}

void EngineeringAuthoringTests::rawJsonAdmissionPrecedesSerialization()
{
    auto output = Draft(); const auto before = output.metadataFingerprint(); QString error;
    QVERIFY(EngineeringDraft::fromJsonBytes(Json(Draft().toJson()), output, &error));
    QVERIFY(!EngineeringDraft::fromJsonBytes(QByteArray("{"), output, &error));
    QVERIFY(!EngineeringDraft::fromJsonBytes(QByteArray(EngineeringDraft::MaximumDocumentBytes + 1, ' '), output, &error));
    QJsonValue deep = QJsonObject{{"unknown", true}};
    for (int i = 0; i < 80; ++i) deep = QJsonArray{deep};
    auto root = Draft().toJson(); root.insert("unknown", deep);
    QVERIFY(!EngineeringDraft::fromJson(root, output, &error));
    QVERIFY(error.contains("admission")); QCOMPARE(output.metadataFingerprint(), before);
    root = Draft().toJson(); root.insert("unknown", QString(8 * 1024 * 1024 + 1, QLatin1Char('x')));
    QVERIFY(!EngineeringDraft::fromJson(root, output, &error));
    QVERIFY(error.contains("admission")); QCOMPARE(output.metadataFingerprint(), before);
    StructuralModelAsset asset;
    QVERIFY(StructuralModelAsset::fromJsonBytes(Json(Model().toJson()), asset, &error));
    QVERIFY(!StructuralModelAsset::fromJsonBytes(QByteArray(StructuralModelAsset::MaximumBytes + 1, ' '), asset, &error));
    QCOMPARE(asset.modelId, QStringLiteral("model-a"));
}

void EngineeringAuthoringTests::rawDecodedDuplicateKeysAreRejected()
{
    QJsonObject output{{"retained", true}}; QString error;
    const auto before = Json(output);
    for (const auto& bytes : {QByteArray(R"({"mass_kg":1,"mass_kg":2})"),
        QByteArray(R"({"mass_kg":1,"mass_\u006bg":2})"),
        QByteArray(R"({"properties":{"mass_kg":1,"mass_kg":2}})"),
        QByteArray(R"({"a":{"\uD83D\uDE00":1,"\ud83d\ude00":2}})")}) {
        QVERIFY(!StrictEngineeringJson::parseObject(bytes, 1024, output, &error));
        QVERIFY(error.contains("Duplicate decoded")); QCOMPARE(Json(output), before);
    }
    QVERIFY(StrictEngineeringJson::parseObject(QByteArray(R"({"mass_\u006bg":null,"other":2,"nested":{"mass_kg":1}})"), 1024, output, &error));
    QVERIFY(output.value("mass_kg").isNull()); QCOMPARE(output.value("other").toInt(), 2);
    const auto modelBytes = Json(Model().toJson()); StructuralModelAsset model;
    auto duplicated = modelBytes; duplicated.replace("\"mass_kg\":null", "\"mass_kg\":1,\"mass_kg\":2");
    QVERIFY(!StructuralModelAsset::fromJsonBytes(duplicated, model, &error));
    QVERIFY(StructuralModelAsset::fromJsonBytes(modelBytes, model, &error));
    QCOMPARE(Json(model.toJson()), modelBytes);
}
void EngineeringAuthoringTests::rawUtf8AndSyntaxBoundaries()
{
    QJsonObject output; QString error;
    for (const auto& bytes : {QByteArray(R"({"x":"\uD800"})"), QByteArray(R"({"x":"\uDC00"})"),
        QByteArray(R"({"x":01})"), QByteArray(R"({"x":1.})"), QByteArray(R"({"x":1e})"),
        QByteArray(R"({"x":true,})"), QByteArray("{}x"), QByteArray::fromHex("7b2278223a22c080227d"),
        QByteArray::fromHex("7b2278223a22eda080227d"), QByteArray::fromHex("efbbbf7b7d")})
        QVERIFY(!StrictEngineeringJson::parseObject(bytes, 1024, output, &error));
    const QByteArray acceptedJson(R"({"x":-1.25e+2,"ok":[true,false,null,"\uD83D\uDE00"]})");
    QVERIFY(StrictEngineeringJson::parseObject(acceptedJson, 1024, output, &error));
    QCOMPARE(output.value("x").toDouble(), -125.0);
    QByteArray deep = "0"; for (int i = 0; i < 65; ++i) deep = '[' + deep + ']';
    deep = "{\"x\":" + deep + '}';
    QVERIFY(!StrictEngineeringJson::parseObject(deep, 1024, output, &error));
}

void EngineeringAuthoringTests::typedUtf16IdentityIsLossless()
{
    const QString high(1,QChar(ushort(0xd800))),low(1,QChar(ushort(0xdc00)));
    for(const auto& invalid:{high,low,high+"x"}){
        auto b=Building();b.horizontalCrs=invalid;QVERIFY(engineeringGeometrySha256(b).isEmpty());
        b=Building();b.verticalDatum=invalid;QVERIFY(engineeringGeometrySha256(b).isEmpty());
        auto model=Model();model.modelRevision=invalid;QVERIFY(!model.validate());
        auto ref=ModelRef();ref.asset.path=invalid;QVERIFY(!ref.validate());
    }
    const QString scalar=QString::fromUcs4(U"\U0001F600");
    QVERIFY(StrictEngineeringJson::wellFormedUtf16(scalar));
    auto model=Model();model.modelRevision="revision-"+scalar;StructuralModelAsset decoded;
    QVERIFY(model.validate());QVERIFY(StructuralModelAsset::fromJsonBytes(Json(model.toJson()),decoded));
    QCOMPARE(decoded.modelRevision,model.modelRevision);
    auto ref=ModelRef();ref.asset.path="models/"+scalar+".json";QVERIFY(ref.validate());
}
void EngineeringAuthoringTests::canonicalMatchesPreparedRecordedGeometry_data()
{
    QTest::addColumn<int>("variant");
    QTest::newRow("clockwise")<<0;QTest::newRow("rotated-start")<<1;QTest::newRow("redundant-straight-vertex")<<2;
}
void EngineeringAuthoringTests::canonicalMatchesPreparedRecordedGeometry()
{
    QFETCH(int,variant);QTemporaryDir temporary;QVERIFY(temporary.isValid());QString error;
    auto b=Building();b.baseElevation=-10;b.height=30;
    const QVector<QPointF> canonical{{2.1,2.1},{2.9,2.1},{2.9,2.9},{2.1,2.9}};
    b.footprint=canonical;
    if(variant==0)std::reverse(b.footprint.begin(),b.footprint.end());
    else if(variant==1)std::rotate(b.footprint.begin(),b.footprint.begin()+2,b.footprint.end());
    else b.footprint.insert(1,QPointF(2.5,2.1));
    const auto original=b.toJson();ModelDraft draft;draft.buildings={b};
    std::array<double,25> depth{},raster{};std::array<uint8_t,25> valid{};depth.fill(10);valid.fill(1);raster.fill(.5);
    nsktsh_solver_grid_v1 root{};root.struct_size=sizeof(root);root.parent_index=-1;root.id={"root",4};root.rows=root.columns=5;root.spacing_x=root.spacing_y=1;root.depth=depth.data();root.valid=valid.data();root.value_count=25;
    const auto geometry=PreparedBuildingGeometry::prepareRoot(draft,root,b.horizontalCrs,b.verticalDatum,true,&error);
    QVERIFY2(geometry,qPrintable(error));
    nsktsh_solver_input_v3 input{};input.abi_version=NSKTSH_SOLVER_ABI_V3;input.struct_size=sizeof(input);input.structures=geometry->abi();
    auto& v2=input.base;v2.abi_version=NSKTSH_SOLVER_ABI_V2;v2.struct_size=sizeof(v2);
    auto& base=v2.base;base.abi_version=NSKTSH_SOLVER_ABI_V1;base.struct_size=sizeof(base);base.grids=&root;base.grid_count=1;base.steps=1;base.step_seconds=.25;base.settings_json={"{}",2};
    v2.gauges.struct_size=sizeof(v2.gauges);v2.gauges.quantity=NSKTSH_SOLVER_QUANTITY_ETA;v2.native_output.struct_size=sizeof(v2.native_output);v2.raster_quantity_mask=NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);v2.required_capabilities=NSKTSH_SOLVER_CAP_REGULAR_GRID|NSKTSH_SOLVER_CAP_RASTER_OUTPUT|NSKTSH_SOLVER_CAP_CANCELLATION;
    const auto path=temporary.filePath("recorded");
    SolverResultPackage package(path,"fixture-run","artificial-no-provider","1",b.horizontalCrs,b.verticalDatum,input,0,1024*1024,1024*1024,{});
    QVERIFY2(package.begin(&error),qPrintable(error));std::array<double,6> loads{10,-20,0,40,-50,60};
    for(quint64 step:{quint64(0),quint64(1)}){nsktsh_solver_object_load_sample_v3 sample{sizeof(nsktsh_solver_object_load_sample_v3),0,step,static_cast<double>(step)*.25,1,loads.data()};QVERIFY2(package.appendBuildingLoad(sample,&error),qPrintable(error));}
    nsktsh_solver_frame_v1 frame{};frame.struct_size=sizeof(frame);frame.quantity={"water_surface_elevation",23};frame.units={"m",1};frame.timestep=1;frame.time_seconds=.25;frame.rows=frame.columns=5;frame.values=raster.data();frame.value_count=25;
    QVERIFY2(package.appendFrame(frame,&error),qPrintable(error));QVERIFY2(package.finish({},&error),qPrintable(error));
    ResultDataset result;QVERIFY2(result.loadRunPackage(path,"fixture-run",&error),qPrintable(error));const auto series=result.buildingLoads();QVERIFY(series);
    const auto hashFile=[&](const QString& relative){QFile file(QDir(path).filePath(relative));if(!file.open(QIODevice::ReadOnly))return QString();return QString::fromLatin1(QCryptographicHash::hash(file.readAll(),QCryptographicHash::Sha256).toHex());};
    EngineeringRecordedLoadSource source;const auto geometrySha=hashFile("results/building_geometry.v1.json"),loadsSha=hashFile("results/building_loads.csv");
    QVERIFY2(EngineeringRecordedLoadSource::fromSeries(*series,b.id,geometrySha,loadsSha,source,&error),qPrintable(error));
    QCOMPARE(source.authoringGeometrySha256,QString::fromLatin1(engineeringGeometrySha256(b)));
    QVERIFY(source.matchesSeries(*series,geometrySha,loadsSha,&error));QCOMPARE(Json(b.toJson()),Json(original));
    auto changed=b;changed.height+=1;QVERIFY(QString::fromLatin1(engineeringGeometrySha256(changed))!=source.authoringGeometrySha256);
    changed=b;changed.footprint[0].rx()-=.1;QVERIFY(QString::fromLatin1(engineeringGeometrySha256(changed))!=source.authoringGeometrySha256);
}

void EngineeringAuthoringTests::typedAggregateBudgetPrecedesWholeSerialization()
{
    const auto original=Draft();auto shared=original.plans[0];shared.combinations.clear();shared.requestedChecks.clear();
    for(int i=0;i<16;++i){auto combo=original.plans[0].combinations[0];combo.id=QStringLiteral("comb-%1").arg(i);shared.combinations.append(combo);}
    const QString longText(4096,QLatin1Char('x'));
    for(int i=0;i<512;++i){auto check=Check();check.checkId=QStringLiteral("check-%1").arg(i);check.combinationIds={QStringLiteral("comb-%1").arg(i/32)};check.justification=longText;shared.requestedChecks.append(check);}
    QVERIFY(shared.validate());EngineeringDraft oversized;
    for(int i=0;i<32;++i){auto model=ModelRef();model.assetId=QStringLiteral("asset-%1").arg(i);model.modelId=QStringLiteral("model-%1").arg(i);oversized.models.append(model);auto plan=shared;plan.objectId=QStringLiteral("object-%1").arg(i);plan.modelAssetId=model.assetId;plan.caseBindings[0].recorded->objectId=plan.objectId;oversized.plans.append(plan);}
    QString error;QVERIFY(!oversized.validate(&error));QVERIFY(error.contains("before whole-tree"));
    QVERIFY(oversized.metadataFingerprint().isEmpty());QVERIFY(oversized.contentFingerprint().isEmpty());
    bool called=false;QVERIFY(!oversized.visitAssetLocators([&](QString&,EngineeringAssetRole){called=true;return true;},&error));QVERIFY(!called);
    QVERIFY(oversized.toJson().isEmpty()); // Budget guard, never serialize the large fixture to compare a sentinel.
    auto decoded=original;QVERIFY(EngineeringDraft::fromJson(original.toJson(),decoded,&error));QCOMPARE(decoded.metadataFingerprint(),original.metadataFingerprint());
}

void EngineeringAuthoringTests::nearBudgetContentIdentityNeverDependsOnLocatorLength()
{
    auto templatePlan=Draft().plans[0];templatePlan.combinations.clear();templatePlan.requestedChecks.clear();
    for(int i=0;i<16;++i){auto combination=Draft().plans[0].combinations[0];combination.id=QStringLiteral("comb-%1").arg(i);templatePlan.combinations.append(combination);}
    for(int i=0;i<512;++i){auto check=Check();check.checkId=QStringLiteral("check-%1").arg(i);check.combinationIds={QStringLiteral("comb-%1").arg(i/32)};check.justification=QString(1024,QLatin1Char('x'));templatePlan.requestedChecks.append(check);}
    EngineeringDraft d;for(int i=0;i<2;++i){auto ref=ModelRef();ref.assetId=QStringLiteral("asset-%1").arg(i);ref.modelId=QStringLiteral("model-%1").arg(i);ref.asset.path="a";d.models.append(ref);auto plan=templatePlan;plan.objectId=QStringLiteral("object-%1").arg(i);plan.modelAssetId=ref.assetId;plan.caseBindings[0].recorded->objectId=plan.objectId;plan.caseBindings[0].loadSnapshot->path="a";d.plans.append(plan);}
    QVERIFY(d.validate());const qsizetype target=EngineeringDraft::MaximumDocumentBytes-32;
    auto remaining=target-Json(d.toJson()).size();QVERIFY(remaining>0);
    for(auto& plan:d.plans)for(auto& check:plan.requestedChecks){const auto addition=std::min<qsizetype>(4096-check.justification.size(),remaining);check.justification+=QString(addition,QLatin1Char('x'));remaining-=addition;}
    QCOMPARE(remaining,qsizetype(0));QVERIFY(d.validate());QCOMPARE(Json(d.toJson()).size(),target);
    const auto content=d.contentFingerprint(),metadata=d.metadataFingerprint();QVERIFY(!content.isEmpty());
    QVERIFY(d.visitAssetLocators([](QString& path,EngineeringAssetRole){path="bb";return true;}));
    QCOMPARE(d.contentFingerprint(),content);QVERIFY(d.metadataFingerprint()!=metadata);QVERIFY(d.validate());
    QCOMPARE(Json(d.toJson()).size(),target+4); // Both real drafts fit; a growing20-byte sentinel would not.
}

QTEST_GUILESS_MAIN(EngineeringAuthoringTests)
#include "EngineeringAuthoringTests.moc"
