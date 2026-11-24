#include "model/PreparedResultGeometry.h"
#include "model/ResultDataset.h"
#include "model/TerminalRunManifest.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"

#include <QCryptographicHash>
#include <QAction>
#include <QDir>
#include <QFile>
#include <QGraphicsPathItem>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>

namespace {

QByteArray Mesh()
{
    // Deliberately off-centre interior vertex: a regular-grid reconstruction
    // would produce a different set of edges and fail the geometry assertion.
    return QByteArrayLiteral(
        "$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$PhysicalNames\n5\n"
        "1 1 \"bottom\"\n1 2 \"right\"\n1 3 \"top\"\n1 4 \"left\"\n2 5 \"domain\"\n$EndPhysicalNames\n"
        "$Nodes\n5\n1 10 20 0\n2 12 20 0\n3 12 22 0\n4 10 22 0\n5 10.75 21.25 0\n$EndNodes\n"
        "$Elements\n8\n1 1 2 1 1 1 2\n2 1 2 2 2 2 3\n3 1 2 3 3 3 4\n4 1 2 4 4 4 1\n"
        "5 2 2 5 5 1 2 5\n6 2 2 5 5 2 3 5\n7 2 2 5 5 3 4 5\n8 2 2 5 5 4 1 5\n$EndElements\n");
}

QByteArray RefinedMesh()
{
    // Bisect the bottom triangle with a real additional boundary vertex.
    return QByteArrayLiteral(
        "$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$PhysicalNames\n5\n"
        "1 1 \"bottom\"\n1 2 \"right\"\n1 3 \"top\"\n1 4 \"left\"\n2 5 \"domain\"\n$EndPhysicalNames\n"
        "$Nodes\n6\n1 10 20 0\n2 12 20 0\n3 12 22 0\n4 10 22 0\n5 10.75 21.25 0\n6 11 20 0\n$EndNodes\n"
        "$Elements\n10\n1 1 2 1 1 1 6\n2 1 2 1 1 6 2\n3 1 2 2 2 2 3\n4 1 2 3 3 3 4\n5 1 2 4 4 4 1\n"
        "6 2 2 5 5 1 6 5\n7 2 2 5 5 6 2 5\n8 2 2 5 5 2 3 5\n9 2 2 5 5 3 4 5\n10 2 2 5 5 4 1 5\n$EndElements\n");
}

QString Hash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QJsonObject Root()
{
    return {{QStringLiteral("columns"), 2}, {QStringLiteral("rows"), 2},
        {QStringLiteral("xllcorner"), 10}, {QStringLiteral("yllcorner"), 20},
        {QStringLiteral("cell_size"), 1}, {QStringLiteral("orientation"), QStringLiteral("north_to_south")}};
}

QJsonObject Descriptor()
{
    return {{QStringLiteral("schema_version"), 1},
        {QStringLiteral("kind"), QStringLiteral("nsktsh-prepared-result-geometry")},
        {QStringLiteral("mesh_artifact_id"), QStringLiteral("computational_mesh")},
        {QStringLiteral("mesh_sha256"), Hash(Mesh())},
        {QStringLiteral("projection_method"), QStringLiteral("dg_p2_root_cell_center")},
        {QStringLiteral("result_orientation"), QStringLiteral("x_rows_y_columns")},
        {QStringLiteral("raster_y_direction"), QStringLiteral("south_to_north")},
        {QStringLiteral("root"), Root()}};
}

QJsonObject Artifact(const QString& id, const QString& path, const QByteArray& bytes,
                     const QJsonArray& shape = {1}, const QString& dtype = QStringLiteral("utf8"))
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("path"), path},
        {QStringLiteral("sha256"), Hash(bytes)}, {QStringLiteral("shape"), shape},
        {QStringLiteral("dtype"), dtype}, {QStringLiteral("size_bytes"), static_cast<double>(bytes.size())},
        {QStringLiteral("required"), true}, {QStringLiteral("media_type"), QStringLiteral("text/plain")}};
}

