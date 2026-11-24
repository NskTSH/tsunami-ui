#include "model/ScenarioDocument.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

namespace {

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readBytes(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

} // namespace

class ScenarioDocumentTests : public QObject
{
    Q_OBJECT
private slots:
    void newCoastalTemplateUsesActualContract();
    void roundTripPreservesUnexposedFields();
    void invalidLoadIsTransactional_data();
    void invalidLoadIsTransactional();
    void invalidEditIsTransactional();
    void failedSaveRetainsStateAndFile();
    void rasterBindingUpdatesBothContracts();
    void saveAsPreservesRelativeAssetTargets();
    void staleScenarioEditsCannotOverwriteAnotherSavedVersion();
    void destinationChangesDuringStagingArePreserved_data();
    void destinationChangesDuringStagingArePreserved();
    void simultaneousSaveRefusesHeldDestinationLock();
    void cancelledSaveReleasesLongUnicodeDestinationLock();
    void restrictedSourceIsRejectedBeforeOpen_data();
    void restrictedSourceIsRejectedBeforeOpen();
    void oversizedSavePreservesExistingScenario();
    void resolvingInputsLeavesOutputAndPoliciesUntouched();
    void patchGeometryUsesRegistrationAndRatios();
    void incompleteRegistrationDoesNotInventCoordinates();
    void optionalFeaturesHaveTypedContracts();
    void structuresModeSwitchRequiresNewBinding_data();
    void structuresModeSwitchRequiresNewBinding();
    void disablingStructuresClearsUrbanDependencies_data();
    void disablingStructuresClearsUrbanDependencies();
    void disablingUrbanPreservesImpermeableBinding();
    void structuresModeSwitchWithoutCoastalDataIsTransactional();
    void sourceEditsPreserveAdditionalMetadata();
};

void ScenarioDocumentTests::newCoastalTemplateUsesActualContract()
{
    ScenarioDocument document;
    QString error;
    QVERIFY2(document.setConfiguration(ScenarioDocument::newCoastalConfiguration(), &error), qPrintable(error));
    QVERIFY(document.isDirty());
    QCOMPARE(document.value("schema_version").toInt(), 1);
    QCOMPARE(document.value("solver.id").toString(), QStringLiteral("coastal-legacy-fv-cpu"));
    QCOMPARE(document.value("solver.version").toString(), QStringLiteral("0.1.0-gated"));
    QCOMPARE(document.value("solver.options.numerical_flux_policy").toString(), QStringLiteral("hll_v1"));
    QCOMPARE(document.value("resources.devices").toArray(), QJsonArray{QStringLiteral("cpu")});
    QCOMPARE(document.value("coastal_data.topobathymetry.value_semantics.quantity").toString(), QStringLiteral("bed_elevation"));
    QVERIFY(document.value("coastal_data.horizontal_crs").toString().isEmpty());
    QVERIFY(document.value("coastal_data.vertical_datum").toString().isEmpty());
    QCOMPARE(document.value("time.horizon_seconds").toDouble(),
             document.value("time.step_seconds").toDouble() * document.value("time.steps").toDouble());
}

void ScenarioDocumentTests::roundTripPreservesUnexposedFields()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto configuration = ScenarioDocument::newCoastalConfiguration();
    configuration.insert("metadata", QJsonObject{{"campaign", "kept"}, {"operator_note", "preserve this"}});
    configuration.insert("sources", QJsonArray{QJsonObject{{"id", "source-1"}, {"model", "backend-specific"},
        {"parameters", QJsonObject{{"amplitude", 1.2345678901234567}}},
        {"options", QJsonObject{{"temporal_profile", "kept"}}}}});
    auto coastal = configuration.value("coastal_data").toObject();
    coastal.insert("extensions", QJsonObject{{"future_supported_policy", "preserved"}});
    coastal.insert("vertical_datum_transformations", QJsonArray{QJsonObject{{"source_id", "survey"},
        {"method", "backend_method"}, {"pipeline", "unchanged"}, {"residual_mean_meters", 0.02}}});
    configuration.insert("coastal_data", coastal);
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(configuration));
    const QString path = directory.filePath(QStringLiteral("\u0441\u0446\u0435\u043d\u0430\u0440\u0438\u0439.json"));
    QString error;
    QVERIFY2(document.save(path, &error), qPrintable(error));
    QVERIFY(!document.isDirty());
    ScenarioDocument reopened;
    QVERIFY2(reopened.load(path, &error), qPrintable(error));
    QCOMPARE(reopened.configuration(), configuration);
    QVERIFY(reopened.setValue("grid.x.step", 42.5));
    QCOMPARE(reopened.value("metadata"), configuration.value("metadata"));
    QCOMPARE(reopened.value("sources"), configuration.value("sources"));
    QCOMPARE(reopened.value("coastal_data.vertical_datum_transformations"), coastal.value("vertical_datum_transformations"));
}

