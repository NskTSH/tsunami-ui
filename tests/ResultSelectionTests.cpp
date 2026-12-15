#include "model/Project.h"
#include "model/ResultDataset.h"
#include "ui/AnimationPlayer.h"
#include "ui/CoastHistogramTool.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/ProfileTool.h"

#include <QApplication>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <utility>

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

struct DatasetFixture {
    QString id;
    QString type;
    int step;
    double seconds;
    QString units;
    QVector<double> values;
};

QString CreatePackage(const QString& root, const QString& runId, double offset = 0.0,
                      bool coastalOnly = false)
{
    QVector<DatasetFixture> fields{
        {QStringLiteral("eta_5"), QStringLiteral("water_surface_elevation"),
         5, 1.25, QStringLiteral("m"), {1, 2, 3, 4}},
        {QStringLiteral("eta_25"), QStringLiteral("water_surface_elevation"),
         25, 8.5, QStringLiteral("m"), {9, 7, 3, 1}},
        {QStringLiteral("state_eta_max"), QStringLiteral("maximum_water_surface_elevation"),
         25, 8.5, QStringLiteral("m"), {21, 22, 23, 24}},
        {QStringLiteral("u_5"), QStringLiteral("velocity_u"),
         5, 1.25, QStringLiteral("m/s"), {101, 102, 103, 104}},
        {QStringLiteral("u_25"), QStringLiteral("velocity_u"),
         25, 8.5, QStringLiteral("m/s"), {140, 130, 120, 110}},
        {QStringLiteral("v_5"), QStringLiteral("velocity_v"),
         5, 1.25, QStringLiteral("m/s"), {201, 202, 203, 204}},
    };
    if (coastalOnly) {
        fields = {
            {"land", "land_mask", 25, 8.5, "1", {0, 1, 0, 1}},
            {"extent", "inundation_extent_mask", 25, 8.5, "1", {0, 1, 0, 0}},
            {"maximum_depth", "maximum_inundation_depth", 25, 8.5, "m", {0, 2, 0, 0}},
            {"maximum_depth_time", "time_of_maximum_inundation_depth", 25, 8.5, "s", {0, 7.5, 0, 0}},
            {"maximum_speed", "maximum_inundation_speed", 25, 8.5, "m/s", {0, 1.5, 0, 0}},
            {"arrival", "first_inundation_arrival_time", 25, 8.5, "s", {0, 0, 0, 0}},
            {"duration", "inundation_duration", 25, 8.5, "s", {0, 8.5, 0, 0}},
            {"unreliable", "scientific_unreliable_region_mask", 25, 8.5, "1", {1, 1, 1, 1}},
        };
    }
    const QString package = QDir(root).filePath(runId);
    if (!QDir().mkpath(QDir(package).filePath(QStringLiteral("results")))) return {};
    QByteArray index = QStringLiteral(
        "NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=%2\n")
        .arg(runId).arg(fields.size()).toUtf8();
    QJsonArray artifacts;
    for (qsizetype fieldIndex = 0; fieldIndex < fields.size(); ++fieldIndex) {
        const DatasetFixture& field = fields.at(fieldIndex);
        const QByteArray values = QStringLiteral("%1 %2\n%3 %4\n")
            .arg(field.values[0] + offset, 0, 'g', 17)
            .arg(field.values[1] + offset, 0, 'g', 17)
            .arg(field.values[2] + offset, 0, 'g', 17)
            .arg(field.values[3] + offset, 0, 'g', 17).toUtf8();
        const QString relativePath = QStringLiteral("results/%1.txt").arg(field.id);
        if (!WriteBytes(QDir(package).filePath(relativePath), values)) return {};
        artifacts.append(Artifact(field.id, relativePath, values, QJsonArray{2, 2}));
        const QString prefix = QStringLiteral("dataset.%1.").arg(fieldIndex);
        const auto append = [&index, &prefix](const QString& key, const QString& value) {
            index += (prefix + key + QLatin1Char('=') + value + QLatin1Char('\n')).toUtf8();
        };
        append(QStringLiteral("id"), field.id);
        append(QStringLiteral("artifact_id"), field.id);
        append(QStringLiteral("dataset_type"), field.type);
        append(QStringLiteral("timestep"), QString::number(field.step));
        append(QStringLiteral("time_seconds"), QString::number(field.seconds, 'g', 17));
        append(QStringLiteral("rows"), QStringLiteral("2"));
        append(QStringLiteral("columns"), QStringLiteral("2"));
        append(QStringLiteral("orientation"), QStringLiteral("x_rows_y_columns"));
        append(QStringLiteral("dtype"), QStringLiteral("float64"));
        append(QStringLiteral("units"), field.units);
        append(QStringLiteral("horizontal_crs"), coastalOnly ? QStringLiteral("EPSG:32654") : QStringLiteral("local_cartesian_unspecified"));
        append(QStringLiteral("vertical_datum"), coastalOnly ? QStringLiteral("MSL") : QStringLiteral("simulation_input_unspecified"));
        append(QStringLiteral("sha256"), Sha256(values));
    }
    artifacts.append(Artifact(QStringLiteral("result_index"),
        QStringLiteral("results/index.v1"), index,
        QJsonArray{static_cast<int>(fields.size())}, QStringLiteral("result-index-v1")));
    const QJsonObject manifest{
        {QStringLiteral("artifacts"), artifacts},
        {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("effective_config"), QJsonObject{}},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-09-22T00:00:01Z")},
        {QStringLiteral("run_id"), runId},
        {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-09-22T00:00:00Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{
            {QStringLiteral("code"), QStringLiteral("completed")},
            {QStringLiteral("details"), QJsonArray{}},
            {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("result selection fixture")},
            {QStringLiteral("status"), QStringLiteral("completed")},
        }},
    };
    if (!WriteBytes(QDir(package).filePath(QStringLiteral("results/index.v1")), index) ||
        !WriteBytes(QDir(package).filePath(QStringLiteral("run_manifest.json")),
            QJsonDocument(manifest).toJson(QJsonDocument::Compact))) return {};
    return package;
}