QByteArray HierarchyCells(const QJsonObject& descriptor)
{
    QByteArray csv("level_id,parent_id,column,north_row,x_m,y_m,cell_size_m,elevation_m,active,area_m2\n");
    const auto levels = descriptor.value(QStringLiteral("levels")).toArray();
    for (const auto& value : levels) {
        const auto level = value.toObject();
        const QString id = level.value(QStringLiteral("id")).toString();
        const QString parent = level.value(QStringLiteral("parent_id")).toString();
        const int columns = level.value(QStringLiteral("columns")).toInt();
        const int rows = level.value(QStringLiteral("rows")).toInt();
        const double cell = level.value(QStringLiteral("cell_size")).toDouble();
        for (int row = 0; row < rows; ++row) {
            for (int column = 0; column < columns; ++column) {
                const double x = level.value(QStringLiteral("xllcorner")).toDouble() + (column + 0.5) * cell;
                const double y = level.value(QStringLiteral("yllcorner")).toDouble() + (rows - row - 0.5) * cell;
                int active = 1;
                for (const auto& other : levels) {
                    const auto child = other.toObject();
                    if (child.value(QStringLiteral("parent_id")).toString() != id) continue;
                    const double childX = child.value(QStringLiteral("xllcorner")).toDouble();
                    const double childY = child.value(QStringLiteral("yllcorner")).toDouble();
                    const double size = child.value(QStringLiteral("cell_size")).toDouble();
                    if (x >= childX && x < childX + child.value(QStringLiteral("columns")).toInt() * size &&
                        y >= childY && y < childY + child.value(QStringLiteral("rows")).toInt() * size) active = 0;
                }
                csv += QStringLiteral("%1,%2,%3,%4,%5,%6,%7,-2,%8,%9\n")
                    .arg(id, parent).arg(column).arg(row).arg(x, 0, 'g', 17).arg(y, 0, 'g', 17)
                    .arg(cell, 0, 'g', 17).arg(active).arg(cell * cell, 0, 'g', 17).toUtf8();
            }
        }
    }
    return csv;
}

QString Package(const QString& parent, const QString& name, const QJsonObject& descriptor = Descriptor(),
                const QByteArray& mesh = {})
{
    const QString path = QDir(parent).filePath(name);
    if (!QDir().mkpath(path)) return {};
    const int columns = descriptor.isEmpty() ? 2 : descriptor.value(QStringLiteral("root")).toObject().value(QStringLiteral("columns")).toInt(2);
    const int rows = descriptor.isEmpty() ? 2 : descriptor.value(QStringLiteral("root")).toObject().value(QStringLiteral("rows")).toInt(2);
    QByteArray matrix;
    for (int x = 0; x < columns; ++x) {
        for (int y = 0; y < rows; ++y) {
            if (y > 0) matrix += ' ';
            matrix += QByteArray::number(10 * (x + 1) + y);
        }
        matrix += '\n';
    }
    const QByteArray index = QStringLiteral(
        "NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=1\n"
        "dataset.0.id=state_eta\ndataset.0.artifact_id=state_eta\n"
        "dataset.0.dataset_type=water_surface_elevation\ndataset.0.timestep=1\ndataset.0.time_seconds=0.1\n"
        "dataset.0.rows=%3\ndataset.0.columns=%4\ndataset.0.orientation=x_rows_y_columns\n"
        "dataset.0.dtype=float64\ndataset.0.units=m\ndataset.0.horizontal_crs=cartesian\n"
        "dataset.0.vertical_datum=MSL\ndataset.0.sha256=%2\n").arg(name, Hash(matrix)).arg(columns).arg(rows).toUtf8();
    const QByteArray descriptorBytes = QJsonDocument(descriptor).toJson(QJsonDocument::Compact);
    const bool hierarchy = descriptor.value(QStringLiteral("projection_method")).toString() == QStringLiteral("fv_leaf_area_average");
    const QByteArray native = mesh.isEmpty() ? (hierarchy ? HierarchyCells(descriptor) : Mesh()) : mesh;
    const QString sourceId = hierarchy ? QStringLiteral("hierarchy_geometry") : QStringLiteral("computational_mesh");
    QJsonArray artifacts{
        Artifact(QStringLiteral("state_eta"), QStringLiteral("eta.txt"), matrix, {columns, rows}, QStringLiteral("float64-text-matrix")),
        Artifact(QStringLiteral("result_index"), QStringLiteral("index.v1"), index, {1}, QStringLiteral("result-index-v1")),
        Artifact(sourceId, QStringLiteral("native.msh"), native)};
    if (!descriptor.isEmpty()) artifacts.append(Artifact(QStringLiteral("prepared_result_geometry"),
        QStringLiteral("geometry.json"), descriptorBytes));
    const QJsonObject manifest{
        {QStringLiteral("schema_version"), 1}, {QStringLiteral("run_id"), name},
        {QStringLiteral("build"), QJsonObject{}}, {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("effective_config"), QJsonObject{}}, {QStringLiteral("artifacts"), artifacts},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-10-22T00:00:00Z")},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-10-22T00:00:01Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{{QStringLiteral("status"), QStringLiteral("completed")},
            {QStringLiteral("code"), QStringLiteral("completed")}, {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("fixture")}, {QStringLiteral("details"), QJsonArray{}}}}};
    if (!Write(QDir(path).filePath(QStringLiteral("eta.txt")), matrix) ||
        !Write(QDir(path).filePath(QStringLiteral("index.v1")), index) ||
        !Write(QDir(path).filePath(QStringLiteral("native.msh")), native) ||
        !Write(QDir(path).filePath(QStringLiteral("geometry.json")), descriptorBytes) ||
        !Write(QDir(path).filePath(QStringLiteral("run_manifest.json")), QJsonDocument(manifest).toJson(QJsonDocument::Compact))) return {};
    return path;
}