void ScenarioDocumentTests::invalidLoadIsTransactional_data()
{
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("broken-json") << QByteArray("{bad");
    QTest::newRow("array-root") << QByteArray("[]");
    QTest::newRow("incomplete-envelope") << QByteArray("{\"schema_version\":1}");
    auto schema = ScenarioDocument::newCoastalConfiguration();
    schema.insert("schema_version", 2);
    QTest::newRow("future-schema") << QJsonDocument(schema).toJson();
    auto wrongType = ScenarioDocument::newCoastalConfiguration();
    wrongType.insert("coastal_patch", QStringLiteral("wrong type"));
    QTest::newRow("bad-section-type") << QJsonDocument(wrongType).toJson();
}

void ScenarioDocumentTests::invalidLoadIsTransactional()
{
    QFETCH(QByteArray, bytes);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    const QString good = directory.filePath(QStringLiteral("good.json"));
    QVERIFY(document.save(good));
    QVERIFY(document.setValue("time.step_seconds", 0.1));
    const auto before = document.configuration();
    const QString bad = directory.filePath(QStringLiteral("bad.json"));
    QVERIFY(writeBytes(bad, bytes));
    QString error;
    QVERIFY(!document.load(bad, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(document.configuration(), before);
    QCOMPARE(document.filePath(), good);
    QVERIFY(document.isDirty());
}

void ScenarioDocumentTests::invalidEditIsTransactional()
{
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    const auto before = document.configuration();
    QString error;
    QVERIFY(!document.setValue("grid.columns", QStringLiteral("eight"), &error));
    QVERIFY(!document.setValue("grid.rows", 2.5, &error));
    QVERIFY(!document.setValue("coastal_data.wet_min", QJsonValue::Null, &error));
    QVERIFY(!document.setValue("coastal_patch", QStringLiteral("invalid"), &error));
    QVERIFY(!document.setValue("schema_version", 2, &error));
    QCOMPARE(document.configuration(), before);
}

void ScenarioDocumentTests::failedSaveRetainsStateAndFile()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    const QString path = directory.filePath(QStringLiteral("scenario.json"));
    QVERIFY(document.save(path));
    const auto originalBytes = readBytes(path);
    QVERIFY(document.setValue("time.steps", 400));
    const auto edited = document.configuration();
    QString error;
    QVERIFY(!document.save(directory.filePath(QStringLiteral("missing/scenario.json")), &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(document.configuration(), edited);
    QCOMPARE(document.filePath(), path);
    QVERIFY(document.isDirty());
    QCOMPARE(readBytes(path), originalBytes);
}

void ScenarioDocumentTests::rasterBindingUpdatesBothContracts()
{
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    const QString hash(64, QLatin1Char('a'));
    QVERIFY(document.bindRasterInput("topobathymetry", "topography.tif", hash));
    QCOMPARE(document.value("coastal_data.topobathymetry.asset.path").toString(), QStringLiteral("topography.tif"));
    QCOMPARE(document.value("inputs.0.path").toString(), QStringLiteral("topography.tif"));
    QCOMPARE(document.value("inputs.0.sha256").toString(), hash);
    QVERIFY(document.bindRasterInput("topobathymetry", "replacement.asc", {}));
    QCOMPARE(document.value("inputs").toArray().size(), 1);
    QVERIFY(document.value("inputs.0.sha256").toString().isEmpty());
    QVERIFY(document.value("coastal_data.topobathymetry.asset.sha256").toString().isEmpty());
    QVERIFY(document.setSectionEnabled("coastal_data.roughness", true));
    QVERIFY(document.bindRasterInput("roughness", "roughness.asc", hash));
    QCOMPARE(document.value("inputs").toArray().size(), 2);
    QVERIFY(document.setSectionEnabled("coastal_data.roughness", false));
    QCOMPARE(document.value("inputs").toArray().size(), 1);
    QCOMPARE(document.value("domain.friction_model").toString(), QStringLiteral("none"));
}

void ScenarioDocumentTests::saveAsPreservesRelativeAssetTargets()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QDir root(directory.path());
    QVERIFY(root.mkdir(QStringLiteral("one")));
    QVERIFY(root.mkdir(QStringLiteral("two")));
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    QVERIFY(document.bindRasterInput("topobathymetry", "data/topo.asc", {}));
    QVERIFY(document.setValue("output.directory", "results/run"));
    QVERIFY(document.save(directory.filePath(QStringLiteral("one/scenario.json"))));
    QVERIFY(document.save(directory.filePath(QStringLiteral("two/scenario.json"))));
    const QDir destination(directory.filePath(QStringLiteral("two")));
    const QString expected = QDir::cleanPath(directory.filePath(QStringLiteral("one/data/topo.asc")));
    QCOMPARE(QDir::cleanPath(destination.absoluteFilePath(document.value("inputs.0.path").toString())), expected);
    QCOMPARE(QDir::cleanPath(destination.absoluteFilePath(document.value("coastal_data.topobathymetry.asset.path").toString())), expected);
    QCOMPARE(QDir::cleanPath(destination.absoluteFilePath(document.value("output.directory").toString())),
             QDir::cleanPath(directory.filePath(QStringLiteral("one/results/run"))));
}

void ScenarioDocumentTests::patchGeometryUsesRegistrationAndRatios()
{
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    QVERIFY(document.setSectionEnabled("coastal_patch", true));
    const auto geometry = document.geometry();
    QVERIFY(geometry.available);
    QCOMPARE(geometry.west, 0.0);
    QCOMPARE(geometry.east, 240.0);
    QCOMPARE(geometry.south, 0.0);
    QCOMPARE(geometry.north, 180.0);
    QCOMPARE(geometry.interfaceColumn, 4.0);
    QCOMPARE(geometry.refinementRatio, 2.0);
    QCOMPARE(geometry.localTimeRatio, 2.0);
    QCOMPARE(document.value("resources.subgrids").toInt(), 2);
    QCOMPARE(document.value("resources.decomposition").toString(), QStringLiteral("coastal_vertical_patch_v1"));
    QVERIFY(document.setValue("grid.registration.model", "axis_aligned_north_to_south_cell_center_v1"));
    QVERIFY(document.setValue("grid.registration.first_cell_center_y", 165.0));
    QCOMPARE(document.geometry().south, 0.0);
    QCOMPARE(document.geometry().north, 180.0);
    QVERIFY(document.setSectionEnabled("coastal_patch", false));
    QCOMPARE(document.value("resources.subgrids").toInt(), 1);
}

void ScenarioDocumentTests::resolvingInputsLeavesOutputAndPoliciesUntouched()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    QVERIFY(document.bindRasterInput("topobathymetry", "data/topo.asc", "retained-hash"));
    QVERIFY(document.setValue("coastal_data.vertical_datum_transformations", QJsonArray{QJsonObject{
        {"source_id", "survey"}, {"report", QJsonObject{{"path", "reports/datum.json"}, {"role", "datum-report"}, {"sha256", "retained-report-hash"}}}}}));
    QVERIFY(document.setValue("output.directory", "relative/output"));
    QVERIFY(document.setValue("metadata.path_note", "relative/note-is-not-an-asset"));
    const auto original = document.configuration();
    const auto resolved = ScenarioDocument::resolveInputPaths(original, directory.path());
    ScenarioDocument staged;
    QVERIFY(staged.setConfiguration(resolved));
    QCOMPARE(staged.value("inputs.0.path").toString(), QDir::cleanPath(directory.filePath("data/topo.asc")));
    QCOMPARE(staged.value("coastal_data.topobathymetry.asset.path").toString(), staged.value("inputs.0.path").toString());
    QCOMPARE(staged.value("coastal_data.vertical_datum_transformations.0.report.path").toString(),
             QDir::cleanPath(directory.filePath("reports/datum.json")));
    QCOMPARE(staged.value("inputs.0.sha256").toString(), QStringLiteral("retained-hash"));
    QCOMPARE(staged.value("output.directory").toString(), QStringLiteral("relative/output"));
    QCOMPARE(staged.value("metadata"), document.value("metadata"));
    QCOMPARE(staged.value("solver"), document.value("solver"));
    QCOMPARE(staged.value("safety"), document.value("safety"));
    QCOMPARE(document.configuration(), original);
    QCOMPARE(ScenarioDocument::resolveInputPaths(resolved, directory.filePath("another")), resolved);
}

void ScenarioDocumentTests::optionalFeaturesHaveTypedContracts()
{
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    QVERIFY(document.setSectionEnabled("coastal_data.structures", true));
    QCOMPARE(document.value("coastal_data.structures.value_semantics.units").toString(), QStringLiteral("bitmask_nesw"));
    QVERIFY(document.setSectionEnabled("urban_porous_drag", true));
    QCOMPARE(document.value("urban_porous_drag.model").toString(), QStringLiteral("isotropic_porous_drag_v1"));
    QCOMPARE(document.value("coastal_data.structures.value_semantics.quantity").toString(), QStringLiteral("fluid_plan_area_porosity"));
    QCOMPARE(document.value("domain.structures_model").toString(), QStringLiteral("isotropic_porous_drag_raster_v1"));
    QVERIFY(document.setValue("urban_porous_drag.failure_load_threshold_newtons", 12000.0));
    QVERIFY(document.removeValue("urban_porous_drag.failure_load_threshold_newtons"));
    QVERIFY(document.setSectionEnabled("urban_porous_drag", false));
    QVERIFY(document.value("urban_porous_drag").isUndefined());
    QCOMPARE(document.value("domain.structures_model").toString(), QStringLiteral("none"));
}

void ScenarioDocumentTests::structuresModeSwitchRequiresNewBinding_data()
{
    QTest::addColumn<bool>("targetUrban");
    QTest::newRow("barrier-to-porosity") << true;
    QTest::newRow("porosity-to-barrier") << false;
}

void ScenarioDocumentTests::structuresModeSwitchRequiresNewBinding()
{
    QFETCH(bool, targetUrban);
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    const QString hash(64, QLatin1Char('a'));
    QVERIFY(document.bindRasterInput("topobathymetry", "topography.asc", hash));
    QVERIFY(document.setSectionEnabled("coastal_data.roughness", true));
    QVERIFY(document.bindRasterInput("roughness", "roughness.asc", hash));
    const auto unrelatedInputs = document.value("inputs");
    const auto topobathymetry = document.value("coastal_data.topobathymetry");
    const auto roughness = document.value("coastal_data.roughness");
    const QString oldSection = targetUrban ? QStringLiteral("coastal_data.structures") : QStringLiteral("urban_porous_drag");
    const QString targetSection = targetUrban ? QStringLiteral("urban_porous_drag") : QStringLiteral("coastal_data.structures");
    QVERIFY(document.setSectionEnabled(oldSection, true));
    QVERIFY(document.bindRasterInput("structures", "old-structures.asc", hash));
    QVERIFY(document.setValue("coastal_data.structures.provenance.resampling_pipeline", "old-pipeline"));
    QVERIFY(document.setValue("coastal_data.structures.provenance.resampling_pipeline_sha256", hash));
    QVERIFY(document.setValue("coastal_data.structures.provenance.sources.0.id", "old-source"));
    QVERIFY(document.setValue("coastal_data.structures.provenance.sources.0.uri", "urn:old-source"));
    // Every stale role entry must disappear, including duplicate input entries.
    auto inputs = document.value("inputs").toArray();
    inputs.append(inputs.last());
    QVERIFY(document.setValue("inputs", inputs));
    QString error = QStringLiteral("old diagnostic");
    QVERIFY2(document.setSectionEnabled(targetSection, true, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(document.value("domain.structures_model").toString(), targetUrban
        ? QStringLiteral("isotropic_porous_drag_raster_v1") : QStringLiteral("impermeable_face_barrier_raster"));
    QCOMPARE(document.value("coastal_data.structures.value_semantics.quantity").toString(), targetUrban
        ? QStringLiteral("fluid_plan_area_porosity") : QStringLiteral("impermeable_face_mask"));
    QCOMPARE(document.value("coastal_data.structures.value_semantics.units").toString(), targetUrban
        ? QStringLiteral("dimensionless") : QStringLiteral("bitmask_nesw"));
    QCOMPARE(document.value("coastal_data.structures_representation").toString(), QStringLiteral("resolved"));
    QCOMPARE(document.value("urban_porous_drag").isObject(), targetUrban);
    QCOMPARE(document.value("inputs"), unrelatedInputs);
    QCOMPARE(document.value("coastal_data.topobathymetry"), topobathymetry);
    QCOMPARE(document.value("coastal_data.roughness"), roughness);
    QVERIFY(document.value("coastal_data.structures.asset.path").toString().isEmpty());
    QVERIFY(document.value("coastal_data.structures.asset.sha256").toString().isEmpty());
    QVERIFY(document.value("coastal_data.structures.provenance.resampling_pipeline").toString().isEmpty());
    QVERIFY(document.value("coastal_data.structures.provenance.resampling_pipeline_sha256").toString().isEmpty());
    QVERIFY(document.value("coastal_data.structures.provenance.sources.0.id").toString().isEmpty());
    QVERIFY(document.value("coastal_data.structures.provenance.sources.0.uri").toString().isEmpty());

    const QString newHash(64, QLatin1Char('b'));
    QVERIFY(document.bindRasterInput("structures", "new-structures.asc", newHash));
    QVERIFY(document.setValue("coastal_data.structures.provenance.sources.0.id", "new-source"));
    QVERIFY(document.setValue("coastal_data.structures.value_semantics.operator_note", "preserve compatible metadata"));
    if (targetUrban) QVERIFY(document.setValue("urban_porous_drag.drag_coefficient", 2.5));
    const auto rebound = document.configuration();
    QVERIFY(document.setSectionEnabled(targetSection, true));
    QCOMPARE(document.configuration(), rebound); // Same-mode enabling is lossless.
    QCOMPARE(document.value("inputs").toArray().size(), 3);
    QCOMPARE(document.value("inputs.2.path").toString(), QStringLiteral("new-structures.asc"));
    QCOMPARE(document.value("inputs.2.sha256").toString(), newHash);
}

void ScenarioDocumentTests::disablingStructuresClearsUrbanDependencies_data()
{
    QTest::addColumn<QString>("section");
    QTest::newRow("disable-structures") << QStringLiteral("coastal_data.structures");
    QTest::newRow("disable-urban") << QStringLiteral("urban_porous_drag");
}

void ScenarioDocumentTests::disablingStructuresClearsUrbanDependencies()
{
    QFETCH(QString, section);
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    const auto unrelatedInputs = document.value("inputs");
    QVERIFY(document.setSectionEnabled("urban_porous_drag", true));
    QVERIFY(document.bindRasterInput("structures", "porosity.asc", QString(64, QLatin1Char('a'))));
    QVERIFY(document.setValue("urban_porous_drag.failure_load_threshold_newtons", 12000.0));
    QVERIFY(document.setSectionEnabled(section, false));
    QVERIFY(document.value("urban_porous_drag").isUndefined());
    QVERIFY(document.value("coastal_data.structures").isUndefined());
    QCOMPARE(document.value("domain.structures_model").toString(), QStringLiteral("none"));
    QCOMPARE(document.value("coastal_data.structures_representation").toString(), QStringLiteral("excluded"));
    QCOMPARE(document.value("inputs"), unrelatedInputs);
}

void ScenarioDocumentTests::disablingUrbanPreservesImpermeableBinding()
{
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    QVERIFY(document.setSectionEnabled("coastal_data.structures", true));
    QVERIFY(document.bindRasterInput("structures", "barriers.asc", QString(64, QLatin1Char('a'))));
    const auto before = document.configuration();
    QVERIFY(document.setSectionEnabled("urban_porous_drag", false));
    QCOMPARE(document.configuration(), before);
}

void ScenarioDocumentTests::structuresModeSwitchWithoutCoastalDataIsTransactional()
{
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    QVERIFY(document.removeValue("coastal_data"));
    const auto before = document.configuration();
    QString error;
    QVERIFY(!document.setSectionEnabled("urban_porous_drag", true, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(document.configuration(), before);
    QVERIFY(!document.setSectionEnabled("coastal_data.structures", true, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(document.configuration(), before);
}

void ScenarioDocumentTests::incompleteRegistrationDoesNotInventCoordinates()
{
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    QVERIFY(document.removeValue("grid.registration.first_cell_center_x"));
    QVERIFY(!document.geometry().available);
    QVERIFY(document.setValue("grid.registration.first_cell_center_x", 15.0));
    QVERIFY(document.setValue("grid.registration.model", "another_backend_registration"));
    QVERIFY(!document.geometry().available);
    QVERIFY(document.setValue("grid.registration.model", "axis_aligned_cell_center_v1"));
    QVERIFY(document.setValue("grid.registration.first_cell_center_x", 1e300));
    QVERIFY(!document.geometry().available);
}

void ScenarioDocumentTests::sourceEditsPreserveAdditionalMetadata()
{
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    const QString path = QStringLiteral("coastal_data.topobathymetry.provenance.sources.0");
    QVERIFY(document.setValue(path + ".id", "survey-1"));
    QVERIFY(document.setValue(path + ".license", "declared-license"));
    QVERIFY(document.setValue(path + ".uri", "urn:survey:1"));
    QVERIFY(document.setValue("coastal_data.horizontal_crs", "EPSG:32654"));
    QCOMPARE(document.value(path + ".id").toString(), QStringLiteral("survey-1"));
    QCOMPARE(document.value(path + ".license").toString(), QStringLiteral("declared-license"));
    QCOMPARE(document.value(path + ".uri").toString(), QStringLiteral("urn:survey:1"));
}

void ScenarioDocumentTests::staleScenarioEditsCannotOverwriteAnotherSavedVersion()
{
    QTemporaryDir root;
    const QString path = root.filePath("shared.json");
    QVERIFY(writeBytes(path, QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson()));
    ScenarioDocument first, second;
    QString error;
    QVERIFY(first.load(path, &error));
    QVERIFY(second.load(path, &error));
    QVERIFY(first.setValue("grid.rows", 7, &error));
    QVERIFY(second.setValue("grid.rows", 8, &error));
    QVERIFY(first.save(path, &error));
    const QByteArray saved = readBytes(path);
    QVERIFY(!second.save(path, &error));
    QVERIFY(error.contains("changed on disk"));
    QCOMPARE(readBytes(path), saved);
    QVERIFY(second.isDirty());
    QCOMPARE(second.value("grid.rows").toInt(), 8);
    const QString alternate = root.filePath("separate.json");
    QVERIFY2(second.save(alternate, &error), qPrintable(error));
    QCOMPARE(readBytes(path), saved);
    ScenarioDocument separate;
    QVERIFY(separate.load(alternate, &error));
    QCOMPARE(separate.value("grid.rows").toInt(), 8);
    QVERIFY(first.setValue("grid.rows", 9, &error));
    QVERIFY2(first.save(path, &error), qPrintable(error));
}

void ScenarioDocumentTests::oversizedSavePreservesExistingScenario()
{
    QTemporaryDir root;
    const QString path = root.filePath("kept.json");
    const QByteArray original = QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson();
    QVERIFY(writeBytes(path, original));
    ScenarioDocument document;
    QString error;
    QVERIFY(document.load(path, &error));
    const auto before = document.configuration();
    const bool beforeDirty = document.isDirty();
    QVERIFY(!beforeDirty);
    auto configuration = document.configuration();
    auto metadata = configuration.value("metadata").toObject();
    metadata.insert("oversized_note", QString(16 * 1024 * 1024, QLatin1Char('x')));
    configuration.insert("metadata", metadata);
    QVERIFY(!document.setConfiguration(configuration, &error));
    QVERIFY2(error.contains("aggregate character"), qPrintable(error));
    QCOMPARE(document.configuration(), before);
    QCOMPARE(document.isDirty(), beforeDirty);
    QCOMPARE(readBytes(path), original);

    // Escaping exceeds the file byte limit while the bounded input shape is valid.
    metadata.insert("oversized_note", QString(8 * 1024 * 1024, QLatin1Char('"')));
    configuration.insert("metadata", metadata);
    QVERIFY2(document.setConfiguration(configuration, &error), qPrintable(error));
    QVERIFY(QJsonDocument(configuration).toJson().size() > 16 * 1024 * 1024);
    QVERIFY(!document.save(path, &error));
    QVERIFY(error.contains("larger than 16 MiB"));
    QCOMPARE(readBytes(path), original);
    QVERIFY(document.isDirty());
}

void ScenarioDocumentTests::destinationChangesDuringStagingArePreserved_data()
{
    QTest::addColumn<bool>("saveAs");
    QTest::addColumn<bool>("targetExists");
    QTest::newRow("same-source") << false << true;
    QTest::newRow("replace-selected-target") << true << true;
    QTest::newRow("new-target-appears") << true << false;
}

void ScenarioDocumentTests::destinationChangesDuringStagingArePreserved()
{
    QFETCH(bool, saveAs);
    QFETCH(bool, targetExists);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString source = directory.filePath(QStringLiteral("source.json"));
    const QString destination = saveAs ? directory.filePath(QStringLiteral("destination.json")) : source;
    const QByteArray original = QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson();
    QVERIFY(writeBytes(source, original));
    if (saveAs && targetExists) QVERIFY(writeBytes(destination, QByteArray("selected previous contents")));
    ScenarioDocument document;
    QString error;
    QVERIFY(document.load(source, &error));
    QVERIFY(document.setValue("grid.rows", 7, &error));
    const auto edited = document.configuration();
    const QByteArray foreign("foreign bytes written during scenario staging\n");
    bool changed = false;
    bool wroteForeignBytes = false;
    LoadControl control;
    control.progress = [&](const LoadProgress& progress) {
        if (changed || progress.phase != QStringLiteral("scenario_write")) return;
        changed = true;
        wroteForeignBytes = writeBytes(destination, foreign);
    };
    QVERIFY(!document.save(destination, &error, control));
    QVERIFY(changed);
    QVERIFY(wroteForeignBytes);
    QVERIFY(error.contains(QStringLiteral("changed on disk")));
    QCOMPARE(readBytes(destination), foreign);
    QCOMPARE(document.filePath(), source);
    QCOMPARE(document.configuration(), edited);
    QVERIFY(document.isDirty());
    if (saveAs) QCOMPARE(readBytes(source), original);
    const auto staging = QDir(directory.path()).entryList(
        {QStringLiteral(".nsktsh-scenario-save-*")}, QDir::Files | QDir::Hidden);
    QVERIFY(staging.isEmpty());
}

void ScenarioDocumentTests::simultaneousSaveRefusesHeldDestinationLock()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("shared.json"));
    const QByteArray original = QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson();
    QVERIFY(writeBytes(path, original));
    ScenarioDocument first;
    ScenarioDocument second;
    QString error;
    QVERIFY(first.load(path, &error));
    QVERIFY(second.load(path, &error));
    QVERIFY(first.setValue("grid.rows", 7, &error));
    QVERIFY(second.setValue("grid.rows", 8, &error));
    bool attempted = false;
    bool secondSaved = true;
    QString secondError;
    LoadControl control;
    control.progress = [&](const LoadProgress& progress) {
        if (attempted || progress.phase != QStringLiteral("scenario_write")) return;
        attempted = true;
        secondSaved = second.save(path, &secondError);
    };
    QVERIFY2(first.save(path, &error, control), qPrintable(error));
    QVERIFY(attempted);
    QVERIFY(!secondSaved);
    QVERIFY(secondError.contains(QStringLiteral("Another scenario save is active")));
    QVERIFY(second.isDirty());
    QCOMPARE(second.value("grid.rows").toInt(), 8);
    ScenarioDocument published;
    QVERIFY(published.load(path, &error));
    QCOMPARE(published.value("grid.rows").toInt(), 7);
    // Once the lock is released, the ordinary stale-draft guard still applies.
    QVERIFY(!second.save(path, &error));
    QVERIFY(error.contains(QStringLiteral("changed on disk")));
    QVERIFY2(second.save(directory.filePath(QStringLiteral("alternate.json")), &error), qPrintable(error));
}

void ScenarioDocumentTests::cancelledSaveReleasesLongUnicodeDestinationLock()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QString parent = directory.path();
    for (int index = 0; index < 6; ++index) {
        const QString segment = QStringLiteral("\u0441\u0446\u0435\u043d\u0430\u0440\u0438\u0439-") +
            QString(48, QChar(0x0436)) + QString::number(index);
        parent = QDir(parent).filePath(segment);
    }
    QVERIFY(QDir().mkpath(parent));
    const QString path = QDir(parent).filePath(QStringLiteral("\u043d\u0430\u043a\u0430\u0442.json"));
    QVERIFY(path.size() > 260);
    const QByteArray original = QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson();
    QVERIFY(writeBytes(path, original));
    ScenarioDocument document;
    QString error;
    QVERIFY2(document.load(path, &error), qPrintable(error));
    QVERIFY(document.setValue("grid.rows", 7, &error));
    const auto edited = document.configuration();
    bool cancelled = false;
    LoadControl control;
    control.cancelled = [&] { return cancelled; };
    control.progress = [&](const LoadProgress& progress) {
        if (progress.phase == QStringLiteral("scenario_write")) cancelled = true;
    };
    QVERIFY(!document.save(path, &error, control));
    QVERIFY(cancelled);
    QVERIFY(error.contains(QStringLiteral("cancel"), Qt::CaseInsensitive));
    QCOMPARE(readBytes(path), original);
    QCOMPARE(document.configuration(), edited);
    QVERIFY(document.isDirty());
    const QStringList lockFilter{QStringLiteral(".nsktsh-scenario-save-*")};
    QVERIFY(QDir(parent).entryList(lockFilter, QDir::Files | QDir::Hidden).isEmpty());

    QVERIFY2(document.save(path, &error), qPrintable(error));
    QVERIFY(!document.isDirty());
    QVERIFY(QDir(parent).entryList(lockFilter, QDir::Files | QDir::Hidden).isEmpty());
    ScenarioDocument reopened;
    QVERIFY2(reopened.load(path, &error), qPrintable(error));
    QCOMPARE(reopened.value("grid.rows").toInt(), 7);
}

void ScenarioDocumentTests::restrictedSourceIsRejectedBeforeOpen_data()
{
    QTest::addColumn<QString>("relativePath");
    QTest::newRow("secret-folder") << QStringLiteral("secrets/unopened.json");
    QTest::newRow("environment-file") << QStringLiteral(".env-unopened");
    QTest::newRow("private-key") << QStringLiteral("unopened.key");
}

void ScenarioDocumentTests::restrictedSourceIsRejectedBeforeOpen()
{
    QFETCH(QString, relativePath);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(ScenarioDocument::newCoastalConfiguration()));
    const auto before = document.configuration();
    QString error;
    // Only path strings are supplied. No restricted fixture is created/opened.
    QVERIFY(!document.load(directory.filePath(relativePath), &error));
    QVERIFY(error.contains(QStringLiteral("secret"), Qt::CaseInsensitive));
    QCOMPARE(document.configuration(), before);
    QVERIFY(document.filePath().isEmpty());
    QVERIFY(document.isDirty());
}

QTEST_GUILESS_MAIN(ScenarioDocumentTests)
#include "ScenarioDocumentTests.moc"
