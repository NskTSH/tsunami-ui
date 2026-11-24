#include "model/PreparedDomain.h"
#include "model/DomainPreparationSpec.h"
#include "model/ScenarioDocument.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <limits>

namespace {

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QString sha256(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

struct Fixture
{
    QTemporaryDir directory;
    QJsonObject manifest;
    QByteArray gridBytes;

    bool create(bool withMesh = false)
    {
        if (!directory.isValid()) return false;
        gridBytes = "ncols 8\nnrows 6\nxllcorner 100\nyllcorner 200\ncellsize 10\nNODATA_value -9999\n";
        for (int row = 0; row < 6; ++row) {
            for (int column = 0; column < 8; ++column) {
                gridBytes += QByteArray::number(column < 5 ? -10 - row : 1);
                gridBytes += column == 7 ? '\n' : ' ';
            }
        }
        if (!writeBytes(directory.filePath("grid.asc"), gridBytes)) return false;
        manifest = {{"schema_version", 1}, {"kind", "nsktsh-prepared-domain"},
            {"source", QJsonObject{{"path", directory.filePath("original-source-no-longer-present.asc")},
                {"sha256", sha256("original input")}, {"rows", 6}, {"columns", 8}}},
            {"grid", QJsonObject{{"path", "grid.asc"}, {"sha256", sha256(gridBytes)},
                {"rows", 6}, {"columns", 8}, {"xllcorner", 100.0}, {"yllcorner", 200.0},
                {"cell_size", 10.0}, {"first_center_x", 105.0}, {"first_center_y", 205.0},
                {"orientation", "north_to_south"}}},
            {"provenance", QJsonObject{{"horizontal_crs", "EPSG:32654"}, {"vertical_datum", "MSL"},
                {"horizontal_units", "m"}, {"coordinate_system", "cartesian"},
                {"vertical_units", "m"}, {"vertical_value_convention", "positive_up"},
                {"sampling", "nearest_cell_replication"}, {"refinement_ratio", 1},
                {"crop_row", 0}, {"crop_column", 0}, {"crop_rows", 6}, {"crop_columns", 8}}},
            {"mesh", QJsonValue::Null}, {"solver_binding", "asset_only"}};
        if (withMesh) {
            QByteArray mesh = "$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$PhysicalNames\n5\n"
                "1 1 \"bottom\"\n1 2 \"right\"\n1 3 \"top\"\n1 4 \"left\"\n2 5 \"domain\"\n"
                "$EndPhysicalNames\n$Nodes\n63\n";
            const auto node = [](int column, int row) { return row * 9 + column + 1; };
            for (int row = 0; row <= 6; ++row) {
                for (int column = 0; column <= 8; ++column) {
                    mesh += QByteArray::number(node(column, row)) + ' ' + QByteArray::number(100 + column * 10)
                        + ' ' + QByteArray::number(200 + row * 10) + " 0\n";
                }
            }
            mesh += "$EndNodes\n$Elements\n124\n";
            int element = 1;
            const auto boundary = [&](int tag, int a, int b) {
                mesh += QByteArray::number(element++) + " 1 2 " + QByteArray::number(tag) + ' '
                    + QByteArray::number(tag) + ' ' + QByteArray::number(a) + ' ' + QByteArray::number(b) + '\n';
            };
            for (int column = 0; column < 8; ++column) boundary(1, node(column, 0), node(column + 1, 0));
            for (int row = 0; row < 6; ++row) boundary(2, node(8, row), node(8, row + 1));
            for (int column = 0; column < 8; ++column) boundary(3, node(column, 6), node(column + 1, 6));
            for (int row = 0; row < 6; ++row) boundary(4, node(0, row), node(0, row + 1));
            const auto triangle = [&](int a, int b, int c) {
                mesh += QByteArray::number(element++) + " 2 2 5 5 " + QByteArray::number(a) + ' '
                    + QByteArray::number(b) + ' ' + QByteArray::number(c) + '\n';
            };
            for (int row = 0; row < 6; ++row) {
                for (int column = 0; column < 8; ++column) {
                    triangle(node(column, row), node(column + 1, row), node(column, row + 1));
                    triangle(node(column + 1, row), node(column + 1, row + 1), node(column, row + 1));
                }
            }
            mesh += "$EndElements\n";
            if (!writeBytes(directory.filePath("mesh.msh"), mesh)) return false;
            manifest.insert("mesh", QJsonObject{{"path", "mesh.msh"}, {"sha256", sha256(mesh)},
                {"node_count", 63}, {"triangle_count", 96}, {"boundary_edge_count", 28}, {"min_area", 50.0}});
        }
        return save();
    }

    QString path() const { return directory.filePath("prepared-domain.json"); }
    bool save() const { return writeBytes(path(), QJsonDocument(manifest).toJson()); }
    bool replaceGrid(const QByteArray& bytes)
    {
        auto grid = manifest.value("grid").toObject();
        grid.insert("sha256", sha256(bytes));
        manifest.insert("grid", grid);
        return writeBytes(directory.filePath("grid.asc"), bytes) && save();
    }

    bool makeHierarchy()
    {
        manifest.insert("schema_version", 2);
        manifest.insert("solver_binding", "prepared_domain_v2");
        manifest.insert("adaptation", QJsonObject{{"options", QJsonObject{{"enabled", false}, {"max_passes", 12},
            {"max_triangles", 200000}, {"coast_band_m", 0.0}, {"slope_threshold", 0.0}, {"target_size", 0.0}}},
            {"stats", QJsonObject{{"passes", 0}, {"marked_elements", 0}, {"split_edges", 0}, {"target_satisfied", true}}}});
        auto mesh = manifest.value("mesh").toObject();
        if (!mesh.isEmpty()) {
            mesh.insert("generator", "regular_triangles_v1");
            manifest.insert("mesh", mesh);
        }
        const auto root = PreparedDomain::load(path());
        if (!root) return false;
        QJsonArray levels;
        const auto add = [&](const QString& id, const QString& parent, int row, int column,
            int roiRows, int roiColumns, int ratio, int parentRows, int parentColumns,
            double parentX, double parentY, double parentCell, const QVector<double>& values) {
            const int rows = roiRows * ratio;
            const int columns = roiColumns * ratio;
            const double cell = parentCell / ratio;
            const double x = parentX + column * parentCell;
            const double y = parentY + (parentRows - row - roiRows) * parentCell;
            QByteArray bytes = "ncols " + QByteArray::number(columns) + "\nnrows " + QByteArray::number(rows) +
                "\nxllcorner " + QByteArray::number(x) + "\nyllcorner " + QByteArray::number(y) +
                "\ncellsize " + QByteArray::number(cell) + "\nNODATA_value -9999\n";
            QVector<double> child;
            for (int r = 0; r < rows; ++r) {
                for (int c = 0; c < columns; ++c) {
                    const double value = values.at((row + r / ratio) * parentColumns + column + c / ratio);
                    child.push_back(value);
                    bytes += QByteArray::number(value) + (c + 1 == columns ? '\n' : ' ');
                }
            }
            const QString fileName = QStringLiteral("grid_%1.asc").arg(id);
            if (!writeBytes(directory.filePath(fileName), bytes)) return QVector<double>{};
            levels.push_back(QJsonObject{{"id", id}, {"parent", parent}, {"row", row}, {"column", column},
                {"rows", roiRows}, {"columns", roiColumns}, {"ratio", ratio},
                {"grid", QJsonObject{{"path", fileName}, {"sha256", sha256(bytes)}, {"rows", rows}, {"columns", columns},
                    {"cell_size", cell}, {"xllcorner", x}, {"yllcorner", y}, {"first_center_x", x + cell * 0.5},
                    {"first_center_y", y + cell * 0.5}, {"orientation", "north_to_south"}}}});
            return child;
        };
        const auto child = add("bay", "root", 1, 1, 3, 4, 2, 6, 8, 100, 200, 10, root->elevations);
        if (child.isEmpty()) return false;
        if (add("harbor", "bay", 1, 1, 2, 2, 2, 6, 8, 110, 220, 5, child).isEmpty()) return false;
        manifest.insert("hierarchy", QJsonObject{{"model", "aligned_integer_tree_v1"}, {"levels", levels}});
        return save();
    }
};

} // namespace

class PreparedDomainTests : public QObject
{
    Q_OBJECT
private slots:
    void verifiedGridPreservesElevationOrientationAndDetachedProvenance();
    void artifactsCannotEscapePackage_data();
    void artifactsCannotEscapePackage();
    void changedGridOrMeshIsRejected();
    void nodataAndTrailingDataAreRejected_data();
    void nodataAndTrailingDataAreRejected();
    void inconsistentManifestIsRejected_data();
    void inconsistentManifestIsRejected();
    void cancellationBeforeAndDuringParsing();
    void legacyConfigurationPreservesSourceAndUsesAbsoluteInput();
    void referenceOptionsHaveDistinctPoliciesAndNoUnsupportedFeatures();
    void structuresProfileBuildsCompatibleOwnedOutputAndRejectsOtherGeometry();
    void referenceLargeGridRespectsShorelineHistoryBudget();
    void patchChecksShapeAndOffshoreDepth();
    void waveUsesNativeSourceContractAndValidatesParameters();
    void invalidRunOptionsFailClosed();
    void hierarchyDefinitionRejectsInvalidTrees();
    void hierarchyRegistrationAndElevationAreVerified();
    void hierarchyManifestChangesAreRejected();
    void conformingMeshTopologyIsVerifiedAfterHash();
    void v2RejectsAmbiguousAndInconsistentMetadata();
    void preparedProfilesBindEveryInputAndRejectUnsupportedStates();
    void localHierarchyOptionsRoundTripWithoutChangingLegacyDefaults();
    void adaptiveDgOptionsRoundTripAndAdmitLand();
    void adaptiveDgOptionsRejectInvalidBoundsAndUnsupportedProfiles();
};

void PreparedDomainTests::verifiedGridPreservesElevationOrientationAndDetachedProvenance()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    QString error;
    const auto prepared = PreparedDomain::load(fixture.path(), &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    QCOMPARE(prepared->rows, 6);
    QCOMPARE(prepared->columns, 8);
    QCOMPARE(prepared->elevations.size(), 48);
    QCOMPARE(prepared->elevations.front(), -10.0);
    QCOMPARE(prepared->elevations.at(40), -15.0);
    QCOMPARE(prepared->elevations.back(), 1.0);
    QVERIFY(QDir::isAbsolutePath(prepared->manifestPath));
    QVERIFY(QDir::isAbsolutePath(prepared->gridPath));
    QVERIFY(QDir::isAbsolutePath(prepared->meshPath));
    QVERIFY(!QFile::exists(prepared->sourcePath));
    QCOMPARE(prepared->sourceSha256, sha256("original input"));
    QCOMPARE(prepared->horizontalCrs, QStringLiteral("EPSG:32654"));
    QCOMPARE(prepared->verticalDatum, QStringLiteral("MSL"));
    QCOMPARE(prepared->manifest, fixture.manifest);
}

void PreparedDomainTests::artifactsCannotEscapePackage_data()
{
    QTest::addColumn<QString>("artifactPath");
    QTest::newRow("parent") << QStringLiteral("../grid.asc");
    QTest::newRow("absolute") << QStringLiteral("C:/outside/grid.asc");
    QTest::newRow("nested-parent") << QStringLiteral("nested/../grid.asc");
    QTest::newRow("current-component") << QStringLiteral("./grid.asc");
    QTest::newRow("stream") << QStringLiteral("grid.asc:stream");
    QTest::newRow("unc") << QStringLiteral("//server/share/grid.asc");
}

void PreparedDomainTests::artifactsCannotEscapePackage()
{
    QFETCH(QString, artifactPath);
    Fixture fixture;
    QVERIFY(fixture.create());
    auto grid = fixture.manifest.value("grid").toObject();
    grid.insert("path", artifactPath);
    fixture.manifest.insert("grid", grid);
    QVERIFY(fixture.save());
    QString error;
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY2(error.contains("inside its package"), qPrintable(error));
}

void PreparedDomainTests::changedGridOrMeshIsRejected()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    QString error;
    QVERIFY(writeBytes(fixture.directory.filePath("grid.asc"), fixture.gridBytes + "\n"));
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY(error.contains("grid SHA-256"));
    QVERIFY(writeBytes(fixture.directory.filePath("grid.asc"), fixture.gridBytes));
    QVERIFY(writeBytes(fixture.directory.filePath("mesh.msh"), "changed mesh"));
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY(error.contains("mesh SHA-256"));
}

