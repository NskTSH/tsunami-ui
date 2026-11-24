#include "solver/PreparedSolverPorts.h"
#include "solver/PreparedSolverInput.h"
#include "model/LocalDomainPreparation.h"
#include "model/ParameterSnapshot.h"
#include "model/PreparedDomain.h"
#include "model/ScenarioDocument.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <bit>
#include <cmath>
#include <limits>

namespace {
const QByteArray Terrain("ncols 2\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -9999\n0 1\n");
constexpr uint64_t Eta = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
constexpr uint64_t Velocities = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X) |
    NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y);
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QString Sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QJsonObject Config(const QString& path)
{
    auto config = ScenarioDocument::newCoastalConfiguration();
    config.insert("inputs", QJsonArray{QJsonObject{{"role", "topobathymetry"}, {"path", path}, {"sha256", Sha(Terrain)}}});
    auto grid = config.value("grid").toObject();
    grid.insert("rows", 2); grid.insert("columns", 2);
    for (const auto* axis : {"x", "y"}) grid.insert(axis, QJsonObject{{"spacing_model", "constant"}, {"step", 5.0}});
    config.insert("grid", grid);
    auto coastal = config.value("coastal_data").toObject();
    auto topography = coastal.value("topobathymetry").toObject();
    topography.insert("asset", QJsonObject{{"role", "topobathymetry"}, {"path", path}, {"sha256", Sha(Terrain)}});
    coastal.insert("topobathymetry", topography); config.insert("coastal_data", coastal);
    return config;
}
QJsonObject Observations()
{
    return {{"gauges", QJsonArray{QJsonObject{{"id", "canonical-point"}, {"x", 102.5}, {"y", 207.5}}}},
        {"gauge_sample_interval_steps", 3}, {"save_velocities", false}, {"save_bathymetry", false},
        {"snapshot_interval_steps", 2}, {"checkpoints_enabled", false}, {"result_schema_version", 1},
        {"coastal_output_format", "portable_binary_text_v1"}};
}
std::shared_ptr<PreparedSolverInput> Canonical(const QTemporaryDir& root, const QJsonObject& output, QString* error)
{
    const QString terrain = root.filePath("terrain.asc"), scenario = root.filePath("scenario.json");
    if (!Write(terrain, Terrain)) return {};
    auto config = Config(terrain); config.insert("output", output);
    if (!Write(scenario, QJsonDocument(config).toJson())) return {};
    return PreparedSolverInput::prepare({}, {}, scenario, error);
}
} // namespace

class PreparedSolverPortsTests final : public QObject
{
    Q_OBJECT
private slots:
    void legacyWithoutOptionalPortsRetainsV1Compatibility();
    void legacyGaugesOwnTheirIdsAndPreserveCadence();
    void canonicalPolicyOwnsGaugesAndSurvivesSourceRemoval();
    void canonicalEmptyGaugesNeverInheritProjectPoints();
    void canonicalMissingCadenceUsesItsOwnDefault();
    void invalidProjectGaugesAreRejected_data();
    void invalidProjectGaugesAreRejected();
    void invalidCanonicalPoliciesAreRejected_data();
    void invalidCanonicalPoliciesAreRejected();
    void preparedMeshRequestsNativeFieldsAndAllNodalBases();
    void explicitDynamicAdaptationRequiresTheDynamicPort();
    void boundaryAndNegativeZeroCoordinatesRemainExact();
    void cancellationAndByteBudgetLeavePreparedInputIntact();
};

