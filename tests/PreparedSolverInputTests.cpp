#include "solver/PreparedSolverInput.h"
#include "model/GridDataset.h"
#include "model/ParameterSnapshot.h"
#include "model/PreparedDomain.h"
#include "model/ScenarioDocument.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <limits>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
QString Sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QJsonObject Settings(const PreparedSolverInput& input)
{
    const auto value = input.abi().settings_json;
    return QJsonDocument::fromJson(QByteArray(value.data, static_cast<qsizetype>(value.size))).object();
}

const QByteArray Terrain("ncols 2\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -9999\n0 1\n");

QJsonObject RawConfig(const QString& path, const QByteArray& bytes)
{
    auto config = ScenarioDocument::newCoastalConfiguration();
    config.insert("inputs", QJsonArray{QJsonObject{{"role", "topobathymetry"}, {"path", path}, {"sha256", Sha(bytes)}}});
    auto grid = config.value("grid").toObject();
    grid.insert("rows", 2); grid.insert("columns", 2);
    for (const auto* axis : {"x", "y"}) grid.insert(axis, QJsonObject{{"spacing_model", "constant"}, {"step", 5.0}});
    config.insert("grid", grid);
    auto coastal = config.value("coastal_data").toObject();
    auto topography = coastal.value("topobathymetry").toObject();
    topography.insert("asset", QJsonObject{{"role", "topobathymetry"}, {"path", path}, {"sha256", Sha(bytes)}});
    coastal.insert("topobathymetry", topography);
    config.insert("coastal_data", coastal);
    return config;
}