void PreparedDomainTests::nodataAndTrailingDataAreRejected_data()
{
    QTest::addColumn<bool>("nodata");
    QTest::newRow("nodata") << true;
    QTest::newRow("extra-cell") << false;
}

void PreparedDomainTests::nodataAndTrailingDataAreRejected()
{
    QFETCH(bool, nodata);
    Fixture fixture;
    QVERIFY(fixture.create());
    QByteArray bytes = fixture.gridBytes;
    if (nodata) bytes.replace("-10 ", "-9999 ");
    else bytes += "42\n";
    QVERIFY(fixture.replaceGrid(bytes));
    QString error;
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY2(error.contains(nodata ? "nodata_rejected" : "trailing_data"), qPrintable(error));
}

void PreparedDomainTests::inconsistentManifestIsRejected_data()
{
    QTest::addColumn<QString>("section");
    QTest::addColumn<QString>("key");
    QTest::addColumn<QJsonValue>("value");
    QTest::newRow("fractional-schema") << QString() << QStringLiteral("schema_version") << QJsonValue(1.5);
    QTest::newRow("fractional-shape") << QStringLiteral("grid") << QStringLiteral("rows") << QJsonValue(6.5);
    QTest::newRow("registration") << QStringLiteral("grid") << QStringLiteral("first_center_y") << QJsonValue(255);
    QTest::newRow("registration-vs-bytes") << QStringLiteral("grid") << QStringLiteral("cell_size") << QJsonValue(20);
    QTest::newRow("orientation") << QStringLiteral("grid") << QStringLiteral("orientation") << QJsonValue("south_to_north");
    QTest::newRow("cell-limit") << QStringLiteral("grid") << QStringLiteral("rows") << QJsonValue(1000000);
    QTest::newRow("crop") << QStringLiteral("provenance") << QStringLiteral("crop_column") << QJsonValue(1);
    QTest::newRow("refinement-shape") << QStringLiteral("provenance") << QStringLiteral("refinement_ratio") << QJsonValue(2);
    QTest::newRow("sign") << QStringLiteral("provenance") << QStringLiteral("vertical_value_convention") << QJsonValue("positive_down");
    QTest::newRow("crs") << QStringLiteral("provenance") << QStringLiteral("horizontal_crs") << QJsonValue(42);
    QTest::newRow("angular-units") << QStringLiteral("provenance") << QStringLiteral("horizontal_units") << QJsonValue("degree");
    QTest::newRow("spherical") << QStringLiteral("provenance") << QStringLiteral("coordinate_system") << QJsonValue("spherical");
}

