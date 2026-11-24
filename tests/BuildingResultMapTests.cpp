#include "ui/BuildingLoadPanel.h"
#include "ui/BuildingResultMap.h"
#include "model/ModelDraft.h"
#include "model/Project.h"
#include "model/ProjectStorage.h"
#include "model/ResultDataset.h"
#include "solver/PreparedBuildingGeometry.h"
#include "solver/SolverResultPackage.h"

#include <QComboBox>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QJsonArray>
#include <QLabel>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <array>
#include <cmath>
#include <vector>

namespace {
bool CreatePackage(const QString& destination, const QString& runId, const ModelDraft& draft,
    const nsktsh_solver_grid_v1& root, const double* raster, QString* error)
{
    auto prepared = PreparedBuildingGeometry::prepareRoot(draft, root, "EPSG:32654", "MSL", true, error);
    if (!prepared) return false;
    nsktsh_solver_input_v3 input{}; input.abi_version = NSKTSH_SOLVER_ABI_V3; input.struct_size = sizeof(input);
    auto& v2 = input.base; v2.abi_version = NSKTSH_SOLVER_ABI_V2; v2.struct_size = sizeof(v2);
    auto& v1 = v2.base; v1.abi_version = NSKTSH_SOLVER_ABI_V1; v1.struct_size = sizeof(v1);
    v1.grids = &root; v1.grid_count = 1; v1.steps = 5; v1.step_seconds = .25; v1.settings_json = {"{}", 2};
    v2.gauges.struct_size = sizeof(v2.gauges); v2.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
    v2.native_output.struct_size = sizeof(v2.native_output);
    v2.raster_quantity_mask = NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA);
    v2.required_capabilities = NSKTSH_SOLVER_CAP_REGULAR_GRID | NSKTSH_SOLVER_CAP_RASTER_OUTPUT | NSKTSH_SOLVER_CAP_CANCELLATION;
    input.structures = prepared->abi(); input.structures.sample_interval_steps = 2;
    SolverResultPackage package(destination, runId, "fixture", "1", "EPSG:32654", "MSL", input, 0,
        1024 * 1024, 64 * 1024 * 1024, {});
    if (!package.begin(error)) return false;
    for (quint64 step : {0U, 2U, 4U, 5U}) {
        const double value = static_cast<double>(step);
        std::vector<double> loads(static_cast<size_t>(draft.buildings.size()) * 6);
        for (qsizetype object = 0; object < draft.buildings.size(); ++object) {
            const auto at = static_cast<size_t>(object) * 6;
            const double ordinal = static_cast<double>(object);
            loads[at] = (ordinal + 1) * (100 + value); loads[at + 1] = -20 - ordinal * 10 - (ordinal + 1) * value;
            loads[at + 2] = 0; loads[at + 3] = 40 + ordinal * 30 + value;
            loads[at + 4] = -50 - ordinal * 30 - value; loads[at + 5] = 60 + ordinal * 30 + value;
        }
        nsktsh_solver_object_load_sample_v3 sample{sizeof(sample), 0, step, value * .25,
            static_cast<uint64_t>(draft.buildings.size()), loads.data()};
        if (!package.appendBuildingLoad(sample, error)) return false;
    }
    nsktsh_solver_frame_v1 frame{}; frame.struct_size = sizeof(frame);
    frame.quantity = {"water_surface_elevation", 23}; frame.units = {"m", 1}; frame.timestep = 5; frame.time_seconds = 1.25;
    frame.rows = root.rows; frame.columns = root.columns; frame.values = raster; frame.value_count = root.value_count;
    return package.appendFrame(frame, error) && package.finish({}, error);
}

