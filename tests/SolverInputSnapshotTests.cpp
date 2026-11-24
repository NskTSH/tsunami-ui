#include "model/SolverInputSnapshot.h"
#include "solver/PreparedBuildingGeometry.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
nsktsh_solver_string_v1 View(const QByteArray& bytes)
{ return {bytes.constData(), static_cast<uint64_t>(bytes.size())}; }
bool Exact(const double* a, const double* b, std::size_t count)
{ return std::memcmp(a, b, count * sizeof(double)) == 0; }
QJsonObject Manifest(const QString& directory)
{ return QJsonDocument::fromJson(Read(QDir(directory).filePath("manifest.json"))).object(); }
bool SaveManifest(const QString& directory, const QJsonObject& manifest)
{ return Write(QDir(directory).filePath("manifest.json"), QJsonDocument(manifest).toJson(QJsonDocument::Compact)); }

struct Fixture {
    QByteArray rootId = QString::fromUtf8("корень").toUtf8(), childId = "bay", meshId = "irregular";
    std::vector<double> rootDepth{-0.0, 123.456, 4.000000000000001, 3.25, -2.5, 1e-200};
    std::vector<uint8_t> rootValid{1, 0, 1, 1, 1, 1};
    std::vector<double> childDepth{std::numeric_limits<double>::denorm_min(), -0.0, 2.25, 9.5};
    std::vector<uint8_t> childValid{1, 1, 0, 1};
    std::vector<double> xy{-0.0, 11.125, 0.7, 11.125, 1.1, 12.9, 0.1, 13.5};
    std::vector<double> bed{-0.0, 3.25, -4.5, 2.75};
    std::vector<uint64_t> triangles{0, 1, 2, 0, 2, 3};
    std::array<nsktsh_solver_grid_v1, 2> grids{};
    nsktsh_solver_mesh_v1 mesh{};
    nsktsh_solver_input_v1 input{};
    QJsonObject coordinates{{"georeferenced", true}, {"horizontal_crs", "EPSG:32654"},
        {"vertical_datum", "MSL"}, {"horizontal_units", "m"}, {"vertical_units", "m"}};
    QByteArray settings;
    Fixture()
    {
        settings = QJsonDocument(QJsonObject{{"coordinates", coordinates}, {"note", QString::fromUtf8("точные параметры")}}).toJson(QJsonDocument::Indented);
        for (auto& grid : grids) grid.struct_size = static_cast<uint32_t>(sizeof(grid));
        grids[0].id = View(rootId); grids[0].parent_index = -1; grids[0].rows = 2; grids[0].columns = 3;
        grids[0].xll_corner = -0.0; grids[0].yll_corner = 11.125; grids[0].spacing_x = 0.5; grids[0].spacing_y = 1.25;
        grids[0].depth = rootDepth.data(); grids[0].valid = rootValid.data(); grids[0].value_count = 6;
        grids[1].id = View(childId); grids[1].parent_index = 0; grids[1].rows = 2; grids[1].columns = 2;
        grids[1].xll_corner = 0.25; grids[1].yll_corner = 11.75; grids[1].spacing_x = 0.25; grids[1].spacing_y = 0.625;
        grids[1].depth = childDepth.data(); grids[1].valid = childValid.data(); grids[1].value_count = 4;
        mesh.struct_size = static_cast<uint32_t>(sizeof(mesh)); mesh.id = View(meshId); mesh.xy = xy.data();
        mesh.node_depth = bed.data(); mesh.node_count = 4; mesh.triangles = triangles.data(); mesh.triangle_count = 2;
        input.abi_version = NSKTSH_SOLVER_ABI_V1; input.struct_size = static_cast<uint32_t>(sizeof(input));
        input.grids = grids.data(); input.grid_count = grids.size(); input.meshes = &mesh; input.mesh_count = 1;
        input.settings_json = View(settings); input.step_seconds = 0.10000000000000002;
        input.steps = UINT64_C(9007199254740993); input.snapshot_interval_steps = std::numeric_limits<uint64_t>::max();
    }
};

struct FixtureV2 : Fixture {
    std::array<QByteArray, 2> pointIds{{"harbour-1", "off-centre.2"}};
    std::array<nsktsh_solver_gauge_point_v2, 2> points{};
    nsktsh_solver_input_v2 inputV2{};
    FixtureV2()
    {
        for (std::size_t index = 0; index < points.size(); ++index) {
            points[index].struct_size = static_cast<uint32_t>(sizeof(points[index]));
            points[index].id = View(pointIds[index]);
            points[index].x_m = index == 0 ? -0.0 : 0.5000000000000001;
            points[index].y_m = index == 0 ? 12.25 : 12.100000000000001;
        }
        inputV2.abi_version = NSKTSH_SOLVER_ABI_V2;
        inputV2.struct_size = static_cast<uint32_t>(sizeof(inputV2));
        inputV2.base = input;
        inputV2.gauges = {static_cast<uint32_t>(sizeof(inputV2.gauges)), NSKTSH_SOLVER_QUANTITY_ETA,
            points.data(), static_cast<uint64_t>(points.size()), std::numeric_limits<uint64_t>::max()};
        inputV2.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA) |
            NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_X) |
            NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_VELOCITY_Y);
        inputV2.native_output = {static_cast<uint32_t>(sizeof(inputV2.native_output)), 1,
            inputV2.raster_quantity_mask | NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_BED), 7};
        inputV2.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_GRID_HIERARCHY |
            NSKTSH_SOLVER_CAP_TRIANGLE_MESH | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION |
            NSKTSH_SOLVER_CAP_GAUGE_OUTPUT | NSKTSH_SOLVER_CAP_NATIVE_OUTPUT;
    }
};

struct FixtureV3 : FixtureV2 {
    std::array<QByteArray, 2> objectIds{{"building-one", "building-two"}};
    std::array<std::vector<double>, 2> footprints{{{2, 2, 3, 2, 3, 3, 2, 3}, {4, 4, 5, 4, 5, 5, 4, 5}}};
    std::array<nsktsh_solver_object_v3, 2> objects{};
    std::vector<uint32_t> owners = std::vector<uint32_t>(49, 0);
    std::array<nsktsh_solver_structure_face_v3, 8> faces{};
    QByteArray geometryHash;
    nsktsh_solver_input_v3 inputV3{};

    FixtureV3()
    {
        rootDepth.assign(49, 5); rootValid.assign(49, 1);
        auto& root = grids[0];
        root.rows = root.columns = 7; root.value_count = 49;
        root.xll_corner = root.yll_corner = 0; root.spacing_x = root.spacing_y = 1;
        root.depth = rootDepth.data(); root.valid = rootValid.data();
        inputV2.base.grids = grids.data(); inputV2.base.grid_count = 1;
        inputV2.base.meshes = nullptr; inputV2.base.mesh_count = 0;
        inputV2.native_output = {static_cast<uint32_t>(sizeof(inputV2.native_output)), 0, 0, 0};
        inputV2.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
        inputV2.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT |
            NSKTSH_SOLVER_CAP_CANCELLATION | NSKTSH_SOLVER_CAP_GAUGE_OUTPUT;
        inputV3.abi_version = NSKTSH_SOLVER_ABI_V3; inputV3.struct_size = static_cast<uint32_t>(sizeof(inputV3));
        inputV3.base = inputV2;
        for (std::size_t objectIndex = 0; objectIndex < objects.size(); ++objectIndex) {
            auto& object = objects[objectIndex];
            object.struct_size = static_cast<uint32_t>(sizeof(object)); object.id = View(objectIds[objectIndex]);
            object.footprint_xy = footprints[objectIndex].data(); object.vertex_count = 4;
            object.base_elevation = -0.0; object.top_elevation = objectIndex == 0 ? 3.25 : 4.5;
            object.reference_x = object.reference_y = objectIndex == 0 ? 2.5 : 4.5;
            object.reference_z = objectIndex == 0 ? -0.0 : 1e-200;
            const uint64_t cell = objectIndex == 0 ? 30 : 18;
            owners[static_cast<std::size_t>(cell)] = static_cast<uint32_t>(objectIndex + 1);
            const std::array<uint64_t, 4> adjacent{cell - 1, cell + 1, cell - 7, cell + 7};
            const std::array<double, 4> nx{-1, 1, 0, 0}, ny{0, 0, 1, -1};
            for (std::size_t side = 0; side < 4; ++side) {
                auto& face = faces[objectIndex * 4 + side];
                face.struct_size = static_cast<uint32_t>(sizeof(face)); face.object_index = static_cast<uint32_t>(objectIndex);
                face.solid_cell = cell; face.fluid_cell = adjacent[side]; face.normal_x = nx[side]; face.normal_y = ny[side];
                face.center_x = object.reference_x + nx[side] / 2; face.center_y = object.reference_y + ny[side] / 2;
                face.length = 1; face.bottom_elevation = -0.0;
            }
        }
        auto& structures = inputV3.structures;
        structures.struct_size = static_cast<uint32_t>(sizeof(structures)); structures.method = NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1;
        structures.objects = objects.data(); structures.object_count = objects.size(); structures.cell_owners = owners.data();
        structures.cell_owner_count = owners.size(); structures.faces = faces.data(); structures.face_count = faces.size();
        structures.sample_interval_steps = std::numeric_limits<uint64_t>::max();
        refreshHash();
    }