void PreparedDomainTests::inconsistentManifestIsRejected()
{
    QFETCH(QString, section);
    QFETCH(QString, key);
    QFETCH(QJsonValue, value);
    Fixture fixture;
    QVERIFY(fixture.create());
    if (section.isEmpty()) fixture.manifest.insert(key, value);
    else {
        auto object = fixture.manifest.value(section).toObject();
        object.insert(key, value);
        fixture.manifest.insert(section, object);
    }
    QVERIFY(fixture.save());
    QString error;
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY(!error.isEmpty());
}

void PreparedDomainTests::cancellationBeforeAndDuringParsing()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    QString error;
    LoadControl immediate;
    immediate.cancelled = [] { return true; };
    QVERIFY(!PreparedDomain::load(fixture.path(), &error, immediate));
    QVERIFY(error.contains("cancelled"));
    bool cancel = false;
    LoadControl during;
    during.cancelled = [&] { return cancel; };
    during.progress = [&](const LoadProgress& progress) {
        if (progress.phase == QLatin1String("Parsing prepared grid")) cancel = true;
    };
    QVERIFY(!PreparedDomain::load(fixture.path(), &error, during));
    QVERIFY(error.contains("cancelled"));
}

void PreparedDomainTests::legacyConfigurationPreservesSourceAndUsesAbsoluteInput()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    const auto prepared = PreparedDomain::load(fixture.path());
    QVERIFY(prepared);
    RunupScenarioOptions options;
    options.stillWaterLevel = 0.25;
    options.sourceLicense = "survey license";
    options.sourceVersion = "2026";
    QString error;
    const auto configuration = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(configuration.has_value(), qPrintable(error));
    ScenarioDocument document;
    QVERIFY(document.setConfiguration(*configuration, &error));
    QCOMPARE(document.value("grid.registration.first_cell_center_y").toDouble(), 205.0);
    QCOMPARE(document.value("solver.options.topographic_source_policy").toString(), QStringLiteral("audusse_hydrostatic_face_v1"));
    QCOMPARE(document.value("coastal_data.still_water_level").toDouble(), 0.25);
    QCOMPARE(document.value("coastal_data.topobathymetry.asset.path").toString(), prepared->gridPath);
    QCOMPARE(document.value("inputs.0.path").toString(), prepared->gridPath);
    QCOMPARE(document.value("inputs.0.sha256").toString(), prepared->gridSha256);
    QCOMPARE(document.value("coastal_data.topobathymetry.provenance.sources.0.license").toString(), QStringLiteral("survey license"));
    QCOMPARE(document.value("metadata.source_sha256").toString(), prepared->sourceSha256);
    QCOMPARE(document.value("metadata.prepared_domain_manifest_sha256").toString(), prepared->manifestSha256);
    QCOMPARE(document.value("output.run_package_storage.reservation_mode").toString(), QStringLiteral("physical_preallocation_v1"));
    QVERIFY(document.value("sources").toArray().isEmpty());
    QVERIFY(!configuration->contains("coastal_patch"));
    // A mesh remains traceable but is never inserted as a solver grid/input.
    QCOMPARE(configuration->value("inputs").toArray().size(), 1);
    QCOMPARE(document.value("grid.generation_model").toString(), QStringLiteral("input"));
}

