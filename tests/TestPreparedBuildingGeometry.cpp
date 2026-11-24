#include "solver/PreparedBuildingGeometry.h"
#include "solver/PreparedSolverInput.h"
#include "model/ModelDraft.h"
#include "model/ScenarioDocument.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }

QVector<QPointF> Rectangle(double x0, double y0, double x1, double y1)
{ return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}; }

ModelDraft Draft()
{
    ModelDraft draft;
    BuildingModel building;
    building.id = QStringLiteral("building-a"); building.name = QStringLiteral("Test building");
    building.footprint = Rectangle(3, 3, 5, 5);
    building.baseElevation = 0; building.height = 10;
    draft.buildings.append(building);
    return draft;
}

// Complete public-input fixture, also suitable for the real static FV v3
// provider: flat bed 0 m, water level .5 m, sealed 2x2 cells, no overtopping.
struct Fixture {
    QTemporaryDir directory;
    QString terrainPath() const { return directory.filePath(QStringLiteral("terrain.asc")); }
    QString configPath() const { return directory.filePath(QStringLiteral("scenario.json")); }
    std::shared_ptr<PreparedSolverInput> input(QString* error, const QString& crs = QStringLiteral("LOCAL_METRES"),
        const QString& datum = QStringLiteral("MSL"), int noDataIndex = -1, double ground = 0)
    {
        QByteArray terrain("ncols 8\nnrows 8\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n");
        for (int i = 0; i < 64; ++i)
            terrain += QByteArray::number(i == noDataIndex ? -9999 : ground, 'g', 17) + ((i + 1) % 8 == 0 ? '\n' : ' ');
        if (!Write(terrainPath(), terrain)) return {};
        const QString sha = QString::fromLatin1(QCryptographicHash::hash(terrain, QCryptographicHash::Sha256).toHex());
        const QJsonObject asset{{"role", "topobathymetry"}, {"path", terrainPath()}, {"sha256", sha}};
        auto config = ScenarioDocument::newCoastalConfiguration();
        config.insert("inputs", QJsonArray{asset});
        config.insert("time", QJsonObject{{"step_seconds", .01}, {"steps", 4}, {"horizon_seconds", .04}});
        auto grid = config.value("grid").toObject();
        grid.insert("rows", 8); grid.insert("columns", 8);
        for (const auto* axis : {"x", "y"}) grid.insert(axis, QJsonObject{{"spacing_model", "constant"}, {"step", 1.0}});
        grid.insert("registration", QJsonObject{{"model", "axis_aligned_cell_center_v1"},
            {"first_cell_center_x", .5}, {"first_cell_center_y", .5}});
        config.insert("grid", grid);
        auto coastal = config.value("coastal_data").toObject();
        coastal.insert("horizontal_crs", crs); coastal.insert("vertical_datum", datum); coastal.insert("still_water_level", .5);
        auto topography = coastal.value("topobathymetry").toObject();
        topography.insert("asset", asset); coastal.insert("topobathymetry", topography); config.insert("coastal_data", coastal);
        auto output = config.value("output").toObject();
        output.insert("save_velocities", false); output.insert("save_bathymetry", false);
        config.insert("output", output);
        if (!Write(configPath(), QJsonDocument(config).toJson())) return {};
        return PreparedSolverInput::prepare({}, {}, configPath(), error);
    }
};

QString Id(const nsktsh_solver_object_v3& object)
{ return QString::fromUtf8(object.id.data, static_cast<qsizetype>(object.id.size)); }

quint64 Occupied(const nsktsh_solver_structures_v3& structures)
{
    quint64 result = 0;
    for (quint64 i = 0; i < structures.cell_owner_count; ++i) if (structures.cell_owners[i]) ++result;
    return result;
}
}