QString LayerId(const Project& project, const QString& package, const QString& datasetId)
{
    for (const auto& layer : project.layers()) {
        if (layer.sourcePath == package && layer.datasetId == datasetId) return layer.id;
    }
    return {};
}

bool SetOnlyVisible(Project& project, const QString& viewId, const QString& layerId,
                    QString* error)
{
    const auto* view = project.view(viewId);
    if (!view) return false;
    // Copy the view state because each setter publishes a document mutation.
    const auto states = view->layers;
    for (auto state : states) {
        const auto* layer = project.document().layer(state.layerId);
        if (!layer || (layer->kind != WorkspaceLayerKind::ResultField &&
                       layer->kind != WorkspaceLayerKind::TimeFrame)) continue;
        state.visible = state.layerId == layerId;
        if (!project.setLayerState(viewId, state, error)) return false;
    }
    return true;
}

QImage RenderScene(GridScene* scene)
{
    QImage image(32, 32, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    scene->render(&painter, QRectF(0, 0, 32, 32), scene->sceneRect(), Qt::IgnoreAspectRatio);
    painter.end();
    return image;
}

QImage ExpectedMap(const std::shared_ptr<FrameData>& frame, const QString& palette)
{
    GridScene scene;
    WorkspaceRasterLayerPresentation layer;
    layer.id = QStringLiteral("expected");
    layer.frame = frame;
    layer.palette = palette;
    layer.blendMode = QStringLiteral("normal");
    scene.setWorkspaceRasterLayers({layer});
    return RenderScene(&scene);
}

} // namespace

class ResultSelectionTests final : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }

private slots:
    void selectedMaximumDrivesMapProbeProfileAndTimeline();
    void sparseMetadataSeekKeepsTheSelectedField();
    void twoWindowsAndPackagesKeepIndependentSelection();
    void savingRestoresExactSelectedFrame();
    void hiddenAndDeletedSelectionsClearStaleAnalysis();
    void invalidDatasetSelectionIsTransactional();
    void reloadingMutableLegacyDatasetDoesNotPoisonPackageCache();
    void cursorAndPlaybackFollowTheSelectedVelocity();
    void standalonePreviewDoesNotReplaceSharedPackage();
    void coastalDiagnosticsAreStaticWithExplicitMaskContext();
    void packageOpenedFromOneMapIsShownOnlyThere();
    void oneScaleForAQuantityInAllMaps();
};