QJsonObject HierarchyDescriptor()
{
    QJsonObject root = Root();
    root.insert(QStringLiteral("columns"), 4);
    root.insert(QStringLiteral("rows"), 4);
    root.insert(QStringLiteral("id"), QStringLiteral("root"));
    root.insert(QStringLiteral("parent_id"), QString());
    QJsonObject child = root;
    child.insert(QStringLiteral("id"), QStringLiteral("child"));
    child.insert(QStringLiteral("parent_id"), QStringLiteral("root"));
    child.insert(QStringLiteral("cell_size"), 0.5);
    child.insert(QStringLiteral("xllcorner"), 11);
    child.insert(QStringLiteral("yllcorner"), 21);
    QJsonObject grandchild = child;
    grandchild.insert(QStringLiteral("id"), QStringLiteral("grandchild"));
    grandchild.insert(QStringLiteral("parent_id"), QStringLiteral("child"));
    grandchild.insert(QStringLiteral("cell_size"), 0.25);
    grandchild.insert(QStringLiteral("xllcorner"), 11.5);
    grandchild.insert(QStringLiteral("yllcorner"), 21.5);
    QJsonObject descriptor = Descriptor();
    descriptor.remove(QStringLiteral("mesh_artifact_id"));
    descriptor.remove(QStringLiteral("mesh_sha256"));
    descriptor.insert(QStringLiteral("hierarchy_geometry_artifact_id"), QStringLiteral("hierarchy_geometry"));
    descriptor.insert(QStringLiteral("projection_method"), QStringLiteral("fv_leaf_area_average"));
    descriptor.insert(QStringLiteral("root"), root);
    descriptor.insert(QStringLiteral("levels"), QJsonArray{root, child, grandchild});
    descriptor.insert(QStringLiteral("hierarchy_geometry_sha256"), Hash(HierarchyCells(descriptor)));
    return descriptor;
}

QJsonObject EpochDescriptor(const bool coarsened = false)
{
    QJsonObject descriptor = Descriptor();
    descriptor.insert(QStringLiteral("schema_version"), 2);
    descriptor.insert(QStringLiteral("projection_method"), QStringLiteral("dg_p1_root_cell_center"));
    descriptor.insert(QStringLiteral("projection_edge_rule"), QStringLiteral("lowest_element_index"));
    QJsonArray epochs;
    const int count = coarsened ? 3 : 2;
    for (int index = 0; index < count; ++index) {
        epochs.append(QJsonObject{{QStringLiteral("first_step"), index * 5},
            {QStringLiteral("time_seconds"), index * 0.5},
            {QStringLiteral("mesh_artifact_id"), QStringLiteral("computational_mesh_epoch_%1").arg(index)},
            {QStringLiteral("mesh_sha256"), Hash(index == 1 ? RefinedMesh() : Mesh())}});
    }
    descriptor.insert(QStringLiteral("epochs"), epochs);
    descriptor.insert(QStringLiteral("mesh_artifact_id"), epochs.last().toObject().value(QStringLiteral("mesh_artifact_id")));
    descriptor.insert(QStringLiteral("mesh_sha256"), epochs.last().toObject().value(QStringLiteral("mesh_sha256")));
    return descriptor;
}

