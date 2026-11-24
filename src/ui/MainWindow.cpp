#include "MainWindow.h"
#include "ParameterEditorWidget.h"
#include "GridViewerWidget.h"
#include "GridScene.h"
#include "SimulationRunnerWidget.h"
#include "ProfileTool.h"
#include "CoastHistogramTool.h"
#include "AnimationPlayer.h"
#include "GaugePanel.h"
#include "ScenarioEditor.h"
#include "ScenarioAuthoringCoordinator.h"
#include "model/ProjectRasterRuntime.h"
#include "model/QtThreadRetirementGroup.h"
#include "AnalysisPanel.h"
#include "AnalysisExport.h"
#include "DomainBuilderWidget.h"
#include "BuildingEditor.h"
#include "WorkspaceMapTools.h"
#include "BuildingMapController.h"
#include "DataSourceInspector.h"
#include "DomainMapController.h"
#include "GradientEditor.h"
#include "ProjectStorageDialog.h"
#include "model/GaugeSeries.h"
#include "model/Project.h"
#include "model/ParameterSet.h"
#include "model/GridDataset.h"
#include "model/ResultDataset.h"
#include "model/DiagnosticBundle.h"
#include "model/ApplicationStateRepository.h"
#include "model/InstalledToolchainDiscovery.h"
#include "model/SolverRunStore.h"
#include "geo/TileProvider.h"
#include <QToolBar>
#include "io/AsyncGridLoader.h"
#include "io/AsyncProjectStorage.h"
#include "io/Hdf5Raster.h"

#include <QDockWidget>
#include <QScrollArea>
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

QByteArray PresentationKey(const WorkspaceViewState& view)
{
    QJsonArray layers;
    for (const auto& layer : view.layers) {
        layers.append(QJsonObject{{"id", layer.layerId}, {"visible", layer.visible},
            {"opacity", layer.opacity}, {"palette", layer.palette}, {"blend", layer.blendMode},
            {"minimum", layer.rangeMinimum ? QJsonValue(*layer.rangeMinimum) : QJsonValue()},
            {"maximum", layer.rangeMaximum ? QJsonValue(*layer.rangeMaximum) : QJsonValue()}});
    }
    return QJsonDocument(QJsonObject{{"layers", layers},
        {"selected_layer", view.resultSelection.layerId},
        {"selected_dataset", view.resultSelection.datasetId}}).toJson(QJsonDocument::Compact);
}
}