void ResultSelectionTests::oneScaleForAQuantityInAllMaps()
{
    QTemporaryDir root;
    const QString firstPackage = CreatePackage(root.path(), QStringLiteral("first"));
    const QString secondPackage = CreatePackage(root.path(), QStringLiteral("second"), 1000.0);
    QVERIFY(!firstPackage.isEmpty() && !secondPackage.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY2(!project->addResultPackageLayers({}, firstPackage, &error).isEmpty(), qPrintable(error));
    QVERIFY2(!project->addResultPackageLayers({}, secondPackage, &error).isEmpty(), qPrintable(error));
    const QString firstView = project->views().front().id;
    const QString secondView = project->addView({}, QStringLiteral("Second"));
    const QString firstLayer = LayerId(*project, firstPackage, QStringLiteral("eta_5"));
    const QString secondLayer = LayerId(*project, secondPackage, QStringLiteral("eta_5"));
    QVERIFY2(SetOnlyVisible(*project, firstView, firstLayer, &error), qPrintable(error));
    QVERIFY2(SetOnlyVisible(*project, secondView, secondLayer, &error), qPrintable(error));
    const auto stateOf = [&project](const QString& view, const QString& layer) {
        for (const WorkspaceLayerState& state : project->view(view)->layers)
            if (state.layerId == layer) return state;
        return WorkspaceLayerState{};
    };
    for (const auto& [package, id] : {std::pair{firstPackage, QStringLiteral("eta_5")}, std::pair{secondPackage, QStringLiteral("eta_5")}}) {
        QVERIFY(project->cachedResultFrame(package, id) || project->requestResultFrame(package, id, &error));
        QTRY_VERIFY_WITH_TIMEOUT(project->cachedResultFrame(package, id), 15000);
    }
    const auto first = project->cachedResultFrame(firstPackage, QStringLiteral("eta_5"));
    const auto second = project->cachedResultFrame(secondPackage, QStringLiteral("eta_5"));
    const double low = std::min(first->minVal, second->minVal), high = std::max(first->maxVal, second->maxVal);
    QVERIFY(low < high);
    // The first map's field gets another palette; the second map keeps its own colours.
    WorkspaceLayerState chosen = stateOf(firstView, firstLayer);
    chosen.palette = QStringLiteral("hot_r");
    QVERIFY2(project->setLayerState(firstView, chosen, &error), qPrintable(error));
    const WorkspaceLayerState before = stateOf(secondView, secondLayer);
    QVERIFY(before.palette != QStringLiteral("hot_r"));

    // No other map shows this quantity: nothing changes, and the reason is given.
    WorkspaceLayerState hidden = before;
    hidden.visible = false;
    QVERIFY2(project->setLayerState(secondView, hidden, &error), qPrintable(error));
    error.clear();
    QCOMPARE(project->applyCommonScale(firstView, firstLayer, &error), 0);
    QVERIFY(!error.isEmpty());
    QVERIFY(project->undo());   // shown again
    QVERIFY(stateOf(secondView, secondLayer).visible);

    std::pair<double, double> range;
    QCOMPARE(project->applyCommonScale(firstView, firstLayer, &error, &range), 2);
    QCOMPARE(range.first, low);
    QCOMPARE(range.second, high);
    for (const auto& [view, layer] : {std::pair{firstView, firstLayer}, std::pair{secondView, secondLayer}}) {
        const WorkspaceLayerState state = stateOf(view, layer);
        QCOMPARE(state.palette, QStringLiteral("hot_r"));
        QCOMPARE(state.rangeMinimum, std::optional<double>(low));
        QCOMPARE(state.rangeMaximum, std::optional<double>(high));
    }
    // One Undo step takes it back in both maps.
    QVERIFY(project->undo());
    QCOMPARE(stateOf(secondView, secondLayer).palette, before.palette);
    QCOMPARE(stateOf(secondView, secondLayer).rangeMaximum, before.rangeMaximum);
    QCOMPARE(stateOf(firstView, firstLayer).palette, QStringLiteral("hot_r"));
}

void ResultSelectionTests::packageOpenedFromOneMapIsShownOnlyThere()
{
    QTemporaryDir root;
    const QString firstPackage = CreatePackage(root.path(), QStringLiteral("first"));
    const QString secondPackage = CreatePackage(root.path(), QStringLiteral("second"), 1000.0);
    QVERIFY(!firstPackage.isEmpty() && !secondPackage.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    const QString firstView = project->views().front().id;
    QVERIFY2(!project->addResultPackageLayers({}, firstPackage, &error).isEmpty(), qPrintable(error));
    const QString secondView = project->addView({}, QStringLiteral("Second"));
    const auto shown = [&project](const QString& view, const QString& package) {
        QStringList ids;
        for (const WorkspaceLayerState& state : project->view(view)->layers) {
            const WorkspaceLayerData* layer = project->document().layer(state.layerId);
            if (state.visible && layer && layer->sourcePath == package) ids.append(layer->id);
        }
        return ids;
    };
    const QStringList firstShown = shown(firstView, firstPackage);
    QCOMPARE(firstShown.size(), 1);
    // Opened from the second map: its first field is shown there, the first map keeps what it shows.
    QVERIFY2(!project->addResultPackageLayers({}, secondPackage, &error, secondView).isEmpty(), qPrintable(error));
    QCOMPARE(shown(secondView, secondPackage).size(), 1);
    QVERIFY(shown(firstView, secondPackage).isEmpty());
    QCOMPARE(shown(firstView, firstPackage), firstShown);
    // The map it was opened from was deleted while it loaded: shown nowhere, only in the tree.
    const QString thirdPackage = CreatePackage(root.path(), QStringLiteral("third"), 2000.0);
    QVERIFY(!thirdPackage.isEmpty());
    QVERIFY2(!project->addResultPackageLayers({}, thirdPackage, &error, QStringLiteral("deleted-view")).isEmpty(),
             qPrintable(error));
    QVERIFY(shown(firstView, thirdPackage).isEmpty());
    QVERIFY(shown(secondView, thirdPackage).isEmpty());
}

void ResultSelectionTests::coastalDiagnosticsAreStaticWithExplicitMaskContext()
{
    QTemporaryDir root;
    const QString package = CreatePackage(root.path(), QStringLiteral("reference"), 0.0, true);
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QCOMPARE(project->addResultPackageLayers({}, package, &error).size(), 8);
    const QString viewId = project->views().front().id;
    const QString maximumLayer = LayerId(*project, package, QStringLiteral("maximum_depth"));
    const auto* view = project->view(viewId);
    QVERIFY(view);
    for (const auto& state : view->layers) {
        const auto* layer = project->document().layer(state.layerId);
        if (!layer || layer->sourcePath != package) continue;
        QCOMPARE(layer->kind, WorkspaceLayerKind::ResultField);
        QCOMPARE(state.visible, state.layerId == maximumLayer);
        QVERIFY(layer->name.contains(QLatin1Char('[')));
        if (layer->datasetId == QStringLiteral("land") || layer->datasetId == QStringLiteral("extent") ||
            layer->datasetId == QStringLiteral("unreliable")) {
            QCOMPARE(state.rangeMinimum, std::optional<double>(0.0));
            QCOMPARE(state.rangeMaximum, std::optional<double>(1.0));
        }
    }
    MainWindow window(project, viewId, nullptr, retirement_.coordinator());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    const QString timeLayer = LayerId(*project, package, QStringLiteral("maximum_depth_time"));
    QVERIFY2(viewer->selectWorkspaceResult(timeLayer, {}, &error), qPrintable(error));
    auto* timeline = viewer->animationPlayer();
    auto* label = timeline->findChild<QLabel*>(QStringLiteral("timelineFrameLabel"));
    QVERIFY(label);
    // The slim time row shows the time; the field it belongs to is in its tooltip.
    QVERIFY(label->toolTip().contains(QStringLiteral("Time of maximum inundation depth")));
    QVERIFY(label->text().contains(QStringLiteral("Accumulated through 8.5 s")));
    QVERIFY(!label->text().contains(QStringLiteral("Maximum over the run")));
    QVERIFY(!label->toolTip().contains(QStringLiteral("Maximum over the run")));
    QVERIFY(!timeline->findChild<QPushButton*>(QStringLiteral("timelinePlayButton"))->isEnabled());
    QVERIFY(viewer->activeResultDescription().contains(QStringLiteral("zero outside is not an observed value")));
    const auto context = viewer->profileTool()->analysisContext();
    QVERIFY(context.caption().contains(QStringLiteral("accumulated through 8.5 s")));
    QVERIFY(context.caption().contains(QStringLiteral("inundation-extent masks")));
    QCOMPARE(context.toJson().value(QStringLiteral("time_semantics")).toString(), QStringLiteral("accumulated_through"));
    const QString arrivalLayer = LayerId(*project, package, QStringLiteral("arrival"));
    QVERIFY2(viewer->selectWorkspaceResult(arrivalLayer, {}, &error), qPrintable(error));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 0.0);
    QVERIFY(viewer->activeResultDescription().contains(QStringLiteral("upper bound")));
    QVERIFY(viewer->activeResultDescription().contains(QStringLiteral("zero outside is not an observed value")));
}

void ResultSelectionTests::selectedMaximumDrivesMapProbeProfileAndTimeline()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString package = CreatePackage(root.path(), QStringLiteral("maximum"));
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QCOMPARE(project->addResultPackageLayers({}, package, &error).size(), 6);
    const QString viewId = project->views().front().id;
    const QString maximumLayer = LayerId(*project, package, QStringLiteral("state_eta_max"));
    QVERIFY(!maximumLayer.isEmpty());
    MainWindow window(project, viewId, nullptr, retirement_.coordinator());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    QVERIFY2(viewer->selectWorkspaceResult(maximumLayer, {}, &error), qPrintable(error));
    QCOMPARE(viewer->activeDatasetId(), QStringLiteral("state_eta_max"));
    QCOMPARE(viewer->scene()->workspaceRasterLayerCount(), 1);
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 21.0);
    // The fixture writes x rows: "21 22\n23 24". Its displayed y rows
    // are therefore [21,23] and [22,24], including on this square grid.
    QCOMPARE(viewer->scene()->overlayValueAt(0, 1), 23.0);
    QCOMPARE(viewer->scene()->overlayValueAt(1, 0), 22.0);
    viewer->profileTool()->selectRow(1);
    QCOMPARE(viewer->profileTool()->profileValues().size(), std::size_t(2));
    QCOMPARE(viewer->profileTool()->profileValues()[0], 22.0);
    QCOMPARE(viewer->profileTool()->profileValues()[1], 24.0);
    for (const auto& context : {viewer->profileTool()->analysisContext(),
                                  viewer->coastTool()->analysisContext()}) {
        QCOMPARE(context.runId, QStringLiteral("maximum"));
        QCOMPARE(context.datasetId, QStringLiteral("state_eta_max"));
        QCOMPARE(context.field, QStringLiteral("maximum_water_surface_elevation"));
        QCOMPARE(context.units, QStringLiteral("m"));
        QCOMPARE(context.timeSeconds, 8.5);
        QCOMPARE(context.horizontalCrs, QStringLiteral("local_cartesian_unspecified"));
        QCOMPARE(context.verticalDatum, QStringLiteral("simulation_input_unspecified"));
    }
    // Analysis labels carry full provenance; the map caption is intentionally
    // shorter and describes a maximum accumulated through the physical time.
    for (const auto& caption : {viewer->profileTool()->resultContext(),
                                  viewer->coastTool()->resultContext()}) {
        for (const auto& required : {QStringLiteral("Run: maximum"),
                 QStringLiteral("maximum_water_surface_elevation [m]"),
                 QStringLiteral("accumulated through 8.5 s"), QStringLiteral("Dataset: state_eta_max"),
                 QStringLiteral("CRS: local_cartesian_unspecified"),
                 QStringLiteral("Datum: simulation_input_unspecified")}) {
            QVERIFY2(caption.contains(required), qPrintable(caption));
        }
    }
    QVERIFY(viewer->activeResultDescription().contains(QStringLiteral("maximum_water_surface_elevation")));
    QVERIFY(viewer->activeResultDescription().contains(QStringLiteral("[m]")));
    QCOMPARE(RenderScene(viewer->scene()),
             ExpectedMap(viewer->activeResultDataset()->frame(QStringLiteral("state_eta_max")), QStringLiteral("water_cmap")));
    auto* play = viewer->animationPlayer()->findChild<QPushButton*>(QStringLiteral("timelinePlayButton"));
    auto* label = viewer->animationPlayer()->findChild<QLabel*>(QStringLiteral("timelineFrameLabel"));
    QVERIFY(play);
    QVERIFY(label);
    QVERIFY(!play->isEnabled());
    QVERIFY(label->text().contains(QStringLiteral("static")));
    viewer->animationPlayer()->play();
    viewer->animationPlayer()->seekToFrame(1);
    QCOMPARE(viewer->activeDatasetId(), QStringLiteral("state_eta_max"));
}

