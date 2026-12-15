#include "ui/ColorScheme.h"
#include "ui/GridScene.h"
#include "ui/HybridOverlay.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "ui/MapLegend.h"
#include "UiRetirementTestOwner.h"
#include "ui/ParameterEditorWidget.h"
#include "ui/SimulationRunnerWidget.h"
#include "model/Project.h"
#include "model/ParameterSet.h"
#include "model/GridDataset.h"
#include "model/QtThreadRetirementGroup.h"
#include "io/AsyncGridLoader.h"
#include "ui/WorkspaceMapTools.h"
#include "geo/TileProvider.h"

#include <QColor>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QLabel>
#include <QTableWidget>
#include <QApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>
#include <QCloseEvent>
#include <QMessageBox>
#include <QMdiArea>
#include <QPushButton>
#include <QTimer>
#include <QTemporaryDir>
#include <QNetworkReply>
#include <QGraphicsPixmapItem>
#include <QGraphicsView>
#include <QtTest>

#include <algorithm>
#include <memory>

namespace {

bool WriteBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) &&
        file.write(bytes) == bytes.size() && file.flush();
}

QString Sha256(const QByteArray& bytes)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QJsonObject Artifact(const QString& id, const QString& path,
                     const QByteArray& bytes, const QJsonArray& shape,
                     const QString& dtype = QStringLiteral("float64-text-matrix"))
{
    return {
        {QStringLiteral("dtype"), dtype},
        {QStringLiteral("id"), id},
        {QStringLiteral("media_type"), QStringLiteral("text/plain; charset=utf-8")},
        {QStringLiteral("path"), path},
        {QStringLiteral("required"), true},
        {QStringLiteral("sha256"), Sha256(bytes)},
        {QStringLiteral("shape"), shape},
        {QStringLiteral("size_bytes"), static_cast<double>(bytes.size())},
    };
}

QString CreateTwoFieldPackage(QTemporaryDir& root)
{
    const QString runId = QStringLiteral("workspace-shared-cache");
    const QString package = QDir(root.path()).filePath(runId);
    if (!QDir().mkpath(QDir(package).filePath(QStringLiteral("results")))) return {};
    const QByteArray eta("1 2\n3 4\n");
    const QByteArray etaMaximum("4 3\n2 1\n");
    const QByteArray index = QStringLiteral(
        "NSKTSH-RESULT-INDEX-V1\n"
        "schema_version=1\n"
        "run_id=%1\n"
        "dataset_count=2\n"
        "dataset.0.id=state_eta\n"
        "dataset.0.artifact_id=state_eta\n"
        "dataset.0.dataset_type=water_surface_elevation\n"
        "dataset.0.timestep=20\n"
        "dataset.0.time_seconds=10\n"
        "dataset.0.rows=2\n"
        "dataset.0.columns=2\n"
        "dataset.0.orientation=x_rows_y_columns\n"
        "dataset.0.dtype=float64\n"
        "dataset.0.units=m\n"
        "dataset.0.horizontal_crs=local_cartesian_unspecified\n"
        "dataset.0.vertical_datum=simulation_input_unspecified\n"
        "dataset.0.sha256=%2\n"
        "dataset.1.id=state_eta_max\n"
        "dataset.1.artifact_id=state_eta_max\n"
        "dataset.1.dataset_type=maximum_water_surface_elevation\n"
        "dataset.1.timestep=20\n"
        "dataset.1.time_seconds=10\n"
        "dataset.1.rows=2\n"
        "dataset.1.columns=2\n"
        "dataset.1.orientation=x_rows_y_columns\n"
        "dataset.1.dtype=float64\n"
        "dataset.1.units=m\n"
        "dataset.1.horizontal_crs=local_cartesian_unspecified\n"
        "dataset.1.vertical_datum=simulation_input_unspecified\n"
        "dataset.1.sha256=%3\n")
        .arg(runId, Sha256(eta), Sha256(etaMaximum)).toUtf8();
    const QJsonArray artifacts{
        Artifact(QStringLiteral("state_eta"), QStringLiteral("results/eta.txt"),
                 eta, QJsonArray{2, 2}),
        Artifact(QStringLiteral("state_eta_max"),
                 QStringLiteral("results/eta_max.txt"), etaMaximum,
                 QJsonArray{2, 2}),
        Artifact(QStringLiteral("result_index"),
                 QStringLiteral("results/index.v1"), index,
                 QJsonArray{2}, QStringLiteral("result-index-v1")),
    };
    const QJsonObject manifest{
        {QStringLiteral("artifacts"), artifacts},
        {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("effective_config"), QJsonObject{}},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-08-09T00:00:01Z")},
        {QStringLiteral("run_id"), runId},
        {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-08-09T00:00:00Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{
            {QStringLiteral("code"), QStringLiteral("completed")},
            {QStringLiteral("details"), QJsonArray{}},
            {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("fixture")},
            {QStringLiteral("status"), QStringLiteral("completed")},
        }},
    };
    if (!WriteBytes(QDir(package).filePath(QStringLiteral("results/eta.txt")), eta) ||
        !WriteBytes(QDir(package).filePath(QStringLiteral("results/eta_max.txt")), etaMaximum) ||
        !WriteBytes(QDir(package).filePath(QStringLiteral("results/index.v1")), index) ||
        !WriteBytes(QDir(package).filePath(QStringLiteral("run_manifest.json")),
                    QJsonDocument(manifest).toJson(QJsonDocument::Compact))) {
        return {};
    }
    return package;
}

QString WriteInundationPackage(QTemporaryDir& root, const QString& mode)
{
    const QString package = CreateTwoFieldPackage(root);
    if (package.isEmpty()) return {};
    QFile manifestFile(QDir(package).filePath("run_manifest.json"));
    if (!manifestFile.open(QIODevice::ReadOnly)) return {};
    auto manifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
    manifestFile.close();
    QStringList ids{"arrival", "initial-land"};
    QStringList types{"first_inundation_arrival_time", "land_mask"};
    QList<QByteArray> values{"0 7\n9 0\n", "1 1\n0 1\n"};
    if (mode != "missing") {
        ids.push_back("observed-wet"); types.push_back("inundation_extent_mask");
        values.push_back("1 0\n1 1\n");
    }
    if (mode == "ambiguous") {
        ids.push_back("another-extent"); types.push_back("inundation_extent_mask");
        values.push_back("1 0\n1 1\n");
    }
    QByteArray index = QString("NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=%2\n")
        .arg(manifest.value("run_id").toString()).arg(ids.size()).toUtf8();
    QJsonArray artifacts;
    for (qsizetype i = 0; i < ids.size(); ++i) {
        const QString path = "results/" + ids.at(i) + ".txt";
        if (!WriteBytes(QDir(package).filePath(path), values.at(i))) return {};
        artifacts.append(Artifact(ids.at(i), path, values.at(i), QJsonArray{2, 2}));
        const bool wrongEpoch = mode == "wrong-epoch" && types.at(i) == "inundation_extent_mask";
        const QString prefix = QString("dataset.%1.").arg(i);
        const auto append = [&index, &prefix](const QString& key, const QString& value) {
            index += (prefix + key + '=' + value + '\n').toUtf8();
        };
        append("id", ids.at(i)); append("artifact_id", ids.at(i)); append("dataset_type", types.at(i));
        append("timestep", wrongEpoch ? "19" : "20"); append("time_seconds", wrongEpoch ? "9.5" : "10");
        append("rows", "2"); append("columns", "2"); append("orientation", "x_rows_y_columns");
        append("dtype", "float64"); append("units", i == 0 ? "s" : "1");
        append("horizontal_crs", "EPSG:32654"); append("vertical_datum", "MSL");
        append("sha256", Sha256(values.at(i)));
    }
    artifacts.append(Artifact("result_index", "results/index.v1", index,
        QJsonArray{ids.size()}, "result-index-v1"));
    manifest.insert("artifacts", artifacts);
    return WriteBytes(QDir(package).filePath("results/index.v1"), index) &&
        WriteBytes(QDir(package).filePath("run_manifest.json"), QJsonDocument(manifest).toJson()) ? package : QString();
}

