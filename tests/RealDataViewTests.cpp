// Opens real data in the main window through the same entry points as the menus
// (File > Open Bathymetry, File > Open .par file, File > Open Result Package,
// File > Open Computational Mesh...) and saves window captures. Skipped unless
// NSKTSH_VIEW_BATHYMETRY is set:
//   NSKTSH_VIEW_BATHYMETRY  an ESRI ASCII raster
//   NSKTSH_VIEW_PARAMETERS  optional .par file
//   NSKTSH_VIEW_PACKAGES    result package folders, ';'-separated (the last stays shown)
//   NSKTSH_VIEW_OVERLAY     optional computational mesh description (.json)
//   NSKTSH_VIEW_SHOTS       optional folder for the captures
//   NSKTSH_VIEW_OFFLINE     disable OSM downloads during the automated view
//   NSKTSH_VIEW_TREE        parent of result-package folders to open into the typed tree
//   NSKTSH_VIEW_RELOCATE    save embedded data and reopen the relocated project
//   NSKTSH_VIEW_MEASURE     1 runs the latency benchmark instead of the capture flow
//   NSKTSH_VIEW_MEASURE_MAPS     1 or 2 starting maps (default 1)
//   NSKTSH_VIEW_MEASURE_REPEATS  warm samples per direction (default 2)
//   NSKTSH_VIEW_MEASURE_LOG      optional CSV output (one file per run)
//   NSKTSH_VIEW_MEASURE_CATALOG  optional application .qm catalog to install
//   NSKTSH_VIEW_MEASURE_TERRAIN_TRACE  1 isolates terrain publication costs
#include "UiRetirementTestOwner.h"
#include "geo/TileProvider.h"
#include "io/AsyncGridLoader.h"
#include "model/ApplicationRetirementCoordinator.h"
#include "model/GridDataset.h"
#include "model/Project.h"
#include "model/ProjectNode.h"
#include "model/ProjectStorage.h"
#include "ui/ColorScheme.h"
#include "ui/GradientEditor.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"
#include "ui/HybridOverlay.h"
#include "ui/LayerPropertiesWidget.h"
#include "ui/MainWindow.h"
#include "ui/MapLegend.h"
#include "ui/MapToolBox.h"
#include "ui/ObjectTreeWidget.h"
#include "ui/ParameterEditorWidget.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFrame>
#include <QGraphicsPixmapItem>
#include <QToolBar>
#include <QGraphicsView>
#include <QHeaderView>
#include <QLineEdit>
#include <QMap>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointer>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QStandardPaths>
#include <QStyle>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QTranslator>
#include <QTreeWidget>
#include <QUuid>
#include <QtTest>

#include <algorithm>
#include <functional>
#include <memory>