class TestPreparedBuildingGeometry final : public QObject
{
    Q_OBJECT
private slots:
    void squareHasExactOwnersFacesAndReferences();
    void concaveClockwiseAndRotatedRingsAgree();
    void positiveIntersectionDoesNotUseCellCenters();
    void rejectsUnsupportedOrUnresolvedGeometry_data();
    void rejectsUnsupportedOrUnresolvedGeometry();
    void rejectsNoDataGroundAndFluidHalo();
    void metricCoordinateAdmissionIsExplicit();
    void identitiesBindNumericalDataAndIgnorePaths();
    void digestBoundsAreCheckedBeforePayloadAccess();
    void cancellationAndBudgetsAreTransactional();
    void sortedStableIdsAndElevatedTerrain();
    void directRootMatchesPreparedInputAndOwnsResult();
    void directRootRejectsInvalidSnapshot_data();
    void directRootRejectsInvalidSnapshot();
    void directRootCancellationAndBudget();
    void standaloneRootNeedsOnlyTerrainAndRegistration();
};

void TestPreparedBuildingGeometry::squareHasExactOwnersFacesAndReferences()
{
    Fixture fixture;
    QString error;
    auto input = fixture.input(&error);
    QVERIFY2(input, qPrintable(error));
    auto draft = Draft();
    draft.buildings[0].floorElevation = 2;
    const auto prepared = PreparedBuildingGeometry::prepare(draft, *input, &error);
    QVERIFY2(prepared, qPrintable(error));
    QVERIFY(error.isEmpty());
    const auto& geometry = prepared->abi();
    QCOMPARE(geometry.method, NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1);
    QCOMPARE(geometry.grid_index, uint32_t{0}); QCOMPARE(geometry.object_count, uint64_t{1});
    QCOMPARE(geometry.cell_owner_count, uint64_t{64}); QCOMPARE(Occupied(geometry), quint64{4});
    QCOMPARE(geometry.face_count, uint64_t{8}); QCOMPARE(geometry.sample_interval_steps, uint64_t{1});
    for (quint64 i = 0; i < 64; ++i) {
        const bool expected = (i / 8 == 3 || i / 8 == 4) && (i % 8 == 3 || i % 8 == 4);
        QCOMPARE(geometry.cell_owners[i], expected ? uint32_t{1} : uint32_t{0});
        QCOMPARE(input->abi().grids[0].valid[i], uint8_t{1});
    }
    const auto& object = geometry.objects[0];
    QCOMPARE(Id(object), QStringLiteral("building-a"));
    QCOMPARE(object.base_elevation, 0.0); QCOMPARE(object.top_elevation, 10.0);
    QCOMPARE(object.reference_x, 4.0); QCOMPARE(object.reference_y, 4.0); QCOMPARE(object.reference_z, 0.0);
    double normalX = 0, normalY = 0;
    for (quint64 i = 0; i < geometry.face_count; ++i) {
        const auto& face = geometry.faces[i];
        QCOMPARE(geometry.cell_owners[face.solid_cell], uint32_t{1});
        QCOMPARE(geometry.cell_owners[face.fluid_cell], uint32_t{0});
        QCOMPARE(face.bottom_elevation, 0.0); QCOMPARE(face.length, 1.0);
        QCOMPARE(std::abs(face.normal_x) + std::abs(face.normal_y), 1.0);
        normalX += face.normal_x; normalY += face.normal_y;
    }
    QCOMPARE(normalX, 0.0); QCOMPARE(normalY, 0.0);
    QCOMPARE(SolverStructuresGeometrySha256(input->abi().grids[0], geometry, input->horizontalCrs(), input->verticalDatum(), &error), prepared->geometrySha256());
    QCOMPARE(SolverStructuresRootBindingSha256(input->abi().grids[0], input->horizontalCrs(), input->verticalDatum(), &error), prepared->rootBindingSha256());
    const auto metadata = prepared->metadata();
    QCOMPARE(metadata.value("objects").toArray()[0].toObject().value("floor_elevation").toDouble(), 2.0);
    QVERIFY(QFile::remove(fixture.terrainPath())); QVERIFY(QFile::remove(fixture.configPath()));
    input.reset(); draft.buildings.clear();
    QCOMPARE(object.footprint_xy[0], 3.0); QCOMPARE(Id(object), QStringLiteral("building-a"));
    QCOMPARE(geometry.faces[0].length, 1.0);
}