void PreparedSolverPortsTests::legacyWithoutOptionalPortsRetainsV1Compatibility()
{
    QTemporaryDir root;
    const QString path = root.filePath("terrain.asc"); QVERIFY(Write(path, Terrain));
    QString error;
    const auto prepared = PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error);
    QVERIFY2(prepared, qPrintable(error));
    RunProfile profile;
    QVERIFY(profile.saveVelocities); QVERIFY(profile.saveBathymetry); QVERIFY(profile.checkpointsEnabled);
    profile.snapshotIntervalSteps = 0;
    const auto ports = PreparedSolverPorts::prepare(*prepared, {}, profile, &error);
    QVERIFY2(ports, qPrintable(error));
    QVERIFY(!ports->requiresV2());
    QCOMPARE(ports->abi().abi_version, NSKTSH_SOLVER_ABI_V2);
    QCOMPARE(ports->abi().base.abi_version, NSKTSH_SOLVER_ABI_V1);
    QCOMPARE(ports->abi().base.snapshot_interval_steps, uint64_t{0});
    QCOMPARE(prepared->abi().snapshot_interval_steps, uint64_t{1});
    QCOMPARE(ports->abi().raster_quantity_mask, Eta);
    QCOMPARE(ports->abi().gauges.point_count, uint64_t{0});
    QCOMPARE(ports->abi().gauges.sample_interval_steps, uint64_t{0}); QVERIFY(!ports->abi().gauges.points);
    QCOMPARE(ports->abi().native_output.quantity_mask, uint64_t{0});
    QCOMPARE(ports->abi().native_output.basis_mask, uint64_t{0});
    QCOMPARE(ports->abi().native_output.allow_dynamic_mesh, uint32_t{0});
    QCOMPARE(ports->abi().required_capabilities, NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION);
    QVERIFY(!ports->effectiveOutput().value("save_velocities").toBool());
    QVERIFY(!ports->effectiveOutput().value("save_bathymetry").toBool());
}

void PreparedSolverPortsTests::legacyGaugesOwnTheirIdsAndPreserveCadence()
{
    QTemporaryDir root;
    const QString path = root.filePath("terrain.asc"); QVERIFY(Write(path, Terrain));
    auto parameters = DefaultParameterSnapshot(); parameters.insert("delta_t", 0.125); parameters.insert("timesteps", 7);
    QString error;
    const auto prepared = PreparedSolverInput::prepare(parameters, path, {}, &error);
    QVERIFY2(prepared, qPrintable(error));
    QList<GaugeDefinition> gauges{{"north-west", 102.5, 207.5}, {"dry-south-east", 107.5, 202.5}};
    RunProfile profile; profile.gaugeSampleIntervalSteps = 3; profile.snapshotIntervalSteps = 0;
    const auto ports = PreparedSolverPorts::prepare(*prepared, gauges, profile, &error);
    QVERIFY2(ports, qPrintable(error)); QVERIFY(ports->requiresV2());
    const auto& input = ports->abi();
    QCOMPARE(input.gauges.point_count, uint64_t{2}); QCOMPARE(input.gauges.sample_interval_steps, uint64_t{3});
    QVERIFY((input.required_capabilities & NSKTSH_SOLVER_CAP_GAUGE_OUTPUT) != 0);
    const char* id = input.gauges.points[0].id.data;
    gauges[0].id = "changed"; gauges[0].x = 999; gauges.clear();
    profile.gaugeSampleIntervalSteps = 999;
    QVERIFY(QFile::remove(path));
    QCOMPARE(QByteArray(id, static_cast<qsizetype>(input.gauges.points[0].id.size)), QByteArray("north-west"));
    QCOMPARE(input.gauges.points[0].x_m, 102.5); QCOMPARE(input.gauges.points[1].y_m, 202.5);
    const auto metadata = ports->effectiveOutput().value("gauge_request").toObject();
    QCOMPARE(metadata.value("sample_interval_steps").toString(), QStringLiteral("3"));
    QCOMPARE(metadata.value("steps").toString(), QStringLiteral("7"));
    QCOMPARE(metadata.value("evaluation_method").toInt(), 0);
    QCOMPARE(metadata.value("points").toArray().size(), qsizetype{2});
    QCOMPARE(ports->effectiveOutput().value("steps").toString(), QStringLiteral("7"));
    QCOMPARE(ports->effectiveOutput().value("step_seconds_f64le").toString(), QStringLiteral("000000000000c03f"));
    QVERIFY(!QJsonDocument(ports->effectiveOutput()).toJson().contains(root.path().toUtf8()));
}