class RealDataViewTests final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void embeddedOverlaySurvivesRelocation();
    void realDataOpensThroughTheMenuEntryPoints();
    void measureRealDataResponsiveness();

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
    QVERIFY2(!project.addMapOverlayLayers(copiedDescription, QStringLiteral("Japan Sea"), &error).isEmpty(),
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
    if (qEnvironmentVariableIntValue("NSKTSH_VIEW_MEASURE") == 1) return;
    const QString bathymetry = qEnvironmentVariable("NSKTSH_VIEW_BATHYMETRY");
    if (bathymetry.isEmpty()) QSKIP("NSKTSH_VIEW_BATHYMETRY is not set: real data are not part of the repository.");
    const QStringList packages = qEnvironmentVariable("NSKTSH_VIEW_PACKAGES").split(';', Qt::SkipEmptyParts);
    const QString overlay = qEnvironmentVariable("NSKTSH_VIEW_OVERLAY");
    const QString shots = qEnvironmentVariable("NSKTSH_VIEW_SHOTS");
    const QString treePackageParent = qEnvironmentVariable("NSKTSH_VIEW_TREE");
    const bool russian = qgetenv("TSUNAMI_UI_LANGUAGE") == "ru";
    QTranslator treeTranslator;
    if (!treePackageParent.isEmpty() && russian) {
        QVERIFY(treeTranslator.load(QStringLiteral(":/i18n/tsunamiui_ru.qm")));
        QVERIFY(qApp->installTranslator(&treeTranslator));
    }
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
    auto* tree = window->findChild<ObjectTreeWidget*>();
    auto* treeDock = window->findChild<QDockWidget*>(QStringLiteral("objectsDock"));
    if (!treePackageParent.isEmpty()) {
        QVERIFY(tree && treeDock);
        window->resizeDocks({treeDock}, {390}, Qt::Horizontal);
        window->resizeDocks({treeDock}, {680}, Qt::Vertical);
        auto* home = treeDock->findChild<QToolButton*>(QStringLiteral("objectTreeHome"));
        auto* add = treeDock->findChild<QToolButton*>(QStringLiteral("objectTreeAdd"));
        auto* search = treeDock->findChild<QLineEdit*>(QStringLiteral("objectTreeSearch"));
        QVERIFY(home && add && search && tree->header()->isVisible());
        QCOMPARE(home->toolTip(), russian ? QStringLiteral("Свернуть до разделов") : QStringLiteral("Collapse to Sections"));
        QCOMPARE(add->toolTip(), russian ? QStringLiteral("Добавить") : QStringLiteral("Add"));
        QCOMPARE(search->placeholderText(), russian ? QStringLiteral("Поиск") : QStringLiteral("Search"));
        QCOMPARE(tree->headerItem()->text(0), russian ? QStringLiteral("Наименование") : QStringLiteral("Name"));
        auto* models = tree->topLevelItem(7);
        QCOMPARE(models->text(0), russian ? QStringLiteral("Модели") : QStringLiteral("Models"));
        QCOMPARE(models->childCount(), 1);
        QCOMPARE(models->child(0)->text(0), russian ? QStringLiteral("Модель 1") : QStringLiteral("Model 1"));
        QVERIFY(models->child(0)->font(0).bold());
        capture(*treeDock, QStringLiteral("00_object_tree_empty.png"));
    }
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

    QString resultFolder;
    if (!treePackageParent.isEmpty()) {
        QVERIFY(tree);
        const auto terrain = project->createObjectFolder(ProjectNode::TypeRootId(ProjectObjectType::Terrain),
                                                         QStringLiteral("Japan Sea"));
        QVERIFY(!terrain.isEmpty());
        QVERIFY(project->moveObjects({QStringLiteral("bathymetry")}, terrain));
        const auto area = project->createObjectFolder(ProjectNode::TypeRootId(ProjectObjectType::Results),
                                                       QStringLiteral("Japan Sea"));
        QVERIFY(!area.isEmpty());
        resultFolder = project->createObjectFolder(area, QStringLiteral("S7"));
        QVERIFY(!resultFolder.isEmpty());
        emit tree->loadRequested(resultFolder, {treePackageParent});
    } else {
        // File > Open Result Package... for each result package.
        for (const QString& package : packages) {
            emit viewer->resultPackageOpenRequested(package, {});
            const QString message = window->statusBar()->currentMessage();
            QVERIFY2(!message.startsWith(QStringLiteral("Cannot load results")), qPrintable(message));
        }
    }
    const auto layersOf = [&project](const QString& package) {
        QStringList ids;
        for (const WorkspaceLayerData& layer : project->layers())
            if ((layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) &&
                ProjectStorage::sameFilePath(layer.sourcePath, package))
                ids.append(layer.id);
        return ids;
    };
    for (const QString& package : packages) {
        QTRY_VERIFY_WITH_TIMEOUT(!layersOf(package).isEmpty(), 240000);
        if (!resultFolder.isEmpty()) {
            const auto* field = project->document().layer(layersOf(package).front());
            const auto* group = project->document().layer(field->parentId);
            QVERIFY(group);
            QCOMPARE(group->parentId, resultFolder);
        }
    }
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

    // File > Open Computational Mesh...: the description becomes layers of the project.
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
        // The demo project registers the short title used in its Objects tree.
        QVERIFY2(!project->addMapOverlayLayers(overlay, QStringLiteral("S7 Japan Sea"), &error).isEmpty(), qPrintable(error));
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
    if (!treePackageParent.isEmpty()) {
        QString error;
        const auto copy = project->copyModel(project->currentModelId(), &error);
        QVERIFY2(!copy.isEmpty(), qPrintable(error));
        QVERIFY2(project->setCurrentModel(copy, &error), qPrintable(error));
        auto* models = tree->topLevelItem(7);
        QTRY_COMPARE(tree->topLevelItem(7)->childCount(), 2);
        models = tree->topLevelItem(7);
        QVERIFY(!models->child(0)->font(0).bold());
        QVERIFY(models->child(1)->font(0).bold());
        models->child(1)->setExpanded(false);
        auto* meshes = tree->topLevelItem(3);
        QCOMPARE(meshes->text(0), russian ? QStringLiteral("Расчётные сетки") : QStringLiteral("Computational meshes"));
        QCOMPARE(meshes->childCount(), 1);
        auto* mesh = meshes->child(0);
        QCOMPARE(mesh->text(0), QStringLiteral("S7 Japan Sea"));
        QCOMPARE(mesh->child(0)->text(0), russian ? QStringLiteral("Границы подобластей") : QStringLiteral("Subdomain boundaries"));
        mesh->setExpanded(true);
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            QVERIFY(!(*it)->text(0).contains(QStringLiteral("MC/DG")));
            QVERIFY(!(*it)->text(0).contains(QStringLiteral("MC / DG")));
        }
        tree->scrollToTop();
        QCOMPARE(tree->topLevelItemCount(), 8);
        for (int index = 0; index < tree->topLevelItemCount(); ++index) {
            const auto* root = tree->topLevelItem(index);
            const QRect rect = tree->visualItemRect(root);
            QVERIFY(tree->viewport()->rect().contains(rect.center()));
            QVERIFY2(QFontMetrics(tree->font()).horizontalAdvance(root->text(0)) + tree->iconSize().width() +
                         tree->style()->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, tree) + 10 <=
                         rect.intersected(tree->viewport()->rect()).width(),
                     qPrintable(root->text(0)));
            QVERIFY(!root->icon(0).isNull());
            QVERIFY(root->flags() & Qt::ItemIsUserCheckable);
            QVERIFY(!root->text(0).contains(QStringLiteral("(empty)"), Qt::CaseInsensitive));
            QVERIFY(!root->text(0).contains(QStringLiteral("(пусто)"), Qt::CaseInsensitive));
        }
        capture(*treeDock, QStringLiteral("09_object_tree.png"));
        capture(*window, QStringLiteral("10_object_tree_in_window.png"));
        window.reset();
        owner.requestApplicationRetirement();
        QElapsedTimer stop;
        stop.start();
        while (!owner.isStopped() && stop.elapsed() < 10000) QTest::qWait(5);
        QVERIFY(owner.isStopped());
        return;
    }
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