QString EpochPackage(const QString& parent, const QString& name, const QJsonObject& descriptor = EpochDescriptor())
{
    const QString path = Package(parent, name, descriptor,
        descriptor.value(QStringLiteral("epochs")).toArray().size() == 3 ? Mesh() : RefinedMesh());
    if (path.isEmpty()) return {};
    QFile file(QDir(path).filePath(QStringLiteral("run_manifest.json")));
    if (!file.open(QIODevice::ReadOnly)) return {};
    QJsonObject manifest = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    QJsonArray artifacts;
    for (const auto& value : manifest.value(QStringLiteral("artifacts")).toArray()) {
        const QString id = value.toObject().value(QStringLiteral("id")).toString();
        if (id != QStringLiteral("state_eta") && id != QStringLiteral("result_index")) artifacts.append(value);
    }
    // Fixture artifacts are independent of the potentially corrupted descriptor:
    // invalid timeline cases must not silently repair their expected SHA or IDs.
    for (int epoch = 0; epoch < 3; ++epoch) {
        const QByteArray mesh = epoch == 1 ? RefinedMesh() : Mesh();
        const QString id = QStringLiteral("computational_mesh_epoch_%1").arg(epoch);
        const QString relative = QStringLiteral("epoch-%1.msh").arg(epoch);
        if (!Write(QDir(path).filePath(relative), mesh)) return {};
        artifacts.append(Artifact(id, relative, mesh));
    }
    QStringList lines{QStringLiteral("NSKTSH-RESULT-INDEX-V1"), QStringLiteral("schema_version=1"),
        QStringLiteral("run_id=%1").arg(name), QStringLiteral("dataset_count=3")};
    const QByteArray matrix("10 11\n20 21\n");
    for (int index = 0; index < 3; ++index) {
        const int step = index * 5;
        const QString id = index == 2 ? QStringLiteral("state_eta") : QStringLiteral("snapshot_eta_%1").arg(step);
        const QString relative = id + QStringLiteral(".txt");
        if (!Write(QDir(path).filePath(relative), matrix)) return {};
        artifacts.append(Artifact(id, relative, matrix, {2, 2}, QStringLiteral("float64-text-matrix")));
        const QString prefix = QStringLiteral("dataset.%1.").arg(index);
        lines.append({prefix + QStringLiteral("id=") + id, prefix + QStringLiteral("artifact_id=") + id,
            prefix + QStringLiteral("dataset_type=water_surface_elevation"), prefix + QStringLiteral("timestep=%1").arg(step),
            prefix + QStringLiteral("time_seconds=%1").arg(index * 0.5, 0, 'g', 17),
            prefix + QStringLiteral("rows=2"), prefix + QStringLiteral("columns=2"),
            prefix + QStringLiteral("orientation=x_rows_y_columns"), prefix + QStringLiteral("dtype=float64"),
            prefix + QStringLiteral("units=m"), prefix + QStringLiteral("horizontal_crs=cartesian"),
            prefix + QStringLiteral("vertical_datum=MSL"), prefix + QStringLiteral("sha256=") + Hash(matrix)});
    }
    const QByteArray indexBytes = (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    artifacts.append(Artifact(QStringLiteral("result_index"), QStringLiteral("index.v1"), indexBytes, {3}, QStringLiteral("result-index-v1")));
    manifest.insert(QStringLiteral("artifacts"), artifacts);
    return Write(QDir(path).filePath(QStringLiteral("index.v1")), indexBytes) &&
        Write(QDir(path).filePath(QStringLiteral("run_manifest.json")), QJsonDocument(manifest).toJson(QJsonDocument::Compact))
        ? path : QString();
}

} // namespace

class PreparedResultGeometryTests : public QObject
{
    Q_OBJECT
private slots:
    void nativeTrianglesAndRegisteredRaster();
    void corruptGeometryPreservesPreviousAdmission();
    void geometryRechecksMeshAfterManifestAdmission();
    void hierarchyOutlinesAndParentValidation();
    void oldPackagesKeepOriginalOrientation();
    void rendererUsesNativeEdgesAndToggle();
    void epochsSelectActualMeshAtFrameBoundary();
    void coarseningSharesRetainedGeometry();
    void invalidEpochTimelinePreservesLoadedPackage_data();
    void invalidEpochTimelinePreservesLoadedPackage();
    void epochTamperAndCancellationRejectAtomically();
    void schemaThreeKeepsIndependentSpacingAndP0Projection();
    void squareHierarchyCannotDeclareAnisotropicRasterRegistration();
};

void PreparedResultGeometryTests::squareHierarchyCannotDeclareAnisotropicRasterRegistration()
{
    QTemporaryDir root;
    auto descriptor = HierarchyDescriptor(); QString error; ResultDataset result;
    QVERIFY2(result.loadRunPackage(Package(root.path(), "square-hierarchy", descriptor), {}, &error), qPrintable(error));
    const auto prior = result.preparedGeometry();
    descriptor.insert("schema_version", 3);
    auto registration = descriptor.value("root").toObject();
    registration.remove("cell_size"); registration.insert("spacing_x", 1); registration.insert("spacing_y", 2);
    descriptor.insert("root", registration);
    // Native cell CSV and its terminal SHA remain self-consistent; the
    // hierarchy's single cell_size cannot describe this anisotropic raster.
    const QString path = Package(root.path(), "anisotropic-hierarchy", descriptor);
    const auto manifest = TerminalRunManifest::load(path, {});
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QVERIFY(!result.loadRunPackage(path, {}, &error));
    QVERIFY(!error.isEmpty()); QCOMPARE(result.preparedGeometry(), prior);
}

