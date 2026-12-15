#include "NativeResultFixture.h"
#include "UiRetirementTestOwner.h"
#include "io/Hdf5Raster.h"
#include "model/GridDataset.h"
#include "model/MarigramSeries.h"
#include "model/Project.h"
#include "solver/SolverResultPackage.h"
#include "ui/GridViewerWidget.h"
#include "ui/Localization.h"
#include "ui/MainWindow.h"
#include "ui/MarigramTool.h"
#include "ui/MapToolBox.h"
#include "ui/WorkspaceMapTools.h"

#include <QAction>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QGraphicsView>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QtTest>

#include <cmath>

namespace {
using NativeFixture::Hash;
using NativeFixture::Path;
using NativeFixture::Read;
using NativeFixture::Write;

constexpr auto Eta = "water_surface_elevation";
constexpr auto Maximum = "maximum_water_surface_elevation";
constexpr auto Wet = "wet_dry_mask";
constexpr auto Crs = "EPSG:4326";

bool Package(const QString& path, bool timed, qsizetype finalFramePadding = 0)
{
    struct Dataset {
        QString id, type, units;
        int step;
        double seconds;
        QByteArray matrix;
    };
    QList<Dataset> fields{{"eta_max", Maximum, "m", 55, 5500, "4 8\n6 9\n10 11\n"}};
    if (timed) fields.append({
        {"eta_0", Eta, "m", 0, 0, "1 4\n2 5\n3 6\n"},
        {"eta_1", Eta, "m", 1, 150, "\xEF\xBB\xBF" "  -9999 5\r\n\r\n7 9\r\n6 8\r\n"},
        {"eta_2", Eta, "m", 4, 600, "99 4\n1 6\n2 7\n"},
        {"wet_2", Wet, "1", 4, 600, "0 1\n1 1\n1 1\n"},
        {"eta_3", Eta, "m", 55, 5500, "4 -3\n6 -5\n7 -6"},
        {"u", "velocity_u", "m/s", 55, 5500, "6 6\n6 6\n6 6\n"}
    });
    for (auto& field : fields)
        if (field.id == QStringLiteral("eta_3") && finalFramePadding > 0)
            field.matrix.append(QByteArray(finalFramePadding, ' '));
    if (!QDir().mkpath(Path(path, "results"))) return false;
    const auto run = QDir(path).dirName();
    QByteArray index = QString("NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=%2\n")
        .arg(run).arg(fields.size()).toUtf8();
    QJsonArray artifacts;
    const auto artifact = [&artifacts](const QString& id, const QString& filename, const QString& type,
                                      const QJsonArray& shape, const QByteArray& bytes) {
        artifacts.append(QJsonObject{{"id", id}, {"path", filename}, {"dtype", type},
            {"media_type", "text/plain; charset=utf-8"}, {"sha256", Hash(bytes)}, {"shape", shape},
            {"required", true}, {"size_bytes", bytes.size()}});
    };
    for (qsizetype i = 0; i < fields.size(); ++i) {
        const auto& field = fields.at(i);
        const auto filename = QStringLiteral("results/%1.txt").arg(field.id);
        if (!Write(Path(path, filename), field.matrix)) return false;
        artifact(field.id, filename, "float64-text-matrix", {3, 2}, field.matrix);
        const auto put = [&index, i](const char* key, const QString& value) {
            index += QStringLiteral("dataset.%1.%2=%3\n").arg(i).arg(QLatin1String(key), value).toUtf8();
        };
        put("id", field.id);
        put("artifact_id", field.id);
        put("dataset_type", field.type);
        put("timestep", QString::number(field.step));
        put("time_seconds", QString::number(field.seconds));
        put("rows", "3");
        put("columns", "2");
        put("orientation", "x_rows_y_columns");
        put("dtype", "float64");
        put("units", field.units);
        put("horizontal_crs", Crs);
        put("vertical_datum", "MSL");
        put("sha256", Hash(field.matrix));
    }
    if (!Write(Path(path, "results/index.v1"), index)) return false;
    artifact("result_index", "results/index.v1", "result-index-v1", {fields.size()}, index);
    auto manifest = QJsonObject{{"schema_version", 1}, {"run_id", run}, {"build", QJsonObject{}},
        {"runtime", QJsonObject{}}, {"effective_config", QJsonObject{}}, {"artifacts", artifacts},
        {"started_at_utc", "2026-12-15T00:00:00Z"}, {"finished_at_utc", "2026-12-15T00:00:01Z"},
        {"terminal_outcome", QJsonObject{{"status", "completed"}, {"code", "completed"},
          {"message", "marigram fixture"}, {"exit_code", 0}, {"details", QJsonArray{}}}}};
    return Write(Path(path, "run_manifest.json"), QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}

void LoadTerrain(GridDataset& terrain)
{
    GridDataset::ParsedGrid grid;
    grid.rows = 2;
    grid.cols = 3;
    grid.xllCorner = 130;
    grid.yllCorner = 39;
    grid.cellSize = 0.25;
    grid.georeferenced = true;
    grid.hasNoData = true;
    grid.data = {{10, 11, 12}, {13, 14, -9999}};
    terrain.applyParsedData(std::move(grid));
}

QAction* Action(GridViewerWidget& map, const char* name = "mapMarigramAction")
{
    return map.findChild<QAction*>(QString::fromLatin1(name));
}

void Click(GridViewerWidget& map, int row, int column, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    auto* view = map.findChild<QGraphicsView*>();
    QTest::mouseClick(view->viewport(), Qt::LeftButton, modifiers, view->mapFromScene({column + 0.5, row + 0.5}));
}
}

class MarigramTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void exactPhysicalTimesNoDataDryAndOrientation();
    void hdf5WindowAndNoData();
    void nativeAndRecordedGauge();
    void onlyMaxima();
    void mapInteractionAndExports();
    void workerCancellationAndCache();
    void dockFollowsMapWindow();
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private:
    UiRetirementTestOwner retirement_;
    QTemporaryDir settings_;
};

