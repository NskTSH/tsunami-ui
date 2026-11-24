#include "WorkspaceScenarioFixtures_p.h"

#include <QJsonDocument>
#include <QtTest>
#include <limits>

using namespace WorkspaceScenarioFixtures;

class WorkspaceSourceBindingTests : public QObject
{
    Q_OBJECT
private slots:
    void terrainRetainsOriginalIdentityGeometryAndInterpretation();
    void indexOnlyZDoesNotInventRegistration();
    void opaqueAuxiliaryQuantitiesNeverGainTerrainNormalization();
    void malformedAndUnknownBindingIsTransactional_data();
    void malformedAndUnknownBindingIsTransactional();
    void originalExtentAndEncodedBudgetsAreIndependent();
};

void WorkspaceSourceBindingTests::terrainRetainsOriginalIdentityGeometryAndInterpretation()
{
    const auto original = Terrain(); QString error;
    QVERIFY2(original.validate(&error), qPrintable(error));
    const auto json = original.toJson();
    QCOMPARE(json.value("quantity"), QJsonValue("bed_elevation"));
    QCOMPARE(json.value("units"), QJsonValue("m"));
    QCOMPARE(json.value("encoded_bytes"), QJsonValue("137"));
    QVERIFY(!json.contains("path")); QVERIFY(!json.contains("generation"));
    WorkspaceSourceBinding restored;
    QVERIFY2(WorkspaceSourceBinding::fromJson(json, restored, &error), qPrintable(error));
    QVERIFY(restored == original); QCOMPARE(restored.fingerprint(), original.fingerprint());
    QVERIFY(restored.terrain); QCOMPARE(restored.terrain->metadata.rows, 2); QCOMPARE(restored.terrain->metadata.columns, 3);
    auto changed = restored; changed.terrain->metadata.importOptions.noDataEnabled = true;
    changed.terrain->metadata.importOptions.noDataValue = -9999;
    QVERIFY(changed.validate()); QVERIFY(changed.fingerprint() != original.fingerprint());
    QCOMPARE(changed.sourceSha256, original.sourceSha256); // Interpretation never redefines original byte identity.
}

void WorkspaceSourceBindingTests::indexOnlyZDoesNotInventRegistration()
{
    auto value = Terrain(); value.format = "z";
    auto& terrain = *value.terrain; terrain.horizontalCrs.clear(); terrain.verticalDatum.clear();
    auto& metadata = terrain.metadata; metadata.format = "z"; metadata.sourceConvention = "positive_down";
    metadata.georeferenced = false; metadata.xllCorner = 0; metadata.yllCorner = 0; metadata.cellSize = 0;
    QVERIFY(value.validate());
    WorkspaceSourceBinding restored;
    QVERIFY(WorkspaceSourceBinding::fromJson(value.toJson(), restored));
    QVERIFY(!restored.terrain->metadata.georeferenced); QVERIFY(restored.terrain->horizontalCrs.isEmpty());
    restored.terrain->metadata.xllCorner = 5; QVERIFY(!restored.validate());
}

void WorkspaceSourceBindingTests::opaqueAuxiliaryQuantitiesNeverGainTerrainNormalization()
{
    for (const auto quantity : {WorkspaceInputQuantity::ManningCoefficient, WorkspaceInputQuantity::ImpermeableFaceMask,
                               WorkspaceInputQuantity::FluidPlanAreaPorosity}) {
        auto value = Opaque(quantity); QVERIFY(value.validate());
        const auto json = value.toJson(); QVERIFY(json.value("terrain").isNull());
        QVERIFY(!json.contains("vertical_convention")); QVERIFY(!json.contains("elevations"));
        WorkspaceSourceBinding restored; QVERIFY(WorkspaceSourceBinding::fromJson(json, restored));
        QCOMPARE(restored.quantity, quantity); QVERIFY(!restored.terrain); QVERIFY(restored == value);
        value.terrain = Terrain().terrain; QVERIFY(!value.validate());
    }
    QCOMPARE(Opaque(WorkspaceInputQuantity::ManningCoefficient).units(), QString("s_per_m_one_third"));
    QCOMPARE(Opaque(WorkspaceInputQuantity::ImpermeableFaceMask).units(), QString("bitmask_nesw"));
    QCOMPARE(Opaque(WorkspaceInputQuantity::FluidPlanAreaPorosity).units(), QString("dimensionless"));
}

void WorkspaceSourceBindingTests::malformedAndUnknownBindingIsTransactional_data()
{
    QTest::addColumn<QJsonObject>("json");
    const auto base = Terrain().toJson();
    const auto row = [&](const char* name, const char* key, const QJsonValue& value) { auto json = base; json.insert(key, value); QTest::newRow(name) << json; };
    row("unknown-field", "path", "/another-catalogue"); row("future-schema", "schema_version", 2);
    row("uppercase-sha", "source_sha256", QString(64, QLatin1Char('A'))); row("wrong-units", "units", "dimensionless");
    row("wrong-kind", "kind", "opaque_typed_raster_asset_v1"); row("number-size", "encoded_bytes", 137);
    row("leading-zero-size", "encoded_bytes", "0137"); row("zero-size", "encoded_bytes", "0");
    row("unknown-quantity", "quantity", "arbitrary_scalar"); row("missing-terrain", "terrain", QJsonValue(QJsonValue::Null));
    auto json = base; auto terrain = json.value("terrain").toObject(); auto normalization = terrain.value("normalization").toObject();
    normalization.insert("target_convention", "positive_down"); terrain.insert("normalization", normalization); json.insert("terrain", terrain);
    QTest::newRow("wrong-target-convention") << json;
}
void WorkspaceSourceBindingTests::malformedAndUnknownBindingIsTransactional()
{
    QFETCH(QJsonObject, json); auto sentinel = Opaque(WorkspaceInputQuantity::ManningCoefficient);
    const auto before = sentinel.toJson(); QString error;
    QVERIFY(!WorkspaceSourceBinding::fromJson(json, sentinel, &error)); QVERIFY(!error.isEmpty()); QCOMPARE(sentinel.toJson(), before);
}

void WorkspaceSourceBindingTests::originalExtentAndEncodedBudgetsAreIndependent()
{
    auto value = Terrain(); value.encodedBytes = RasterSourceLimits{}.maximumFileBytes;
    value.terrain->metadata.rows = 65536; value.terrain->metadata.columns = 65536;
    QVERIFY(value.validate()); ++value.encodedBytes; QVERIFY(!value.validate());
    value = Terrain(); value.terrain->metadata.rows = 65537; value.terrain->metadata.columns = 65536; QVERIFY(!value.validate());
    value = Terrain(); value.terrain->metadata.cellSize = 1e308; QVERIFY(!value.validate());
    value = Opaque(WorkspaceInputQuantity::ManningCoefficient); value.encodedBytes = 16ULL * 1024 * 1024 * 1024;
    QVERIFY(value.validate()); ++value.encodedBytes; QVERIFY(!value.validate());
}

QTEST_APPLESS_MAIN(WorkspaceSourceBindingTests)
#include "WorkspaceSourceBindingTests.moc"