void ResultSelectionTests::sparseMetadataSeekKeepsTheSelectedField()
{
    QTemporaryDir root;
    const QString package = CreatePackage(root.path(), QStringLiteral("sparse"));
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QCOMPARE(project->addResultPackageLayers({}, package, &error).size(), 6);
    const QString viewId = project->views().front().id;
    const QString etaLayer = LayerId(*project, package, QStringLiteral("eta_5"));
    const QString uLayer = LayerId(*project, package, QStringLiteral("u_5"));
    const QString vLayer = LayerId(*project, package, QStringLiteral("v_5"));
    QVERIFY2(SetOnlyVisible(*project, viewId, etaLayer, &error), qPrintable(error));
    MainWindow window(project, viewId, nullptr, retirement_.coordinator());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    QVERIFY2(viewer->selectWorkspaceResult(etaLayer, {}, &error), qPrintable(error));
    auto* player = viewer->animationPlayer();
    auto* label = player->findChild<QLabel*>(QStringLiteral("timelineFrameLabel"));
    auto* play = player->findChild<QPushButton*>(QStringLiteral("timelinePlayButton"));
    QVERIFY(label);
    QVERIFY(play);
    QVERIFY(play->isEnabled());
    QCOMPARE(player->currentTimestep(), 5);
    QVERIFY(label->text().contains(QStringLiteral("1.25 s")));
    player->seekToFrame(1);
    QCOMPARE(player->currentTimestep(), 25);
    QCOMPARE(viewer->activeDatasetId(), QStringLiteral("eta_25"));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 9.0);
    QVERIFY(label->text().contains(QStringLiteral("8.5 s")));
    QCOMPARE(RenderScene(viewer->scene()),
             ExpectedMap(viewer->activeResultDataset()->frame(QStringLiteral("eta_25")), QStringLiteral("diverging")));

    QVERIFY2(SetOnlyVisible(*project, viewId, uLayer, &error), qPrintable(error));
    QVERIFY2(viewer->selectWorkspaceResult(uLayer, {}, &error), qPrintable(error));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 101.0);
    player->seekToFrame(1);
    QCOMPARE(player->currentDatasetId(), QStringLiteral("u_25"));
    QCOMPARE(viewer->activeDatasetId(), QStringLiteral("u_25"));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 140.0);
    // Indexed x-major text "140 130\n120 110" becomes y-major UI
    // rows [140,120] and [130,110], so column 1 contains 120 and 110.
    QCOMPARE(viewer->scene()->overlayValueAt(0, 1), 120.0);
    QCOMPARE(viewer->scene()->overlayValueAt(1, 0), 130.0);
    viewer->profileTool()->selectColumn(1);
    QCOMPARE(viewer->profileTool()->profileValues().size(), std::size_t(2));
    QCOMPARE(viewer->profileTool()->profileValues()[0], 120.0);
    QCOMPARE(viewer->profileTool()->profileValues()[1], 110.0);
    QVERIFY(viewer->activeResultDescription().contains(QStringLiteral("velocity_u")));
    QVERIFY(viewer->activeResultDescription().contains(QStringLiteral("[m/s]")));
    QVERIFY(label->text().contains(QStringLiteral("8.5 s")));
    auto* coastLabel = viewer->coastTool()->findChild<QLabel*>(QStringLiteral("coastInfoLabel"));
    auto* coastToggle = viewer->coastTool()->findChild<QCheckBox*>();
    QVERIFY(coastLabel);
    QVERIFY(coastToggle);
    QVERIFY(coastLabel->text().contains(QStringLiteral("unavailable")));
    QVERIFY(!coastToggle->isEnabled());
    QCOMPARE(RenderScene(viewer->scene()),
             ExpectedMap(viewer->activeResultDataset()->frame(QStringLiteral("u_25")), QStringLiteral("diverging")));

    QVERIFY2(viewer->selectWorkspaceResult(vLayer, {}, &error), qPrintable(error));
    QVERIFY(!play->isEnabled());
    QVERIFY(label->text().contains(QStringLiteral("one available frame")));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 201.0);
}