void MarigramTests::initTestCase()
{
    QVERIFY(settings_.isValid());
    QApplication::setQuitOnLastWindowClosed(false);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
    QCoreApplication::setOrganizationName(QStringLiteral("NskTSH.MarigramTests"));
    QCoreApplication::setApplicationName(QStringLiteral("MarigramTests"));
    const QString language = qEnvironmentVariable("TSUNAMI_UI_LANGUAGE", "en");
    const bool russian = language == QStringLiteral("ru");
    QLocale::setDefault(QLocale(russian ? QStringLiteral("ru_RU") : QStringLiteral("en_US")));
    // InstallTranslators intentionally suppresses localization in test mode.
    // Keep test mode for all filesystem operations and widget construction.
    QStandardPaths::setTestModeEnabled(false);
    InstallTranslators(*qApp, language);
    QStandardPaths::setTestModeEnabled(true);
    QCOMPARE(QCoreApplication::translate("GridViewerWidget", "Marigram"),
             russian ? QStringLiteral("Мареограмма") : QStringLiteral("Marigram"));
    QCOMPARE(QCoreApplication::translate("MarigramTool", "Water level η (m)"),
             russian ? QStringLiteral("Уровень воды η (м)") : QStringLiteral("Water level η (m)"));
}

void MarigramTests::exactPhysicalTimesNoDataDryAndOrientation()
{
    QTemporaryDir root;
    const auto path = root.filePath("japan-synthetic");
    QVERIFY(Package(path, true));
    ResultDataset result;
    QString error;
    QVERIFY2(result.loadRunPackage(path, {}, &error), qPrintable(error));
    auto frame = result.frame("eta_0");
    QVERIFY(frame);
    GridDataset terrain;
    LoadTerrain(terrain);
    auto source = MarigramSeries::prepare(result, "eta_0", *frame, &terrain);
    QCOMPARE(source.frames.size(), 4);
    QCOMPARE(source.center(0, 0), QPointF(130.125, 39.375));
    const auto marigram = MarigramSeries::read(source, 0, 0, true);
    QVERIFY2(marigram.error.isEmpty(), qPrintable(marigram.error));
    QCOMPARE(marigram.point.samples.size(), 4);
    QCOMPARE(marigram.point.samples.at(0), QPointF(0, 1));
    QCOMPARE(marigram.point.samples.at(1).x(), 150);
    QVERIFY(std::isnan(marigram.point.samples.at(1).y()));
    QCOMPARE(marigram.point.samples.at(2).x(), 600);
    QVERIFY(std::isnan(marigram.point.samples.at(2).y()));
    QCOMPARE(marigram.point.samples.at(3), QPointF(5500, 4));
    QCOMPARE(MarigramSeries::read(source, 1, 1, true).point.samples,
             (QList<QPointF>{{0, 5}, {150, 9}, {600, 6}, {5500, -5}}));
    QCOMPARE(MarigramSeries::read(source, 1, 0, true).point.samples,
             (QList<QPointF>{{0, 4}, {150, 5}, {600, 4}, {5500, -3}}));
    auto flipped = source.frames.first().eta;
    flipped.flipRows = true;
    QCOMPARE(MarigramSeries::readCell(flipped, 0, 2).value_or(0.0), 6.0);
    const auto land = MarigramSeries::read(source, 1, 2, false);
    QCOMPARE(land.point.samples.size(), 4);
    for (const auto& pair : land.point.samples) QVERIFY(std::isnan(pair.y()));
    QCOMPARE(MarigramSeries::prepare(result, "eta_max", *frame, &terrain).frames.size(), 4);
    QVERIFY(MarigramSeries::prepare(result, "u", *frame, &terrain).frames.isEmpty());

    QFile changed(source.frames.at(1).eta.path);
    QVERIFY(changed.open(QIODevice::ReadWrite));
    QVERIFY(changed.seek(changed.size() - 3));
    QCOMPARE(changed.write("7"), 1);
    changed.close();
    QVERIFY(!MarigramSeries::read(source, 0, 0, true).error.isEmpty());
}

