#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "model/Project.h"

#include <QColor>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTemporaryDir>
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

private slots:
    void twoViewsKeepIndependentOrderPaletteRangeAndBlend();
    void invalidReplacementIsTransactional();
    void sharedProjectCacheAndTwoViewPersistence();
    void realWindowsShareDataButKeepIndependentRenderState();
};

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
        MainWindow firstWindow(project, firstViewId);
        MainWindow secondWindow(project, secondViewId);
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

QTEST_MAIN(WorkspaceRendererTests)
#include "WorkspaceRendererTests.moc"