std::shared_ptr<FrameData> Frame(const double value,
                                 const double minimum = 0.0,
                                 const double maximum = 1.0,
                                 const int rows = 2,
                                 const int columns = 2)
{
    auto frame = std::make_shared<FrameData>();
    frame->rows = rows;
    frame->cols = columns;
    frame->values.assign(
        static_cast<std::size_t>(rows) * static_cast<std::size_t>(columns),
        value);
    frame->minVal = minimum;
    frame->maxVal = maximum;
    return frame;
}

WorkspaceRasterLayerPresentation Layer(
    const QString& id, const std::shared_ptr<FrameData>& frame,
    const QString& palette, const QString& blend, const double z)
{
    WorkspaceRasterLayerPresentation layer;
    layer.id = id;
    layer.frame = frame;
    layer.palette = palette;
    layer.blendMode = blend;
    layer.zValue = z;
    return layer;
}

QColor RenderCenter(GridScene& scene)
{
    QImage image(32, 32, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    scene.render(&painter, QRectF(0, 0, image.width(), image.height()),
                 scene.sceneRect(), Qt::IgnoreAspectRatio);
    painter.end();
    return image.pixelColor(image.width() / 2, image.height() / 2);
}

} // namespace

class WorkspaceRendererTests final : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }

private slots:
    void sharedGridRequestsPublishOnlyNewest_data();
    void sharedGridRequestsPublishOnlyNewest();
    void failedRunInputRestorationReleasesLaunch_data();
    void failedRunInputRestorationReleasesLaunch();
    void cartesianRegistrationRejectsMapTiles();
    void smallPhysicalValuesRemainVisible();
    void nativeDgBindsToTheExactDataset();
    void translucentDgFieldHasNoEdgeLines();
    void hybridDescriptionSelectsTheNativeDataset();
    void inundationSupportMasksPreserveObservedZero();
    void windowLoadsInundationSupportMasks_data();
    void windowLoadsInundationSupportMasks();
    void hoverAndGaugeUseCellCenters();
    void twoViewsKeepIndependentOrderPaletteRangeAndBlend();
    void invalidReplacementIsTransactional();
    void sharedProjectCacheAndTwoViewPersistence();
    void realWindowsShareDataButKeepIndependentRenderState();
    void mapStylesRebuildOnlyTheChangedRaster();
    void terrainAndPackagePublicationsPresentOnce_data();
    void terrainAndPackagePublicationsPresentOnce();
    void parameterEditorsRejectInvalidCellsAndShareChanges();
    void cflEstimateUsesGridAndRemainsAdvisory();
    void unresolvedProjectInputsDisableEditingUntilRepaired();
    void closingLastViewHonorsCancelAndSavesParameters();
};

void WorkspaceRendererTests::sharedGridRequestsPublishOnlyNewest_data()
{
    // The Project I/O owner runs one terrain reader at a time and starts queued
    // readers itself (QtThreadRetirementGroup::poll), so the newer request can
    // overtake the older one only while the older one still waits for a start.
    QTest::addColumn<bool>("olderReadBeforeNewerRequest");
    QTest::newRow("older-superseded-while-queued") << false;
    QTest::newRow("older-superseded-after-reading") << true;
}

void WorkspaceRendererTests::sharedGridRequestsPublishOnlyNewest()
{
    QFETCH(bool, olderReadBeforeNewerRequest);
    QTemporaryDir root;
    const QString oldPath = root.filePath("old.z");
    const QString newPath = root.filePath("new.z");
    QVERIFY(WriteBytes(oldPath, "1 2\n3 4\n"));
    QVERIFY(WriteBytes(newPath, "5 6 7\n"));
    auto project = QSharedPointer<Project>::create();
    MainWindow first(project, {}, nullptr, retirement_.coordinator());
    MainWindow second(project, project->addView(), nullptr, retirement_.coordinator());
    const auto io = project->ioRetirementGroup();
    QVERIFY(io);
    first.loadBathymetry(oldPath);
    const QPointer<AsyncGridLoader> oldLoader = first.gridLoader_.data();
    QVERIFY(oldLoader && io->owns(oldLoader));
    QSignalSpy oldFinished(oldLoader, &AsyncGridLoader::loadFinished);
    if (olderReadBeforeNewerRequest) {
        // Issue the actual queued read without dispatching its publication.
        io->poll();
        QVERIFY(io->hasStarted(oldLoader));
        QVERIFY(oldLoader->wait(10000));
    }
    QVERIFY(!first.loadingLabel_->isHidden());
    second.loadBathymetry(newPath);
    const QPointer<AsyncGridLoader> newLoader = second.gridLoader_.data();
    QVERIFY(newLoader && newLoader != oldLoader);
    QSignalSpy newFinished(newLoader, &AsyncGridLoader::loadFinished);

    QTRY_COMPARE_WITH_TIMEOUT(newFinished.size(), 1, 10000);
    QVERIFY(newFinished.front().front().toBool());
    QTRY_COMPARE(project->bathymetryPath(), newPath);
    QCOMPARE(project->gridDataset()->rows(), 1);
    QCOMPARE(project->gridDataset()->cols(), 3);
    QCOMPARE(project->gridDataset()->value(0, 0), 5.0);
    // The older request never publishes: a read one reports failure, a queued
    // one is released unstarted. Either way its window stops waiting for it.
    QTRY_VERIFY(!oldLoader);
    if (olderReadBeforeNewerRequest) {
        QCOMPARE(oldFinished.size(), 1);
        QVERIFY(!oldFinished.front().front().toBool());
    } else {
        QCOMPARE(oldFinished.size(), 0);
    }
    QTRY_VERIFY(!first.gridLoader_ && !second.gridLoader_);
    QTRY_VERIFY(first.loadingLabel_->isHidden());
    QVERIFY(second.loadingLabel_->isHidden());
}

void WorkspaceRendererTests::failedRunInputRestorationReleasesLaunch_data()
{
    QTest::addColumn<QString>("failure");
    QTest::newRow("missing-par") << QStringLiteral("par");
    QTest::newRow("missing-grid") << QStringLiteral("grid");
    QTest::newRow("cancel-grid-publication") << QStringLiteral("cancel");
    QTest::newRow("second-restore-missing-par") << QStringLiteral("second-par");
}

