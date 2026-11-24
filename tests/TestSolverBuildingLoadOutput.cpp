#include "solver/SolverBuildingLoadOutput.h"
#include "solver/SolverResultPackage.h"
#include "solver/PreparedBuildingGeometry.h"
#include "model/BuildingLoadSeries.h"
#include "model/ResultDataset.h"
#include "model/TerminalRunManifest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>
#include <QtEndian>
#include <array>
#include <bit>
#include <cmath>
#include <limits>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
QString Sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
QString Bits(double value)
{ char bytes[8]; qToLittleEndian<quint64>(std::bit_cast<quint64>(value), bytes); return QString::fromLatin1(QByteArray(bytes, 8).toHex()); }
struct Fixture
{
    std::array<double, 25> depth{}, raster{};
    std::array<uint8_t, 25> valid{};
    std::array<uint32_t, 25> owners{};
    std::array<double, 8> footprint{2.1, 2.1, 2.9, 2.1, 2.9, 2.9, 2.1, 2.9};
    std::array<double, 6> loads{10, -20, 0, 40, -50, 60};
    std::array<nsktsh_solver_structure_face_v3, 4> faces{};
    QByteArray id{"house"}, hash;
    nsktsh_solver_object_v3 object{};
    nsktsh_solver_grid_v1 root{};
    nsktsh_solver_input_v3 input{};
    Fixture()
    {
        depth.fill(10); valid.fill(1); raster.fill(0.5); owners[12] = 1;
        root.struct_size = sizeof(root); root.parent_index = -1; root.id = {"root", 4}; root.rows = 5; root.columns = 5;
        root.spacing_x = root.spacing_y = 1; root.depth = depth.data(); root.valid = valid.data(); root.value_count = 25;
        object.struct_size = sizeof(object); object.id = {id.constData(), static_cast<uint64_t>(id.size())};
        object.footprint_xy = footprint.data(); object.vertex_count = 4; object.base_elevation = -10; object.top_elevation = 20;
        object.reference_x = object.reference_y = 2.5; object.reference_z = -0.0;
        const std::array<uint64_t, 4> neighbors{11, 13, 17, 7}; const std::array<double, 4> nx{-1, 1, 0, 0}, ny{0, 0, -1, 1};
        for (size_t i = 0; i < faces.size(); ++i) {
            auto& face = faces[i]; face.struct_size = sizeof(face); face.solid_cell = 12; face.fluid_cell = neighbors[i];
            face.normal_x = nx[i]; face.normal_y = ny[i]; face.center_x = 2.5 + nx[i] * .5; face.center_y = 2.5 + ny[i] * .5;
            face.length = 1; face.bottom_elevation = -10;
        }
        input.abi_version = NSKTSH_SOLVER_ABI_V3; input.struct_size = sizeof(input);
        auto& v2 = input.base; v2.abi_version = NSKTSH_SOLVER_ABI_V2; v2.struct_size = sizeof(v2);
        auto& base = v2.base; base.abi_version = NSKTSH_SOLVER_ABI_V1; base.struct_size = sizeof(base);
        base.grids = &root; base.grid_count = 1; base.steps = 5; base.step_seconds = .25; base.snapshot_interval_steps = 0; base.settings_json = {"{}", 2};
        v2.gauges.struct_size = sizeof(v2.gauges); v2.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
        v2.native_output.struct_size = sizeof(v2.native_output); v2.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
        v2.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
        auto& structures = input.structures; structures.struct_size = sizeof(structures); structures.method = NSKTSH_SOLVER_STRUCTURES_SEALED_RIGID_CELLS_V1;
        structures.objects = &object; structures.object_count = 1; structures.cell_owners = owners.data(); structures.cell_owner_count = owners.size();
        structures.faces = faces.data(); structures.face_count = faces.size(); structures.sample_interval_steps = 2;
        rehash();
    }
    void rehash()
    {
        hash = SolverStructuresGeometrySha256(root, input.structures, "EPSG:32654", "MSL").toLatin1();
        input.structures.geometry_sha256 = {hash.constData(), static_cast<uint64_t>(hash.size())};
    }
    nsktsh_solver_object_load_sample_v3 sample(quint64 step)
    { return {sizeof(nsktsh_solver_object_load_sample_v3), 0, step, static_cast<double>(step) * input.base.base.step_seconds, 1, loads.data()}; }
    nsktsh_solver_frame_v1 frame()
    {
        nsktsh_solver_frame_v1 result{}; result.struct_size = sizeof(result); result.quantity = {"water_surface_elevation", 23}; result.units = {"m", 1};
        result.timestep = input.base.base.steps; result.time_seconds = static_cast<double>(result.timestep) * input.base.base.step_seconds;
        result.rows = result.columns = 5; result.values = raster.data(); result.value_count = 25; return result;
    }
};
bool Create(const QString& destination, Fixture& fixture, QString* error)
{
    SolverResultPackage package(destination, "buildings", "fixture", "1", "EPSG:32654", "MSL", fixture.input, 0, 1024 * 1024, 1024 * 1024, {});
    if (!package.begin(error)) return false;
    if (fixture.input.structures.object_count) {
        if (fixture.input.structures.sample_interval_steps) {
            for (quint64 step : {0U, 2U, 4U, 5U}) if (!package.appendBuildingLoad(fixture.sample(step), error)) return false;
        } else if (!package.appendBuildingLoad(fixture.sample(5), error)) return false;
    }
    return package.appendFrame(fixture.frame(), error) && package.finish({}, error);
}
// Update artifact AND result-index checksums after adversarial changes. Reader
// tests must exercise semantic admission, rather than fail at an old checksum.
bool RebindArtifact(const QString& package, QJsonObject& manifest, const QString& artifactId)
{
    auto artifacts = manifest.value("artifacts").toArray(); QString oldHash, newHash;
    for (qsizetype i = 0; i < artifacts.size(); ++i) {
        auto artifact = artifacts[i].toObject(); if (artifact.value("id").toString() != artifactId) continue;
        oldHash = artifact.value("sha256").toString(); const auto bytes = Read(QDir(package).filePath(artifact.value("path").toString()));
        newHash = Sha(bytes); artifact.insert("sha256", newHash); artifact.insert("size_bytes", bytes.size()); artifacts[i] = artifact;
    }
    if (newHash.isEmpty()) return false;
    auto index = Read(QDir(package).filePath("results/index.v1")); index.replace(oldHash.toLatin1(), newHash.toLatin1());
    if (!Write(QDir(package).filePath("results/index.v1"), index)) return false;
    for (qsizetype i = 0; i < artifacts.size(); ++i) {
        auto artifact = artifacts[i].toObject(); if (artifact.value("id") != QJsonValue("result_index")) continue;
        artifact.insert("sha256", Sha(index)); artifact.insert("size_bytes", index.size()); artifacts[i] = artifact;
    }
    manifest.insert("artifacts", artifacts); return true;
}
}