void PreparedResultGeometryTests::schemaThreeKeepsIndependentSpacingAndP0Projection()
{
    QTemporaryDir root;
    QByteArray mesh = Mesh();
    mesh.replace("2 12 20 0\n", "2 14 20 0\n");
    mesh.replace("3 12 22 0\n", "3 14 22 0\n");
    mesh.replace("5 10.75 21.25 0\n", "5 11.5 21.25 0\n");
    auto descriptor = Descriptor(); descriptor.insert("schema_version", 3);
    descriptor.insert("mesh_sha256", Hash(mesh)); descriptor.insert("projection_method", "dg_p0_root_cell_center");
    descriptor.insert("projection_edge_rule", "lowest_element_index");
    auto registration = Root(); registration.remove("cell_size"); registration.insert("spacing_x", 2); registration.insert("spacing_y", 1);
    descriptor.insert("root", registration);
    descriptor.insert("epochs", QJsonArray{QJsonObject{{"first_step", 0}, {"time_seconds", 0},
        {"mesh_artifact_id", "computational_mesh"}, {"mesh_sha256", Hash(mesh)}}});
    const QString path = Package(root.path(), "anisotropic", descriptor, mesh);
    ResultDataset result; QString error;
    QVERIFY2(result.loadRunPackage(path, {}, &error), qPrintable(error));
    const auto geometry = result.preparedGeometry(); QVERIFY(geometry);
    QCOMPARE(geometry->spacingX(), 2.0); QCOMPARE(geometry->spacingY(), 1.0); QCOMPARE(geometry->cellSize(), 2.0);
    QCOMPARE(geometry->scenePoint(14, 22), QPointF(2, 0));
    QCOMPARE(geometry->scenePoint(11.5, 21.25), QPointF(0.75, 0.75));
    QCOMPARE(geometry->projectionMethod(), QStringLiteral("dg_p0_root_cell_center"));
    auto invalid = descriptor; registration.insert("spacing_y", 0); invalid.insert("root", registration);
    const auto prior = result.preparedGeometry();
    QVERIFY(!result.loadRunPackage(Package(root.path(), "invalid-spacing", invalid, mesh), {}, &error));
    QCOMPARE(result.preparedGeometry(), prior);
}

void PreparedResultGeometryTests::nativeTrianglesAndRegisteredRaster()
{
    QTemporaryDir root;
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(Package(root.path(), QStringLiteral("mesh")), {}, &error), qPrintable(error));
    const auto geometry = dataset.preparedGeometry();
    QVERIFY(geometry);
    QCOMPARE(geometry->triangleCount(), 4);
    QCOMPARE(geometry->edges().size(), 8);
    QCOMPARE(geometry->scenePoint(10.75, 21.25), QPointF(0.75, 0.75));
    QVERIFY(std::any_of(geometry->edges().cbegin(), geometry->edges().cend(), [](const QLineF& line) {
        return line.p1() == QPointF(0.75, 0.75) || line.p2() == QPointF(0.75, 0.75);
    }));
    const auto frame = dataset.frame(QStringLiteral("state_eta"));
    QVERIFY(frame);
    QCOMPARE(frame->value(0, 0), 11.0);
    QCOMPARE(frame->value(0, 1), 21.0);
    QCOMPARE(frame->value(1, 0), 10.0);
    ResultDataset adopted;
    QVERIFY2(adopted.moveAdmittedDataFrom(dataset, &error), qPrintable(error));
    QCOMPARE(adopted.preparedGeometry(), geometry);
    QVERIFY(!dataset.preparedGeometry());
    adopted.clear();
    QVERIFY(!adopted.preparedGeometry());
}

void PreparedResultGeometryTests::corruptGeometryPreservesPreviousAdmission()
{
    QTemporaryDir root;
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(Package(root.path(), QStringLiteral("good")), {}, &error), qPrintable(error));
    const auto previous = dataset.preparedGeometry();
    QJsonObject descriptor = Descriptor();
    descriptor.insert(QStringLiteral("mesh_sha256"), QString(64, QLatin1Char('0')));
    QVERIFY(!dataset.loadRunPackage(Package(root.path(), QStringLiteral("bad-sha"), descriptor), {}, &error));
    QCOMPARE(dataset.runId(), QStringLiteral("good"));
    QCOMPARE(dataset.preparedGeometry(), previous);
    descriptor = Descriptor();
    descriptor.remove(QStringLiteral("raster_y_direction"));
    QVERIFY(!dataset.loadRunPackage(Package(root.path(), QStringLiteral("bad-direction"), descriptor), {}, &error));
    descriptor = Descriptor();
    QJsonObject registration = Root();
    registration.insert(QStringLiteral("columns"), 3);
    descriptor.insert(QStringLiteral("root"), registration);
    QVERIFY(!dataset.loadRunPackage(Package(root.path(), QStringLiteral("bad-extent"), descriptor), {}, &error));
    QCOMPARE(dataset.preparedGeometry(), previous);
}

