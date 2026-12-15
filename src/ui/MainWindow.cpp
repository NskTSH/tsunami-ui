#include "MainWindow.h"
#include "ParameterEditorWidget.h"
#include "GridViewerWidget.h"
#include "GridScene.h"
#include "SimulationRunnerWidget.h"
#include "ProfileTool.h"
#include "CoastHistogramTool.h"
#include "MarigramTool.h"
#include "AnimationPlayer.h"
#include "GaugePanel.h"
#include "ScenarioEditor.h"
#include "ScenarioAuthoringCoordinator.h"
#include "model/NativeFilePath.h"
#include "model/ProjectRasterRuntime.h"
#include "model/QtThreadRetirementGroup.h"
#include "AnalysisPanel.h"
#include "AnalysisExport.h"
#include "DomainBuilderWidget.h"
#include "BuildingEditor.h"
#include "WorkspaceMapTools.h"
#include "BuildingMapController.h"
#include "BuildingMapTools.h"
#include "DataSourceInspector.h"
#include "DomainMapController.h"
#include "GradientEditor.h"
#include "LayerListWidget.h"
#include "ObjectTreeWidget.h"
#include "HybridOverlay.h"
#include "ProjectStorageDialog.h"
#include "assistant/AssistantDock.h"
#include "assistant/WorkspaceAssistantHost.h"
#include "model/GaugeSeries.h"
#include "model/Project.h"
#include "model/ProjectNode.h"
#include "model/ParameterSet.h"
#include "model/GridDataset.h"
#include "model/ResultDataset.h"
#include "model/DiagnosticBundle.h"
#include "model/ApplicationStateRepository.h"
#include "model/CanonicalScenarioCapture.h"
#include "model/InstalledToolchainDiscovery.h"
#include "model/SolverRunStore.h"
#include "geo/TileProvider.h"
#include <QToolBar>
#include "io/AsyncGridLoader.h"
#include "io/AsyncProjectStorage.h"
#include "io/Hdf5Raster.h"

#include <QDockWidget>
#include <QActionGroup>
#include <QCryptographicHash>
#include <QSaveFile>
#include <QScrollArea>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QSplitter>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QMenu>
#include <QMenuBar>
#include <QFileDialog>
#include <QStatusBar>
#include <QLabel>
#include <QMessageBox>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QStandardPaths>
#include <QUrl>
#include <QPushButton>
#include <QProgressBar>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QTimer>
#include <QLocale>
#include <utility>
#include "LayerPropertiesWidget.h"
#include <QDropEvent>
#include <QGraphicsView>
#include <QTabBar>
#include "model/ProjectNode.h"
#include <QTabWidget>
#include <QEventLoop>
#include <QProgressDialog>
#include <QElapsedTimer>
#include <QThread>
#include <QRegularExpression>

#include <atomic>
#include <memory>
#include <limits>
#include <stdexcept>

namespace {
bool RunProjectStorage(AsyncProjectStorage& worker, const QString& title, QWidget* parent)
{
    QProgressDialog progress(title, QObject::tr("Cancel"), 0, 0, parent);
    progress.setObjectName(QStringLiteral("projectStorageProgress"));
    progress.setWindowModality(Qt::ApplicationModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    QEventLoop loop;
    QObject::connect(&worker, &QThread::finished, &loop, &QEventLoop::quit);
    const auto cancelConnection = QObject::connect(&progress, &QProgressDialog::canceled,
        &worker, &AsyncProjectStorage::cancel);
    QObject::connect(&worker, &AsyncProjectStorage::storageProgress, &progress,
        [&progress, title](quint64 done, quint64 total, quint64 filesDone, quint64 filesTotal) {
            progress.setRange(0, total == 0 ? 0 : 1000);
            if (total) progress.setValue(static_cast<int>(std::min(1000.0,
                1000.0 * static_cast<double>(done) / static_cast<double>(total))));
            QString detail;
            if (filesTotal) detail = QObject::tr("\nFiles: %1 / %2").arg(filesDone).arg(filesTotal);
            if (total) detail += QObject::tr("\nData: %1 / %2 MiB")
                .arg(static_cast<double>(done) / (1024.0 * 1024.0), 0, 'f', 1)
                .arg(static_cast<double>(total) / (1024.0 * 1024.0), 0, 'f', 1);
            progress.setLabelText(title + detail);
        });
    progress.show();
    worker.start();
    if (worker.isRunning()) loop.exec();
    worker.wait();
    QObject::disconnect(cancelConnection);
    progress.close();
    return worker.succeeded();
}

// A map window's name as shown: names the program gave ("View 2", "Map 2")
// in the language of the window, the user's own names as they are.
QString MapTitle(const QString& name)
{
    static const QRegularExpression automatic(QStringLiteral("^(?:View|Map) (\\d+)$"));
    const QRegularExpressionMatch match = automatic.match(name);
    return match.hasMatch() ? MainWindow::tr("Map %1").arg(match.captured(1)) : name;
}

QByteArray PresentationKey(const WorkspaceViewState& view)
{
    QJsonArray layers;
    for (const auto& layer : view.layers) {
        layers.append(QJsonObject{{"id", layer.layerId}, {"visible", layer.visible},
            {"opacity", layer.opacity}, {"palette", layer.palette}, {"blend", layer.blendMode},
            {"minimum", layer.rangeMinimum ? QJsonValue(*layer.rangeMinimum) : QJsonValue()},
            {"maximum", layer.rangeMaximum ? QJsonValue(*layer.rangeMaximum) : QJsonValue()},
            {"style", layer.style}});
    }
    return QJsonDocument(QJsonObject{{"layers", layers},
        {"selected_layer", view.resultSelection.layerId},
        {"selected_dataset", view.resultSelection.datasetId}}).toJson(QJsonDocument::Compact);
}
}

// Bump when the dock set / object names change so restoreState() rejects
// incompatible saved layouts instead of restoring them wrongly.
static constexpr int kLayoutVersion = 6;

MainWindow::MainWindow(QSharedPointer<Project> project, const QString& viewId,
                       QWidget* parent, ApplicationRetirementCoordinator* retirement)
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
    setWindowTitle(tr("Tsunami Simulator UI"));
    resize(1400, 900);
    setDockNestingEnabled(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks
                   | QMainWindow::AllowTabbedDocks | QMainWindow::GroupedDragging);

    bool countedView=false;
    auto failedConstruction=qScopeGuard([this,&countedView] {
        if(countedView && project_)project_->unregisterViewWindow();
        if(retirement_ && retirementView_.isValid())retirement_->abandonView(retirementView_);
    });
    retirement_ = retirement;
    scenarioAuthoring_ = ScenarioAuthoringCoordinator::forProject(project_.data());
    if (retirement_) {
        QString error;
        ProjectRasterRuntime::Attachment sourceAttachment;
        QSharedPointer<QtThreadRetirementGroup> io;
        if (!ProjectRasterRuntime::attach(*retirement_,project_.staticCast<QObject>(),sourceAttachment,&error))
            throw std::runtime_error(error.toStdString());
        retirementProject_=sourceAttachment.project;retirementView_=sourceAttachment.view;
        if (!QtThreadRetirementGroup::attach(*retirement_,sourceAttachment.project,io,&error) ||
            !project_->installRuntimeOwners(sourceAttachment.runtime,io,&error) ||
            !scenarioAuthoring_->attachRetirement(retirement_,sourceAttachment.project,&error)) {
            throw std::runtime_error(error.toStdString());
        }
        connect(retirement_,&ApplicationRetirementCoordinator::closeReady,this,
            [this](const RetirementViewToken& token,quint64 generation) {
                if (!(token == retirementView_) || !closeDecisionsCommitted_ || generation != closeSettlementGeneration_) return;
                QTimer::singleShot(0,this,&MainWindow::close);
            });
    }
    project_->registerViewWindow(); countedView=true;
    setupDocks();      // creates panels + docks, map = central widget
    setupMenuBar();    // File menu
    setupViewMenu();   // View > Panels (toggle) + Reset Layout
    setupWorkflowNavigation();
    setupWindowMenu();
    // Help is the last menu.
    for (QAction* action : menuBar()->actions()) {
        if (action->menu() && action->menu()->objectName() == QStringLiteral("helpMenu")) {
            menuBar()->removeAction(action);
            menuBar()->addAction(action);
            break;
        }
    }
    connectModules();
    loadingLabel_ = new QLabel(this);
    loadingProgress_ = new QProgressBar(this);
    loadingProgress_->setMaximumWidth(160);
    cancelLoadingButton_ = new QPushButton(tr("Cancel loading"), this);
    cancelLoadingButton_->setObjectName(QStringLiteral("cancelDataLoadingButton"));
    for (QWidget* widget : QList<QWidget*>{loadingLabel_, loadingProgress_, cancelLoadingButton_}) {
        statusBar()->addPermanentWidget(widget);
        widget->hide();
    }
    connect(cancelLoadingButton_, &QPushButton::clicked, this, [this]() {
        if (gridLoader_) gridLoader_->cancel();
        if (!loadingFrameId_.isEmpty()) project_->cancelResultFrame(loadingPackage_, loadingFrameId_);
        else if (!loadingPackage_.isEmpty()) project_->cancelResultPackage(loadingPackage_);
    });
    connect(project_.data(), &Project::resultPackageProgress, this,
            [this](const QString& path, const QString& phase, quint64 done, quint64 total,
                   quint64, quint64) {
        loadingPackage_ = path;
        loadingFrameId_.clear();
        loadingLabel_->setText(tr("%1: %2").arg(QFileInfo(path).fileName(), phase));
        loadingProgress_->setRange(0, total == 0 ? 0 : 1000);
        if (total != 0) loadingProgress_->setValue(static_cast<int>(
            std::min(1000.0, static_cast<double>(done) / static_cast<double>(total) * 1000.0)));
        loadingLabel_->show(); loadingProgress_->show(); cancelLoadingButton_->show();
    });
    connect(project_.data(), &Project::resultPackageFinished, this,
            [this](const QString& path, bool success, const QString& error) {
        if (loadingPackage_ == path) {
            loadingPackage_.clear();
            loadingLabel_->hide(); loadingProgress_->hide(); cancelLoadingButton_->hide();
        }
        if (success) {
            const QString key = QFileInfo(path).absoluteFilePath();
            if (packageTargetViews_.contains(key)) {
                // Selected in the map window it was opened from (if it is still there).
                QString targetView = packageTargetViews_.take(key);
                if (targetView.isEmpty()) targetView = viewId_;
                GridViewerWidget* target = targetView == viewId_ ? gridViewer_ : nullptr;
                for (const MapWindow& map : extraMaps_)
                    if (map.viewId == targetView && map.viewer) target = map.viewer;
                if (!target || !project_->view(targetView)) {
                    // The map it was opened from was deleted meanwhile: the other maps
                    // keep what they show; the package waits in the object tree.
                    statusBar()->showMessage(tr("The map the results were opened for is closed; "
                                                "they are in the object tree, drag them onto a map."), 15000);
                    return;
                }
                QString selected;
                const auto* view = project_->view(targetView);
                for (const auto& layer : project_->layers()) {
                    if (QFileInfo(layer.sourcePath).absoluteFilePath() != QFileInfo(path).absoluteFilePath()) continue;
                    if (layer.kind != WorkspaceLayerKind::ResultField && layer.kind != WorkspaceLayerKind::TimeFrame) continue;
                    if (selected.isEmpty()) selected = layer.id;
                    if (view && std::any_of(view->layers.cbegin(), view->layers.cend(),
                            [&layer](const WorkspaceLayerState& state) {
                                return state.layerId == layer.id && state.visible;
                            })) {
                        selected = layer.id;
                        break;
                    }
                }
                if (!selected.isEmpty()) target->selectWorkspaceResult(selected);
            }
        } else {
            packageTargetViews_.remove(QFileInfo(path).absoluteFilePath());
            statusBar()->showMessage(tr("Result loading stopped: %1").arg(error), 15000);
        }
    });
    connect(project_.data(), &Project::resultPackagePublished, this,
            [this](const QString& path) { applyResultPublication(path, true); });
    connect(gridViewer_, &GridViewerWidget::resultPackageOpenRequested,
            this, [this](const QString& path, const QString& id) { openResultPackage(path, id); });
    connect(project_.data(), &Project::resultFrameFinished, this,
            [this](const QString& path, const QString& id, bool, const QString&) {
        if (loadingPackage_ == path && loadingFrameId_ == id) {
            loadingPackage_.clear(); loadingFrameId_.clear();
            loadingLabel_->hide(); loadingProgress_->hide(); cancelLoadingButton_->hide();
        }
        applyResultPublication(path, false);
    });
    connect(project_.data(), &Project::resultFrameProgress, this,
            [this](const QString& path, const QString& id, const QString& phase,
                   quint64 done, quint64 total) {
        loadingPackage_ = path; loadingFrameId_ = id;
        loadingLabel_->setText(tr("%1: %2").arg(id, phase));
        loadingProgress_->setRange(0, total == 0 ? 0 : 1000);
        if (total != 0) loadingProgress_->setValue(static_cast<int>(
            std::min(1000.0, static_cast<double>(done) / static_cast<double>(total) * 1000.0)));
        loadingLabel_->show(); loadingProgress_->show(); cancelLoadingButton_->show();
    });

    connect(project_.data(), &Project::aboutToSave,
            this, &MainWindow::captureDocumentView,
            Qt::DirectConnection);
    connect(project_.data(), &Project::prepareProjectSave, this, [this](bool* allowed) {
        QString error;
        if (allowed && *allowed && !scenarioSettledForClose_ && !settleAuthoring(true,&error)) {
            *allowed=false; statusBar()->showMessage(error,20000);
        }
    },Qt::DirectConnection);
    connect(project_.data(), &Project::layersChanged,
            this, &MainWindow::applyLayerPresentation);
    connect(gridViewer_, &GridViewerWidget::workspacePresentationRequested,
            this, [this] { applyViewPresentation(viewId_); });
    connect(gridViewer_->animationPlayer(), &AnimationPlayer::playbackSettingsChanged,
            this, &MainWindow::capturePlaybackSettings);
    connect(project_.data(), &Project::viewChanged, this,
            [this](const QString& changedView) {
                // Another map window of this project: redraw it when its layers
                // changed, follow its camera (synchronized views move together).
                for (const MapWindow& map : extraMaps_) {
                    if (map.viewId != changedView) continue;
                    const auto* view = project_->view(changedView);
                    if (!view || !map.viewer) return;
                    const QPointF center = map.viewer->viewCenter();
                    if (std::abs(center.x() - view->camera.centerX) > 1e-6 || std::abs(center.y() - view->camera.centerY) > 1e-6 ||
                        std::abs(map.viewer->viewZoom() - view->camera.zoom) > 1e-9 * std::max(1.0, view->camera.zoom))
                        map.viewer->restoreView({view->camera.centerX, view->camera.centerY}, view->camera.zoom);
                    map.viewer->mapTools()->setProfilePolyline(view->profilePolyline);
                    if (analysisPanel_->viewId() == changedView) analysisPanel_->setProfilePolyline(view->profilePolyline);
                    if (PresentationKey(*view) != map.presentationKey) applyViewPresentation(changedView);
                    return;
                }
                if (changedView != viewId_) return;
                restorePlaybackSettings();
                if (const auto* view = project_->view(viewId_)) {
                    const QSignalBlocker blocker(synchronizeViewAction_);
                    synchronizeViewAction_->setChecked(view->camera.synchronized);
                    gridViewer_->restoreView(
                        {view->camera.centerX, view->camera.centerY}, view->camera.zoom);
                    gridViewer_->mapTools()->setProfilePolyline(view->profilePolyline);
                    if (analysisPanel_->viewId() == viewId_) analysisPanel_->setProfilePolyline(view->profilePolyline);
                }
                const auto* view = project_->view(viewId_);
                if (view && PresentationKey(*view) != presentationKey_) applyViewPresentation(changedView);
            });
    connect(project_.data(), &Project::projectChanged, this, [this]() {
        const WorkspaceViewState* view = project_->view(viewId_);
        setWindowTitle(QStringLiteral("%1 — %2%3")
            .arg(ProjectNode::DisplayProjectName(project_->name(), project_->name() == QLatin1String("Untitled")),
                 view ? MapTitle(view->name) : viewId_,
                 project_->isDirty() ? QStringLiteral(" *") : QString()));
        updateProjectInputState();
    });
    // A scenario accepted into the project can be launched from now on.
    connect(project_.data(), &Project::scenarioAuthoringCommitted, this, [this] { updateProjectInputState(); });
    connect(project_.data(), &Project::sharedDataAboutToChange,
            this, [this]() {
                gridViewer_->cancelBackgroundWork();
                for (const MapWindow& map : extraMaps_) if (map.viewer) map.viewer->cancelBackgroundWork();
            });
    connect(project_.data(), &Project::sharedDataChanged, this, [this]() {
        updateModelPreparationState();
        paramEditor_->setGridDataset(project_->gridDataset());
        updateProjectInputState();
        applyViewPresentation({}, true);
    });

    applyDefaultLayout();
    applyDocumentView();

    statusBar()->showMessage(tr("Ready"));
    updateProjectInputState();
    failedConstruction.dismiss();
}