void ResultSelectionTests::twoWindowsAndPackagesKeepIndependentSelection()
{
    QTemporaryDir root;
    const QString firstPackage = CreatePackage(root.path(), QStringLiteral("first"));
    const QString secondPackage = CreatePackage(root.path(), QStringLiteral("second"), 1000.0);
    QVERIFY(!firstPackage.isEmpty());
    QVERIFY(!secondPackage.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QCOMPARE(project->addResultPackageLayers({}, firstPackage, &error).size(), 6);
    QCOMPARE(project->addResultPackageLayers({}, secondPackage, &error).size(), 6);
    const QString firstView = project->views().front().id;
    const QString secondView = project->addView({}, QStringLiteral("Independent"));
    const QString firstLayer = LayerId(*project, firstPackage, QStringLiteral("eta_5"));
    const QString secondLayer = LayerId(*project, secondPackage, QStringLiteral("eta_5"));
    QVERIFY2(SetOnlyVisible(*project, firstView, firstLayer, &error), qPrintable(error));
    QVERIFY2(SetOnlyVisible(*project, secondView, firstLayer, &error), qPrintable(error));
    MainWindow firstWindow(project, firstView, nullptr, retirement_.coordinator());
    MainWindow secondWindow(project, secondView, nullptr, retirement_.coordinator());
    auto* first = firstWindow.findChild<GridViewerWidget*>();
    auto* second = secondWindow.findChild<GridViewerWidget*>();
    QVERIFY(first);
    QVERIFY(second);
    QVERIFY(first->selectWorkspaceResult(firstLayer, QStringLiteral("eta_5"), &error));
    QVERIFY(second->selectWorkspaceResult(firstLayer, QStringLiteral("eta_25"), &error));
    QCOMPARE(first->activeResultDataset(), second->activeResultDataset());
    QCOMPARE(first->scene()->overlayValueAt(0, 0), 1.0);
    QCOMPARE(second->scene()->overlayValueAt(0, 0), 9.0);
    QVERIFY2(SetOnlyVisible(*project, secondView, secondLayer, &error), qPrintable(error));
    QVERIFY(second->selectWorkspaceResult(secondLayer, QStringLiteral("eta_25"), &error));
    QVERIFY(first->activeResultDataset() != second->activeResultDataset());
    QCOMPARE(first->activeDatasetId(), QStringLiteral("eta_5"));
    QCOMPARE(second->scene()->overlayValueAt(0, 0), 1009.0);
    QCOMPARE(second->activeResultDataset()->runId(), QStringLiteral("second"));
    first->animationPlayer()->seekToFrame(1);
    second->animationPlayer()->seekToFrame(0);
    QCOMPARE(first->scene()->overlayValueAt(0, 0), 9.0);
    QCOMPARE(second->scene()->overlayValueAt(0, 0), 1001.0);
    QCOMPARE(project->view(firstView)->resultSelection.datasetId, QStringLiteral("eta_25"));
    QCOMPARE(project->view(secondView)->resultSelection.datasetId, QStringLiteral("eta_5"));
}

void ResultSelectionTests::savingRestoresExactSelectedFrame()
{
    QTemporaryDir root;
    const QString package = CreatePackage(root.path(), QStringLiteral("persisted"));
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QCOMPARE(project->addResultPackageLayers({}, package, &error).size(), 6);
    const QString viewId = project->views().front().id;
    const QString layer = LayerId(*project, package, QStringLiteral("u_5"));
    QVERIFY2(SetOnlyVisible(*project, viewId, layer, &error), qPrintable(error));
    const QString path = QDir(root.path()).filePath(QStringLiteral("selection.tsunamiproj"));
    {
        MainWindow window(project, viewId, nullptr, retirement_.coordinator());
        auto* viewer = window.findChild<GridViewerWidget*>();
        QVERIFY(viewer);
        QVERIFY(viewer->selectWorkspaceResult(layer, QStringLiteral("u_25"), &error));
        QVERIFY2(project->saveProject(path, &error), qPrintable(error));
    }
    auto reopened = QSharedPointer<Project>::create();
    QVERIFY2(reopened->loadProject(path, &error), qPrintable(error));
    QCOMPARE(reopened->view(viewId)->resultSelection.layerId, layer);
    QCOMPARE(reopened->view(viewId)->resultSelection.datasetId, QStringLiteral("u_25"));
    MainWindow window(reopened, viewId, nullptr, retirement_.coordinator());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    // Reopening preserves the selection synchronously; package admission and
    // frame decoding are intentionally deferred to workers by MainWindow.
    QTRY_COMPARE_WITH_TIMEOUT(viewer->activeDatasetId(), QStringLiteral("u_25"), 10000);
    QCOMPARE(viewer->animationPlayer()->currentDatasetId(), QStringLiteral("u_25"));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 140.0);
    QVERIFY(viewer->activeResultDescription().contains(QStringLiteral("8.5 s")));
}