struct PreparedFixture {
    QTemporaryDir root;
    QString manifestPath() const { return root.filePath("prepared-domain.json"); }
    bool create(bool gradient = false)
    {
        const QByteArray grid = QByteArray("ncols 4\nnrows 4\nxllcorner 10\nyllcorner 20\ncellsize 2\nNODATA_value -9999\n") +
            (gradient ? "-10 -20 -30 -40\n-50 -60 -70 -80\n-90 -100 -110 -120\n-130 -140 -150 -160\n" : "-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n");
        const QByteArray child = QByteArray("ncols 4\nnrows 4\nxllcorner 12\nyllcorner 22\ncellsize 1\nNODATA_value -9999\n") +
            (gradient ? "-60 -60 -70 -70\n-60 -60 -70 -70\n-100 -100 -110 -110\n-100 -100 -110 -110\n" : "-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n-4 -4 -4 -4\n");
        if (!Write(root.filePath("grid.asc"), grid) || !Write(root.filePath("grid_bay.asc"), child)) return false;
        QByteArray mesh("$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$PhysicalNames\n5\n1 1 \"bottom\"\n1 2 \"right\"\n1 3 \"top\"\n1 4 \"left\"\n2 5 \"domain\"\n$EndPhysicalNames\n$Nodes\n25\n");
        const auto node = [](int column, int row) { return row * 5 + column + 1; };
        for (int row = 0; row <= 4; ++row) for (int column = 0; column <= 4; ++column)
            mesh += QByteArray::number(node(column, row)) + ' ' + QByteArray::number(10 + 2 * column) + ' ' +
                QByteArray::number(20 + 2 * row) + " 0\n";
        mesh += "$EndNodes\n$Elements\n48\n";
        int element = 1;
        const auto edge = [&](int tag, int a, int b) {
            mesh += QByteArray::number(element++) + " 1 2 " + QByteArray::number(tag) + ' ' + QByteArray::number(tag) + ' ' +
                QByteArray::number(a) + ' ' + QByteArray::number(b) + '\n';
        };
        for (int index = 0; index < 4; ++index) edge(1, node(index, 0), node(index + 1, 0));
        for (int index = 0; index < 4; ++index) edge(2, node(4, index), node(4, index + 1));
        for (int index = 0; index < 4; ++index) edge(3, node(index, 4), node(index + 1, 4));
        for (int index = 0; index < 4; ++index) edge(4, node(0, index), node(0, index + 1));
        const auto triangle = [&](int a, int b, int c) {
            mesh += QByteArray::number(element++) + " 2 2 5 5 " + QByteArray::number(a) + ' ' + QByteArray::number(b) + ' ' + QByteArray::number(c) + '\n';
        };
        for (int row = 0; row < 4; ++row) for (int column = 0; column < 4; ++column) {
            triangle(node(column, row), node(column + 1, row), node(column, row + 1));
            triangle(node(column + 1, row), node(column + 1, row + 1), node(column, row + 1));
        }
        mesh += "$EndElements\n";
        if (!Write(root.filePath("mesh.msh"), mesh)) return false;
        const QJsonObject levelGrid{{"path", "grid_bay.asc"}, {"sha256", Sha(child)}, {"rows", 4}, {"columns", 4},
            {"cell_size", 1.0}, {"xllcorner", 12.0}, {"yllcorner", 22.0}, {"first_center_x", 12.5}, {"first_center_y", 22.5}, {"orientation", "north_to_south"}};
        const QJsonObject level{{"id", "bay"}, {"parent", "root"}, {"row", 1}, {"column", 1}, {"rows", 2}, {"columns", 2}, {"ratio", 2}, {"grid", levelGrid}};
        const QJsonObject manifest{{"schema_version", 2}, {"kind", "nsktsh-prepared-domain"}, {"solver_binding", "prepared_domain_v2"},
            {"source", QJsonObject{{"path", root.filePath("missing-historical.asc")}, {"sha256", Sha("historical")}, {"rows", 4}, {"columns", 4}}},
            {"grid", QJsonObject{{"path", "grid.asc"}, {"sha256", Sha(grid)}, {"rows", 4}, {"columns", 4}, {"cell_size", 2.0},
                {"xllcorner", 10.0}, {"yllcorner", 20.0}, {"first_center_x", 11.0}, {"first_center_y", 21.0}, {"orientation", "north_to_south"}}},
            {"provenance", QJsonObject{{"horizontal_crs", "EPSG:32654"}, {"vertical_datum", "MSL"}, {"horizontal_units", "m"},
                {"coordinate_system", "cartesian"}, {"vertical_units", "m"}, {"vertical_value_convention", "positive_up"},
                {"sampling", "nearest_cell_replication"}, {"refinement_ratio", 1}, {"crop_row", 0}, {"crop_column", 0}, {"crop_rows", 4}, {"crop_columns", 4}}},
            {"hierarchy", QJsonObject{{"model", "aligned_integer_tree_v1"}, {"levels", QJsonArray{level}}}},
            {"adaptation", QJsonObject{{"options", QJsonObject{{"enabled", false}, {"max_passes", 12}, {"max_triangles", 200000},
                {"coast_band_m", 0.0}, {"slope_threshold", 0.0}, {"target_size", 0.0}}}, {"stats", QJsonObject{
                {"passes", 0}, {"marked_elements", 0}, {"split_edges", 0}, {"target_satisfied", true}}}}},
            {"mesh", QJsonObject{{"path", "mesh.msh"}, {"sha256", Sha(mesh)}, {"node_count", 25}, {"triangle_count", 32},
                {"boundary_edge_count", 16}, {"min_area", 2.0}, {"generator", "regular_triangles_v1"}}}};
        return Write(manifestPath(), QJsonDocument(manifest).toJson());
    }
};
} // namespace

class PreparedSolverInputTests : public QObject
{
    Q_OBJECT
private slots:
    void ascBecomesAnOwnedPathFreeNumericSnapshot();
    void hdf5AfterAsciiRemovalHasTheSameDepthAndMask();
    void unregisteredZUsesCartesianParameterSpacing();
    void verifiedHierarchyAndMeshBecomeStableAbiArrays();
    void meshBedSamplingUsesNorthFirstCellCenters();
    void canonicalHashAndUnsupportedPortsFailClosed();
    void canonicalSettingsCannotSmuggleFilePaths();
    void canonicalOutputIsOwnedAndExcludesApplicationDestinations();
    void cartesianAndBudgetAdmissionAreExplicit();
    void cancellationDoesNotAlterAnExistingSnapshot();
    void contradictoryGeographicMetadataFailsWithFreshHashes();
    void rawCanonicalCrsKeepsUnknownCartesianButRejectsKnownGeographic();
};