void TestPreparedBuildingGeometry::concaveClockwiseAndRotatedRingsAgree()
{
    Fixture fixture;
    QString error;
    const auto input = fixture.input(&error);
    QVERIFY2(input, qPrintable(error));
    auto draft = Draft();
    draft.buildings[0].footprint = {{2, 2}, {5, 2}, {5, 3}, {3, 3}, {3, 5}, {2, 5}};
    const auto ccw = PreparedBuildingGeometry::prepare(draft, *input, &error);
    QVERIFY2(ccw, qPrintable(error));
    QCOMPARE(Occupied(ccw->abi()), quint64{5}); QCOMPARE(ccw->abi().face_count, uint64_t{12});
    std::reverse(draft.buildings[0].footprint.begin(), draft.buildings[0].footprint.end());
    const auto cw = PreparedBuildingGeometry::prepare(draft, *input, &error);
    QVERIFY2(cw, qPrintable(error));
    QCOMPARE(cw->geometrySha256(), ccw->geometrySha256());
    QVERIFY(cw->catalogSha256() != ccw->catalogSha256());
    auto& ring = draft.buildings[0].footprint;
    std::rotate(ring.begin(), ring.begin() + 2, ring.end());
    const auto rotated = PreparedBuildingGeometry::prepare(draft, *input, &error);
    QVERIFY2(rotated, qPrintable(error));
    QCOMPARE(rotated->geometrySha256(), ccw->geometrySha256());
}

void TestPreparedBuildingGeometry::positiveIntersectionDoesNotUseCellCenters()
{
    Fixture fixture;
    QString error;
    const auto input = fixture.input(&error);
    QVERIFY2(input, qPrintable(error));
    auto draft = Draft();
    draft.buildings[0].footprint = {{3.1, 3.1}, {3.2, 3.1}, {3.1, 3.2}};
    const auto tiny = PreparedBuildingGeometry::prepare(draft, *input, &error);
    QVERIFY2(tiny, qPrintable(error));
    QCOMPARE(Occupied(tiny->abi()), quint64{1}); QCOMPARE(tiny->abi().face_count, uint64_t{4});
    QCOMPARE(tiny->abi().cell_owners[4 * 8 + 3], uint32_t{1});
    draft.buildings[0].footprint = Rectangle(3, 3, 4, 4);
    const auto aligned = PreparedBuildingGeometry::prepare(draft, *input, &error);
    QVERIFY2(aligned, qPrintable(error));
    QCOMPARE(Occupied(aligned->abi()), quint64{1}); // Touching the next cell edge contributes zero area.
    QCOMPARE(aligned->abi().face_count, uint64_t{4});
}