struct Fixture {
    ModelDraft draft;
    std::array<double, 81> depth{}, raster{};
    std::array<uint8_t, 81> valid{};
    nsktsh_solver_grid_v1 root{};
    Fixture()
    {
        depth.fill(10); valid.fill(1); raster.fill(.5);
        root.struct_size = sizeof(root); root.parent_index = -1; root.id = {"root", 4};
        root.rows = root.columns = 9; root.xll_corner = 100; root.yll_corner = 200;
        root.spacing_x = root.spacing_y = 1; root.depth = depth.data(); root.valid = valid.data(); root.value_count = depth.size();
        for (int i = 0; i < 2; ++i) {
            const double x = 102.1 + i * 4, y = 202.1 + i * 4;
            BuildingModel building; building.id = i == 0 ? "house-a" : "house-b"; building.name = building.id;
            building.horizontalCrs = "EPSG:32654"; building.verticalDatum = "MSL";
            building.baseElevation = -10; building.height = 30;
            building.footprint = {{x, y}, {x + .8, y}, {x + .8, y + .8}, {x, y + .8}};
            draft.buildings.append(building);
        }
    }
    bool create(const QString& destination, const QString& runId, QString* error)
    {
        return CreatePackage(destination, runId, draft, root, raster.data(), error);
    }
};
}

class BuildingResultMapTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void recordedGeometryAndBidirectionalSelection();
    void sampleAndComponentUseExactRecordedLoads();
    void sourceReplacementClearsTimeAndGeometry();
    void rejectedPackageCannotPopulateMap();
    void resultGeometrySurvivesProjectEditingAndPortableReopen();
    void narrowRenderAndKeyboardSelectionRemainBounded();
    void maximumAdmittedVertexBudgetRendersWithoutGrowth();
};

void BuildingResultMapTests::initTestCase()
{
    QCoreApplication::setOrganizationName("NskTshTests"); QCoreApplication::setApplicationName("BuildingResultMapTests");
    QApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
}

void BuildingResultMapTests::recordedGeometryAndBidirectionalSelection()
{
    QTemporaryDir directory; Fixture fixture; QString error;
    QVERIFY2(fixture.create(directory.filePath("run"), "run-map", &error), qPrintable(error));
    ResultDataset results; QVERIFY2(results.loadRunPackage(directory.filePath("run"), "run-map", &error), qPrintable(error));
    BuildingLoadPanel panel; panel.resize(720, 950); panel.setSeries(results.buildingLoads()); panel.show();
    QCoreApplication::processEvents();
    auto* map = panel.resultMap(); QVERIFY(map);
    QCOMPARE(map->displayedObjectCount(), qsizetype{2}); QCOMPARE(map->displayedVertexCount(), qsizetype{8});
    QCOMPARE(panel.selectedObjectId(), QStringLiteral("house-a")); QCOMPARE(map->selectedObjectId(), panel.selectedObjectId());
    const auto a = map->widgetPosition({102.5, 202.5}), b = map->widgetPosition({106.5, 206.5});
    QVERIFY(a.x() < b.x()); QVERIFY(a.y() > b.y());
    QCOMPARE(map->objectAtPosition(a), QStringLiteral("house-a")); QCOMPARE(map->objectAtPosition(b), QStringLiteral("house-b"));
    QCOMPARE(map->objectAtPosition(map->widgetPosition({104.5, 204.5})), QString());
    QSignalSpy selection(&panel, &BuildingLoadPanel::objectSelectionChanged);
    QTest::mouseClick(map, Qt::LeftButton, Qt::NoModifier, b.toPoint());
    QCOMPARE(panel.selectedObjectId(), QStringLiteral("house-b")); QCOMPARE(map->selectedObjectId(), QStringLiteral("house-b"));
    QCOMPARE(selection.count(), 1);
    QVERIFY(panel.selectObject("house-a")); QCOMPARE(map->selectedObjectId(), QStringLiteral("house-a"));
    QVERIFY(!panel.selectObject("absent")); QVERIFY(!map->selectObject("absent"));
    QVERIFY(map->statusText().contains("EPSG:32654")); QVERIFY(map->statusText().contains("MSL"));
    QVERIFY(map->statusText().contains(results.manifestSha256()));
    QCOMPARE(panel.forceCurves().first().points.first(), QPointF(0, 100));
    QVERIFY(panel.selectObject("house-b")); QVERIFY(panel.selectSampleIndex(3));
    QCoreApplication::processEvents();
    const auto previews = QDir(QCoreApplication::applicationDirPath()).filePath("test-reports/building-result-map");
    QVERIFY(QDir().mkpath(previews));
    QVERIFY(panel.grab().save(QDir(previews).filePath("recorded-panel.png"), "PNG"));
    QVERIFY(map->grab().save(QDir(previews).filePath("recorded-map.png"), "PNG"));
}