void PreparedDomainTests::referenceOptionsHaveDistinctPoliciesAndNoUnsupportedFeatures()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    const auto prepared = PreparedDomain::load(fixture.path());
    QVERIFY(prepared);
    RunupScenarioOptions options;
    options.solverId = "coastal-fv-reference-cpu";
    const auto config = prepared->buildRunupConfiguration(options);
    QVERIFY(config);
    const auto solverOptions = config->value("solver").toObject().value("options").toObject();
    QCOMPARE(solverOptions.value("topographic_source_policy").toString(), QStringLiteral("hydrostatic_face_v1"));
    QCOMPARE(solverOptions.value("flux_admissibility_policy").toString(), QStringLiteral("draining_time_v1"));
    QCOMPARE(solverOptions.value("stage_state_policy").toString(), QStringLiteral("positivity_only_v1"));
    QCOMPARE(solverOptions.value("wave_speed_policy").toString(), QStringLiteral("characteristic_v1"));
    QVERIFY(!solverOptions.contains("wet_dry_deficit_policy"));
    QVERIFY(!config->value("output").toObject().contains("gauges"));
    options.patchEnabled = true;
    QString error;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("reference"));
}

void PreparedDomainTests::structuresProfileBuildsCompatibleOwnedOutputAndRejectsOtherGeometry()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    const auto prepared = PreparedDomain::load(fixture.path());
    QVERIFY(prepared);
    RunupScenarioOptions options;
    options.solverId = "coastal-structures-reference-cpu";
    options.applicationOwnedOutput = true;
    options.boundaryModel = "absorbing";
    options.waveEnabled = true; options.waveAmplitude = 0.2;
    options.waveCenterX = 125; options.waveCenterY = 225;
    options.waveSemiAxisX = 15; options.waveSemiAxisY = 20;
    QString error;
    const auto config = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(config.has_value(), qPrintable(error));
    ScenarioDocument document;
    QVERIFY2(document.setConfiguration(*config, &error), qPrintable(error));
    QCOMPARE(document.value("solver.id").toString(), QStringLiteral("coastal-structures-reference-cpu"));
    QCOMPARE(document.value("solver.version").toString(), QStringLiteral("1.0.0"));
    QVERIFY(document.value("solver.options").toObject().isEmpty());
    QCOMPARE(document.value("bathymetry.minimum_calculation_depth").toDouble(-1), 0.0);
    QCOMPARE(document.value("domain.boundary_model").toString(), QStringLiteral("absorbing"));
    QCOMPARE(document.value("domain.intermediate_boundary_model").toString(), QStringLiteral("absorbing"));
    QCOMPARE(document.value("domain.friction_model").toString(), QStringLiteral("none"));
    QVERIFY(!document.value("output.save_velocities").toBool(true));
    QVERIFY(!document.value("output.save_bathymetry").toBool(true));
    QVERIFY(document.value("output.run_package_storage").isUndefined());
    QVERIFY(document.value("coastal_patch").isUndefined());
    QCOMPARE(document.value("inputs").toArray().size(), 1);
    QCOMPARE(document.value("coastal_data.horizontal_crs").toString(), prepared->horizontalCrs);
    QCOMPARE(document.value("sources.0.parameters.amplitude_m").toDouble(), 0.2);
    auto invalid = options; invalid.applicationOwnedOutput = false;
    QVERIFY(!prepared->buildRunupConfiguration(invalid, &error));
    QVERIFY(error.contains("solver library"));
    invalid = options; invalid.patchEnabled = true;
    QVERIFY(!prepared->buildRunupConfiguration(invalid, &error));
    QVERIFY(error.contains("coastal patch"));
    invalid = options; invalid.dryDepth = 1e-7;
    QVERIFY(!prepared->buildRunupConfiguration(invalid, &error));
    invalid = options; invalid.hierarchyTimeStepping = "local";
    QVERIFY(!prepared->buildRunupConfiguration(invalid, &error));
    Fixture mesh;
    QVERIFY(mesh.create(true));
    const auto meshed = PreparedDomain::load(mesh.path());
    QVERIFY(meshed);
    QVERIFY(!meshed->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("mesh"));
    QVERIFY(!meshed->meshPath.isEmpty());
    Fixture nested;
    QVERIFY(nested.create()); QVERIFY(nested.makeHierarchy());
    const auto hierarchy = PreparedDomain::load(nested.path());
    QVERIFY(hierarchy && !hierarchy->levels.isEmpty());
    QVERIFY(!hierarchy->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("hierarchy"));
}

void PreparedDomainTests::referenceLargeGridRespectsShorelineHistoryBudget()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    auto prepared = PreparedDomain::load(fixture.path());
    QVERIFY(prepared);
    prepared->rows = 512;
    prepared->columns = 512;
    prepared->elevations.fill(-1.0, 512 * 512);
    RunupScenarioOptions options;
    options.solverId = "coastal-fv-reference-cpu";
    options.steps = 100;
    QString error;
    const auto config = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(config.has_value(), qPrintable(error));
    const qint64 interval = config->value("output").toObject().value("snapshot_interval_steps").toInteger();
    QCOMPARE(interval, qint64{4});
    const qint64 samples = 1 + options.steps / interval + (options.steps % interval != 0 ? 1 : 0);
    const qint64 faces = 512LL * 511 * 2;
    QVERIFY(samples * faces <= 16LL * 1024 * 1024);
    QCOMPARE(config->value("time").toObject().value("steps").toInt(), 100);
    QCOMPARE(config->value("time").toObject().value("step_seconds").toDouble(), options.stepSeconds);
    options.solverId = "coastal-legacy-fv-cpu";
    const auto legacy = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(legacy.has_value(), qPrintable(error));
    QCOMPARE(legacy->value("output").toObject().value("snapshot_interval_steps").toInt(), 1);
}