class TestSolverBuildingLoadOutput : public QObject
{
    Q_OBJECT
private slots:
    void packageRoundTripOwnsGeometryAndLoads();
    void rejectedCallbacksLatchFailure_data();
    void rejectedCallbacksLatchFailure();
    void incompleteScheduleNeverPublishes();
    void finalOnlyAndDisabledRequests();
    void mutatedPackageIsRejected_data();
    void mutatedPackageIsRejected();
    void budgetAndCancellation();
    void oversizedCadenceRejectedBeforeWriting();
};

void TestSolverBuildingLoadOutput::packageRoundTripOwnsGeometryAndLoads()
{
    QTemporaryDir temporary; Fixture fixture; QString error; const auto destination = temporary.filePath("result");
    SolverResultPackage package(destination, "buildings", "fixture", "1", "EPSG:32654", "MSL", fixture.input, 0, 1024 * 1024, 1024 * 1024, {});
    // Neither object/footprint/owners/faces nor root payload is borrowed after
    // construction. Preserve signed zero in the numeric geometry snapshot.
    fixture.object.reference_x = 999; fixture.footprint.fill(999); fixture.depth.fill(999); fixture.owners.fill(0); fixture.faces[0].length = 99;
    fixture.id = "changed";
    QVERIFY2(package.begin(&error), qPrintable(error));
    for (quint64 step : {0U, 2U, 4U, 5U}) {
        fixture.loads = {static_cast<double>(step) + .125, -20, 0, 40, -50, 60};
        QVERIFY2(package.appendBuildingLoad(fixture.sample(step), &error), qPrintable(error));
        fixture.loads.fill(std::numeric_limits<double>::quiet_NaN());
    }
    QVERIFY2(package.appendFrame(fixture.frame(), &error), qPrintable(error));
    QVERIFY2(package.finish({}, &error), qPrintable(error));
    ResultDataset results; QVERIFY2(results.loadRunPackage(destination, "buildings", &error), qPrintable(error));
    const auto loads = results.buildingLoads(); QVERIFY(loads); QCOMPARE(loads->objectIds(), QStringList{"house"});
    QCOMPARE(loads->completedSteps(), QList<quint64>({0, 2, 4, 5})); QCOMPARE(loads->timeSeconds(), QList<double>({0, .5, 1, 1.25}));
    QCOMPARE(loads->values("house", BuildingLoadComponent::ForceX), QList<double>({.125, 2.125, 4.125, 5.125}));
    QCOMPARE(loads->values("house", BuildingLoadComponent::MomentZ), QList<double>({60, 60, 60, 60}));
    QCOMPARE(loads->objectMetadata("house").value("reference_x").toDouble(), 2.5);
    QVERIFY(Read(QDir(destination).filePath("results/building_geometry.v1.json")).contains("\"reference_z\":\"0000000000000080\""));
    const auto csv = temporary.filePath("export.csv"); QVERIFY2(loads->exportCsv(csv, {"house"}, &error), qPrintable(error));
    QVERIFY(Read(csv).startsWith("run_id,manifest_sha256,object_id,geometry_sha256,method,reference_x_m"));
    QVERIFY(Read(csv).contains("Fx_N,Fy_N,Fz_N,Mx_Nm,My_Nm,Mz_Nm\n"));
    results.clear(); QVERIFY(!results.buildingLoads()); QCOMPARE(loads->objectIds(), QStringList{"house"});
}

