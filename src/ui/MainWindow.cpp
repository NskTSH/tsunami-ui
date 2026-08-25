#include "MainWindow.h"
#include "ParameterEditorWidget.h"
#include "GridViewerWidget.h"
#include "GridScene.h"
#include "SimulationRunnerWidget.h"
#include "ProfileTool.h"
#include "CoastHistogramTool.h"
#include "AnimationPlayer.h"
#include "model/Project.h"
#include "model/ParameterSet.h"
#include "model/GridDataset.h"
#include "model/ResultDataset.h"
#include "model/DiagnosticBundle.h"
#include "model/ApplicationStateRepository.h"
#include "geo/TileProvider.h"
#include "io/AsyncGridLoader.h"

#include <QDockWidget>
#include <QTreeWidget>
#include <QMenu>
#include <QMenuBar>
#include <QFileDialog>
#include <QStatusBar>
#include <QLabel>
#include <QMessageBox>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QStandardPaths>
#include <QUrl>

// Bump when the dock set / object names change so restoreState() rejects
// incompatible saved layouts instead of restoring them wrongly.
static constexpr int kLayoutVersion = 1;

MainWindow::MainWindow(QSharedPointer<Project> project, const QString& viewId,
                       QWidget* parent)
    : QMainWindow(parent),
      project_(project ? std::move(project) : QSharedPointer<Project>::create()),
      viewId_(viewId),
      tileProvider_(new TileProvider(this))
{
    if (viewId_.isEmpty() || !project_->view(viewId_)) {
        viewId_ = project_->views().isEmpty()
            ? project_->addView()
            : project_->views().front().id;
    }
    project_->registerViewWindow();
    setWindowTitle(tr("Tsunami Simulator UI"));
    resize(1400, 900);
    setDockNestingEnabled(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks
                   | QMainWindow::AllowTabbedDocks | QMainWindow::GroupedDragging);

    setupDocks();      // creates panels + docks, map = central widget
    setupMenuBar();    // File menu
    setupViewMenu();   // View > Panels (toggle) + Reset Layout
    connectModules();

    connect(project_.data(), &Project::aboutToSave,
            this, &MainWindow::captureDocumentView,
            Qt::DirectConnection);
    connect(project_.data(), &Project::layersChanged,
            this, &MainWindow::applyLayerPresentation);
    connect(project_.data(), &Project::viewChanged, this,
            [this](const QString& changedView) {
                if (changedView == viewId_) applyLayerPresentation();
            });
    connect(project_.data(), &Project::projectChanged, this, [this]() {
        const WorkspaceViewState* view = project_->view(viewId_);
        setWindowTitle(QStringLiteral("%1 — %2%3")
            .arg(project_->name(), view ? view->name : viewId_,
                 project_->isDirty() ? QStringLiteral(" *") : QString()));
    });
    connect(project_.data(), &Project::sharedDataAboutToChange,
            this, [this]() { gridViewer_->cancelBackgroundWork(); });
    connect(project_.data(), &Project::sharedDataChanged, this, [this]() {
        gridViewer_->setGridDataset(project_->gridDataset());
        gridViewer_->setResultDataset(project_->resultDataset());
        if (project_->gridDataset()->isLoaded()) {
            gridViewer_->addBathymetryLayer(
                QFileInfo(project_->bathymetryPath()).fileName());
        }
        if (project_->resultDataset()->isLoaded()) {
            gridViewer_->addResultLayer(
                QFileInfo(project_->resultDirectory()).fileName());
            gridViewer_->showFirstResultFrame();
            gridViewer_->onResultSourceChanged();
        }
        applyLayerPresentation();
    });

    applyDefaultLayout();
    applyDocumentView();
    applyLayerPresentation();

    statusBar()->showMessage(tr("Ready"));
}

MainWindow::~MainWindow()
{
    // project_ is constructed before the map widget, so QObject tears it down
    // first -- taking the ResultDataset with it while a region scan may still be
    // reading frames. This body runs before any child is destroyed.
    if (gridViewer_) {
        gridViewer_->cancelBackgroundWork();
    }
    if (project_) project_->unregisterViewWindow();
}