void PreparedDomainTests::patchChecksShapeAndOffshoreDepth()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    auto prepared = PreparedDomain::load(fixture.path());
    QVERIFY(prepared);
    RunupScenarioOptions options;
    options.patchEnabled = true;
    options.interfaceColumn = 4;
    QString error;
    const auto config = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(config.has_value(), qPrintable(error));
    const auto patch = config->value("coastal_patch").toObject();
    QCOMPARE(patch.value("local_time_ratio").toInt(), 2);
    QCOMPARE(config->value("resources").toObject().value("subgrids").toInt(), 2);
    QCOMPARE(config->value("resources").toObject().value("decomposition").toString(), QStringLiteral("coastal_vertical_patch_v1"));
    options.patchRatio = 3;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("divisible"));
    options.patchRatio = 2;
    options.interfaceColumn = 2;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    options.interfaceColumn = 4;
    prepared->elevations[2 * prepared->columns + 1] = 0.0;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("offshore"));
}

void PreparedDomainTests::waveUsesNativeSourceContractAndValidatesParameters()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    const auto prepared = PreparedDomain::load(fixture.path());
    QVERIFY(prepared);
    RunupScenarioOptions options;
    options.waveEnabled = true;
    options.waveCenterX = 125;
    options.waveCenterY = 225;
    options.waveSemiAxisX = 15;
    options.waveSemiAxisY = 20;
    QString error;
    const auto config = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(config.has_value(), qPrintable(error));
    const auto source = config->value("sources").toArray().at(0).toObject();
    QCOMPARE(source.value("model").toString(), QStringLiteral("raised_cosine_ellipse_v1"));
    QCOMPARE(source.value("parameters").toObject().size(), 6);
    QCOMPARE(source.value("parameters").toObject().value("center_y_m").toDouble(), 225.0);
    QCOMPARE(config->value("coastal_data").toObject().value("water_level_assumption").toString(),
        QStringLiteral("instantaneous_surface_displacement_v1"));
    options.waveAmplitude = 0;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    options.waveAmplitude = 0.1;
    options.waveSemiAxisX = -1;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    options.waveSemiAxisX = 15;
    options.waveRotationRadians = 4;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
}

void PreparedDomainTests::invalidRunOptionsFailClosed()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    const auto prepared = PreparedDomain::load(fixture.path());
    QVERIFY(prepared);
    RunupScenarioOptions options;
    options.solverId = "dg";
    QVERIFY(!prepared->buildRunupConfiguration(options));
    options = {};
    options.steps = 0;
    QVERIFY(!prepared->buildRunupConfiguration(options));
    options = {};
    options.stepSeconds = std::numeric_limits<double>::infinity();
    QVERIFY(!prepared->buildRunupConfiguration(options));
    options = {};
    options.maxCfl = 0.5;
    QVERIFY(!prepared->buildRunupConfiguration(options));
    options = {};
    options.boundaryModel = "guess";
    QVERIFY(!prepared->buildRunupConfiguration(options));
    options = {};
    options.sourceLicense.clear();
    QVERIFY(!prepared->buildRunupConfiguration(options));
}

void PreparedDomainTests::hierarchyDefinitionRejectsInvalidTrees()
{
    const QJsonObject child{{"id", "bay"}, {"parent", "root"}, {"row", 1}, {"column", 1},
        {"rows", 3}, {"columns", 4}, {"ratio", 2}};
    const QJsonObject grandchild{{"id", "port"}, {"parent", "bay"}, {"row", 1}, {"column", 1},
        {"rows", 2}, {"columns", 2}, {"ratio", 3}};
    const QJsonObject definition{{"schema_version", 1}, {"levels", QJsonArray{child, grandchild}},
        {"adaptation", QJsonObject{{"enabled", true}, {"target_size", 1.0}, {"max_passes", 64}}}};
    QString error;
    QVERIFY2(DomainPreparationSpec::validateDefinition(definition, 6, 8, &error), qPrintable(error));
    QVERIFY(DomainPreparationSpec::validateDefinition(definition));
    auto invalid = definition;
    invalid.insert("levels", QJsonArray{grandchild, child});
    QVERIFY(!DomainPreparationSpec::validateDefinition(invalid, 6, 8, &error));
    QVERIFY(error.contains("parent"));
    auto duplicate = child;
    duplicate.insert("id", "sibling");
    invalid.insert("levels", QJsonArray{child, duplicate});
    QVERIFY(!DomainPreparationSpec::validateDefinition(invalid, 6, 8, &error));
    QVERIFY(error.contains("overlap"));
    auto touching = child;
    touching.insert("rows", 5);
    invalid.insert("levels", QJsonArray{touching});
    QVERIFY(!DomainPreparationSpec::validateDefinition(invalid, 6, 8, &error));
    QVERIFY(error.contains("margin"));
    touching = child;
    touching.insert("ratio", 9);
    invalid.insert("levels", QJsonArray{touching});
    QVERIFY(!DomainPreparationSpec::validateDefinition(invalid, 6, 8, &error));
    touching = child;
    touching.insert("id", "Bay");
    invalid.insert("levels", QJsonArray{touching});
    QVERIFY(!DomainPreparationSpec::validateDefinition(invalid, 6, 8, &error));
    QVERIFY(error.contains("lowercase"));
    invalid = definition;
    invalid.insert("adaptation", QJsonObject{{"enabled", true}, {"max_passes", 65}});
    QVERIFY(!DomainPreparationSpec::validateDefinition(invalid, 6, 8, &error));
    invalid = definition;
    invalid.insert("unknown_policy", "silently ignored");
    QVERIFY(!DomainPreparationSpec::validateDefinition(invalid, 6, 8, &error));
}