    void refreshHash()
    {
        geometryHash = SolverStructuresGeometrySha256(inputV3.base.base.grids[0], inputV3.structures,
            coordinates.value("horizontal_crs").toString(), coordinates.value("vertical_datum").toString()).toLatin1();
        inputV3.structures.geometry_sha256 = View(geometryHash);
    }
};

bool Rebind(const QString& directory, QJsonObject& record, const QByteArray& bytes)
{
    if (!Write(QDir(directory).filePath(record.value("path").toString()), bytes)) return false;
    record.insert("sha256", Hash(bytes));
    return true;
}
} // namespace

class SolverInputSnapshotTests : public QObject
{
    Q_OBJECT
private slots:
    void roundTripRetainsEveryNumericBitAndCounter();
    void knownGeographicCoordinatesRejectWriteAndFreshHashLoad();
    void loadedSnapshotOutlivesSourcesAndOriginalOwners();
    void malformedContentIsRejected_data();
    void malformedContentIsRejected();
    void invalidInputDoesNotPublish_data();
    void invalidInputDoesNotPublish();
    void cancellationPreservesCallerAndDestination();
    void existingDirectoryIsNeverOverwritten();
    void byteBudgetRejectsWithoutPublishing();
    void v2RoundTripOwnsExactTypedPorts();
    void v2WithoutOptionalPortsKeepsItsNegotiatedAbi();
    void v2NativeRequestCanUseProviderGeneratedGeometry();
    void malformedV2PortsAreRejected_data();
    void malformedV2PortsAreRejected();
    void invalidV2InputDoesNotPublish_data();
    void invalidV2InputDoesNotPublish();
    void v2BudgetCancellationAndExistingDestinationAreTransactional();
    void v3RoundTripOwnsStructuresAndUnchangedNestedInputs();
    void v3DisabledPortAndHighOffsetFootprintsRoundTrip();
    void invalidV3InputDoesNotPublish_data();
    void invalidV3InputDoesNotPublish();
    void malformedV3StructuresAreRejected_data();
    void malformedV3StructuresAreRejected();
    void v3BudgetCancellationAndExistingDestinationAreTransactional();
};


void SolverInputSnapshotTests::knownGeographicCoordinatesRejectWriteAndFreshHashLoad()
{
    QTemporaryDir root;
    Fixture source;
    source.coordinates.insert("horizontal_crs", "ORG:Survey Cartesian metres v1");
    source.settings = QJsonDocument(QJsonObject{{"coordinates", source.coordinates}}).toJson();
    source.input.settings_json = View(source.settings);
    QString error;
    const auto directory = root.filePath("owned-snapshot");
    QVERIFY2(SolverInputSnapshot::write(directory, source.input, source.coordinates, &error), qPrintable(error));
    QVERIFY2(SolverInputSnapshot::load(directory, &error), qPrintable(error));
    source.coordinates.insert("horizontal_crs", "https://www.opengis.net/def/crs/EPSG/0/4326");
    source.settings = QJsonDocument(QJsonObject{{"coordinates", source.coordinates}}).toJson();
    source.input.settings_json = View(source.settings);
    const auto refused = root.filePath("refused");
    QVERIFY(!SolverInputSnapshot::write(refused, source.input, source.coordinates, &error));
    QVERIFY(error.contains("coordinates"));
    QVERIFY(!QFileInfo::exists(refused));
    auto manifest = Manifest(directory);
    manifest.insert("coordinates", source.coordinates);
    auto settings = manifest.value("settings").toObject();
    settings.insert("size_bytes", QString::number(source.settings.size()));
    settings.insert("shape", QJsonArray{QString::number(source.settings.size())});
    settings.insert("sha256", Hash(source.settings));
    manifest.insert("settings", settings);
    QVERIFY(Write(QDir(directory).filePath("settings.json"), source.settings));
    QVERIFY(SaveManifest(directory, manifest));
    QCOMPARE(Manifest(directory).value("settings").toObject().value("sha256").toString(), Hash(Read(QDir(directory).filePath("settings.json"))));
    QVERIFY(!SolverInputSnapshot::load(directory, &error));
    QVERIFY2(error.contains("coordinates"), qPrintable(error)); // All settings bytes/hash were freshly rebound.
}

void SolverInputSnapshotTests::roundTripRetainsEveryNumericBitAndCounter()
{
    QTemporaryDir root;
    const QString directory = root.filePath(QString::fromUtf8("снимок"));
    Fixture source;
    QString error;
    QVERIFY2(SolverInputSnapshot::write(directory, source.input, source.coordinates, &error), qPrintable(error));
    const auto restored = SolverInputSnapshot::load(directory, &error);
    QVERIFY2(restored, qPrintable(error));
    QVERIFY(!restored->abiV2());
    const auto& value = restored->abi();
    QCOMPARE(value.grid_count, uint64_t{2}); QCOMPARE(value.mesh_count, uint64_t{1});
    QCOMPARE(value.steps, source.input.steps); QCOMPARE(value.snapshot_interval_steps, source.input.snapshot_interval_steps);
    QCOMPARE(std::bit_cast<quint64>(value.step_seconds), std::bit_cast<quint64>(source.input.step_seconds));
    QCOMPARE(QByteArray(value.settings_json.data, static_cast<qsizetype>(value.settings_json.size)), source.settings);
    QCOMPARE(restored->coordinates(), source.coordinates);
    for (uint64_t index = 0; index < value.grid_count; ++index) {
        const auto& actual = value.grids[index]; const auto& expected = source.grids[static_cast<std::size_t>(index)];
        QCOMPARE(actual.rows, expected.rows); QCOMPARE(actual.columns, expected.columns); QCOMPARE(actual.parent_index, expected.parent_index);
        QCOMPARE(QByteArray(actual.id.data, static_cast<qsizetype>(actual.id.size)), QByteArray(expected.id.data, static_cast<qsizetype>(expected.id.size)));
        QCOMPARE(std::bit_cast<quint64>(actual.xll_corner), std::bit_cast<quint64>(expected.xll_corner));
        QCOMPARE(std::bit_cast<quint64>(actual.yll_corner), std::bit_cast<quint64>(expected.yll_corner));
        QCOMPARE(std::bit_cast<quint64>(actual.spacing_x), std::bit_cast<quint64>(expected.spacing_x));
        QCOMPARE(std::bit_cast<quint64>(actual.spacing_y), std::bit_cast<quint64>(expected.spacing_y));
        QVERIFY(Exact(actual.depth, expected.depth, static_cast<std::size_t>(actual.value_count)));
        QCOMPARE(std::memcmp(actual.valid, expected.valid, static_cast<std::size_t>(actual.value_count)), 0);
    }
    const auto& mesh = value.meshes[0];
    QCOMPARE(mesh.node_count, source.mesh.node_count); QCOMPARE(mesh.triangle_count, source.mesh.triangle_count);
    QVERIFY(Exact(mesh.xy, source.xy.data(), source.xy.size())); QVERIFY(Exact(mesh.node_depth, source.bed.data(), source.bed.size()));
    QCOMPARE(std::memcmp(mesh.triangles, source.triangles.data(), source.triangles.size() * sizeof(uint64_t)), 0);
    const auto manifest = restored->manifest();
    QCOMPARE(manifest.value("time").toObject().value("steps").toString(), QStringLiteral("9007199254740993"));
    QCOMPARE(manifest.value("time").toObject().value("snapshot_interval_steps").toString(), QStringLiteral("18446744073709551615"));
    QCOMPARE(Read(QDir(directory).filePath("mesh-000000-triangles.bin")).mid(8, 8), QByteArray::fromHex("0100000000000000"));
    QCOMPARE(restored->manifestSha256(), Hash(Read(QDir(directory).filePath("manifest.json"))));
    QJsonObject admitted;
    QVERIFY2(SolverInputSnapshot::verify(directory, admitted, &error), qPrintable(error));
    QCOMPARE(admitted, manifest);
}