namespace {

class ViewLatencyProbe final : public QObject
{
public:
    using Check = std::function<bool()>;
    using Viewers = std::function<QList<GridViewerWidget*>()>;

    ViewLatencyProbe(MainWindow& window, const Viewers& viewers, QFile* log)
        : window_(window), viewers_(viewers), log_(log)
    {
        connect(&window, &MainWindow::mapPresented, this, [this](const GridViewerWidget* viewer) {
            if (clock_.isValid()) ++presentations_[viewer];
        });
        if (log_) {
            log_->write("step,maps,phase,sample,utc,frame_ms,worst_gap_ms,gap_start_ms,"
                        "dispatch_ms,grab_ms,items_a,items_b,result_layers_a,result_layers_b,"
                        "shoreline_items_a,shoreline_items_b,markers,"
                        "rebuilds_a,rebuilds_b,presentations_a,presentations_b,"
                        "terrain_colour_passes_a,terrain_colour_passes_b,dg_edge_builds_a,dg_edge_builds_b\n");
        }
    }

    void mark(const QString& name)
    {
        if (clock_.isValid() && !markers_.contains(name))
            markers_.insert(name, milliseconds(clock_.nsecsElapsed()));
    }

    bool run(const QString& step, int maps, const char* phase, int sample,
             const Check& action, const Check& ready = {})
    {
        // Let previous updates and deferred deletes leave the queue before arming.
        QTest::qWait(50);
        const QString utc = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        qInfo().noquote() << "MEASURE start" << step << maps << phase << sample << utc;
        markers_.clear();
        presentations_.clear();
        QHash<const GridScene*, ScenePasses> before;
        for (const auto* viewer : viewers_()) before.insert(viewer->scene(), passes(*viewer->scene()));
        frame_ = {};
        QEventLoop loop;
        QTimer probe;
        QTimer deadline;
        probe.setTimerType(Qt::PreciseTimer);
        probe.setInterval(16);
        deadline.setSingleShot(true);
        qint64 last = 0, longest = 0, gapStart = 0, dispatched = 0, grab = 0, end = 0;
        bool actionReturned = false;
        const auto observe = [&](qint64 now) {
            if (now - last > longest) {
                longest = now - last;
                gapStart = last;
            }
            last = now;
        };
        const auto complete = [&] {
            if (!actionReturned || (ready && !ready())) return;
            const qint64 before = clock_.nsecsElapsed();
            frame_ = window_.grab();
            end = clock_.nsecsElapsed();
            grab = end - before;
            observe(end);
            loop.quit();
        };
        connect(&probe, &QTimer::timeout, &loop, [&] {
            observe(clock_.nsecsElapsed());
            complete();
        });
        connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
        QTimer::singleShot(0, &loop, [&] {
            clock_.start();
            probe.start();
            const bool accepted = action();
            dispatched = clock_.nsecsElapsed();
            if (!accepted) {
                loop.quit();
                return;
            }
            actionReturned = true;
            QTimer::singleShot(0, &loop, complete);
        });
        deadline.start(240000);
        loop.exec();
        clock_.invalidate();
        if (frame_.isNull()) {
            qWarning().noquote() << "MEASURE no complete frame:" << step << maps << phase << sample;
            return false;
        }
        QString row;
        QTextStream stream(&row);
        stream << step << ',' << maps << ',' << phase << ',' << sample << ',' << utc
               << ',' << milliseconds(end) << ',' << milliseconds(longest) << ',' << milliseconds(gapStart)
               << ',' << milliseconds(dispatched) << ',' << milliseconds(grab);
        const auto viewers = viewers_();
        QList<qsizetype> shorelineItems;
        for (auto* viewer : viewers) {
            const auto items = viewer->scene()->items();
            stream << ',' << items.size();
            shorelineItems.append(std::count_if(items.cbegin(), items.cend(), [](const QGraphicsItem* item) {
                return item->data(0).toString() == QStringLiteral("shoreline");
            }));
        }
        if (viewers.size() == 1) stream << ",0";
        for (auto* viewer : viewers) stream << ',' << viewer->scene()->workspaceRasterLayerCount();
        if (viewers.size() == 1) stream << ",0";
        for (const qsizetype count : shorelineItems) stream << ',' << count;
        if (viewers.size() == 1) stream << ",0";
        stream << ',';
        for (auto it = markers_.cbegin(); it != markers_.cend(); ++it) stream << it.key() << '=' << it.value() << '|';
        const auto appendMetric = [&](auto value) {
            for (const auto* viewer : viewers) stream << ',' << value(viewer);
            if (viewers.size() == 1) stream << ",0";
        };
        appendMetric([&](const GridViewerWidget* viewer) {
            return viewer->scene()->rasterRebuilds() - before.value(viewer->scene()).rebuilds;
        });
        appendMetric([&](const GridViewerWidget* viewer) { return presentations_.value(viewer); });
        appendMetric([&](const GridViewerWidget* viewer) {
            return viewer->scene()->bathymetryColourPasses() - before.value(viewer->scene()).terrainColour;
        });
        appendMetric([&](const GridViewerWidget* viewer) {
            return viewer->scene()->dgMeshEdgeBuilds() - before.value(viewer->scene()).dgEdges;
        });
        stream.flush();
        qInfo().noquote() << "MEASURE" << row;
        if (log_) {
            const QByteArray bytes = (row + QLatin1Char('\n')).toUtf8();
            return log_->write(bytes) == bytes.size() && log_->flush();
        }
        return true;
    }