void PreparedDomainTests::hierarchyRegistrationAndElevationAreVerified()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    QVERIFY(fixture.makeHierarchy());
    QString error;
    const auto prepared = PreparedDomain::load(fixture.path(), &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    QCOMPARE(prepared->schemaVersion, 2);
    QCOMPARE(prepared->levels.size(), 2);
    const auto& bay = prepared->levels.at(0);
    QCOMPARE(bay.id, QStringLiteral("bay"));
    QCOMPARE(bay.parentIndex, -1);
    QCOMPARE(bay.depth, 1);
    QCOMPARE(bay.rows, 6);
    QCOMPARE(bay.columns, 8);
    QCOMPARE(bay.xllCorner, 110.0);
    QCOMPARE(bay.yllCorner, 220.0);
    QCOMPARE(bay.cellSize, 5.0);
    QCOMPARE(bay.elevations.at(0), -11.0);
    QCOMPARE(bay.elevations.at(8), -11.0);
    QCOMPARE(prepared->levels.at(1).parentIndex, 0);
    QCOMPARE(prepared->levels.at(1).depth, 2);
    QCOMPARE(prepared->levels.at(1).yllCorner, 235.0);
    QCOMPARE(prepared->meshNodes.size(), 63);
    QCOMPARE(prepared->meshTriangles.size(), 96);
    QCOMPARE(prepared->meshNodes.at(0), QPointF(100, 200));
    QCOMPARE(prepared->meshTriangles.at(0).a, 0);
    QCOMPARE(prepared->meshTriangles.at(0).b, 1);
    QCOMPARE(prepared->meshTriangles.at(0).c, 9);
}

void PreparedDomainTests::hierarchyManifestChangesAreRejected()
{
    Fixture fixture;
    QVERIFY(fixture.create());
    QVERIFY(fixture.makeHierarchy());
    const auto original = fixture.manifest;
    auto hierarchy = original.value("hierarchy").toObject();
    auto levels = hierarchy.value("levels").toArray();
    auto bay = levels.at(0).toObject();
    auto grid = bay.value("grid").toObject();
    grid.insert("yllcorner", 225.0);
    bay.insert("grid", grid);
    levels[0] = bay;
    hierarchy.insert("levels", levels);
    fixture.manifest.insert("hierarchy", hierarchy);
    QVERIFY(fixture.save());
    QString error;
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY2(error.contains("registration"), qPrintable(error));
    fixture.manifest = original;
    QVERIFY(fixture.save());
    QFile child(fixture.directory.filePath("grid_bay.asc"));
    QVERIFY(child.open(QIODevice::ReadOnly));
    auto childBytes = child.readAll();
    child.close();
    childBytes.replace("-11 ", "-19 ");
    QVERIFY(writeBytes(child.fileName(), childBytes));
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY2(error.contains("SHA-256"), qPrintable(error));
    hierarchy = original.value("hierarchy").toObject();
    levels = hierarchy.value("levels").toArray();
    bay = levels.at(0).toObject();
    grid = bay.value("grid").toObject();
    grid.insert("sha256", sha256(childBytes));
    bay.insert("grid", grid);
    levels[0] = bay;
    hierarchy.insert("levels", levels);
    fixture.manifest.insert("hierarchy", hierarchy);
    QVERIFY(fixture.save());
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY2(error.contains("sampling"), qPrintable(error));
}

void PreparedDomainTests::preparedProfilesBindEveryInputAndRejectUnsupportedStates()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    QVERIFY(fixture.makeHierarchy());
    QString error;
    const auto prepared = PreparedDomain::load(fixture.path(), &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    RunupScenarioOptions options;
    options.solverId = "prepared-hierarchy-fv-cpu";
    const auto hierarchy = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(hierarchy.has_value(), qPrintable(error));
    QCOMPARE(hierarchy->value("product_scope").toString(), QStringLiteral("propagation_only"));
    QCOMPARE(hierarchy->value("solver").toObject().value("version").toString(), QStringLiteral("1"));
    QCOMPARE(hierarchy->value("resources").toObject().value("decomposition").toString(), QStringLiteral("none"));
    const auto inputs = hierarchy->value("inputs").toArray();
    QCOMPARE(inputs.size(), 5);
    QStringList roles;
    for (const auto& entry : inputs) {
        const auto asset = entry.toObject();
        roles.push_back(asset.value("role").toString());
        QVERIFY(QDir::isAbsolutePath(asset.value("path").toString()));
        QCOMPARE(asset.value("sha256").toString().size(), 64);
    }
    QCOMPARE(roles, QStringList({"bathymetry", "prepared_domain", "prepared_grid_bay", "prepared_grid_harbor", "prepared_mesh"}));
    options.solverId = "prepared-mesh-dg-cpu";
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    QVERIFY2(error.contains("fully wet"), qPrintable(error));
    options.stillWaterLevel = 3.0;
    const auto dg = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(dg.has_value(), qPrintable(error));
    QCOMPARE(dg->value("domain").toObject().value("shoreline_model").toString(), QStringLiteral("fixed"));
    QCOMPARE(dg->value("solver").toObject().value("options").toObject().value("still_water_level").toString(), QStringLiteral("3"));
    options.waveEnabled = true;
    options.waveAmplitude = -3.0;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    options.waveEnabled = false;
    options.patchEnabled = true;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("legacy strip"));
    options = {};
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("nested levels"));
}