void MarigramTests::hdf5WindowAndNoData()
{
    QTemporaryDir root;
    ResultDataset::FrameReadRequest request;
    request.path = root.filePath("frame.h5");
    request.manifestRows = 3;
    request.manifestColumns = 4;
    Hdf5RasterMetadata metadata;
    metadata.rows = request.manifestRows;
    metadata.columns = request.manifestColumns;
    metadata.quantity = Eta;
    metadata.nodataValue = -32768;
    QString error;
    QVERIFY2(Hdf5Raster::write(request.path, metadata, [](int row, int column, int count, double* values) {
        for (int i = 0; i < count; ++i) values[i] = row == 2 && column + i == 3 ? -32768 : 10 * row + column + i;
        return true;
    }, &error), qPrintable(error));
    request.maximumFrameBytes = sizeof(double); // only one value can be decoded
    const auto value = MarigramSeries::readCell(request, 1, 3);
    QVERIFY(value);
    QCOMPARE(*value, 13);
    const auto gap = MarigramSeries::readCell(request, 2, 3);
    QVERIFY(gap && std::isnan(*gap));
    request.transposeToRowMajor = true;
    request.flipRows = true;
    const auto normalized = MarigramSeries::readCell(request, 1, 2);
    QVERIFY(normalized);
    QCOMPARE(*normalized, 22);
}

void MarigramTests::nativeAndRecordedGauge()
{
    QTemporaryDir root;
    NativeFixture::Input input;
    input.grid.id = {"root", 4};
    input.value.base.settings_json = {"{}", 2};
    nsktsh_solver_gauge_point_v2 point{};
    point.struct_size = sizeof(point);
    point.id = {"harbor", 6};
    point.x_m = 1.2;
    point.y_m = 1.5;
    input.value.gauges.points = &point;
    input.value.gauges.point_count = 1;
    input.value.gauges.sample_interval_steps = 1;
    input.value.required_capabilities |= NSKTSH_SOLVER_CAP_GAUGE_OUTPUT;
    const auto path = root.filePath("native");
    SolverResultPackage output(path, "native", "artificial-native-ui", "test-only", "LOCAL_METRES", "MSL",
        input.value, NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE, 64ULL * 1024 * 1024, 64ULL * 1024 * 1024, {});
    QString error;
    QVERIFY2(output.begin(&error), qPrintable(error));
    NativeFixture::Geometry mesh;
    QVERIFY2(output.appendGeometry(mesh.value, &error), qPrintable(error));
    for (quint64 step = 0; step <= 2; ++step) {
        const auto values = mesh.polynomial(3, step);
        QVERIFY2(output.appendNativeField(NativeFixture::Field(mesh, input, values, 3, step), &error), qPrintable(error));
        const double gaugeValue = 105.49 + static_cast<double>(step);
        nsktsh_solver_gauge_sample_v2 sample{};
        sample.struct_size = sizeof(sample);
        sample.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
        sample.completed_step = step;
        sample.time_seconds = static_cast<double>(step) * 0.25;
        sample.values = &gaugeValue;
        sample.value_count = 1;
        QVERIFY2(output.appendGauge(sample, &error), qPrintable(error));
    }
    QVERIFY2(output.finish({}, &error), qPrintable(error));
    ResultDataset result;
    QVERIFY2(result.loadRunPackage(path, "native", &error), qPrintable(error));
    auto frame = result.frame(result.defaultDatasetId());
    QVERIFY(frame);
    auto source = MarigramSeries::prepare(result, result.defaultDatasetId(), *frame, nullptr);
    QVERIFY(source.native);
    const auto series = MarigramSeries::read(source, 0, 0, true);
    QVERIFY2(series.error.isEmpty(), qPrintable(series.error));
    QCOMPARE(series.point.method, MarigramSeries::Method::Native);
    QCOMPARE(series.point.samples.size(), 3);
    QCOMPARE(series.point.samples.at(2), QPointF(0.5, 106.75));
    QVERIFY(series.recorded);
    QCOMPARE(series.recorded->gaugeId, QStringLiteral("harbor"));
    QCOMPARE(series.recorded->samples.at(2), QPointF(0.5, 107.49));
    QVERIFY(!MarigramSeries::read(source, 1, 1, true).recorded);

    MarigramTool tool;
    tool.setSource(&result, result.defaultDatasetId(), frame.get(), nullptr);
    tool.sample({0.5, 0.5}, false, nullptr);
    auto* legend = tool.findChild<QListWidget*>("marigramLegend");
    QVERIFY(legend);
    QTRY_COMPARE(legend->count(), 2);
    QVERIFY(legend->item(0)->text().contains(QCoreApplication::translate("MarigramTool", "Native DG")));
    QCOMPARE(legend->item(1)->checkState(), Qt::Unchecked);
    const auto csv = root.filePath("native.csv");
    QVERIFY2(tool.exportCsv(csv, &error), qPrintable(error));
    QVERIFY(!Read(csv).contains(",recorded_gauge,"));
    legend->item(1)->setCheckState(Qt::Checked);
    QVERIFY2(tool.exportCsv(csv, &error), qPrintable(error));
    QVERIFY(Read(csv).contains(",recorded_gauge,"));
}