void WorkspaceRendererTests::failedRunInputRestorationReleasesLaunch()
{
    QFETCH(QString, failure);
    QTemporaryDir root;
    const QString originalPar = root.filePath("original.par");
    const QString replacementPar = root.filePath("replacement.par");
    const QString gridPath = root.filePath("original.z");
    ParameterSet replacement;
    replacement.setTimesteps(123);
    QVERIFY(replacement.saveToFile(replacementPar));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->parameterSet()->saveToFile(originalPar));
    QVERIFY(WriteBytes(gridPath, "1 2\n3 4\n"));
    QVERIFY(project->gridDataset()->loadZ(gridPath));
    project->setParFilePath(originalPar);
    project->setBathymetryPath(gridPath);
    auto profile = project->runProfile();
    const QString self = QCoreApplication::applicationFilePath();
    profile.engine = RunEngine::CommandLine;
    profile.toolchain = {self, self, self};
    QVERIFY(project->setRunProfile(profile));
    const auto originalParameters = project->parameterSet()->toSnapshot();
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    QVERIFY(runner && runner->projectInputsAvailable());
    auto* launch = runner->findChild<QPushButton*>("launchSimulationButton");
    QVERIFY(launch && launch->isEnabled());
    // A repeating timer also closes a modal warning entered from a queued
    // completion, independently of which event Qt dispatches first.
    QTimer closeWarning;
    connect(&closeWarning, &QTimer::timeout, &window, [&window]() {
        if (auto* dialog = window.findChild<QMessageBox*>()) dialog->accept();
    });
    closeWarning.start(10);
    runner->restoreRunInputsRequested(failure == "par" ? root.filePath("missing.par") : replacementPar,
        failure == "grid" ? root.filePath("missing.z") : gridPath);
    if (failure != "par") {
        QVERIFY(window.restoringRunInputs_);
        QVERIFY(!runner->projectInputsAvailable());
        QVERIFY(!launch->isEnabled());
        QVERIFY(window.gridLoader_ && window.gridLoader_->wait(10000));
        if (failure == "cancel") {
            auto* cancel = window.findChild<QPushButton*>("cancelDataLoadingButton");
            QVERIFY(cancel);
            cancel->click();
        }
        if (failure == "second-par")
            runner->restoreRunInputsRequested(root.filePath("missing.par"), gridPath);
        QTRY_VERIFY_WITH_TIMEOUT(!window.gridLoader_, 10000);
    }
    QVERIFY(!window.restoringRunInputs_);
    QVERIFY(window.pendingRunParameters_.isEmpty());
    QVERIFY(window.pendingRunParameterPath_.isEmpty());
    QVERIFY(runner->projectInputsAvailable());
    QVERIFY(launch->isEnabled());
    QCOMPARE(project->parameterSet()->toSnapshot(), originalParameters);
    QCOMPARE(project->parFilePath(), originalPar);
    QCOMPARE(project->bathymetryPath(), gridPath);
    QCOMPARE(project->gridDataset()->value(0, 0), 1.0);
}

void WorkspaceRendererTests::cartesianRegistrationRejectsMapTiles()
{
    QTemporaryDir root;
    ParameterSet parameters;
    GridDataset grid;
    GridDataset::ParsedGrid parsed;
    parsed.rows = parsed.cols = 2;
    parsed.data = {{1, 1}, {1, 1}};
    parsed.georeferenced = true;
    parsed.xllCorner = 500000; parsed.yllCorner = 6000000; parsed.cellSize = 10;
    grid.applyParsedData(std::move(parsed));
    TileProvider provider;
    provider.setCacheDir(root.path());
    GridScene scene;
    scene.setParameterSet(&parameters);
    scene.setTileProvider(&provider);
    scene.setGridDataset(&grid);
    auto layer = Layer("cartesian", Frame(1), "ocean", "normal", 5);
    layer.horizontalCrs = "EPSG:32654";
    QVERIFY(scene.setWorkspaceRasterLayers({layer}));
    QCOMPARE(provider.findChildren<QNetworkReply*>().size(), 0);
    QPixmap tile(2, 2); tile.fill(Qt::red);
    scene.onTileReady(0, 0, 0, tile);
    for (auto* item : scene.items()) QVERIFY(item->zValue() != 0);
    // An explicit Cartesian result must also veto tiles when edited project
    // parameters claim spherical coordinates and the numbers look like degrees.
    auto geographic = grid.takeParsedData();
    geographic.xllCorner = 10; geographic.yllCorner = 20; geographic.cellSize = 0.5;
    grid.applyParsedData(std::move(geographic));
    parameters.setCoordSystem(CoordSystem::Spherical);
    scene.rebuildRaster();
    QCOMPARE(provider.findChildren<QNetworkReply*>().size(), 0);
    scene.onTileReady(0, 0, 0, tile);
    for (auto* item : scene.items()) QVERIFY(item->zValue() != 0);
    // Geographic placement remains available, tested without network access.
    scene.setTileProvider(nullptr);
    layer.horizontalCrs = "EPSG:4326";
    QVERIFY(scene.setWorkspaceRasterLayers({layer}));
    scene.onTileReady(0, 0, 0, tile);
    const auto items = scene.items();
    QVERIFY(std::any_of(items.begin(), items.end(), [](auto* item) { return item->zValue() == 0; }));
}

void WorkspaceRendererTests::smallPhysicalValuesRemainVisible()
{
    GridScene scene;
    auto frame = Frame(1e-7, -1e-7, 1e-7);
    frame->values = {-1e-7, 0, 1e-7, 1e-7};
    auto layer = Layer("velocity_u", frame, "diverging", "normal", 5);
    layer.rangeMinimum = -1e-7; layer.rangeMaximum = 1e-7;
    QVERIFY(scene.setWorkspaceRasterLayers({layer}));
    auto* item = qgraphicsitem_cast<QGraphicsPixmapItem*>(scene.items().front());
    QVERIFY(item);
    const QImage pixels = item->pixmap().toImage();
    QCOMPARE(pixels.pixelColor(0, 0), QColor(0, 0, 200));
    QCOMPARE(pixels.pixelColor(1, 0), QColor(255, 255, 255));
    QCOMPARE(pixels.pixelColor(0, 1), QColor(200, 0, 0));
    layer.zeroIsTransparent = true;
    QVERIFY(scene.setWorkspaceRasterLayers({layer}));
    item = qgraphicsitem_cast<QGraphicsPixmapItem*>(scene.items().front());
    QVERIFY(item);
    QCOMPARE(item->pixmap().toImage().pixelColor(1, 0).alpha(), 0);
    QCOMPARE(item->pixmap().toImage().pixelColor(0, 0).alpha(), 255);
}

void WorkspaceRendererTests::translucentDgFieldHasNoEdgeLines()
{
    // Two triangles sharing the diagonal, one translucent colour for both:
    // the shared edge looks like the elements (no grid where the mesh is off).
    GridScene scene;
    auto overlay = std::make_shared<HybridOverlay>();
    overlay->rows = overlay->columns = 4;
    overlay->strips = {{0, 4, QStringLiteral("DG")}};
    overlay->nodes = {{0, 0}, {4, 0}, {4, 4}, {0, 4}};
    overlay->triangles.append({0, 1, 2});
    overlay->triangles.append({0, 2, 3});
    overlay->meshBounds = QRectF(0, 0, 4, 4);
    overlay->elementValues = {1, 1};
    overlay->elementValueLabel = QStringLiteral("translucent field");
    const ColorScheme translucent = ColorScheme::fromStops(QStringLiteral("translucent"),
        {{0.0, qRgba(0, 0, 255, 100)}, {1.0, qRgba(0, 0, 255, 100)}});
    scene.setHybridOverlay(overlay);
    scene.setShowStrips(false);
    scene.setDgFieldPalette(translucent.reference(), 0.0, 2.0);
    QVERIFY(scene.setWorkspaceRasterLayers({Layer("base", Frame(0.5, 0, 1, 4, 4), "ocean", "normal", 1)}));
    QGraphicsPixmapItem* field = nullptr;
    for (auto* item : scene.items())
        if (item->toolTip().contains(overlay->elementValueLabel)) field = qgraphicsitem_cast<QGraphicsPixmapItem*>(item);
    QVERIFY(field);
    const QImage image = field->pixmap().toImage();
    const QColor inside = image.pixelColor(image.width() / 4, image.height() * 3 / 4);
    QVERIFY(inside.alpha() > 0 && inside.alpha() < 255);
    // On the shared diagonal: the same colour as inside, not blended twice.
    for (int step = 1; step < 8; ++step) {
        const int x = image.width() * step / 8, y = image.height() * step / 8;
        QCOMPARE(image.pixelColor(x, y).alpha(), inside.alpha());
    }
}