void TestSolverBuildingLoadOutput::rejectedCallbacksLatchFailure_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"abi", "reserved", "count", "null", "missing-initial", "duplicate", "off-cadence", "skipped", "time", "negative-time", "nan", "fz"}) QTest::newRow(fault) << QString::fromLatin1(fault);
}
void TestSolverBuildingLoadOutput::rejectedCallbacksLatchFailure()
{
    QFETCH(QString, fault); Fixture fixture; QTemporaryDir temporary; QString error;
    SolverBuildingLoadOutput writer(fixture.input, "EPSG:32654", "MSL"); QVERIFY2(writer.begin(temporary.path(), &error), qPrintable(error));
    auto sample = fixture.sample(0);
    if (fault == "abi") sample.struct_size = 0;
    else if (fault == "reserved") sample.reserved = 1;
    else if (fault == "count") sample.object_count = 0;
    else if (fault == "null") sample.values = nullptr;
    else if (fault == "missing-initial") sample = fixture.sample(2);
    else if (fault == "duplicate" || fault == "off-cadence" || fault == "skipped") { QVERIFY(writer.append(sample, &error)); sample = fixture.sample(fault == "duplicate" ? 0 : fault == "off-cadence" ? 1 : 4); }
    else if (fault == "time") sample.time_seconds = .1;
    else if (fault == "negative-time") sample.time_seconds = -1e-17;
    else fixture.loads[fault == "fz" ? 2 : 0] = fault == "fz" ? 1 : std::numeric_limits<double>::quiet_NaN();
    QVERIFY(!writer.append(sample, &error)); QVERIFY(!error.isEmpty()); fixture.loads.fill(0);
    QVERIFY(!writer.append(fixture.sample(2), &error));
    QJsonArray artifacts; QStringList lines; QJsonObject metadata;
    QVERIFY(!writer.finish(artifacts, lines, 0, metadata, &error)); QVERIFY(artifacts.isEmpty()); QVERIFY(lines.isEmpty()); QVERIFY(metadata.isEmpty());
}