void BuildingResultMapTests::sampleAndComponentUseExactRecordedLoads()
{
    QTemporaryDir directory; Fixture fixture; QString error;
    QVERIFY2(fixture.create(directory.filePath("run"), "samples", &error), qPrintable(error));
    ResultDataset results; QVERIFY2(results.loadRunPackage(directory.filePath("run"), "samples", &error), qPrintable(error));
    BuildingLoadPanel panel; panel.setSeries(results.buildingLoads());
    QSignalSpy samples(&panel, &BuildingLoadPanel::sampleSelectionChanged);
    QVERIFY(panel.selectObject("house-b")); QVERIFY(panel.selectSampleIndex(3));
    QCOMPARE(panel.selectedSampleIndex(), qsizetype{3}); QCOMPARE(panel.resultMap()->sampleIndex(), qsizetype{3});
    QCOMPARE(panel.resultMap()->displayedValue("house-a"), 105.0); QCOMPARE(panel.resultMap()->displayedValue("house-b"), 210.0);
    QVERIFY(!samples.isEmpty()); QCOMPARE(samples.last().at(1).toDouble(), 1.25);
    auto* label = panel.findChild<QLabel*>("buildingLoadSampleValues"); QVERIFY(label);
    QVERIFY(label->text().contains("t=1.25 s")); QVERIFY(label->text().contains("Fx=210 N")); QVERIFY(label->text().contains("Mz=95 N*m"));
    auto* component = panel.findChild<QComboBox*>("buildingLoadComponent"); QVERIFY(component); component->setCurrentIndex(4);
    QCOMPARE(panel.resultMap()->component(), BuildingLoadComponent::MomentY); QCOMPARE(panel.resultMap()->componentUnits(), QStringLiteral("N*m"));
    QCOMPARE(panel.resultMap()->displayedValue("house-b"), -85.0);
    QVERIFY(!panel.selectSampleIndex(-1)); QVERIFY(!panel.selectSampleIndex(4));
    QCOMPARE(panel.selectedSampleIndex(), qsizetype{3});
    QVERIFY(panel.selectSampleIndex(1)); QCOMPARE(panel.resultMap()->displayedValue("house-b"), -82.0);
    QVERIFY(label->text().contains("t=0.5 s"));
}

void BuildingResultMapTests::sourceReplacementClearsTimeAndGeometry()
{
    QTemporaryDir directory; Fixture fixture; QString error;
    QVERIFY2(fixture.create(directory.filePath("first"), "first", &error), qPrintable(error));
    ResultDataset first; QVERIFY2(first.loadRunPackage(directory.filePath("first"), "first", &error), qPrintable(error));
    BuildingLoadPanel panel; panel.setSeries(first.buildingLoads()); QVERIFY(panel.selectSampleIndex(3));
    const auto original = panel.resultMap()->recordedBounds();
    fixture.draft.buildings[1].id = "replacement";
    for (auto& point : fixture.draft.buildings[1].footprint) point -= QPointF(1, 1);
    QVERIFY2(fixture.create(directory.filePath("second"), "second", &error), qPrintable(error));
    ResultDataset second; QVERIFY2(second.loadRunPackage(directory.filePath("second"), "second", &error), qPrintable(error));
    panel.setSeries(second.buildingLoads()); QCOMPARE(panel.selectedSampleIndex(), qsizetype{0});
    QVERIFY(panel.resultMap()->recordedBounds() != original); QVERIFY(!panel.selectObject("house-b")); QVERIFY(panel.selectObject("replacement"));
    panel.setSeries({}); QCOMPARE(panel.selectedSampleIndex(), qsizetype{-1});
    QCOMPARE(panel.resultMap()->displayedObjectCount(), qsizetype{0}); QCOMPARE(panel.resultMap()->displayedVertexCount(), qsizetype{0});
    QVERIFY(panel.resultMap()->recordedBounds().isEmpty()); QVERIFY(panel.selectedObjectId().isEmpty());
    QVERIFY(panel.findChild<QLabel*>("buildingLoadSampleValues")->text().isEmpty());
    QVERIFY(!panel.resultMap()->statusText().contains(second.manifestSha256()));
    QVERIFY(!panel.resultMap()->setSampleIndex(0));
}