void WorkspaceRendererTests::nativeDgBindsToTheExactDataset()
{
    GridScene scene;
    auto overlay = std::make_shared<HybridOverlay>();
    overlay->runId = QStringLiteral("hybrid-run");
    overlay->rows = overlay->columns = 4;
    overlay->strips = {{0, 2, QStringLiteral("MC")}, {2, 4, QStringLiteral("DG")}};
    overlay->nodes = {{2, 0}, {4, 0}, {2, 4}};
    overlay->triangles.append({0, 1, 2});
    overlay->meshBounds = QRectF(2, 0, 2, 4);
    overlay->elementValues = {1};
    overlay->elementValueLabel = QStringLiteral("test native field");
    scene.setHybridOverlay(overlay);
    scene.setShowStrips(false);

    auto maximum = Layer("maximum", Frame(0.5, 0, 1, 4, 4), "diverging", "normal", 4);
    maximum.runId = overlay->runId;
    maximum.datasetId = QStringLiteral("state_eta_max");
    auto otherQuantity = Layer("velocity", Frame(0.25, 0, 10, 4, 4), "ocean", "normal", 5);
    otherQuantity.runId = overlay->runId;
    otherQuantity.datasetId = QStringLiteral("velocity");
    auto snapshot = Layer("snapshot", Frame(0.25, 0, 10, 4, 4), "ocean", "normal", 6);
    snapshot.runId = overlay->runId;
    snapshot.datasetId = QStringLiteral("state_eta_step_42");

    const auto pixmapAtZ = [&scene](double z) -> QGraphicsPixmapItem* {
        for (auto* item : scene.items())
            if (item->zValue() == z)
                if (auto* pixmap = qgraphicsitem_cast<QGraphicsPixmapItem*>(item)) return pixmap;
        return nullptr;
    };
    const auto nativeField = [&scene, &overlay]() -> QGraphicsPixmapItem* {
        for (auto* item : scene.items())
            if (item->toolTip().contains(overlay->elementValueLabel))
                if (auto* pixmap = qgraphicsitem_cast<QGraphicsPixmapItem*>(item)) return pixmap;
        return nullptr;
    };

    for (auto layer : {otherQuantity, snapshot}) {
        QVERIFY(scene.setWorkspaceRasterLayers({layer}));
        const auto* raster = pixmapAtZ(layer.zValue);
        QVERIFY(raster);
        const auto image = raster->pixmap().toImage();
        QCOMPARE(image.pixelColor(3, 0), image.pixelColor(0, 0));
        QVERIFY(image.pixelColor(3, 0).alpha() > 0);
        QVERIFY(!nativeField());
    }

    // Even when another result comes first, only the matching maximum's
    // columns are replaced and only its palette defines the native colours.
    QVERIFY(scene.setWorkspaceRasterLayers({otherQuantity, maximum, snapshot}));
    QVERIFY(pixmapAtZ(maximum.zValue));
    QCOMPARE(pixmapAtZ(maximum.zValue)->pixmap().toImage().pixelColor(3, 0).alpha(), 0);
    QVERIFY(pixmapAtZ(otherQuantity.zValue));
    QVERIFY(pixmapAtZ(snapshot.zValue));
    QVERIFY(pixmapAtZ(otherQuantity.zValue)->pixmap().toImage().pixelColor(3, 0).alpha() > 0);
    QVERIFY(pixmapAtZ(snapshot.zValue)->pixmap().toImage().pixelColor(3, 0).alpha() > 0);
    QVERIFY(nativeField());
    QCOMPARE(nativeField()->pixmap().toImage().pixelColor(1, 1), QColor(200, 0, 0));

    auto selectedFrame = maximum;
    selectedFrame.datasetId = snapshot.datasetId;
    QVERIFY(scene.setWorkspaceRasterLayers({selectedFrame}));
    QVERIFY(pixmapAtZ(selectedFrame.zValue));
    QVERIFY(pixmapAtZ(selectedFrame.zValue)->pixmap().toImage().pixelColor(3, 0).alpha() > 0);
    QVERIFY(!nativeField());

    maximum.supportMasks.push_back(nullptr);
    QVERIFY(scene.setWorkspaceRasterLayers({maximum}));
    QVERIFY(!nativeField());
}

void WorkspaceRendererTests::hybridDescriptionSelectsTheNativeDataset()
{
    QTemporaryDir root;
    QVERIFY(WriteBytes(root.filePath("nodes.txt"), "1 0\n2 0\n1 1\n"));
    QVERIFY(WriteBytes(root.filePath("triangles.txt"), "0 1 2\n"));
    QVERIFY(WriteBytes(root.filePath("field.txt"), "0.5\n"));
    const auto description = root.filePath("overlay.json");
    const QByteArray json = R"({
        "format":"nsktsh-hybrid-overlay", "version":1, "run_id":"hybrid-run",
        "grid":{"rows":4,"columns":4,"dx_m":1,"dy_m":1},
        "strips":[{"begin":0,"end":4,"method":"DG"}],
        "mesh":{
            "node_registration":"cell_center_y_from_south",
            "nodes":"nodes.txt","triangles":"triangles.txt","element_values":"field.txt"
            %1
        }
    })";
    const auto load = [&](const char* addition) {
        auto body = json;
        body.replace("%1", addition);
        if (!WriteBytes(description, body)) return std::shared_ptr<const HybridOverlay>{};
        return LoadHybridOverlay(description);
    };
    const auto implicit = load("");
    QVERIFY(implicit);
    QCOMPARE(implicit->elementValueDatasetId, QStringLiteral("state_eta_max"));
    const auto explicitFrame = load(", \"element_value_dataset_id\":\"state_eta_step_42\"");
    QVERIFY(explicitFrame);
    QCOMPARE(explicitFrame->elementValueDatasetId, QStringLiteral("state_eta_step_42"));
}

void WorkspaceRendererTests::hoverAndGaugeUseCellCenters()
{
    QTemporaryDir root;
    const QString path = root.filePath("registered.asc");
    QVERIFY(WriteBytes(path, "ncols 3\nnrows 3\nxllcorner 100\nyllcorner 200\ncellsize 10\n"
        "NODATA_value -9999\n-1 -1 -1\n-1 -1 -1\n-1 -1 -1\n"));
    GridDataset grid;
    QVERIFY(grid.loadASC(path));
    ParameterSet parameters;
    parameters.setDeltaXStep(10); parameters.setDeltaYStep(10);
    GridViewerWidget viewer;
    viewer.setParameterSet(&parameters);
    viewer.setGridDataset(&grid);
    viewer.resize(800, 600);
    viewer.show();
    QCoreApplication::processEvents();
    auto* view = viewer.findChild<QGraphicsView*>();
    QVERIFY(view);
    QTest::mouseMove(view->viewport(), view->mapFromScene(QPointF(0.1, 0.1)));
    const auto labels = viewer.findChildren<QLabel*>();
    QVERIFY(std::any_of(labels.begin(), labels.end(), [](auto* label) {
        return label->text().contains("105.0000, 225.0000");
    }));
    QPointF gauge;
    QVERIFY(viewer.mapTools()->gaugeCoordinateAt(QPointF(0.1, 0.1), &gauge));
    QCOMPARE(gauge, QPointF(grid.worldX(0), grid.worldY(0)));
    QCOMPARE(gauge, QPointF(105, 225));
}