void SolverInputSnapshotTests::loadedSnapshotOutlivesSourcesAndOriginalOwners()
{
    QTemporaryDir root;
    const QString directory = root.filePath("prepared-input"), original = root.filePath("original-values.bin");
    QString error;
    {
        Fixture source;
        QByteArray bytes(static_cast<qsizetype>(source.rootDepth.size() * sizeof(double)), Qt::Uninitialized);
        for (std::size_t index = 0; index < source.rootDepth.size(); ++index)
            qToLittleEndian<quint64>(std::bit_cast<quint64>(source.rootDepth[index]), bytes.data() + index * sizeof(double));
        QVERIFY(Write(original, bytes));
        QVERIFY2(SolverInputSnapshot::write(directory, source.input, source.coordinates, &error), qPrintable(error));
        std::fill(source.rootDepth.begin(), source.rootDepth.end(), 999.0);
    }
    QVERIFY(QFile::remove(original));
    const auto restored = SolverInputSnapshot::load(directory, &error);
    QVERIFY2(restored, qPrintable(error));
    const QString resolved = QFileInfo(directory).canonicalFilePath();
    QVERIFY(!resolved.isEmpty() && resolved.startsWith(QFileInfo(root.path()).canonicalFilePath() + '/'));
    QVERIFY(QDir(resolved).removeRecursively()); // This loaded owner holds no file handles or borrowed arrays.
    QCOMPARE(restored->abi().grids[0].rows, uint64_t{2}); QCOMPARE(restored->abi().grids[0].columns, uint64_t{3});
    QCOMPARE(std::bit_cast<quint64>(restored->abi().grids[0].depth[0]), std::bit_cast<quint64>(-0.0));
    QCOMPARE(restored->abi().grids[0].depth[2], 4.000000000000001); QCOMPARE(restored->abi().grids[0].valid[1], uint8_t{0});
    QCOMPARE(restored->abi().meshes[0].xy[4], 1.1); QCOMPARE(restored->abi().meshes[0].triangles[5], uint64_t{3});
}

void SolverInputSnapshotTests::malformedContentIsRejected_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto* mutation : {"sha", "nan", "mask", "index", "duplicate-index", "truncated", "extra-bytes", "unlisted", "future-version",
        "dtype", "shape", "unsafe-path", "huge-shape", "parent-cycle", "duplicate-id", "decimal-leading-zero", "json-double-counter",
        "non-finite-registration", "settings-utf8", "coordinates", "unknown-field", "counter-overflow", "manifest-utf8"}) QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void SolverInputSnapshotTests::malformedContentIsRejected()
{
    QFETCH(QString, mutation);
    QTemporaryDir root;
    const QString directory = root.filePath("prepared-input");
    Fixture source;
    QString error;
    QVERIFY2(SolverInputSnapshot::write(directory, source.input, source.coordinates, &error), qPrintable(error));
    auto manifest = Manifest(directory);
    auto grids = manifest.value("grids").toArray(); auto grid = grids[0].toObject(); auto depth = grid.value("depth").toObject();
    auto meshes = manifest.value("meshes").toArray(); auto mesh = meshes[0].toObject();
    QByteArray bytes = Read(QDir(directory).filePath(depth.value("path").toString()));
    if (mutation == "sha") { bytes[8] = static_cast<char>(bytes[8] ^ 1); QVERIFY(Write(QDir(directory).filePath(depth.value("path").toString()), bytes)); }
    else if (mutation == "nan") {
        qToLittleEndian<quint64>(UINT64_C(0x7ff8000000000001), bytes.data()); QVERIFY(Rebind(directory, depth, bytes)); grid.insert("depth", depth);
    } else if (mutation == "mask") {
        auto record = grid.value("valid").toObject(); auto mask = Read(QDir(directory).filePath(record.value("path").toString())); mask[0] = 2;
        QVERIFY(Rebind(directory, record, mask)); grid.insert("valid", record);
    } else if (mutation == "index" || mutation == "duplicate-index") {
        auto record = mesh.value("triangles").toObject(); auto indices = Read(QDir(directory).filePath(record.value("path").toString()));
        qToLittleEndian<quint64>(mutation == "index" ? std::numeric_limits<quint64>::max() : 1, indices.data());
        QVERIFY(Rebind(directory, record, indices)); mesh.insert("triangles", record);
    } else if (mutation == "truncated" || mutation == "extra-bytes") {
        if (mutation == "truncated") bytes.chop(1); else bytes.append('x');
        QVERIFY(Write(QDir(directory).filePath(depth.value("path").toString()), bytes));
    } else if (mutation == "unlisted") QVERIFY(Write(QDir(directory).filePath("unlisted.bin"), "x"));
    else if (mutation == "future-version") manifest.insert("schema_version", 2);
    else if (mutation == "dtype") { depth.insert("dtype", "float32-le"); grid.insert("depth", depth); }
    else if (mutation == "shape") { depth.insert("shape", QJsonArray{"3", "2"}); grid.insert("depth", depth); }
    else if (mutation == "unsafe-path") { depth.insert("path", "../outside.bin"); grid.insert("depth", depth); }
    else if (mutation == "huge-shape") { grid.insert("rows", "2147483647"); grid.insert("columns", "2147483647"); }
    else if (mutation == "parent-cycle") { auto child = grids[1].toObject(); child.insert("parent_index", 1); grids[1] = child; }
    else if (mutation == "duplicate-id") { auto child = grids[1].toObject(); child.insert("id", grid.value("id")); grids[1] = child; }
    else if (mutation == "decimal-leading-zero") grid.insert("rows", "02");
    else if (mutation == "json-double-counter") { auto time = manifest.value("time").toObject(); time.insert("steps", 7); manifest.insert("time", time); }
    else if (mutation == "counter-overflow") { auto time = manifest.value("time").toObject(); time.insert("steps", "18446744073709551616"); manifest.insert("time", time); }
    else if (mutation == "non-finite-registration") { auto registration = grid.value("registration").toObject(); registration.insert("xll_corner_f64le", "000000000000f07f"); grid.insert("registration", registration); }
    else if (mutation == "settings-utf8") {
        auto record = manifest.value("settings").toObject(); auto settings = Read(QDir(directory).filePath("settings.json")); settings[0] = static_cast<char>(0xff);
        QVERIFY(Rebind(directory, record, settings)); manifest.insert("settings", record);
    } else if (mutation == "coordinates") { auto coordinates = manifest.value("coordinates").toObject(); coordinates.insert("horizontal_units", "km"); manifest.insert("coordinates", coordinates); }
    else if (mutation == "unknown-field") manifest.insert("unknown", true);
    grids[0] = grid; meshes[0] = mesh; manifest.insert("grids", grids); manifest.insert("meshes", meshes);
    QVERIFY(SaveManifest(directory, manifest));
    if (mutation == "manifest-utf8") {
        auto invalid = Read(QDir(directory).filePath("manifest.json")); invalid[0] = static_cast<char>(0xff);
        QVERIFY(Write(QDir(directory).filePath("manifest.json"), invalid));
    }
    QJsonObject unchanged{{"sentinel", true}};
    QVERIFY(!SolverInputSnapshot::verify(directory, unchanged, &error)); QVERIFY2(!error.isEmpty(), qPrintable(error));
    QCOMPARE(unchanged, QJsonObject({{"sentinel", true}}));
    QVERIFY(!SolverInputSnapshot::load(directory, &error));
}