void PreparedSolverInputTests::ascBecomesAnOwnedPathFreeNumericSnapshot()
{
    QTemporaryDir root;
    const QString path = root.filePath("terrain.asc");
    QVERIFY(Write(path, Terrain));
    auto parameters = DefaultParameterSnapshot();
    parameters.insert("delta_t", 0.125); parameters.insert("timesteps", 7);
    QString error;
    const auto input = PreparedSolverInput::prepare(parameters, path, {}, &error);
    QVERIFY2(input, qPrintable(error));
    const auto& abi = input->abi();
    QCOMPARE(abi.abi_version, NSKTSH_SOLVER_ABI_V1);
    QCOMPARE(abi.grid_count, uint64_t{1}); QCOMPARE(abi.mesh_count, uint64_t{0});
    QCOMPARE(abi.steps, uint64_t{7}); QCOMPARE(abi.step_seconds, 0.125);
    const auto& grid = abi.grids[0];
    QCOMPARE(grid.parent_index, int32_t{-1}); QCOMPARE(grid.rows, uint64_t{2}); QCOMPARE(grid.columns, uint64_t{2});
    QCOMPARE(grid.spacing_x, 5.0); QCOMPARE(grid.xll_corner, 100.0);
    QCOMPARE(grid.depth[0], 2.0); QCOMPARE(grid.depth[1], 0.0); QCOMPARE(grid.depth[3], -1.0);
    QCOMPARE(grid.valid[0], uint8_t{1}); QCOMPARE(grid.valid[1], uint8_t{0});
    QVERIFY(input->isGeoreferenced());
    const auto settings = Settings(*input);
    QCOMPARE(settings.value("parameters").toObject().value("delta_x_step").toDouble(), 5.0);
    QVERIFY(!settings.contains("inputs")); QVERIFY(!settings.contains("output"));
    QVERIFY(!QByteArray(abi.settings_json.data, static_cast<qsizetype>(abi.settings_json.size)).contains(path.toUtf8()));
    const double* retained = grid.depth;
    QVERIFY(QFile::remove(path));
    parameters.insert("timesteps", 99);
    QCOMPARE(input->abi().grids[0].depth, retained); QCOMPARE(retained[0], 2.0); QCOMPARE(input->abi().steps, uint64_t{7});
}

void PreparedSolverInputTests::hdf5AfterAsciiRemovalHasTheSameDepthAndMask()
{
    QTemporaryDir root;
    const QString asc = root.filePath("terrain.asc"), hdf5 = root.filePath(QString::fromUtf8("данные.h5"));
    QVERIFY(Write(asc, Terrain));
    GridDataset grid;
    QString error;
    QVERIFY(grid.loadASC(asc, &error)); QVERIFY(grid.saveHdf5(hdf5, &error)); QVERIFY(QFile::remove(asc));
    const auto input = PreparedSolverInput::prepare(DefaultParameterSnapshot(), hdf5, {}, &error);
    QVERIFY2(input, qPrintable(error));
    QVERIFY(QFile::remove(hdf5));
    QCOMPARE(input->abi().grids[0].depth[0], 2.0); QCOMPARE(input->abi().grids[0].depth[3], -1.0);
    QCOMPARE(input->abi().grids[0].valid[1], uint8_t{0}); QCOMPARE(input->abi().grids[0].depth[1], 0.0);
    QCOMPARE(input->abi().grids[0].yll_corner, 200.0);
}

void PreparedSolverInputTests::unregisteredZUsesCartesianParameterSpacing()
{
    QTemporaryDir root;
    const QString path = root.filePath("terrain.z");
    QVERIFY(Write(path, "1 2\n3 4\n"));
    auto parameters = DefaultParameterSnapshot();
    parameters.insert("delta_x_step", 3.0); parameters.insert("delta_y_step", 4.0);
    QString error;
    const auto input = PreparedSolverInput::prepare(parameters, path, {}, &error);
    QVERIFY2(input, qPrintable(error));
    QVERIFY(!input->isGeoreferenced()); QCOMPARE(input->abi().grids[0].spacing_x, 3.0); QCOMPARE(input->abi().grids[0].spacing_y, 4.0);
    QCOMPARE(input->abi().grids[0].depth[0], 1.0); QCOMPARE(input->horizontalCrs(), QStringLiteral("local_cartesian_unspecified"));
}