void ResultSelectionTests::hiddenAndDeletedSelectionsClearStaleAnalysis()
{
    QTemporaryDir root;
    const QString package = CreatePackage(root.path(), QStringLiteral("removed"));
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QCOMPARE(project->addResultPackageLayers({}, package, &error).size(), 6);
    const QString viewId = project->views().front().id;
    const QString layer = LayerId(*project, package, QStringLiteral("eta_5"));
    QVERIFY2(SetOnlyVisible(*project, viewId, layer, &error), qPrintable(error));
    MainWindow window(project, viewId, nullptr, retirement_.coordinator());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    QVERIFY(viewer->selectWorkspaceResult(layer, QStringLiteral("eta_25"), &error));
    QVERIFY(!viewer->profileTool()->profileValues().empty());
    QVERIFY2(SetOnlyVisible(*project, viewId, {}, &error), qPrintable(error));
    QVERIFY(viewer->activeDatasetId().isEmpty());
    QVERIFY(!viewer->scene()->hasOverlayData());
    QCOMPARE(viewer->scene()->workspaceRasterLayerCount(), 0);
    QVERIFY(viewer->profileTool()->profileValues().empty());
    QVERIFY(viewer->profileTool()->resultContext().isEmpty());
    QVERIFY(viewer->animationPlayer()->currentDatasetId().isEmpty());
    QVERIFY(viewer->selectWorkspaceResult(layer, QStringLiteral("eta_25"), &error));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 9.0);
    QVERIFY2(project->removeLayer(layer, &error), qPrintable(error));
    QVERIFY(viewer->activeResultLayerId().isEmpty());
    QVERIFY(!viewer->scene()->hasOverlayData());
    QVERIFY(viewer->profileTool()->profileValues().empty());
    QVERIFY(viewer->animationPlayer()->currentDatasetId().isEmpty());
    auto* play = viewer->animationPlayer()->findChild<QPushButton*>(QStringLiteral("timelinePlayButton"));
    QVERIFY(play);
    QVERIFY(!play->isEnabled());
}