void MarigramTests::onlyMaxima()
{
    QTemporaryDir root;
    const auto path = root.filePath("maxima");
    QVERIFY(Package(path, false));
    QStringList packages{path};
    const auto realPackages = qEnvironmentVariable("NSKTSH_MARIGRAM_S7");
    if (!realPackages.isEmpty()) {
        const QDir folder(realPackages);
        const auto names = folder.entryList({QStringLiteral("s7_*")}, QDir::Dirs | QDir::NoDotAndDotDot);
        QCOMPARE(names.size(), 3);
        for (const auto& name : names) packages.append(folder.filePath(name));
    }
    for (const auto& package : packages) {
        ResultDataset result;
        QString error;
        QVERIFY2(result.loadRunPackage(package, {}, &error), qPrintable(package + ": " + error));
        const auto id = result.defaultDatasetId();
        auto current = result.frame(id);
        QVERIFY(current);
        GridViewerWidget map;
        QVERIFY(map.presentWorkspaceResult("maximum", &result, id, current, {}));
        const auto* button = Action(map);
        QVERIFY(button && !button->isEnabled());
        const QString explanation = QCoreApplication::translate("MarigramTool", "The package has no time frames — only maxima.");
        QVERIFY(button->toolTip().contains(explanation));
        QVERIFY(button->toolTip().contains(button->shortcut().toString(QKeySequence::NativeText)));
        qInfo().noquote() << "MAXIMA_ONLY" << package;
    }
}