void WorkspaceRendererTests::inundationSupportMasksPreserveObservedZero()
{
    GridScene scene;
    auto field = Frame(0, 0, 9);
    field->values = {0, 7, 9, 0};
    auto land = Frame(1); land->values = {1, 1, 0, 1};
    auto extent = Frame(1); extent->values = {1, 0, 1, 1};
    auto layer = Layer("arrival", field, "hot", "normal", 5);
    layer.supportMasks = {land, nullptr};
    QVERIFY(scene.setWorkspaceRasterLayers({layer}));
    QVERIFY(scene.items().isEmpty()); // In-flight masks never imply valid support.
    layer.supportMasks = {land, extent};
    QVERIFY(scene.setWorkspaceRasterLayers({layer}));
    auto* item = qgraphicsitem_cast<QGraphicsPixmapItem*>(scene.items().front());
    QVERIFY(item);
    const auto image = item->pixmap().toImage();
    QCOMPARE(image.pixelColor(0, 0).alpha(), 255); // Observed arrival at t=0.
    QCOMPARE(image.pixelColor(1, 1).alpha(), 255);
    QCOMPARE(image.pixelColor(1, 0).alpha(), 0);   // Extent excludes a nonzero value.
    QCOMPARE(image.pixelColor(0, 1).alpha(), 0);   // Land excludes a nonzero value.
    auto replacementExtent = Frame(1);
    layer.supportMasks = {land, replacementExtent};
    QVERIFY(scene.setWorkspaceRasterLayers({layer}));
    item = qgraphicsitem_cast<QGraphicsPixmapItem*>(scene.items().front());
    QVERIFY(item);
    QCOMPARE(item->pixmap().toImage().pixelColor(1, 0).alpha(), 255); // Cache key includes masks.
    layer.supportMasks = {Frame(1, 0, 1, 3, 2)};
    QVERIFY(!scene.setWorkspaceRasterLayers({layer})); // Bad support cannot replace accepted state.
}

void WorkspaceRendererTests::windowLoadsInundationSupportMasks_data()
{
    QTest::addColumn<QString>("mode");
    for (const auto& mode : {"valid", "missing", "ambiguous", "wrong-epoch"})
        QTest::newRow(mode) << QString::fromLatin1(mode);
}

void WorkspaceRendererTests::windowLoadsInundationSupportMasks()
{
    QFETCH(QString, mode);
    QTemporaryDir root;
    const QString package = WriteInundationPackage(root, mode);
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    auto* dataset = project->resultDatasetForPath(package, &error);
    QVERIFY2(dataset, qPrintable(error));
    dataset->setCacheByteBudget(0); // Exercise asynchronous weak handoffs, not a warm cache.
    const QString layer = project->addResultLayer(dataset->runId(), package, "arrival");
    QVERIFY(!layer.isEmpty());
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* scene = window.gridViewer_->scene();
    QTRY_VERIFY_WITH_TIMEOUT(window.gridViewer_->activeFrame(), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!project->resultFrameLoading(package, "initial-land"), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!project->resultFrameLoading(package, "observed-wet"), 10000);
    QGraphicsPixmapItem* raster = nullptr;
    for (auto* item : scene->items()) {
        if (auto* pixmap = qgraphicsitem_cast<QGraphicsPixmapItem*>(item)) raster = pixmap;
    }
    if (mode != "valid") {
        QVERIFY(!raster); // Missing/ambiguous/stale evidence is not a transparent-zero heuristic.
        return;
    }
    QVERIFY(raster);
    const auto image = raster->pixmap().toImage();
    QCOMPARE(image.pixelColor(0, 0).alpha(), 255);
    QCOMPARE(image.pixelColor(1, 1).alpha(), 255);
    QCOMPARE(image.pixelColor(1, 0).alpha(), 0);
    QCOMPARE(image.pixelColor(0, 1).alpha(), 0);
    QCOMPARE(dataset->cachedBytes(), 0ULL);
}

void WorkspaceRendererTests::twoViewsKeepIndependentOrderPaletteRangeAndBlend()
{
    const auto oceanFrame = Frame(1.0);
    const auto redFrame = Frame(1.0);

    GridScene firstView;
    QString error;
    QVERIFY2(firstView.setWorkspaceRasterLayers({
        Layer(QStringLiteral("ocean"), oceanFrame,
              QStringLiteral("ocean"), QStringLiteral("normal"), 1.0),
        Layer(QStringLiteral("red"), redFrame,
              QStringLiteral("diverging"), QStringLiteral("normal"), 2.0),
    }, &error), qPrintable(error));
    QCOMPARE(firstView.workspaceRasterLayerCount(), 2);
    const QColor firstColor = RenderCenter(firstView);
    QVERIFY(firstColor.red() >= 198);
    QVERIFY(firstColor.green() <= 2);
    QVERIFY(firstColor.blue() <= 2);

    GridScene secondView;
    QVERIFY2(secondView.setWorkspaceRasterLayers({
        Layer(QStringLiteral("red"), redFrame,
              QStringLiteral("diverging"), QStringLiteral("normal"), 1.0),
        Layer(QStringLiteral("ocean"), oceanFrame,
              QStringLiteral("ocean"), QStringLiteral("normal"), 2.0),
    }, &error), qPrintable(error));
    const QColor secondColor = RenderCenter(secondView);
    QVERIFY(secondColor.red() <= 2);
    QVERIFY(secondColor.green() >= 253);
    QVERIFY(secondColor.blue() >= 126 && secondColor.blue() <= 130);
    QVERIFY(firstColor != secondColor);

    WorkspaceRasterLayerPresentation multiplied = Layer(
        QStringLiteral("red"), redFrame, QStringLiteral("diverging"),
        QStringLiteral("multiply"), 2.0);
    QVERIFY2(secondView.setWorkspaceRasterLayers({
        Layer(QStringLiteral("ocean"), oceanFrame,
              QStringLiteral("ocean"), QStringLiteral("normal"), 1.0),
        multiplied,
    }, &error), qPrintable(error));
    const QColor multipliedColor = RenderCenter(secondView);
    QVERIFY(multipliedColor.red() <= 2);
    QVERIFY(multipliedColor.green() <= 2);
    QVERIFY(multipliedColor.blue() <= 2);

    WorkspaceRasterLayerPresentation ranged = Layer(
        QStringLiteral("range"), Frame(1.0, 0.0, 2.0),
        QStringLiteral("hot"), QStringLiteral("normal"), 1.0);
    QVERIFY2(firstView.setWorkspaceRasterLayers({ranged}, &error),
             qPrintable(error));
    const QColor automaticRange = RenderCenter(firstView);
    ranged.rangeMinimum = 0.0;
    ranged.rangeMaximum = 4.0;
    QVERIFY2(firstView.setWorkspaceRasterLayers({ranged}, &error),
             qPrintable(error));
    const QColor fixedRange = RenderCenter(firstView);
    QVERIFY(automaticRange != fixedRange);
}