void TestPreparedBuildingGeometry::rejectsUnsupportedOrUnresolvedGeometry_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto* mutation : {"empty", "porous", "barrier", "openings", "crs", "datum", "outside", "boundary",
            "boundary-cell", "base-gap", "buried-roof", "nonfinite", "bowtie", "floor", "duplicate-id", "overlap", "touch", "shared-cell"})
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void TestPreparedBuildingGeometry::rejectsUnsupportedOrUnresolvedGeometry()
{
    QFETCH(QString, mutation);
    Fixture fixture;
    QString error;
    const auto input = fixture.input(&error);
    QVERIFY2(input, qPrintable(error));
    auto draft = Draft();
    auto& building = draft.buildings[0];
    if (mutation == "porous") building.representation = "porous_approximation";
    if (mutation == "barrier") building.representation = "face_barrier";
    if (mutation == "openings") building.openingsFraction = .1;
    if (mutation == "crs") building.horizontalCrs = "EPSG:4326";
    if (mutation == "datum") building.verticalDatum = "other-datum";
    if (mutation == "outside") building.footprint = Rectangle(-2, 3, -1, 4);
    if (mutation == "boundary") building.footprint = Rectangle(0, 3, 1, 4);
    if (mutation == "boundary-cell") building.footprint = Rectangle(.1, 3, .9, 4);
    if (mutation == "base-gap") building.baseElevation = 1;
    if (mutation == "buried-roof") building.baseElevation = -11;
    if (mutation == "nonfinite") building.height = std::numeric_limits<double>::infinity();
    if (mutation == "bowtie") building.footprint = {{3, 3}, {5, 5}, {3, 5}, {5, 3}};
    if (mutation == "floor") building.floorElevation = -1;
    if (mutation == "duplicate-id") draft.buildings.append(building);
    if (mutation == "overlap" || mutation == "touch" || mutation == "shared-cell") {
        auto second = building;
        second.id = "building-b";
        if (mutation == "overlap") second.footprint = Rectangle(4, 4, 6, 6);
        if (mutation == "touch") second.footprint = Rectangle(5, 5, 6, 6);
        if (mutation == "shared-cell") {
            building.footprint = Rectangle(3.1, 3.1, 3.2, 3.2);
            second.footprint = Rectangle(3.8, 3.8, 3.9, 3.9);
        }
        draft.buildings.append(second);
    }
    if (mutation == "empty") draft.buildings.clear();
    const QJsonObject kept = draft.toJson();
    QVERIFY(!PreparedBuildingGeometry::prepare(draft, *input, &error));
    QVERIFY2(!error.isEmpty(), qPrintable(mutation));
    QCOMPARE(draft.toJson(), kept);
    QCOMPARE(input->abi().grids[0].valid[3 * 8 + 3], uint8_t{1});
}

void TestPreparedBuildingGeometry::rejectsNoDataGroundAndFluidHalo()
{
    for (int missing : {3 * 8 + 3, 2 * 8 + 3, 2 * 8 + 2}) {
        Fixture fixture;
        QString error;
        const auto input = fixture.input(&error, QStringLiteral("LOCAL_METRES"), QStringLiteral("MSL"), missing);
        QVERIFY2(input, qPrintable(error));
        QVERIFY(!PreparedBuildingGeometry::prepare(Draft(), *input, &error));
        QVERIFY2(error.contains("NODATA"), qPrintable(error));
    }
}

void TestPreparedBuildingGeometry::metricCoordinateAdmissionIsExplicit()
{
    for (const auto& crs : {QStringLiteral("LOCAL_METRES"), QStringLiteral("LOCAL_CARTESIAN_METRES"),
            QStringLiteral("EPSG:32654"), QStringLiteral("EPSG:32701"), QStringLiteral("EPSG:3857")}) {
        QVERIFY(PreparedBuildingGeometry::metricCrsSupported(crs));
        Fixture fixture;
        QString error;
        const auto input = fixture.input(&error, crs);
        QVERIFY2(input, qPrintable(error));
        auto draft = Draft();
        draft.buildings[0].horizontalCrs = crs; draft.buildings[0].verticalDatum = "MSL";
        QVERIFY2(PreparedBuildingGeometry::prepare(draft, *input, &error), qPrintable(error));
    }
    // A known contradictory geographic declaration is now rejected before an
    // owned numerical input can exist. The direct-root geographic test below
    // independently retains the building rasterizer's own admission boundary.
    {
        const auto crs = QStringLiteral("EPSG:4326");
        QVERIFY(!PreparedBuildingGeometry::metricCrsSupported(crs));
        Fixture fixture;
        QString error;
        QVERIFY(!fixture.input(&error, crs));
        QVERIFY2(error.contains("Geographic CRS"), qPrintable(error));
    }
    // Unknown/custom Cartesian declarations remain valid numerical metadata;
    // sealed buildings still require their narrower explicit metric allowlist.
    for (const auto& crs : {QStringLiteral("EPSG:4269"), QStringLiteral("EPSG:32600"),
            QStringLiteral("EPSG:32761"), QStringLiteral("unknown"), QStringLiteral("local_cartesian_unspecified"),
            QStringLiteral("ORG:Survey Cartesian metres v1")}) {
        QVERIFY(!PreparedBuildingGeometry::metricCrsSupported(crs));
        Fixture fixture;
        QString error;
        const auto input = fixture.input(&error, crs);
        QVERIFY2(input, qPrintable(error));
        QVERIFY(!PreparedBuildingGeometry::prepare(Draft(), *input, &error));
        QVERIFY2(error.contains("metric CRS"), qPrintable(error));
    }
}