void PreparedDomainTests::conformingMeshTopologyIsVerifiedAfterHash()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    QVERIFY(fixture.makeHierarchy());
    QFile file(fixture.directory.filePath("mesh.msh"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    auto bytes = file.readAll();
    file.close();
    QVERIFY(bytes.contains("29 2 2 5 5 1 2 10\n"));
    bytes.replace("29 2 2 5 5 1 2 10\n", "29 2 2 5 5 1 10 2\n");
    QVERIFY(writeBytes(file.fileName(), bytes));
    auto mesh = fixture.manifest.value("mesh").toObject();
    mesh.insert("sha256", sha256(bytes));
    mesh.insert("generator", "conforming_longest_edge_v1");
    fixture.manifest.insert("mesh", mesh);
    QVERIFY(fixture.save());
    QString error;
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY2(!error.contains("SHA-256"), qPrintable(error));
    QVERIFY2(!error.isEmpty(), "Invalid CCW topology must return a useful diagnostic.");
}

void PreparedDomainTests::v2RejectsAmbiguousAndInconsistentMetadata()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    QVERIFY(fixture.makeHierarchy());
    const auto original = fixture.manifest;
    QString error;
    auto bytes = QJsonDocument(original).toJson(QJsonDocument::Compact);
    QVERIFY(bytes.contains("\"schema_version\":2"));
    bytes.replace("\"schema_version\":2", "\"schema_version\":2,\"schema_versio\\u006e\":2");
    QVERIFY(writeBytes(fixture.path(), bytes));
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY2(error.contains("duplicate"), qPrintable(error));
    fixture.manifest.insert("ignored_extension", "different interpretation");
    QVERIFY(fixture.save());
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY(error.contains("unknown"));
    fixture.manifest = original;
    auto adaptation = original.value("adaptation").toObject();
    auto options = adaptation.value("options").toObject();
    options.remove("target_size");
    adaptation.insert("options", options);
    fixture.manifest.insert("adaptation", adaptation);
    QVERIFY(fixture.save());
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    fixture.manifest = original;
    adaptation = original.value("adaptation").toObject();
    auto stats = adaptation.value("stats").toObject();
    stats.insert("passes", 1);
    adaptation.insert("stats", stats);
    fixture.manifest.insert("adaptation", adaptation);
    QVERIFY(fixture.save());
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY2(error.contains("Disabled adaptation"), qPrintable(error));
    fixture.manifest = original;
    auto hierarchy = original.value("hierarchy").toObject();
    auto levels = hierarchy.value("levels").toArray();
    auto bay = levels.at(0).toObject();
    auto grid = bay.value("grid").toObject();
    grid.insert("xllcorner", 110.0 + 1e-10);
    bay.insert("grid", grid);
    levels[0] = bay;
    hierarchy.insert("levels", levels);
    fixture.manifest.insert("hierarchy", hierarchy);
    QVERIFY(fixture.save());
    QVERIFY(!PreparedDomain::load(fixture.path(), &error));
    QVERIFY2(error.contains("registration"), qPrintable(error));
}

void PreparedDomainTests::localHierarchyOptionsRoundTripWithoutChangingLegacyDefaults()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    QVERIFY(fixture.makeHierarchy());
    QString error;
    const auto prepared = PreparedDomain::load(fixture.path(), &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    RunupScenarioOptions options;
    options.solverId = "prepared-hierarchy-fv-cpu";
    const auto synchronous = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(synchronous.has_value(), qPrintable(error));
    QCOMPARE(synchronous->value("solver").toObject().value("options").toObject().value("time_stepping").toString(),
        QStringLiteral("synchronous"));
    options.hierarchyTimeStepping = "local";
    const auto local = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(local.has_value(), qPrintable(error));
    QCOMPARE(local->value("product_scope").toString(), QStringLiteral("propagation_only"));
    ScenarioDocument document;
    QVERIFY2(document.setConfiguration(*local, &error), qPrintable(error));
    const QString path = fixture.directory.filePath("local-hierarchy.json");
    QVERIFY2(document.save(path, &error), qPrintable(error));
    ScenarioDocument restored;
    QVERIFY2(restored.load(path, &error), qPrintable(error));
    QCOMPARE(restored.value("solver.options.time_stepping").toString(), QStringLiteral("local"));
    QCOMPARE(restored.value("inputs"), local->value("inputs"));
    QVERIFY(!restored.configuration().contains("coastal_patch"));
    options.hierarchyTimeStepping = "guess";
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("time stepping"));
    options.hierarchyTimeStepping = "local";
    options.solverId = "prepared-mesh-dg-cpu";
    options.stillWaterLevel = 3;
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("hierarchy FV"));
}