void WorkspaceRendererTests::invalidReplacementIsTransactional()
{
    GridScene scene;
    QString error;
    QVERIFY(scene.setWorkspaceRasterLayers({
        Layer(QStringLiteral("accepted"), Frame(1.0),
              QStringLiteral("ocean"), QStringLiteral("normal"), 1.0),
    }, &error));
    QCOMPARE(scene.workspaceRasterLayerCount(), 1);

    const auto twoByTwo = Frame(1.0, 0.0, 1.0, 2, 2);
    const auto threeByTwo = Frame(1.0, 0.0, 1.0, 3, 2);
    QVERIFY(!scene.setWorkspaceRasterLayers({
        Layer(QStringLiteral("first"), twoByTwo,
              QStringLiteral("ocean"), QStringLiteral("normal"), 1.0),
        Layer(QStringLiteral("second"), threeByTwo,
              QStringLiteral("hot"), QStringLiteral("screen"), 2.0),
    }, &error));
    QVERIFY(error.contains(QStringLiteral("shape")));
    QCOMPARE(scene.workspaceRasterLayerCount(), 1);
}

void WorkspaceRendererTests::sharedProjectCacheAndTwoViewPersistence()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString package = CreateTwoFieldPackage(root);
    QVERIFY(!package.isEmpty());

    Project project;
    project.setResultDirectory(package);
    QString error;
    ResultDataset* first = project.resultDatasetForPath(package, &error);
    QVERIFY2(first != nullptr, qPrintable(error));
    ResultDataset* second = project.resultDatasetForPath(package, &error);
    QCOMPARE(second, first);
    QCOMPARE(project.cachedResultDatasetCount(), 1);
    QCOMPARE(first->datasetCount(), 2);
    QCOMPARE(first->frame(QStringLiteral("state_eta_max"))->values.front(), 4.0);

    const QStringList packageLayers = project.addResultPackageLayers(
        first->runId(), package, &error);
    QCOMPARE(packageLayers.size(), 2);
    QCOMPARE(project.layers().size(), 3); // one group plus two raster fields
    QString instantaneousId;
    for (const WorkspaceLayerData& layer : project.layers()) {
        if (layer.datasetId == QStringLiteral("state_eta")) {
            instantaneousId = layer.id;
        }
    }
    QVERIFY(!instantaneousId.isEmpty());
    const WorkspaceViewState* overview = project.view(project.views().front().id);
    QVERIFY(overview != nullptr);
    int visibleRasterCount = 0;
    for (const WorkspaceLayerState& state : overview->layers) {
        const WorkspaceLayerData* layer = project.document().layer(state.layerId);
        if (layer && (layer->kind == WorkspaceLayerKind::ResultField ||
                      layer->kind == WorkspaceLayerKind::TimeFrame) &&
            state.visible) {
            ++visibleRasterCount;
            QCOMPARE(layer->datasetId, QStringLiteral("state_eta_max"));
        }
    }
    QCOMPARE(visibleRasterCount, 1);

    const QString detailView = project.addView({}, QStringLiteral("Detail"));
    QVERIFY(!detailView.isEmpty());
    QVERIFY2(project.moveLayerInView(
        detailView, instantaneousId, 0, &error), qPrintable(error));
    WorkspaceLayerState detailState = project.view(detailView)->layers.front();
    detailState.opacity = 0.4;
    detailState.palette = QStringLiteral("diverging");
    detailState.blendMode = QStringLiteral("screen");
    detailState.rangeMinimum = -1.0;
    detailState.rangeMaximum = 5.0;
    QVERIFY2(project.setLayerState(detailView, detailState, &error), qPrintable(error));
    WorkspaceCameraState camera;
    camera.centerX = 17.0;
    camera.centerY = 23.0;
    camera.zoom = 3.5;
    QVERIFY2(project.setViewLayout(
        detailView, QByteArrayLiteral("geometry"), QByteArrayLiteral("layout"),
        camera, &error), qPrintable(error));

    const QString documentPath =
        QDir(root.path()).filePath(QStringLiteral("workspace.tsunamiproj"));
    QVERIFY2(project.saveProject(documentPath, &error), qPrintable(error));
    QVERIFY(!project.isDirty());
    QCOMPARE(project.addResultPackageLayers(first->runId(), package, &error),
             packageLayers);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!project.isDirty());
    Project reopened;
    QVERIFY2(reopened.loadProject(documentPath, &error), qPrintable(error));
    QCOMPARE(reopened.views().size(), 2);
    QCOMPARE(reopened.view(detailView)->layers.front().layerId, instantaneousId);
    QCOMPARE(reopened.view(detailView)->layers.front().palette,
             QStringLiteral("diverging"));
    QCOMPARE(reopened.view(detailView)->layers.front().rangeMinimum.value(), -1.0);
    QCOMPARE(reopened.view(detailView)->camera.zoom, 3.5);
    ResultDataset* reopenedFirst = reopened.resultDatasetForPath(package, &error);
    QVERIFY2(reopenedFirst != nullptr, qPrintable(error));
    QCOMPARE(reopened.resultDatasetForPath(package, &error), reopenedFirst);
    QCOMPARE(reopened.cachedResultDatasetCount(), 1);
}

void WorkspaceRendererTests::realWindowsShareDataButKeepIndependentRenderState()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString package = CreateTwoFieldPackage(root);
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    project->setResultDirectory(package);
    QString error;
    ResultDataset* sharedDataset = project->resultDatasetForPath(package, &error);
    QVERIFY2(sharedDataset != nullptr, qPrintable(error));
    const QStringList rasterLayerIds = project->addResultPackageLayers(
        sharedDataset->runId(), package, &error);
    QCOMPARE(rasterLayerIds.size(), 2);
    const QString firstViewId = project->views().front().id;
    const QString secondViewId = project->addView({}, QStringLiteral("Second"));
    QVERIFY(!secondViewId.isEmpty());

    QString etaLayerId;
    QString etaMaximumLayerId;
    for (const WorkspaceLayerData& layer : project->layers()) {
        if (layer.datasetId == QStringLiteral("state_eta")) etaLayerId = layer.id;
        if (layer.datasetId == QStringLiteral("state_eta_max")) {
            etaMaximumLayerId = layer.id;
        }
    }
    QVERIFY(!etaLayerId.isEmpty());
    QVERIFY(!etaMaximumLayerId.isEmpty());
    const auto makeVisible = [&](const QString& viewId, const QString& layerId,
                                 const QString& palette) {
        const WorkspaceViewState* view = project->view(viewId);
        QVERIFY(view != nullptr);
        const auto found = std::find_if(
            view->layers.cbegin(), view->layers.cend(),
            [&layerId](const WorkspaceLayerState& state) {
                return state.layerId == layerId;
            });
        QVERIFY(found != view->layers.cend());
        WorkspaceLayerState state = *found;
        state.visible = true;
        state.palette = palette;
        QVERIFY2(project->setLayerState(viewId, state, &error), qPrintable(error));
    };
    makeVisible(firstViewId, etaLayerId, QStringLiteral("ocean"));
    makeVisible(firstViewId, etaMaximumLayerId, QStringLiteral("diverging"));
    makeVisible(secondViewId, etaLayerId, QStringLiteral("hot"));
    makeVisible(secondViewId, etaMaximumLayerId, QStringLiteral("terrain"));
    QVERIFY(project->moveLayerInView(firstViewId, etaMaximumLayerId,
                                     project->view(firstViewId)->layers.size() - 1,
                                     &error));
    QVERIFY(project->moveLayerInView(secondViewId, etaLayerId,
                                     project->view(secondViewId)->layers.size() - 1,
                                     &error));

    {
        MainWindow firstWindow(project, firstViewId, nullptr, retirement_.coordinator());
        MainWindow secondWindow(project, secondViewId, nullptr, retirement_.coordinator());
        QCOMPARE(project->openViewWindowCount(), 2);
        auto* firstViewer = firstWindow.findChild<GridViewerWidget*>();
        auto* secondViewer = secondWindow.findChild<GridViewerWidget*>();
        QVERIFY(firstViewer != nullptr);
        QVERIFY(secondViewer != nullptr);
        QCOMPARE(firstViewer->scene()->workspaceRasterLayerCount(), 2);
        QCOMPARE(secondViewer->scene()->workspaceRasterLayerCount(), 2);
        QVERIFY(RenderCenter(*firstViewer->scene()) !=
                RenderCenter(*secondViewer->scene()));
        QCOMPARE(project->resultDatasetForPath(package, &error), sharedDataset);
        QCOMPARE(project->cachedResultDatasetCount(), 1);
    }
    QCOMPARE(project->openViewWindowCount(), 0);
}