    bool saveFrame(const QString& directory, const QString& name) const
    {
        return directory.isEmpty() || frame_.save(QDir(directory).filePath(name));
    }

private:
    struct ScenePasses {
        quint64 rebuilds = 0;
        quint64 terrainColour = 0;
        quint64 dgEdges = 0;
    };
    static ScenePasses passes(const GridScene& scene)
    { return {scene.rasterRebuilds(), scene.bathymetryColourPasses(), scene.dgMeshEdgeBuilds()}; }
    static double milliseconds(qint64 ns) { return static_cast<double>(ns) / 1e6; }

    QWidget& window_;
    Viewers viewers_;
    QFile* log_;
    QElapsedTimer clock_;
    QMap<QString, double> markers_;
    QHash<const GridViewerWidget*, int> presentations_;
    QPixmap frame_;
};

WorkspaceLayerState MeasureLayerState(const Project& project, const QString& viewId, const QString& layerId)
{
    for (const auto& state : project.view(viewId)->layers)
        if (state.layerId == layerId) return state;
    return {};
}

bool DragMap(GridViewerWidget& viewer, bool right)
{
    auto* viewport = viewer.findChild<QGraphicsView*>()->viewport();
    const QPoint start = viewport->rect().center();
    const QPoint end = start + QPoint(right ? 60 : -60, 0);
    const QPointF before = viewer.viewCenter();
    const auto mouse = [viewport](QEvent::Type type, QPoint at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(at), QPointF(viewport->mapToGlobal(at)), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(viewport, &event);
    };
    mouse(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
    return viewer.viewCenter() != before;
}

// A drag as a hand makes it: many small steps, each painted before the next
// (a zigzag of one pixel moves both scroll bars).
bool DragMapSteps(GridViewerWidget& viewer, bool right)
{
    auto* viewport = viewer.findChild<QGraphicsView*>()->viewport();
    QPoint at = viewport->rect().center();
    const QPointF before = viewer.viewCenter();
    const auto mouse = [viewport](QEvent::Type type, QPoint point, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(point), QPointF(viewport->mapToGlobal(point)), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(viewport, &event);
    };
    mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    for (int step = 0; step < 30; ++step) {
        at += QPoint(right ? 4 : -4, step % 2 == 0 ? 1 : -1);
        mouse(QEvent::MouseMove, at, Qt::NoButton, Qt::LeftButton);
        viewport->repaint();
    }
    mouse(QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    return viewer.viewCenter() != before;
}

} // namespace

void RealDataViewTests::measureRealDataResponsiveness()
{
    if (qEnvironmentVariableIntValue("NSKTSH_VIEW_MEASURE") != 1) return;
    const int maps = qEnvironmentVariableIntValue("NSKTSH_VIEW_MEASURE_MAPS") == 2 ? 2 : 1;
    bool repeatsSet = false;
    const int repetitions = qEnvironmentVariableIntValue("NSKTSH_VIEW_MEASURE_REPEATS", &repeatsSet);
    const int warm = repeatsSet ? std::max(1, repetitions) : 2;
    const QString bathymetry = qEnvironmentVariable("NSKTSH_VIEW_BATHYMETRY");
    const QString overlay = qEnvironmentVariable("NSKTSH_VIEW_OVERLAY");
    const auto packages = qEnvironmentVariable("NSKTSH_VIEW_PACKAGES").split(';', Qt::SkipEmptyParts);
    const QString shots = qEnvironmentVariable("NSKTSH_VIEW_SHOTS");
    QVERIFY(QFileInfo(bathymetry).isFile());
    QVERIFY(QFileInfo(overlay).isFile());
    QVERIFY(packages.size() >= 2 && QFileInfo(packages.first()).isDir() && QFileInfo(packages.last()).isDir());
    QVERIFY(qEnvironmentVariableIsSet("NSKTSH_VIEW_OFFLINE"));
    QVERIFY(shots.isEmpty() || QDir().mkpath(shots));
    QFile log(qEnvironmentVariable("NSKTSH_VIEW_MEASURE_LOG"));
    QVERIFY2(log.fileName().isEmpty() || log.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(log.errorString()));
    QTranslator translator;
    if (const QString catalog = qEnvironmentVariable("NSKTSH_VIEW_MEASURE_CATALOG"); !catalog.isEmpty()) {
        QVERIFY2(translator.load(catalog) && qApp->installTranslator(&translator), qPrintable(catalog));
    }

    UiRetirementTestOwner retirement;
    auto project = QSharedPointer<Project>::create();
    const QString firstId = project->views().front().id;
    QPointer<ViewLatencyProbe> activeProbe;
    QObject observer;
    // Connect before MainWindow so async publication markers precede its slots.
    connect(project->gridDataset(), &GridDataset::dataLoaded, &observer, [&] {
        if (activeProbe) activeProbe->mark(QStringLiteral("grid_data_loaded"));
    });
    connect(project.get(), &Project::resultPackageFinished, &observer, [&](const QString&, bool success, const QString&) {
        if (success && activeProbe) activeProbe->mark(QStringLiteral("package_finished"));
    });
    connect(project.get(), &Project::resultFrameFinished, &observer,
            [&](const QString&, const QString&, bool success, const QString&) {
        if (success && activeProbe) activeProbe->mark(QStringLiteral("frame_finished"));
    });
    connect(project.get(), &Project::layersChanged, &observer, [&] {
        if (activeProbe) activeProbe->mark(QStringLiteral("layers_published"));
    });
    auto window = std::make_unique<MainWindow>(project, firstId, nullptr, retirement.coordinator());
    auto* first = window->gridViewer_;
    auto* area = window->mapArea_;
    auto* provider = window->findChild<TileProvider*>();
    QVERIFY(first && area && provider);
    provider->setDownloadsEnabled(false);
    provider->setCacheDir(settings_.filePath(QStringLiteral("measure-tiles")));
    QSize size(1280, 690);
    if (const auto dimensions = qEnvironmentVariable("NSKTSH_VIEW_SIZE").split('x'); dimensions.size() == 2)
        size = QSize(dimensions[0].toInt(), dimensions[1].toInt()).expandedTo(QSize(800, 600));
    window->resize(size);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window.get()));