void TestPreparedBuildingGeometry::identitiesBindNumericalDataAndIgnorePaths()
{
    Fixture first, relocated;
    QString error;
    const auto a = first.input(&error), b = relocated.input(&error);
    QVERIFY2(a && b, qPrintable(error));
    auto draft = Draft();
    const auto original = PreparedBuildingGeometry::prepare(draft, *a, &error);
    const auto copied = PreparedBuildingGeometry::prepare(draft, *b, &error);
    QVERIFY2(original && copied, qPrintable(error));
    QCOMPARE(original->geometrySha256(), copied->geometrySha256());
    QCOMPARE(original->rootBindingSha256(), copied->rootBindingSha256());
    draft.buildings[0].name = "Renamed"; draft.buildings[0].notes = "different metadata";
    draft.buildings[0].structuralReference = "text reference, not a file";
    const auto renamed = PreparedBuildingGeometry::prepare(draft, *a, &error);
    QVERIFY2(renamed, qPrintable(error));
    QCOMPARE(renamed->geometrySha256(), original->geometrySha256());
    QVERIFY(renamed->catalogSha256() != original->catalogSha256());
    draft.buildings[0].height = 11;
    const auto taller = PreparedBuildingGeometry::prepare(draft, *a, &error);
    QVERIFY2(taller, qPrintable(error));
    QVERIFY(taller->geometrySha256() != original->geometrySha256());
    auto request = original->abi(); request.sample_interval_steps = 0;
    QCOMPARE(SolverStructuresGeometrySha256(a->abi().grids[0], request, a->horizontalCrs(), a->verticalDatum(), &error), original->geometrySha256());
    auto root = a->abi().grids[0];
    std::vector<double> depth(root.depth, root.depth + root.value_count);
    depth[0] = 1; root.depth = depth.data();
    QVERIFY(SolverStructuresGeometrySha256(root, request, a->horizontalCrs(), a->verticalDatum(), &error) != original->geometrySha256());
}

void TestPreparedBuildingGeometry::digestBoundsAreCheckedBeforePayloadAccess()
{
    Fixture fixture;
    QString error;
    const auto input = fixture.input(&error);
    QVERIFY2(input, qPrintable(error));
    const auto geometry = PreparedBuildingGeometry::prepare(Draft(), *input, &error);
    QVERIFY2(geometry, qPrintable(error));
    auto view = geometry->abi();
    view.objects = nullptr;
    QVERIFY(SolverStructuresGeometrySha256(input->abi().grids[0], view, input->horizontalCrs(), input->verticalDatum(), &error).isEmpty());
    view = geometry->abi(); view.object_count = 1025;
    QVERIFY(SolverStructuresGeometrySha256(input->abi().grids[0], view, input->horizontalCrs(), input->verticalDatum(), &error).isEmpty());
    view = geometry->abi(); view.face_count = 100001;
    QVERIFY(SolverStructuresGeometrySha256(input->abi().grids[0], view, input->horizontalCrs(), input->verticalDatum(), &error).isEmpty());
    auto root = input->abi().grids[0]; root.rows = 1000001; root.columns = 1; root.value_count = 1000001;
    QVERIFY(SolverStructuresRootBindingSha256(root, input->horizontalCrs(), input->verticalDatum(), &error).isEmpty());
    auto object = geometry->abi().objects[0]; object.vertex_count = 4097;
    view = geometry->abi(); view.objects = &object;
    QVERIFY(SolverStructuresGeometrySha256(input->abi().grids[0], view, input->horizontalCrs(), input->verticalDatum(), &error).isEmpty());
    QVERIFY(!error.isEmpty());
}