void WorkspaceRendererTests::mapStylesRebuildOnlyTheChangedRaster()
{
    QTemporaryDir root;
    const QString package = CreateTwoFieldPackage(root);
    auto project = QSharedPointer<Project>::create();
    QString error;
    auto* dataset = project->resultDatasetForPath(package, &error);
    QVERIFY2(dataset, qPrintable(error));
    const QString id = project->addResultLayer(dataset->runId(), package, QStringLiteral("state_eta_max"));
    QVERIFY(!id.isEmpty());
    const QString terrain = root.filePath(QStringLiteral("styles.asc"));
    QVERIFY(WriteBytes(terrain, "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n"
                                "NODATA_value -9999\n-1 2\n-2 2\n"));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    window.loadBathymetry(terrain);
    QTRY_COMPARE(project->bathymetryPath(), terrain);
    auto* first = window.gridViewer_;
    QTRY_VERIFY(first->activeFrame());
    const QString firstId = window.viewId();
    const QString secondId = project->addView({}, QStringLiteral("Second"));
    window.openMapWindow(secondId);
    window.mapArea_->setViewMode(QMdiArea::SubWindowView);
    window.mapArea_->tileSubWindows();
    QVERIFY(window.extraMaps_.front().viewer);
    auto* second = window.extraMaps_.front().viewer.data();
    QVERIFY(second->isVisible());
    QSignalSpy firstRebuilds(first->scene(), &GridScene::rasterRebuilt);
    QSignalSpy secondRebuilds(second->scene(), &GridScene::rasterRebuilt);
    QSignalSpy secondPresentations(second, &GridViewerWidget::terrainContextChanged);
    QList<int> firstCounts, secondCounts;
    const auto apply = [&](const WorkspaceLayerState& state) {
        firstRebuilds.clear();
        secondRebuilds.clear();
        QVERIFY2(project->setLayerState(firstId, state, &error), qPrintable(error));
        firstCounts.append(firstRebuilds.size());
        secondCounts.append(secondRebuilds.size());
    };
    const auto stateFor = [&](const QString& layerId) {
        for (const auto& state : project->view(firstId)->layers)
            if (state.layerId == layerId) return state;
        return WorkspaceLayerState{};
    };
    const auto shorelineItems = [&] {
        QList<QGraphicsPathItem*> result;
        for (auto* item : first->scene()->items())
            if (item->data(0).toString() == QStringLiteral("shoreline"))
                result.append(static_cast<QGraphicsPathItem*>(item));
        return result;
    };
    const auto shoreline = shorelineItems();
    QVERIFY(!shoreline.isEmpty());
    auto line = stateFor(WorkspaceDocument::ShorelineLayerId);
    line.style.insert(WorkspaceLayerStyle::LineColor, QStringLiteral("#fe21a5"));
    apply(line);
    QCOMPARE(first->scene()->shorelineColor(), QColor("#fe21a5"));
    const auto recolouredShoreline = shorelineItems();

    auto result = stateFor(id);
    result.style.insert(WorkspaceLayerStyle::Legend, true);
    result.style.insert(WorkspaceLayerStyle::LegendCorner, QStringLiteral("bottom_right"));
    apply(result);
    QVERIFY(first->legendAt(QStringLiteral("bottom_right"))->isVisible());
    result.style.insert(WorkspaceLayerStyle::LegendCorner, QStringLiteral("top_left"));
    apply(result);
    QVERIFY(first->legendAt(QStringLiteral("top_left"))->isVisible());
    result.style.insert(WorkspaceLayerStyle::Legend, false);
    apply(result);
    QVERIFY(!first->legendAt(QStringLiteral("top_left"))->isVisible());
    result.palette = QStringLiteral("hot_r");
    apply(result);
    result.rangeMinimum = 0.0;
    result.rangeMaximum = 12.0;
    apply(result);

    qInfo() << "Style rebuilds (line, legend on, corner, off, palette, range):"
            << firstCounts << secondCounts << "other-map terrain notifications:" << secondPresentations.size();
    QCOMPARE(firstCounts, (QList<int>{0, 0, 0, 0, 1, 1}));
    QCOMPARE(secondCounts, (QList<int>{0, 0, 0, 0, 0, 0}));
    QCOMPARE(secondPresentations.size(), 0);
    QCOMPARE(shoreline, recolouredShoreline);
}

void WorkspaceRendererTests::terrainAndPackagePublicationsPresentOnce_data()
{
    QTest::addColumn<bool>("evictFirstFrame");
    QTest::newRow("frame-admitted-with-package") << false;
    QTest::newRow("frame-published-separately") << true;
}

void WorkspaceRendererTests::terrainAndPackagePublicationsPresentOnce()
{
    QFETCH(bool, evictFirstFrame);
    QTemporaryDir root;
    const QString package = CreateTwoFieldPackage(root);
    QVERIFY(!package.isEmpty());
    const QString terrain = root.filePath(QStringLiteral("publication.asc"));
    QVERIFY(WriteBytes(terrain, "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n"
                                "NODATA_value -9999\n-1 2\n-2 2\n"));
    auto project = QSharedPointer<Project>::create();
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    window.show();
    const QString firstId = window.viewId();
    const QString secondId = project->addView({}, QStringLiteral("Second"));
    window.openMapWindow(secondId);
    window.mapArea_->setViewMode(QMdiArea::SubWindowView);
    window.mapArea_->tileSubWindows();
    auto* first = window.gridViewer_;
    auto* second = window.extraMaps_.front().viewer.data();
    QVERIFY(second && second->isVisible());
    QHash<GridViewerWidget*, int> presentations;
    connect(&window, &MainWindow::mapPresented, this, [&](GridViewerWidget* viewer) { ++presentations[viewer]; });
    QSignalSpy firstRebuilds(first->scene(), &GridScene::rasterRebuilt);
    QSignalSpy secondRebuilds(second->scene(), &GridScene::rasterRebuilt);

    QSignalSpy terrainFinished(project.get(), &Project::sharedDataChanged);
    window.loadBathymetry(terrain);
    QTRY_COMPARE(terrainFinished.size(), 1);
    QCOMPARE(project->bathymetryPath(), terrain);
    QCOMPARE(first->scene()->sceneRect(), QRectF(0, 0, 2, 2));
    QCOMPARE(second->scene()->sceneRect(), QRectF(0, 0, 2, 2));
    const QList<qsizetype> terrainCounts{presentations.value(first), presentations.value(second),
                                         firstRebuilds.size(), secondRebuilds.size()};
    presentations.clear();
    firstRebuilds.clear();
    secondRebuilds.clear();

    QList<int> admitted;
    if (evictFirstFrame) {
        connect(project.get(), &Project::resultPackageFinished, this, [&](const QString& path, bool success, const QString&) {
            if (success) project->cachedResultDatasetForPath(path)->setCacheByteBudget(0);
        });
    }
    connect(project.get(), &Project::resultPackagePublished, this, [&](const QString&) {
        admitted = {presentations.value(first), presentations.value(second)};
    });
    window.openResultPackage(package, {}, {}, firstId);
    QTRY_VERIFY(first->activeFrame());
    QCOMPARE(first->scene()->workspaceRasterLayerCount(), 1);
    QCOMPARE(second->scene()->workspaceRasterLayerCount(), 0);
    const QList<qsizetype> packageCounts{presentations.value(first), presentations.value(second),
                                         firstRebuilds.size(), secondRebuilds.size()};
    qInfo() << "Terrain presentations and rebuilds:" << terrainCounts
            << "Package through first frame:" << packageCounts
            << "Presentations at package admission:" << admitted;
    QCOMPARE(terrainCounts, (QList<qsizetype>{1, 1, 1, 1}));
    QCOMPARE(admitted, (QList<int>{1, 1}));
    QCOMPARE(packageCounts, (QList<qsizetype>{evictFirstFrame ? 2 : 1, 1, 1, 0}));
}