void ResultSelectionTests::invalidDatasetSelectionIsTransactional()
{
    QTemporaryDir root;
    const QString package = CreatePackage(root.path(), QStringLiteral("rejection"));
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QCOMPARE(project->addResultPackageLayers({}, package, &error).size(), 6);
    const QString viewId = project->views().front().id;
    const QString layer = LayerId(*project, package, QStringLiteral("eta_5"));
    MainWindow window(project, viewId, nullptr, retirement_.coordinator());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    QVERIFY(viewer->selectWorkspaceResult(layer, QStringLiteral("eta_25"), &error));
    const QString beforeContext = viewer->activeResultDescription();
    const QImage beforeMap = RenderScene(viewer->scene());
    QVERIFY(!viewer->selectWorkspaceResult(layer, QStringLiteral("not_indexed"), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!viewer->selectWorkspaceResult(layer, QStringLiteral("u_25"), &error));
    QCOMPARE(viewer->activeDatasetId(), QStringLiteral("eta_25"));
    QCOMPARE(viewer->activeResultDescription(), beforeContext);
    QCOMPARE(project->view(viewId)->resultSelection.datasetId, QStringLiteral("eta_25"));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 9.0);
    QCOMPARE(RenderScene(viewer->scene()), beforeMap);
}

void ResultSelectionTests::reloadingMutableLegacyDatasetDoesNotPoisonPackageCache()
{
    QTemporaryDir root;
    const QString first = CreatePackage(root.path(), QStringLiteral("cached-a"));
    const QString second = CreatePackage(root.path(), QStringLiteral("cached-b"), 1000.0);
    QVERIFY(!first.isEmpty());
    QVERIFY(!second.isEmpty());
    Project project;
    QString error;
    QVERIFY2(project.resultDataset()->loadRunPackage(first, {}, &error), qPrintable(error));
    project.setResultDirectory(first);
    auto* admittedFirst = project.resultDatasetForPath(first, &error);
    QVERIFY2(admittedFirst, qPrintable(error));
    QCOMPARE(admittedFirst->frame(QStringLiteral("eta_5"))->value(0, 0), 1.0);
    QVERIFY2(project.resultDataset()->loadRunPackage(second, {}, &error), qPrintable(error));
    project.setResultDirectory(second);
    auto* resolvedFirst = project.resultDatasetForPath(first, &error);
    auto* resolvedSecond = project.resultDatasetForPath(second, &error);
    QVERIFY2(resolvedFirst, qPrintable(error));
    QVERIFY2(resolvedSecond, qPrintable(error));
    QVERIFY(resolvedFirst != resolvedSecond);
    QCOMPARE(resolvedFirst->runId(), QStringLiteral("cached-a"));
    QCOMPARE(resolvedSecond->runId(), QStringLiteral("cached-b"));
    QCOMPARE(resolvedFirst->frame(QStringLiteral("eta_5"))->value(0, 0), 1.0);
    QCOMPARE(resolvedSecond->frame(QStringLiteral("eta_5"))->value(0, 0), 1001.0);
}