void SolverInputSnapshotTests::invalidInputDoesNotPublish_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto* mutation : {"abi", "struct", "zero-steps", "negative-step", "mask", "nan", "parent", "shape", "index", "id-utf8", "coordinates"})
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void SolverInputSnapshotTests::invalidInputDoesNotPublish()
{
    QFETCH(QString, mutation);
    QTemporaryDir root;
    const QString directory = root.filePath("prepared-input");
    Fixture source;
    if (mutation == "abi") source.input.abi_version = 2;
    else if (mutation == "struct") source.input.struct_size = 0;
    else if (mutation == "zero-steps") source.input.steps = 0;
    else if (mutation == "negative-step") source.input.step_seconds = -0.0;
    else if (mutation == "mask") source.rootValid[0] = 2;
    else if (mutation == "nan") source.rootDepth[0] = std::numeric_limits<double>::infinity();
    else if (mutation == "parent") source.grids[1].parent_index = 1;
    else if (mutation == "shape") source.grids[0].rows = std::numeric_limits<uint64_t>::max();
    else if (mutation == "index") source.triangles[0] = std::numeric_limits<uint64_t>::max();
    else if (mutation == "id-utf8") { source.rootId = QByteArray(1, static_cast<char>(0xff)); source.grids[0].id = View(source.rootId); }
    else if (mutation == "coordinates") source.coordinates.insert("vertical_units", "feet");
    QString error;
    QVERIFY(!SolverInputSnapshot::write(directory, source.input, source.coordinates, &error));
    QVERIFY2(!error.isEmpty(), qPrintable(error)); QVERIFY(!QFileInfo::exists(directory));
    QCOMPARE(QDir(root.path()).entryList({".solver-input-*"}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).size(), qsizetype{0});
}

void SolverInputSnapshotTests::cancellationPreservesCallerAndDestination()
{
    QTemporaryDir root;
    Fixture source;
    const QString cancelledPath = root.filePath("cancelled"), validPath = root.filePath("valid");
    bool cancelled = false;
    LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) { if (progress.phase == "prepared_snapshot_write") cancelled = true; }};
    QString error;
    QVERIFY(!SolverInputSnapshot::write(cancelledPath, source.input, source.coordinates, &error, control));
    QVERIFY(!QFileInfo::exists(cancelledPath));
    QCOMPARE(QDir(root.path()).entryList({".solver-input-*"}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).size(), qsizetype{0});
    QVERIFY(SolverInputSnapshot::write(validPath, source.input, source.coordinates, &error));
    const QByteArray before = Read(QDir(validPath).filePath("manifest.json"));
    cancelled = false;
    control.progress = [&](const LoadProgress& progress) { if (progress.phase == "prepared_snapshot_read") cancelled = true; };
    QJsonObject manifest{{"kept", true}};
    QVERIFY(!SolverInputSnapshot::verify(validPath, manifest, &error, control)); QCOMPARE(manifest, QJsonObject({{"kept", true}}));
    QCOMPARE(Read(QDir(validPath).filePath("manifest.json")), before);
}

void SolverInputSnapshotTests::existingDirectoryIsNeverOverwritten()
{
    QTemporaryDir root;
    const QString directory = root.filePath("existing");
    QVERIFY(QDir().mkpath(directory)); QVERIFY(Write(QDir(directory).filePath("manifest.json"), "existing bytes"));
    Fixture source;
    QString error;
    QVERIFY(!SolverInputSnapshot::write(directory, source.input, source.coordinates, &error));
    QCOMPARE(Read(QDir(directory).filePath("manifest.json")), QByteArray("existing bytes"));
    QCOMPARE(QDir(directory).entryList(QDir::Files).size(), qsizetype{1});
}

void SolverInputSnapshotTests::byteBudgetRejectsWithoutPublishing()
{
    QTemporaryDir root;
    const QString valid = root.filePath("valid"), rejected = root.filePath("rejected");
    Fixture source;
    QString error;
    QVERIFY(!SolverInputSnapshot::write(rejected, source.input, source.coordinates, &error, {}, 32)); QVERIFY(!QFileInfo::exists(rejected));
    QVERIFY(SolverInputSnapshot::write(valid, source.input, source.coordinates, &error));
    QJsonObject manifest{{"unchanged", 1}};
    QVERIFY(!SolverInputSnapshot::verify(valid, manifest, &error, {}, 32)); QCOMPARE(manifest, QJsonObject({{"unchanged", 1}}));
}

void SolverInputSnapshotTests::v2RoundTripOwnsExactTypedPorts()
{
    QTemporaryDir root;
    const QString directory = root.filePath("prepared-v2");
    QString error;
    QJsonObject expectedCoordinates;
    std::array<quint64, 4> pointBits{};
    {
        FixtureV2 source;
        expectedCoordinates = source.coordinates;
        for (std::size_t index = 0; index < source.points.size(); ++index) {
            pointBits[index * 2] = std::bit_cast<quint64>(source.points[index].x_m);
            pointBits[index * 2 + 1] = std::bit_cast<quint64>(source.points[index].y_m);
        }
        QVERIFY2(SolverInputSnapshot::writeV2(directory, source.inputV2, source.coordinates, &error), qPrintable(error));
        source.pointIds[0] = "mutated-owner";
        source.points[0].x_m = 1234;
        std::fill(source.rootDepth.begin(), source.rootDepth.end(), 999);
    }
    const auto restored = SolverInputSnapshot::load(directory, &error);
    QVERIFY2(restored, qPrintable(error));
    const auto* value = restored->abiV2();
    QVERIFY(value);
    QCOMPARE(value->abi_version, NSKTSH_SOLVER_ABI_V2);
    QCOMPARE(value->base.abi_version, NSKTSH_SOLVER_ABI_V1);
    QCOMPARE(value->base.grids, restored->abi().grids);
    QCOMPARE(value->base.steps, UINT64_C(9007199254740993));
    QCOMPARE(value->base.snapshot_interval_steps, std::numeric_limits<uint64_t>::max());
    QCOMPARE(value->gauges.point_count, uint64_t{2});
    QCOMPARE(value->gauges.sample_interval_steps, std::numeric_limits<uint64_t>::max());
    QCOMPARE(value->native_output.allow_dynamic_mesh, uint32_t{1});
    QCOMPARE(value->native_output.basis_mask, uint64_t{7});
    QCOMPARE(value->raster_quantity_mask, uint64_t{97});
    QCOMPARE(value->native_output.quantity_mask, uint64_t{113});
    QCOMPARE(value->required_capabilities, uint64_t{127});
    QCOMPARE(restored->coordinates(), expectedCoordinates);
    for (std::size_t index = 0; index < 2; ++index) {
        const auto& point = value->gauges.points[index];
        QCOMPARE(point.struct_size, static_cast<uint32_t>(sizeof(point)));
        QCOMPARE(point.reserved, uint32_t{0});
        QCOMPARE(std::bit_cast<quint64>(point.x_m), pointBits[index * 2]);
        QCOMPARE(std::bit_cast<quint64>(point.y_m), pointBits[index * 2 + 1]);
    }
    QCOMPARE(QByteArray(value->gauges.points[0].id.data, static_cast<qsizetype>(value->gauges.points[0].id.size)), QByteArray("harbour-1"));
    const auto manifest = restored->manifest();
    QCOMPARE(manifest.value("schema_version"), QJsonValue(2));
    QCOMPARE(manifest.value("abi_version"), QJsonValue(2));
    const auto ports = manifest.value("ports").toObject();
    QCOMPARE(ports.value("gauges").toObject().value("sample_interval_steps").toString(), QStringLiteral("18446744073709551615"));
    QCOMPARE(ports.value("raster_quantity_mask").toString(), QStringLiteral("97"));
    QCOMPARE(ports.value("required_capabilities").toString(), QStringLiteral("127"));
    QCOMPARE(ports.value("gauges").toObject().value("points").toArray()[0].toObject().value("x_m_f64le").toString(), QStringLiteral("0000000000000080"));
    QJsonObject verified;
    QVERIFY2(SolverInputSnapshot::verify(directory, verified, &error), qPrintable(error));
    QCOMPARE(verified, manifest);
    const QString resolved = QFileInfo(directory).canonicalFilePath();
    QVERIFY(!resolved.isEmpty() && resolved.startsWith(QFileInfo(root.path()).canonicalFilePath() + '/'));
    QVERIFY(QDir(resolved).removeRecursively());
    QCOMPARE(value->base.grids[0].depth[1], 123.456);
    QCOMPARE(QByteArray(value->gauges.points[1].id.data, static_cast<qsizetype>(value->gauges.points[1].id.size)), QByteArray("off-centre.2"));
}