    const auto windowAction = [&](const char* name) {
        window->refreshWindowMenu();
        auto* action = window->findChild<QAction*>(QString::fromLatin1(name));
        if (!action) return false;
        action->trigger();
        return true;
    };
    const auto activateFirst = [&] { area->setActiveSubWindow(window->mainMapWindow_); };
    const auto secondViewer = [&]() -> GridViewerWidget* {
        return window->extraMaps_.isEmpty() ? nullptr : window->extraMaps_.front().viewer.data();
    };
    ViewLatencyProbe probe(*window, [&] {
        QList<GridViewerWidget*> viewers{first};
        if (auto* second = secondViewer()) viewers.append(second);
        return viewers;
    }, log.isOpen() ? &log : nullptr);
    activeProbe = &probe;
    const auto retireWorkspace = [&] {
        activeProbe = nullptr;
        window.reset();
        QString error;
        if (retirement.finish(&error)) return true;
        qWarning().noquote() << error;
        return false;
    };
    const auto onPresentation = [&probe](const QString& name) {
        return [&probe, name] { probe.mark(name); };
    };
    connect(project.get(), &Project::sharedDataChanged, &probe, onPresentation(QStringLiteral("shared_data_presented")));
    connect(project.get(), &Project::layersChanged, &probe, onPresentation(QStringLiteral("layers_presented")));
    connect(project.get(), &Project::resultPackagePublished, &probe, onPresentation(QStringLiteral("package_presented")));
    connect(project.get(), &Project::resultFrameFinished, &probe, onPresentation(QStringLiteral("frame_presented")));

