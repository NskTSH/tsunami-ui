#include "model/ModelDraft.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

#include <algorithm>
#include <limits>

namespace {
BuildingModel Building(const QString& id = QStringLiteral("building-1"))
{
    BuildingModel value;
    value.id = id;
    value.name = QStringLiteral("Здание у берега");
    value.footprint = {{100, 200}, {110, 200}, {110, 208}, {100, 208}};
    value.horizontalCrs = QStringLiteral("Declared local Cartesian metres");
    value.verticalDatum = QStringLiteral("Declared datum");
    value.baseElevation = 2.0;
    value.floorElevation = 2.5;
    value.height = 12;
    value.openingsFraction = 0.3;
    value.material = QStringLiteral("Железобетон — исходные данные требуют сверки");
    value.foundation = QStringLiteral("Свайный, параметры пока не заданы");
    value.structuralReference = QStringLiteral("External engineering model identity, not an imported file");
    return value;
}

QJsonObject Domain()
{
    return {{"schema_version", 1}, {"source_path", "terrain.asc"}, {"output_directory", "prepared"},
        {"horizontal_crs", "local Cartesian m"}, {"vertical_datum", "declared"}, {"crop_enabled", true},
        {"crop_row", 1}, {"crop_column", 2}, {"crop_rows", 12}, {"crop_columns", 16},
        {"refinement_ratio", 2}, {"build_mesh", true}, {"definition_enabled", false},
        {"definition", QJsonObject{{"schema_version", 1}, {"levels", QJsonArray{}},
            {"adaptation", QJsonObject{{"enabled", false}}}}},
        {"prepared_manifest_path", "prepared/domain_manifest.json"},
        {"runup", QJsonObject{
            {"solver_id", "prepared-adaptive-dg-cpu"}, {"still_water_level", 0.0},
            {"step_seconds", 0.02}, {"steps", 500}, {"max_cfl", 0.2},
            {"hierarchy_time_stepping", "synchronous"}, {"dry_depth", 1e-5},
            {"dynamic_adaptation", true}, {"adaptation_interval", 10}, {"maximum_refinement_levels", 3},
            {"maximum_elements", 2000}, {"refine_threshold", 0.1}, {"coarsen_threshold", 0.01},
            {"refine_wet_front", true}, {"boundary_model", "reflective"}, {"patch_enabled", false},
            {"interface_column", 3}, {"patch_ratio", 2}, {"source_license", "user-provided"},
            {"source_version", "revision-1"}, {"wave_enabled", true}, {"center_x", 10.0}, {"center_y", 20.0},
            {"semi_axis_x", 4.0}, {"semi_axis_y", 6.0}, {"amplitude", 0.5}, {"rotation_degrees", 12.0}}}};
}
}

class ModelDraftTests : public QObject
{
    Q_OBJECT
private slots:
    void defaultIsIncompleteDraftNotCompliance();
    void roundTripPreservesBuildingDomainAndChosenNorms();
    void polygonAdmissionRejectsDegenerateCrossingAndTouchingGeometry();
    void polygonAdmissionRetainsConcavityAndTranslatedGeometry();
    void malformedModelJsonIsTransactional();
    void boundedAuthoringDomainDefersNumericalAdmission();
    void normativeExclusionsDatesAndStatusesAreValidated();
    void identityAndSharedBudgetsAreEnforced();
};

void ModelDraftTests::defaultIsIncompleteDraftNotCompliance()
{
    ModelDraft draft;
    QString error;
    QVERIFY2(draft.validate(&error), qPrintable(error));
    QVERIFY(draft.domainPreparation.isEmpty());
    QVERIFY(draft.buildings.isEmpty());
    QCOMPARE(draft.rfProfile.references.size(), 3);
    QCOMPARE(draft.rfProfile.toJson().value("status").toString(), QStringLiteral("draft"));
    QVERIFY(draft.rfProfile.applicationBasis.isEmpty());
    QVERIFY(draft.rfProfile.reviewedOn.isEmpty());
    for (const auto& reference : draft.rfProfile.references)
        QCOMPARE(reference.applicability, QStringLiteral("needs_review"));
    QCOMPARE(draft.fingerprint().size(), 64);
    ModelDraft restored;
    QVERIFY2(ModelDraft::fromJson(draft.toJson(), restored, &error), qPrintable(error));
    QVERIFY(restored == draft);
}