void WorkspaceRendererTests::parameterEditorsRejectInvalidCellsAndShareChanges()
{
    ParameterSet parameters;
    SourceParams source;
    source.name = QStringLiteral("Source_1");
    source.centerX = 12.123456789012344;
    source.radius1 = 3.0;
    source.radius2 = 2.0;
    parameters.addSource(source);
    ParameterEditorWidget first(&parameters);
    ParameterEditorWidget second(&parameters);
    auto* table = first.findChild<QTableWidget*>(QStringLiteral("sourceTable"));
    auto* otherTable = second.findChild<QTableWidget*>(QStringLiteral("sourceTable"));
    auto* message = first.findChild<QLabel*>(QStringLiteral("sourceValidationMessage"));
    QVERIFY(table && otherTable && message);
    QSignalSpy changes(&parameters, &ParameterSet::parameterChanged);
    const auto original = parameters.toSnapshot();
    for (const auto& text : {QStringLiteral("oops"), QStringLiteral("nan"),
                             QStringLiteral("inf"), QStringLiteral("12tail")}) {
        table->item(0, 2)->setText(text);
        QCOMPARE(parameters.toSnapshot(), original);
        QCOMPARE(changes.count(), 0);
        QVERIFY(!message->text().isEmpty());
        QCOMPARE(table->item(0, 2)->text(), QString::number(source.centerX, 'g', 17));
    }
    table->item(0, 1)->setText(QStringLiteral("1"));
    table->item(0, 4)->setText(QStringLiteral("0"));
    QCOMPARE(parameters.toSnapshot(), original);
    QCOMPARE(changes.count(), 0);
    table->item(0, 2)->setText(QStringLiteral("23.5"));
    QCOMPARE(parameters.sources().front().centerX, 23.5);
    QCOMPARE(otherTable->item(0, 2)->text(), QStringLiteral("23.5"));
    QCOMPARE(changes.count(), 1);
    QVERIFY(message->text().isEmpty());

    QString error;
    QVERIFY(!first.loadFromFile(QStringLiteral("missing-input.par"), &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(parameters.sources().front().centerX, 23.5);
}

void WorkspaceRendererTests::cflEstimateUsesGridAndRemainsAdvisory()
{
    ParameterSet parameters;
    ParameterEditorWidget editor(&parameters);
    GridDataset grid;
    GridDataset::ParsedGrid parsed;
    parsed.rows = 1;
    parsed.cols = 2;
    parsed.data = {{100.0, 900.0}};
    grid.applyParsedData(std::move(parsed));
    editor.setGridDataset(&grid);
    auto* label = editor.findChild<QLabel*>(QStringLiteral("cflEstimateLabel"));
    QVERIFY(label);
    QVERIFY(label->text().contains(QString::number(parameters.computeCFL(900.0), 'f', 4)));
    QVERIFY(label->text().contains(QStringLiteral("estimate")));
    QVERIFY(!label->text().contains(QStringLiteral("[OK]")));
    parameters.setCoordSystem(CoordSystem::Spherical);
    QVERIFY(label->text().contains(QStringLiteral("Unavailable")));
}

void WorkspaceRendererTests::unresolvedProjectInputsDisableEditingUntilRepaired()
{
    QTemporaryDir root;
    const QString parPath = root.filePath(QStringLiteral("missing.par"));
    const QString documentPath = root.filePath(QStringLiteral("legacy.tsunamiproj"));
    QVERIFY(WriteBytes(documentPath, QJsonDocument(QJsonObject{
        {QStringLiteral("parFile"), parPath}}).toJson()));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->loadProject(documentPath));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* editor = window.findChild<ParameterEditorWidget*>();
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    QVERIFY(editor && runner);
    QVERIFY(!editor->isEnabled());
    QVERIFY(runner->isEnabled()); // History/cancellation remain reachable.
    QVERIFY(!runner->projectInputsAvailable());
    ParameterSet replacement;
    replacement.setTimesteps(123);
    QVERIFY(replacement.saveToFile(parPath));
    QVERIFY(editor->loadFromFile(parPath));
    project->setParFilePath(parPath);
    QVERIFY(editor->isEnabled());
    QVERIFY(runner->projectInputsAvailable());
    QCOMPARE(editor->parameterSet()->timesteps(), 123);
    QVERIFY(project->loadWarnings().isEmpty());
}

void WorkspaceRendererTests::closingLastViewHonorsCancelAndSavesParameters()
{
    QTemporaryDir root;
    const QString path = root.filePath(QStringLiteral("close-save.tsunamiproj"));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->saveProject(path));
    UiRetirementObservedWindow window(project, {}, nullptr, retirement_.coordinator());
    project->parameterSet()->setTimesteps(4567);
    QTimer::singleShot(0, &window, [&window]() {
        if (auto* dialog = window.findChild<QMessageBox*>())
            dialog->button(QMessageBox::Cancel)->click();
    });
    QCloseEvent cancelled;
    QApplication::sendEvent(&window, &cancelled);
    QVERIFY(!cancelled.isAccepted());
    QCOMPARE(window.acceptedCloseCount(), 0);
    QVERIFY(project->ioRetirementGroup()->isAdmissionOpen());
    QVERIFY(project->isDirty());
    QCOMPARE(project->parameterSet()->timesteps(), 4567);

    QTimer::singleShot(0, &window, [&window]() {
        if (auto* dialog = window.findChild<QMessageBox*>())
            dialog->button(QMessageBox::Save)->click();
    });
    QCloseEvent saved;
    QApplication::sendEvent(&window, &saved);
    QTRY_COMPARE_WITH_TIMEOUT(window.acceptedCloseCount(), 1, 15000);
    QVERIFY(!project->isDirty());
    Project reopened;
    QVERIFY(reopened.loadProject(path));
    QCOMPARE(reopened.parameterSet()->timesteps(), 4567);
}

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiWidgetTest-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    WorkspaceRendererTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "WorkspaceRendererTests.moc"