    if (maps == 2) {
        QVERIFY(windowAction("newMapWindowAction"));
        QVERIFY(secondViewer());
        QVERIFY(windowAction("mapWindowsSideBySide"));
        activateFirst();
    }
    qInfo() << "MEASURE context" << size << "DPR" << window->devicePixelRatioF()
            << "platform" << QGuiApplication::platformName() << "translated" << !translator.isEmpty()
            << "maps" << maps << "warm" << warm;

    for (int i = 0; i <= warm; ++i) {
        const auto previous = project->gridDataset()->sharedData();
        QVERIFY(probe.run(QStringLiteral("open_terrain"), maps, i == 0 ? "cold" : "warm", i, [&] {
            window->loadBathymetry(bathymetry);
            return bool(window->gridLoader_);
        }, [&] {
            return !window->gridLoader_ && project->gridDataset()->isLoaded() &&
                   project->gridDataset()->sharedData() != previous &&
                   ProjectStorage::sameFilePath(project->bathymetryPath(), bathymetry);
        }));
    }
    qInfo() << "MEASURE terrain" << project->gridDataset()->rows() << project->gridDataset()->cols();
    if (qEnvironmentVariableIntValue("NSKTSH_VIEW_MEASURE_TERRAIN_TRACE") == 1) {
        const auto terrainName = QFileInfo(bathymetry).fileName();
        const auto isolinesName = GridViewerWidget::tr("Isolines");
        auto* tree = first->layerTreeWidget();
        int terrainEvents = 0, isolineEvents = 0;
        QObject trace;
        connect(tree, &QTreeWidget::itemChanged, &trace, [&](const QTreeWidgetItem* item, int column) {
            if (column != 0) return;
            if (item->text(0) == terrainName) ++terrainEvents;
            if (item->text(0) == isolinesName) ++isolineEvents;
        });
        for (int i = 0; i < warm; ++i) {
            terrainEvents = isolineEvents = 0;
            QVERIFY(probe.run(QStringLiteral("diagnostic_terrain_tree"), maps, "warm", i, [&] {
                first->addBathymetryLayer(terrainName);
                return true;
            }));
            qInfo() << "MEASURE terrain tree itemChanged" << terrainEvents << "terrain" << isolineEvents << "isolines";
            QVERIFY(probe.run(QStringLiteral("diagnostic_terrain_tree_blocked"), maps, "warm", i, [&] {
                const QSignalBlocker blocked(tree);
                first->addBathymetryLayer(terrainName);
                return true;
            }));
            QVERIFY(probe.run(QStringLiteral("diagnostic_rebind_terrain"), maps, "warm", i, [&] {
                first->setGridDataset(project->gridDataset());
                return true;
            }));
            GridViewerWidget unusedViewer;
            QVERIFY(probe.run(QStringLiteral("diagnostic_bind_new_viewer_terrain"), maps, "warm", i, [&] {
                unusedViewer.setGridDataset(project->gridDataset());
                return true;
            }));
        }
        QVERIFY(retireWorkspace());
        return;
    }
    if (const QString parameters = qEnvironmentVariable("NSKTSH_VIEW_PARAMETERS"); !parameters.isEmpty()) {
        auto* editor = window->findChild<ParameterEditorWidget*>();
        QString error;
        QVERIFY(editor);
        QVERIFY2(editor->loadFromFile(parameters, &error), qPrintable(error));
        project->setParFilePath(parameters);
        first->setParameterSet(editor->parameterSet(), QFileInfo(parameters).fileName());
        if (auto* second = secondViewer()) second->setParameterSet(editor->parameterSet());
    }

    const auto openPackage = [&](GridViewerWidget& viewer, const QString& viewId, const QString& package,
                                 const QString& step) {
        for (int i = 0; i <= warm; ++i) {
            if (i > 0) {
                auto state = MeasureLayerState(*project, viewId, viewer.activeResultLayerId());
                if (state.layerId.isEmpty()) return false;
                state.visible = false;
                if (!project->setLayerState(viewId, state) || viewer.activeFrame()) return false;
            }
            if (!probe.run(step, maps, i == 0 ? "cold" : "warm", i, [&] {
                window->openResultPackage(package, {}, {}, viewId);
                return true;
            }, [&] {
                const auto* dataset = viewer.activeResultDataset();
                return dataset && viewer.activeFrame() && viewer.scene()->workspaceRasterLayerCount() > 0 &&
                       ProjectStorage::sameFilePath(dataset->directory(), package) &&
                       !window->packageTargetViews_.contains(QFileInfo(package).absoluteFilePath());
            })) return false;
        }
        const auto* dataset = viewer.activeResultDataset();
        for (const auto& id : dataset->datasetIds()) {
            const auto meta = dataset->datasetMetadata(id);
            if (meta)
                qInfo() << "MEASURE dataset" << QFileInfo(package).fileName() << id << meta->datasetType
                        << meta->timestep << meta->timeSeconds << dataset->seriesDatasetIds(id).size();
        }
        return true;
    };
    QVERIFY(openPackage(*first, firstId, packages.first(), QStringLiteral("open_result")));
    if (maps == 2) {
        auto* second = secondViewer();
        const QString secondId = window->extraMaps_.front().viewId;
        area->setActiveSubWindow(window->extraMaps_.front().window);
        QVERIFY(openPackage(*second, secondId, packages.last(), QStringLiteral("open_package_in_second")));
        QVERIFY(ProjectStorage::sameFilePath(first->activeResultDataset()->directory(), packages.first()));
        activateFirst();
    }

