// Opens real data in the main window through the same entry points as the menus
// (File > Open Bathymetry, File > Open .par file, File > Open Result Package,
// MC/DG > Load MC/DG overlay...) and saves window captures. Skipped unless
// NSKTSH_VIEW_BATHYMETRY is set:
//   NSKTSH_VIEW_BATHYMETRY  an ESRI ASCII raster
//   NSKTSH_VIEW_PARAMETERS  optional .par file
//   NSKTSH_VIEW_PACKAGES    result package folders, ';'-separated (the last stays shown)
//   NSKTSH_VIEW_OVERLAY     optional MC/DG overlay description (.json)
//   NSKTSH_VIEW_SHOTS       optional folder for the captures
//   NSKTSH_VIEW_OFFLINE     disable OSM downloads during the automated view
//   NSKTSH_VIEW_RELOCATE    save embedded data and reopen the relocated project
#include "UiRetirementTestOwner.h"
#include "geo/TileProvider.h"
#include "model/ApplicationRetirementCoordinator.h"
#include "model/GridDataset.h"
#include "model/Project.h"
#include "model/ProjectStorage.h"
#include "ui/ColorScheme.h"
#include "ui/GradientEditor.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"
#include "ui/HybridOverlay.h"
#include "ui/LayerPropertiesWidget.h"
#include "ui/MainWindow.h"
#include "ui/MapToolBox.h"
#include "ui/ParameterEditorWidget.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QFrame>
#include <QGraphicsPixmapItem>
#include <QToolBar>
#include <QGraphicsView>
#include <QSettings>
#include <QStatusBar>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <memory>

class RealDataViewTests final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void embeddedOverlaySurvivesRelocation();
    void realDataOpensThroughTheMenuEntryPoints();

private:
    QTemporaryDir settings_;
};

void RealDataViewTests::initTestCase()
{
    QVERIFY(settings_.isValid());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings_.path());
    QCoreApplication::setOrganizationName("RealDataViewTests");
    QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::Id128));
}