void BuildingResultMapTests::rejectedPackageCannotPopulateMap()
{
    QTemporaryDir directory; Fixture fixture; QString error;
    const auto package = directory.filePath("run"); QVERIFY2(fixture.create(package, "mutation", &error), qPrintable(error));
    QFile geometry(QDir(package).filePath("results/building_geometry.v1.json"));
    QVERIFY(geometry.open(QIODevice::Append)); QVERIFY(geometry.write(" ") == 1); geometry.close();
    ResultDataset rejected; QVERIFY(!rejected.loadRunPackage(package, "mutation", &error)); QVERIFY(!error.isEmpty());
    BuildingLoadPanel panel; panel.setSeries(rejected.buildingLoads());
    QCOMPARE(panel.resultMap()->displayedObjectCount(), qsizetype{0}); QVERIFY(panel.selectedObjectId().isEmpty());
}

void BuildingResultMapTests::resultGeometrySurvivesProjectEditingAndPortableReopen()
{
    QTemporaryDir directory; Fixture fixture; QString error;
    const auto package = directory.filePath("run"); QVERIFY2(fixture.create(package, "portable-map", &error), qPrintable(error));
    ResultDataset original; QVERIFY2(original.loadRunPackage(package, "portable-map", &error), qPrintable(error));
    const auto recorded = original.buildingLoads()->objectMetadata("house-a");
    BuildingLoadPanel panel; panel.setSeries(original.buildingLoads()); const auto originalBounds = panel.resultMap()->recordedBounds();
    Project project; QVERIFY2(project.setModelDraft(fixture.draft, &error), qPrintable(error));
    const auto layers = project.addResultPackageLayers("portable-map", package, &error); QVERIFY2(!layers.isEmpty(), qPrintable(error));
    auto edited = fixture.draft;
    for (auto& point : edited.buildings[0].footprint) point += QPointF(20, 20);
    QVERIFY2(project.setModelDraft(edited, &error), qPrintable(error));
    QCOMPARE(panel.resultMap()->recordedBounds(), originalBounds); QCOMPARE(panel.series()->objectMetadata("house-a"), recorded);
    const auto path = directory.filePath("portable.tsunamiproj");
    QVERIFY2(project.saveProject(path, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    // Remove a required original artifact: only the embedded project can now
    // produce an admitted source, and no solver DLL is involved in this test.
    QVERIFY(QFile::remove(QDir(package).filePath("results/building_loads.csv")));
    Project reopened; QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QString embedded;
    for (const auto& layer : reopened.layers())
        if (layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) { embedded = layer.sourcePath; break; }
    QVERIFY(!embedded.isEmpty() && embedded != package);
    ResultDataset portable; QVERIFY2(portable.loadRunPackage(embedded, "portable-map", &error), qPrintable(error));
    panel.setSeries(portable.buildingLoads());
    QCOMPARE(panel.resultMap()->recordedBounds(), originalBounds); QCOMPARE(panel.series()->objectMetadata("house-a"), recorded);
    QCOMPARE(reopened.modelDraft().buildings[0].footprint, edited.buildings[0].footprint);
    QVERIFY(panel.selectSampleIndex(3)); QCOMPARE(panel.resultMap()->displayedValue("house-b"), 210.0);
}

void BuildingResultMapTests::narrowRenderAndKeyboardSelectionRemainBounded()
{
    QTemporaryDir directory; Fixture fixture; QString error;
    QVERIFY2(fixture.create(directory.filePath("run"), "render", &error), qPrintable(error));
    ResultDataset results; QVERIFY2(results.loadRunPackage(directory.filePath("run"), "render", &error), qPrintable(error));
    BuildingResultMap map; QVERIFY(map.setSeries(results.buildingLoads())); map.resize(180, 210); map.show();
    QVERIFY(map.selectObject("house-a")); QTest::keyClick(&map, Qt::Key_Right); QCOMPARE(map.selectedObjectId(), QStringLiteral("house-b"));
    QTest::keyClick(&map, Qt::Key_Left); QCOMPARE(map.selectedObjectId(), QStringLiteral("house-a"));
    for (int i = 0; i < 20; ++i) {
        QVERIFY(map.setSampleIndex(i % 4)); map.resize(180 + i * 3, 210 + i * 2);
        const QImage image = map.grab().toImage(); QVERIFY(!image.isNull());
        QCOMPARE(map.displayedVertexCount(), qsizetype{8}); QVERIFY(map.displayedVertexCount() <= BuildingResultMap::MaximumVertices);
        QCOMPARE(map.objectAtPosition(map.widgetPosition({102.5, 202.5})), QStringLiteral("house-a"));
    }
}

void BuildingResultMapTests::maximumAdmittedVertexBudgetRendersWithoutGrowth()
{
    QTemporaryDir directory; ModelDraft draft; QString error;
    constexpr size_t dimension = 65, cells = dimension * dimension;
    std::vector<double> depth(cells, 10), raster(cells, .5); std::vector<uint8_t> valid(cells, 1);
    nsktsh_solver_grid_v1 root{}; root.struct_size = sizeof(root); root.parent_index = -1; root.id = {"root", 4};
    root.rows = root.columns = dimension; root.spacing_x = root.spacing_y = 1;
    root.depth = depth.data(); root.valid = valid.data(); root.value_count = cells;
    for (int object = 0; object < 256; ++object) {
        BuildingModel building; building.id = QStringLiteral("house-%1").arg(object); building.name = building.id;
        building.horizontalCrs = "EPSG:32654"; building.verticalDatum = "MSL"; building.baseElevation = -10; building.height = 30;
        const double cx = 2.5 + object % 16 * 4, cy = 2.5 + object / 16 * 4;
        for (int vertex = 0; vertex < 256; ++vertex) {
            const double angle = vertex * (2 * std::acos(-1.0) / 256);
            building.footprint.append(QPointF(cx + .4 * std::cos(angle), cy + .4 * std::sin(angle)));
        }
        draft.buildings.append(building);
    }
    const auto package = directory.filePath("budget");
    QVERIFY2(CreatePackage(package, "budget", draft, root, raster.data(), &error), qPrintable(error));
    ResultDataset results; QVERIFY2(results.loadRunPackage(package, "budget", &error), qPrintable(error));
    BuildingResultMap map; QVERIFY(map.setSeries(results.buildingLoads())); map.resize(180, 210);
    QCOMPARE(map.displayedObjectCount(), qsizetype{256}); QCOMPARE(map.displayedVertexCount(), BuildingResultMap::MaximumVertices);
    for (int frame = 0; frame < 4; ++frame) {
        QVERIFY(map.setSampleIndex(frame)); QVERIFY(!map.grab().isNull());
        QCOMPARE(map.displayedVertexCount(), BuildingResultMap::MaximumVertices);
        QCOMPARE(map.objectAtPosition(map.widgetPosition({2.5, 2.5})), QStringLiteral("house-0"));
    }
    auto extra = draft.buildings.last(); extra.id = "one-too-many"; draft.buildings.append(extra);
    QVERIFY(!PreparedBuildingGeometry::prepareRoot(draft, root, "EPSG:32654", "MSL", true, &error));
    QVERIFY(error.contains("vertex budget", Qt::CaseInsensitive));
    QCOMPARE(map.displayedVertexCount(), BuildingResultMap::MaximumVertices);
}

QTEST_MAIN(BuildingResultMapTests)
#include "BuildingResultMapTests.moc"