    QString overlayGroup;
    QString error;
    for (int i = 0; i <= warm; ++i) {
        if (i > 0) {
            QVERIFY2(project->removeLayer(overlayGroup, &error), qPrintable(error));
            QVERIFY(!first->scene()->hybridOverlay());
        }
        QVERIFY2(probe.run(QStringLiteral("open_mcdg"), maps, i == 0 ? "cold" : "warm", i, [&] {
            // Same post-dialog path as Open Computational Mesh, including its initial validation.
            const auto data = LoadHybridOverlay(overlay, &error);
            probe.mark(QStringLiteral("overlay_preflight"));
            if (!data) return false;
            overlayGroup = project->addMapOverlayLayers(overlay, data->title, &error);
            return !overlayGroup.isEmpty();
        }, [&] {
            return first->scene()->hybridOverlay() &&
                   (!secondViewer() || secondViewer()->scene()->hybridOverlay());
        }), qPrintable(error));
    }
    const auto overlayData = first->scene()->hybridOverlay();
    qInfo() << "MEASURE MC/DG" << overlayData->nodes.size() << "nodes" << overlayData->triangles.size() << "triangles";
    QVERIFY(probe.saveFrame(shots, QStringLiteral("loaded.png")));

    const QString resultId = first->activeResultLayerId();
    QString lineId;
    for (const auto& layer : project->layers())
        if (layer.kind == WorkspaceLayerKind::MapOverlay && layer.datasetId == MapOverlayRole::HybridLines)
            lineId = layer.id;
    QVERIFY(!resultId.isEmpty() && !lineId.isEmpty());
    for (int i = 0; i <= warm; ++i) {
        const char* phase = i == 0 ? "cold" : "warm";
        const QString colour = i % 2 == 0 ? QStringLiteral("#7b1fa2") : QStringLiteral("#008577");
        QVERIFY(probe.run(QStringLiteral("line_colour"), maps, phase, i, [&] {
            auto state = MeasureLayerState(*project, firstId, lineId);
            state.style.insert(WorkspaceLayerStyle::LineColor, colour);
            return project->setLayerState(firstId, state) && first->scene()->stripSeamColor() == QColor(colour);
        }));
    }
    first->inspectLayer(resultId);
    const auto legend = [&](bool visible) {
        auto state = MeasureLayerState(*project, firstId, resultId);
        if (visible) state.style.insert(WorkspaceLayerStyle::Legend, true);
        else state.style.remove(WorkspaceLayerStyle::Legend);
        const auto* item = first->legendAt(QStringLiteral("bottom_right"));
        return project->setLayerState(firstId, state) && item && item->isVisible() == visible;
    };
    for (int i = 0; i <= warm; ++i) {
        const char* phase = i == 0 ? "cold" : "warm";
        QVERIFY(probe.run(QStringLiteral("legend_off"), maps, phase, i, [&] { return legend(false); }));
        QVERIFY(probe.run(QStringLiteral("legend_on"), maps, phase, i, [&] { return legend(true); }));
    }
    for (int i = 0; i <= warm; ++i) {
        const char* phase = i == 0 ? "cold" : "warm";
        QVERIFY(probe.run(QStringLiteral("palette"), maps, phase, i, [&] {
            auto state = MeasureLayerState(*project, firstId, resultId);
            state.palette = i % 2 == 0 ? QStringLiteral("hot_r") : QStringLiteral("water_cmap");
            return project->setLayerState(firstId, state)
                && MeasureLayerState(*project, firstId, resultId).palette == state.palette;
        }));
    }
    for (int i = 0; i <= warm; ++i) {
        const char* phase = i == 0 ? "cold" : "warm";
        QVERIFY(probe.run(QStringLiteral("range"), maps, phase, i, [&] {
            auto state = MeasureLayerState(*project, firstId, resultId);
            state.rangeMinimum = 0.0;
            state.rangeMaximum = i % 2 == 0 ? 3.0 : 6.0;
            return project->setLayerState(firstId, state)
                && first->gradientEditor()->rangeMax() == *state.rangeMaximum;
        }));
    }
    for (int i = 0; i < warm; ++i) {
        QVERIFY(probe.run(QStringLiteral("diagnostic_rebuild_a"), maps, "warm", i, [&] {
            first->scene()->rebuildRaster();
            return true;
        }));
        if (auto* second = secondViewer()) {
            QVERIFY(probe.run(QStringLiteral("diagnostic_rebuild_b"), maps, "warm", i, [second] {
                second->scene()->rebuildRaster();
                return true;
            }));
        }
    }
    // Controlled comparison of the cost of one full rebuild of the same view.
    // Only the diagnostic samples use this temporary scene-local setting.
    QVERIFY(first->scene()->showShoreline());
    first->scene()->setShowShoreline(false);
    for (int i = 0; i < warm; ++i) {
        QVERIFY(probe.run(QStringLiteral("diagnostic_rebuild_a_without_shoreline"), maps, "warm", i, [&] {
            first->scene()->rebuildRaster();
            return true;
        }));
    }
    first->scene()->setShowShoreline(true);