void PreparedResultGeometryTests::geometryRechecksMeshAfterManifestAdmission()
{
    QTemporaryDir root;
    const QString path = Package(root.path(), QStringLiteral("tamper"));
    const auto manifest = TerminalRunManifest::load(path, {});
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QByteArray mesh = Mesh();
    mesh.replace("10.75", "10.85");
    QVERIFY(Write(QDir(path).filePath(QStringLiteral("native.msh")), mesh));
    std::shared_ptr<const PreparedResultGeometry> geometry;
    QString error;
    QVERIFY(!PreparedResultGeometry::load(manifest, geometry, &error));
    QVERIFY(!geometry);
    QVERIFY(error.contains(QStringLiteral("checksum")));
}

void PreparedResultGeometryTests::hierarchyOutlinesAndParentValidation()
{
    QTemporaryDir root;
    ResultDataset dataset;
    QString error;
    QJsonObject descriptor = HierarchyDescriptor();
    QVERIFY2(dataset.loadRunPackage(Package(root.path(), QStringLiteral("hierarchy"), descriptor), {}, &error), qPrintable(error));
    QCOMPARE(dataset.preparedGeometry()->hierarchyLevelCount(), 3);
    QCOMPARE(dataset.preparedGeometry()->edges().size(), 12);
    QJsonArray levels = descriptor.value(QStringLiteral("levels")).toArray();
    QJsonObject child = levels.at(1).toObject();
    child.insert(QStringLiteral("parent_id"), QStringLiteral("unknown"));
    levels.replace(1, child);
    descriptor.insert(QStringLiteral("levels"), levels);
    descriptor.insert(QStringLiteral("hierarchy_geometry_sha256"), Hash(HierarchyCells(descriptor)));
    QVERIFY(!dataset.loadRunPackage(Package(root.path(), QStringLiteral("bad-parent"), descriptor), {}, &error));
    QVERIFY2(error.contains(QStringLiteral("parent")), qPrintable(error));
    QCOMPARE(dataset.runId(), QStringLiteral("hierarchy"));
    descriptor = HierarchyDescriptor();
    QByteArray cells = HierarchyCells(descriptor);
    cells.replace("root,,0,0,10.5,23.5", "root,,0,0,10.6,23.5");
    descriptor.insert(QStringLiteral("hierarchy_geometry_sha256"), Hash(cells));
    QVERIFY(!dataset.loadRunPackage(Package(root.path(), QStringLiteral("false-native-cell"), descriptor, cells), {}, &error));
    QVERIFY2(error.contains(QStringLiteral("disagree")), qPrintable(error));
    QCOMPARE(dataset.runId(), QStringLiteral("hierarchy"));
}

void PreparedResultGeometryTests::oldPackagesKeepOriginalOrientation()
{
    QTemporaryDir root;
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(Package(root.path(), QStringLiteral("legacy"), {}), {}, &error), qPrintable(error));
    QVERIFY(!dataset.preparedGeometry());
    QCOMPARE(dataset.frame(QStringLiteral("state_eta"))->value(0, 0), 10.0);
    QCOMPARE(dataset.frame(QStringLiteral("state_eta"))->value(1, 0), 11.0);
}

void PreparedResultGeometryTests::rendererUsesNativeEdgesAndToggle()
{
    QTemporaryDir root;
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(Package(root.path(), QStringLiteral("render")), {}, &error), qPrintable(error));
    GridViewerWidget viewer;
    GridScene& scene = *viewer.scene();
    WorkspaceRasterLayerPresentation layer;
    layer.id = QStringLiteral("eta");
    layer.frame = dataset.frame(QStringLiteral("state_eta"));
    layer.geometry = dataset.preparedGeometry();
    QVERIFY2(scene.setWorkspaceRasterLayers({layer}, &error), qPrintable(error));
    const auto countGeometry = [&scene]() {
        int count = 0;
        for (const auto* item : scene.items()) {
            if (item->data(0).toString() == QStringLiteral("prepared-result-geometry")) ++count;
        }
        return count;
    };
    QCOMPARE(countGeometry(), 0);
    auto* toggle = viewer.findChild<QAction*>(QStringLiteral("computationalMeshToggle"));
    QVERIFY(toggle);
    toggle->setChecked(true);
    QCOMPARE(countGeometry(), 1);
    bool offCentreVertex = false;
    for (const auto* item : scene.items()) {
        const auto* path = qgraphicsitem_cast<const QGraphicsPathItem*>(item);
        if (!path) continue;
        for (int index = 0; index < path->path().elementCount(); ++index) {
            const auto element = path->path().elementAt(index);
            if (element.x == 0.75 && element.y == 0.75) offCentreVertex = true;
        }
    }
    QVERIFY(offCentreVertex);
    toggle->setChecked(false);
    QCOMPARE(countGeometry(), 0);
    toggle->setChecked(true);
    scene.clearWorkspaceRasterLayers();
    QCOMPARE(countGeometry(), 0);
}