void SolverInputSnapshotTests::v2WithoutOptionalPortsKeepsItsNegotiatedAbi()
{
    QTemporaryDir root;
    FixtureV2 source;
    source.inputV2.gauges.points = nullptr;
    source.inputV2.gauges.point_count = 0;
    source.inputV2.gauges.sample_interval_steps = 0;
    source.inputV2.native_output = {static_cast<uint32_t>(sizeof(source.inputV2.native_output)), 0, 0, 0};
    source.inputV2.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
    source.inputV2.required_capabilities &= ~(NSKTSH_SOLVER_CAP_GAUGE_OUTPUT | NSKTSH_SOLVER_CAP_NATIVE_OUTPUT);
    QString error;
    QVERIFY2(SolverInputSnapshot::writeV2(root.filePath("no-optional-ports"), source.inputV2, source.coordinates, &error), qPrintable(error));
    const auto restored = SolverInputSnapshot::load(root.filePath("no-optional-ports"), &error);
    QVERIFY2(restored && restored->abiV2(), qPrintable(error));
    QVERIFY(!restored->abiV2()->gauges.points);
    QCOMPARE(restored->abiV2()->gauges.sample_interval_steps, uint64_t{0});
    QCOMPARE(restored->abiV2()->native_output.quantity_mask, uint64_t{0});
}

void SolverInputSnapshotTests::v2NativeRequestCanUseProviderGeneratedGeometry()
{
    QTemporaryDir root;
    FixtureV2 source;
    source.inputV2.base.mesh_count = 0;
    source.inputV2.base.meshes = nullptr;
    source.inputV2.required_capabilities &= ~NSKTSH_SOLVER_CAP_TRIANGLE_MESH;
    source.inputV2.required_capabilities |= NSKTSH_SOLVER_CAP_DYNAMIC_MESH;
    source.pointIds[0] = QByteArray(256, 'a');
    source.points[0].id = View(source.pointIds[0]);
    QString error;
    const QString directory = root.filePath("provider-geometry");
    QVERIFY2(SolverInputSnapshot::writeV2(directory, source.inputV2, source.coordinates, &error), qPrintable(error));
    const auto restored = SolverInputSnapshot::load(directory, &error);
    QVERIFY2(restored && restored->abiV2(), qPrintable(error));
    QCOMPARE(restored->abiV2()->base.mesh_count, uint64_t{0});
    QCOMPARE(restored->abiV2()->gauges.points[0].id.size, uint64_t{256});
    QVERIFY(restored->abiV2()->native_output.quantity_mask != 0);
    QVERIFY((restored->abiV2()->required_capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) != 0);
    QVERIFY((restored->abiV2()->required_capabilities & NSKTSH_SOLVER_CAP_TRIANGLE_MESH) == 0);
}

void SolverInputSnapshotTests::malformedV2PortsAreRejected_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto* mutation : {"schema", "abi", "missing-ports", "unknown-ports", "point-count-double", "huge-point-count",
            "point-count-mismatch", "point-count-leading-zero", "point-array-type", "gauge-quantity", "zero-cadence",
            "cadence-overflow", "duplicate-id", "invalid-id", "non-finite-point", "point-double", "unknown-point-field",
            "unknown-raster-mask", "native-missing-raster", "unknown-basis", "missing-capability", "unknown-capability",
            "dynamic-type", "disabled-native-basis", "required-dynamic-without-permission"})
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void SolverInputSnapshotTests::malformedV2PortsAreRejected()
{
    QFETCH(QString, mutation);
    QTemporaryDir root;
    const QString directory = root.filePath("v2-mutated");
    FixtureV2 source;
    QString error;
    QVERIFY2(SolverInputSnapshot::writeV2(directory, source.inputV2, source.coordinates, &error), qPrintable(error));
    auto manifest = Manifest(directory);
    auto ports = manifest.value("ports").toObject();
    auto gauges = ports.value("gauges").toObject();
    auto native = ports.value("native_output").toObject();
    auto points = gauges.value("points").toArray();
    auto point = points[0].toObject();
    if (mutation == "schema") manifest.insert("schema_version", 3);
    else if (mutation == "abi") manifest.insert("abi_version", 1);
    else if (mutation == "unknown-ports") ports.insert("unknown", true);
    else if (mutation == "point-count-double") gauges.insert("point_count", 2);
    else if (mutation == "huge-point-count") gauges.insert("point_count", "18446744073709551615");
    else if (mutation == "point-count-mismatch") gauges.insert("point_count", "1024");
    else if (mutation == "point-count-leading-zero") gauges.insert("point_count", "02");
    else if (mutation == "gauge-quantity") gauges.insert("quantity", 2);
    else if (mutation == "zero-cadence") gauges.insert("sample_interval_steps", "0");
    else if (mutation == "cadence-overflow") gauges.insert("sample_interval_steps", "18446744073709551616");
    else if (mutation == "duplicate-id") { auto second = points[1].toObject(); second.insert("id", point.value("id")); points[1] = second; }
    else if (mutation == "invalid-id") point.insert("id", "Invalid,CSV");
    else if (mutation == "non-finite-point") point.insert("x_m_f64le", "000000000000f87f");
    else if (mutation == "point-double") point.insert("x_m_f64le", 0.0);
    else if (mutation == "unknown-point-field") point.insert("unknown", 1);
    else if (mutation == "unknown-raster-mask") ports.insert("raster_quantity_mask", "18446744073709551615");
    else if (mutation == "native-missing-raster") native.insert("quantity_mask", "1");
    else if (mutation == "unknown-basis") native.insert("basis_mask", "8");
    else if (mutation == "missing-capability") ports.insert("required_capabilities", "31");
    else if (mutation == "unknown-capability") ports.insert("required_capabilities", "18446744073709551615");
    else if (mutation == "dynamic-type") native.insert("allow_dynamic_mesh", 1);
    else if (mutation == "disabled-native-basis") native.insert("quantity_mask", "0");
    else if (mutation == "required-dynamic-without-permission") {
        ports.insert("required_capabilities", "255"); native.insert("allow_dynamic_mesh", false);
    }
    points[0] = point;
    gauges.insert("points", mutation == "point-array-type" ? QJsonValue(QJsonObject{}) : QJsonValue(points));
    ports.insert("gauges", gauges);
    ports.insert("native_output", native);
    manifest.insert("ports", ports);
    if (mutation == "missing-ports") manifest.remove("ports");
    QVERIFY(SaveManifest(directory, manifest));
    QJsonObject unchanged{{"keep", true}};
    QVERIFY(!SolverInputSnapshot::verify(directory, unchanged, &error));
    QVERIFY2(!error.isEmpty(), qPrintable(error));
    QVERIFY(!error.contains("bad_alloc"));
    QCOMPARE(unchanged, QJsonObject({{"keep", true}}));
    QVERIFY(!SolverInputSnapshot::load(directory, &error));
}