void RealDataViewTests::embeddedOverlaySurvivesRelocation()
{
    if (!qEnvironmentVariableIsSet("NSKTSH_VIEW_RELOCATE")) return;
    const QString bathymetry = qEnvironmentVariable("NSKTSH_VIEW_BATHYMETRY");
    const QString description = qEnvironmentVariable("NSKTSH_VIEW_OVERLAY");
    const QStringList packages = qEnvironmentVariable("NSKTSH_VIEW_PACKAGES").split(';', Qt::SkipEmptyParts);
    QVERIFY(QFileInfo(bathymetry).isFile());
    QVERIFY(QFileInfo(description).isFile());
    QElapsedTimer clock;
    clock.start();
    QTemporaryDir root(settings_.filePath(QStringLiteral("relocation-XXXXXX")));
    QVERIFY(root.isValid());
    QDir directory(root.path());
    QVERIFY(directory.mkdir(QStringLiteral("source")));
    QVERIFY(directory.mkdir(QStringLiteral("project")));
    const QDir source = QFileInfo(description).absoluteDir();
    const QDir copy(root.filePath(QStringLiteral("source")));
    const QString copiedDescription = copy.filePath(QFileInfo(description).fileName());
    QVERIFY(QFile::copy(description, copiedDescription));

    QFile json(copiedDescription);
    QVERIFY(json.open(QIODevice::ReadOnly));
    const QByteArray bytes = json.read(HybridOverlayFormat::MaximumDescriptionBytes + 1);
    json.close();
    QJsonObject content;
    QString error;
    QVERIFY2(HybridOverlayFormat::Decode(bytes, copiedDescription, content, &error), qPrintable(error));
    for (const auto& relative : HybridOverlayFormat::TablePaths(content.value(QStringLiteral("mesh")).toObject())) {
        if (relative.isEmpty()) continue;
        const auto target = QDir::cleanPath(copy.absoluteFilePath(relative));
        QVERIFY2(target.startsWith(copy.absolutePath() + QLatin1Char('/')), qPrintable(relative));
        QVERIFY(QDir().mkpath(QFileInfo(target).absolutePath()));
        QVERIFY(QFile::copy(source.absoluteFilePath(relative), target));
    }

    const auto originalOverlay = LoadHybridOverlay(copiedDescription, &error);
    QVERIFY2(originalOverlay, qPrintable(error));
    UiRetirementTestOwner retirement;
    Project project;
    project.setBathymetryPath(bathymetry);
    if (!packages.isEmpty()) project.setResultDirectory(packages.constLast());
    QVERIFY2(!project.addMapOverlayLayers(copiedDescription, QStringLiteral("MC/DG: Japan Sea"), &error).isEmpty(),
        qPrintable(error));
    const QString original = root.filePath(QStringLiteral("project/japan-sea.tsunamiproj"));
    QVERIFY2(project.saveProject(original, ProjectStorageMode::Hdf5EmbeddedAll, &error), qPrintable(error));
    qInfo("Japan Sea embedded save completed after %lld ms", clock.elapsed());
    QVERIFY(directory.rename(QStringLiteral("project"), QStringLiteral("moved")));
    QVERIFY(directory.rename(QStringLiteral("source"), QStringLiteral("offline-overlay")));
    QVERIFY(!QFileInfo::exists(copiedDescription));

    const QString relocated = root.filePath(QStringLiteral("moved/japan-sea.tsunamiproj"));
    ProjectStorageDocument opened;
    QVERIFY2(ProjectStorage::read(relocated, opened, &error, {}, root.filePath(QStringLiteral("cache"))), qPrintable(error));
    const auto prefix = opened.assetDirectory + QLatin1Char('/');
    QVERIFY(opened.document.execution().bathymetryFile.startsWith(prefix));
    if (!packages.isEmpty()) QVERIFY(opened.document.execution().resultDirectory.startsWith(prefix));
    QString embedded;
    qsizetype embeddedParts = 0;
    for (const auto& layer : opened.document.layers()) {
        if (layer.kind != WorkspaceLayerKind::MapOverlay || !MapOverlayRole::IsHybrid(layer.datasetId)) continue;
        QVERIFY2(layer.sourcePath.startsWith(prefix), qPrintable(layer.sourcePath));
        if (embedded.isEmpty()) embedded = layer.sourcePath;
        QCOMPARE(layer.sourcePath, embedded);
        ++embeddedParts;
    }
    QCOMPARE(embeddedParts, qsizetype(4));

    auto reopened = QSharedPointer<Project>::create();
    MainWindow window(reopened, {}, nullptr, retirement.coordinator());
    auto* provider = window.findChild<TileProvider*>();
    QVERIFY(provider);
    provider->setDownloadsEnabled(false);
    provider->setCacheDir(root.filePath(QStringLiteral("tiles")));
    QVERIFY2(reopened->adoptProjectStorage(relocated, std::move(opened), &error), qPrintable(error));
    QVERIFY(reopened->gridDataset()->isLoaded());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    QTRY_COMPARE(viewer->hybridOverlayPath(), embedded);
    const auto rendered = viewer->scene()->hybridOverlay();
    QVERIFY(rendered);
    QCOMPARE(rendered->nodes.size(), originalOverlay->nodes.size());
    QCOMPARE(rendered->triangles.size(), originalOverlay->triangles.size());
    QCOMPARE(rendered->elementValues, originalOverlay->elementValues);
    qInfo("Japan Sea moved project rendered %lld DG triangles after %lld ms",
        static_cast<long long>(rendered->triangles.size()), clock.elapsed());
}