void MainWindow::setupMenuBar()
{
    auto* fileMenu = menuBar()->addMenu(tr("&File"));

    auto* newProjectAction = fileMenu->addAction(tr("&New Project"));
    connect(newProjectAction, &QAction::triggered, this, [this]() {
        auto project = QSharedPointer<Project>::create();
        showProjectWindow(project, project->views().front().id);
    });

    auto* openProjectAction = fileMenu->addAction(tr("Open &Project..."));
    connect(openProjectAction, &QAction::triggered, this, [this]() {
        ApplicationStateRepository state;
        QString path = QFileDialog::getOpenFileName(
            this, tr("Open Project"), state.lastProjectPath(),
            tr("Tsunami Project (*.tsunamiproj);;All Files (*)"));
        if (!path.isEmpty()) {
            openProjectPath(path);
        }
    });

    auto* recentProjects = fileMenu->addMenu(tr("Open &Recent"));
    const QStringList recentPaths = ApplicationStateRepository().recentProjectPaths();
    if (recentPaths.isEmpty()) recentProjects->setEnabled(false);
    for (const QString& path : recentPaths) {
        recentProjects->addAction(path, this, [this, path]() {
            openProjectPath(path);
        });
    }

    auto* saveProjectAction = fileMenu->addAction(tr("&Save Project"));
    connect(saveProjectAction, &QAction::triggered, this, [this]() {
        saveCurrentProject(false);
    });
    auto* saveProjectAsAction = fileMenu->addAction(tr("Save Project &As..."));
    connect(saveProjectAsAction, &QAction::triggered, this, [this]() {
        saveCurrentProject(true);
    });

    auto* newWindowAction = fileMenu->addAction(tr("New &Window"));
    connect(newWindowAction, &QAction::triggered, this, [this]() {
        const QString addedView = project_->addView();
        if (!addedView.isEmpty()) showProjectWindow(project_, addedView);
    });

    fileMenu->addSeparator();

    auto* openParAction = fileMenu->addAction(tr("Open .&par file..."));
    connect(openParAction, &QAction::triggered, this, [this]() {
        ApplicationStateRepository state;
        QString path = QFileDialog::getOpenFileName(
            this, tr("Open Parameter File"),
            state.lastDirectory(PersistentDialogDirectory::Parameters),
            tr("Parameter Files (*.par);;All Files (*)"));
        if (!path.isEmpty() && paramEditor_) {
            state.setLastDirectory(
                PersistentDialogDirectory::Parameters,
                QFileInfo(path).absolutePath());
            paramEditor_->loadFromFile(path);
            project_->setParFilePath(path);
            // Update layer tree and reconnect params to scene
            auto* params = paramEditor_->parameterSet();
            gridViewer_->setParameterSet(params, QFileInfo(path).fileName());
            simRunner_->setParameterSet(params);
            simRunner_->setInputPaths(project_->parFilePath(), project_->bathymetryPath());
            if (project_->gridDataset()->isLoaded())
                gridViewer_->scene()->rebuildRaster();
        }
    });

    auto* saveParAction = fileMenu->addAction(tr("Sa&ve .par file..."));
    connect(saveParAction, &QAction::triggered, this, [this]() {
        QString path = QFileDialog::getSaveFileName(
            this, tr("Save Parameter File"), QString(),
            tr("Parameter Files (*.par);;All Files (*)"));
        if (!path.isEmpty() && paramEditor_) {
            paramEditor_->saveToFile(path);
            project_->setParFilePath(path);
            simRunner_->setInputPaths(project_->parFilePath(), project_->bathymetryPath());
        }
    });

    fileMenu->addSeparator();

    auto* openBathAction = fileMenu->addAction(tr("Open &Bathymetry..."));
    connect(openBathAction, &QAction::triggered, this, [this]() {
        ApplicationStateRepository state;
        QString path = QFileDialog::getOpenFileName(
            this, tr("Open Bathymetry"),
            state.lastDirectory(PersistentDialogDirectory::Bathymetry),
            tr("Grid Files (*.asc *.z);;ASC Files (*.asc);;Z Files (*.z);;All Files (*)"));
        if (!path.isEmpty()) {
            state.setLastDirectory(
                PersistentDialogDirectory::Bathymetry,
                QFileInfo(path).absolutePath());
            loadBathymetry(path);
        }
    });

    fileMenu->addSeparator();

    auto* exitAction = fileMenu->addAction(tr("E&xit"));
    connect(exitAction, &QAction::triggered, this, &QMainWindow::close);

    auto* helpMenu = menuBar()->addMenu(tr("&Help"));
    auto* openRunDataAction = helpMenu->addAction(tr("Open Run Data Directory"));
    connect(openRunDataAction, &QAction::triggered, this, []() {
        const QString path = ApplicationStoragePaths::standard().durableRoot;
        if (!path.isEmpty()) {
            QDir().mkpath(path);
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        }
    });
    auto* diagnosticAction = helpMenu->addAction(tr("Export Diagnostic Bundle..."));
    connect(diagnosticAction, &QAction::triggered, this, [this]() {
        const QString defaultName = QStringLiteral("TsunamiSimUI-diagnostics-%1.json")
            .arg(QDateTime::currentDateTimeUtc().toString(
                QStringLiteral("yyyyMMdd-HHmmss")));
        const QString defaultPath = QDir(
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
            .filePath(defaultName);
        const QString destination = QFileDialog::getSaveFileName(
            this, tr("Export Diagnostic Bundle"), defaultPath,
            tr("Diagnostic JSON (*.json)"));
        if (destination.isEmpty()) return;
        QString error;
        const QString dataRoot = ApplicationStoragePaths::standard().durableRoot;
        if (!DiagnosticBundle::write(
                dataRoot, QFileInfo(destination).absoluteFilePath(),
                QCoreApplication::applicationVersion(), &error)) {
            QMessageBox::warning(
                this, tr("Diagnostic Export Failed"), error);
            return;
        }
        statusBar()->showMessage(
            tr("Diagnostic bundle exported: %1").arg(destination), 10000);
    });
    auto* aboutAction = helpMenu->addAction(tr("About TsunamiSimUI"));
    connect(aboutAction, &QAction::triggered, this, [this]() {
        QMessageBox::about(
            this, tr("About TsunamiSimUI"),
            tr("TsunamiSimUI %1\nQt %2\n\n"
               "The UI uses versioned RunRequest, terminal RunManifest and "
               "ResultIndex contracts. Viewer-only startup does not require a solver.")
                .arg(QCoreApplication::applicationVersion(),
                     QString::fromLatin1(qVersion())));
    });
}

QDockWidget* MainWindow::makeDock(const QString& title, const QString& objectName,
                                  QWidget* content)
{
    auto* dock = new QDockWidget(title, this);
    dock->setObjectName(objectName);   // required for saveState/restoreState
    dock->setWidget(content);          // re-parents content into the dock
    dock->setFeatures(QDockWidget::DockWidgetMovable
                      | QDockWidget::DockWidgetFloatable
                      | QDockWidget::DockWidgetClosable);
    return dock;
}

void MainWindow::setupDocks()
{
    paramEditor_ = new ParameterEditorWidget(project_->parameterSet(), this);
    gridViewer_  = new GridViewerWidget(this);
    simRunner_   = new SimulationRunnerWidget(this);

    // The map canvas is the central working area; everything else is a dock.
    setCentralWidget(gridViewer_);

    layersDock_     = makeDock(tr("Layers"), "layersDock",
                               gridViewer_->layerTreeWidget());
    parametersDock_ = makeDock(tr("Parameters"), "parametersDock", paramEditor_);
    profileDock_    = makeDock(tr("Profile"), "profileDock",
                               gridViewer_->profileTool());
    coastDock_      = makeDock(tr("Coast Histogram"), "coastDock",
                               gridViewer_->coastTool());
    timelineDock_   = makeDock(tr("Timeline"), "timelineDock",
                               gridViewer_->animationPlayer());
    simulationDock_ = makeDock(tr("Simulation Console"), "simulationDock",
                               simRunner_);

    addDockWidget(Qt::LeftDockWidgetArea, layersDock_);
    addDockWidget(Qt::RightDockWidgetArea, parametersDock_);
    addDockWidget(Qt::RightDockWidgetArea, profileDock_);
    addDockWidget(Qt::RightDockWidgetArea, coastDock_);
    addDockWidget(Qt::BottomDockWidgetArea, timelineDock_);
    addDockWidget(Qt::BottomDockWidgetArea, simulationDock_);

    // Side docks keep full height; the bottom row serves the central map.
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
}

void MainWindow::setupViewMenu()
{
    viewMenu_ = menuBar()->addMenu(tr("&View"));

    auto* panels = viewMenu_->addMenu(tr("&Panels"));
    for (QDockWidget* dock : {layersDock_, parametersDock_, profileDock_,
                              coastDock_, timelineDock_, simulationDock_}) {
        panels->addAction(dock->toggleViewAction());
    }

    viewMenu_->addSeparator();
    auto* resetAction = viewMenu_->addAction(tr("&Reset Layout"));
    connect(resetAction, &QAction::triggered, this, [this]() {
        for (QDockWidget* dock : {layersDock_, parametersDock_, profileDock_,
                                  coastDock_, timelineDock_, simulationDock_}) {
            dock->setFloating(false);
            dock->show();
        }
        addDockWidget(Qt::LeftDockWidgetArea, layersDock_);
        addDockWidget(Qt::RightDockWidgetArea, parametersDock_);
        addDockWidget(Qt::RightDockWidgetArea, profileDock_);
        addDockWidget(Qt::RightDockWidgetArea, coastDock_);
        addDockWidget(Qt::BottomDockWidgetArea, timelineDock_);
        addDockWidget(Qt::BottomDockWidgetArea, simulationDock_);
        setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
        setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
        applyDefaultLayout();
    });
}

void MainWindow::applyDefaultLayout()
{
    // Right column: Parameters / Profile / Coast tabbed, Parameters in front.
    tabifyDockWidget(parametersDock_, profileDock_);
    tabifyDockWidget(profileDock_, coastDock_);
    parametersDock_->raise();

    // Bottom row: Timeline / Simulation Console tabbed, Timeline in front.
    tabifyDockWidget(timelineDock_, simulationDock_);
    timelineDock_->raise();

    resizeDocks({layersDock_, parametersDock_}, {240, 480}, Qt::Horizontal);
    resizeDocks({timelineDock_}, {130}, Qt::Vertical);
}

void MainWindow::saveLayout()
{
    ApplicationStateRepository().setMainWindowLayout(
        saveGeometry(), saveState(kLayoutVersion));
}

void MainWindow::captureDocumentView()
{
    if (!project_ || viewId_.isEmpty() || !gridViewer_) return;
    const QPointF center = gridViewer_->viewCenter();
    WorkspaceCameraState camera;
    if (const WorkspaceViewState* current = project_->view(viewId_)) {
        camera = current->camera;
    }
    camera.centerX = center.x();
    camera.centerY = center.y();
    camera.zoom = gridViewer_->viewZoom();
    QString error;
    if (!project_->setViewLayout(
            viewId_, saveGeometry(), saveState(kLayoutVersion), camera, &error)) {
        qWarning("Cannot persist document view: %s", qPrintable(error));
    }
}

void MainWindow::applyDocumentView()
{
    const WorkspaceViewState* view = project_ ? project_->view(viewId_) : nullptr;
    if (!view) return;
    if (!view->geometry.isEmpty()) restoreGeometry(view->geometry);
    else restoreLayout();
    if (!view->windowState.isEmpty()) restoreState(view->windowState, kLayoutVersion);
    if (gridViewer_) {
        gridViewer_->restoreView(
            QPointF(view->camera.centerX, view->camera.centerY), view->camera.zoom);
    }
    applyLayerPresentation();
    setWindowTitle(QStringLiteral("%1 — %2%3")
        .arg(project_->name(), view->name,
             project_->isDirty() ? QStringLiteral(" *") : QString()));
}

void MainWindow::applyLayerPresentation()
{
    if (!project_ || !gridViewer_ || !gridViewer_->scene()) return;
    const WorkspaceViewState* view = project_->view(viewId_);
    if (!view) return;
    QVector<WorkspaceRasterLayerPresentation> rasterLayers;
    QStringList layerErrors;
    bool hasBathymetryLayer = false;
    for (int index = 0; index < view->layers.size(); ++index) {
        const WorkspaceLayerState& state = view->layers.at(index);
        const WorkspaceLayerData* layer = project_->document().layer(state.layerId);
        if (!layer) continue;
        const double z = 1.0 + 10.0 * static_cast<double>(index);
        if (layer->kind == WorkspaceLayerKind::Bathymetry) {
            hasBathymetryLayer = true;
            gridViewer_->scene()->setBathymetryPresentation(
                state.visible, state.opacity, z);
        } else if (layer->kind == WorkspaceLayerKind::ResultField ||
                   layer->kind == WorkspaceLayerKind::TimeFrame) {
            // Hidden sources remain lazy. Once visible, package admission and
            // frame storage are shared by Project across all of its windows.
            if (!state.visible) continue;
            QString sourceError;
            ResultDataset* dataset = project_->resultDatasetForPath(
                layer->sourcePath, &sourceError);
            if (!dataset) {
                layerErrors.push_back(QStringLiteral("%1: %2")
                    .arg(layer->name, sourceError));
                continue;
            }
            const std::shared_ptr<FrameData> frame = dataset->frame(layer->datasetId);
            if (!frame) {
                layerErrors.push_back(
                    QStringLiteral("%1: dataset '%2' is not available (indexed: %3)")
                        .arg(layer->name, layer->datasetId,
                             dataset->datasetIds().join(QStringLiteral(", "))));
                continue;
            }
            WorkspaceRasterLayerPresentation presentation;
            presentation.id = layer->id;
            presentation.frame = frame;
            presentation.opacity = state.opacity;
            presentation.palette = state.palette;
            presentation.rangeMinimum = state.rangeMinimum;
            presentation.rangeMaximum = state.rangeMaximum;
            presentation.blendMode = state.blendMode;
            presentation.zValue = z;
            rasterLayers.push_back(std::move(presentation));
        }
    }
    if (!hasBathymetryLayer) {
        gridViewer_->scene()->setBathymetryPresentation(false, 1.0, 1.0);
    }
    QString rendererError;
    if (!gridViewer_->scene()->setWorkspaceRasterLayers(
            rasterLayers, &rendererError)) {
        // Never leave a stale accepted stack visible after a new stack fails
        // validation: an empty workspace renderer is the fail-closed state.
        gridViewer_->scene()->setWorkspaceRasterLayers({});
        layerErrors.push_back(rendererError);
    }
    if (!layerErrors.isEmpty()) {
        const QString message = tr("Some workspace layers were not rendered: %1")
            .arg(layerErrors.join(QStringLiteral("; ")));
        qWarning("%s", qPrintable(message));
        statusBar()->showMessage(message, 15000);
    }
}

bool MainWindow::saveCurrentProject(const bool saveAs)
{
    captureDocumentView();
    QString path = project_->projectFilePath();
    if (saveAs || path.isEmpty()) {
        path = QFileDialog::getSaveFileName(
            this, tr("Save Project"), path,
            tr("Tsunami Project (*.tsunamiproj);;All Files (*)"));
        if (path.isEmpty()) return false;
    }
    QString error;
    if (!project_->saveProject(path, &error)) {
        QMessageBox::warning(
            this, tr("Save Project Failed"),
            tr("Could not save %1:\n%2").arg(path, error));
        return false;
    }
    ApplicationStateRepository().recordRecentProjectPath(path);
    return true;
}

bool MainWindow::openProjectPath(const QString& path)
{
    auto candidate = QSharedPointer<Project>::create();
    QString error;
    if (!candidate->loadProject(path, &error)) {
        QMessageBox::warning(this, tr("Error"),
            tr("Failed to load project: %1\n%2").arg(path, error));
        return false;
    }
    ApplicationStateRepository().recordRecentProjectPath(path);
    showProjectWindow(candidate, candidate->views().front().id);
    return true;
}

void MainWindow::showProjectWindow(const QSharedPointer<Project>& project,
                                   const QString& viewId)
{
    auto* window = new MainWindow(project, viewId);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
}

void MainWindow::restoreLayout()
{
    ApplicationStateRepository stateRepository;
    const QByteArray geom = stateRepository.mainWindowGeometry();
    const QByteArray state = stateRepository.mainWindowState();
    if (!geom.isEmpty())
        restoreGeometry(geom);
    if (!state.isEmpty())
        restoreState(state, kLayoutVersion);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    captureDocumentView();
    if (project_ && project_->openViewWindowCount() == 1 && project_->isDirty()) {
        const QMessageBox::StandardButton choice = QMessageBox::warning(
            this, tr("Unsaved Project"),
            tr("Save changes to %1 before closing the last window?")
                .arg(project_->name()),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Save);
        if (choice == QMessageBox::Cancel ||
            (choice == QMessageBox::Save && !saveCurrentProject(false))) {
            event->ignore();
            return;
        }
    }
    saveLayout();
    event->accept();
}

void MainWindow::connectModules()
{
    disconnect(simRunner_, &SimulationRunnerWidget::simulationFinished,
               this, &MainWindow::onSimulationFinished);

    auto* params = paramEditor_->parameterSet();
    gridViewer_->setParameterSet(params); // no filename = no tree item yet
    simRunner_->setParameterSet(params);
    simRunner_->setInputPaths(project_->parFilePath(), project_->bathymetryPath());

    gridViewer_->setGridDataset(project_->gridDataset()); // no filename = no tree item yet
    gridViewer_->setResultDataset(project_->resultDataset());
    gridViewer_->setTileProvider(tileProvider_);
    gridViewer_->bindWorkspace(project_.data(), viewId_);

    connect(simRunner_, &SimulationRunnerWidget::simulationFinished,
            this, &MainWindow::onSimulationFinished);

    connect(params, &ParameterSet::parameterChanged, this, [this]() {
        if (project_->gridDataset()->isLoaded())
            gridViewer_->scene()->rebuildRaster();
    }, static_cast<Qt::ConnectionType>(Qt::AutoConnection | Qt::UniqueConnection));
}

void MainWindow::loadBathymetry(const QString& path)
{
    project_->beginSharedDataChange();
    auto* grid = project_->gridDataset();
    bool isASC = path.endsWith(".asc", Qt::CaseInsensitive);

    auto* loader = new AsyncGridLoader(
        grid, path,
        isASC ? AsyncGridLoader::ASC : AsyncGridLoader::Z,
        this);

    statusBar()->showMessage(tr("Loading bathymetry: %1...").arg(path));

    const QSharedPointer<Project> currentProject = project_;
    connect(loader, &AsyncGridLoader::loadFinished, this,
            [this, loader, path, currentProject](bool ok) {
        loader->deleteLater();
        if (project_ != currentProject) return;

        if (ok) {
            project_->setBathymetryPath(path);
            simRunner_->setInputPaths(project_->parFilePath(), project_->bathymetryPath());
            project_->finishSharedDataChange();
            statusBar()->showMessage(tr("Loaded: %1 (%2x%3)")
                .arg(path)
                .arg(project_->gridDataset()->rows())
                .arg(project_->gridDataset()->cols()));
        } else {
            project_->finishSharedDataChange();
            statusBar()->showMessage(tr("Failed to load: %1").arg(path));
            QMessageBox::warning(this, tr("Error"),
                                 tr("Failed to load bathymetry file: %1").arg(path));
        }
    });

    loader->start();
}

void MainWindow::onSimulationFinished(bool success, const QString& outputDir,
                                      const QString& runId)
{
    if (success) {
        auto reply = QMessageBox::question(
            this, tr("Simulation Finished"),
            tr("Simulation completed successfully.\nLoad results from %1?").arg(outputDir));

        if (reply == QMessageBox::Yes) {
            project_->beginSharedDataChange();
            QString loadError;
            if (!project_->resultDataset()->loadRunPackage(
                    outputDir, runId, &loadError)) {
                project_->finishSharedDataChange();
                QMessageBox::warning(
                    this, tr("Rejected result package"), loadError);
                statusBar()->showMessage(
                    tr("Result package rejected: %1").arg(loadError));
                return;
            }
            project_->setResultDirectory(outputDir);
            QString layerError;
            if (project_->addResultPackageLayers(
                    runId, outputDir, &layerError).isEmpty()) {
                project_->finishSharedDataChange();
                QMessageBox::warning(
                    this, tr("Result Layer Error"), layerError);
                statusBar()->showMessage(
                    tr("Result fields could not be added: %1").arg(layerError));
                return;
            }
            project_->finishSharedDataChange();
            timelineDock_->show();   // un-hide if the user had closed it
            timelineDock_->raise();
        }
    }
}