void TestPreparedBuildingGeometry::cancellationAndBudgetsAreTransactional()
{
    Fixture fixture;
    QString error;
    const auto input = fixture.input(&error);
    QVERIFY2(input, qPrintable(error));
    const auto draft = Draft();
    const auto kept = draft.toJson();
    const LoadControl cancelled{[] { return true; }, {}};
    QVERIFY(!PreparedBuildingGeometry::prepare(draft, *input, &error, cancelled));
    QVERIFY2(error.contains("cancelled"), qPrintable(error));
    QVERIFY(!PreparedBuildingGeometry::prepare(draft, *input, &error, {}, 32));
    QVERIFY2(error.contains("budget"), qPrintable(error));
    bool cancel = false;
    const LoadControl afterObject{[&] { return cancel; }, [&](const LoadProgress&) { cancel = true; }};
    QVERIFY(!PreparedBuildingGeometry::prepare(draft, *input, &error, afterObject));
    QVERIFY2(error.contains("cancelled"), qPrintable(error));
    QCOMPARE(draft.toJson(), kept);
    auto excessive = draft;
    excessive.buildings.clear();
    BuildingModel complex = draft.buildings[0];
    complex.footprint.clear();
    for (int i = 0; i < 4096; ++i) {
        const double angle = static_cast<double>(i) * 6.2831853071795864769 / 4096;
        complex.footprint.append({4 + std::cos(angle), 4 + std::sin(angle)});
    }
    for (int i = 0; i < 16; ++i) { complex.id = QStringLiteral("complex-%1").arg(i); excessive.buildings.append(complex); }
    QVERIFY(!PreparedBuildingGeometry::prepare(excessive, *input, &error));
    QVERIFY2(error.contains("operation budget"), qPrintable(error));
}

void TestPreparedBuildingGeometry::sortedStableIdsAndElevatedTerrain()
{
    Fixture fixture;
    QString error;
    const auto input = fixture.input(&error, QStringLiteral("LOCAL_METRES"), QStringLiteral("MSL"), -1, 2);
    QVERIFY2(input, qPrintable(error));
    auto draft = Draft();
    draft.buildings[0].id = "z-last";
    draft.buildings[0].footprint = Rectangle(5, 5, 6, 6);
    draft.buildings[0].baseElevation = 1;
    auto second = draft.buildings[0]; second.id = "a-first"; second.footprint = Rectangle(1, 1, 2, 2);
    draft.buildings.append(second);
    const auto prepared = PreparedBuildingGeometry::prepare(draft, *input, &error);
    QVERIFY2(prepared, qPrintable(error));
    QCOMPARE(prepared->abi().object_count, uint64_t{2});
    QCOMPARE(Id(prepared->abi().objects[0]), QStringLiteral("a-first"));
    QCOMPARE(Id(prepared->abi().objects[1]), QStringLiteral("z-last"));
    QCOMPARE(prepared->abi().objects[0].reference_z, 1.0);
    for (quint64 i = 0; i < prepared->abi().face_count; ++i) QCOMPARE(prepared->abi().faces[i].bottom_elevation, 2.0);
    std::reverse(draft.buildings.begin(), draft.buildings.end());
    const auto reordered = PreparedBuildingGeometry::prepare(draft, *input, &error);
    QVERIFY2(reordered, qPrintable(error));
    QCOMPARE(reordered->geometrySha256(), prepared->geometrySha256());
    QCOMPARE(reordered->catalogSha256(), prepared->catalogSha256());
}