void ModelDraftTests::roundTripPreservesBuildingDomainAndChosenNorms()
{
    ModelDraft draft;
    draft.domainPreparation = Domain();
    draft.buildings = {Building()};
    draft.rfProfile.projectStage = QStringLiteral("Исследовательская постановка");
    draft.rfProfile.projectDate = QStringLiteral("2026-11-06");
    draft.rfProfile.applicationBasis = QStringLiteral("Применимые требования ещё проверяются инженером");
    draft.rfProfile.references[0].edition = QStringLiteral("Selected exact edition; never auto-updated");
    draft.rfProfile.references[0].clauses = {QStringLiteral("5.4.9"), QStringLiteral("9.2")};
    draft.rfProfile.references[0].applicability = QStringLiteral("applicable");
    draft.rfProfile.references[1].sourceSha256 = QString(64, QLatin1Char('a'));
    RfDesignCase designCase;
    designCase.id = QStringLiteral("case-a"); designCase.name = QStringLiteral("Проверяемый сценарий");
    designCase.directionDegrees = 270; designCase.waterLevel = 3.25;
    draft.rfProfile.cases = {designCase};
    QString error;
    QVERIFY2(draft.validate(&error), qPrintable(error));
    const auto bytes = QJsonDocument(draft.toJson()).toJson(QJsonDocument::Compact);
    ModelDraft restored;
    QVERIFY2(ModelDraft::fromJson(QJsonDocument::fromJson(bytes).object(), restored, &error), qPrintable(error));
    QVERIFY(restored == draft);
    QCOMPARE(restored.fingerprint(), draft.fingerprint());
    QCOMPARE(restored.buildings[0].structuralReference, draft.buildings[0].structuralReference);
    QCOMPARE(restored.rfProfile.references[0].edition, draft.rfProfile.references[0].edition);
    restored.buildings[0].height += 1;
    QVERIFY(restored.fingerprint() != draft.fingerprint());
}

void ModelDraftTests::polygonAdmissionRejectsDegenerateCrossingAndTouchingGeometry()
{
    QString error;
    for (const QVector<QPointF>& invalid : {
            QVector<QPointF>{{0, 0}, {1, 0}},
            QVector<QPointF>{{0, 0}, {1, 0}, {2, 0}},
            QVector<QPointF>{{0, 0}, {2, 2}, {0, 2}, {2, 0}},
            QVector<QPointF>{{0, 0}, {2, 0}, {2, 2}, {1, 0}, {0, 2}},
            QVector<QPointF>{{0, 0}, {2, 0}, {2, 2}, {0, 2}, {0, 0}}}) {
        auto value = Building(); value.footprint = invalid;
        QVERIFY(!value.validate(&error));
        QVERIFY(!error.isEmpty());
    }
    auto value = Building();
    value.height = -1;
    QVERIFY(!value.validate(&error));
    value = Building(); value.footprint[0].setX(std::numeric_limits<double>::infinity());
    QVERIFY(!value.validate(&error));
    value = Building(); value.openingsFraction = 1.1;
    QVERIFY(!value.validate(&error));
    value = Building(); value.floorElevation = value.baseElevation - 1;
    QVERIFY(!value.validate(&error));
}

void ModelDraftTests::polygonAdmissionRetainsConcavityAndTranslatedGeometry()
{
    auto value = Building();
    value.footprint = {{0, 0}, {4, 0}, {4, 4}, {2, 2}, {0, 4}};
    QString error;
    QVERIFY2(value.validate(&error), qPrintable(error));
    for (auto& point : value.footprint) point += QPointF(100000000, -100000000);
    QVERIFY2(value.validate(&error), qPrintable(error));
    std::reverse(value.footprint.begin(), value.footprint.end());
    QVERIFY2(value.validate(&error), qPrintable(error));
    BuildingModel restored;
    QVERIFY2(BuildingModel::fromJson(value.toJson(), restored, &error), qPrintable(error));
    QVERIFY(restored == value);
}