void PreparedSolverInputTests::verifiedHierarchyAndMeshBecomeStableAbiArrays()
{
    PreparedFixture fixture;
    QVERIFY(fixture.create());
    QString error;
    const auto domain = PreparedDomain::load(fixture.manifestPath(), &error);
    QVERIFY2(domain, qPrintable(error));
    RunupScenarioOptions options;
    options.solverId = "prepared-hierarchy-fv-cpu"; options.steps = 9; options.stepSeconds = 0.025;
    const auto config = domain->buildRunupConfiguration(options, &error);
    QVERIFY2(config, qPrintable(error));
    const QString path = fixture.root.filePath("scenario.json");
    QVERIFY(Write(path, QJsonDocument(*config).toJson()));
    const auto input = PreparedSolverInput::prepare({}, {}, path, &error);
    QVERIFY2(input, qPrintable(error));
    const auto& abi = input->abi();
    QCOMPARE(abi.grid_count, uint64_t{2}); QCOMPARE(abi.mesh_count, uint64_t{1});
    QCOMPARE(abi.steps, uint64_t{9}); QCOMPARE(abi.step_seconds, 0.025);
    QCOMPARE(abi.grids[1].parent_index, int32_t{0}); QCOMPARE(abi.grids[1].rows, uint64_t{4});
    QCOMPARE(abi.grids[1].xll_corner, 12.0); QCOMPARE(abi.grids[1].spacing_x, 1.0);
    QCOMPARE(abi.meshes[0].node_count, uint64_t{25}); QCOMPARE(abi.meshes[0].triangle_count, uint64_t{32});
    for (uint64_t index = 0; index < abi.meshes[0].node_count; ++index) QCOMPARE(abi.meshes[0].node_depth[index], 4.0);
    for (uint64_t index = 0; index < abi.meshes[0].triangle_count * 3; ++index) QVERIFY(abi.meshes[0].triangles[index] < abi.meshes[0].node_count);
    const QByteArray settings(abi.settings_json.data, static_cast<qsizetype>(abi.settings_json.size));
    QVERIFY(!settings.contains(fixture.root.path().toUtf8())); QVERIFY(!settings.contains("source_path"));
    QCOMPARE(Settings(*input).value("coordinates").toObject().value("horizontal_crs").toString(), QStringLiteral("EPSG:32654"));
    QVERIFY(QFile::remove(fixture.root.filePath("mesh.msh"))); QVERIFY(QFile::remove(fixture.root.filePath("grid_bay.asc")));
    QCOMPARE(input->abi().grids[1].depth[15], 4.0); QCOMPARE(input->abi().meshes[0].xy[0], 10.0);
}

void PreparedSolverInputTests::meshBedSamplingUsesNorthFirstCellCenters()
{
    PreparedFixture fixture;
    QVERIFY(fixture.create(true));
    QString error;
    const auto domain = PreparedDomain::load(fixture.manifestPath(), &error);
    QVERIFY2(domain, qPrintable(error));
    RunupScenarioOptions options;
    options.solverId = "prepared-hierarchy-fv-cpu";
    const auto config = domain->buildRunupConfiguration(options, &error);
    QVERIFY2(config, qPrintable(error));
    const QString path = fixture.root.filePath("scenario.json");
    QVERIFY(Write(path, QJsonDocument(*config).toJson()));
    const auto input = PreparedSolverInput::prepare({}, {}, path, &error);
    QVERIFY2(input, qPrintable(error));
    const auto& mesh = input->abi().meshes[0];
    QCOMPARE(mesh.node_depth[0], 130.0); // SW clamps to southern row, western cell.
    QCOMPARE(mesh.node_depth[24], 40.0); // NE clamps to northern row, eastern cell.
    QCOMPARE(mesh.xy[12], 12.0); QCOMPARE(mesh.xy[13], 22.0);
    QCOMPARE(mesh.node_depth[6], 115.0); // Mean of depths 90,100,130,140 at cell centers.
}