void TestPreparedBuildingGeometry::directRootMatchesPreparedInputAndOwnsResult()
{
    Fixture fixture;
    QString error;
    auto input = fixture.input(&error);
    QVERIFY2(input, qPrintable(error));
    auto draft = Draft();
    const auto prepared = PreparedBuildingGeometry::prepare(draft, *input, &error);
    QVERIFY2(prepared, qPrintable(error));
    auto root = input->abi().grids[0];
    std::vector<double> depth(root.depth, root.depth + root.value_count);
    std::vector<uint8_t> valid(root.valid, root.valid + root.value_count);
    root.depth = depth.data(); root.valid = valid.data();
    const QByteArray id("ui-preview-root");
    root.id = {id.constData(), static_cast<uint64_t>(id.size())};
    error = QStringLiteral("stale");
    const auto preview = PreparedBuildingGeometry::prepareRoot(draft, root, input->horizontalCrs(), input->verticalDatum(), true, &error);
    QVERIFY2(preview, qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(preview->geometrySha256(), prepared->geometrySha256());
    QCOMPARE(preview->rootBindingSha256(), prepared->rootBindingSha256());
    QCOMPARE(preview->catalogSha256(), prepared->catalogSha256());
    QCOMPARE(preview->metadata(), prepared->metadata());
    QCOMPARE(preview->abi().face_count, prepared->abi().face_count);
    QVERIFY(std::equal(preview->abi().cell_owners, preview->abi().cell_owners + root.value_count, prepared->abi().cell_owners));
    for (quint64 i = 0; i < preview->abi().face_count; ++i) {
        const auto& a = preview->abi().faces[i];
        const auto& b = prepared->abi().faces[i];
        QCOMPARE(a.solid_cell, b.solid_cell); QCOMPARE(a.fluid_cell, b.fluid_cell);
        QCOMPARE(a.normal_x, b.normal_x); QCOMPARE(a.normal_y, b.normal_y);
        QCOMPARE(a.center_x, b.center_x); QCOMPARE(a.center_y, b.center_y);
        QCOMPARE(a.length, b.length); QCOMPARE(a.bottom_elevation, b.bottom_elevation);
    }
    const QString retainedHash = preview->geometrySha256();
    std::fill(depth.begin(), depth.end(), 999);
    std::fill(valid.begin(), valid.end(), uint8_t{0});
    depth.clear(); depth.shrink_to_fit(); valid.clear(); valid.shrink_to_fit();
    root = {}; input.reset(); draft.buildings.clear();
    QCOMPARE(preview->geometrySha256(), retainedHash);
    QCOMPARE(preview->abi().objects[0].footprint_xy[0], 3.0);
    QCOMPARE(Id(preview->abi().objects[0]), QStringLiteral("building-a"));
    QCOMPARE(preview->abi().cell_owners[3 * 8 + 3], uint32_t{1});
    QCOMPARE(preview->abi().faces[0].length, 1.0);
}

void TestPreparedBuildingGeometry::directRootRejectsInvalidSnapshot_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto* mutation : {"struct-size", "parent", "empty", "too-large", "value-count", "no-depth", "no-mask",
            "negative-spacing", "nonfinite-origin", "unregistered", "geographic", "no-datum", "mask-value", "infinite-depth", "no-interior"})
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
}