void PreparedDomainTests::adaptiveDgOptionsRoundTripAndAdmitLand()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    QVERIFY(fixture.makeHierarchy());
    QString error;
    const auto prepared = PreparedDomain::load(fixture.path(), &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    RunupScenarioOptions options;
    options.solverId = "prepared-adaptive-dg-cpu";
    options.maxCfl = 0.25;
    // This verified fixture contains positive land elevations; only the old P2
    // propagation profile is required to reject that initial shoreline.
    const auto fixed = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(fixed.has_value(), qPrintable(error));
    QCOMPARE(fixed->value("solver").toObject().value("options").toObject().value("adaptation").toString(), QStringLiteral("disabled"));
    options.dynamicAdaptation = true;
    options.dryDepth = 1e-7;
    options.adaptationIntervalSteps = 3;
    options.maximumRefinementLevels = 4;
    options.maximumElements = 12000;
    options.refineThreshold = 0.125;
    options.coarsenThreshold = 0.025;
    options.refineWetFront = false;
    const auto configuration = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(configuration.has_value(), qPrintable(error));
    QCOMPARE(configuration->value("product_scope").toString(), QStringLiteral("onshore_inundation"));
    QCOMPARE(configuration->value("domain").toObject().value("wet_dry_model").toString(), QStringLiteral("positivity_preserving_p1_v1"));
    QCOMPARE(configuration->value("domain").toObject().value("shoreline_model").toString(), QStringLiteral("moving_hydrostatic_reconstruction"));
    const auto coastal = configuration->value("coastal_data").toObject();
    QCOMPARE(coastal.value("horizontal_crs").toString(), prepared->horizontalCrs);
    QCOMPARE(coastal.value("vertical_datum").toString(), prepared->verticalDatum);
    QCOMPARE(coastal.value("still_water_level").toDouble(), options.stillWaterLevel);
    QCOMPARE(coastal.value("wet_min").toDouble(), options.dryDepth);
    QCOMPARE(coastal.value("h_min").toDouble(), options.dryDepth);
    QCOMPARE(configuration->value("bathymetry").toObject().value("minimum_calculation_depth").toDouble(), 0.0);
    const auto terrain = coastal.value("topobathymetry").toObject();
    const auto terrainAsset = terrain.value("asset").toObject();
    QCOMPARE(terrainAsset.value("role").toString(), QStringLiteral("topobathymetry"));
    QCOMPARE(terrainAsset.value("path").toString(), prepared->gridPath);
    QCOMPARE(terrainAsset.value("sha256").toString(), prepared->gridSha256);
    QCOMPARE(terrain.value("resolution_x").toDouble(), prepared->cellSize);
    QCOMPARE(terrain.value("resolution_y").toDouble(), prepared->cellSize);
    const auto inputs = configuration->value("inputs").toArray();
    QCOMPARE(inputs.at(0).toObject().value("role").toString(), QStringLiteral("bathymetry"));
    QCOMPARE(inputs.at(0).toObject().value("path"), terrainAsset.value("path"));
    QCOMPARE(inputs.at(0).toObject().value("sha256"), terrainAsset.value("sha256"));
    QCOMPARE(inputs.last().toObject(), terrainAsset);
    const auto solverOptions = configuration->value("solver").toObject().value("options").toObject();
    QCOMPARE(solverOptions.size(), 9);
    for (const auto& value : solverOptions) QVERIFY(value.isString());
    QCOMPARE(solverOptions.value("adaptation").toString(), QStringLiteral("dynamic"));
    QCOMPARE(solverOptions.value("adapt_interval_steps").toString(), QStringLiteral("3"));
    QCOMPARE(solverOptions.value("adapt_max_levels").toString(), QStringLiteral("4"));
    QCOMPARE(solverOptions.value("adapt_max_elements").toString(), QStringLiteral("12000"));
    QCOMPARE(solverOptions.value("adapt_wet_front").toString(), QStringLiteral("false"));
    QCOMPARE(solverOptions.value("dry_depth").toString().toDouble(), 1e-7);
    QCOMPARE(solverOptions.value("adapt_refine_threshold").toString().toDouble(), 0.125);
    QCOMPARE(solverOptions.value("adapt_coarsen_threshold").toString().toDouble(), 0.025);
    ScenarioDocument document;
    QVERIFY2(document.setConfiguration(*configuration, &error), qPrintable(error));
    const QString path = fixture.directory.filePath("adaptive-dg.json");
    QVERIFY2(document.save(path, &error), qPrintable(error));
    ScenarioDocument restored;
    QVERIFY2(restored.load(path, &error), qPrintable(error));
    QCOMPARE(restored.value("solver.options").toObject(), solverOptions);
    QCOMPARE(restored.value("inputs"), configuration->value("inputs"));
    QCOMPARE(restored.value("coastal_data").toObject(), coastal);
    options.waveEnabled = true;
    const auto waveConfiguration = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(waveConfiguration.has_value(), qPrintable(error));
    QCOMPARE(waveConfiguration->value("coastal_data").toObject().value("water_level_assumption").toString(),
        QStringLiteral("instantaneous_surface_displacement_v1"));
    options = {};
    options.solverId = "prepared-mesh-dg-cpu";
    QVERIFY(!prepared->buildRunupConfiguration(options, &error));
    QVERIFY(error.contains("fully wet"));
}

void PreparedDomainTests::adaptiveDgOptionsRejectInvalidBoundsAndUnsupportedProfiles()
{
    Fixture fixture;
    QVERIFY(fixture.create(true));
    QVERIFY(fixture.makeHierarchy());
    QString error;
    const auto prepared = PreparedDomain::load(fixture.path(), &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    RunupScenarioOptions valid;
    valid.solverId = "prepared-adaptive-dg-cpu";
    valid.maxCfl = 0.25;
    QVector<RunupScenarioOptions> rejected;
    auto invalid = valid; invalid.dryDepth = 1e-13; rejected.push_back(invalid);
    invalid = valid; invalid.dryDepth = 0.1; rejected.push_back(invalid);
    invalid = valid; invalid.dryDepth = std::numeric_limits<double>::quiet_NaN(); rejected.push_back(invalid);
    invalid = valid; invalid.adaptationIntervalSteps = 0; rejected.push_back(invalid);
    invalid = valid; invalid.adaptationIntervalSteps = 100001; rejected.push_back(invalid);
    invalid = valid; invalid.maximumRefinementLevels = -1; rejected.push_back(invalid);
    invalid = valid; invalid.maximumRefinementLevels = 7; rejected.push_back(invalid);
    invalid = valid; invalid.maximumElements = 1; rejected.push_back(invalid);
    invalid = valid; invalid.maximumElements = 20001; rejected.push_back(invalid);
    invalid = valid; invalid.maximumElements = 95; rejected.push_back(invalid);
    invalid = valid; invalid.refineThreshold = 0; rejected.push_back(invalid);
    invalid = valid; invalid.refineThreshold = 1e6 + 1; rejected.push_back(invalid);
    invalid = valid; invalid.coarsenThreshold = -1; rejected.push_back(invalid);
    invalid = valid; invalid.coarsenThreshold = valid.refineThreshold; rejected.push_back(invalid);
    invalid = valid; invalid.maxCfl = 0.26; rejected.push_back(invalid);
    invalid = valid; invalid.hierarchyTimeStepping = "local"; rejected.push_back(invalid);
    invalid = valid; invalid.solverId = "prepared-hierarchy-fv-cpu"; invalid.dynamicAdaptation = true; rejected.push_back(invalid);
    invalid = valid; invalid.solverId = "prepared-mesh-dg-cpu"; invalid.stillWaterLevel = 3; invalid.dryDepth = 1e-7; rejected.push_back(invalid);
    invalid = valid; invalid.solverId = "prepared-hierarchy-fv-cpu"; invalid.maximumElements = 1000; rejected.push_back(invalid);
    for (const auto& options : rejected) {
        QVERIFY(!prepared->buildRunupConfiguration(options, &error));
        QVERIFY(!error.isEmpty());
    }
    auto lower = valid;
    lower.dryDepth = 1e-12;
    lower.maximumRefinementLevels = 0;
    lower.coarsenThreshold = 0;
    QVERIFY2(prepared->buildRunupConfiguration(lower, &error).has_value(), qPrintable(error));
}

QTEST_GUILESS_MAIN(PreparedDomainTests)
#include "PreparedDomainTests.moc"