void PreparedSolverInputTests::canonicalHashAndUnsupportedPortsFailClosed()
{
    QTemporaryDir root;
    const QString grid = root.filePath("terrain.asc"), path = root.filePath("scenario.json");
    QVERIFY(Write(grid, Terrain));
    auto config = RawConfig(grid, Terrain);
    QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QString error;
    QVERIFY2(PreparedSolverInput::prepare({}, {}, path, &error), qPrintable(error));
    auto inputs = config.value("inputs").toArray();
    auto binding = inputs[0].toObject(); binding.insert("sha256", QString(64, '0')); inputs[0] = binding;
    config.insert("inputs", inputs); QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QVERIFY(!PreparedSolverInput::prepare({}, {}, path, &error)); QVERIFY2(error.contains("SHA-256"), qPrintable(error));
    config = RawConfig(grid, Terrain); inputs = config.value("inputs").toArray();
    inputs.append(QJsonObject{{"role", "roughness"}, {"path", grid}, {"sha256", Sha(Terrain)}});
    config.insert("inputs", inputs); QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QVERIFY(!PreparedSolverInput::prepare({}, {}, path, &error)); QVERIFY2(error.contains("roughness"), qPrintable(error));
    QCOMPARE(Read(grid), Terrain);
}

void PreparedSolverInputTests::canonicalSettingsCannotSmuggleFilePaths()
{
    QTemporaryDir root;
    const QString grid = root.filePath("terrain.asc"), path = root.filePath("scenario.json");
    QVERIFY(Write(grid, Terrain));
    auto config = RawConfig(grid, Terrain);
    auto solver = config.value("solver").toObject(); auto options = solver.value("options").toObject();
    options.insert("coefficient_file", root.filePath("hidden.dat")); solver.insert("options", options); config.insert("solver", solver);
    QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QString error;
    QVERIFY(!PreparedSolverInput::prepare({}, {}, path, &error)); QVERIFY2(error.contains("file-backed"), qPrintable(error));
}

void PreparedSolverInputTests::canonicalOutputIsOwnedAndExcludesApplicationDestinations()
{
    QTemporaryDir root;
    const QString grid = root.filePath("terrain.asc"), path = root.filePath("scenario.json");
    QVERIFY(Write(grid, Terrain));
    auto config = RawConfig(grid, Terrain);
    auto output = config.value("output").toObject();
    output.insert("directory", root.filePath("application-results"));
    output.insert("run_id", "application-owned-id");
    output.insert("gauges", QJsonArray{QJsonObject{{"id", "north-west"}, {"x", 102.5}, {"y", 207.5}}});
    output.insert("gauge_sample_interval_steps", 3);
    config.insert("output", output);
    QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QString error;
    const auto input = PreparedSolverInput::prepare({}, {}, path, &error);
    QVERIFY2(input, qPrintable(error));
    QVERIFY(input->isCanonical());
    const auto admitted = input->canonicalOutput();
    QVERIFY(!admitted.contains("directory")); QVERIFY(!admitted.contains("run_id"));
    QCOMPARE(admitted.value("gauge_sample_interval_steps").toInt(), 3);
    QCOMPARE(admitted.value("gauges"), output.value("gauges"));
    QVERIFY(!QJsonDocument(admitted).toJson().contains(root.path().toUtf8()));
    QVERIFY(!Settings(*input).contains("output"));
    output.insert("gauge_sample_interval_steps", 99); config.insert("output", output);
    QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QCOMPARE(input->canonicalOutput(), admitted);
    QVERIFY(QFile::remove(path)); QVERIFY(QFile::remove(grid));
    QCOMPARE(input->canonicalOutput(), admitted);

    QVERIFY(Write(grid, Terrain));
    output.insert("receiver_file", root.filePath("unrepresented.csv")); config.insert("output", output);
    QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QVERIFY(!PreparedSolverInput::prepare({}, {}, path, &error));
    QVERIFY(error.contains("file-backed"));
    const auto legacy = PreparedSolverInput::prepare(DefaultParameterSnapshot(), grid, {}, &error);
    QVERIFY2(legacy, qPrintable(error)); QVERIFY(!legacy->isCanonical()); QVERIFY(legacy->canonicalOutput().isEmpty());
}

void PreparedSolverInputTests::cartesianAndBudgetAdmissionAreExplicit()
{
    QTemporaryDir root;
    const QString path = root.filePath("terrain.asc"); QVERIFY(Write(path, Terrain));
    auto parameters = DefaultParameterSnapshot();
    parameters.insert("coord_system", "Spherical");
    QString error;
    QVERIFY(!PreparedSolverInput::prepare(parameters, path, {}, &error)); QVERIFY2(error.contains("Cartesian"), qPrintable(error));
    parameters = DefaultParameterSnapshot(); parameters.insert("delta_x_type", 1);
    QVERIFY(!PreparedSolverInput::prepare(parameters, path, {}, &error)); QVERIFY(error.contains("constant-spacing"));
    QVERIFY(!PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error, {}, 100)); QVERIFY2(error.contains("budget"), qPrintable(error));
}