MainWindow::~MainWindow()
{
    if (retirement_ && retirementView_.isValid()) retirement_->abandonView(retirementView_);
    delete domainMapController_;
    domainMapController_ = nullptr;
    delete buildingMapController_;
    buildingMapController_ = nullptr;
    if (gridLoader_) {
        gridLoader_->cancel();
        const auto io = project_ ? project_->ioRetirementGroup() : QSharedPointer<QtThreadRetirementGroup>{};
        if (io && io->owns(gridLoader_)) io->releaseAfterExit(gridLoader_);
        else gridLoader_->wait(); // preserve standalone/unregistered safety fallback
        if (project_ && project_->isCurrentGridLoad(gridLoaderGeneration_)) project_->finishSharedDataChange();
    }
    delete dataSourceInspector_;
    dataSourceInspector_ = nullptr;
    // project_ is constructed before the map widget, so QObject tears it down
    // first -- taking the ResultDataset with it while a region scan may still be
    // reading frames. This body runs before any child is destroyed.
    if (gridViewer_) {
        gridViewer_->cancelBackgroundWork();
    }
    for (const MapWindow& map : extraMaps_) if (map.viewer) map.viewer->cancelBackgroundWork();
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
    recentProjects->setObjectName(QStringLiteral("recentProjectsMenu"));
    // Read again whenever the File menu opens: a save in this window adds to it.
    const auto refreshRecent = [this, recentProjects] {
        recentProjects->clear();
        const QStringList recentPaths = ApplicationStateRepository().recentProjectPaths();
        recentProjects->setEnabled(!recentPaths.isEmpty());
        for (const QString& path : recentPaths)
            recentProjects->addAction(path, this, [this, path]() { openProjectPath(path); });
    };
    refreshRecent();
    connect(fileMenu, &QMenu::aboutToShow, this, refreshRecent);

    auto* saveProjectAction = fileMenu->addAction(tr("&Save Project"));
    connect(saveProjectAction, &QAction::triggered, this, [this]() {
        saveCurrentProject(false);
    });
    auto* saveProjectAsAction = fileMenu->addAction(tr("Save Project &As..."));
    connect(saveProjectAsAction, &QAction::triggered, this, [this]() {
        saveCurrentProject(true);
    });

    // Another map of this project inside this window (Window menu).
    auto* newWindowAction = fileMenu->addAction(tr("New Map &Window"));
    connect(newWindowAction, &QAction::triggered, this, [this]() { newMapWindow(); });
    auto* editMenu = menuBar()->addMenu(tr("&Edit"));
    auto* undoAction = editMenu->addAction(tr("Undo"));
    undoAction->setObjectName(QStringLiteral("workspaceUndoAction"));
    undoAction->setShortcut(QKeySequence::Undo);
    auto* redoAction = editMenu->addAction(tr("Redo"));
    redoAction->setObjectName(QStringLiteral("workspaceRedoAction"));
    redoAction->setShortcut(QKeySequence::Redo);
    connect(undoAction, &QAction::triggered, this, [this]() {
        QString error;
        if (settleAuthoring(true, &error)) project_->undo();
        else statusBar()->showMessage(error, 20000);
    });
    connect(redoAction, &QAction::triggered, this, [this]() {
        QString error;
        if (settleAuthoring(true, &error)) project_->redo();
        else statusBar()->showMessage(error, 20000);
    });
    auto updateHistory = [this, undoAction, redoAction]() {
        undoAction->setEnabled(project_->canUndo()); redoAction->setEnabled(project_->canRedo());
    };
    connect(project_.data(), &Project::historyChanged, this, updateHistory);
    // Undo/redo of New Map Window and Delete: the map windows follow the views.
    // Queued: a window being opened right now registers itself first.
    connect(project_.data(), &Project::historyChanged, this, [this] {
        if (mapWindowSyncQueued_) return;
        mapWindowSyncQueued_ = true;
        QTimer::singleShot(0, this, [this] {
            mapWindowSyncQueued_ = false;
            syncMapWindowsWithViews();
        });
    });
    updateHistory();

    fileMenu->addSeparator();

    openParAction_ = fileMenu->addAction(tr("Open .&par file..."));
    openParAction_->setObjectName(QStringLiteral("openParameterFileAction"));
    connect(openParAction_, &QAction::triggered, this, [this]() {
        ApplicationStateRepository state;
        QString path = QFileDialog::getOpenFileName(
            this, tr("Open Parameter File"),
            state.lastDirectory(PersistentDialogDirectory::Parameters),
            tr("Parameter Files (*.par);;All Files (*)"));
        path = WithoutUserLinks(path);
        if (!path.isEmpty() && paramEditor_) {
            QString error;
            if (!paramEditor_->loadFromFile(path, &error)) {
                QMessageBox::warning(this, tr("Open Parameter File Failed"),
                    tr("Could not load %1:\n%2").arg(path, error));
                return;
            }
            state.setLastDirectory(
                PersistentDialogDirectory::Parameters,
                QFileInfo(path).absolutePath());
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

    saveParAction_ = fileMenu->addAction(tr("Sa&ve .par file..."));
    saveParAction_->setObjectName(QStringLiteral("saveParameterFileAction"));
    connect(saveParAction_, &QAction::triggered, this, [this]() {
        QString path = QFileDialog::getSaveFileName(
            this, tr("Save Parameter File"), QString(),
            tr("Parameter Files (*.par);;All Files (*)"));
        if (!path.isEmpty() && paramEditor_) {
            QString error;
            if (!AnalysisExport::validateDestination(path, &error) || !paramEditor_->saveToFile(path, &error)) {
                QMessageBox::warning(this, tr("Save Parameter File Failed"),
                    tr("Could not save %1:\n%2").arg(path, error));
                return;
            }
            project_->setParFilePath(path);
            simRunner_->setInputPaths(project_->parFilePath(), project_->bathymetryPath());
        }
    });

    fileMenu->addSeparator();

    openBathAction_ = fileMenu->addAction(tr("Open &Bathymetry..."));
    openBathAction_->setObjectName(QStringLiteral("openBathymetryAction"));
    connect(openBathAction_, &QAction::triggered, this, [this]() {
        ApplicationStateRepository state;
        QString path = QFileDialog::getOpenFileName(
            this, tr("Open Bathymetry"),
            state.lastDirectory(PersistentDialogDirectory::Bathymetry),
            tr("Grid Files (*.asc *.z *.h5 *.hdf5);;HDF5 Raster (*.h5 *.hdf5);;ASC Files (*.asc);;Z Files (*.z);;All Files (*)"));
        if (!path.isEmpty()) {
            state.setLastDirectory(
                PersistentDialogDirectory::Bathymetry,
                QFileInfo(path).absolutePath());
            loadBathymetry(path);
        }
    });

    // A calculation's result package (run_manifest.json): its fields become layers.
    auto* openPackageAction = fileMenu->addAction(tr("Open &Result Package..."));
    openPackageAction->setObjectName(QStringLiteral("openResultPackageAction"));
    openPackageAction->setToolTip(tr("Add the result fields of a calculation folder (run_manifest.json) as layers"));
    connect(openPackageAction, &QAction::triggered, gridViewer_, &GridViewerWidget::openResultPackageDialog);
    // One text matrix outside any package: an unsaved preview in this window.
    auto* openResultFileAction = fileMenu->addAction(tr("Open Result File (Preview)..."));
    openResultFileAction->setObjectName(QStringLiteral("openResultFileAction"));
    openResultFileAction->setToolTip(tr("Show one result text matrix as a preview; it is not added to the project"));
    connect(openResultFileAction, &QAction::triggered, gridViewer_, &GridViewerWidget::openResultFileDialog);
    // Subdomains and mesh geometry of a calculation.
    auto* openHybridAction = fileMenu->addAction(tr("Open Computational Mesh..."));
    openHybridAction->setObjectName(QStringLiteral("openHybridOverlayAction"));
    connect(openHybridAction, &QAction::triggered, gridViewer_, &GridViewerWidget::openHybridOverlayDialog);

    auto* exportHdf5Action = fileMenu->addAction(tr("Export Bathymetry as HDF5..."));
    exportHdf5Action->setObjectName(QStringLiteral("exportBathymetryHdf5Action"));
    connect(exportHdf5Action, &QAction::triggered, this, [this]() {
        if (!project_->gridDataset()->isLoaded()) {
            statusBar()->showMessage(tr("Load a bathymetry grid before exporting HDF5."), 10000);
            return;
        }
        const QString path = QFileDialog::getSaveFileName(this, tr("Export Bathymetry as HDF5"),
            QString(), tr("HDF5 Raster (*.h5 *.hdf5)"));
        if (path.isEmpty()) return;
        QString error;
        bool cancelled = false;
        if (!exportBathymetryHdf5(path, &error, &cancelled) && !cancelled)
            QMessageBox::warning(this, tr("HDF5 Export Failed"), error);
    });

    auto* prepareDomainAction = fileMenu->addAction(tr("Prepare Domain and Runup..."));
    prepareDomainAction->setObjectName(QStringLiteral("prepareDomainAction"));
    connect(prepareDomainAction, &QAction::triggered, this, [this]() {
        objectTree_->selectModelObject(ObjectTreeWidget::ModelObject::Domain);
        showProperties(PropertiesPage::Domain);
    });

    auto* repairInputsAction = fileMenu->addAction(tr("Repair Project Inputs..."));
    repairInputsAction->setObjectName(QStringLiteral("repairProjectInputsAction"));
    connect(repairInputsAction, &QAction::triggered,
            this, &MainWindow::repairProjectInputs);
    projectInputStatusLabel_ = new QLabel(this);
    projectInputStatusLabel_->setObjectName(QStringLiteral("projectInputStatusLabel"));
    projectInputStatusLabel_->setTextInteractionFlags(Qt::LinksAccessibleByMouse |
                                                     Qt::LinksAccessibleByKeyboard);
    connect(projectInputStatusLabel_, &QLabel::linkActivated,
            this, [this](const QString&) { repairProjectInputs(); });
    statusBar()->addPermanentWidget(projectInputStatusLabel_);

    fileMenu->addSeparator();

    auto* exitAction = fileMenu->addAction(tr("E&xit"));
    connect(exitAction, &QAction::triggered, this, &QMainWindow::close);

    auto* helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->setObjectName(QStringLiteral("helpMenu"));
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
        if (!AnalysisExport::validateDestination(destination, &error) || !DiagnosticBundle::write(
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
    // Form panels must remain usable on an ordinary laptop display. Their
    // content can scroll instead of forcing every tabbed dock and the window
    // to the largest form's minimum size. Graphs/timelines retain their native
    // expanding surface rather than acquiring a second scroll container.
    // The parameters are a property grid, which scrolls by itself.
    if (content == analysisPanel_ || content == simRunner_ ||
        content == buildingEditor_ || content == gaugePanel_ || content == scenarioEditor_) {
        auto* scroll = new QScrollArea(dock);
        scroll->setObjectName(objectName + QStringLiteral("Scroll"));
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidget(content);
        dock->setWidget(scroll);
    } else {
        dock->setWidget(content);
    }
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
    gaugePanel_ = new GaugePanel(this);
    scenarioEditor_ = new ScenarioEditor(this);
    scenarioEditor_->bindSharedProject(scenarioAuthoring_);
    analysisPanel_ = new AnalysisPanel(project_.data(), viewId_, this);
    domainBuilder_ = new DomainBuilderWidget(this);
    dataSourceInspector_ = new DataSourceInspector(this);
    dataSourceInspector_->setProject(project_.data());
    connect(dataSourceInspector_, &DataSourceInspector::sourceContextChanged, this,
        [this](bool, const QByteArray&) { simRunner_->invalidateModelCheck(); });
    connect(dataSourceInspector_, &DataSourceInspector::previewRequested, this,
            [this](const QString& path, const RasterImportOptions& options) {
        loadBathymetry(path, false, options);
    });
    connect(dataSourceInspector_, &DataSourceInspector::repairRequested, this,
            [this](const QString& currentPath) {
        const QString replacement = QFileDialog::getOpenFileName(this,
            tr("Replace Terrain Source"), currentPath,
            tr("Terrain (*.asc *.z *.h5 *.hdf5);;All Files (*)"));
        if (!replacement.isEmpty()) loadBathymetry(replacement, false,
            project_->rasterImportOptionsForPath(currentPath), true);
    });
    buildingEditor_ = new BuildingEditor(this);
    buildingEditor_->setProject(project_.data());
    buildingMapController_ = new BuildingMapController(project_.data(), buildingEditor_, gridViewer_, this);
    connect(buildingMapController_, &BuildingMapController::prepareModelMutation, this, [this](bool* allowed, QString* error) {
        *allowed = scenarioAuthoring_->validatePending(error);
    });
    domainMapController_ = new DomainMapController(project_.data(), domainBuilder_, gridViewer_, dataSourceInspector_, this);
    connect(domainMapController_, &DomainMapController::prepareModelMutation, this, [this](bool* allowed, QString* error) {
        *allowed = scenarioAuthoring_->validatePending(error);
    });

    // The centre holds the map windows (tabs, or side by side); everything else is a dock.
    mapArea_ = new QMdiArea(this);
    mapArea_->setObjectName(QStringLiteral("mapArea"));
    mapArea_->setViewMode(QMdiArea::TabbedView);
    mapArea_->setDocumentMode(true);
    mapArea_->setTabsMovable(true);
    mapArea_->setTabsClosable(true);
    mapArea_->setActivationOrder(QMdiArea::ActivationHistoryOrder);
    mainMapWindow_ = addMapSubWindow(gridViewer_, viewId_);
    setCentralWidget(mapArea_);
    connect(mapArea_, &QMdiArea::subWindowActivated, this, &MainWindow::activateMap);

    // Left: the objects of the project over the layers the map draws.
    objectTree_ = new ObjectTreeWidget(this);
    layerList_ = new LayerListWidget(this);
    objectsDock_ = makeDock(tr("Objects"), "objectsDock", objectTree_->createPanel(this));
    layersDock_ = makeDock(tr("Layers"), "layersDock", layerList_);

    // Right: the properties of what is selected. Forms that are taller than a
    // laptop screen scroll inside the panel.
    propertiesStack_ = new QStackedWidget(this);
    propertiesStack_->setObjectName(QStringLiteral("propertiesStack"));
    const auto page = [this](PropertiesPage kind, QWidget* content, bool scroll) {
        QWidget* host = content;
        if (scroll) {
            auto* area = new QScrollArea(propertiesStack_);
            area->setObjectName(content->objectName() + QStringLiteral("Scroll"));
            area->setWidgetResizable(true);
            area->setFrameShape(QFrame::NoFrame);
            area->setWidget(content);
            host = area;
        }
        propertiesStack_->addWidget(host);
        propertiesPages_.insert(static_cast<int>(kind), host);
    };
    auto* empty = new QLabel(tr("Select an object or a layer to see its properties."), propertiesStack_);
    empty->setObjectName(QStringLiteral("propertiesEmpty"));
    empty->setWordWrap(true);
    empty->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    empty->setMargin(8);
    page(PropertiesPage::Empty, empty, false);
    // Large forms scroll: the panel keeps its width (380 by default) instead of
    // taking the width of the widest form, also when nothing is selected.
    page(PropertiesPage::Layer, gridViewer_->layerPropertiesWidget(), false);
    page(PropertiesPage::Parameters, paramEditor_, true);
    page(PropertiesPage::DataSources, dataSourceInspector_, true);
    page(PropertiesPage::Domain, domainBuilder_, true);
    page(PropertiesPage::Buildings, buildingEditor_, true);
    page(PropertiesPage::Gauges, gaugePanel_, true);
    page(PropertiesPage::Scenario, scenarioEditor_, true);
    propertiesDock_ = makeDock(tr("Properties"), "propertiesDock", propertiesStack_);

    // Bottom: tools that open when needed.
    profileDock_    = makeDock(tr("Profile"), "profileDock",
                               gridViewer_->profileTool());
    coastDock_      = makeDock(tr("Coast Histogram"), "coastDock",
                               gridViewer_->coastTool());
    simulationDock_ = makeDock(tr("Simulation Console"), "simulationDock",
                               simRunner_);
    analysisDock_ = makeDock(tr("Compare and Export"), "analysisDock", analysisPanel_);
    if (const WorkspaceViewState* main = project_->view(viewId_))
        analysisDock_->setWindowTitle(tr("Compare and Export: %1").arg(MapTitle(main->name)));
    connect(domainMapController_, &DomainMapController::showHierarchyRequested, this, [this] {
        domainBuilder_->showHierarchyPage();
        objectTree_->selectModelObject(ObjectTreeWidget::ModelObject::Domain);
        showProperties(PropertiesPage::Domain);
    });
    connect(gridViewer_->buildingMapTools(), &BuildingMapTools::buildingSelected, this, [this](const QString& id) {
        // The controller handles the selection before this connection runs.
        if (id.isEmpty() || buildingEditor_->selectedBuildingId() != id) return;
        if (auto* tabs = buildingEditor_->findChild<QTabWidget*>(QStringLiteral("buildingEditorTabs")))
            tabs->setCurrentIndex(0);
        objectTree_->selectModelObject(ObjectTreeWidget::ModelObject::Buildings);
        showProperties(PropertiesPage::Buildings);
    });
    // The assistant works on this window's project and view through the same
    // entry points as the menus; changes wait for the user's approval.
    assistantHost_ = new WorkspaceAssistantHost(project_.data(), viewId_, gridViewer_,
        {[this](const QString& path, const QString& viewId) { openResultPackage(path, {}, {}, viewId); }}, this);
    assistantDock_ = makeDock(tr("Assistant"), "assistantDock", new AssistantDock(assistantHost_, {}, this));

    addDockWidget(Qt::LeftDockWidgetArea, objectsDock_);
    splitDockWidget(objectsDock_, layersDock_, Qt::Vertical);
    addDockWidget(Qt::RightDockWidgetArea, propertiesDock_);
    addDockWidget(Qt::RightDockWidgetArea, assistantDock_);
    marigramPages_ = new QStackedWidget(this);
    marigramDock_ = makeDock(tr("Marigram"), "marigramDock", marigramPages_);
    for (QDockWidget* dock : {profileDock_, coastDock_, marigramDock_, simulationDock_, analysisDock_})
        addDockWidget(Qt::BottomDockWidgetArea, dock);
    // The polygon of the coast tool is drawn while its chart is shown; the
    // chart of the active map window is the one in the dock.
    connect(coastDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (auto* tool = qobject_cast<CoastHistogramTool*>(coastDock_->widget())) tool->setDockVisible(visible);
    });
    connectCoastAnalysis(gridViewer_);
    connectMarigram(gridViewer_);

    // Side docks keep full height; the bottom row serves the central map.
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);

    // One selection for the tree, the list and the Properties panel.
    connect(objectTree_, &ObjectTreeWidget::layerSelected, this, [this](const QString& id) {
        layerList_->selectLayer(id);
        showLayerProperties(id);
    });
    connect(layerList_, &LayerListWidget::layerSelected, this, [this](const QString& id) {
        objectTree_->selectLayer(id);
        showLayerProperties(id);
    });
    connect(objectTree_, &ObjectTreeWidget::modelObjectSelected, this, [this](ObjectTreeWidget::ModelObject object) {
        layerList_->selectLayer({});
        switch (object) {
        case ObjectTreeWidget::ModelObject::DataSources: showProperties(PropertiesPage::DataSources); break;
        case ObjectTreeWidget::ModelObject::Domain: showProperties(PropertiesPage::Domain); break;
        case ObjectTreeWidget::ModelObject::Buildings: showProperties(PropertiesPage::Buildings); break;
        case ObjectTreeWidget::ModelObject::Gauges: showProperties(PropertiesPage::Gauges); break;
        case ObjectTreeWidget::ModelObject::Scenario: showProperties(PropertiesPage::Scenario); break;
        case ObjectTreeWidget::ModelObject::None: showProperties(PropertiesPage::Empty); break;
        }
    });
    connect(objectTree_, &ObjectTreeWidget::removeRequested, this, [this](const QString& id) {
        QString error;
        if (!project_->removeLayer(id, &error)) statusBar()->showMessage(tr("Not removed: %1").arg(error), 15000);
        else statusBar()->showMessage(tr("Removed from the project. Edit > Undo brings it back."), 8000);
    });
    connect(objectTree_, &ObjectTreeWidget::loadRequested, this, &MainWindow::loadTreeObjects);
    connect(objectTree_, &ObjectTreeWidget::statusMessage, this, [this](const QString& message) {
        statusBar()->showMessage(message, 15000);
    });
    connect(objectTree_, &ObjectTreeWidget::closePreviewRequested, this, [this] {
        // Back to the project's own layers of the map.
        activeViewer()->clearWorkspaceResult();
        presentationKey_.clear();
        for (MapWindow& map : extraMaps_) map.presentationKey.clear();
        applyLayerPresentation();
    });
    connect(gridViewer_, &GridViewerWidget::previewChanged, objectTree_, &ObjectTreeWidget::setPreview);
    // A new result selection moves the properties to it.
    connect(gridViewer_, &GridViewerWidget::inspectedLayerChanged, this, [this](const QString& id) {
        if (id.isEmpty() || propertiesPage() != PropertiesPage::Layer) return;
        objectTree_->selectLayer(id);
        layerList_->selectLayer(id);
    });
    showProperties(PropertiesPage::Empty);
}

QMdiSubWindow* MainWindow::addMapSubWindow(GridViewerWidget* viewer, const QString& viewId)
{
    // Closing a map window hides it; Window > Map windows shows it again.
    auto* window = new QMdiSubWindow;
    window->setObjectName(QStringLiteral("mapWindow-") + viewId);
    window->setWidget(viewer);
    window->setAttribute(Qt::WA_DeleteOnClose, false);
    const WorkspaceViewState* view = project_->view(viewId);
    window->setWindowTitle(view ? MapTitle(view->name) : viewId);
    window->setWindowIcon(QIcon());
    mapArea_->addSubWindow(window);
    window->showMaximized();
    // Objects from the object tree can be dropped on the map: on the map itself
    // (its viewport takes drops first) and on the rest of the window.
    viewer->setProperty("tsunamiMapViewId", viewId);
    viewer->setAcceptDrops(true);
    viewer->installEventFilter(this);
    for (QGraphicsView* graphics : viewer->findChildren<QGraphicsView*>()) {
        if (graphics->scene() != viewer->scene()) continue;
        graphics->viewport()->setProperty("tsunamiMapViewId", viewId);
        graphics->viewport()->installEventFilter(this);
    }
    installMapDropTargets();
    return window;
}

void MainWindow::applyCommonScale(const QString& layerId)
{
    QString error;
    std::pair<double, double> range;
    const int changed = project_->applyCommonScale(activeViewId(), layerId, &error, &range);
    if (changed == 0) {
        statusBar()->showMessage(tr("Same scale not applied: %1").arg(error), 15000);
        return;
    }
    statusBar()->showMessage(tr("One scale %1 … %2 for %3 fields in the map windows. Edit > Undo reverts it.")
                                 .arg(QLocale().toString(range.first, 'g', 6), QLocale().toString(range.second, 'g', 6))
                                 .arg(changed), 10000);
}

void MainWindow::connectMarigram(GridViewerWidget* viewer)
{
    auto* tool = viewer->marigramTool();
    marigramPages_->addWidget(tool);
    connect(tool, &MarigramTool::openRequested, this, [this, tool] {
        marigramPages_->setCurrentWidget(tool);
        marigramDock_->show();
        marigramDock_->raise();
    });
}

void MainWindow::connectCoastAnalysis(GridViewerWidget* viewer)
{
    connect(viewer->layerPropertiesWidget(), &LayerPropertiesWidget::commonScaleRequested,
            this, &MainWindow::applyCommonScale);
    // A finished polygon opens the coast chart of the map it was drawn in.
    connect(viewer, &GridViewerWidget::coastAnalysisRequested, this, [this, viewer = QPointer<GridViewerWidget>(viewer)] {
        if (!viewer || !coastDock_) return;
        if (viewer != gridViewer_) {
            for (const MapWindow& map : extraMaps_)
                if (map.viewer == viewer && map.window) {
                    mapArea_->setActiveSubWindow(map.window);
                    activateMap(map.window);
                }
        } else if (mainMapWindow_) {
            mapArea_->setActiveSubWindow(mainMapWindow_);
            activateMap(mainMapWindow_);
        }
        coastDock_->show();
        coastDock_->raise();
    });
}

void MainWindow::installMapDropTargets()
{
    // The empty map area opens a new map window; a tab shows the objects in its map.
    // The area recreates its tab bar when the view mode changes.
    mapArea_->viewport()->setAcceptDrops(true);
    mapArea_->viewport()->installEventFilter(this);
    for (QTabBar* tabs : mapArea_->findChildren<QTabBar*>(Qt::FindDirectChildrenOnly)) {
        tabs->setAcceptDrops(true);
        tabs->installEventFilter(this);
    }
}

QMdiSubWindow* MainWindow::mapTabAt(const QPoint& tabBarPosition) const
{
    for (QTabBar* tabs : mapArea_->findChildren<QTabBar*>(Qt::FindDirectChildrenOnly)) {
        const int index = tabs->tabAt(tabBarPosition);
        // The tabs follow the windows in creation order (moving a tab moves the window).
        if (index >= 0) return mapArea_->subWindowList(QMdiArea::CreationOrder).value(index);
    }
    return nullptr;
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    const QEvent::Type type = event->type();
    if ((type != QEvent::DragEnter && type != QEvent::DragMove && type != QEvent::Drop) || !project_)
        return QMainWindow::eventFilter(watched, event);
    auto* drop = static_cast<QDropEvent*>(event);
    if (!ProjectNodeMime::Has(drop->mimeData())) return QMainWindow::eventFilter(watched, event);
    const QStringList ids = ProjectNodeMime::Decode(drop->mimeData(), *project_);
    // Where it goes: a map window, the map behind a tab, or a new map window.
    QString viewId = watched->property("tsunamiMapViewId").toString();
    bool newMap = false;
    if (qobject_cast<QTabBar*>(watched)) {
        QMdiSubWindow* window = mapTabAt(drop->position().toPoint());
        if (window == mainMapWindow_) viewId = viewId_;
        for (const MapWindow& map : extraMaps_)
            if (window && map.window == window) viewId = map.viewId;
    } else if (watched == mapArea_->viewport()) {
        newMap = true;
    }
    if (ids.isEmpty() || (!newMap && viewId.isEmpty())) {
        drop->ignore();
        return true;
    }
    drop->setDropAction(Qt::CopyAction);
    drop->accept();
    if (type == QEvent::Drop) {
        // After the drop event returns: the drag's own loop is over then.
        QTimer::singleShot(0, this, [this, viewId, ids, newMap] {
            if (newMap) dropObjectsOnNewMap(ids);
            else dropObjectsOnMap(viewId, ids);
        });
    }
    return true;
}

bool MainWindow::dropObjectsOnMap(const QString& viewId, const QStringList& ids)
{
    if (!project_ || !project_->view(viewId)) return false;
    openMapWindow(viewId);
    Project::ShowObjects options;
    options.selectResult = true;
    QString error;
    if (!project_->showObjectsInView(viewId, ids, true, options, &error)) {
        statusBar()->showMessage(tr("Not shown in the map: %1").arg(error), 15000);
        return false;
    }
    // The first dropped object becomes the selected one.
    for (const QString& id : ids) {
        const WorkspaceLayerData* layer = project_->document().layer(id);
        if (!layer) continue;
        objectTree_->selectLayer(id);
        layerList_->selectLayer(id);
        showLayerProperties(id);
        break;
    }
    return true;
}

bool MainWindow::dropObjectsOnNewMap(const QStringList& ids)
{
    const int before = static_cast<int>(project_->views().size());
    newMapWindow();
    if (project_->views().size() == before) return false;
    // The new map shows what was dropped on top of its terrain.
    return dropObjectsOnMap(activeViewId(), ids);
}

GridViewerWidget* MainWindow::activeViewer() const
{
    for (const MapWindow& map : extraMaps_)
        if (map.viewId == activeViewId_ && map.viewer) return map.viewer;
    return gridViewer_;
}

void MainWindow::activateMap(QMdiSubWindow* window)
{
    if (!window) return;
    QString viewId = viewId_;
    GridViewerWidget* viewer = gridViewer_;
    for (const MapWindow& map : extraMaps_)
        if (map.window == window && map.viewer) { viewId = map.viewId; viewer = map.viewer; }
    if (window != mainMapWindow_ && viewer == gridViewer_) return;
    if (viewId == activeViewId()) {
        // A comparison that could not follow before (pending text) tries again.
        if (analysisPanel_ && analysisPanel_->viewId() != viewId) bindAnalysisTo(viewId);
        return;
    }
    activeViewId_ = viewId;
    objectTree_->bind(project_.data(), viewId);
    layerList_->bind(project_.data(), viewId);
    objectTree_->setPreview({});
    // The layer page of the Properties panel shows this window's layer grid.
    QWidget* previous = propertiesPages_.value(static_cast<int>(PropertiesPage::Layer));
    QWidget* next = viewer->layerPropertiesWidget();
    if (previous != next) {
        const bool current = propertiesStack_->currentWidget() == previous;
        const int index = propertiesStack_->indexOf(previous);
        propertiesStack_->removeWidget(previous);
        // Back to the window it belongs to, hidden.
        for (const MapWindow& map : extraMaps_)
            if (map.viewer && map.viewer->layerPropertiesWidget() == previous) previous->setParent(map.viewer);
        if (previous == gridViewer_->layerPropertiesWidget()) previous->setParent(gridViewer_);
        previous->hide();
        propertiesStack_->insertWidget(index, next);
        propertiesPages_.insert(static_cast<int>(PropertiesPage::Layer), next);
        if (current) propertiesStack_->setCurrentWidget(next);
    }
    // The profile and coast charts are those of the active map window: each
    // window has its own tools. The chart of another window goes back to it, hidden.
    const auto follow = [this](QDockWidget* dock, QWidget* next) {
        if (!dock || !next) return;
        QWidget* shown = dock->widget();
        if (shown == next) return;
        dock->setWidget(next);
        next->show();
        if (!shown) return;
        shown->hide();
        GridViewerWidget* owner = gridViewer_;
        for (const MapWindow& map : extraMaps_)
            if (map.viewer && (map.viewer->profileTool() == shown || map.viewer->coastTool() == shown)) owner = map.viewer;
        shown->setParent(owner);
        shown->hide();
    };
    QWidget* previousCoast = coastDock_ ? coastDock_->widget() : nullptr;
    follow(profileDock_, viewer->profileTool());
    follow(coastDock_, viewer->coastTool());
    marigramPages_->setCurrentWidget(viewer->marigramTool());
    if (coastDock_ && previousCoast != coastDock_->widget()) {
        if (auto* tool = qobject_cast<CoastHistogramTool*>(previousCoast)) tool->setDockVisible(false);
        viewer->coastTool()->setDockVisible(coastDock_->isVisible());
    }
    // Gauge series, comparison, export and the assistant work on the active map window too.
    feedGauges(viewId);
    if (assistantHost_) assistantHost_->setTarget(viewId, viewer);
    bindAnalysisTo(viewId);
    if (propertiesPage() == PropertiesPage::Layer) {
        objectTree_->selectLayer(viewer->inspectedLayerId());
        layerList_->selectLayer(viewer->inspectedLayerId());
    }
    refreshWindowMenu();
}

void MainWindow::openMapWindow(const QString& viewId)
{
    if (viewId == viewId_) {
        mainMapWindow_->show();
        mapArea_->setActiveSubWindow(mainMapWindow_);
        activateMap(mainMapWindow_);
        refreshWindowMenu();
        return;
    }
    for (MapWindow& map : extraMaps_) {
        if (map.viewId != viewId || !map.window) continue;
        const bool wasHidden = !map.window->isVisible();
        map.window->show();
        if (wasHidden) applyViewPresentation(viewId);
        mapArea_->setActiveSubWindow(map.window);
        activateMap(map.window);
        refreshWindowMenu();
        return;
    }
    const WorkspaceViewState* view = project_->view(viewId);
    if (!view) return;
    const WorkspaceCameraState camera = view->camera;
    auto* viewer = new GridViewerWidget;
    viewer->setStepToolsAvailable(false);
    viewer->setParameterSet(paramEditor_->parameterSet());
    viewer->setTileProvider(tileProvider_);
    viewer->bindWorkspace(project_.data(), viewId);
    // Shown in the Properties panel and the bottom docks while this window is active.
    viewer->layerPropertiesWidget()->hide();
    viewer->profileTool()->hide();
    viewer->coastTool()->hide();
    connect(viewer, &GridViewerWidget::workspacePresentationRequested,
            this, [this, viewId] { applyViewPresentation(viewId); });
    connect(viewer, &GridViewerWidget::cameraChanged, this, [this, viewId](const QPointF& center, double zoom) {
        if (const auto* state = project_->view(viewId)) {
            auto camera = state->camera;
            camera.centerX = center.x(); camera.centerY = center.y(); camera.zoom = zoom;
            project_->setViewCamera(viewId, camera);
        }
    });
    connect(viewer, &GridViewerWidget::cameraMoving, this, [this, viewId](const QPointF& center, double zoom) {
        followMovingCamera(viewId, center, zoom);
    });
    // Its playback settings belong to its view, like those of the main map.
    {
        auto* player = viewer->animationPlayer();
        const WorkspacePlaybackSettings& settings = view->playback;
        const QSignalBlocker blocker(player);
        player->setPlaybackMode(settings.mode == QStringLiteral("physical_time")
            ? AnimationPlayer::PlaybackMode::PhysicalTime : AnimationPlayer::PlaybackMode::FrameIndex);
        player->setPlaybackSpeed(settings.speed);
        player->setLoopEnabled(settings.loop);
        connect(player, &AnimationPlayer::playbackSettingsChanged, this, [this, viewId, player] {
            const WorkspacePlaybackSettings changed{
                player->playbackMode() == AnimationPlayer::PlaybackMode::PhysicalTime
                    ? QStringLiteral("physical_time") : QStringLiteral("frame_index"),
                player->playbackSpeed(), player->loopEnabled()};
            QString error;
            if (!project_->setPlaybackSettings(viewId, changed, &error))
                qWarning("Cannot persist playback settings: %s", qPrintable(error));
        });
    }
    connect(viewer, &GridViewerWidget::inspectedLayerChanged, this, [this, viewId](const QString& id) {
        if (id.isEmpty() || activeViewId() != viewId || propertiesPage() != PropertiesPage::Layer) return;
        objectTree_->selectLayer(id);
        layerList_->selectLayer(id);
    });
    connectCoastAnalysis(viewer);
    connectMarigram(viewer);
    // Its profile line is kept with its view (the viewer stores what its tools draw).
    viewer->mapTools()->setProfilePolyline(view->profilePolyline);
    QMdiSubWindow* window = addMapSubWindow(viewer, viewId);
    extraMaps_.append({viewId, viewer, window, {}});
    mapViewsOfThisWindow_.insert(viewId);
    applyViewPresentation(viewId, true);
    viewer->restoreView({camera.centerX, camera.centerY}, camera.zoom);
    mapArea_->setActiveSubWindow(window);
    // The area may have activated the window while it was being added, before
    // it was known as a map window: the panels follow it now.
    activateMap(window);
    refreshWindowMenu();
}

void MainWindow::newMapWindow()
{
    const QString viewId = project_->addView({}, tr("Map %1").arg(project_->views().size() + 1));
    if (viewId.isEmpty()) {
        statusBar()->showMessage(tr("No more map windows can be added to this project."), 10000);
        return;
    }
    openMapWindow(viewId);
}

void MainWindow::deleteMapWindow(const QString& viewId)
{
    if (viewId == viewId_) return;
    for (qsizetype index = 0; index < extraMaps_.size(); ++index) {
        MapWindow map = extraMaps_.at(index);
        if (map.viewId != viewId) continue;
        if (activeViewId() == viewId && mainMapWindow_) mapArea_->setActiveSubWindow(mainMapWindow_);
        activateMap(mainMapWindow_);
        extraMaps_.removeAt(index);
        analysisFeeds_.remove(viewId);
        if (map.viewer) map.viewer->cancelBackgroundWork();
        if (map.window) {
            mapArea_->removeSubWindow(map.window);
            delete map.window.data();
        }
        break;
    }
    QString error;
    if (!project_->removeView(viewId, &error)) statusBar()->showMessage(error, 10000);
    else statusBar()->showMessage(tr("Map window deleted. Edit > Undo brings it back."), 8000);
    refreshWindowMenu();
}

void MainWindow::syncMapWindowsWithViews()
{
    if (!project_ || !mapArea_ || !mainMapWindow_ || syncingMapWindows_) return;
    const QScopedValueRollback<bool> syncing(syncingMapWindows_, true);
    bool changed = false;
    for (qsizetype index = extraMaps_.size() - 1; index >= 0; --index) {
        const MapWindow map = extraMaps_.at(index);
        if (project_->view(map.viewId)) continue;
        if (activeViewId() == map.viewId && mainMapWindow_) {
            mapArea_->setActiveSubWindow(mainMapWindow_);
            activateMap(mainMapWindow_);
        }
        extraMaps_.removeAt(index);
        analysisFeeds_.remove(map.viewId);
        if (map.viewer) map.viewer->cancelBackgroundWork();
        if (map.window) {
            mapArea_->removeSubWindow(map.window);
            delete map.window.data();
        }
        changed = true;
    }
    const QVector<WorkspaceViewState> views = project_->views();
    // Only the maps this window had: a view shown by another main window stays there.
    for (const WorkspaceViewState& view : views) {
        if (view.id == viewId_ || !mapViewsOfThisWindow_.contains(view.id)) continue;
        const bool open = std::any_of(extraMaps_.cbegin(), extraMaps_.cend(),
            [&view](const MapWindow& map) { return map.viewId == view.id; });
        if (open) continue;
        openMapWindow(view.id);
        changed = true;
    }
    if (changed) refreshWindowMenu();
}

void MainWindow::setupWindowMenu()
{
    windowMenu_ = menuBar()->addMenu(tr("&Window"));
    windowMenu_->setObjectName(QStringLiteral("windowMenu"));
    connect(windowMenu_, &QMenu::aboutToShow, this, &MainWindow::refreshWindowMenu);
    refreshWindowMenu();
}

void MainWindow::refreshWindowMenu()
{
    if (!windowMenu_) return;
    windowMenu_->clear();
    auto* add = windowMenu_->addAction(tr("&New Map Window"), this, &MainWindow::newMapWindow);
    add->setObjectName(QStringLiteral("newMapWindowAction"));
    add->setToolTip(tr("Another map of this project with its own layers, colours and position"));
    windowMenu_->addSeparator();
    auto* arrangement = new QActionGroup(windowMenu_);
    auto* tabs = windowMenu_->addAction(tr("As &Tabs"), this, [this] {
        mapArea_->setViewMode(QMdiArea::TabbedView);
        installMapDropTargets();   // the new tab bar takes drops too
    });
    tabs->setObjectName(QStringLiteral("mapWindowsAsTabs"));
    auto* side = windowMenu_->addAction(tr("&Side by Side"), this, [this] {
        mapArea_->setViewMode(QMdiArea::SubWindowView);
        mapArea_->tileSubWindows();
    });
    side->setObjectName(QStringLiteral("mapWindowsSideBySide"));
    for (QAction* action : {tabs, side}) {
        action->setCheckable(true);
        arrangement->addAction(action);
    }
    (mapArea_->viewMode() == QMdiArea::TabbedView ? tabs : side)->setChecked(true);
    windowMenu_->addSeparator();
    // Every map of the project: checked when its window is shown.
    for (const WorkspaceViewState& view : project_->views()) {
        bool shown = false;
        if (view.id == viewId_) shown = mainMapWindow_ && mainMapWindow_->isVisible();
        for (const MapWindow& map : extraMaps_)
            if (map.viewId == view.id && map.window) shown = map.window->isVisible();
        const QString id = view.id;
        auto* action = windowMenu_->addAction(MapTitle(view.name), this, [this, id](bool checked) {
            if (checked) {
                openMapWindow(id);
                return;
            }
            QMdiSubWindow* window = id == viewId_ ? mainMapWindow_.data() : nullptr;
            for (const MapWindow& map : extraMaps_)
                if (map.viewId == id) window = map.window;
            if (window) window->close();
            refreshWindowMenu();
        });
        action->setCheckable(true);
        action->setChecked(shown);
        if (id == activeViewId()) {
            QFont bold = action->font();
            bold.setBold(true);
            action->setFont(bold);
        }
    }
    if (activeViewId() != viewId_) {
        windowMenu_->addSeparator();
        const QString id = activeViewId();
        windowMenu_->addAction(tr("&Delete This Map Window"), this, [this, id] { deleteMapWindow(id); })
            ->setToolTip(tr("Removes this map and its settings from the project (Edit > Undo does not restore it)"));
    }
}

void MainWindow::showProperties(const PropertiesPage page)
{
    if (QWidget* widget = propertiesPages_.value(static_cast<int>(page))) propertiesStack_->setCurrentWidget(widget);
    static const char* const titles[] = {QT_TR_NOOP("Properties"), QT_TR_NOOP("Layer Properties"),
        QT_TR_NOOP("Calculation Parameters"), QT_TR_NOOP("Data Sources"), QT_TR_NOOP("Domain and Runup"),
        QT_TR_NOOP("Buildings and RF Design Profile"), QT_TR_NOOP("Gauges"), QT_TR_NOOP("Scenario")};
    propertiesDock_->setWindowTitle(tr(titles[static_cast<int>(page)]));
    if (page != PropertiesPage::Empty) {
        propertiesDock_->show();
        propertiesDock_->raise();
    }
}

MainWindow::PropertiesPage MainWindow::propertiesPage() const
{
    QWidget* current = propertiesStack_ ? propertiesStack_->currentWidget() : nullptr;
    for (auto it = propertiesPages_.cbegin(); it != propertiesPages_.cend(); ++it)
        if (it.value() == current) return static_cast<PropertiesPage>(it.key());
    return PropertiesPage::Empty;
}

void MainWindow::showLayerProperties(const QString& layerId)
{
    const WorkspaceLayerData* layer = project_->document().layer(layerId);
    if (!layer) {
        showProperties(PropertiesPage::Empty);
        return;
    }
    // The calculation parameters and the gauges have their own editors.
    if (layer->kind == WorkspaceLayerKind::Parameters) {
        showProperties(PropertiesPage::Parameters);
        return;
    }
    GridViewerWidget* viewer = activeViewer();
    viewer->inspectLayer(layerId);
    showProperties(PropertiesPage::Layer);
    // A field shown in the window becomes the active result (legend, time, tools).
    if (layer->kind == WorkspaceLayerKind::ResultField || layer->kind == WorkspaceLayerKind::TimeFrame) {
        const WorkspaceViewState* view = project_->view(activeViewId());
        const bool shown = view && std::any_of(view->layers.cbegin(), view->layers.cend(),
            [&layerId](const WorkspaceLayerState& state) { return state.layerId == layerId && state.visible; });
        if (shown && viewer->activeResultLayerId() != layerId) viewer->selectWorkspaceResult(layerId);
    }
}

void MainWindow::setupWorkflowNavigation()
{
    auto* toolbar = addToolBar(tr("Workflow"));
    toolbar->setObjectName(QStringLiteral("workflowToolbar"));
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    auto* menu = menuBar()->addMenu(tr("&Workflow"));
    // The current step stays marked; it sets the map tools, shows the properties
    // of its object and opens its tool panel at the bottom. Tool panels a
    // previous step opened and this one does not need are put away.
    auto* steps = new QActionGroup(this);
    steps->setExclusive(true);
    using Tools = GridViewerWidget::MapToolGroup;
    using Model = ObjectTreeWidget::ModelObject;
    const QList<QDockWidget*> managed{profileDock_, coastDock_, marigramDock_, simulationDock_, analysisDock_};
    const auto addStep = [this, toolbar, menu, steps, managed](const QString& title, const QString& name,
            const QString& shortcut, Model object, std::optional<PropertiesPage> properties, QList<QDockWidget*> docks,
            Tools tools, const QString& detail) {
        auto* action = new QAction(title, steps);
        action->setObjectName(name);
        action->setShortcut(QKeySequence(shortcut));
        action->setToolTip(detail);
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, object, properties, docks, tools, managed] {
            // The model tools (domain, buildings) work in the main map window;
            // the analysis tools and panels work in whichever map is active.
            if (tools != Tools::Analysis && (activeViewId() != viewId_ || !mainMapWindow_->isVisible()))
                openMapWindow(viewId_);
            gridViewer_->setToolGroup(tools);
            for (QDockWidget* dock : std::as_const(stepDocks_))
                if (managed.contains(dock) && !docks.contains(dock)) dock->hide();
            stepChosen_ = true;
            for (QDockWidget* dock : docks) dock->show();
            stepDocks_ = docks;
            if (object != Model::None) objectTree_->selectModelObject(object);
            if (properties) showProperties(*properties);
            QWidget* front = docks.isEmpty() ? propertiesStack_->currentWidget() : docks.front()->widget();
            if (!docks.isEmpty()) docks.front()->raise();
            if (front) front->setFocus(Qt::ShortcutFocusReason);
        });
        toolbar->addAction(action); menu->addAction(action);
    };
    addStep(tr("1 Data"), QStringLiteral("workflowData"), QStringLiteral("Ctrl+Alt+1"),
        Model::DataSources, PropertiesPage::DataSources, {}, Tools::Analysis,
        tr("Inspect sources, units, registration, missing data and repair links."));
    addStep(tr("2 Build Model"), QStringLiteral("workflowBuild"), QStringLiteral("Ctrl+Alt+2"),
        Model::Domain, PropertiesPage::Domain, {}, Tools::Domain,
        tr("Prepare and inspect the root, nested grids and mesh; draw calculation regions on the map."));
    addStep(tr("3 Edit Model"), QStringLiteral("workflowEdit"), QStringLiteral("Ctrl+Alt+3"),
        Model::Buildings, PropertiesPage::Buildings, {}, Tools::Buildings,
        tr("Edit buildings, the scenario, gauges and parameters; draw and move buildings on the map."));
    addStep(tr("4 Run"), QStringLiteral("workflowRun"), QStringLiteral("Ctrl+Alt+4"),
        Model::None, PropertiesPage::Parameters, {simulationDock_}, Tools::Analysis,
        tr("Check model and provider capabilities, run, cancel and reopen recorded calculations."));
    addStep(tr("5 Analyze"), QStringLiteral("workflowAnalyze"), QStringLiteral("Ctrl+Alt+5"),
        Model::None, std::nullopt, {analysisDock_}, Tools::Analysis,
        tr("Profiles, gauges, labels and region histograms on the map; compare results and export reports."));
}

void MainWindow::setupViewMenu()
{
    viewMenu_ = menuBar()->addMenu(tr("&View"));
    auto* synchronize = viewMenu_->addAction(tr("Synchronize this view: camera, time and legend"));
    synchronizeViewAction_ = synchronize;
    synchronize->setObjectName(QStringLiteral("synchronizeViewAction"));
    synchronize->setCheckable(true);
    synchronize->setChecked(project_->view(viewId_)->camera.synchronized);
    connect(synchronize, &QAction::toggled, this, [this](bool enabled) {
        auto camera = project_->view(viewId_)->camera;
        camera.synchronized = enabled;
        camera.synchronizationGroup = enabled ? QStringLiteral("default") : QString();
        project_->setViewCamera(viewId_, camera);
    });

    auto* panels = viewMenu_->addMenu(tr("&Panels"));
    for (QDockWidget* dock : {objectsDock_, layersDock_, propertiesDock_, profileDock_,
                              coastDock_, marigramDock_, simulationDock_, analysisDock_, assistantDock_}) {
        panels->addAction(dock->toggleViewAction());
    }
    // The assistant is one shortcut away from anywhere in the window.
    auto* assistant = viewMenu_->addAction(tr("&Assistant"));
    assistant->setObjectName(QStringLiteral("showAssistantAction"));
    assistant->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+A")));
    connect(assistant, &QAction::triggered, this, [this] {
        assistantDock_->show(); assistantDock_->raise();
        if (auto* input = assistantDock_->findChild<QWidget*>(QStringLiteral("assistantInput"))) input->setFocus(Qt::ShortcutFocusReason);
    });

    // The language of the window: applied at the next start (every text is read once).
    auto* language = viewMenu_->addMenu(tr("&Language"));
    language->setObjectName(QStringLiteral("languageMenu"));
    auto* languages = new QActionGroup(language);
    const QString chosen = ApplicationStateRepository().language();
    const QList<std::pair<QString, QString>> choices{
        {QString(), tr("System Language")},
        // Each language by its own name, never translated.
        {QStringLiteral("en"), QStringLiteral("English")},
        {QStringLiteral("ru"), QStringLiteral("Русский")}};
    for (const auto& [code, name] : choices) {
        auto* action = language->addAction(name);
        action->setObjectName(QStringLiteral("language-") + (code.isEmpty() ? QStringLiteral("system") : code));
        action->setCheckable(true);
        action->setChecked(code == chosen);
        languages->addAction(action);
        connect(action, &QAction::triggered, this, [this, code] {
            if (ApplicationStateRepository().language() == code) return;
            if (!ApplicationStateRepository().setLanguage(code)) {
                statusBar()->showMessage(tr("The language could not be saved."), 10000);
                return;
            }
            QMessageBox::information(this, tr("Language"),
                tr("The new language is used after the application is restarted."));
        });
    }

    viewMenu_->addSeparator();
    auto* resetAction = viewMenu_->addAction(tr("&Reset Layout"));
    connect(resetAction, &QAction::triggered, this, [this]() {
        for (QDockWidget* dock : {objectsDock_, layersDock_, propertiesDock_, profileDock_,
                                  coastDock_, marigramDock_, simulationDock_, analysisDock_, assistantDock_})
            dock->setFloating(false);
        addDockWidget(Qt::LeftDockWidgetArea, objectsDock_);
        splitDockWidget(objectsDock_, layersDock_, Qt::Vertical);
        addDockWidget(Qt::RightDockWidgetArea, propertiesDock_);
        addDockWidget(Qt::RightDockWidgetArea, assistantDock_);
        for (QDockWidget* dock : {profileDock_, coastDock_, marigramDock_, simulationDock_, analysisDock_})
            addDockWidget(Qt::BottomDockWidgetArea, dock);
        setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
        setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
        applyDefaultLayout();
    });
}

void MainWindow::applyDefaultLayout()
{
    // Objects, layers and properties are shown; the tools open when needed.
    for (QDockWidget* dock : {objectsDock_, layersDock_, propertiesDock_}) dock->show();
    // The bottom tools share one row as tabs when several are open.
    tabifyDockWidget(simulationDock_, analysisDock_);
    tabifyDockWidget(analysisDock_, profileDock_);
    tabifyDockWidget(profileDock_, coastDock_);
    tabifyDockWidget(coastDock_, marigramDock_);
    for (QDockWidget* dock : {profileDock_, coastDock_, marigramDock_, simulationDock_, analysisDock_, assistantDock_}) dock->hide();
    stepDocks_.clear();
    resizeDocks({objectsDock_, propertiesDock_}, {300, 380}, Qt::Horizontal);
    resizeDocks({objectsDock_, layersDock_}, {420, 300}, Qt::Vertical);
    resizeDocks({analysisDock_}, {260}, Qt::Vertical);
}

void MainWindow::saveLayout()
{
    ApplicationStateRepository().setMainWindowLayout(
        saveGeometry(), saveState(kLayoutVersion));
}

void MainWindow::captureDocumentView()
{
    if (!project_ || viewId_.isEmpty() || !gridViewer_) return;
    capturePlaybackSettings();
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
    // The tool panels open when their tool or step is used, never with a
    // remembered layout (a histogram left open opened again at the start).
    for (QDockWidget* dock : {profileDock_, coastDock_, marigramDock_, simulationDock_, analysisDock_}) dock->hide();
    applyViewPresentation(viewId_, true);
    if (gridViewer_) {
        restorePlaybackSettings();
        gridViewer_->restoreView(
            QPointF(view->camera.centerX, view->camera.centerY), view->camera.zoom);
        gridViewer_->mapTools()->setProfilePolyline(view->profilePolyline);
        if (analysisPanel_->viewId() == viewId_) analysisPanel_->setProfilePolyline(view->profilePolyline);
    }
    updateScenarioEditor();
    setWindowTitle(QStringLiteral("%1 — %2%3")
        .arg(ProjectNode::DisplayProjectName(project_->name(), project_->name() == QLatin1String("Untitled")),
             MapTitle(view->name),
             project_->isDirty() ? QStringLiteral(" *") : QString()));
}

void MainWindow::capturePlaybackSettings()
{
    if (restoringPlaybackSettings_ || !project_ || !gridViewer_) return;
    auto* player = gridViewer_->animationPlayer();
    const WorkspacePlaybackSettings settings{
        player->playbackMode() == AnimationPlayer::PlaybackMode::PhysicalTime ? QStringLiteral("physical_time") : QStringLiteral("frame_index"),
        player->playbackSpeed(), player->loopEnabled()};
    QString error;
    if (!project_->setPlaybackSettings(viewId_, settings, &error))
        qWarning("Cannot persist playback settings: %s", qPrintable(error));
}

void MainWindow::restorePlaybackSettings()
{
    const auto* view = project_ ? project_->view(viewId_) : nullptr;
    if (!view || !gridViewer_) return;
    const WorkspacePlaybackSettings settings = view->playback;
    // An unrelated selection/camera notification can be synchronous inside a
    // speed-change tick, before that UI edit is committed. Restore only a new
    // document settings generation, never overwrite an in-flight UI edit.
    const QJsonObject key = settings.toJson();
    if (appliedPlaybackSettings_ == key) return;
    appliedPlaybackSettings_ = key;
    auto* player = gridViewer_->animationPlayer();
    const auto mode = settings.mode == QStringLiteral("physical_time")
        ? AnimationPlayer::PlaybackMode::PhysicalTime : AnimationPlayer::PlaybackMode::FrameIndex;
    if (player->playbackMode() == mode && player->playbackSpeed() == settings.speed && player->loopEnabled() == settings.loop) return;
    const QScopedValueRollback<bool> restoring(restoringPlaybackSettings_, true);
    const QSignalBlocker blocker(player);
    player->pause();
    player->setPlaybackMode(mode);
    player->setPlaybackSpeed(settings.speed);
    player->setLoopEnabled(settings.loop);
}

void MainWindow::updateScenarioEditor()
{
    // Accepted values come from Project, never from an external file on GUI.
    scenarioEditor_->adoptSharedAccepted(project_->document());
}

void MainWindow::applyLayerPresentation()
{
    applyViewPresentation({});
}

void MainWindow::applyViewPresentation(const QString& viewId, const bool bindSharedData)
{
    if (rebuildingPresentation_ || !project_ || !gridViewer_ || !gridViewer_->scene()) return;
    if (!bindSharedData && project_->layerPresentationDeferred()) return;
    const QScopedValueRollback<bool> rendering(rebuildingPresentation_, true);
    // The main map window first (it drives the analysis tools), then the others.
    if (viewId.isEmpty() || viewId == viewId_)
        presentView(gridViewer_, viewId_, presentationKey_, bindSharedData);
    for (MapWindow& map : extraMaps_) {
        if (!viewId.isEmpty() && map.viewId != viewId) continue;
        if (!map.viewer || !project_->view(map.viewId)) continue;
        // A closed map window is drawn again when it is shown (openMapWindow).
        if (!bindSharedData && map.window && !map.window->isVisible()) {
            map.presentationKey.clear();
            continue;
        }
        presentView(map.viewer, map.viewId, map.presentationKey, bindSharedData);
    }
}

void MainWindow::applyResultPublication(const QString& sourcePath, const bool package)
{
    const auto needsPresentation = [&](const QString& viewId, const QByteArray& key) {
        const auto* view = project_->view(viewId);
        if (!view) return false;
        if (package && PresentationKey(*view) != key) return true;
        return std::any_of(view->layers.cbegin(), view->layers.cend(), [&](const WorkspaceLayerState& state) {
            if (!state.visible) return false;
            const auto* layer = project_->document().layer(state.layerId);
            return layer && (layer->kind == WorkspaceLayerKind::ResultField ||
                             layer->kind == WorkspaceLayerKind::TimeFrame) &&
                ProjectStorage::sameFilePath(layer->sourcePath, sourcePath);
        });
    };
    if (needsPresentation(viewId_, presentationKey_)) applyViewPresentation(viewId_);
    for (const MapWindow& map : std::as_const(extraMaps_))
        if (needsPresentation(map.viewId, map.presentationKey)) applyViewPresentation(map.viewId);
}

bool MainWindow::presentView(GridViewerWidget* viewer, const QString& viewId, QByteArray& key, const bool bindSharedData)
{
    if (!project_->view(viewId) || !viewer->scene()) return false;
    GridScene::RasterUpdate rasterUpdate(*viewer->scene());
    if (bindSharedData) {
        // The first pass uses the document palette and range, along with the
        // result stack and overlays selected below.
        viewer->setGridDataset(project_->gridDataset(), {}, false);
        viewer->setResultDataset(project_->resultDataset());
        if (viewer == gridViewer_ && project_->resultDataset()->isLoaded()) {
            viewer->addResultLayer(QFileInfo(project_->resultDirectory()).fileName());
            viewer->showFirstResultFrame();
            viewer->onResultSourceChanged();
        }
    }
    const WorkspaceViewState* view = project_->view(viewId);
    if (!view) return false;
    key = PresentationKey(*view);
    QVector<WorkspaceRasterLayerPresentation> rasterLayers;
    QStringList layerErrors;
    QString selectedLayerId;
    for (const auto& state : view->layers) {
        const auto* layer = project_->document().layer(state.layerId);
        if (!state.visible || !layer ||
            (layer->kind != WorkspaceLayerKind::ResultField &&
             layer->kind != WorkspaceLayerKind::TimeFrame)) continue;
        selectedLayerId = state.layerId;
        if (state.layerId == view->resultSelection.layerId) break;
    }
    ResultDataset* selectedDataset = nullptr;
    QString selectedDatasetId;
    std::shared_ptr<FrameData> selectedFrame;
    WorkspaceLayerState selectedState;
    quint64 selectedGeneration = 0;
    QVector<std::shared_ptr<const FrameData>> selectedSupportMasks;
    bool hasBathymetryLayer = false;
    int bathymetryLayers = 0;
    bool terrainVisibleForEditing = false;
    bool visibleResult = false;
    bool gaugesVisible = false;
    bool annotationsVisible = false;
    GridViewerWidget::MapOverlayPresentation overlays;
    QVector<GridViewerWidget::LegendRequest> legends;   // bottom layer first
    for (int index = 0; index < view->layers.size(); ++index) {
        const WorkspaceLayerState& state = view->layers.at(index);
        const WorkspaceLayerData* layer = project_->document().layer(state.layerId);
        if (!layer) continue;
        if (layer->kind == WorkspaceLayerKind::VectorGauges) gaugesVisible = state.visible;
        if (layer->kind == WorkspaceLayerKind::Annotation) annotationsVisible = state.visible;
        if (layer->kind == WorkspaceLayerKind::MapOverlay) {
            const QString& role = layer->datasetId;
            // Drawn where the layer list puts it, like the rasters.
            const double overlayZ = 1.0 + 10.0 * static_cast<double>(index);
            if (!MapOverlayRole::IsHybrid(role)) overlays.order.insert(role, overlayZ);
            if (role == MapOverlayRole::Shoreline) {
                overlays.shoreline = state.visible;
                overlays.shorelineStyle = state.style;
            } else if (role == MapOverlayRole::Sources) {
                overlays.sources = state.visible;
            } else if (role == MapOverlayRole::ComputationMask) {
                overlays.mask = state.visible;
            } else if (role == MapOverlayRole::ComputationalGrid) {
                overlays.grid = state.visible;
                overlays.gridStyle = state.style;
            } else if (MapOverlayRole::IsHybrid(role) && state.visible) {
                // The map holds one computational mesh: the first one with a shown part.
                if (overlays.hybridPath.isEmpty()) {
                    overlays.hybridPath = layer->sourcePath;
                    if (const auto* group = project_->document().layer(layer->parentId)) {
                        overlays.hybridGroupId = group->id;
                        overlays.hybridTitle = ProjectNode::DisplayName(*group);
                    }
                }
                if (!ProjectStorage::sameFilePath(overlays.hybridPath, layer->sourcePath)) continue;
                overlays.order.insert(role, overlayZ);
                if (role == MapOverlayRole::HybridLines) { overlays.lines = true; overlays.linesStyle = state.style; }
                else if (role == MapOverlayRole::HybridField) overlays.field = true;
                else if (role == MapOverlayRole::HybridMesh) { overlays.mesh = true; overlays.meshStyle = state.style; }
                else if (role == MapOverlayRole::HybridGrid) { overlays.cells = true; overlays.cellsStyle = state.style; }
            }
            continue;
        }
        const double z = 1.0 + 10.0 * static_cast<double>(index);
        if (layer->kind == WorkspaceLayerKind::Bathymetry) {
            if (state.visible) overlays.bathymetryStyle = state.style;
            if (state.visible && state.style.value(WorkspaceLayerStyle::Legend).toBool() &&
                project_->gridDataset()->isLoaded()) {
                legends.push_back({layer->id, ObjectTreeWidget::displayName(*layer), tr("m"), state.palette,
                    state.rangeMinimum.value_or(0.0), state.rangeMaximum.value_or(project_->gridDataset()->maxValue()),
                    state.style.value(WorkspaceLayerStyle::LegendCorner).toString()});
            }
            hasBathymetryLayer = true;
            ++bathymetryLayers;
            terrainVisibleForEditing = state.visible && state.opacity > 0 &&
                ProjectStorage::sameFilePath(layer->sourcePath, project_->bathymetryPath());
            // Its own palette and scale: a selected result must not recolour the depths.
            viewer->scene()->setBathymetryPalette(state.palette, state.rangeMinimum, state.rangeMaximum);
            viewer->showBathymetryLegend(state.palette, state.rangeMinimum, state.rangeMaximum);
            viewer->scene()->setBathymetryPresentation(
                state.visible, state.opacity, z);
        } else if (layer->kind == WorkspaceLayerKind::ResultField ||
                   layer->kind == WorkspaceLayerKind::TimeFrame) {
            // Hidden sources remain lazy. Once visible, package admission and
            // frame storage are shared by Project across all of its windows.
            if (!state.visible) continue;
            visibleResult = true;
            QString sourceError;
            ResultDataset* dataset = project_->cachedResultDatasetForPath(
                layer->sourcePath, &sourceError);
            if (!dataset) {
                const QString admissionError = project_->resultPackageError(layer->sourcePath);
                if (admissionError.isEmpty()) project_->requestResultPackage(layer->sourcePath);
                else layerErrors.push_back(QStringLiteral("%1: %2").arg(layer->name, admissionError));
                continue;
            }
            const bool selected = layer->id == selectedLayerId;
            const QString datasetId = selected &&
                view->resultSelection.layerId == selectedLayerId
                ? view->resultSelection.datasetId : layer->datasetId;
            if (selected && !dataset->seriesDatasetIds(layer->datasetId).contains(datasetId)) {
                layerErrors.push_back(tr("%1: selected frame is not in this field's indexed series")
                    .arg(layer->name));
                continue;
            }
            if (selected) {
                selectedDataset = dataset;
                selectedDatasetId = datasetId;
                selectedGeneration = viewer->prepareWorkspaceResultPresentation(layer->id, dataset, datasetId);
            }
            const std::shared_ptr<FrameData> frame = project_->cachedResultFrame(layer->sourcePath, datasetId);
            if (!frame) {
                const QString frameError = project_->resultFrameError(layer->sourcePath, datasetId);
                if (frameError.isEmpty()) project_->requestResultFrame(layer->sourcePath, datasetId);
                else layerErrors.push_back(QStringLiteral("%1: %2").arg(layer->name, frameError));
                continue;
            }
            WorkspaceRasterLayerPresentation presentation;
            presentation.id = layer->id;
            presentation.frame = frame;
            presentation.datasetId = datasetId;
            if (const auto metadata = dataset->datasetMetadata(datasetId)) {
                presentation.horizontalCrs = metadata->horizontalCrs;
                presentation.runId = dataset->runId();
                presentation.zeroIsTransparent = metadata->isMask();
                if (metadata->requiresInundationMask()) {
                    for (const QString& type : {QStringLiteral("land_mask"),
                                               QStringLiteral("inundation_extent_mask")}) {
                        QStringList candidates;
                        for (const QString& id : dataset->datasetIds()) {
                            const auto mask = dataset->datasetMetadata(id);
                            if (mask && mask->datasetType == type && mask->rows == metadata->rows &&
                                mask->columns == metadata->columns && mask->orientation == metadata->orientation &&
                                mask->horizontalCrs == metadata->horizontalCrs &&
                                mask->verticalDatum == metadata->verticalDatum &&
                                (type == QStringLiteral("land_mask") ||
                                 (mask->timestep == metadata->timestep && mask->timeSeconds == metadata->timeSeconds)))
                                candidates.push_back(id);
                        }
                        std::shared_ptr<FrameData> support;
                        if (candidates.size() != 1) {
                            layerErrors.push_back(tr("%1: missing or ambiguous %2 support").arg(layer->name, type));
                        } else {
                            const QString id = candidates.front();
                            support = project_->cachedResultFrame(layer->sourcePath, id);
                            if (!support) {
                                const QString maskError = project_->resultFrameError(layer->sourcePath, id);
                                if (maskError.isEmpty()) project_->requestResultFrame(layer->sourcePath, id);
                                else layerErrors.push_back(QStringLiteral("%1: %2").arg(layer->name, maskError));
                            }
                        }
                        presentation.supportMasks.push_back(std::move(support));
                    }
                }
            }
            presentation.geometry = dataset->preparedGeometryForTimestep(
                static_cast<quint64>(frame->timestep));
            presentation.opacity = state.opacity;
            presentation.palette = state.palette;
            presentation.rangeMinimum = state.rangeMinimum;
            presentation.rangeMaximum = state.rangeMaximum;
            presentation.blendMode = state.blendMode;
            presentation.zValue = z;
            if (state.style.value(WorkspaceLayerStyle::Legend).toBool()) {
                const auto metadata = dataset->datasetMetadata(datasetId);
                legends.push_back({layer->id, layer->name, metadata ? metadata->units : QString(), state.palette,
                    state.rangeMinimum.value_or(frame->minVal), state.rangeMaximum.value_or(frame->maxVal),
                    state.style.value(WorkspaceLayerStyle::LegendCorner).toString()});
            }
            if (selected) selectedSupportMasks = presentation.supportMasks;   // land, extent
            rasterLayers.push_back(std::move(presentation));
            if (selected) {
                selectedDataset = dataset;
                selectedDatasetId = datasetId;
                selectedFrame = frame;
                selectedState = state;
            }
        }
    }
    if (!hasBathymetryLayer) {
        viewer->scene()->setBathymetryPresentation(false, 1.0, 1.0);
    }
    QString rendererError;
    // A decoder completion only triggers a rebuild of the current selection.
    // Check its captured transport identity before publishing any raster stack,
    // overlay or analysis frame, including after reentrant selection changes.
    if (selectedDataset && !viewer->acceptWorkspaceResultPresentation(
            selectedLayerId, selectedDataset, selectedDatasetId, selectedGeneration)) {
        key.clear();
        QTimer::singleShot(0, this, [this, viewId] { applyViewPresentation(viewId); });
        return false;
    }
    if (!viewer->scene()->setWorkspaceRasterLayers(
            rasterLayers, &rendererError)) {
        // Never leave a stale accepted stack visible after a new stack fails
        // validation: an empty workspace renderer is the fail-closed state.
        viewer->scene()->setWorkspaceRasterLayers({});
        layerErrors.push_back(rendererError);
        selectedFrame.reset();
    }
    if (selectedFrame) {
        // Masks of the selected field limit the profile to observed cells.
        if (viewer->presentWorkspaceResult(selectedLayerId, selectedDataset,
                selectedDatasetId, selectedFrame, selectedState, selectedGeneration) &&
            selectedSupportMasks.size() == 2) {
            viewer->profileTool()->setInundationSupport(
                selectedSupportMasks.at(0) && selectedSupportMasks.at(1)
                    ? InundationSupport{selectedSupportMasks.at(0), selectedSupportMasks.at(1)}
                    : InundationSupport{});
        }
    } else if (selectedDataset && project_->resultFrameLoading(selectedDataset->directory(), selectedDatasetId)) {
        viewer->presentWorkspaceResultLoading(selectedLayerId, selectedDataset, selectedDatasetId, selectedGeneration);
    } else {
        viewer->clearWorkspaceResult();
    }
    viewer->mapTools()->setLayerVisibility(gaugesVisible, annotationsVisible);
    QString overlayError;
    viewer->presentLegends(legends);
    if (!viewer->presentMapOverlays(overlays, &overlayError))
        layerErrors.push_back(tr("Computational mesh: %1").arg(overlayError));
    if (bindSharedData && viewer == gridViewer_ && project_->gridDataset()->isLoaded())
        viewer->addBathymetryLayer(QFileInfo(project_->bathymetryPath()).fileName());
    rasterUpdate.finish();
    if (bindSharedData) viewer->fitTerrainInView();
    viewer->setTerrainEditingPresentation(bathymetryLayers == 1 && terrainVisibleForEditing && !visibleResult);
    viewer->mapTools()->refreshOverlay();
    if (!layerErrors.isEmpty()) {
        const QString message = tr("Some workspace layers were not rendered: %1")
            .arg(layerErrors.join(QStringLiteral("; ")));
        qWarning("%s", qPrintable(message));
        statusBar()->showMessage(message, 15000);
    }
    // The analysis tools and gauge series follow the active map window; what
    // each window shows is kept so that switching windows does not redraw them.
    // A field whose support masks are still loading is not drawn yet: not ready for analysis either.
    const bool supportReady = std::all_of(selectedSupportMasks.cbegin(), selectedSupportMasks.cend(),
        [](const std::shared_ptr<const FrameData>& mask) { return bool(mask); });
    analysisFeeds_.insert(viewId, {selectedDataset, selectedDatasetId, supportReady ? selectedFrame : nullptr, viewer});
    if (viewId == analysisPanel_->viewId()) feedAnalysis(viewId);
    if (viewId == activeViewId()) feedGauges(viewId);
    emit mapPresented(viewer);
    return true;
}

void MainWindow::bindAnalysisTo(const QString& viewId)
{
    if (!analysisPanel_ || !analysisDock_) return;
    QString error;
    if (!analysisPanel_->setViewId(viewId, &error)) {
        // Pending recipe text that cannot be saved to its map: the panel says
        // which map it still works on; the map windows go on.
        statusBar()->showMessage(tr("Compare and Export stays with its map until its recipe is fixed or reloaded: %1")
                                     .arg(error), 15000);
        return;
    }
    if (const WorkspaceViewState* view = project_->view(viewId))
        analysisDock_->setWindowTitle(tr("Compare and Export: %1").arg(MapTitle(view->name)));
    feedAnalysis(viewId);
}

void MainWindow::feedAnalysis(const QString& viewId)
{
    const AnalysisFeed feed = analysisFeeds_.value(viewId);
    analysisPanel_->setActiveResult(feed.viewer ? feed.dataset : nullptr, feed.datasetId, feed.frame,
                                    feed.viewer ? feed.viewer->scene() : nullptr);
}

void MainWindow::feedGauges(const QString& viewId)
{
    // The gauge series of the run shown in the active map window.
    const AnalysisFeed feed = analysisFeeds_.value(viewId);
    ResultDataset* dataset = feed.viewer ? feed.dataset : nullptr;
    const QString selectedPackage = dataset ? dataset->directory() : QString();
    // The same path/run can be replaced by another self-consistent package.
    // The panel deduplicates the full admitted identity, including its SHA.
    gaugeSeriesPackage_ = selectedPackage;
    if (dataset) gaugePanel_->loadRunPackage(selectedPackage, dataset->runId(), dataset->manifestSha256());
    else gaugePanel_->clearSeries(tr("Select a result package to view gauge series."));
}

bool MainWindow::saveCurrentProject(const bool saveAs)
{
    if (projectFileWork_) return false;
    const QScopedValueRollback<bool> working(projectFileWork_, true);
    QString path = project_->projectFilePath();
    ProjectStorageMode mode = project_->storageMode();
    const bool chooseStorage = saveAs || path.isEmpty();
    if (chooseStorage) {
        path = QFileDialog::getSaveFileName(
            this, tr("Save Project"), path,
            tr("Tsunami Project (*.tsunamiproj);;All Files (*)"));
        if (path.isEmpty()) return false;
        ProjectStorageDialog storage(mode, this);
        if (storage.exec() != QDialog::Accepted) return false;
        mode = storage.selectedMode();
    }
    // The camera of a map moved just now is saved with it.
    if (gridViewer_) gridViewer_->flushCamera();
    for (const auto& map : extraMaps_)
        if (map.viewer) map.viewer->flushCamera();
    QString error;
    WorkspaceDocument snapshot;
    bool cancelled = false;
    if (!project_->captureProjectSave(snapshot, &error, &cancelled)) {
        if (!cancelled) QMessageBox::warning(this, tr("Save Project Failed"), error);
        return false;
    }
    // With links only, computational meshes stay where they are (embedding copies
    // them with their tables). Say so before the user relies on it.
    if (chooseStorage) {
        QStringList linked = ProjectStorage::externalHybridOverlayLinks(snapshot, project_->projectFilePath(), mode);
        for (QString& link : linked) link = QDir::toNativeSeparators(link);
        if (!linked.isEmpty() &&
            QMessageBox::information(this, tr("Save Project"),
                tr("The project keeps links to these computational meshes:\n%1\n\n"
                   "Copy them with the project file, or save with input data, to open it on another computer.")
                    .arg(linked.join(QLatin1Char('\n'))),
                QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok) != QMessageBox::Ok)
            return false;
    }
    AsyncProjectStorage worker(snapshot, project_->projectFilePath(), path, mode,
                               nullptr, project_->sourceLifetime());
    if (ProjectStorage::sameFilePath(path, project_->projectFilePath()))
        worker.setExpectedRevision(project_->sourceRevision());
    if (!RunProjectStorage(worker, tr("Saving project…"), this)) {
        if (worker.cancellationRequested()) return false;
        QMessageBox::warning(
            this, tr("Save Project Failed"),
            tr("Could not save %1:\n%2").arg(path, worker.errorString()));
        return false;
    }
    if (!project_->publishProjectSave(snapshot, path, mode, &error, worker.writtenRevision(), &worker.writtenDocument())) {
        QMessageBox::warning(this, tr("Save Project Failed"), error);
        return false;
    }
    ApplicationStateRepository().recordRecentProjectPath(path);
    statusBar()->showMessage(project_->isDirty()
        ? tr("Project saved; newer workspace changes are still unsaved.") : tr("Project saved."), 10000);
    return true;
}

bool MainWindow::prepareCanonicalLaunch(ProjectMountLeaseSet& sourceLifetime)
{
    QString error;
    // A refused launch says why where Launch was pressed and in the status bar.
    const auto refuse = [this](const QString& reason) {
        const QString text = tr("The calculation was not started: %1")
            .arg(reason.isEmpty() ? tr("pending edits could not be applied.") : reason);
        simRunner_->reportLaunchProblem(text);
        statusBar()->showMessage(text, 20000);
        return false;
    };
    if (projectFileWork_) return refuse(tr("a project file operation is running."));
    if (!settleAuthoring(true,&error)) return refuse(error);
    updateModelPreparationState();
    if (project_->document().scenarioDraft()) {
        const auto capture=project_->captureScenarioEdit(&error);
        if (!capture) return refuse(error);
        QJsonObject canonical;
        if (!capture->document().scenarioDraft()->materialize(capture->document().scenarioAssets(),canonical,&error)) {
            return refuse(error);
        }
        // The adapter must use worker full numeric/source/provider admission.
        // This authoring capture is not an already-prepared solver input.
        const bool staged = sharedLaunch_ ? sharedLaunch_(capture,sourceLifetime,&error)
                                          : stageScenarioSnapshot(capture,sourceLifetime,&error);
        if (!staged) return refuse(error);
        return true;
    }
    // Older projects and repeated runs can still own an explicit RunConfig.
    // The runner validates and snapshots it through the ordinary input path.
    const auto profile = simRunner_->runProfile();
    if (profile.inputMode == RunInputMode::CanonicalConfig && profile.canonicalConfigPath.isEmpty()) {
        return refuse(tr("select a canonical RunConfig JSON."));
    }
    sourceLifetime=project_->sourceLifetime(); return true;
}

bool MainWindow::stageScenarioSnapshot(const std::shared_ptr<const ProjectAuthoringCapture>& capture,
                                       ProjectMountLeaseSet& sourceLifetime, QString* error)
{
    // The accepted scenario, exactly as captured, becomes an immutable RunConfig
    // named by its SHA-256 in the application's durable storage. The runner then
    // takes it like any explicit RunConfig: it snapshots it into the request and
    // admits its inputs, numerics and provider on its worker.
    const auto canonical = CanonicalScenarioCapture::fromAuthoring(capture, error);
    if (!canonical || !canonical->verifyIntegrity(error)) return false;
    const QString root = ApplicationStoragePaths::standard().durableRoot;
    const QDir directory(QDir(root).filePath(QStringLiteral("scenario-snapshots")));
    if (root.isEmpty() || !QDir().mkpath(directory.path())) {
        if (error) *error = tr("The application data folder is not writable.");
        return false;
    }
    const QByteArray& bytes = canonical->canonicalBytes();
    const QString name = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    const QString path = directory.filePath(name + QStringLiteral(".json"));
    QFile existing(path);
    if (existing.exists()) {
        if (!existing.open(QIODevice::ReadOnly) || existing.size() != bytes.size() || existing.readAll() != bytes) {
            if (error) *error = tr("The stored scenario snapshot %1 differs from its name; remove it.").arg(QDir::toNativeSeparators(path));
            return false;
        }
    } else {
        QSaveFile snapshot(path);
        snapshot.setDirectWriteFallback(false);
        if (!snapshot.open(QIODevice::WriteOnly) || snapshot.write(bytes) != bytes.size() || !snapshot.commit()) {
            if (error) *error = tr("The scenario snapshot cannot be written: %1").arg(snapshot.errorString());
            return false;
        }
    }
    simRunner_->useScenarioSnapshot(path);
    sourceLifetime = project_->sourceLifetime();
    return true;
}

bool MainWindow::openProjectPath(const QString& requestedPath)
{
    const QString path = WithoutUserLinks(requestedPath);
    if (projectFileWork_) return false;
    const QScopedValueRollback<bool> working(projectFileWork_, true);
    AsyncProjectStorage worker(path);
    if (!RunProjectStorage(worker, tr("Opening project…"), this)) {
        if (worker.cancellationRequested()) return false;
        QMessageBox::warning(this, tr("Error"),
            tr("Failed to open project: %1\n%2").arg(path, worker.errorString()));
        return false;
    }
    auto candidate = QSharedPointer<Project>::create();
    QString error;
    if (!candidate->adoptProjectStorage(path, worker.takeDocument(), &error, true)) {
        QMessageBox::warning(this, tr("Error"),
            tr("Failed to load project: %1\n%2").arg(path, error));
        return false;
    }
    ApplicationStateRepository().recordRecentProjectPath(path);
    showProjectWindow(candidate, candidate->views().front().id);
    return true;
}

void MainWindow::showProjectWindow(const QSharedPointer<Project>& project,
                                   const QString& viewId, const QString& repeatedFrom)
{
    MainWindow* window=nullptr;
    try { window=new MainWindow(project,viewId,nullptr,retirement_); }
    catch(const std::exception& error) { QMessageBox::warning(this,tr("Cannot open project view"),QString::fromUtf8(error.what()));return; }
    window->sharedLaunch_=sharedLaunch_;
    window->simRunner_->setRepeatedFrom(repeatedFrom);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    // An opened project shows all of its maps again, the main one in front.
    if (project->views().size() > 1 && viewId == project->views().front().id) {
        for (const WorkspaceViewState& view : project->views())
            if (view.id != viewId) window->openMapWindow(view.id);
        window->openMapWindow(viewId);
    }
    if (!project->bathymetryPath().isEmpty() && !project->gridDataset()->isLoaded())
        window->loadBathymetry(project->bathymetryPath());
}

void MainWindow::updateProjectInputState()
{
    const bool parametersAvailable = project_->parametersAvailable();
    const bool bathymetryAvailable = project_->bathymetryPath().isEmpty() ||
                                    project_->gridDataset()->isLoaded();
    paramEditor_->setEnabled(parametersAvailable);
    saveParAction_->setEnabled(parametersAvailable);
    simRunner_->setProjectInputsAvailable(parametersAvailable && bathymetryAvailable && !restoringRunInputs_);
    // An accepted project scenario is launched through its snapshot (stageScenarioSnapshot).
    simRunner_->setSharedScenarioAvailable(project_->document().scenarioDraft().has_value());
    if (runnerParameterPath_ != project_->parFilePath() ||
        runnerBathymetryPath_ != project_->bathymetryPath()) {
        runnerParameterPath_ = project_->parFilePath();
        runnerBathymetryPath_ = project_->bathymetryPath();
        simRunner_->setInputPaths(runnerParameterPath_, runnerBathymetryPath_);
    }
    const QStringList warnings = project_->loadWarnings();
    projectInputStatusLabel_->setVisible(!warnings.isEmpty());
    projectInputStatusLabel_->setToolTip(warnings.join(QStringLiteral("\n")));
    projectInputStatusLabel_->setText(tr(
        "Project inputs need attention (%1). <a href=\"repair\">Repair inputs...</a>")
        .arg(warnings.size()));
}

void MainWindow::repairProjectInputs()
{
    const QStringList warnings = project_->loadWarnings();
    QMessageBox dialog(this);
    dialog.setWindowTitle(tr("Repair Project Inputs"));
    dialog.setIcon(warnings.isEmpty() ? QMessageBox::Information : QMessageBox::Warning);
    dialog.setText(warnings.isEmpty()
        ? tr("Choose an input to replace in this project.")
        : warnings.join(QStringLiteral("\n\n")));
    dialog.setInformativeText(tr(
        "Import a parameter file to replace the project settings, or choose "
        "a replacement bathymetry file. Save the project after repairing its inputs."));
    dialog.setDetailedText(tr("Parameter import/export path: %1\nBathymetry: %2")
        .arg(project_->parFilePath(), project_->bathymetryPath()));
    auto* parameters = dialog.addButton(tr("Choose Parameter File..."), QMessageBox::ActionRole);
    auto* bathymetry = dialog.addButton(tr("Choose Bathymetry..."), QMessageBox::ActionRole);
    dialog.addButton(QMessageBox::Close);
    dialog.exec();
    if (dialog.clickedButton() == parameters) openParAction_->trigger();
    else if (dialog.clickedButton() == bathymetry) openBathAction_->trigger();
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
    if (closeDecisionsCommitted_) {
        if (closeAuthoringRevision_ == project_->authoringRevision() && closeViewEpoch_ == scenarioAuthoring_->viewEpoch()) {
            finishCommittedClose(event); return;
        }
        if(retirementCloseStarted_ && retirement_ && retirementView_.isValid()) {
            QString ignored;
            if(retirement_->cancelNonLastViewClose(retirementView_,closeSettlementGeneration_,&ignored))retirementCloseStarted_=false;
        }
        closeDecisionsCommitted_=false; setEnabled(true);
    }
    if (projectFileWork_ || scenarioAuthoring_->isBusy()) {
        event->ignore();
        return;
    }
    if (domainBuilder_->isBusy()) {
        event->ignore();
        if (closingAfterDomainWork_) return;
        if (QMessageBox::question(this, tr("Domain operation"),
                tr("Cancel the current domain operation and close this window?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        closingAfterDomainWork_ = true;
        domainBuilder_->cancelWork();
        return;
    }
    QString draftError;
    if (!settleAuthoring(false, &draftError)) {
        if (QMessageBox::warning(this, tr("Unapplied model edits"), draftError + tr("\nDiscard these pending edits and close?"),
                QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Discard) {
            event->ignore();
            return;
        }
        buildingEditor_->discardPendingEdits();
        domainBuilder_->discardPendingDraft();
        buildingMapController_->discardPendingEdits();
        domainMapController_->discardPendingEdits();
        analysisPanel_->restoreRecipe();
        scenarioEditor_->discardSharedPending();
    }
    if (!scenarioEditor_->prepareForClose()) {
        simRunner_->abortPendingClose();
        event->ignore();
        return;
    }
    // Save/Discard was explicitly settled for this window's close operation.
    // A subsequent project Save must not ask for the same scenario again.
    const QScopedValueRollback<bool> settled(scenarioSettledForClose_, true);
    if (!simRunner_->prepareForClose(this)) {
        event->ignore();
        return;
    }
    // The window geometry, docks and camera captured here stay with the
    // document, but by themselves they are no reason to ask about saving.
    const bool editedBeforeLayout = project_ && project_->isDirty();
    captureDocumentView();
    QString lastViewError;
    const bool lastActiveView=retirement_ ? retirement_->isLastActiveView(retirementView_,&lastViewError)
        : project_->openViewWindowCount()==1;
    if(!lastViewError.isEmpty()){statusBar()->showMessage(lastViewError,20000);event->ignore();return;}
    if (project_ && lastActiveView && editedBeforeLayout && project_->isDirty()) {
        const QMessageBox::StandardButton choice = QMessageBox::warning(
            this, tr("Unsaved Project"),
            tr("Save changes to %1 before closing the last window?")
                .arg(project_->name()),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Save);
        if (choice == QMessageBox::Cancel ||
            (choice == QMessageBox::Save && !saveCurrentProject(false))) {
            simRunner_->abortPendingClose();
            event->ignore();
            return;
        }
        if (choice == QMessageBox::Save && project_->isDirty()) {
            // A successful worker save publishes the captured snapshot. New
            // edits made while it was writing still belong to this window.
            simRunner_->abortPendingClose();
            statusBar()->showMessage(tr("The saved project has newer unsaved changes. Save them before closing."), 15000);
            event->ignore();
            return;
        }
    }
    closeDecisionsCommitted_=true;
    closeAuthoringRevision_=project_->authoringRevision();
    closeViewEpoch_=scenarioAuthoring_->viewEpoch();
    if (closeSettlementGeneration_ == std::numeric_limits<quint64>::max()) { event->ignore(); return; }
    const auto previous=closeSettlementGeneration_++;
    if (retirementCloseStarted_ && retirement_ &&
        !retirement_->renewViewClose(retirementView_,previous,closeSettlementGeneration_,&draftError)) {
        statusBar()->showMessage(draftError,20000); closeDecisionsCommitted_=false; event->ignore(); return;
    }
    finishCommittedClose(event);
}

bool MainWindow::finishCommittedClose(QCloseEvent* event)
{
    if (retirement_ && retirementView_.isValid()) {
        QString error;
        const auto disposition=retirement_->beginViewClose(retirementView_,closeSettlementGeneration_,&error);
        if (disposition==ApplicationRetirementCoordinator::CloseDisposition::Refused) {
            statusBar()->showMessage(error,20000); event->ignore(); return false;
        }
        retirementCloseStarted_=true;
        if (disposition==ApplicationRetirementCoordinator::CloseDisposition::Waiting) {
            setEnabled(false); event->ignore(); return false;
        }
        if (!retirement_->completeViewClose(retirementView_,closeSettlementGeneration_,&error)) {
            statusBar()->showMessage(error,20000); event->ignore(); return false;
        }
    }
    saveLayout(); event->accept(); return true;
}

bool MainWindow::settleAuthoring(bool allWindows, QString* error)
{
    // All model/map forms contribute values to the SAME compound transaction.
    if (!scenarioAuthoring_->settleAndWait(this,error)) return false;
    QList<QPointer<MainWindow>> windows;
    if(allWindows){
        for(auto* widget:QApplication::topLevelWidgets())
            if(auto* window=qobject_cast<MainWindow*>(widget);window && window->project_==project_)windows.append(window);
    }else windows.append(this);
    // Per-view analysis presentation is settled only after authoring succeeds.
    for(const auto& window:windows)if(window && !window->analysisPanel_->commitPendingRecipe(error))return false;
    return true;
}
bool MainWindow::settleModelDrafts(bool allWindows, QString* error)
{ return settleAuthoring(allWindows,error); }
bool MainWindow::settleModelForms(bool allWindows, QString* error)
{ return settleAuthoring(allWindows,error); }

void MainWindow::updateModelPreparationState()
{
    simRunner_->setModelIdentity(project_->currentModelId(), ProjectNode::DisplayModelName(project_->document().currentModel()));
    simRunner_->setModelDraft(project_->modelDraft());
    simRunner_->setModelPreparationError({});
    if (project_->runProfile().inputMode == RunInputMode::LegacyParameters &&
        project_->gridDataset()->isLoaded() &&
        project_->gridDataset()->rasterImportOptions() != project_->rasterImportOptionsForPath(project_->bathymetryPath()))
        simRunner_->setModelPreparationError(tr("Source interpretation changed. Preview the source raster again before running."));
}

void MainWindow::updateDomainToolchain()
{
    domainBuilder_->setApplicationOwnedOutput(project_->runProfile().engine == RunEngine::SolverLibrary);
    const auto isConsolidated = [](const QString& path) {
        const QString name = QFileInfo(path).fileName();
        return name.compare(QStringLiteral("tsunami-cpu.exe"), Qt::CaseInsensitive) == 0 ||
            name == QStringLiteral("tsunami-cpu");
    };
    const auto& selected = project_->document().runProfile().toolchain;
    QString runner = isConsolidated(selected.runnerExecutable) ? selected.runnerExecutable
        : isConsolidated(selected.backendExecutable) ? selected.backendExecutable : QString{};
    if (runner.isEmpty()) {
        const auto tools = InstalledToolchainDiscovery::discover({}, QCoreApplication::applicationDirPath());
        if (isConsolidated(tools.runnerExecutable)) runner = tools.runnerExecutable;
    }
    domainBuilder_->setToolPath(runner);
}

void MainWindow::connectModules()
{
    updateDomainToolchain();
    domainBuilder_->setSharedAuthoringCommit([this](QString* error){return scenarioAuthoring_->settleAndWait(this,error);});
    if (project_->modelDraft().domainPreparation.isEmpty())
        domainBuilder_->setInputPath(project_->bathymetryPath());
    domainBuilder_->setProject(project_.data());
    using Terrain = ScenarioModelEdit::Terrain;
    auto attachModel=[this](auto* form, Terrain terrain = Terrain::Independent) {
        form->setSharedAuthoringCommit([this](QString* error){return scenarioAuthoring_->settleAndWait(this,error);});
        QString error;
        const bool attached=scenarioAuthoring_->registerModelView(form,
            [form,terrain](ScenarioModelEdit& edit,QString* problem){
                if(!form->capturePendingModel(edit.base,edit.proposed,problem))return false;
                edit.generation=form->authoringEditGeneration();
                edit.terrain = terrain;
                return true;
            },[form]{return form->authoringEditGeneration();},
            [form](const ModelDraft& accepted){form->acceptSharedModel(accepted);},&error);
        if(!attached)throw std::runtime_error(error.toStdString());
    };
    attachModel(domainBuilder_);attachModel(buildingEditor_);
    attachModel(domainMapController_, Terrain::Source);
    attachModel(buildingMapController_, Terrain::SourceOrPrepared);
    connect(domainBuilder_,&DomainBuilderWidget::pendingDraftChanged,scenarioAuthoring_,[this]{scenarioAuthoring_->noteViewEdit();});
    connect(buildingEditor_,&BuildingEditor::pendingEditsChanged,scenarioAuthoring_,[this]{scenarioAuthoring_->noteViewEdit();});
    connect(domainMapController_,&DomainMapController::pendingEditsChanged,scenarioAuthoring_,[this]{scenarioAuthoring_->noteViewEdit();});
    connect(buildingMapController_,&BuildingMapController::pendingEditsChanged,scenarioAuthoring_,[this]{scenarioAuthoring_->noteViewEdit();});
    connect(project_.data(), &Project::modelDraftChanged, this, &MainWindow::updateModelPreparationState);
    connect(project_.data(), &Project::currentModelChanged, this, [this](const QString& id) {
        if (!project_->takeModelTerrainLoadRequest()) return;
        QTimer::singleShot(0, this, [this, id, revision = project_->authoringRevision()] {
            if (project_->currentModelId() == id && project_->authoringRevision() == revision)
                loadBathymetry(project_->bathymetryPath(), false, {}, false, true);
        });
    });
    updateModelPreparationState();
    connect(domainBuilder_, &DomainBuilderWidget::gridOpenRequested, this,
            [this](const QString& path) { loadBathymetry(path, false, RasterImportOptions{}); });
    connect(domainBuilder_, &DomainBuilderWidget::sourcePreviewRequested, this,
            [this](const QString& path, const RasterImportOptions& options) { loadBathymetry(path, false, options); });
    connect(domainBuilder_, &DomainBuilderWidget::scenarioCreated, this, [this](const QString& path) {
        if (!scenarioEditor_->prepareForClose()) return;
        QString error;
        if (!scenarioEditor_->openConfig(path, &error)) {
            statusBar()->showMessage(tr("Cannot open generated scenario: %1").arg(error), 15000);
            return;
        }
        objectTree_->selectModelObject(ObjectTreeWidget::ModelObject::Scenario);
        showProperties(PropertiesPage::Scenario);
    });
    connect(domainBuilder_, &DomainBuilderWidget::workFinished, this, [this]() {
        if (!closingAfterDomainWork_) return;
        closingAfterDomainWork_ = false;
        QTimer::singleShot(0, this, &MainWindow::close);
    });
    disconnect(simRunner_, &SimulationRunnerWidget::simulationFinished,
               this, &MainWindow::onSimulationFinished);

    auto* params = paramEditor_->parameterSet();
    paramEditor_->setGridDataset(project_->gridDataset());
    gridViewer_->setParameterSet(params); // no filename = no tree item yet
    simRunner_->setParameterSet(params);
    simRunner_->setInputPaths(project_->parFilePath(), project_->bathymetryPath());

    gridViewer_->setTileProvider(tileProvider_);
    gridViewer_->bindWorkspace(project_.data(), viewId_);
    objectTree_->bind(project_.data(), viewId_);
    layerList_->bind(project_.data(), viewId_);

    connect(simRunner_, &SimulationRunnerWidget::simulationFinished,
            this, &MainWindow::onSimulationFinished);
    connect(simRunner_, &SimulationRunnerWidget::prepareLaunch, this, [this](bool* allowed, ProjectMountLeaseSet* sourceLifetime) {
        if (allowed && *allowed && sourceLifetime) *allowed = prepareCanonicalLaunch(*sourceLifetime);
    }, Qt::DirectConnection);
    connect(simRunner_, &SimulationRunnerWidget::closeReady, this, &MainWindow::close);
    connect(simRunner_, &SimulationRunnerWidget::openResultRequested,
            this, [this](const QString& path, const QString& id) { openResultPackage(path, id); });
    connect(simRunner_, &SimulationRunnerWidget::openVerifiedSolverResultRequested, this,
            [this](const QString& path, const QString& id, const QString& sha) { openResultPackage(path, id, sha); });
    connect(simRunner_, &SimulationRunnerWidget::solverRunDraftRequested, this,
            [this](ProjectStorageDocument storage, const QString& repeatedFrom) {
        auto draft = QSharedPointer<Project>::create();
        QString error;
        if (!draft->adoptProjectDraft(std::move(storage), &error, true)) {
            statusBar()->showMessage(tr("Cannot restore run inputs: %1").arg(error), 15000);
            return;
        }
        showProjectWindow(draft, draft->views().front().id, repeatedFrom);
    });
    connect(simRunner_, &SimulationRunnerWidget::restoreRunInputsRequested, this, &MainWindow::restoreRunInputs);
    connect(simRunner_, &SimulationRunnerWidget::restoreRunRequested, this,
            [this](const RunProfile& profile, const QList<GaugeDefinition>& gauges, const QString& par, const QString& bath) {
        // Applied with the inputs, or not at all (finishRunRestore).
        finishRunRestore(false);
        pendingRunProfile_ = profile;
        pendingRunGauges_ = gauges;
        restoreRunInputs(par, bath);
    });
    simRunner_->setRunProfile(project_->document().runProfile());
    gaugePanel_->setPoints(project_->document().gauges());
    gaugePanel_->setSampleIntervalSteps(project_->document().runProfile().gaugeSampleIntervalSteps);
    simRunner_->setGauges(project_->document().gauges());
    gridViewer_->mapTools()->setGauges(project_->document().gauges());
    gridViewer_->mapTools()->setAnnotations(project_->document().annotations());
    connect(simRunner_, &SimulationRunnerWidget::runProfileChanged, this,
            [this](const RunProfile& profile) { project_->setRunProfile(profile); });
    connect(simRunner_, &SimulationRunnerWidget::restoreRunGaugesRequested, this,
            [this](const QList<GaugeDefinition>& gauges) { project_->setGauges(gauges); });
    connect(gaugePanel_, &GaugePanel::pointsChanged, this,
            [this]() { project_->setGauges(gaugePanel_->points()); });
    connect(gaugePanel_, &GaugePanel::sampleIntervalChanged, this, [this](quint64 interval) {
        auto profile = project_->document().runProfile();
        profile.gaugeSampleIntervalSteps = interval;
        project_->setRunProfile(profile);
    });
    // A point is placed in the active map window (each has its own tools).
    connect(gaugePanel_, &GaugePanel::pointPlacementRequested, this,
            [this] { activeViewer()->mapTools()->startGaugePlacement(); });
    connect(gridViewer_->mapTools(), &WorkspaceMapTools::gaugePlaced,
            this, [this](double x, double y) { gaugePanel_->addPoint(x, y); });
    connect(gridViewer_->mapTools(), &WorkspaceMapTools::annotationsChanged, this,
            [this](const QList<WorkspaceAnnotation>& annotations) { project_->setAnnotations(annotations); });
    // The profile line belongs to the map it is drawn in; the panel edits that of its map.
    connect(gridViewer_->mapTools(), &WorkspaceMapTools::profilePolylineChanged, this,
            [this](const QVector<QPointF>& points) { project_->setProfilePolyline(viewId_, points); });
    connect(analysisPanel_, &AnalysisPanel::profilePolylineChanged, this,
            [this](const QVector<QPointF>& points) { project_->setProfilePolyline(analysisPanel_->viewId(), points); });
    connect(gridViewer_, &GridViewerWidget::cameraChanged, this,
            [this](const QPointF& center, double zoom) {
        if (const auto* view = project_->view(viewId_)) {
            auto camera = view->camera;
            camera.centerX = center.x(); camera.centerY = center.y(); camera.zoom = zoom;
            project_->setViewCamera(viewId_, camera);
        }
    });
    connect(gridViewer_, &GridViewerWidget::cameraMoving, this,
            [this](const QPointF& center, double zoom) { followMovingCamera(viewId_, center, zoom); });
    connect(scenarioEditor_,&ScenarioEditor::exportRequested,this,[this] {
        QString error;
        if (!settleAuthoring(true,&error)) { statusBar()->showMessage(error,20000); return; }
        const auto capture=project_->captureScenarioEdit(&error);
        if (capture) emit canonicalExportRequested(capture);
        else statusBar()->showMessage(error,20000);
    });
    connect(project_.data(), &Project::projectChanged, this, [this]() {
        const auto& document = project_->document();
        updateDomainToolchain();
        if (simRunner_->runProfile().toJson() != document.runProfile().toJson())
            simRunner_->setRunProfile(document.runProfile());
        simRunner_->setGauges(document.gauges());
        gaugePanel_->setPoints(document.gauges());
        gaugePanel_->setSampleIntervalSteps(document.runProfile().gaugeSampleIntervalSteps);
        gridViewer_->mapTools()->setGauges(document.gauges());
        gridViewer_->mapTools()->setAnnotations(document.annotations());
        updateScenarioEditor();
        updateModelPreparationState();
    });

    connect(params, &ParameterSet::parameterChanged, this, [this]() {
        if (!project_->gridDataset()->isLoaded() || project_->layerPresentationDeferred()) return;
        gridViewer_->scene()->rebuildRaster();
        for (const MapWindow& map : extraMaps_) if (map.viewer) map.viewer->scene()->rebuildRaster();
    });
}

void MainWindow::followMovingCamera(const QString& viewId, const QPointF& center, const double zoom)
{
    const auto* source = project_->view(viewId);
    if (!source || !source->camera.synchronized || source->camera.synchronizationGroup.isEmpty()) return;
    const auto follow = [&](const QString& targetId, GridViewerWidget* viewer) {
        if (targetId == viewId || !viewer) return;
        const auto* target = project_->view(targetId);
        if (!target || !target->camera.synchronized ||
            target->camera.synchronizationGroup != source->camera.synchronizationGroup) return;
        viewer->restoreView(center, zoom);
    };
    follow(viewId_, gridViewer_);
    for (const MapWindow& map : extraMaps_) follow(map.viewId, map.viewer);
}

void MainWindow::loadBathymetry(const QString& requestedPath, bool restoreParameters,
    const std::optional<RasterImportOptions>& overrideOptions, const bool repairSourceBinding, const bool modelTerrain)
{
    const QString path = WithoutUserLinks(requestedPath);
    const auto io = project_ ? project_->ioRetirementGroup() : QSharedPointer<QtThreadRetirementGroup>{};
    if (!io || !io->isAdmissionOpen()) {
        statusBar()->showMessage(tr("Terrain loading is unavailable while this workspace closes."), 15000); return;
    }
    QString pendingError;
    if (!modelTerrain && !settleModelDrafts(true, &pendingError)) {
        statusBar()->showMessage(tr("Terrain replacement blocked: %1").arg(pendingError), 15000);
        return;
    }
    if (gridLoader_) {
        gridLoader_->cancel();
        gridLoader_->disconnect(this);
        io->releaseAfterExit(gridLoader_);
        gridLoader_.clear();
    }
    if (!restoreParameters) {
        pendingRunParameters_ = {};
        pendingRunParameterPath_.clear();
        restoringRunInputs_ = false;
        updateProjectInputState();
        finishRunRestore(false);   // another terrain replaces the restore
    }
    project_->beginSharedDataChange();
    auto* grid = project_->gridDataset();
    const QSharedPointer<Project> currentProject = project_;
    const quint64 generation = currentProject->beginGridLoad();
    if (!generation) {
        project_->finishSharedDataChange();
        statusBar()->showMessage(tr("The terrain request counter is exhausted. Reopen the project."), 15000); return;
    }
    auto publication = currentProject->captureGridPublication(generation);
    if (!publication.isValid()) {
        project_->finishSharedDataChange();
        statusBar()->showMessage(tr("Terrain publication requires the current registered source owner."), 15000); return;
    }
    gridLoaderGeneration_ = generation;
    const auto options = overrideOptions.value_or(project_->rasterImportOptionsForCapturedPath(path));
    const auto repairBaseline = project_->modelDraft().domainPreparation;
    const QString previousPath = project_->bathymetryPath();
    auto* stagedGrid = repairSourceBinding ? new GridDataset(this) : nullptr;

    const QPointer<ScenarioAuthoringCoordinator> authoring = scenarioAuthoring_;
    auto* loader = new AsyncGridLoader(
        stagedGrid ? stagedGrid : grid, path,
        AsyncGridLoader::Auto,
        nullptr, [currentProject, generation, path, options, repairSourceBinding, repairBaseline, previousPath, publication, authoring]() {
            // A repair read before a model edit is being applied (from any window)
            // is older than that edit: it must not slip in while it settles.
            return currentProject->isCurrentGridPublication(publication) &&
                (repairSourceBinding
                    ? currentProject->modelDraft().domainPreparation == repairBaseline &&
                        currentProject->bathymetryPath() == previousPath && !(authoring && authoring->isBusy())
                    : currentProject->rasterImportOptionsForCapturedPath(path) == options);
        }, options);
    if (stagedGrid) stagedGrid->setParent(loader);
    QString admissionError;
    if (!io->adoptBeforeStart(loader, QtThreadRetirementGroup::Kind::Grid,
            [loader] { loader->cancel(); }, &admissionError)) {
        loader->deleteLater(); project_->finishSharedDataChange();
        statusBar()->showMessage(admissionError, 15000); return;
    }
    gridLoader_ = loader;
    // A request superseded (by any window) before the I/O owner started it is
    // released unstarted and never reports loadFinished: stop waiting for it.
    connect(loader, &QObject::destroyed, this, [this] {
        if (gridLoader_ || !loadingPackage_.isEmpty() || loadingLabel_->isHidden()) return;
        loadingLabel_->hide(); loadingProgress_->hide(); cancelLoadingButton_->hide();
        statusBar()->showMessage(tr("Terrain loading was superseded by a newer request."), 10000);
    });
    loadingLabel_->setText(tr("Reading bathymetry"));
    loadingProgress_->setRange(0, 1000);
    loadingProgress_->setValue(0);
    loadingLabel_->show(); loadingProgress_->show(); cancelLoadingButton_->show();
    connect(loader, &AsyncGridLoader::loadProgressBytes, this,
            [this, loader](qint64 done, qint64 total) {
        if (gridLoader_ != loader) return;
        loadingProgress_->setValue(total > 0 ? static_cast<int>(
            static_cast<double>(done) / static_cast<double>(total) * 1000.0) : 0);
    });

    statusBar()->showMessage(tr("Loading bathymetry: %1...").arg(path));

    connect(loader, &AsyncGridLoader::loadFinished, this,
            [this, observed = QPointer<MainWindow>(this), loader, path, currentProject, generation, stagedGrid, repairBaseline, previousPath, io, publication, modelTerrain](bool ok) {
        io->afterNativeExit(loader, [this, observed, loader, path, currentProject, generation, stagedGrid, repairBaseline, previousPath, io, publication, ok, modelTerrain]() mutable {
            const auto current = [&] {
                return observed && project_ == currentProject && currentProject->isCurrentGridPublication(publication);
            };
            if (!observed) return;
            io->releaseAfterExit(loader);
            if (project_ != currentProject || gridLoader_ != loader) return;
            gridLoader_.clear();
            loadingLabel_->hide(); loadingProgress_->hide(); cancelLoadingButton_->hide();
            restoringRunInputs_ = false;
            if (!current()) {
                pendingRunParameters_ = {};
                pendingRunParameterPath_.clear();
                updateProjectInputState();
                finishRunRestore(false);
                return;
            }

            if (ok) {
                const auto presentation = currentProject->deferLayerPresentation();
                if (stagedGrid) {
                    if (project_->modelDraft().domainPreparation != repairBaseline || project_->bathymetryPath() != previousPath) {
                        project_->finishSharedDataChange();
                        if (!current()) return;
                        statusBar()->showMessage(tr("Terrain repair cancelled because its source binding changed."), 15000);
                        return;
                    }
                    if (!repairBaseline.isEmpty() && ProjectStorage::sameFilePath(
                            repairBaseline.value(QStringLiteral("source_path")).toString(), previousPath)) {
                        auto repaired = repairBaseline;
                        repaired.insert(QStringLiteral("source_path"), path);
                        repaired.insert(QStringLiteral("prepared_manifest_path"), QString());
                        QString error;
                        const auto repairedPublication = currentProject->commitGridModelState(repaired, publication, &error);
                        if (!repairedPublication.isValid()) {
                            if (!current()) return;
                            project_->finishSharedDataChange();
                            if (!current()) return;
                            statusBar()->showMessage(tr("Terrain repair could not be applied: %1").arg(error), 20000);
                            return;
                        }
                        publication = repairedPublication;
                        if (!current()) return;
                    }
                    auto parsed = stagedGrid->takeParsedData();
                    if (!current()) return;
                    project_->gridDataset()->applyParsedData(std::move(parsed));
                    if (!current()) return;
                }
                if (!pendingRunParameters_.isEmpty()) {
                    publication = currentProject->commitGridParameters(pendingRunParameters_, publication);
                    if (!current()) return;
                    publication = currentProject->commitGridParameterPath(pendingRunParameterPath_, publication);
                    if (!current()) return;
                    pendingRunParameters_ = {};
                    pendingRunParameterPath_.clear();
                }
                restoringRunInputs_ = false;
                if (!modelTerrain) publication = currentProject->commitGridSourcePath(path, publication);
                if (!current()) return;
                simRunner_->setInputPaths(project_->parFilePath(), project_->bathymetryPath());
                if (!current()) return;
                project_->finishSharedDataChange();
                if (!current()) return;
                finishRunRestore(true);   // the run's profile and gauges with its inputs
                statusBar()->showMessage(tr("Loaded: %1 (%2x%3)")
                    .arg(path)
                    .arg(project_->gridDataset()->rows())
                    .arg(project_->gridDataset()->cols()));
            } else {
                pendingRunParameters_ = {};
                pendingRunParameterPath_.clear();
                finishRunRestore(false);
                project_->finishSharedDataChange();
                if (!current()) return;
                statusBar()->showMessage(tr("Failed to load: %1").arg(path));
                if (!loader->errorString().contains(QStringLiteral("cancel"), Qt::CaseInsensitive))
                    QMessageBox::warning(this, tr("Error"),
                    tr("Failed to load bathymetry file: %1\n%2")
                        .arg(path, loader->errorString()));
            }
        });
    });

    if (!io->requestStart(loader, &admissionError)) {
        io->releaseAfterExit(loader); gridLoader_.clear(); restoringRunInputs_ = false;
        pendingRunParameters_ = {}; pendingRunParameterPath_.clear(); finishRunRestore(false);
        loadingLabel_->hide(); loadingProgress_->hide(); cancelLoadingButton_->hide();
        project_->finishSharedDataChange(); updateProjectInputState(); statusBar()->showMessage(admissionError, 15000);
    }
}

bool MainWindow::exportBathymetryHdf5(const QString& path, QString* error, bool* cancelled)
{
    if (error) error->clear();
    if (cancelled) *cancelled = false;
    if (projectFileWork_) {
        if (error) *error = tr("Another project file operation is active.");
        return false;
    }
    if (!AnalysisExport::validateDestination(path, error)) return false;
    auto* grid = project_->gridDataset();
    if (!grid->isLoaded()) {
        if (error) *error = tr("Load a bathymetry grid before exporting HDF5.");
        return false;
    }
    const QScopedValueRollback<bool> working(projectFileWork_, true);
    const auto snapshot = grid->sharedData();
    Hdf5RasterMetadata metadata;
    metadata.rows = grid->rows(); metadata.columns = grid->cols();
    metadata.georeferenced = grid->isGeoreferenced();
    metadata.xllCorner = grid->xllCorner(); metadata.yllCorner = grid->yllCorner();
    metadata.cellSize = grid->cellSize(); metadata.nodataValue = grid->nodataValue();
    QProgressDialog progress(tr("Exporting bathymetry as HDF5…"), tr("Cancel"), 0, 1000, this);
    progress.setObjectName(QStringLiteral("hdf5RasterExportProgress"));
    progress.setWindowModality(Qt::ApplicationModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    const QPointer<QProgressDialog> target(&progress);
    std::atomic_bool cancelRequested{false};
    bool success = false;
    QString failure;
    QEventLoop loop;
    auto worker = std::unique_ptr<QThread>(QThread::create([&success, &failure, &cancelRequested, target, snapshot, metadata, path] {
        QElapsedTimer timer;
        timer.start();
        qint64 lastReport = -50;
        const LoadControl control{[&cancelRequested] { return cancelRequested.load(); },
            [target, &timer, &lastReport](const LoadProgress& value) {
                if (timer.elapsed() - lastReport < 50) return;
                lastReport = timer.elapsed();
                if (target) QMetaObject::invokeMethod(target.data(), [target, value] {
                    if (target) target->setValue(value.bytesTotal ? static_cast<int>(std::min(1000.0,
                        1000.0 * static_cast<double>(value.bytesCompleted) / static_cast<double>(value.bytesTotal))) : 0);
                }, Qt::QueuedConnection);
            }};
        success = Hdf5Raster::write(path, metadata, [snapshot](int row, int column, int count, double* output) {
            if (!snapshot || row < 0 || static_cast<std::size_t>(row) >= snapshot->size()) return false;
            const auto& values = (*snapshot)[static_cast<std::size_t>(row)];
            if (column < 0 || static_cast<std::size_t>(column) > values.size() ||
                static_cast<std::size_t>(count) > values.size() - static_cast<std::size_t>(column)) return false;
            std::copy_n(values.cbegin() + column, count, output);
            return true;
        }, &failure, control);
    }));
    connect(worker.get(), &QThread::finished, &loop, &QEventLoop::quit);
    const auto cancelConnection = connect(&progress, &QProgressDialog::canceled, this,
        [&cancelRequested] { cancelRequested.store(true); });
    progress.show();
    worker->start();
    if (worker->isRunning()) loop.exec();
    worker->wait();
    disconnect(cancelConnection);
    progress.close();
    if (cancelled) *cancelled = cancelRequested.load() && !success;
    if (!success && error) *error = failure;
    if (success) statusBar()->showMessage(tr("HDF5 bathymetry exported: %1").arg(path), 10000);
    return success;
}

void MainWindow::openResultPackage(const QString& requestedPath, const QString& runId,
                                  const QString& expectedManifestSha256, const QString& targetViewId)
{
    const QString path = WithoutUserLinks(requestedPath);
    // Shown and selected in the map window it is opened from, not in the others.
    if (!targetViewId.isEmpty() && !project_->view(targetViewId)) {
        statusBar()->showMessage(tr("The map the results were meant for is closed; nothing was opened."), 15000);
        return;
    }
    const QString key = QFileInfo(path).absoluteFilePath();
    const bool waiting = packageTargetViews_.contains(key);
    if (!waiting) packageTargetViews_.insert(key, targetViewId.isEmpty() ? activeViewId() : targetViewId);
    project_->clearResultPackageError(path);
    QString error;
    if (!project_->requestResultPackage(path, runId, true, &error, expectedManifestSha256,
                                        packageTargetViews_.value(key))) {
        if (!waiting) packageTargetViews_.remove(key);
        statusBar()->showMessage(tr("Cannot load results: %1").arg(error), 15000);
        return;
    }
}

void MainWindow::loadTreeObjects(const QString& targetId, const QStringList& paths)
{
    const auto type = ProjectNode::ContainerType(project_->document(), targetId);
    const auto report = [this](const QString& message) { statusBar()->showMessage(message, 15000); };
    if (paths.isEmpty() && (type == ProjectObjectType::Gauges || type == ProjectObjectType::Labels)) {
        placeTreeMapObject(targetId, type == ProjectObjectType::Gauges);
        return;
    }

    ApplicationStateRepository state;
    auto directory = PersistentDialogDirectory::ResultDirectory;
    QString title;
    QString filter;
    QStringList extensions;
    switch (type) {
    case ProjectObjectType::Terrain:
        directory = PersistentDialogDirectory::Bathymetry;
        title = tr("Open Bathymetry");
        filter = tr("Grid Files (*.asc *.grd *.z *.h5 *.hdf5);;All Files (*)");
        extensions = {QStringLiteral("asc"), QStringLiteral("grd"), QStringLiteral("z"),
                      QStringLiteral("h5"), QStringLiteral("hdf5")};
        break;
    case ProjectObjectType::Parameters:
        directory = PersistentDialogDirectory::Parameters;
        title = tr("Open Parameter File");
        filter = tr("Parameter Files (*.par);;All Files (*)");
        extensions = {QStringLiteral("par")};
        break;
    case ProjectObjectType::Results:
        title = tr("Open Result Package");
        break;
    case ProjectObjectType::Hybrid:
        title = tr("Open Computational Mesh");
        filter = tr("Computational mesh (*.json);;All Files (*)");
        extensions = {QStringLiteral("json")};
        break;
    default:
        report(tr("This node does not load files."));
        return;
    }
    const auto project = project_;
    const bool dialog = paths.isEmpty();
    QStringList selected = paths;
    if (dialog) {
        const QString path = type == ProjectObjectType::Results
            ? QFileDialog::getExistingDirectory(this, title, state.lastDirectory(directory))
            : QFileDialog::getOpenFileName(this, title, state.lastDirectory(directory), filter);
        if (path.isEmpty() || project_ != project) return;
        selected = {path};
    }
    if (selected.size() > 1 && (type == ProjectObjectType::Terrain || type == ProjectObjectType::Parameters)) {
        report(tr("Open one terrain or parameter file at a time."));
        return;
    }

    QStringList admitted;
    const auto hasManifest = [](const QString& folder) {
        return QFileInfo(QDir(folder).filePath(QStringLiteral("run_manifest.json"))).isFile();
    };
    for (QString& path : selected) {
        path = WithoutUserLinks(path);
        const QFileInfo info(path);
        const QString suffix = info.suffix().toLower();
        if (type == ProjectObjectType::Terrain &&
            (suffix == QLatin1String("tif") || suffix == QLatin1String("tiff"))) {
            report(tr("The terrain loader does not support GeoTIFF. Open an ASC, Z or HDF5 raster."));
            return;
        }
        if (type == ProjectObjectType::Results && info.isDir()) {
            QStringList packages;
            const QDir folder(path);
            if (hasManifest(path)) packages.append(info.absoluteFilePath());
            else if (info.fileName().compare(QStringLiteral("results"), Qt::CaseInsensitive) == 0 &&
                     hasManifest(info.absolutePath())) packages.append(info.absolutePath());
            else
                for (const QFileInfo& entry : folder.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase))
                    if (hasManifest(entry.absoluteFilePath())) packages.append(WithoutUserLinks(entry.absoluteFilePath()));
            if (!packages.isEmpty()) {
                admitted.append(packages);
                continue;
            }
        } else if (type != ProjectObjectType::Results && info.isFile() && (dialog || extensions.contains(suffix))) {
            admitted.append(info.absoluteFilePath());
            continue;
        }
        report(tr("%1 cannot be opened in this data type.").arg(QDir::toNativeSeparators(path)));
        return;
    }
    admitted.removeDuplicates();
    if (dialog) state.setLastDirectory(directory, type == ProjectObjectType::Results
        ? selected.front() : QFileInfo(selected.front()).absolutePath());
    const auto destination = project_->targetObjectLoad(targetId);
    for (const QString& path : std::as_const(admitted)) {
        if (type == ProjectObjectType::Terrain) {
            loadBathymetry(path);
        } else if (type == ProjectObjectType::Results) {
            openResultPackage(path);
        } else if (type == ProjectObjectType::Hybrid) {
            QString error;
            auto overlay = LoadHybridOverlay(path, &error);
            if (!overlay) {
                report(tr("Cannot load computational mesh: %1").arg(error));
                continue;
            }
            const QString name = overlay->title.isEmpty() ? QFileInfo(path).completeBaseName() : overlay->title;
            if (project_->addMapOverlayLayers(path, name, &error).isEmpty())
                report(tr("Cannot load computational mesh: %1").arg(error));
        } else if (paramEditor_) {
            QString error;
            if (!paramEditor_->loadFromFile(path, &error)) {
                report(tr("Could not load %1:\n%2").arg(path, error));
                continue;
            }
            project_->setParFilePath(path);
            auto* params = paramEditor_->parameterSet();
            gridViewer_->setParameterSet(params, QFileInfo(path).fileName());
            simRunner_->setParameterSet(params);
            simRunner_->setInputPaths(project_->parFilePath(), project_->bathymetryPath());
            if (project_->gridDataset()->isLoaded()) gridViewer_->scene()->rebuildRaster();
        }
    }
}

void MainWindow::placeTreeMapObject(const QString& targetId, const bool gauge)
{
    if (treeMapPlacement_) {
        delete treeMapPlacement_.data();
        treeMapPlacement_.clear();
    }
    WorkspaceMapTools* tools = activeViewer()->mapTools();
    if (gauge) tools->startGaugePlacement();
    else tools->startAnnotationPlacement();
    if (!tools->toolActive()) return;

    // The existing map tools create the shared layer on the first successful click.
    // Leaving the tool (including Esc) releases this placement after its current event.
    auto* placement = new QObject(tools);
    treeMapPlacement_ = placement;
    const QString id = gauge ? QStringLiteral("gauges") : QStringLiteral("annotations");
    const auto project = project_;
    const qsizetype previousCount = gauge ? project->document().gauges().size() : project->document().annotations().size();
    const auto move = [this, project, targetId, id, gauge, previousCount, placement] {
        placement->deleteLater();
        const qsizetype count = gauge ? project->document().gauges().size() : project->document().annotations().size();
        if (project_ != project || count <= previousCount) return;
        QString error;
        if (!project->moveObjects({id}, targetId, &error)) statusBar()->showMessage(error, 15000);
    };
    if (gauge) connect(tools, &WorkspaceMapTools::gaugePlaced, placement, move);
    else connect(tools, &WorkspaceMapTools::annotationsChanged, placement, move);
    connect(tools, &WorkspaceMapTools::toolStateChanged, placement, [tools, placement] {
        if (!tools->toolActive()) placement->deleteLater();
    });
}

void MainWindow::restoreRunInputs(const QString& par, const QString& bath)
{
    // A second restore can fail before it ever starts a replacement grid.
    // Do not leave the first restore's queued publication alive.
    if (gridLoader_) gridLoader_->cancel();
    restoringRunInputs_ = true;
    updateProjectInputState();
    pendingRunParameters_ = {};
    pendingRunParameterPath_.clear();
    QString error;
    ParameterSet candidate;
    if (!candidate.loadFromFile(par, &error)) {
        restoringRunInputs_ = false;
        updateProjectInputState();
        finishRunRestore(false);
        statusBar()->showMessage(tr("Could not restore run inputs: %1").arg(error), 15000);
        return;
    }
    pendingRunParameters_ = candidate.toSnapshot();
    pendingRunParameterPath_ = par;
    if (!bath.isEmpty()) loadBathymetry(bath, true);
    else {
        project_->parameterSet()->applySnapshot(pendingRunParameters_);
        project_->setParFilePath(pendingRunParameterPath_);
        pendingRunParameters_ = {};
        pendingRunParameterPath_.clear();
        restoringRunInputs_ = false;
        updateProjectInputState();
        finishRunRestore(true);
    }
}

void MainWindow::finishRunRestore(const bool applied)
{
    const auto profile = std::exchange(pendingRunProfile_, std::nullopt);
    const auto gauges = std::exchange(pendingRunGauges_, std::nullopt);
    if (!profile && !gauges) return;
    if (applied) {
        // The inputs of the run are in place: its profile and gauges follow.
        QString error;
        if (profile && !project_->setRunProfile(*profile, &error))
            statusBar()->showMessage(tr("Run profile not restored: %1").arg(error), 15000);
        if (gauges && !project_->setGauges(*gauges, &error))
            statusBar()->showMessage(tr("Gauges not restored: %1").arg(error), 15000);
        return;
    }
    // Nothing of the other run was taken over: the runner shows the project's own again.
    simRunner_->setRunProfile(project_->document().runProfile());
    simRunner_->setGauges(project_->document().gauges());
}

void MainWindow::onSimulationFinished(bool success, const QString& outputDir,
                                      const QString& runId, const RunEngine engine)
{
    if (!success) return;
    if (engine == RunEngine::SolverLibrary) {
        const QString root = ApplicationStoragePaths::standard().durableRoot;
        if (root.isEmpty()) {
            statusBar()->showMessage(tr("Cannot display solver results: durable application storage is unavailable."), 15000);
            return;
        }
        const QString job = QDir(root).filePath(QStringLiteral("solver-jobs/") + runId);
        const auto record = SolverRunStore::readSummary(job);
        const QString sha = record.outcome.value(QStringLiteral("package_manifest_sha256")).toString();
        if (!record.valid || record.status != QStringLiteral("completed") || record.runId != runId ||
            !ProjectStorage::sameFilePath(record.packageDirectory, outputDir) ||
            !QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(sha).hasMatch()) {
            statusBar()->showMessage(tr("Cannot display solver results: the completed run journal is missing, invalid or does not match the result package."), 15000);
            return;
        }
        // The worker already verified the published package. Preserve its
        // exact outcome token through asynchronous display admission too.
        openResultPackage(outputDir, runId, sha);
        return;
    }
    openResultPackage(outputDir, runId);
}