void RealDataViewTests::realDataOpensThroughTheMenuEntryPoints()
{
    const QString bathymetry = qEnvironmentVariable("NSKTSH_VIEW_BATHYMETRY");
    if (bathymetry.isEmpty()) QSKIP("NSKTSH_VIEW_BATHYMETRY is not set: real data are not part of the repository.");
    const QStringList packages = qEnvironmentVariable("NSKTSH_VIEW_PACKAGES").split(';', Qt::SkipEmptyParts);
    const QString overlay = qEnvironmentVariable("NSKTSH_VIEW_OVERLAY");
    const QString shots = qEnvironmentVariable("NSKTSH_VIEW_SHOTS");
    const auto capture = [&shots](QWidget& widget, const QString& name) {
        QTest::qWait(300);
        if (!shots.isEmpty()) QVERIFY(widget.grab().save(QDir(shots).filePath(name)));
    };

    ApplicationRetirementCoordinator owner{*QCoreApplication::instance()};
    auto project = QSharedPointer<Project>::create();
    auto window = std::make_unique<MainWindow>(project, project->views().front().id, nullptr, &owner);
    const bool offline = qEnvironmentVariableIsSet("NSKTSH_VIEW_OFFLINE");
    if (offline) {
        auto* provider = window->findChild<TileProvider*>();
        QVERIFY(provider);
        provider->setDownloadsEnabled(false);
        provider->setCacheDir(settings_.filePath(QStringLiteral("tiles")));
    }
    QSize size(1600, 1000);
    if (const QStringList wh = qEnvironmentVariable("NSKTSH_VIEW_SIZE").split('x'); wh.size() == 2)
        size = QSize(wh[0].toInt(), wh[1].toInt()).expandedTo(QSize(800, 600));
    window->resize(size);
    // On the real platform, away from the desktop: no taskbar button, no focus taken.
    if (qEnvironmentVariableIsSet("NSKTSH_VIEW_UNSEEN")) {
        window->setWindowFlag(Qt::Tool);
        window->setAttribute(Qt::WA_ShowWithoutActivating);
        window->move(-20000, -20000);
    }
    window->show();
    // A window off the desktop is never exposed; grab() paints it all the same.
    if (qEnvironmentVariableIsSet("NSKTSH_VIEW_UNSEEN")) QTest::qWait(500);
    else QVERIFY(QTest::qWaitForWindowExposed(window.get()));
    auto* viewer = window->findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    const auto fit = [viewer] {
        for (QAction* action : viewer->findChildren<QAction*>())
            if (action->text() == QStringLiteral("Fit")) action->trigger();
    };
    QElapsedTimer clock;
    clock.start();

    // File > Open Bathymetry...
    window->loadBathymetry(bathymetry);
    // Read and published (the source path is committed last), as a user would
    // see it before pressing the next button.
    QTRY_VERIFY_WITH_TIMEOUT(project->gridDataset()->isLoaded() &&
        ProjectStorage::sameFilePath(project->bathymetryPath(), bathymetry), 240000);
    QTest::qWait(500);
    qInfo("bathymetry %d x %d after %lld ms", project->gridDataset()->rows(), project->gridDataset()->cols(),
          clock.elapsed());
    fit();
    // Map tiles (z 0) arrive from the network or the disk cache: wait until their count settles.
    const auto mapTiles = [viewer] {
        int count = 0;
        for (QGraphicsItem* item : viewer->scene()->items())
            if (item->data(0).toString() == QStringLiteral("osm-map-tile") &&
                qgraphicsitem_cast<QGraphicsPixmapItem*>(item)) ++count;
        return count;
    };
    QElapsedTimer tiles;
    tiles.start();
    for (int last = -1; !offline && tiles.elapsed() < 60000;) {
        QTest::qWait(1500);
        const int now = mapTiles();
        if (now > 0 && now == last) break;
        last = now;
    }
    qInfo("map tiles placed: %d", mapTiles());
    capture(*window, QStringLiteral("01_bathymetry.png"));

    // File > Open .par file...
    if (const QString parameters = qEnvironmentVariable("NSKTSH_VIEW_PARAMETERS"); !parameters.isEmpty()) {
        auto* editor = window->findChild<ParameterEditorWidget*>();
        QVERIFY(editor);
        QString error;
        QVERIFY2(editor->loadFromFile(parameters, &error), qPrintable(error));
        project->setParFilePath(parameters);
        viewer->setParameterSet(editor->parameterSet(), QFileInfo(parameters).fileName());
    }

    // File > Open Result Package... for each result package.
    for (const QString& package : packages) {
        emit viewer->resultPackageOpenRequested(package, {});
        const QString message = window->statusBar()->currentMessage();
        QVERIFY2(!message.startsWith(QStringLiteral("Cannot load results")), qPrintable(message));
    }
    const auto layersOf = [&project](const QString& package) {
        QStringList ids;
        for (const WorkspaceLayerData& layer : project->layers())
            if ((layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) &&
                ProjectStorage::sameFilePath(layer.sourcePath, package))
                ids.append(layer.id);
        return ids;
    };
    for (const QString& package : packages)
        QTRY_VERIFY_WITH_TIMEOUT(!layersOf(package).isEmpty(), 240000);
    qInfo("%lld result packages after %lld ms", static_cast<long long>(packages.size()), clock.elapsed());

    // The layer tree: only the last package checked, and selected.
    const QString viewId = project->views().front().id;
    if (!packages.isEmpty()) {
        const QVector<WorkspaceLayerState> states = project->view(viewId)->layers;
        for (WorkspaceLayerState state : states) {
            const WorkspaceLayerData* layer = project->document().layer(state.layerId);
            if (!layer || (layer->kind != WorkspaceLayerKind::ResultField && layer->kind != WorkspaceLayerKind::TimeFrame)) continue;
            const bool shown = ProjectStorage::sameFilePath(layer->sourcePath, packages.last());
            if (state.visible == shown) continue;
            state.visible = shown;
            QVERIFY(project->setLayerState(viewId, state));
        }
        const QString selected = layersOf(packages.last()).front();
        QVERIFY(viewer->selectWorkspaceResult(selected));
        QTRY_VERIFY_WITH_TIMEOUT(viewer->activeFrame() != nullptr, 240000);
        qInfo("selected %s, range %.4f .. %.4f", qPrintable(viewer->activeResultDescription()),
              viewer->activeFrame()->minVal, viewer->activeFrame()->maxVal);
    }

    // File > Open MC/DG Overlay...: the description becomes layers of the project.
    const auto showOverlayPart = [&project](const QString& viewId, const QString& role, bool shown) {
        for (const WorkspaceLayerData& layer : project->layers()) {
            if (layer.kind != WorkspaceLayerKind::MapOverlay || layer.datasetId != role) continue;
            for (WorkspaceLayerState state : project->view(viewId)->layers)
                if (state.layerId == layer.id && state.visible != shown) {
                    state.visible = shown;
                    project->setLayerState(viewId, state);
                }
        }
    };
    if (!overlay.isEmpty()) {
        QString error;
        QVERIFY2(!project->addMapOverlayLayers(overlay, QStringLiteral("MC/DG: S7 Japan Sea"), &error).isEmpty(),
                 qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(!viewer->hybridOverlayPath().isEmpty(), 60000);
    }
    fit();
    // The defaults of a new project: bathymetry ocean_blue, maximum fields water_cmap.
    for (const WorkspaceLayerState& state : project->view(viewId)->layers) {
        const WorkspaceLayerData* layer = project->document().layer(state.layerId);
        if (!layer) continue;
        if (layer->kind == WorkspaceLayerKind::Bathymetry) QCOMPARE(state.palette, QStringLiteral("ocean_blue"));
        if (state.layerId == viewer->activeResultLayerId()) QCOMPARE(state.palette, QStringLiteral("water_cmap"));
    }
    // The property grid under the layer tree shows the selected result.
    if (!packages.isEmpty()) {
        auto* properties = viewer->layerPropertiesWidget();
        QVERIFY(properties);
        QTRY_COMPARE(properties->layerId(), viewer->activeResultLayerId());
        auto* palette = properties->findChild<QComboBox*>(QStringLiteral("layerPalette"));
        QVERIFY(palette);
        QTRY_COMPARE(palette->currentText(), QStringLiteral("water_cmap"));
    }
    capture(*window, QStringLiteral("02_loaded_default_palette.png"));
    // Analysis remains in the left toolbox during model editing, below navigation.
    // Only the model section follows the workflow step.
    auto* profile = viewer->findChild<QAction*>(QStringLiteral("drawMapProfileAction"));
    auto* hint = viewer->findChild<QFrame*>(QStringLiteral("mapToolHint"));
    QVERIFY(profile && hint);
    profile->trigger();
    QTRY_VERIFY(hint->isVisible());
    capture(*window, QStringLiteral("06_profile_tool_hint.png"));
    QTest::keyClick(viewer->findChild<QGraphicsView*>(), Qt::Key_Escape);
    QTRY_VERIFY(!hint->isVisible());
    window->findChild<QAction*>(QStringLiteral("workflowEdit"))->trigger();
    auto* toolbox = viewer->findChild<MapToolBox*>();
    QVERIFY(toolbox);
    auto* buildings = toolbox->findChild<QToolBar*>(QStringLiteral("buildingMapTools"));
    auto* analysis = toolbox->findChild<QToolBar*>(QStringLiteral("workspaceMapTools"));
    QVERIFY(buildings && buildings->isVisible());
    QVERIFY(analysis && analysis->isVisible());
    QCOMPARE(analysis->orientation(), Qt::Vertical);
    capture(*window, QStringLiteral("07_edit_model_step.png"));
    window->findChild<QAction*>(QStringLiteral("workflowAnalyze"))->trigger();
    QVERIFY(analysis->isVisible());
    QVERIFY(!buildings->isVisible());
    if (qEnvironmentVariableIsSet("NSKTSH_VIEW_DEFAULTS_ONLY")) {
        // Two map windows side by side: the last package in the main one, the
        // first package in a new one (Window > New Map Window, Side by Side).
        if (packages.size() >= 2) {
            window->newMapWindow();
            const QString second = window->activeViewId();
            QVERIFY(second != viewId);
            QVector<WorkspaceLayerState> changes;
            for (WorkspaceLayerState state : project->view(second)->layers) {
                const WorkspaceLayerData* layer = project->document().layer(state.layerId);
                if (!layer) continue;
                bool shown = state.visible;
                if (layer->kind == WorkspaceLayerKind::ResultField || layer->kind == WorkspaceLayerKind::TimeFrame)
                    shown = ProjectStorage::sameFilePath(layer->sourcePath, packages.first());
                if (layer->kind == WorkspaceLayerKind::MapOverlay && MapOverlayRole::IsHybrid(layer->datasetId))
                    shown = false;
                if (shown == state.visible) continue;
                state.visible = shown;
                changes.push_back(state);
            }
            QVERIFY(project->setLayerStates(second, changes));
            window->findChild<QAction*>(QStringLiteral("mapWindowsSideBySide"))->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(window->extraMaps_.front().viewer->activeFrame() != nullptr, 240000);
            for (QAction* action : window->extraMaps_.front().viewer->findChildren<QAction*>())
                if (action->text() == QStringLiteral("Fit")) action->trigger();
            fit();
            QTest::qWait(3000);
            capture(*window, QStringLiteral("08_two_maps_side_by_side.png"));
            window->refreshWindowMenu();
            window->findChild<QAction*>(QStringLiteral("mapWindowsAsTabs"))->trigger();
            window->openMapWindow(viewId);
        }
        if (!overlay.isEmpty()) {
            auto* view = viewer->findChild<QGraphicsView*>();
            view->resetTransform();
            view->scale(4.0, 4.0);
            view->centerOn(QPointF(1124.0, 4390.0));
            showOverlayPart(viewId, MapOverlayRole::HybridMesh, true);
            QTRY_VERIFY(viewer->findChild<QAction*>(QStringLiteral("hybridMesh"))->isChecked());
            capture(*window, QStringLiteral("04_zoom_dg_mesh.png"));
            // Closer, at the run-up peak: the colours follow the refined triangles.
            view->resetTransform();
            view->scale(14.0, 14.0);
            view->centerOn(QPointF(1140.0, 4378.0));
            capture(*window, QStringLiteral("05_zoom_peak_triangles.png"));
        }
        window.reset();
        owner.requestApplicationRetirement();
        QElapsedTimer stop;
        stop.start();
        while (!owner.isStopped() && stop.elapsed() < 10000) QTest::qWait(5);
        QVERIFY(owner.isStopped());
        return;
    }

    // Palette window choice: hot_r on 0..3 m, values below 6 cm see-through.
    if (!packages.isEmpty()) {
        const QVector<WorkspaceLayerState> states = project->view(viewId)->layers;
        for (WorkspaceLayerState state : states) {
            if (state.layerId != viewer->activeResultLayerId()) continue;
            ColorScheme scheme = *ColorScheme::standard(QStringLiteral("hot_r"));
            scheme.name.clear();
            scheme.baseName = QStringLiteral("hot_r");
            scheme.insertLevel(0.02);
            scheme.levels[0].setColor(qRgba(255, 255, 255, 0));
            scheme.levels[1].setColor(qRgba(255, 255, 255, 0));
            state.palette = scheme.reference();
            state.rangeMinimum = 0.0;
            state.rangeMaximum = 3.0;
            QVERIFY(project->setLayerState(viewId, state));
            break;
        }
        QTRY_VERIFY_WITH_TIMEOUT(std::abs(viewer->gradientEditor()->rangeMax() - 3.0) < 1e-12, 30000);
    }
    fit();
    capture(*window, QStringLiteral("03_loaded_hot_r_0_3m.png"));

    if (!overlay.isEmpty()) {
        // Zoom to the DG line near the run-up peak with the DG mesh.
        auto* view = viewer->findChild<QGraphicsView*>();
        QVERIFY(view);
        view->resetTransform();
        view->scale(4.0, 4.0);
        view->centerOn(QPointF(1124.0, 4390.0));
        showOverlayPart(viewId, MapOverlayRole::HybridMesh, true);
        QTRY_VERIFY(viewer->findChild<QAction*>(QStringLiteral("hybridMesh"))->isChecked());
        capture(*window, QStringLiteral("04_zoom_dg_mesh.png"));
    }

    window.reset();
    owner.requestApplicationRetirement();
    QElapsedTimer deadline;
    deadline.start();
    while (!owner.isStopped() && deadline.elapsed() < 10000) QTest::qWait(5);
    QVERIFY(owner.isStopped());
}

QTEST_MAIN(RealDataViewTests)
#include "RealDataViewTests.moc"