// Bump when the dock set / object names change so restoreState() rejects
// incompatible saved layouts instead of restoring them wrongly.
static constexpr int kLayoutVersion = 5;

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
            if (QFileInfo(selectLoadedPackage_).absoluteFilePath() == QFileInfo(path).absoluteFilePath()) {
                selectLoadedPackage_.clear();
                QString selected;
                const auto* view = project_->view(viewId_);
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
                if (!selected.isEmpty()) gridViewer_->selectWorkspaceResult(selected);
            }
            applyLayerPresentation();
        } else {
            statusBar()->showMessage(tr("Result loading stopped: %1").arg(error), 15000);
        }
    });
    connect(gridViewer_, &GridViewerWidget::resultPackageOpenRequested,
            this, [this](const QString& path, const QString& id) { openResultPackage(path, id); });
    connect(project_.data(), &Project::resultFrameFinished, this,
            [this](const QString& path, const QString& id, bool, const QString&) {
        if (loadingPackage_ == path && loadingFrameId_ == id) {
            loadingPackage_.clear(); loadingFrameId_.clear();
            loadingLabel_->hide(); loadingProgress_->hide(); cancelLoadingButton_->hide();
        }
        applyLayerPresentation();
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
            this, &MainWindow::applyLayerPresentation);
    connect(gridViewer_->animationPlayer(), &AnimationPlayer::playbackSettingsChanged,
            this, &MainWindow::capturePlaybackSettings);
    connect(project_.data(), &Project::viewChanged, this,
            [this](const QString& changedView) {
                if (changedView != viewId_) return;
                restorePlaybackSettings();
                if (const auto* view = project_->view(viewId_)) {
                    const QSignalBlocker blocker(synchronizeViewAction_);
                    synchronizeViewAction_->setChecked(view->camera.synchronized);
                    gridViewer_->restoreView(
                        {view->camera.centerX, view->camera.centerY}, view->camera.zoom);
                    gridViewer_->mapTools()->setProfilePolyline(view->profilePolyline);
                    analysisPanel_->setProfilePolyline(view->profilePolyline);
                }
                const auto* view = project_->view(viewId_);
                if (view && PresentationKey(*view) != presentationKey_) applyLayerPresentation();
            });
    connect(project_.data(), &Project::projectChanged, this, [this]() {
        const WorkspaceViewState* view = project_->view(viewId_);
        setWindowTitle(QStringLiteral("%1 â€” %2%3")
            .arg(project_->name(), view ? view->name : viewId_,
                 project_->isDirty() ? QStringLiteral(" *") : QString()));
        updateProjectInputState();
    });
    connect(project_.data(), &Project::sharedDataAboutToChange,
            this, [this]() { gridViewer_->cancelBackgroundWork(); });
    connect(project_.data(), &Project::sharedDataChanged, this, [this]() {
        updateModelPreparationState();
        paramEditor_->setGridDataset(project_->gridDataset());
        updateProjectInputState();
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
        domainDock_->show();
        domainDock_->raise();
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
    if (content == paramEditor_ || content == analysisPanel_ || content == simRunner_ ||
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

    // The map canvas is the central working area; everything else is a dock.
    setCentralWidget(gridViewer_);

    layersDock_     = makeDock(tr("Layers"), "layersDock",
                               gridViewer_->layerTreeWidget());
    dataSourceDock_ = makeDock(tr("Data Sources"), "dataSourceDock", dataSourceInspector_);
    parametersDock_ = makeDock(tr("Parameters"), "parametersDock", paramEditor_);
    profileDock_    = makeDock(tr("Profile"), "profileDock",
                               gridViewer_->profileTool());
    coastDock_      = makeDock(tr("Coast Histogram"), "coastDock",
                               gridViewer_->coastTool());
    timelineDock_   = makeDock(tr("Timeline"), "timelineDock",
                               gridViewer_->animationPlayer());
    simulationDock_ = makeDock(tr("Simulation Console"), "simulationDock",
                               simRunner_);
    gaugesDock_ = makeDock(tr("Gauges"), "gaugesDock", gaugePanel_);
    scenarioDock_ = makeDock(tr("Canonical Scenario"), "scenarioDock", scenarioEditor_);
    analysisDock_ = makeDock(tr("Compare and Export"), "analysisDock", analysisPanel_);
    domainDock_ = makeDock(tr("Domain and Runup Builder"), "domainDock", domainBuilder_);
    buildingsDock_ = makeDock(tr("Buildings and RF Design Profile"), "buildingsDock", buildingEditor_);

    addDockWidget(Qt::LeftDockWidgetArea, layersDock_);
    addDockWidget(Qt::LeftDockWidgetArea, dataSourceDock_);
    addDockWidget(Qt::RightDockWidgetArea, parametersDock_);
    addDockWidget(Qt::RightDockWidgetArea, profileDock_);
    addDockWidget(Qt::RightDockWidgetArea, coastDock_);
    addDockWidget(Qt::BottomDockWidgetArea, timelineDock_);
    addDockWidget(Qt::BottomDockWidgetArea, simulationDock_);
    addDockWidget(Qt::RightDockWidgetArea, gaugesDock_);
    addDockWidget(Qt::RightDockWidgetArea, scenarioDock_);
    addDockWidget(Qt::RightDockWidgetArea, analysisDock_);
    addDockWidget(Qt::RightDockWidgetArea, domainDock_);
    addDockWidget(Qt::RightDockWidgetArea, buildingsDock_);

    // Side docks keep full height; the bottom row serves the central map.
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
}

void MainWindow::setupWorkflowNavigation()
{
    auto* toolbar = addToolBar(tr("Workflow"));
    toolbar->setObjectName(QStringLiteral("workflowToolbar"));
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    auto* menu = menuBar()->addMenu(tr("&Workflow"));
    const auto addStep = [this, toolbar, menu](const QString& title, const QString& name,
            const QString& shortcut, QDockWidget* dock, const QString& detail) {
        auto* action = new QAction(title, this);
        action->setObjectName(name);
        action->setShortcut(QKeySequence(shortcut));
        action->setToolTip(detail);
        connect(action, &QAction::triggered, this, [dock] {
            dock->show(); dock->raise();
            if (dock->widget()) dock->widget()->setFocus(Qt::ShortcutFocusReason);
        });
        toolbar->addAction(action); menu->addAction(action);
    };
    addStep(tr("1 Data"), QStringLiteral("workflowData"), QStringLiteral("Ctrl+Alt+1"), dataSourceDock_,
        tr("Inspect sources, units, registration, missing data and repair links."));
    addStep(tr("2 Build Model"), QStringLiteral("workflowBuild"), QStringLiteral("Ctrl+Alt+2"), domainDock_,
        tr("Prepare and inspect the root, nested grids and mesh."));
    addStep(tr("3 Edit Model"), QStringLiteral("workflowEdit"), QStringLiteral("Ctrl+Alt+3"), buildingsDock_,
        tr("Edit buildings and model metadata; use map tools for buildings and calculation regions."));
    addStep(tr("4 Run"), QStringLiteral("workflowRun"), QStringLiteral("Ctrl+Alt+4"), simulationDock_,
        tr("Check model and provider capabilities, run, cancel and reopen recorded calculations."));
    addStep(tr("5 Analyze"), QStringLiteral("workflowAnalyze"), QStringLiteral("Ctrl+Alt+5"), analysisDock_,
        tr("Restore analysis settings, compare results, inspect loads and export reports."));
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
    for (QDockWidget* dock : {layersDock_, parametersDock_, profileDock_,
                              coastDock_, timelineDock_, simulationDock_,
                              gaugesDock_, scenarioDock_, analysisDock_, domainDock_, buildingsDock_, dataSourceDock_}) {
        panels->addAction(dock->toggleViewAction());
    }

    viewMenu_->addSeparator();
    auto* resetAction = viewMenu_->addAction(tr("&Reset Layout"));
    connect(resetAction, &QAction::triggered, this, [this]() {
        for (QDockWidget* dock : {layersDock_, parametersDock_, profileDock_,
                                  coastDock_, timelineDock_, simulationDock_,
                                  gaugesDock_, scenarioDock_, analysisDock_, domainDock_, buildingsDock_, dataSourceDock_}) {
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
    tabifyDockWidget(layersDock_, dataSourceDock_);
    layersDock_->raise();
    // Right column: Parameters / Profile / Coast tabbed, Parameters in front.
    tabifyDockWidget(parametersDock_, profileDock_);
    tabifyDockWidget(profileDock_, coastDock_);
    tabifyDockWidget(coastDock_, gaugesDock_);
    tabifyDockWidget(gaugesDock_, scenarioDock_);
    tabifyDockWidget(scenarioDock_, analysisDock_);
    tabifyDockWidget(analysisDock_, domainDock_);
    tabifyDockWidget(domainDock_, buildingsDock_);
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
    if (gridViewer_) {
        restorePlaybackSettings();
        gridViewer_->restoreView(
            QPointF(view->camera.centerX, view->camera.centerY), view->camera.zoom);
        gridViewer_->mapTools()->setProfilePolyline(view->profilePolyline);
        analysisPanel_->setProfilePolyline(view->profilePolyline);
    }
    applyLayerPresentation();
    updateScenarioEditor();
    setWindowTitle(QStringLiteral("%1 â€” %2%3")
        .arg(project_->name(), view->name,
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
    if (rebuildingPresentation_ || !project_ || !gridViewer_ || !gridViewer_->scene()) return;
    const QScopedValueRollback<bool> rendering(rebuildingPresentation_, true);
    const WorkspaceViewState* view = project_->view(viewId_);
    if (!view) return;
    presentationKey_ = PresentationKey(*view);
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
    bool hasBathymetryLayer = false;
    int bathymetryLayers = 0;
    bool terrainVisibleForEditing = false;
    bool visibleResult = false;
    bool gaugesVisible = false;
    bool annotationsVisible = false;
    for (int index = 0; index < view->layers.size(); ++index) {
        const WorkspaceLayerState& state = view->layers.at(index);
        const WorkspaceLayerData* layer = project_->document().layer(state.layerId);
        if (!layer) continue;
        if (layer->kind == WorkspaceLayerKind::VectorGauges) gaugesVisible = state.visible;
        if (layer->kind == WorkspaceLayerKind::Annotation) annotationsVisible = state.visible;
        const double z = 1.0 + 10.0 * static_cast<double>(index);
        if (layer->kind == WorkspaceLayerKind::Bathymetry) {
            hasBathymetryLayer = true;
            ++bathymetryLayers;
            terrainVisibleForEditing = state.visible && state.opacity > 0 &&
                ProjectStorage::sameFilePath(layer->sourcePath, project_->bathymetryPath());
            gridViewer_->scene()->setBathymetryPresentation(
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
                selectedGeneration = gridViewer_->prepareWorkspaceResultPresentation(layer->id, dataset, datasetId);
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
            if (const auto metadata = dataset->datasetMetadata(datasetId)) {
                presentation.horizontalCrs = metadata->horizontalCrs;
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
        gridViewer_->scene()->setBathymetryPresentation(false, 1.0, 1.0);
    }
    QString rendererError;
    // A decoder completion only triggers a rebuild of the current selection.
    // Check its captured transport identity before publishing any raster stack,
    // overlay or analysis frame, including after reentrant selection changes.
    if (selectedDataset && !gridViewer_->acceptWorkspaceResultPresentation(
            selectedLayerId, selectedDataset, selectedDatasetId, selectedGeneration)) {
        presentationKey_.clear();
        QTimer::singleShot(0, this, &MainWindow::applyLayerPresentation);
        return;
    }
    if (!gridViewer_->scene()->setWorkspaceRasterLayers(
            rasterLayers, &rendererError)) {
        // Never leave a stale accepted stack visible after a new stack fails
        // validation: an empty workspace renderer is the fail-closed state.
        gridViewer_->scene()->setWorkspaceRasterLayers({});
        layerErrors.push_back(rendererError);
        selectedFrame.reset();
    }
    if (selectedFrame) {
        gridViewer_->presentWorkspaceResult(selectedLayerId, selectedDataset,
            selectedDatasetId, selectedFrame, selectedState, selectedGeneration);
    } else if (selectedDataset && project_->resultFrameLoading(selectedDataset->directory(), selectedDatasetId)) {
        gridViewer_->presentWorkspaceResultLoading(selectedLayerId, selectedDataset, selectedDatasetId, selectedGeneration);
    } else {
        gridViewer_->clearWorkspaceResult();
    }
    gridViewer_->mapTools()->setLayerVisibility(gaugesVisible, annotationsVisible);
    gridViewer_->scene()->rebuildRaster();
    gridViewer_->setTerrainEditingPresentation(bathymetryLayers == 1 && terrainVisibleForEditing && !visibleResult);
    gridViewer_->mapTools()->refreshOverlay();
    analysisPanel_->setActiveResult(selectedDataset, selectedDatasetId, selectedFrame,
        gridViewer_->scene(), gridViewer_->gradientEditor()->grab().toImage());
    const QString selectedPackage = selectedDataset ? selectedDataset->directory() : QString();
    // The same path/run can be replaced by another self-consistent package.
    // The panel deduplicates the full admitted identity, including its SHA.
    gaugeSeriesPackage_ = selectedPackage;
    if (selectedDataset) gaugePanel_->loadRunPackage(selectedPackage, selectedDataset->runId(),
                                                    selectedDataset->manifestSha256());
    else gaugePanel_->clearSeries(tr("Select a result package to view gauge series."));
    if (!layerErrors.isEmpty()) {
        const QString message = tr("Some workspace layers were not rendered: %1")
            .arg(layerErrors.join(QStringLiteral("; ")));
        qWarning("%s", qPrintable(message));
        statusBar()->showMessage(message, 15000);
    }
}

bool MainWindow::saveCurrentProject(const bool saveAs)
{
    if (projectFileWork_) return false;
    const QScopedValueRollback<bool> working(projectFileWork_, true);
    QString path = project_->projectFilePath();
    ProjectStorageMode mode = project_->storageMode();
    if (saveAs || path.isEmpty()) {
        path = QFileDialog::getSaveFileName(
            this, tr("Save Project"), path,
            tr("Tsunami Project (*.tsunamiproj);;All Files (*)"));
        if (path.isEmpty()) return false;
        ProjectStorageDialog storage(mode, this);
        if (storage.exec() != QDialog::Accepted) return false;
        mode = storage.selectedMode();
    }
    QString error;
    WorkspaceDocument snapshot;
    bool cancelled = false;
    if (!project_->captureProjectSave(snapshot, &error, &cancelled)) {
        if (!cancelled) QMessageBox::warning(this, tr("Save Project Failed"), error);
        return false;
    }
    AsyncProjectStorage worker(snapshot, project_->projectFilePath(), path, mode,
                               nullptr, project_->sourceLifetime());
    if (ProjectStorage::sameFilePath(path, project_->projectFilePath()))
        worker.setExpectedRevision(project_->sourceRevision());
    if (!RunProjectStorage(worker, tr("Saving projectâ€¦"), this)) {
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
    if (projectFileWork_ || !settleAuthoring(true,&error)) {
        statusBar()->showMessage(error,20000); return false;
    }
    updateModelPreparationState();
    if (project_->document().scenarioDraft()) {
        const auto capture=project_->captureScenarioEdit(&error);
        if (!capture) { statusBar()->showMessage(error,20000); return false; }
        QJsonObject canonical;
        if (!capture->document().scenarioDraft()->materialize(capture->document().scenarioAssets(),canonical,&error)) {
            statusBar()->showMessage(error,20000); return false;
        }
        if (!sharedLaunch_) {
            statusBar()->showMessage(tr("Shared scenario is settled. The immutable numeric launch adapter is not installed; no solver was started."),20000);
            return false;
        }
        // The adapter must use worker full numeric/source/provider admission.
        // This authoring capture is not an already-prepared solver input.
        if (!sharedLaunch_(capture,sourceLifetime,&error)) { statusBar()->showMessage(error,20000); return false; }
        return true;
    }
    if (simRunner_->runProfile().inputMode == RunInputMode::CanonicalConfig) {
        statusBar()->showMessage(tr("Import the selected RunConfig into the project before using the shared authoring runner."),20000);
        return false;
    }
    sourceLifetime=project_->sourceLifetime(); return true;
}

bool MainWindow::openProjectPath(const QString& path)
{
    if (projectFileWork_) return false;
    const QScopedValueRollback<bool> working(projectFileWork_, true);
    AsyncProjectStorage worker(path);
    if (!RunProjectStorage(worker, tr("Opening projectâ€¦"), this)) {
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
    captureDocumentView();
    QString lastViewError;
    const bool lastActiveView=retirement_ ? retirement_->isLastActiveView(retirementView_,&lastViewError)
        : project_->openViewWindowCount()==1;
    if(!lastViewError.isEmpty()){statusBar()->showMessage(lastViewError,20000);event->ignore();return;}
    if (project_ && lastActiveView && project_->isDirty()) {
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
    auto attachModel=[this](auto* form) {
        form->setSharedAuthoringCommit([this](QString* error){return scenarioAuthoring_->settleAndWait(this,error);});
        QString error;
        const bool attached=scenarioAuthoring_->registerModelView(form,
            [form](ScenarioModelEdit& edit,QString* problem){
                if(!form->capturePendingModel(edit.base,edit.proposed,problem))return false;
                edit.generation=form->authoringEditGeneration();return true;
            },[form]{return form->authoringEditGeneration();},
            [form](const ModelDraft& accepted){form->acceptSharedModel(accepted);},&error);
        if(!attached)throw std::runtime_error(error.toStdString());
    };
    attachModel(domainBuilder_);attachModel(buildingEditor_);attachModel(domainMapController_);attachModel(buildingMapController_);
    connect(domainBuilder_,&DomainBuilderWidget::pendingDraftChanged,scenarioAuthoring_,[this]{scenarioAuthoring_->noteViewEdit();});
    connect(buildingEditor_,&BuildingEditor::pendingEditsChanged,scenarioAuthoring_,[this]{scenarioAuthoring_->noteViewEdit();});
    connect(domainMapController_,&DomainMapController::pendingEditsChanged,scenarioAuthoring_,[this]{scenarioAuthoring_->noteViewEdit();});
    connect(buildingMapController_,&BuildingMapController::pendingEditsChanged,scenarioAuthoring_,[this]{scenarioAuthoring_->noteViewEdit();});
    connect(project_.data(), &Project::modelDraftChanged, this, &MainWindow::updateModelPreparationState);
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
        scenarioDock_->show();
        scenarioDock_->raise();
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

    gridViewer_->setGridDataset(project_->gridDataset()); // no filename = no tree item yet
    gridViewer_->setResultDataset(project_->resultDataset());
    gridViewer_->setTileProvider(tileProvider_);
    gridViewer_->bindWorkspace(project_.data(), viewId_);

    connect(simRunner_, &SimulationRunnerWidget::simulationFinished,
            this, &MainWindow::onSimulationFinished);
    connect(simRunner_, &SimulationRunnerWidget::prepareLaunch, this, [this](bool* allowed, ProjectMountLeaseSet* sourceLifetime) {
        if (allowed && *allowed && sourceLifetime) *allowed = prepareCanonicalLaunch(*sourceLifetime);
    }, Qt::DirectConnection);
    connect(simRunner_, &SimulationRunnerWidget::closeReady, this, &MainWindow::close);
    connect(simRunner_, &SimulationRunnerWidget::openResultRequested,
            this, [this](const QString& path, const QString& id) { openResultPackage(path, id); });
    connect(simRunner_, &SimulationRunnerWidget::openVerifiedSolverResultRequested,
            this, &MainWindow::openResultPackage);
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
    connect(simRunner_, &SimulationRunnerWidget::restoreRunInputsRequested, this,
            [this](const QString& par, const QString& bath) {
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
        }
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
    connect(gaugePanel_, &GaugePanel::pointPlacementRequested,
            gridViewer_->mapTools(), &WorkspaceMapTools::startGaugePlacement);
    connect(gridViewer_->mapTools(), &WorkspaceMapTools::gaugePlaced,
            this, [this](double x, double y) { gaugePanel_->addPoint(x, y); });
    connect(gridViewer_->mapTools(), &WorkspaceMapTools::annotationsChanged, this,
            [this](const QList<WorkspaceAnnotation>& annotations) { project_->setAnnotations(annotations); });
    auto savePolyline = [this](const QVector<QPointF>& points) {
        project_->setProfilePolyline(viewId_, points);
    };
    connect(gridViewer_->mapTools(), &WorkspaceMapTools::profilePolylineChanged, this, savePolyline);
    connect(analysisPanel_, &AnalysisPanel::profilePolylineChanged, this, savePolyline);
    connect(gridViewer_, &GridViewerWidget::cameraChanged, this,
            [this](const QPointF& center, double zoom) {
        if (const auto* view = project_->view(viewId_)) {
            auto camera = view->camera;
            camera.centerX = center.x(); camera.centerY = center.y(); camera.zoom = zoom;
            project_->setViewCamera(viewId_, camera);
        }
    });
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
        if (project_->gridDataset()->isLoaded())
            gridViewer_->scene()->rebuildRaster();
    });
}

void MainWindow::loadBathymetry(const QString& path, bool restoreParameters,
    const std::optional<RasterImportOptions>& overrideOptions, const bool repairSourceBinding)
{
    const auto io = project_ ? project_->ioRetirementGroup() : QSharedPointer<QtThreadRetirementGroup>{};
    if (!io || !io->isAdmissionOpen()) {
        statusBar()->showMessage(tr("Terrain loading is unavailable while this workspace closes."), 15000); return;
    }
    QString pendingError;
    if (!settleModelDrafts(true, &pendingError)) {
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

    auto* loader = new AsyncGridLoader(
        stagedGrid ? stagedGrid : grid, path,
        AsyncGridLoader::Auto,
        nullptr, [currentProject, generation, path, options, repairSourceBinding, repairBaseline, previousPath, publication]() {
            return currentProject->isCurrentGridPublication(publication) &&
                (repairSourceBinding
                    ? currentProject->modelDraft().domainPreparation == repairBaseline &&
                        currentProject->bathymetryPath() == previousPath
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
            [this, observed = QPointer<MainWindow>(this), loader, path, currentProject, generation, stagedGrid, repairBaseline, previousPath, io, publication](bool ok) {
        io->afterNativeExit(loader, [this, observed, loader, path, currentProject, generation, stagedGrid, repairBaseline, previousPath, io, publication, ok]() mutable {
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
                return;
            }

            if (ok) {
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
                publication = currentProject->commitGridSourcePath(path, publication);
                if (!current()) return;
                simRunner_->setInputPaths(project_->parFilePath(), project_->bathymetryPath());
                if (!current()) return;
                project_->finishSharedDataChange();
                if (!current()) return;
                statusBar()->showMessage(tr("Loaded: %1 (%2x%3)")
                    .arg(path)
                    .arg(project_->gridDataset()->rows())
                    .arg(project_->gridDataset()->cols()));
            } else {
                pendingRunParameters_ = {};
                pendingRunParameterPath_.clear();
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
        pendingRunParameters_ = {}; pendingRunParameterPath_.clear();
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
    QProgressDialog progress(tr("Exporting bathymetry as HDF5â€¦"), tr("Cancel"), 0, 1000, this);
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

void MainWindow::openResultPackage(const QString& path, const QString& runId,
                                  const QString& expectedManifestSha256)
{
    selectLoadedPackage_ = QFileInfo(path).absoluteFilePath();
    project_->clearResultPackageError(path);
    QString error;
    if (!project_->requestResultPackage(path, runId, true, &error, expectedManifestSha256)) {
        selectLoadedPackage_.clear();
        statusBar()->showMessage(tr("Cannot load results: %1").arg(error), 15000);
        return;
    }
    timelineDock_->show();
    timelineDock_->raise();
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