void ModelDraftTests::malformedModelJsonIsTransactional()
{
    ModelDraft sentinel; sentinel.buildings = {Building(QStringLiteral("keep-me"))};
    const auto original = sentinel.fingerprint();
    ModelDraft input; input.buildings = {Building()};
    const auto good = input.toJson();
    QVector<QJsonObject> malformed;
    auto bad = good; bad.insert("schema_version", 2); malformed.append(bad);
    bad = good; bad.insert("unexpected", true); malformed.append(bad);
    bad = good; bad.remove("rf_profile"); malformed.append(bad);
    bad = good; auto catalog = bad.value("buildings").toArray(); auto building = catalog[0].toObject();
    building.insert("height", "12"); catalog[0] = building; bad.insert("buildings", catalog); malformed.append(bad);
    bad = good; catalog = bad.value("buildings").toArray(); building = catalog[0].toObject();
    building.insert("openings_fraction", QJsonValue(QJsonValue::Null)); catalog[0] = building; bad.insert("buildings", catalog); malformed.append(bad);
    bad = good; auto rf = bad.value("rf_profile").toObject(); rf.insert("status", "PASS"); bad.insert("rf_profile", rf); malformed.append(bad);
    for (const auto& object : malformed) {
        QString error;
        QVERIFY(!ModelDraft::fromJson(object, sentinel, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(sentinel.fingerprint(), original);
    }
}

void ModelDraftTests::boundedAuthoringDomainDefersNumericalAdmission()
{
    QString error;
    QVERIFY(ModelDraft::validateDomainPreparation({}, &error));
    auto domain = Domain();
    auto runup = domain.value("runup").toObject();
    runup.insert("coarsen_threshold", 1.0); // Invalid for solve, valid editable draft.
    domain.insert("runup", runup);
    QVERIFY2(ModelDraft::validateDomainPreparation(domain, &error), qPrintable(error));
    auto bad = domain; bad.insert("source_path", 7);
    QVERIFY(!ModelDraft::validateDomainPreparation(bad, &error));
    bad = domain; bad.insert("crop_rows", 1.5);
    QVERIFY(!ModelDraft::validateDomainPreparation(bad, &error));
    bad = domain; bad.insert("unexpected", false);
    QVERIFY(!ModelDraft::validateDomainPreparation(bad, &error));
    bad = domain; runup = bad.value("runup").toObject(); runup.insert("max_cfl", "0.2"); bad.insert("runup", runup);
    QVERIFY(!ModelDraft::validateDomainPreparation(bad, &error));
    bad = domain; bad.remove("definition");
    QVERIFY(!ModelDraft::validateDomainPreparation(bad, &error));
}

void ModelDraftTests::normativeExclusionsDatesAndStatusesAreValidated()
{
    RfDesignProfile profile;
    QString error;
    profile.references[0].applicability = QStringLiteral("not_applicable");
    QVERIFY(!profile.validate(&error));
    profile.references[0].justification = QStringLiteral("Reason retained for engineering review");
    QVERIFY2(profile.validate(&error), qPrintable(error));
    profile.projectDate = QStringLiteral("2026-02-30");
    QVERIFY(!profile.validate(&error));
    profile.projectDate = QStringLiteral("2026-11-06");
    profile.references[0].sourceUrl = QStringLiteral("file:///C:/untrusted");
    QVERIFY(!profile.validate(&error));
    profile.references[0].sourceUrl.clear();
    profile.references[0].applicability = QStringLiteral("PASS");
    QVERIFY(!profile.validate(&error));
    profile.references[0].applicability = QStringLiteral("needs_review");
    profile.references[0].sourceSha256 = QStringLiteral("not-a-hash");
    QVERIFY(!profile.validate(&error));
    profile.references[0].sourceSha256 = QString(64, QLatin1Char('a')) + QLatin1Char('\n');
    QVERIFY(!profile.validate(&error));
    profile.references[0].sourceSha256.clear();
    profile.profileId += QLatin1Char('\n');
    QVERIFY(!profile.validate(&error));
}

void ModelDraftTests::identityAndSharedBudgetsAreEnforced()
{
    ModelDraft draft; draft.buildings = {Building(), Building()};
    QString error;
    QVERIFY(!draft.validate(&error));
    draft.buildings[1].id = QStringLiteral("building-2");
    QVERIFY2(draft.validate(&error), qPrintable(error));
    draft.buildings[1].id = QStringLiteral("../not-an-id");
    QVERIFY(!draft.validate(&error));
    draft.buildings[1].id = QStringLiteral("building-2\n");
    QVERIFY(!draft.validate(&error));
    draft = ModelDraft{};
    for (qsizetype i = 0; i <= ModelDraft::MaximumBuildings; ++i)
        draft.buildings.append(Building(QStringLiteral("building-%1").arg(i)));
    QVERIFY(!draft.validate(&error));
    draft = ModelDraft{}; draft.rfProfile.references.append(draft.rfProfile.references[0]);
    QVERIFY(!draft.validate(&error));
}

QTEST_APPLESS_MAIN(ModelDraftTests)
#include "ModelDraftTests.moc"