void PreparedResultGeometryTests::epochsSelectActualMeshAtFrameBoundary()
{
    QTemporaryDir root;
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(EpochPackage(root.path(), QStringLiteral("epochs")), {}, &error), qPrintable(error));
    const auto timeline = dataset.preparedGeometryTimeline();
    QVERIFY(timeline);
    QCOMPARE(timeline->epochs().size(), 2);
    const auto initial = dataset.preparedGeometryForTimestep(0);
    const auto refined = dataset.preparedGeometryForTimestep(5);
    QVERIFY(initial);
    QVERIFY(refined);
    QVERIFY(initial != refined);
    QCOMPARE(initial->triangleCount(), 4);
    QCOMPARE(refined->triangleCount(), 5);
    QCOMPARE(initial->edges().size(), 8);
    QCOMPARE(refined->edges().size(), 10);
    QCOMPARE(dataset.preparedGeometryForTimestep(4), initial);
    QCOMPARE(dataset.preparedGeometryForTimestep(6), refined);
    QCOMPARE(dataset.preparedGeometry(), refined);
    QCOMPARE(dataset.frame(QStringLiteral("snapshot_eta_0"))->value(0, 0), 11.0);
    QCOMPARE(dataset.frame(QStringLiteral("snapshot_eta_5"))->value(0, 0), 11.0);

    GridViewerWidget viewer;
    auto* toggle = viewer.findChild<QAction*>(QStringLiteral("computationalMeshToggle"));
    QVERIFY(toggle);
    toggle->setChecked(true);
    const auto hasRefinementVertex = [&viewer]() {
        for (const auto* item : viewer.scene()->items()) {
            if (item->data(0).toString() != QStringLiteral("prepared-result-geometry")) continue;
            const auto* path = qgraphicsitem_cast<const QGraphicsPathItem*>(item);
            if (!path) continue;
            for (int index = 0; index < path->path().elementCount(); ++index) {
                const auto vertex = path->path().elementAt(index);
                if (vertex.x == 1.0 && vertex.y == 2.0) return true;
            }
        }
        return false;
    };
    WorkspaceRasterLayerPresentation layer;
    layer.id = QStringLiteral("epoch-view");
    layer.frame = dataset.frame(QStringLiteral("snapshot_eta_0"));
    layer.geometry = dataset.preparedGeometryForTimestep(static_cast<quint64>(layer.frame->timestep));
    QVERIFY2(viewer.scene()->setWorkspaceRasterLayers({layer}, &error), qPrintable(error));
    QVERIFY(!hasRefinementVertex());
    layer.frame = dataset.frame(QStringLiteral("snapshot_eta_5"));
    layer.geometry = dataset.preparedGeometryForTimestep(static_cast<quint64>(layer.frame->timestep));
    QVERIFY2(viewer.scene()->setWorkspaceRasterLayers({layer}, &error), qPrintable(error));
    QVERIFY(hasRefinementVertex());
}

void PreparedResultGeometryTests::coarseningSharesRetainedGeometry()
{
    QTemporaryDir root;
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(EpochPackage(root.path(), QStringLiteral("coarsened"), EpochDescriptor(true)), {}, &error), qPrintable(error));
    const auto initial = dataset.preparedGeometryForTimestep(0);
    const auto refined = dataset.preparedGeometryForTimestep(5);
    const auto coarsened = dataset.preparedGeometryForTimestep(10);
    QCOMPARE(initial->triangleCount(), 4);
    QCOMPARE(refined->triangleCount(), 5);
    QCOMPARE(coarsened->triangleCount(), 4);
    QVERIFY(initial->sourceArtifactId() != coarsened->sourceArtifactId());
    QCOMPARE(initial->sourceSha256(), coarsened->sourceSha256());
    QCOMPARE(initial->edges().constData(), coarsened->edges().constData());
    QCOMPARE(dataset.preparedGeometryTimeline()->retainedEdgeBytes(), quint64(18 * sizeof(QLineF)));
    ResultDataset moved;
    QVERIFY2(moved.moveAdmittedDataFrom(dataset, &error), qPrintable(error));
    QCOMPARE(moved.preparedGeometryForTimestep(5), refined);
    QVERIFY(!dataset.preparedGeometryTimeline());
    moved.clear();
    QVERIFY(!moved.preparedGeometryForTimestep(0));
}