void SolverInputSnapshotTests::invalidV2InputDoesNotPublish_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto* mutation : {"abi", "struct", "gauge-struct", "point-struct", "point-reserved", "point-count", "null-points",
            "zero-cadence", "nan-point", "duplicate-id", "invalid-id", "native-struct", "dynamic-flag", "raster-mask",
            "native-mask", "basis-mask", "missing-capability", "unknown-capability", "required-dynamic-without-permission"})
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void SolverInputSnapshotTests::invalidV2InputDoesNotPublish()
{
    QFETCH(QString, mutation);
    QTemporaryDir root;
    FixtureV2 source;
    auto& input = source.inputV2;
    if (mutation == "abi") input.abi_version = 1;
    else if (mutation == "struct") input.struct_size = 0;
    else if (mutation == "gauge-struct") input.gauges.struct_size = 0;
    else if (mutation == "point-struct") source.points[0].struct_size = 0;
    else if (mutation == "point-reserved") source.points[0].reserved = 1;
    else if (mutation == "point-count") input.gauges.point_count = std::numeric_limits<uint64_t>::max();
    else if (mutation == "null-points") input.gauges.points = nullptr;
    else if (mutation == "zero-cadence") input.gauges.sample_interval_steps = 0;
    else if (mutation == "nan-point") source.points[0].x_m = std::numeric_limits<double>::quiet_NaN();
    else if (mutation == "duplicate-id") source.points[1].id = source.points[0].id;
    else if (mutation == "invalid-id") { source.pointIds[0] = "bad,point"; source.points[0].id = View(source.pointIds[0]); }
    else if (mutation == "native-struct") input.native_output.struct_size = 0;
    else if (mutation == "dynamic-flag") input.native_output.allow_dynamic_mesh = 2;
    else if (mutation == "raster-mask") input.raster_quantity_mask = 2;
    else if (mutation == "native-mask") input.native_output.quantity_mask = 1;
    else if (mutation == "basis-mask") input.native_output.basis_mask = 8;
    else if (mutation == "missing-capability") input.required_capabilities = 31;
    else if (mutation == "unknown-capability") input.required_capabilities = std::numeric_limits<uint64_t>::max();
    else if (mutation == "required-dynamic-without-permission") {
        input.required_capabilities |= NSKTSH_SOLVER_CAP_DYNAMIC_MESH; input.native_output.allow_dynamic_mesh = 0;
    }
    QString error;
    const QString directory = root.filePath("invalid-v2");
    QVERIFY(!SolverInputSnapshot::writeV2(directory, input, source.coordinates, &error));
    QVERIFY2(!error.isEmpty(), qPrintable(error));
    QVERIFY(!QFileInfo::exists(directory));
    QVERIFY(QDir(root.path()).entryList({".solver-input-*"}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
}

void SolverInputSnapshotTests::v2BudgetCancellationAndExistingDestinationAreTransactional()
{
    QTemporaryDir root;
    FixtureV2 source;
    QString error;
    const QString valid = root.filePath("valid-v2"), rejected = root.filePath("rejected-v2");
    quint64 baseBytes = static_cast<quint64>(source.settings.size());
    for (const auto& grid : source.grids) baseBytes += grid.value_count * 9;
    baseBytes += source.mesh.node_count * 24 + source.mesh.triangle_count * 24;
    const quint64 insufficientPorts = baseBytes + source.points.size() * sizeof(source.points[0]) - 1;
    QVERIFY(!SolverInputSnapshot::writeV2(rejected, source.inputV2, source.coordinates, &error, {}, insufficientPorts));
    QVERIFY(!QFileInfo::exists(rejected));
    bool cancelled = false;
    const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (progress.phase == "prepared_snapshot_write") cancelled = true;
    }};
    QVERIFY(!SolverInputSnapshot::writeV2(rejected, source.inputV2, source.coordinates, &error, control));
    QVERIFY(cancelled); QVERIFY(!QFileInfo::exists(rejected));
    QVERIFY2(SolverInputSnapshot::writeV2(valid, source.inputV2, source.coordinates, &error), qPrintable(error));
    const auto original = Read(QDir(valid).filePath("manifest.json"));
    QVERIFY(!SolverInputSnapshot::writeV2(valid, source.inputV2, source.coordinates, &error));
    QCOMPARE(Read(QDir(valid).filePath("manifest.json")), original);
    QJsonObject unchanged{{"keep", true}};
    QVERIFY(!SolverInputSnapshot::verify(valid, unchanged, &error, {}, insufficientPorts));
    QCOMPARE(unchanged, QJsonObject({{"keep", true}}));
    cancelled = true;
    QVERIFY(!SolverInputSnapshot::load(valid, &error, control));
    QCOMPARE(Read(QDir(valid).filePath("manifest.json")), original);
}

void SolverInputSnapshotTests::v3RoundTripOwnsStructuresAndUnchangedNestedInputs()
{
    QTemporaryDir root;
    const auto request = root.filePath("request-v3"), effective = root.filePath("effective-v3");
    QString error;
    QByteArray expectedHash;
    {
        FixtureV3 source;
        QCOMPARE(source.geometryHash.size(), 64);
        expectedHash = source.geometryHash;
        QVERIFY2(SolverInputSnapshot::writeV3(request, source.inputV3, source.coordinates, &error), qPrintable(error));
        source.inputV3.structures.sample_interval_steps = 0;
        QVERIFY2(SolverInputSnapshot::writeV3(effective, source.inputV3, source.coordinates, &error), qPrintable(error));
        source.objectIds[0] = "changed-owner";
        source.footprints[0][0] = 999;
        source.owners[30] = 0;
        source.faces[0].center_x = 123;
        std::fill(source.rootDepth.begin(), source.rootDepth.end(), 999);
    }
    const auto restored = SolverInputSnapshot::load(request, &error);
    const auto actual = SolverInputSnapshot::load(effective, &error);
    QVERIFY2(restored && actual, qPrintable(error));
    const auto* value = restored->abiV3();
    QVERIFY(value && restored->abiV2() && actual->abiV3());
    QCOMPARE(value->abi_version, NSKTSH_SOLVER_ABI_V3);
    QCOMPARE(value->base.abi_version, NSKTSH_SOLVER_ABI_V2);
    QCOMPARE(restored->abiV2(), &value->base);
    QCOMPARE(value->base.base.abi_version, NSKTSH_SOLVER_ABI_V1);
    QCOMPARE(value->base.base.grids, restored->abi().grids);
    QCOMPARE(value->base.gauges.points, restored->abiV2()->gauges.points);
    QCOMPARE(value->structures.object_count, uint64_t{2});
    QCOMPARE(value->structures.cell_owner_count, uint64_t{49});
    QCOMPARE(value->structures.face_count, uint64_t{8});
    QCOMPARE(value->structures.sample_interval_steps, std::numeric_limits<uint64_t>::max());
    QCOMPARE(actual->abiV3()->structures.sample_interval_steps, uint64_t{0});
    QCOMPARE(QByteArray(value->structures.geometry_sha256.data, 64), expectedHash);
    QCOMPARE(QByteArray(actual->abiV3()->structures.geometry_sha256.data, 64), expectedHash);
    QCOMPARE(QByteArray(value->structures.objects[0].id.data, static_cast<qsizetype>(value->structures.objects[0].id.size)), QByteArray("building-one"));
    QCOMPARE(value->structures.objects[0].footprint_xy[0], 2.0);
    QCOMPARE(std::bit_cast<quint64>(value->structures.objects[0].base_elevation), std::bit_cast<quint64>(-0.0));
    QCOMPARE(std::bit_cast<quint64>(value->structures.objects[1].reference_z), std::bit_cast<quint64>(1e-200));
    QCOMPARE(value->structures.cell_owners[30], uint32_t{1});
    QCOMPARE(value->structures.cell_owners[18], uint32_t{2});
    QCOMPARE(value->structures.faces[0].normal_x, -1.0);
    QCOMPARE(value->structures.faces[0].center_x, 2.0);
    QCOMPARE(value->base.base.grids[0].depth[0], 5.0);
    QCOMPARE(restored->manifest().value("schema_version"), QJsonValue(3));
    QCOMPARE(restored->manifest().value("abi_version"), QJsonValue(3));
    const auto structures = restored->manifest().value("structures").toObject();
    QCOMPARE(structures.value("sample_interval_steps").toString(), QStringLiteral("18446744073709551615"));
    QCOMPARE(structures.value("cell_owners").toObject().value("dtype").toString(), QStringLiteral("uint32-le"));
    QCOMPARE(Read(QDir(request).filePath("structures-owners.bin")).mid(30 * 4, 4), QByteArray::fromHex("01000000"));
    for (const auto& directory : {request, effective}) {
        QJsonObject verified;
        QVERIFY2(SolverInputSnapshot::verify(directory, verified, &error), qPrintable(error));
        QCOMPARE(verified.value("abi_version"), QJsonValue(3));
        const auto resolved = QFileInfo(directory).canonicalFilePath();
        QVERIFY(!resolved.isEmpty() && resolved.startsWith(QFileInfo(root.path()).canonicalFilePath() + '/'));
        QVERIFY(QDir(resolved).removeRecursively());
    }
    QCOMPARE(value->structures.objects[1].footprint_xy[2], 5.0);
    QCOMPARE(actual->abiV3()->structures.faces[7].fluid_cell, uint64_t{25});
}