void TestPreparedBuildingGeometry::directRootRejectsInvalidSnapshot()
{
    QFETCH(QString, mutation);
    Fixture fixture;
    QString error;
    const auto input = fixture.input(&error);
    QVERIFY2(input, qPrintable(error));
    auto root = input->abi().grids[0];
    std::vector<double> depth(root.depth, root.depth + root.value_count);
    std::vector<uint8_t> valid(root.valid, root.valid + root.value_count);
    root.depth = depth.data(); root.valid = valid.data();
    QString crs = input->horizontalCrs(), datum = input->verticalDatum();
    bool georeferenced = true;
    if (mutation == "struct-size") root.struct_size = 0;
    if (mutation == "parent") root.parent_index = 0;
    if (mutation == "empty") root.rows = 0;
    if (mutation == "too-large") { root.rows = 1000001; root.columns = 1; root.value_count = 1000001; }
    if (mutation == "value-count") root.value_count = 63;
    if (mutation == "no-depth") root.depth = nullptr;
    if (mutation == "no-mask") root.valid = nullptr;
    if (mutation == "negative-spacing") root.spacing_x = -1;
    if (mutation == "nonfinite-origin") root.xll_corner = std::numeric_limits<double>::quiet_NaN();
    if (mutation == "unregistered") georeferenced = false;
    if (mutation == "geographic") crs = QStringLiteral("EPSG:4326");
    if (mutation == "no-datum") datum.clear();
    if (mutation == "mask-value") valid[0] = 2;
    if (mutation == "infinite-depth") depth[0] = std::numeric_limits<double>::infinity();
    if (mutation == "no-interior") { root.rows = 2; root.columns = 2; root.value_count = 4; }
    const auto draft = Draft();
    const auto before = draft.toJson();
    QVERIFY(!PreparedBuildingGeometry::prepareRoot(draft, root, crs, datum, georeferenced, &error));
    QVERIFY2(!error.isEmpty(), qPrintable(mutation));
    QCOMPARE(draft.toJson(), before);
    QCOMPARE(input->abi().grids[0].valid[0], uint8_t{1});
}

void TestPreparedBuildingGeometry::directRootCancellationAndBudget()
{
    Fixture fixture;
    QString error;
    const auto input = fixture.input(&error);
    QVERIFY2(input, qPrintable(error));
    const auto draft = Draft();
    const auto& root = input->abi().grids[0];
    const auto crs = input->horizontalCrs(), datum = input->verticalDatum();
    const LoadControl cancelled{[] { return true; }, {}};
    QVERIFY(!PreparedBuildingGeometry::prepareRoot(draft, root, crs, datum, true, &error, cancelled));
    QVERIFY2(error.contains("cancelled"), qPrintable(error));
    QVERIFY(!PreparedBuildingGeometry::prepareRoot(draft, root, crs, datum, true, &error, {}, 32));
    QVERIFY2(error.contains("budget"), qPrintable(error));
    bool cancel = false, progressed = false;
    const LoadControl afterObject{[&] { return cancel; }, [&](const LoadProgress&) { cancel = true; progressed = true; }};
    QVERIFY(!PreparedBuildingGeometry::prepareRoot(draft, root, crs, datum, true, &error, afterObject));
    QVERIFY(progressed);
    QVERIFY2(error.contains("cancelled"), qPrintable(error));
}

void TestPreparedBuildingGeometry::standaloneRootNeedsOnlyTerrainAndRegistration()
{
    std::array<double, 64> depth{};
    std::array<uint8_t, 64> valid{};
    valid.fill(1);
    nsktsh_solver_grid_v1 root{};
    root.struct_size = static_cast<uint32_t>(sizeof(root)); root.parent_index = -1;
    root.rows = 8; root.columns = 8; root.spacing_x = 1; root.spacing_y = 1;
    root.depth = depth.data(); root.valid = valid.data(); root.value_count = 64;
    QString error;
    const auto geometry = PreparedBuildingGeometry::prepareRoot(Draft(), root, QStringLiteral("LOCAL_METRES"), QStringLiteral("MSL"), true, &error);
    QVERIFY2(geometry, qPrintable(error));
    QCOMPARE(Occupied(geometry->abi()), quint64{4}); QCOMPARE(geometry->abi().face_count, uint64_t{8});
    QCOMPARE(geometry->abi().objects[0].reference_x, 4.0);
    QCOMPARE(geometry->abi().objects[0].reference_y, 4.0);
}

QTEST_GUILESS_MAIN(TestPreparedBuildingGeometry)
#include "TestPreparedBuildingGeometry.moc"