void PreparedSolverInputTests::cancellationDoesNotAlterAnExistingSnapshot()
{
    QTemporaryDir root;
    const QString path = root.filePath("terrain.asc"); QVERIFY(Write(path, Terrain));
    QString error;
    const auto retained = PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error);
    QVERIFY(retained);
    bool cancelled = true;
    LoadControl control{[&] { return cancelled; }, {}};
    QVERIFY(!PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error, control));
    cancelled = false;
    control.progress = [&](const LoadProgress&) { cancelled = true; };
    QVERIFY(!PreparedSolverInput::prepare(DefaultParameterSnapshot(), path, {}, &error, control));
    QCOMPARE(retained->abi().grids[0].depth[0], 2.0); QCOMPARE(retained->abi().grids[0].valid[1], uint8_t{0});
}


void PreparedSolverInputTests::contradictoryGeographicMetadataFailsWithFreshHashes()
{
    PreparedFixture fixture;
    QVERIFY(fixture.create());
    QString error;
    const auto domain = PreparedDomain::load(fixture.manifestPath(), &error);
    QVERIFY2(domain, qPrintable(error));
    RunupScenarioOptions options;
    options.solverId = "prepared-hierarchy-fv-cpu";
    auto config = domain->buildRunupConfiguration(options, &error);
    QVERIFY2(config, qPrintable(error));
    auto manifest = QJsonDocument::fromJson(Read(fixture.manifestPath())).object();
    auto provenance = manifest.value("provenance").toObject();
    provenance.insert("horizontal_crs", "EPSG:4326");
    manifest.insert("provenance", provenance);
    const auto changed = QJsonDocument(manifest).toJson();
    QVERIFY(Write(fixture.manifestPath(), changed));
    QVERIFY(!PreparedDomain::load(fixture.manifestPath(), &error));
    QVERIFY2(error.contains("Geographic CRS"), qPrintable(error));
    auto inputs = config->value("inputs").toArray();
    bool rebound = false;
    for (qsizetype index = 0; index < inputs.size(); ++index) {
        auto input = inputs.at(index).toObject();
        if (input.value("role").toString() != QStringLiteral("prepared_domain")) continue;
        input.insert("sha256", Sha(changed)); inputs[index] = input; rebound = true;
    }
    QVERIFY(rebound);
    config->insert("inputs", inputs);
    const QString path = fixture.root.filePath("scenario-fresh-hash.json");
    QVERIFY(Write(path, QJsonDocument(*config).toJson()));
    QVERIFY(!PreparedSolverInput::prepare({}, {}, path, &error));
    QVERIFY2(error.contains("Geographic CRS"), qPrintable(error)); // Not a stale-hash failure.
}

void PreparedSolverInputTests::rawCanonicalCrsKeepsUnknownCartesianButRejectsKnownGeographic()
{
    QTemporaryDir root;
    const auto grid = root.filePath("terrain.asc"), path = root.filePath("scenario.json");
    QVERIFY(Write(grid, Terrain));
    auto config = RawConfig(grid, Terrain);
    auto coastal = config.value("coastal_data").toObject();
    coastal.insert("horizontal_crs", "ORG:Survey Cartesian metres v1");
    config.insert("coastal_data", coastal);
    QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QString error;
    const auto admitted = PreparedSolverInput::prepare({}, {}, path, &error);
    QVERIFY2(admitted, qPrintable(error));
    QCOMPARE(admitted->horizontalCrs(), QStringLiteral("ORG:Survey Cartesian metres v1"));
    coastal.insert("horizontal_crs", "urn:ogc:def:crs:OGC:1.3:CRS84");
    config.insert("coastal_data", coastal);
    QVERIFY(Write(path, QJsonDocument(config).toJson()));
    QVERIFY(!PreparedSolverInput::prepare({}, {}, path, &error));
    QVERIFY2(error.contains("Geographic CRS"), qPrintable(error));
}

QTEST_GUILESS_MAIN(PreparedSolverInputTests)
#include "PreparedSolverInputTests.moc"