void SolverInputSnapshotTests::v3DisabledPortAndHighOffsetFootprintsRoundTrip()
{
    QTemporaryDir root;
    FixtureV2 old;
    nsktsh_solver_input_v3 disabled{};
    disabled.abi_version = NSKTSH_SOLVER_ABI_V3; disabled.struct_size = static_cast<uint32_t>(sizeof(disabled));
    disabled.base = old.inputV2; disabled.structures.struct_size = static_cast<uint32_t>(sizeof(disabled.structures));
    QString error;
    QVERIFY2(SolverInputSnapshot::writeV3(root.filePath("disabled"), disabled, old.coordinates, &error), qPrintable(error));
    const auto empty = SolverInputSnapshot::load(root.filePath("disabled"), &error);
    QVERIFY2(empty && empty->abiV2() && empty->abiV3(), qPrintable(error));
    QCOMPARE(empty->abiV3()->structures.method, uint32_t{0});
    QVERIFY(!empty->abiV3()->structures.objects && !empty->abiV3()->structures.faces && !empty->abiV3()->structures.cell_owners);
    QVERIFY(!empty->abiV3()->structures.geometry_sha256.data);
    FixtureV3 source;
    constexpr double offset = 1e12;
    source.grids[0].xll_corner += offset; source.grids[0].yll_corner += offset;
    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        for (auto& coordinate : source.footprints[index]) coordinate += offset;
        source.objects[index].reference_x += offset; source.objects[index].reference_y += offset;
    }
    for (auto& face : source.faces) { face.center_x += offset; face.center_y += offset; }
    source.refreshHash();
    QVERIFY2(SolverInputSnapshot::writeV3(root.filePath("offset"), source.inputV3, source.coordinates, &error), qPrintable(error));
    const auto translated = SolverInputSnapshot::load(root.filePath("offset"), &error);
    QVERIFY2(translated && translated->abiV3(), qPrintable(error));
    QCOMPARE(translated->abiV3()->structures.objects[0].footprint_xy[0], offset + 2);
    QCOMPARE(translated->abiV3()->structures.faces[0].center_x, offset + 2);
}