void MarigramTests::mapInteractionAndExports()
{
    QTemporaryDir root;
    const auto path = root.filePath("japan-synthetic");
    QVERIFY(Package(path, true));
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(path, {}, &error), qPrintable(error));
    GridDataset terrain;
    LoadTerrain(terrain);
    Project project;
    GridViewerWidget map;
    map.bindWorkspace(&project, {});
    map.setGridDataset(&terrain);
    QVERIFY(map.presentWorkspaceResult("eta", &results, "eta_0", results.frame("eta_0"), {}));
    auto* tool = map.marigramTool();
    QDockWidget chart(QCoreApplication::translate("MainWindow", "Marigram"), &map);
    chart.setWindowFlag(Qt::Tool);
    chart.setWidget(tool);
    chart.resize(820, 310);
    connect(tool, &MarigramTool::openRequested, &chart, &QDockWidget::show);
    map.resize(900, 590);
    map.show();
    QVERIFY(QTest::qWaitForWindowExposed(&map));
    map.restoreView({1.5, 1.0}, 100);
    QVERIFY(Action(map) && Action(map)->isEnabled() && !Action(map)->icon().isNull());
    QSet<QKeySequence> shortcuts;
    for (const auto* action : map.actions()) {
        if (action->shortcut().isEmpty()) continue;
        QVERIFY(!shortcuts.contains(action->shortcut()));
        shortcuts.insert(action->shortcut());
    }
    auto* view = map.findChild<QGraphicsView*>();
    QVERIFY(view);
    map.activateWindow();
    view->setFocus();
    QCoreApplication::processEvents();
    QTest::keyClick(view, Qt::Key_Y, Qt::AltModifier | Qt::ShiftModifier);
    QTRY_VERIFY(Action(map)->isChecked());
    Click(map, 0, 0);
    QTRY_COMPARE(tool->markers().size(), 1);
    QCOMPARE(tool->markers().first().position, QPointF(0.5, 0.5));
    Click(map, 1, 1, Qt::ShiftModifier);
    QTRY_COMPARE(tool->markers().size(), 2);
    QVERIFY(tool->markers().first().color != tool->markers().last().color);
    QCOMPARE(tool->markers().last().number, 2);
    const auto csv = root.filePath("marigram.csv");
    QVERIFY2(tool->exportCsv(csv, &error), qPrintable(error));
    const auto bytes = Read(csv);
    QVERIFY(bytes.contains("time_seconds,eta_m\r\n"));
    QVERIFY(bytes.contains(",130.125,39.375,\"\",0,1\r\n"));
    QVERIFY(bytes.contains(",130.125,39.375,\"\",150,\r\n"));
    QVERIFY(bytes.contains(",130.125,39.375,\"\",600,\r\n"));
    QVERIFY(bytes.contains(",130.375,39.125,\"\",5500,-5\r\n"));
    QVERIFY(bytes.contains(results.manifestSha256().toLatin1()));
    const auto png = root.filePath("marigram.png");
    QVERIFY2(tool->exportPng(png, &error), qPrintable(error));
    QVERIFY(!QImage(png).isNull());

    auto* save = tool->findChild<QPushButton*>("marigramSaveGauge");
    QVERIFY(save && save->isEnabled());
    QVERIFY(!project.canUndo());
    save->click();
    QCOMPARE(project.document().gauges().size(), 1);
    QCOMPARE(project.document().gauges().first().x, 130.375);
    QCOMPARE(project.document().gauges().first().y, 39.125);
    QVERIFY(project.undo());
    QVERIFY(project.document().gauges().isEmpty());
    QVERIFY(!project.canUndo());
    QTest::keyClick(view->viewport(), Qt::Key_Escape);
    QVERIFY(Action(map, "mapPanAction")->isChecked());
    QVERIFY(!Action(map)->isChecked());
    QCOMPARE(tool->markers().size(), 2);
    auto* remove = tool->findChild<QPushButton*>("marigramRemove");
    QVERIFY(remove && remove->isEnabled());
    remove->click();
    QCOMPARE(tool->markers().size(), 1);
    QCOMPARE(tool->markers().first().number, 1);
}

void MarigramTests::workerCancellationAndCache()
{
    QTemporaryDir root;
    const auto path = root.filePath("worker");
    QVERIFY(Package(path, true, 16 * 1024 * 1024));
    ResultDataset result;
    QVERIFY(result.loadRunPackage(path));
    MarigramTool tool;
    tool.setSource(&result, "eta_0", result.frame("eta_0").get(), nullptr);
    tool.show();
    auto* progress = tool.findChild<QProgressBar*>("marigramProgress");
    QVERIFY(progress);
    bool eventLoopServicedDuringRead = false;
    QTimer::singleShot(0, &tool, [&] { eventLoopServicedDuringRead = progress->isVisible(); });
    tool.sample({0.5, 0.5}, false, nullptr);
    QVERIFY(progress->isVisible());
    QCOMPARE(tool.markers().size(), 0);
    QElapsedTimer latency;
    qint64 publishedNanoseconds = -1;
    connect(&tool, &MarigramTool::markersChanged, &tool, [&] {
        if (latency.isValid() && !tool.markers().isEmpty()) publishedNanoseconds = latency.nsecsElapsed();
    });
    latency.start();
    tool.sample({1.5, 1.5}, false, nullptr);
    QTRY_COMPARE(tool.markers().size(), 1);
    QVERIFY(publishedNanoseconds >= 0);
    qInfo().noquote() << "SYNTHETIC_CLICK_MS" << static_cast<double>(publishedNanoseconds) / 1000000.0;
    QVERIFY(eventLoopServicedDuringRead);
    QCOMPARE(tool.markers().first().position, QPointF(1.5, 1.5));
    QVERIFY(!progress->isVisible());

    tool.sample({0.5, 0.5}, true, nullptr);
    QVERIFY(progress->isVisible());
    tool.cancel();
    QVERIFY(!progress->isVisible());
    QCOMPARE(tool.markers().size(), 1);
    latency.restart();
    tool.sample({1.5, 1.5}, false, nullptr);
    qInfo().noquote() << "SYNTHETIC_CACHED_MS" << static_cast<double>(publishedNanoseconds) / 1000000.0;
    QCOMPARE(tool.markers().size(), 1);
    QVERIFY(!progress->isVisible());
    QCOMPARE(tool.markers().first().position, QPointF(1.5, 1.5));
}