void PreparedSolverPortsTests::canonicalPolicyOwnsGaugesAndSurvivesSourceRemoval()
{
    QTemporaryDir root;
    auto output = Observations(); output.insert("snapshot_interval_steps", 0);
    output.insert("save_velocities", true); output.insert("save_bathymetry", true);
    output.insert("directory", root.filePath("host-output")); output.insert("run_id", "host-id");
    QString error;
    const auto prepared = Canonical(root, output, &error); QVERIFY2(prepared, qPrintable(error));
    QVERIFY(QFile::remove(root.filePath("scenario.json"))); QVERIFY(QFile::remove(root.filePath("terrain.asc")));
    RunProfile profile; profile.gaugeSampleIntervalSteps = 0; profile.snapshotIntervalSteps = 99;
    const QList<GaugeDefinition> ignored{{"INVALID", std::numeric_limits<double>::quiet_NaN(), 9999}};
    const auto ports = PreparedSolverPorts::prepare(*prepared, ignored, profile, &error);
    QVERIFY2(ports, qPrintable(error)); QVERIFY(ports->requiresV2());
    QCOMPARE(ports->abi().base.snapshot_interval_steps, uint64_t{0});
    QCOMPARE(ports->abi().raster_quantity_mask, Eta | Velocities);
    QCOMPARE(ports->abi().gauges.point_count, uint64_t{1});
    QCOMPARE(ports->abi().gauges.sample_interval_steps, uint64_t{3});
    const auto& point = ports->abi().gauges.points[0];
    QCOMPARE(QByteArray(point.id.data, static_cast<qsizetype>(point.id.size)), QByteArray("canonical-point"));
    QVERIFY(ports->effectiveOutput().value("save_bathymetry").toBool());
    QCOMPARE(ports->effectiveOutput().value("source").toString(), QStringLiteral("canonical_config"));
}

void PreparedSolverPortsTests::canonicalEmptyGaugesNeverInheritProjectPoints()
{
    QTemporaryDir root;
    auto output = Observations(); output.remove("gauges"); output.remove("gauge_sample_interval_steps");
    QString error;
    const auto prepared = Canonical(root, output, &error); QVERIFY2(prepared, qPrintable(error));
    RunProfile profile; profile.gaugeSampleIntervalSteps = 999; profile.snapshotIntervalSteps = 0;
    const auto ports = PreparedSolverPorts::prepare(*prepared, {{"project-point", 102.5, 207.5}}, profile, &error);
    QVERIFY2(ports, qPrintable(error)); QVERIFY(!ports->requiresV2());
    QCOMPARE(ports->abi().base.snapshot_interval_steps, uint64_t{2});
    QCOMPARE(ports->abi().gauges.point_count, uint64_t{0}); QCOMPARE(ports->abi().gauges.sample_interval_steps, uint64_t{0});
    QCOMPARE(ports->abi().raster_quantity_mask, Eta);
}