void SolverInputSnapshotTests::invalidV3InputDoesNotPublish_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto* mutation : {"abi", "size", "nested-abi", "header-size", "method", "reserved", "grid-index", "too-many-objects",
            "null-objects", "null-owners", "null-faces", "owner-count", "face-count", "bad-hash", "wrong-hash", "id", "duplicate-id",
            "object-size", "object-reserved", "vertex-count", "null-footprint", "duplicate-vertex", "nan-footprint", "crossing-footprint",
            "height", "reference", "unknown-owner", "boundary-owner", "empty-object", "face-object", "face-fluid", "face-normal", "face-center",
            "face-bottom", "duplicate-face", "missing-face", "nodata-halo", "mesh", "hierarchy", "disabled-dangling"})
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void SolverInputSnapshotTests::invalidV3InputDoesNotPublish()
{
    QFETCH(QString, mutation);
    QTemporaryDir root;
    FixtureV3 source;
    auto& input = source.inputV3;
    auto& port = input.structures;
    if (mutation == "abi") input.abi_version = 2;
    else if (mutation == "size") input.struct_size = 0;
    else if (mutation == "nested-abi") input.base.abi_version = 3;
    else if (mutation == "header-size") port.struct_size = 0;
    else if (mutation == "method") port.method = 2;
    else if (mutation == "reserved") port.reserved = 1;
    else if (mutation == "grid-index") port.grid_index = 1;
    else if (mutation == "too-many-objects") port.object_count = std::numeric_limits<uint64_t>::max();
    else if (mutation == "null-objects") port.objects = nullptr;
    else if (mutation == "null-owners") port.cell_owners = nullptr;
    else if (mutation == "null-faces") port.faces = nullptr;
    else if (mutation == "owner-count") --port.cell_owner_count;
    else if (mutation == "face-count") port.face_count = std::numeric_limits<uint64_t>::max();
    else if (mutation == "bad-hash") { source.geometryHash = "BAD"; port.geometry_sha256 = View(source.geometryHash); }
    else if (mutation == "wrong-hash") { source.geometryHash = QByteArray(64, '0'); port.geometry_sha256 = View(source.geometryHash); }
    else if (mutation == "id") { source.objectIds[0] = "Invalid,Id"; source.objects[0].id = View(source.objectIds[0]); }
    else if (mutation == "duplicate-id") source.objects[1].id = source.objects[0].id;
    else if (mutation == "object-size") source.objects[0].struct_size = 0;
    else if (mutation == "object-reserved") source.objects[0].reserved = 1;
    else if (mutation == "vertex-count") source.objects[0].vertex_count = std::numeric_limits<uint64_t>::max();
    else if (mutation == "null-footprint") source.objects[0].footprint_xy = nullptr;
    else if (mutation == "duplicate-vertex") { source.footprints[0][2] = 2; source.footprints[0][3] = 2; }
    else if (mutation == "nan-footprint") source.footprints[0][0] = std::numeric_limits<double>::quiet_NaN();
    else if (mutation == "crossing-footprint") { std::swap(source.footprints[0][2], source.footprints[0][4]); std::swap(source.footprints[0][3], source.footprints[0][5]); }
    else if (mutation == "height") source.objects[0].top_elevation = source.objects[0].base_elevation;
    else if (mutation == "reference") source.objects[0].reference_z = std::numeric_limits<double>::infinity();
    else if (mutation == "unknown-owner") source.owners[30] = 3;
    else if (mutation == "boundary-owner") source.owners[0] = 1;
    else if (mutation == "empty-object") source.owners[18] = 0;
    else if (mutation == "face-object") source.faces[0].object_index = 2;
    else if (mutation == "face-fluid") source.faces[0].fluid_cell = 18;
    else if (mutation == "face-normal") source.faces[0].normal_x = -0.5;
    else if (mutation == "face-center") source.faces[0].center_x += 0.1;
    else if (mutation == "face-bottom") source.faces[0].bottom_elevation = -1;
    else if (mutation == "duplicate-face") source.faces[7] = source.faces[0];
    else if (mutation == "missing-face") --port.face_count;
    else if (mutation == "nodata-halo") source.rootValid[29] = 0;
    else if (mutation == "mesh") { input.base.base.meshes = &source.mesh; input.base.base.mesh_count = 1; }
    else if (mutation == "hierarchy") input.base.base.grid_count = 2;
    else if (mutation == "disabled-dangling") port.method = 0;
    QString error;
    const auto destination = root.filePath("invalid");
    QVERIFY(!SolverInputSnapshot::writeV3(destination, input, source.coordinates, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!QFileInfo::exists(destination));
}

void SolverInputSnapshotTests::malformedV3StructuresAreRejected_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto* mutation : {"schema", "abi", "missing", "unknown", "counter-type", "huge-count", "count-mismatch", "vertex-count", "id",
            "duplicate-id", "reference", "hash", "wrong-hash", "owner-dtype", "owner-index", "boundary-owner", "face-object", "face-normal",
            "face-bottom", "missing-face", "footprint-sha", "face-shape", "truncated", "cadence", "disabled-request"})
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void SolverInputSnapshotTests::malformedV3StructuresAreRejected()
{
    QFETCH(QString, mutation);
    QTemporaryDir root;
    const auto directory = root.filePath("malformed-v3");
    FixtureV3 source;
    QString error;
    QVERIFY2(SolverInputSnapshot::writeV3(directory, source.inputV3, source.coordinates, &error), qPrintable(error));
    auto manifest = Manifest(directory);
    auto structures = manifest.value("structures").toObject();
    auto objects = structures.value("objects").toArray();
    auto object = objects[0].toObject();
    if (mutation == "schema") manifest.insert("schema_version", 2);
    else if (mutation == "abi") manifest.insert("abi_version", 2);
    else if (mutation == "unknown") structures.insert("unknown", true);
    else if (mutation == "counter-type") structures.insert("object_count", 2);
    else if (mutation == "huge-count") structures.insert("face_count", "18446744073709551615");
    else if (mutation == "count-mismatch") structures.insert("cell_owner_count", "48");
    else if (mutation == "vertex-count") object.insert("vertex_count", "18446744073709551615");
    else if (mutation == "id") object.insert("id", "Invalid,Id");
    else if (mutation == "duplicate-id") { auto second = objects[1].toObject(); second.insert("id", object.value("id")); objects[1] = second; }
    else if (mutation == "reference") object.insert("reference_x_f64le", "000000000000f87f");
    else if (mutation == "hash") structures.insert("geometry_sha256", "INVALID");
    else if (mutation == "wrong-hash") structures.insert("geometry_sha256", QString(64, '0'));
    else if (mutation == "cadence") structures.insert("sample_interval_steps", "18446744073709551616");
    else if (mutation == "disabled-request") structures.insert("method", 0);
    else if (mutation == "owner-dtype") { auto binding = structures.value("cell_owners").toObject(); binding.insert("dtype", "uint64-le"); structures.insert("cell_owners", binding); }
    else if (mutation == "owner-index" || mutation == "boundary-owner") {
        auto binding = structures.value("cell_owners").toObject(); auto bytes = Read(QDir(directory).filePath(binding.value("path").toString()));
        const auto cell = mutation == "owner-index" ? 30 : 0;
        const auto owner = mutation == "owner-index" ? uint32_t{3} : uint32_t{1};
        qToLittleEndian<uint32_t>(owner, bytes.data() + cell * 4);
        QVERIFY(Rebind(directory, binding, bytes)); structures.insert("cell_owners", binding);
        if (mutation == "boundary-owner") { source.owners[0] = 1; source.refreshHash(); structures.insert("geometry_sha256", QString::fromLatin1(source.geometryHash)); }
    } else if (mutation == "face-object") {
        auto binding = structures.value("face_topology").toObject(); auto bytes = Read(QDir(directory).filePath(binding.value("path").toString()));
        qToLittleEndian<quint64>(99, bytes.data()); QVERIFY(Rebind(directory, binding, bytes)); structures.insert("face_topology", binding);
    } else if (mutation == "face-normal" || mutation == "face-bottom") {
        auto binding = structures.value("face_geometry").toObject(); auto bytes = Read(QDir(directory).filePath(binding.value("path").toString()));
        if (mutation == "face-normal") { source.faces[0].normal_x = -0.5; qToLittleEndian<quint64>(std::bit_cast<quint64>(-0.5), bytes.data()); }
        else { source.faces[0].bottom_elevation = -1; qToLittleEndian<quint64>(std::bit_cast<quint64>(-1.0), bytes.data() + 5 * 8); }
        QVERIFY(Rebind(directory, binding, bytes)); structures.insert("face_geometry", binding);
        source.refreshHash(); structures.insert("geometry_sha256", QString::fromLatin1(source.geometryHash));
    } else if (mutation == "missing-face") {
        structures.insert("face_count", "7"); source.inputV3.structures.face_count = 7;
        for (const auto& entry : {std::pair<const char*, int>{"face_topology", 3}, {"face_geometry", 6}}) {
            auto binding = structures.value(entry.first).toObject(); auto bytes = Read(QDir(directory).filePath(binding.value("path").toString()));
            bytes.chop(entry.second * 8); binding.insert("shape", QJsonArray{"7", QString::number(entry.second)});
            binding.insert("size_bytes", QString::number(bytes.size())); QVERIFY(Rebind(directory, binding, bytes)); structures.insert(entry.first, binding);
        }
        source.refreshHash(); structures.insert("geometry_sha256", QString::fromLatin1(source.geometryHash));
    } else if (mutation == "footprint-sha") {
        const auto binding = object.value("footprint").toObject(); auto bytes = Read(QDir(directory).filePath(binding.value("path").toString()));
        bytes[0] = static_cast<char>(bytes[0] ^ 1); QVERIFY(Write(QDir(directory).filePath(binding.value("path").toString()), bytes));
    } else if (mutation == "face-shape") {
        auto binding = structures.value("face_geometry").toObject(); binding.insert("shape", QJsonArray{"6", "8"}); structures.insert("face_geometry", binding);
    } else if (mutation == "truncated") {
        const auto binding = structures.value("face_topology").toObject(); auto bytes = Read(QDir(directory).filePath(binding.value("path").toString()));
        bytes.chop(1); QVERIFY(Write(QDir(directory).filePath(binding.value("path").toString()), bytes));
    }
    objects[0] = object; structures.insert("objects", objects); manifest.insert("structures", structures);
    if (mutation == "missing") manifest.remove("structures");
    QVERIFY(SaveManifest(directory, manifest));
    QJsonObject unchanged{{"keep", true}};
    QVERIFY(!SolverInputSnapshot::verify(directory, unchanged, &error));
    QVERIFY(!error.isEmpty()); QVERIFY(!error.contains("bad_alloc"));
    QCOMPARE(unchanged, QJsonObject({{"keep", true}}));
}

void SolverInputSnapshotTests::v3BudgetCancellationAndExistingDestinationAreTransactional()
{
    QTemporaryDir root;
    FixtureV3 source;
    const auto directory = root.filePath("valid"), rejected = root.filePath("rejected");
    const quint64 baseBudget = static_cast<quint64>(source.settings.size()) + source.rootDepth.size() * 9 +
        source.points.size() * sizeof(nsktsh_solver_gauge_point_v2) + static_cast<quint64>(source.pointIds[0].size() + source.pointIds[1].size());
    QString error;
    QVERIFY2(SolverInputSnapshot::writeV2(root.filePath("fits-v2"), source.inputV3.base, source.coordinates, &error, {}, baseBudget), qPrintable(error));
    QVERIFY(!SolverInputSnapshot::writeV3(rejected, source.inputV3, source.coordinates, &error, {}, baseBudget));
    QVERIFY(!QFileInfo::exists(rejected));
    bool cancelled = false;
    const LoadControl writeCancel{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (progress.item == "structures-owners.bin") cancelled = true;
    }};
    QVERIFY(!SolverInputSnapshot::writeV3(rejected, source.inputV3, source.coordinates, &error, writeCancel));
    QVERIFY(cancelled); QVERIFY(!QFileInfo::exists(rejected));
    QVERIFY2(SolverInputSnapshot::writeV3(directory, source.inputV3, source.coordinates, &error), qPrintable(error));
    const auto original = Read(QDir(directory).filePath("manifest.json"));
    QVERIFY(!SolverInputSnapshot::writeV3(directory, source.inputV3, source.coordinates, &error));
    QCOMPARE(Read(QDir(directory).filePath("manifest.json")), original);
    QJsonObject unchanged{{"keep", true}};
    QVERIFY(!SolverInputSnapshot::verify(directory, unchanged, &error, {}, baseBudget));
    QCOMPARE(unchanged, QJsonObject({{"keep", true}}));
    cancelled = false;
    const LoadControl readCancel{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (progress.item == "structures-face-geometry.bin") cancelled = true;
    }};
    QVERIFY(!SolverInputSnapshot::verify(directory, unchanged, &error, readCancel));
    QVERIFY(cancelled); QCOMPARE(unchanged, QJsonObject({{"keep", true}}));
    QCOMPARE(Read(QDir(directory).filePath("manifest.json")), original);
}

QTEST_GUILESS_MAIN(SolverInputSnapshotTests)
#include "SolverInputSnapshotTests.moc"