    const auto mapAction = [first](const char* name) {
        auto* action = first->findChild<QAction*>(QString::fromLatin1(name));
        if (!action) return false;
        action->trigger();
        return true;
    };
    const auto zoomAction = [&](const char* name) {
        const double before = first->viewZoom();
        return mapAction(name) && std::abs(first->viewZoom() - before) > 1e-9;
    };
    QVERIFY(mapAction("mapFitAction"));
    for (int i = 0; i <= warm; ++i) {
        const char* phase = i == 0 ? "cold" : "warm";
        QVERIFY(probe.run(QStringLiteral("zoom_in"), maps, phase, i, [&] { return zoomAction("mapZoomInAction"); }));
        QVERIFY(probe.run(QStringLiteral("zoom_out"), maps, phase, i, [&] { return zoomAction("mapZoomOutAction"); }));
        for (int zoom = 0; zoom < 4; ++zoom) QVERIFY(mapAction("mapZoomInAction"));
        QVERIFY(probe.run(QStringLiteral("pan"), maps, phase, i, [&] { return DragMap(*first, i % 2 == 0); }));
        QVERIFY(probe.run(QStringLiteral("pan_steps"), maps, phase, i, [&] { return DragMapSteps(*first, i % 2 == 0); }));
        first->scene()->setShowDgMesh(true);
        QVERIFY(probe.run(QStringLiteral("pan_steps_dg_mesh"), maps, phase, i, [&] { return DragMapSteps(*first, i % 2 != 0); }));
        first->scene()->setShowDgMesh(false);
        QVERIFY(probe.run(QStringLiteral("fit"), maps, phase, i, [&] { return zoomAction("mapFitAction"); }));
    }

    if (maps == 1) {
        for (int i = 0; i <= warm; ++i) {
            if (i > 0) {
                const QString previousId = window->extraMaps_.front().viewId;
                window->deleteMapWindow(previousId);
            }
            QVERIFY(!secondViewer());
            QVERIFY(probe.run(QStringLiteral("new_second_map"), maps, i == 0 ? "cold" : "warm", i, [&] {
                return windowAction("newMapWindowAction") && secondViewer() && project->views().size() == 2 &&
                       window->activeViewId() == window->extraMaps_.front().viewId;
            }, [&] {
                const auto* second = secondViewer();
                return second->activeFrame() && second->scene()->workspaceRasterLayerCount() > 0 &&
                       second->scene()->hybridOverlay() &&
                       second->scene()->sceneRect().width() == project->gridDataset()->cols();
            }));
        }
    } else {
        const auto secondWindow = window->extraMaps_.front().window;
        const QString secondId = window->extraMaps_.front().viewId;
        const auto switchTo = [&](QMdiSubWindow* next, const QString& id) {
            area->setActiveSubWindow(next);
            return area->activeSubWindow() == next && window->activeViewId() == id && next->isVisible();
        };
        for (int i = 0; i <= warm; ++i) {
            const char* phase = i == 0 ? "cold" : "warm";
            QVERIFY(probe.run(QStringLiteral("switch_side"), maps, phase, 2 * i, [&] { return switchTo(secondWindow, secondId); }));
            QVERIFY(probe.run(QStringLiteral("switch_side"), maps, phase, 2 * i + 1, [&] { return switchTo(window->mainMapWindow_, firstId); }));
            QVERIFY(windowAction("mapWindowsAsTabs"));
            activateFirst();
            QVERIFY(probe.run(QStringLiteral("switch_tabs"), maps, phase, 2 * i, [&] { return switchTo(secondWindow, secondId); }));
            QVERIFY(probe.run(QStringLiteral("switch_tabs"), maps, phase, 2 * i + 1, [&] { return switchTo(window->mainMapWindow_, firstId); }));
            QVERIFY(windowAction("mapWindowsSideBySide"));
            activateFirst();
        }
        QVERIFY(probe.saveFrame(shots, QStringLiteral("tabs.png")));
    }
    QVERIFY(retireWorkspace());
}

QTEST_MAIN(RealDataViewTests)
#include "RealDataViewTests.moc"