void PreparedSolverPortsTests::invalidProjectGaugesAreRejected_data()
{
    QTest::addColumn<QString>("fault");
    for (const char* fault : {"duplicate", "empty-id", "uppercase", "long-id", "too-many", "missing-support", "left", "right",
            "below", "above", "nan-x", "infinite-y", "zero-cadence", "overflow-cadence", "overflow-snapshot"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void PreparedSolverPortsTests::canonicalMissingCadenceUsesItsOwnDefault()
{
    QTemporaryDir root; auto output = Observations(); output.remove("gauge_sample_interval_steps");
    QString error; const auto prepared = Canonical(root, output, &error); QVERIFY2(prepared, qPrintable(error));
    RunProfile profile; profile.gaugeSampleIntervalSteps = 99;
    const auto ports = PreparedSolverPorts::prepare(*prepared, {}, profile, &error); QVERIFY2(ports, qPrintable(error));
    QCOMPARE(ports->abi().gauges.point_count, uint64_t{1}); QCOMPARE(ports->abi().gauges.sample_interval_steps, uint64_t{1});
}

void PreparedSolverPortsTests::invalidProjectGaugesAreRejected()
{
    QFETCH(QString, fault);
    QTemporaryDir root; const QString path = root.filePath("terrain.asc"); QVERIFY(Write(path, Terrain));
    QString error; const auto prepared = PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error);
    QVERIFY2(prepared, qPrintable(error));
    const uint64_t originalSteps = prepared->abi().steps;
    QList<GaugeDefinition> gauges{{"valid", 102.5, 207.5}};
    RunProfile profile;
    if (fault == "duplicate") gauges.append(gauges.front());
    else if (fault == "empty-id") gauges[0].id.clear();
    else if (fault == "uppercase") gauges[0].id = "Gauge";
    else if (fault == "long-id") gauges[0].id = QString(257, 'x');
    else if (fault == "too-many") for (int index = 0; index < 1024; ++index) gauges.append({QStringLiteral("g%1").arg(index), 102.5, 207.5});
    else if (fault == "missing-support") gauges[0].x = 107.5;
    else if (fault == "left") gauges[0].x = std::nextafter(100.0, -std::numeric_limits<double>::infinity());
    else if (fault == "right") gauges[0].x = std::nextafter(110.0, std::numeric_limits<double>::infinity());
    else if (fault == "below") gauges[0].y = std::nextafter(200.0, -std::numeric_limits<double>::infinity());
    else if (fault == "above") gauges[0].y = std::nextafter(210.0, std::numeric_limits<double>::infinity());
    else if (fault == "nan-x") gauges[0].x = std::numeric_limits<double>::quiet_NaN();
    else if (fault == "infinite-y") gauges[0].y = std::numeric_limits<double>::infinity();
    else if (fault == "zero-cadence") profile.gaugeSampleIntervalSteps = 0;
    else if (fault == "overflow-cadence") profile.gaugeSampleIntervalSteps = UINT64_C(9007199254740992);
    else profile.snapshotIntervalSteps = UINT64_C(9007199254740992);
    QVERIFY(!PreparedSolverPorts::prepare(*prepared, gauges, profile, &error)); QVERIFY(!error.isEmpty());
    QCOMPARE(prepared->abi().grids[0].depth[0], 2.0); QCOMPARE(prepared->abi().steps, originalSteps);
}

void PreparedSolverPortsTests::invalidCanonicalPoliciesAreRejected_data()
{
    QTest::addColumn<QString>("fault");
    for (const char* fault : {"gauge-object", "gauge-extra-field", "negative-cadence", "zero-cadence", "fractional-cadence",
            "string-cadence", "overflow-cadence", "velocity-string", "bathymetry-string", "checkpoint", "result-schema", "geotiff", "unknown-port"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void PreparedSolverPortsTests::invalidCanonicalPoliciesAreRejected()
{
    QFETCH(QString, fault);
    QTemporaryDir root; auto output = Observations();
    if (fault == "gauge-object") output.insert("gauges", QJsonObject{});
    else if (fault == "gauge-extra-field") output.insert("gauges", QJsonArray{QJsonObject{{"id", "point"}, {"x", 102.5}, {"y", 207.5}, {"z", 0}}});
    else if (fault == "negative-cadence") output.insert("gauge_sample_interval_steps", -1);
    else if (fault == "zero-cadence") output.insert("gauge_sample_interval_steps", 0);
    else if (fault == "fractional-cadence") output.insert("gauge_sample_interval_steps", 1.5);
    else if (fault == "string-cadence") output.insert("gauge_sample_interval_steps", "3");
    else if (fault == "overflow-cadence") output.insert("gauge_sample_interval_steps", 9007199254740992.0);
    else if (fault == "velocity-string") output.insert("save_velocities", "true");
    else if (fault == "bathymetry-string") output.insert("save_bathymetry", "true");
    else if (fault == "checkpoint") output.insert("checkpoints_enabled", true);
    else if (fault == "result-schema") output.insert("result_schema_version", 2);
    else if (fault == "geotiff") output.insert("coastal_output_format", "geotiff_v1");
    else output.insert("unrepresented_output", 1);
    QString error; const auto prepared = Canonical(root, output, &error);
    QVERIFY2(prepared, qPrintable(error));
    QVERIFY(!PreparedSolverPorts::prepare(*prepared, {}, RunProfile{}, &error)); QVERIFY(!error.isEmpty());
}

void PreparedSolverPortsTests::preparedMeshRequestsNativeFieldsAndAllNodalBases()
{
    QTemporaryDir root;
    const QByteArray terrain("ncols 4\nnrows 4\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n");
    const QString path = root.filePath("source.asc"); QVERIFY(Write(path, terrain));
    LocalDomainPreparationOptions options; options.inputPath = path; options.outputDirectory = root.filePath("prepared");
    options.horizontalCrs = "LOCAL_METRES"; options.verticalDatum = "MSL"; options.mesh = true;
    options.definition = QJsonObject{{"schema_version", 1}, {"levels", QJsonArray{QJsonObject{
        {"id", "bay"}, {"parent", "root"}, {"row", 1}, {"column", 1}, {"rows", 2}, {"columns", 2}, {"ratio", 2}}}},
        {"adaptation", QJsonObject{{"enabled", false}, {"max_passes", 12}, {"max_triangles", 20000},
            {"coast_band_m", 0.0}, {"slope_threshold", 0.0}, {"target_size", 0.0}}}};
    QString manifest, error;
    QVERIFY2(LocalDomainPreparation::prepare(options, &manifest, &error), qPrintable(error));
    const auto domain = PreparedDomain::load(manifest, &error); QVERIFY2(domain, qPrintable(error));
    RunupScenarioOptions runup; runup.solverId = "prepared-mesh-dg-cpu"; runup.steps = 5; runup.stepSeconds = 0.1;
    // A valid CLI configuration keeps its physical reservation policy. The
    // DLL adapter must reject that policy rather than silently discard it.
    const auto cliConfig = domain->buildRunupConfiguration(runup, &error); QVERIFY2(cliConfig, qPrintable(error));
    QVERIFY(cliConfig->value("output").toObject().contains("run_package_storage"));
    const QString cliScenario = root.filePath("cli-mesh-scenario.json");
    QVERIFY(Write(cliScenario, QJsonDocument(*cliConfig).toJson()));
    const auto cliInput = PreparedSolverInput::prepare({}, {}, cliScenario, &error); QVERIFY2(cliInput, qPrintable(error));
    QVERIFY(!PreparedSolverPorts::prepare(*cliInput, {}, RunProfile{}, &error));
    QVERIFY2(error.contains("run_package_storage"), qPrintable(error));

    runup.applicationOwnedOutput = true;
    auto config = domain->buildRunupConfiguration(runup, &error); QVERIFY2(config, qPrintable(error));
    QVERIFY(!config->value("output").toObject().contains("run_package_storage"));
    auto output = config->value("output").toObject(); output.insert("save_velocities", false); output.insert("save_bathymetry", true);
    config->insert("output", output);
    const QString scenario = root.filePath("mesh-scenario.json"); QVERIFY(Write(scenario, QJsonDocument(*config).toJson()));
    const auto prepared = PreparedSolverInput::prepare({}, {}, scenario, &error); QVERIFY2(prepared, qPrintable(error));
    QVERIFY(prepared->abi().mesh_count > 0);
    const auto ports = PreparedSolverPorts::prepare(*prepared, {}, RunProfile{}, &error); QVERIFY2(ports, qPrintable(error));
    QVERIFY(ports->requiresV2());
    const auto& input = ports->abi();
    QVERIFY((input.required_capabilities & NSKTSH_SOLVER_CAP_TRIANGLE_MESH) != 0);
    QVERIFY((input.required_capabilities & NSKTSH_SOLVER_CAP_GRID_HIERARCHY) != 0);
    QVERIFY((input.required_capabilities & NSKTSH_SOLVER_CAP_NATIVE_OUTPUT) != 0);
    QVERIFY((input.required_capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) == 0);
    QCOMPARE(input.native_output.allow_dynamic_mesh, uint32_t{1});
    QCOMPARE(input.native_output.basis_mask, uint64_t{7});
    QCOMPARE(input.native_output.quantity_mask, Eta | NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_BED));
    QCOMPARE(input.raster_quantity_mask, Eta);
    QCOMPARE(input.base.meshes, prepared->abi().meshes);
}

void PreparedSolverPortsTests::boundaryAndNegativeZeroCoordinatesRemainExact()
{
    QTemporaryDir root;
    const QString path = root.filePath("terrain.z"); QVERIFY(Write(path, "1 2\n3 4\n"));
    auto parameters = DefaultParameterSnapshot(); parameters.insert("delta_x_step", 3.0); parameters.insert("delta_y_step", 4.0);
    QString error; const auto prepared = PreparedSolverInput::prepare(parameters, path, {}, &error); QVERIFY2(prepared, qPrintable(error));
    const QList<GaugeDefinition> points{{"origin", -0.0, 0.0}, {"north-east", 6.0, 8.0}};
    const auto ports = PreparedSolverPorts::prepare(*prepared, points, RunProfile{}, &error); QVERIFY2(ports, qPrintable(error));
    QCOMPARE(std::bit_cast<uint64_t>(ports->abi().gauges.points[0].x_m), std::bit_cast<uint64_t>(-0.0));
    QCOMPARE(ports->abi().gauges.points[1].x_m, 6.0); QCOMPARE(ports->abi().gauges.points[1].y_m, 8.0);
}

void PreparedSolverPortsTests::explicitDynamicAdaptationRequiresTheDynamicPort()
{
    QTemporaryDir root;
    const QString terrain = root.filePath("terrain.asc"), path = root.filePath("scenario.json");
    QVERIFY(Write(terrain, Terrain));
    auto config = Config(terrain);
    auto output = Observations(); output.remove("gauges"); output.remove("gauge_sample_interval_steps");
    config.insert("output", output);
    auto solver = config.value("solver").toObject();
    auto options = solver.value("options").toObject(); options.insert("adaptation", "dynamic");
    solver.insert("options", options); config.insert("solver", solver);
    QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QString error;
    const auto prepared = PreparedSolverInput::prepare({}, {}, path, &error); QVERIFY2(prepared, qPrintable(error));
    const auto ports = PreparedSolverPorts::prepare(*prepared, {}, RunProfile{}, &error); QVERIFY2(ports, qPrintable(error));
    QVERIFY(ports->requiresV2());
    QVERIFY((ports->abi().required_capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) != 0);
    QVERIFY((ports->abi().required_capabilities & NSKTSH_SOLVER_CAP_NATIVE_OUTPUT) != 0);
    QVERIFY((ports->abi().required_capabilities & NSKTSH_SOLVER_CAP_TRIANGLE_MESH) == 0);
    QCOMPARE(ports->abi().native_output.quantity_mask, Eta);
    QVERIFY(ports->effectiveOutput().value("native_request").toObject().value("require_dynamic_mesh").toBool());

    options.insert("adaptation", "disabled"); solver.insert("options", options); config.insert("solver", solver);
    QVERIFY(Write(path, QJsonDocument(config).toJson()));
    const auto staticInput = PreparedSolverInput::prepare({}, {}, path, &error); QVERIFY2(staticInput, qPrintable(error));
    const auto staticPorts = PreparedSolverPorts::prepare(*staticInput, {}, RunProfile{}, &error); QVERIFY2(staticPorts, qPrintable(error));
    QVERIFY(!staticPorts->requiresV2()); QCOMPARE(staticPorts->abi().native_output.quantity_mask, uint64_t{0});
    QVERIFY((staticPorts->abi().required_capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) == 0);
}

void PreparedSolverPortsTests::cancellationAndByteBudgetLeavePreparedInputIntact()
{
    QTemporaryDir root; const QString path = root.filePath("terrain.asc"); QVERIFY(Write(path, Terrain));
    QString error; const auto prepared = PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error); QVERIFY2(prepared, qPrintable(error));
    const uint64_t originalSteps = prepared->abi().steps;
    const QList<GaugeDefinition> points{{"north-west", 102.5, 207.5}};
    QVERIFY(!PreparedSolverPorts::prepare(*prepared, points, RunProfile{}, &error, {}, 1)); QVERIFY(error.contains("budget"));
    bool cancelled = true;
    LoadControl control{[&] { return cancelled; }, {}};
    QVERIFY(!PreparedSolverPorts::prepare(*prepared, points, RunProfile{}, &error, control)); QVERIFY(error.contains("cancelled"));
    cancelled = false;
    control.progress = [&](const LoadProgress& progress) { if (progress.phase == "solver_output_points") cancelled = true; };
    QVERIFY(!PreparedSolverPorts::prepare(*prepared, points, RunProfile{}, &error, control)); QVERIFY(cancelled); QVERIFY(error.contains("cancelled"));
    QCOMPARE(prepared->abi().grids[0].depth[0], 2.0); QCOMPARE(prepared->abi().steps, originalSteps);
}

QTEST_GUILESS_MAIN(PreparedSolverPortsTests)
#include "PreparedSolverPortsTests.moc"