void TestSolverBuildingLoadOutput::incompleteScheduleNeverPublishes()
{
    QTemporaryDir temporary; Fixture fixture; QString error; const auto destination = temporary.filePath("incomplete");
    {
        SolverResultPackage package(destination, "buildings", "fixture", "1", "EPSG:32654", "MSL", fixture.input, 0, 1024 * 1024, 1024 * 1024, {});
        QVERIFY(package.begin(&error)); QVERIFY(package.appendBuildingLoad(fixture.sample(0), &error)); QVERIFY(package.appendFrame(fixture.frame(), &error));
        QVERIFY(!package.finish({}, &error)); QVERIFY(error.contains("building load schedule")); QVERIFY(!QFileInfo::exists(destination));
    }
    QCOMPARE(QDir(temporary.path()).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot), QStringList{});
}

void TestSolverBuildingLoadOutput::finalOnlyAndDisabledRequests()
{
    QTemporaryDir temporary; Fixture fixture; QString error; fixture.input.structures.sample_interval_steps = 0;
    QVERIFY2(Create(temporary.filePath("final"), fixture, &error), qPrintable(error));
    BuildingLoadSeries series; QVERIFY2(series.loadRunPackage(temporary.filePath("final"), "buildings", &error), qPrintable(error)); QCOMPARE(series.completedSteps(), QList<quint64>{5});
    fixture.input.structures = {}; fixture.input.structures.struct_size = sizeof(fixture.input.structures);
    fixture.input.base.required_capabilities &= ~(NSKTSH_SOLVER_CAP_RIGID_CELLS | NSKTSH_SOLVER_CAP_OBJECT_LOADS);
    QVERIFY2(Create(temporary.filePath("disabled"), fixture, &error), qPrintable(error));
    ResultDataset disabled; QVERIFY2(disabled.loadRunPackage(temporary.filePath("disabled"), "buildings", &error), qPrintable(error)); QVERIFY(!disabled.buildingLoads());
}

void TestSolverBuildingLoadOutput::mutatedPackageIsRejected_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"strip-request", "downgrade-abi", "wrong-units", "wrong-density", "reorder-components", "cadence", "fz", "geometry-reference", "non-simple-fresh-hash"}) QTest::newRow(fault) << QString::fromLatin1(fault);
}
void TestSolverBuildingLoadOutput::mutatedPackageIsRejected()
{
    QFETCH(QString, fault); QTemporaryDir temporary; Fixture fixture; QString error; const auto destination = temporary.filePath("result");
    QVERIFY2(Create(destination, fixture, &error), qPrintable(error));
    const auto manifestPath = QDir(destination).filePath("run_manifest.json"); auto manifest = QJsonDocument::fromJson(Read(manifestPath)).object();
    auto config = manifest.value("effective_config").toObject(); auto output = config.value("solver_output").toObject();
    if (fault == "strip-request") output.remove("building_load_request");
    else if (fault == "downgrade-abi") output.insert("abi_version", 2);
    else if (fault == "wrong-units" || fault == "wrong-density") {
        auto request = output.value("building_load_request").toObject();
        if (fault == "wrong-units") request.insert("force_units", "kN"); else request.insert("water_density_kg_m3", 1000);
        output.insert("building_load_request", request);
    } else if (fault == "geometry-reference" || fault == "non-simple-fresh-hash") {
        const auto path = QDir(destination).filePath("results/building_geometry.v1.json"); auto geometry = QJsonDocument::fromJson(Read(path)).object();
        auto objects = geometry.value("objects").toArray(); auto object = objects[0].toObject();
        if (fault == "geometry-reference") object.insert("reference_x", "0000000000000840");
        else {
            // A nonzero-area self-intersection, with a freshly valid numerical
            // digest and ledger. Only polygon semantics should reject it.
            fixture.footprint = {2.1, 2.1, 2.9, 2.9, 2.1, 2.9, 2.8, 2.1}; fixture.rehash();
            QVERIFY(!fixture.hash.isEmpty()); QVERIFY(QString::fromLatin1(fixture.hash) != geometry.value("geometry_sha256").toString());
            QJsonArray footprint; for (double coordinate : fixture.footprint) footprint.append(Bits(coordinate));
            object.insert("footprint_xy", footprint); geometry.insert("geometry_sha256", QString::fromLatin1(fixture.hash));
            auto request = output.value("building_load_request").toObject(); request.insert("geometry_sha256", QString::fromLatin1(fixture.hash));
            output.insert("building_load_request", request);
        }
        objects[0] = object;
        geometry.insert("objects", objects); QVERIFY(Write(path, QJsonDocument(geometry).toJson(QJsonDocument::Compact))); QVERIFY(RebindArtifact(destination, manifest, "building_geometry"));
    } else {
        const auto path = QDir(destination).filePath("results/building_loads.csv"); auto csv = Read(path);
        if (fault == "reorder-components") csv.replace("house_Fx_N,house_Fy_N", "house_Fy_N,house_Fx_N");
        else if (fault == "cadence") csv.replace("2,0.5,", "3,0.75,");
        else { auto lines = csv.split('\n'); auto fields = lines[1].split(','); fields[4] = "1"; lines[1] = fields.join(','); csv = lines.join('\n'); }
        QVERIFY(Write(path, csv)); QVERIFY(RebindArtifact(destination, manifest, "building_load_timeseries"));
    }
    config.insert("solver_output", output); manifest.insert("effective_config", config); QVERIFY(Write(manifestPath, QJsonDocument(manifest).toJson(QJsonDocument::Compact)));
    BuildingLoadSeries reader; QVERIFY(!reader.loadRunPackage(destination, "buildings", &error)); QVERIFY2(!error.isEmpty(), qPrintable(fault));
    ResultDataset admitted; QVERIFY(!admitted.loadRunPackage(destination, "buildings", &error)); QVERIFY(!admitted.buildingLoads());
}