void MarigramTests::dockFollowsMapWindow()
{
    QTemporaryDir root;
    const auto path = root.filePath("japan-synthetic");
    QVERIFY(Package(path, true));
    GridDataset terrain;
    LoadTerrain(terrain);
    auto window = std::make_unique<MainWindow>(QSharedPointer<Project>::create(), QString(), nullptr, retirement_.coordinator());
    window->resize(1160, 790);
    window->show();
    auto* dock = window->findChild<QDockWidget*>("marigramDock");
    QVERIFY(dock && dock->isHidden());
    auto* primary = window->findChild<GridViewerWidget*>();
    QVERIFY(primary);
    primary->setGridDataset(&terrain, {}, false);
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(path, {}, &error), qPrintable(error));
    const auto current = results.frame("eta_0");
    QVERIFY(primary->presentWorkspaceResult("eta", &results, "eta_0", current, {}));
    primary->restoreView({1.5, 1.0}, 116);
    Action(*primary)->trigger();
    Click(*primary, 0, 0);
    QTRY_VERIFY(dock->isVisible());
    QTRY_COMPARE(primary->marigramTool()->markers().size(), 1);
    Click(*primary, 0, 1, Qt::ShiftModifier);
    QTRY_COMPARE(primary->marigramTool()->markers().size(), 2);
    const QString output = qEnvironmentVariable("NSKTSH_MARIGRAM_SHOTS");
    if (!output.isEmpty()) {
        auto* toolbox = primary->findChild<MapToolBox*>();
        QVERIFY(toolbox);
        QToolButton* marigram = nullptr;
        for (auto* button : toolbox->findChildren<QToolButton*>())
            if (button->defaultAction() == Action(*primary)) marigram = button;
        QVERIFY(marigram && marigram->isVisible() && marigram->isChecked());
        toolbox->ensureWidgetVisible(marigram);
        QCoreApplication::processEvents();
        const QRect buttonRect(marigram->mapTo(toolbox->viewport(), QPoint()), marigram->size());
        QVERIFY(toolbox->viewport()->rect().contains(buttonRect));
        const auto tag = qEnvironmentVariable("TSUNAMI_UI_LANGUAGE", "en") + QLatin1Char('-') +
            qEnvironmentVariable("QT_SCALE_FACTOR", "1");
        const auto capture = window->grab();
        qInfo().noquote() << "MARIGRAM_CAPTURE" << tag << capture.size() << capture.devicePixelRatio();
        QVERIFY(capture.save(Path(output, tag + "-marigram.png")));
    }
    auto* addWindow = window->findChild<QAction*>("newMapWindowAction");
    QVERIFY(addWindow);
    addWindow->trigger();
    const auto maps = window->findChildren<GridViewerWidget*>();
    QCOMPARE(maps.size(), 2);
    auto* second = maps.first() == primary ? maps.last() : maps.first();
    QVERIFY(second->marigramTool()->isVisible());
    QVERIFY(!primary->marigramTool()->isVisible());
    QVERIFY(second->marigramTool()->markers().isEmpty());
    QVERIFY(second->presentWorkspaceResult("eta", &results, "eta_0", current, {}));
    second->restoreView({1.5, 1.0}, 116);
    Action(*second)->trigger();
    Click(*second, 0, 2);
    QTRY_COMPARE(second->marigramTool()->markers().size(), 1);
    QCOMPARE(primary->marigramTool()->markers().size(), 2);
    window->hide();
}

QTEST_MAIN(MarigramTests)
#include "MarigramTests.moc"