void ResultSelectionTests::cursorAndPlaybackFollowTheSelectedVelocity()
{
    QTemporaryDir root;
    const QString package = CreatePackage(root.path(), QStringLiteral("cursor-playback"));
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY(!project->addResultPackageLayers({}, package, &error).isEmpty());
    const QString viewId = project->views().front().id;
    const QString layer = LayerId(*project, package, QStringLiteral("u_5"));
    QVERIFY(SetOnlyVisible(*project, viewId, layer, &error));
    MainWindow window(project, viewId, nullptr, retirement_.coordinator());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    QVERIFY(viewer->selectWorkspaceResult(layer, {}, &error));
    auto* player = viewer->animationPlayer();
    player->play();
    QVERIFY(QMetaObject::invokeMethod(player, "onTimerTick", Qt::DirectConnection));
    QCOMPARE(viewer->activeDatasetId(), QStringLiteral("u_25"));
    auto* play = player->findChild<QPushButton*>(QStringLiteral("timelinePlayButton"));
    QVERIFY(play);
    QVERIFY(!play->isEnabled()); // Feedback must not pause an active series.
    player->pause();
    QVERIFY(play->isEnabled());

    auto* graphics = viewer->findChild<QGraphicsView*>();
    QVERIFY(graphics);
    graphics->resetTransform();
    graphics->scale(20.0, 20.0);
    const QPoint point = graphics->mapFromScene(QPointF(0.5, 0.5));
    QSignalSpy probe(viewer, &GridViewerWidget::cellHovered);
    QMouseEvent move(QEvent::MouseMove, QPointF(point),
        QPointF(graphics->viewport()->mapToGlobal(point)),
        Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(graphics->viewport(), &move);
    QCOMPARE(probe.size(), 1);
    const auto sample = probe.takeFirst();
    QCOMPARE(sample.at(0).toInt(), 0);
    QCOMPARE(sample.at(1).toInt(), 0);
    QCOMPARE(sample.at(2).toDouble(), 140.0);
}

void ResultSelectionTests::standalonePreviewDoesNotReplaceSharedPackage()
{
    QTemporaryDir root;
    const QString package = CreatePackage(root.path(), QStringLiteral("preview"));
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY(!project->addResultPackageLayers({}, package, &error).isEmpty());
    const QString firstView = project->views().front().id;
    const QString secondView = project->addView();
    const QString layer = LayerId(*project, package, QStringLiteral("eta_5"));
    QVERIFY(SetOnlyVisible(*project, firstView, layer, &error));
    QVERIFY(SetOnlyVisible(*project, secondView, layer, &error));
    MainWindow firstWindow(project, firstView, nullptr, retirement_.coordinator());
    MainWindow secondWindow(project, secondView, nullptr, retirement_.coordinator());
    auto* first = firstWindow.findChild<GridViewerWidget*>();
    auto* second = secondWindow.findChild<GridViewerWidget*>();
    QVERIFY(first);
    QVERIFY(second);
    QVERIFY(first->selectWorkspaceResult(layer, QStringLiteral("eta_25"), &error));
    QVERIFY(second->selectWorkspaceResult(layer, QStringLiteral("eta_5"), &error));
    auto* shared = first->activeResultDataset();
    const QString path = QDir(root.path()).filePath(QStringLiteral("standalone.txt"));
    QVERIFY(WriteBytes(path, QByteArray("501 502\n503 504\n")));
    QVERIFY2(first->openStandaloneResult(path, &error), qPrintable(error));
    QVERIFY(first->activeResultLayerId().isEmpty());
    QVERIFY(first->activeResultDataset() != shared);
    QCOMPARE(first->scene()->overlayValueAt(0, 0), 501.0);
    QCOMPARE(first->profileTool()->profileValues().front(), 501.0);
    QCOMPARE(second->scene()->overlayValueAt(0, 0), 1.0);
    QCOMPARE(project->resultDatasetForPath(package, &error), shared);
    QCOMPARE(shared->frame(QStringLiteral("eta_25"))->value(0, 0), 9.0);
    QCOMPARE(project->view(firstView)->resultSelection.datasetId, QStringLiteral("eta_25"));
    QVERIFY(first->activeResultDescription().contains(QStringLiteral("unknown")));
    const QString invalid = QDir(root.path()).filePath(QStringLiteral("invalid.txt"));
    QVERIFY(WriteBytes(invalid, QByteArray("1 NaN\n")));
    QVERIFY(!first->openStandaloneResult(invalid, &error));
    QCOMPARE(first->scene()->overlayValueAt(0, 0), 501.0);
    // Re-selecting the already persisted selection must leave preview mode.
    QVERIFY(first->selectWorkspaceResult(layer, QStringLiteral("eta_25"), &error));
    QCOMPARE(first->activeResultDataset(), shared);
    QCOMPARE(first->scene()->workspaceRasterLayerCount(), 1);
    QCOMPARE(first->scene()->overlayValueAt(0, 0), 9.0);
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
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiResultSelectionTest-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    ResultSelectionTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "ResultSelectionTests.moc"