void TestSolverBuildingLoadOutput::budgetAndCancellation()
{
    Fixture fixture; QTemporaryDir temporary; QString error;
    { SolverBuildingLoadOutput writer(fixture.input, "EPSG:32654", "MSL", 16); QVERIFY(!writer.begin(temporary.path(), &error)); QVERIFY(error.contains("byte limit")); }
    QTemporaryDir second;
    SolverBuildingLoadOutput cancelled(fixture.input, "EPSG:32654", "MSL"); LoadControl control; control.cancelled = [] { return true; };
    QVERIFY(!cancelled.begin(second.path(), &error, control)); QVERIFY(QDir(second.path()).entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
}

void TestSolverBuildingLoadOutput::oversizedCadenceRejectedBeforeWriting()
{
    Fixture fixture; fixture.input.base.base.steps = BuildingLoadSeries::MaximumSamples;
    fixture.input.structures.sample_interval_steps = 1; QTemporaryDir temporary; QString error;
    SolverBuildingLoadOutput writer(fixture.input, "EPSG:32654", "MSL");
    QVERIFY(!writer.begin(temporary.path(), &error)); QVERIFY(error.contains("100000 sample"));
    QVERIFY(QDir(temporary.path()).entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
    Fixture many; std::array<QByteArray, 10> ids; std::array<nsktsh_solver_object_v3, 10> objects;
    for (size_t i = 0; i < objects.size(); ++i) {
        ids[i] = QByteArray("house-") + QByteArray::number(i); objects[i] = many.object;
        objects[i].id = {ids[i].constData(), static_cast<uint64_t>(ids[i].size())};
    }
    many.input.structures.objects = objects.data(); many.input.structures.object_count = objects.size();
    many.input.base.base.steps = BuildingLoadSeries::MaximumSamples - 1; many.input.structures.sample_interval_steps = 1; many.rehash();
    SolverBuildingLoadOutput scalarLimit(many.input, "EPSG:32654", "MSL");
    QVERIFY(!scalarLimit.begin(temporary.path(), &error)); QVERIFY(error.contains("4000000 scalar"));
}

QTEST_GUILESS_MAIN(TestSolverBuildingLoadOutput)
#include "TestSolverBuildingLoadOutput.moc"