void PreparedResultGeometryTests::invalidEpochTimelinePreservesLoadedPackage_data()
{
    QTest::addColumn<QString>("mutation");
    for (const char* mutation : {"duplicate_step", "out_of_order", "duplicate_time", "bad_hash", "duplicate_artifact",
        "final_binding", "missing_zero", "epoch_registration", "too_many", "future_epoch", "sample_time"}) {
        QTest::newRow(mutation) << QString::fromLatin1(mutation);
    }
}

void PreparedResultGeometryTests::invalidEpochTimelinePreservesLoadedPackage()
{
    QFETCH(QString, mutation);
    QTemporaryDir root;
    ResultDataset dataset;
    QString error;
    QVERIFY2(dataset.loadRunPackage(EpochPackage(root.path(), QStringLiteral("good")), {}, &error), qPrintable(error));
    const auto previous = dataset.preparedGeometryTimeline();
    QJsonObject descriptor = EpochDescriptor(mutation == QStringLiteral("out_of_order"));
    auto epochs = descriptor.value(QStringLiteral("epochs")).toArray();
    auto first = epochs.first().toObject();
    auto second = epochs.at(1).toObject();
    if (mutation == QStringLiteral("duplicate_step")) second.insert(QStringLiteral("first_step"), 0);
    if (mutation == QStringLiteral("out_of_order")) second.insert(QStringLiteral("first_step"), 11);
    if (mutation == QStringLiteral("duplicate_time")) second.insert(QStringLiteral("time_seconds"), 0);
    if (mutation == QStringLiteral("bad_hash")) second.insert(QStringLiteral("mesh_sha256"), QString(64, QLatin1Char('0')));
    if (mutation == QStringLiteral("duplicate_artifact")) second.insert(QStringLiteral("mesh_artifact_id"), first.value(QStringLiteral("mesh_artifact_id")));
    if (mutation == QStringLiteral("final_binding")) descriptor.insert(QStringLiteral("mesh_artifact_id"), first.value(QStringLiteral("mesh_artifact_id")));
    if (mutation == QStringLiteral("missing_zero")) first.insert(QStringLiteral("first_step"), 1);
    if (mutation == QStringLiteral("epoch_registration")) second.insert(QStringLiteral("root"), Root());
    if (mutation == QStringLiteral("future_epoch")) {
        second.insert(QStringLiteral("first_step"), 11);
        second.insert(QStringLiteral("time_seconds"), 1.1);
    }
    if (mutation == QStringLiteral("sample_time")) second.insert(QStringLiteral("time_seconds"), 0.75);
    epochs.replace(0, first);
    epochs.replace(1, second);
    if (mutation == QStringLiteral("too_many")) {
        while (epochs.size() <= PreparedResultGeometryTimeline::MaximumEpochs) epochs.append(second);
    }
    descriptor.insert(QStringLiteral("epochs"), epochs);
    QVERIFY(!dataset.loadRunPackage(EpochPackage(root.path(), QStringLiteral("bad"), descriptor), {}, &error));
    QVERIFY2(!error.isEmpty(), qPrintable(mutation));
    QCOMPARE(dataset.runId(), QStringLiteral("good"));
    QCOMPARE(dataset.preparedGeometryTimeline(), previous);
    QCOMPARE(dataset.preparedGeometryForTimestep(0), previous->atStep(0));
}

void PreparedResultGeometryTests::epochTamperAndCancellationRejectAtomically()
{
    QTemporaryDir root;
    const QString path = EpochPackage(root.path(), QStringLiteral("tamper"));
    const auto manifest = TerminalRunManifest::load(path, {});
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QByteArray changed = RefinedMesh();
    changed.replace("10.75", "10.85");
    QVERIFY(Write(QDir(path).filePath(QStringLiteral("epoch-1.msh")), changed));
    std::shared_ptr<const PreparedResultGeometryTimeline> timeline;
    QString error;
    QVERIFY(!PreparedResultGeometryTimeline::load(manifest, timeline, &error));
    QVERIFY(error.contains(QStringLiteral("checksum")));
    QVERIFY(!timeline);

    const QString good = EpochPackage(root.path(), QStringLiteral("cancelled"));
    ResultDataset dataset;
    QVERIFY2(dataset.loadRunPackage(good, {}, &error), qPrintable(error));
    const auto previous = dataset.preparedGeometryTimeline();
    bool cancelled = false;
    const LoadControl control{[&cancelled]() { return cancelled; }, [&cancelled](const LoadProgress& progress) {
        if (progress.phase == QStringLiteral("prepared_geometry_read") && progress.item.endsWith(QStringLiteral("epoch-1.msh"))) cancelled = true;
    }};
    QVERIFY(!dataset.loadRunPackage(good, {}, &error, control));
    QVERIFY(cancelled);
    QCOMPARE(dataset.preparedGeometryTimeline(), previous);
}

QTEST_MAIN(PreparedResultGeometryTests)
#include "PreparedResultGeometryTests.moc"
