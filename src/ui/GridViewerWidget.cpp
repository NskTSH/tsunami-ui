#include "GridViewerWidget.h"
#include "GridScene.h"
#include "GradientEditor.h"
#include "AnimationPlayer.h"
#include "ProfileTool.h"
#include "CoastHistogramTool.h"
#include "WorkspaceMapTools.h"
#include "BuildingMapTools.h"
#include "DomainMapTools.h"
#include "model/GridDataset.h"
#include "model/ApplicationStateRepository.h"
#include "model/ResultDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "geo/TileProvider.h"

#include <QGraphicsView>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QTabWidget>
#include <QToolBar>
#include <QLabel>
#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>
#include <QLineEdit>
#include <QSpinBox>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QHeaderView>
#include <QPainter>
#include <QFileDialog>
#include <QMessageBox>
#include <QColorDialog>
#include <QMenu>
#include <QInputDialog>
#include <QMouseEvent>
#include <QtConcurrent/QtConcurrentRun>
#include <QWheelEvent>
#include <QApplication>
#include <QList>
#include <QScrollBar>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>

// Custom view with mouse tracking, wheel zoom, and rubber band finish callback
class TrackingGraphicsView : public QGraphicsView
{
private:
    bool mousePressed_ = false;
    bool mouseMoved_ = false;
    QPoint pressPos_;

public:
    using QGraphicsView::QGraphicsView;
    std::function<void(QPointF)> onMouseMove;
    std::function<void()> onRubberBandFinished;
    std::function<void(QPointF)> onMouseClick;
    std::function<void()> onCameraChanged;

protected:
    void mousePressEvent(QMouseEvent* event) override {
        // Non-left presses are dropped only while a left drag is in progress, so
        // a stray right-click cannot abort a rubber band.
        if (mousePressed_ && event->button() != Qt::LeftButton) {
            return;
        }

        // Tracks the LEFT button only. Setting it for any button would latch it
        // on a bare right-click, whose release the guard above then drops.
        if (event->button() == Qt::LeftButton) {
            mousePressed_ = true;
            mouseMoved_ = false;
            pressPos_ = event->pos();
        }

        QGraphicsView::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (mousePressed_ && !mouseMoved_) {
            int distance = (event->pos() - pressPos_).manhattanLength();
            if (distance > QApplication::startDragDistance()) {
                mouseMoved_ = true;
            }
        }

        QGraphicsView::mouseMoveEvent(event);
        if (onMouseMove) {
            onMouseMove(mapToScene(event->pos()));
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        // Non-left buttons are ignored only while the left button is actually
        // down, so that a stray right-click cannot abort a rubber-band drag.
        // Outside a drag they must reach QGraphicsView like any other event.
        if (mousePressed_ && event->button() != Qt::LeftButton) {
            return;
        }

        QGraphicsView::mouseReleaseEvent(event);

        const bool wasRubberBand = (dragMode() == QGraphicsView::RubberBandDrag &&
                                    mousePressed_ &&
                                    mouseMoved_);

        if (event->button() == Qt::LeftButton) {
            mousePressed_ = false;
        }

        if (wasRubberBand && onRubberBandFinished) {
            onRubberBandFinished();
        }
        else if (onMouseClick && event->button() == Qt::LeftButton) {
            onMouseClick(mapToScene(event->pos()));
        }
    }

    void wheelEvent(QWheelEvent* event) override {
        const double factor = (event->angleDelta().y() > 0) ? 1.25 : 0.8;
        scale(factor, factor);
        if (onCameraChanged) onCameraChanged();
        event->accept();
    }
};

GridViewerWidget::GridViewerWidget(QWidget* parent)
    : QWidget(parent)
{
    setupUI();
}

GridViewerWidget::~GridViewerWidget()
{
    // Unwind the worker before either the shared source or the private preview
    // can be destroyed.
    cancelBackgroundWork();
}

void GridViewerWidget::setupUI()
{
    // This widget is now the central map workspace. The layer tree, analysis
    // tools and animation player are created here but hosted by MainWindow in
    // separate QDockWidgets (re-parented via QDockWidget::setWidget). Only the
    // map view, its gradient legend and the coordinate label live here.
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(2);

    // Create gradient and scene BEFORE toolbar (toolbar connects to them)
    gradient_ = new GradientEditor(this);
    scene_ = new GridScene(this);
    scene_->setShowSources(false);

    setupToolbar();
    mainLayout->addWidget(toolbar_);
    resultContextLabel_ = new QLabel(tr("No result selected"), this);
    resultContextLabel_->setObjectName(QStringLiteral("activeResultContext"));
    resultContextLabel_->setWordWrap(true);
    mainLayout->addWidget(resultContextLabel_);

    // Map + gradient legend side by side (the central working area)
    auto* mapRow = new QHBoxLayout;
    mapRow->setSpacing(2);

    auto* trackView = new TrackingGraphicsView(scene_, this);
    view_ = trackView;
    view_->setRenderHint(QPainter::Antialiasing, false);
    view_->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    view_->setDragMode(QGraphicsView::ScrollHandDrag);
    view_->setMouseTracking(true);
    mapTools_ = new WorkspaceMapTools(view_, scene_, this);
    mainLayout->addWidget(mapTools_->toolsWidget());
    buildingMapTools_ = new BuildingMapTools(view_, scene_, this);
    mainLayout->addWidget(buildingMapTools_->toolsWidget());
    domainMapTools_ = new DomainMapTools(view_, scene_, this);
    mainLayout->addWidget(domainMapTools_->toolsWidget());
    buildingMapStatus_ = new QLabel(tr("Building map: load registered terrain and declare its source CRS/datum."), this);
    buildingMapStatus_->setObjectName(QStringLiteral("buildingMapContext"));
    buildingMapStatus_->setWordWrap(true);
    mainLayout->addWidget(buildingMapStatus_);
    const auto settleDomain = [this](bool* allowed) {
        if (!allowed || !*allowed) return;
        if (domainMapTools_->hasPendingInteraction()) emit prepareDomainInteractionChange(allowed);
        if (domainMapTools_->hasPendingInteraction()) *allowed = false;
        if (*allowed) domainMapTools_->cancelInteraction();
    };
    connect(buildingMapTools_, &BuildingMapTools::interactionStarted, this, [this, settleDomain](bool* allowed) {
        settleDomain(allowed);
        if (*allowed) mapTools_->cancelInteraction();
    });
    connect(domainMapTools_, &DomainMapTools::interactionStarted, this, [this](bool* allowed) {
        if (!allowed || !*allowed) return;
        if (buildingMapTools_->hasPendingInteraction()) emit prepareBuildingInteractionChange(allowed);
        if (buildingMapTools_->hasPendingInteraction()) *allowed = false;
        if (*allowed) { buildingMapTools_->cancelInteraction(); mapTools_->cancelInteraction(); }
    });
    connect(mapTools_, &WorkspaceMapTools::interactionStarted, this, [this, settleDomain](bool* allowed) {
        settleDomain(allowed);
        if (!*allowed) return;
        if (buildingMapTools_->hasPendingInteraction()) emit prepareBuildingInteractionChange(allowed);
        if (buildingMapTools_->hasPendingInteraction()) {
            *allowed = false;
            setBuildingMapStatus(tr("Finish or cancel the pending building geometry before changing map tools."));
        }
        if (*allowed) buildingMapTools_->cancelInteraction();
    });
    auto notifyCamera = [this]() {
        if (!restoringCamera_) emit cameraChanged(viewCenter(), viewZoom());
    };
    trackView->onCameraChanged = notifyCamera;
    connect(view_->horizontalScrollBar(), &QScrollBar::valueChanged, this, notifyCamera);
    connect(view_->verticalScrollBar(), &QScrollBar::valueChanged, this, notifyCamera);
    trackView->onMouseMove = [this](QPointF pos) { updateStatusLabel(pos); };

    // Track rubber band selection coordinates. Qt reports null endpoints when it
    // tears the band down, which is the only case worth ignoring here; a real
    // endpoint may legitimately be (0,0), the grid origin.
    connect(trackView, &QGraphicsView::rubberBandChanged, this,
            [this](QRect viewportRect, QPointF fromScene, QPointF toScene) {
        if (viewportRect.isNull()) return;
        hasRubberBand_ = true;
        lastRubberFrom_ = fromScene;
        lastRubberTo_ = toScene;
    });

    // When rubber band finished, send region to coast tool
    trackView->onRubberBandFinished = [this]() {
        if (!grid_ || !grid_->isLoaded()) {
            return;
        }

        if (!hasRubberBand_) {
            return;
        }
        hasRubberBand_ = false;

        int rMin = static_cast<int>(std::min(lastRubberFrom_.y(), lastRubberTo_.y()));
        int rMax = static_cast<int>(std::max(lastRubberFrom_.y(), lastRubberTo_.y()));
        int cMin = static_cast<int>(std::min(lastRubberFrom_.x(), lastRubberTo_.x()));
        int cMax = static_cast<int>(std::max(lastRubberFrom_.x(), lastRubberTo_.x()));

        int rows = grid_->rows();
        int cols = grid_->cols();
        rMin = std::max(0, std::min(rMin, rows - 1));
        rMax = std::max(0, std::min(rMax, rows - 1));
        cMin = std::max(0, std::min(cMin, cols - 1));
        cMax = std::max(0, std::min(cMax, cols - 1));

        // A drag too thin to cover a cell in either axis selects nothing. Drop
        // whatever was selected before rather than leaving it on screen looking
        // like the result of this drag.
        if (cMin == cMax || rMin == rMax) {
            clearSelection();
            return;
        }

        QRectF rect(cMin, rMin, cMax - cMin + 1, rMax - rMin + 1);
        scene_->setSelectedRegion(rect);

        // Remembered so the scan can be re-armed if the result set underneath
        // this selection is later replaced.
        hasSelection_ = true;
        selRowMin_ = rMin; selRowMax_ = rMax;
        selColMin_ = cMin; selColMax_ = cMax;

        // setRegion first: it bumps the selection id, so the scan is tagged with
        // the id the tool actually holds rather than a predicted one.
        coastTool_->setRegion(rMin, rMax, cMin, cMax);
        startRegionScan(rMin, rMax, cMin, cMax);
    };

    // Click outside the selected area to deselect
    trackView->onMouseClick = [this, trackView](QPointF pos) {
        if (trackView->dragMode() != QGraphicsView::RubberBandDrag) {
            return;
        }

        if (!scene_->hasSelectedRegion()) {
            return;
        }

        QRectF selectionRect = scene_->selectionRegion();
        if (selectionRect.contains(pos)) {
            return;
        }

        clearSelection();
    };

    mapRow->addWidget(view_, 1);
    mapRow->addWidget(gradient_);  // gradient bar right of map
    mainLayout->addLayout(mapRow, 1);

    coordLabel_ = new QLabel(this);
    mainLayout->addWidget(coordLabel_);

    // Dock-hosted panels: created here, placed into docks by MainWindow.
    setupLayerTree();

    animPlayer_ = new AnimationPlayer(this);
    connect(animPlayer_, &AnimationPlayer::selectionInvalidated, this, [this] {
        // Decodes/cache entries may be shared by another window. Cancel this
        // view's publication token without cancelling somebody else's reader.
        playbackRequestedDataset_.clear();
        playbackRequestedLayerId_.clear(); playbackRequestedDatasetId_.clear();
        playbackRequestedGeneration_ = 0;
    });
    connect(animPlayer_, &AnimationPlayer::datasetSelectionRequested, this,
            [this](const QString& id, quint64 generation) {
                if (!activeResultLayerId_.isEmpty()) {
                    playbackRequestedDataset_ = activeResults_;
                    playbackRequestedLayerId_ = activeResultLayerId_;
                    playbackRequestedDatasetId_ = id;
                    playbackRequestedGeneration_ = generation;
                    QString error;
                    if (!selectWorkspaceResultInternal(activeResultLayerId_, id, &error, true)) {
                        animPlayer_->pause();
                        coordLabel_->setText(error);
                    }
                } else onFrameChanged(animPlayer_->currentTimestep(), generation);
            });

    profileTool_ = new ProfileTool(this);
    coastTool_ = new CoastHistogramTool(this);

    connect(coastTool_, &CoastHistogramTool::coastlineCellsCalculated, this, [this](const QVector<QPointF>& points) {
        if (scene_) {
            scene_->setCoastlineCells(points);
        }
    });

    connect(coastTool_, &CoastHistogramTool::showCoastlineChanged, this, [this](bool visible) {
        if (scene_) {
            scene_->setCoastlineVisible(visible);
        }
    });

    connect(coastTool_, &CoastHistogramTool::coastlineLabelsReady, this, [this](const QMap<int, QPointF>& labels) {
        if (scene_) {
            scene_->setCoastlineLabels(labels);
        }
    });

    // Connect gradient changes to scene rebuild
    connect(gradient_, &GradientEditor::gradientChanged, this, [this]() {
        if (applyingResultPresentation_) return;
        scene_->setGradient(gradient_);
        scene_->rebuildRaster();
    });

    scene_->setGradient(gradient_);
}

void GridViewerWidget::setupToolbar()
{
    toolbar_ = new QToolBar(this);

    // Gradient preset selector
    toolbar_->addWidget(new QLabel(tr(" Palette: ")));
    presetCombo_ = new QComboBox;
    presetCombo_->addItems({"ocean", "terrain", "diverging", "hot"});
    connect(presetCombo_, &QComboBox::currentTextChanged, this,
            [this](const QString& palette) {
                if (applyingResultPresentation_) return;
                if (workspaceProject_ && !activeResultLayerId_.isEmpty()) {
                    const auto* view = workspaceProject_->view(workspaceViewId_);
                    if (!view) return;
                    for (const auto& state : view->layers) {
                        if (state.layerId != activeResultLayerId_) continue;
                        WorkspaceLayerState changed = state;
                        changed.palette = palette;
                        workspaceProject_->setLayerState(workspaceViewId_, changed);
                        return;
                    }
                }
                gradient_->loadPreset(palette);
            });
    toolbar_->addWidget(presetCombo_);

    toolbar_->addSeparator();

    // Select Region button for coast histogram
    auto* selectRegionBtn = new QPushButton(tr("Select Region"));
    selectRegionBtn->setCheckable(true);
    connect(selectRegionBtn, &QPushButton::toggled, this, [this](bool on) {
        if (on)
            view_->setDragMode(QGraphicsView::RubberBandDrag);
        else
            view_->setDragMode(QGraphicsView::ScrollHandDrag);
    });
    toolbar_->addWidget(selectRegionBtn);

    toolbar_->addSeparator();

    // Helper: tell ResultDataset about grid dimensions for auto-transpose
    auto syncGridDims = [this]() {
        if (results_ && grid_ && grid_->isLoaded())
            results_->setExpectedGridDims(grid_->rows(), grid_->cols());
    };

    // Load results — directory
    auto* loadResultsDirBtn = new QPushButton(tr("Load Dir..."));
    connect(loadResultsDirBtn, &QPushButton::clicked, this, [this, syncGridDims]() {
        ApplicationStateRepository state;
        const QString last = state.lastDirectory(
            PersistentDialogDirectory::ResultDirectory);
        QString dir = QFileDialog::getExistingDirectory(this, tr("Select Result Directory"), last);
        if (!dir.isEmpty() && results_) {
            state.setLastDirectory(
                PersistentDialogDirectory::ResultDirectory, dir);
            if (workspaceProject_) {
                emit resultPackageOpenRequested(dir, {});
                return;
            }
            if (workspaceProject_) workspaceProject_->beginSharedDataChange();
            // A scan may still be reading the dataset that is about to be
            // re-indexed underneath it.
            cancelBackgroundWork();
            syncGridDims();
            coordLabel_->setText(tr("Scanning %1...").arg(dir));
            QString loadError;
            if (!results_->loadRunPackage(dir, {}, &loadError)) {
                if (workspaceProject_) workspaceProject_->finishSharedDataChange();
                coordLabel_->setText(tr("Rejected result package: %1").arg(loadError));
                QMessageBox::warning(
                    this, tr("Rejected result package"), loadError);
                return;
            }
            if (workspaceProject_) {
                workspaceProject_->setResultDirectory(dir);
                QString layerError;
                const QStringList added = workspaceProject_->addResultPackageLayers(
                    results_->runId(), dir, &layerError);
                workspaceProject_->finishSharedDataChange();
                if (added.isEmpty()) {
                    coordLabel_->setText(
                        tr("Result fields could not be added: %1").arg(layerError));
                    QMessageBox::warning(
                        this, tr("Result Layer Error"), layerError);
                    return;
                }
                QString selected = added.front();
                for (const QString& layerId : added) {
                    const auto* layer = workspaceProject_->document().layer(layerId);
                    if (layer && layer->datasetId == QStringLiteral("state_eta_max")) {
                        selected = layerId;
                        break;
                    }
                }
                if (!selectWorkspaceResult(selected, {}, &layerError))
                    coordLabel_->setText(layerError);
            }
            if (workspaceProject_) return;
            if (standaloneResults_) clearWorkspaceResult();
            animPlayer_->setResultDataset(results_);
            addResultLayer(QFileInfo(dir).fileName() + tr(" (%1 frames)").arg(results_->frameCount()));
            coordLabel_->setText(tr("Loaded: %1 frames from %2")
                .arg(results_->frameCount()).arg(QFileInfo(dir).fileName()));

            // Loading a directory does not move the animation player off frame
            // 0, so nothing emits frameChanged and nothing would repaint: the
            // map would keep showing the previous result set while the tools
            // showed this one.
            showFirstResultFrame();

            // These are different frames, so any scale measured over the
            // previous result set no longer describes them.
            onResultSourceChanged();
        }
    });
    toolbar_->addWidget(loadResultsDirBtn);

    // Standalone files are unsaved previews owned by this window.
    auto* loadResultFileBtn = new QPushButton(tr("Load File..."));
    connect(loadResultFileBtn, &QPushButton::clicked, this, [this]() {
        ApplicationStateRepository state;
        const QString last = state.lastDirectory(
            PersistentDialogDirectory::ResultFile);
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Open Result File"), last,
            tr("Text Files (*.txt);;All Files (*)"));
        if (path.isEmpty()) return;
        QString error;
        if (!openStandaloneResult(path, &error)) {
            QMessageBox::warning(this, tr("Rejected result file"), error);
            return;
        }
        state.setLastDirectory(PersistentDialogDirectory::ResultFile,
                               QFileInfo(path).absolutePath());
    });
    toolbar_->addWidget(loadResultFileBtn);

    computationalMeshAction_ = toolbar_->addAction(tr("Mesh / grid"));
    computationalMeshAction_->setObjectName(QStringLiteral("computationalMeshToggle"));
    computationalMeshAction_->setCheckable(true);
    computationalMeshAction_->setToolTip(tr("Show the computed triangular mesh or nested grid outlines"));
    connect(computationalMeshAction_, &QAction::toggled, this, [this](bool visible) {
        scene_->setShowSubgridLines(visible);
        if (subgridItem_) {
            const QSignalBlocker blocker(layerTree_);
            subgridItem_->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked);
        }
    });

    toolbar_->addSeparator();

    // Zoom controls
    auto* zoomInAct = toolbar_->addAction(tr("Zoom +"));
    connect(zoomInAct, &QAction::triggered, this, [this]() {
        view_->scale(1.25, 1.25);
    });
    auto* zoomOutAct = toolbar_->addAction(tr("Zoom -"));
    connect(zoomOutAct, &QAction::triggered, this, [this]() {
        view_->scale(0.8, 0.8);
    });
    auto* fitAct = toolbar_->addAction(tr("Fit"));
    connect(fitAct, &QAction::triggered, this, [this]() {
        view_->fitInView(scene_->sceneRect(), Qt::KeepAspectRatio);
    });
}

void GridViewerWidget::setupLayerTree()
{
    layerTree_ = new QTreeWidget(this);
    layerTree_->setHeaderLabel(tr("Layers"));
    layerTree_->setMinimumWidth(140);
    layerTree_->setIndentation(16);

    layerTree_->setDragDropMode(QAbstractItemView::InternalMove);
    layerTree_->setDefaultDropAction(Qt::MoveAction);

    // Category items (always present, non-checkable headers)
    auto makeCategory = [this](const QString& name) {
        auto* item = new QTreeWidgetItem(layerTree_);
        item->setText(0, name);
        item->setFlags(Qt::ItemIsEnabled);
        QFont f = item->font(0);
        f.setBold(true);
        item->setFont(0, f);
        return item;
    };

    catDocument_    = makeCategory(tr("Document Layers"));
    catDocument_->setFlags(catDocument_->flags() | Qt::ItemIsDropEnabled);
    catBathymetry_  = makeCategory(tr("Bathymetry Controls"));
    catResults_     = makeCategory(tr("Results"));
    catParameters_  = makeCategory(tr("Parameters"));

    // Connections
    connect(layerTree_, &QTreeWidget::itemChanged,
            this, &GridViewerWidget::onLayerItemChanged);
    connect(layerTree_, &QTreeWidget::itemDoubleClicked,
            this, &GridViewerWidget::onLayerItemDoubleClicked);
    connect(layerTree_, &QTreeWidget::itemClicked, this,
            [this](QTreeWidgetItem* item, int) {
                if (workspaceSyncing_ || !workspaceProject_) return;
                const QString id = item->data(0, Qt::UserRole).toString();
                const auto* layer = workspaceProject_->document().layer(id);
                if (!layer || (layer->kind != WorkspaceLayerKind::ResultField &&
                               layer->kind != WorkspaceLayerKind::TimeFrame)) return;
                QString error;
                if (!selectWorkspaceResult(id, {}, &error)) coordLabel_->setText(error);
            });

    layerTree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(layerTree_, &QTreeWidget::customContextMenuRequested,
            this, &GridViewerWidget::onLayerTreeContextMenu);
    connect(layerTree_->model(), &QAbstractItemModel::rowsMoved,
            this, [this]() { persistWorkspaceLayerOrder(); });

    layerTree_->expandAll();
}

QIcon GridViewerWidget::colorIcon(const QColor& c) const
{
    QPixmap px(14, 14);
    px.fill(Qt::transparent);
    QPainter p(&px);
    p.setPen(Qt::darkGray);
    p.setBrush(c);
    p.drawRect(1, 1, 12, 12);
    return QIcon(px);
}

void GridViewerWidget::addBathymetryLayer(const QString& filename)
{
    removeBathymetryLayerItem();

    bathItem_ = new QTreeWidgetItem(catBathymetry_);
    bathItem_->setText(0, filename);
    bathItem_->setCheckState(0, Qt::Checked);
    bathItem_->setIcon(0, colorIcon(QColor(0, 100, 200)));
    bathItem_->setFlags(bathItem_->flags() | Qt::ItemIsUserCheckable);

    bathIsoItem_ = new QTreeWidgetItem(bathItem_);
    bathIsoItem_->setText(0, tr("Isolines"));
    bathIsoItem_->setCheckState(0, Qt::Unchecked);
    bathIsoItem_->setIcon(0, colorIcon(QColor(40, 40, 40)));
    bathIsoItem_->setFlags(bathIsoItem_->flags() | Qt::ItemIsUserCheckable);
    bathIsoItem_->setToolTip(0, tr("Double-click to change color"));

    bathIsoAutoItem_ = new QTreeWidgetItem(bathIsoItem_);
    bathIsoAutoItem_->setText(0, tr("Auto 10 levels [dbl-click]"));
    bathIsoAutoItem_->setFlags(bathIsoAutoItem_->flags() & ~Qt::ItemIsUserCheckable);

    catBathymetry_->setExpanded(true);
    bathItem_->setExpanded(true);
}

void GridViewerWidget::removeBathymetryLayer()
{
    if (!bathItem_ && (!grid_ || !grid_->isLoaded())) return;
    removeBathymetryLayerItem();

    clearSelection();

    if (grid_) {
        grid_->clear();
        scene_->setGridDataset(grid_);
        scene_->rebuildRaster();
    }
    coordLabel_->setText(tr("Bathymetry cleared"));
    emit gridClearRequested();
}

void GridViewerWidget::removeBathymetryLayerItem()
{
    if (!bathItem_) return;
    bathIsoAutoItem_ = nullptr;
    bathIsoItem_ = nullptr;
    delete bathItem_;
    bathItem_ = nullptr;
}

void GridViewerWidget::addResultLayer(const QString& filename)
{
    // Replace only the presentation node. The caller has already admitted the
    // new ResultDataset; removeResultLayer() would clear that newly published
    // model while tearing down the previous tree item.
    removeResultLayerItem();

    resultItem_ = new QTreeWidgetItem(catResults_);
    resultItem_->setText(0, filename);
    resultItem_->setCheckState(0, Qt::Checked);
    resultItem_->setIcon(0, colorIcon(QColor(200, 80, 80)));
    resultItem_->setFlags(resultItem_->flags() | Qt::ItemIsUserCheckable);

    resultIsoItem_ = new QTreeWidgetItem(resultItem_);
    resultIsoItem_->setText(0, tr("Isolines"));
    resultIsoItem_->setCheckState(0, Qt::Unchecked);
    resultIsoItem_->setIcon(0, colorIcon(QColor(200, 0, 0)));
    resultIsoItem_->setFlags(resultIsoItem_->flags() | Qt::ItemIsUserCheckable);
    resultIsoItem_->setToolTip(0, tr("Double-click to change color"));

    resultIsoAutoItem_ = new QTreeWidgetItem(resultIsoItem_);
    resultIsoAutoItem_->setText(0, tr("Auto 10 levels [dbl-click]"));
    resultIsoAutoItem_->setFlags(resultIsoAutoItem_->flags() & ~Qt::ItemIsUserCheckable);

    catResults_->setExpanded(true);
    resultItem_->setExpanded(true);
}

void GridViewerWidget::removeResultLayer()
{
    if (!resultItem_) return;
    if (standaloneResults_) {
        clearWorkspaceResult();
        emit workspacePresentationRequested();
        scene_->rebuildRaster();
        return;
    }
    removeResultLayerItem();

    clearResults();
    emit resultsClearRequested();
}

void GridViewerWidget::bindWorkspace(Project* project, const QString& viewId)
{
    if (workspaceProject_) disconnect(workspaceProject_, nullptr, this, nullptr);
    workspaceProject_ = project;
    workspaceViewId_ = viewId;
    if (workspaceProject_) {
        connect(workspaceProject_, &Project::sharedDataAboutToChange,
                this, &GridViewerWidget::clearWorkspaceResult);
        connect(workspaceProject_, &Project::layersChanged,
                this, &GridViewerWidget::syncWorkspaceLayerTree, Qt::QueuedConnection);
        connect(workspaceProject_, &Project::viewChanged, this,
                [this](const QString& changedView) {
                    if (changedView == workspaceViewId_) syncWorkspaceLayerTree();
                }, Qt::QueuedConnection);
    }
    syncWorkspaceLayerTree();
}

bool GridViewerWidget::selectWorkspaceResult(const QString& layerId,
                                              const QString& datasetId,
                                              QString* error)
{
    return selectWorkspaceResultInternal(layerId, datasetId, error, false);
}

bool GridViewerWidget::selectWorkspaceResultInternal(const QString& layerId,
    const QString& datasetId, QString* error, bool playback)
{
    if (!workspaceProject_) return false;
    const auto* layer = workspaceProject_->document().layer(layerId);
    if (!layer || (layer->kind != WorkspaceLayerKind::ResultField &&
                   layer->kind != WorkspaceLayerKind::TimeFrame)) {
        if (error) *error = tr("Select a result layer.");
        return false;
    }
    const QString anchorId = layer->datasetId;
    ResultDataset* dataset = workspaceProject_->cachedResultDatasetForPath(layer->sourcePath);
    const QString selectedId = datasetId.isEmpty() ? anchorId : datasetId;
    if (dataset && !dataset->seriesDatasetIds(anchorId).contains(selectedId)) {
        if (error) *error = tr("The selected frame is not available in this field's indexed series.");
        return false;
    }
    if (!playback) animPlayer_->setSelectionIntent(dataset, selectedId);
    if (!dataset) {
        if (selectedId != anchorId) {
            if (error) *error = tr("The result package must finish loading before selecting its frames.");
            return false;
        }
        workspaceProject_->clearResultPackageError(layer->sourcePath);
        if (!workspaceProject_->requestResultPackage(layer->sourcePath, {}, false, error)) return false;
    }
    const auto* view = workspaceProject_->view(workspaceViewId_);
    if (!view) return false;
    // Selecting an analysis field also makes that layer available on the map.
    // Other layers retain their independent order, opacity and blend settings.
    for (const auto& state : view->layers) {
        if (state.layerId == layerId && !state.visible) {
            WorkspaceLayerState visible = state;
            visible.visible = true;
            workspaceProject_->setLayerState(workspaceViewId_, visible);
            break;
        }
    }
    const bool selected = workspaceProject_->setResultSelection(
        workspaceViewId_, WorkspaceResultSelection{layerId, selectedId}, error);
    // An unchanged document selection emits no viewChanged signal. Returning
    // from a local preview still requires rebuilding that window's map stack.
    if (selected && standaloneResults_) {
        clearWorkspaceResult();
        emit workspacePresentationRequested();
    }
    return selected;
}

bool GridViewerWidget::openStandaloneResult(const QString& path, QString* error)
{
    auto candidate = std::make_unique<ResultDataset>();
    if (grid_ && grid_->isLoaded())
        candidate->setExpectedGridDims(grid_->rows(), grid_->cols());
    if (!candidate->loadSingleFile(path)) {
        if (error) *error = tr("Cannot open result file '%1': expected a readable, rectangular matrix of finite numbers.").arg(path);
        return false;
    }
    const QString datasetId = candidate->defaultDatasetId();
    const auto frame = candidate->frame(datasetId);
    if (!frame) {
        if (error) *error = tr("The standalone result frame is unavailable: %1").arg(path);
        return false;
    }

    // Admit and decode before detaching the previous display. No Project data
    // is re-indexed and another window can continue reading its package.
    clearSelection();
    clearWorkspaceResult();
    standaloneResults_ = std::move(candidate);
    activeResults_ = standaloneResults_.get();
    activeDatasetId_ = datasetId;
    activeFrame_ = frame;
    activeResultUnits_ = tr("unknown");
    activeResultDescription_ = tr("Standalone preview: %1 | units unknown | physical time unavailable")
        .arg(QFileInfo(path).fileName());
    resultContextLabel_->setText(activeResultDescription_);
    resultContextLabel_->setToolTip(tr("This preview is not saved in the project. Select a document result layer to return to its map."));
    animPlayer_->setSelectedDataset(standaloneResults_.get(), datasetId);
    gradient_->setEnabled(true);
    gradient_->setRange(frame->minVal, frame->maxVal);
    profileTool_->setFrameData(frame->values, frame->rows, frame->cols);
    profileTool_->setResultContext(activeResultDescription_, activeResultUnits_);
    coastTool_->setResultContext(activeResultDescription_, activeResultUnits_, false);
    AnalysisContext previewContext;
    previewContext.datasetId = datasetId;
    previewContext.field = tr("Standalone preview");
    previewContext.units = tr("unknown");
    profileTool_->setAnalysisContext(previewContext);
    coastTool_->setAnalysisContext(previewContext);
    scene_->clearWorkspaceRasterLayers();
    scene_->setOverlayPresentation(true, 1.0, 2.0);
    scene_->setOverlayData(frame->values, frame->rows, frame->cols,
                           frame->minVal, frame->maxVal);
    scene_->rebuildRaster();
    addResultLayer(tr("Standalone preview: %1").arg(QFileInfo(path).fileName()));
    coordLabel_->setText(tr("Loaded standalone preview (%1x%2)")
                            .arg(frame->rows).arg(frame->cols));
    emit terrainContextChanged();
    if (error) error->clear();
    return true;
}

quint64 GridViewerWidget::prepareWorkspaceResultPresentation(const QString& layerId,
    ResultDataset* dataset, const QString& id)
{
    if (standaloneResults_) clearWorkspaceResult();
    if (playbackRequestedGeneration_ && playbackRequestedGeneration_ == animPlayer_->selectionGeneration() &&
        playbackRequestedLayerId_ == layerId && playbackRequestedDataset_ == dataset && playbackRequestedDatasetId_ == id)
        return playbackRequestedGeneration_;
    if (playbackRequestedGeneration_ || activeResultLayerId_ != layerId || activeResults_ != dataset ||
        animPlayer_->currentDatasetId() != id)
        animPlayer_->setSelectionIntent(dataset, id);
    else animPlayer_->setSelectedDataset(dataset, id);
    return animPlayer_->selectionGeneration();
}

bool GridViewerWidget::acceptWorkspaceResultPresentation(const QString& layerId,
    ResultDataset* dataset, const QString& id, quint64 generation)
{
    if (playbackRequestedGeneration_ && (playbackRequestedLayerId_ != layerId ||
        playbackRequestedDataset_ != dataset || playbackRequestedDatasetId_ != id || playbackRequestedGeneration_ != generation)) return false;
    return animPlayer_->acceptPresentedDataset(dataset, id, generation);
}

bool GridViewerWidget::presentWorkspaceResult(
    const QString& layerId, ResultDataset* dataset, const QString& datasetId,
    const std::shared_ptr<FrameData>& frame, const WorkspaceLayerState& state, quint64 generation)
{
    if (!generation) generation = prepareWorkspaceResultPresentation(layerId, dataset, datasetId);
    if (!acceptWorkspaceResultPresentation(layerId, dataset, datasetId, generation)) return false;
    const auto metadata = dataset ? dataset->datasetMetadata(datasetId) : std::nullopt;
    if (!frame || !metadata) {
        clearWorkspaceResult();
        return false;
    }
    const bool seriesChanged = activeResults_ != dataset ||
        !dataset->seriesDatasetIds(activeDatasetId_).contains(datasetId);
    if (seriesChanged) {
        cancelBackgroundWork();
        coastTool_->resetScaleAuthority();
    }
    activeResults_ = dataset;
    activeResultLayerId_ = layerId;
    activeDatasetId_ = datasetId;
    activeFrame_ = frame;
    activeResultUnits_ = metadata->units;
    const bool segmentMaximum = metadata->datasetType == QStringLiteral("segment_maximum_water_surface_elevation");
    const bool maximum = metadata->datasetType == QStringLiteral("maximum_water_surface_elevation") || segmentMaximum;
    activeCoastSupported_ = maximum ||
        metadata->datasetType == QStringLiteral("water_surface_elevation");
    const QString time = std::isfinite(metadata->timeSeconds)
        ? tr("%1%2 s").arg(segmentMaximum ? tr("segment maximum accumulated through ")
            : metadata->isAccumulated() ? tr("accumulated through ")
            : metadata->isStatic() ? tr("evidence through ") : tr("t = "))
              .arg(metadata->timeSeconds, 0, 'g', 12)
        : tr("physical time unavailable");
    activeResultDescription_ = tr("%1 | %2 [%3] | %4")
        .arg(dataset->runId(), metadata->datasetType, metadata->units, time);
    if (metadata->requiresInundationMask())
        activeResultDescription_ += tr(" | Values apply only where land and inundation-extent masks are 1; zero outside is not an observed value");
    if (metadata->datasetType == QStringLiteral("first_inundation_arrival_time"))
        activeResultDescription_ += tr(" | Arrival is the first observed wet time (upper bound)");
    if (metadata->datasetType == QStringLiteral("inundation_duration"))
        activeResultDescription_ += tr(" | Duration uses right-endpoint wet intervals");
    if (metadata->datasetType == QStringLiteral("scientific_unreliable_region_mask"))
        activeResultDescription_ += tr(" | 1 marks output without scientific qualification");
    resultContextLabel_->setText(tr("Selected: %1").arg(activeResultDescription_));
    resultContextLabel_->setToolTip(tr("Legend, cursor probe and analysis use this selected layer. Other visible layers may be composited on the map."));
    applyingResultPresentation_ = true;
    presetCombo_->setCurrentText(state.palette);
    gradient_->loadPreset(state.palette);
    gradient_->setRange(state.rangeMinimum.value_or(frame->minVal),
                        state.rangeMaximum.value_or(frame->maxVal));
    // Workspace palettes/ranges are edited through their persisted layer controls.
    gradient_->setEnabled(false);
    applyingResultPresentation_ = false;
    scene_->setOverlayData(frame->values, frame->rows, frame->cols,
                           frame->minVal, frame->maxVal);
    profileTool_->setFrameData(frame->values, frame->rows, frame->cols);
    profileTool_->setResultContext(activeResultDescription_, metadata->units);
    coastTool_->setResultContext(activeResultDescription_, metadata->units, activeCoastSupported_);
    const auto analysisContext = AnalysisContext::fromDataset(dataset->runId(), *metadata);
    profileTool_->setAnalysisContext(analysisContext);
    coastTool_->setAnalysisContext(analysisContext);
    if (activeCoastSupported_) {
        coastTool_->setEtaMaxData(frame->values, frame->rows, frame->cols);
        if (coastTool_->hasRegion()) coastTool_->updateEtaMaxData();
    }
    if ((seriesChanged || regionScanPending_) && hasSelection_ && activeCoastSupported_)
        startRegionScan(selRowMin_, selRowMax_, selColMin_, selColMax_);
    regionScanPending_ = false;
    coordLabel_->clear();
    emit terrainContextChanged();
    return true;
}

void GridViewerWidget::presentWorkspaceResultLoading(const QString& layerId,
    ResultDataset* dataset, const QString& datasetId, quint64 generation)
{
    if (!generation) generation = prepareWorkspaceResultPresentation(layerId, dataset, datasetId);
    if (!acceptWorkspaceResultPresentation(layerId, dataset, datasetId, generation)) return;
    cancelBackgroundWork();
    regionScanPending_ = hasSelection_;
    activeResults_ = dataset;
    activeResultLayerId_ = layerId;
    activeDatasetId_ = datasetId;
    activeFrame_.reset();
    activeCoastSupported_ = false;
    activeResultDescription_ = tr("Loading %1 / %2").arg(dataset->runId(), datasetId);
    resultContextLabel_->setText(activeResultDescription_);
    profileTool_->clearFrameData();
    coastTool_->clearEtaMaxData();
    scene_->clearOverlay();
    coordLabel_->setText(tr("Reading the selected frame; cancellation is available in the status bar."));
    emit terrainContextChanged();
}

void GridViewerWidget::clearWorkspaceResult()
{
    regionScanPending_ = false;
    cancelBackgroundWork();
    activeResults_.clear();
    activeResultLayerId_.clear();
    activeDatasetId_.clear();
    activeFrame_.reset();
    activeResultDescription_.clear();
    activeResultUnits_.clear();
    activeCoastSupported_ = false;
    animPlayer_->setSelectedDataset(nullptr, {});
    if (standaloneResults_) {
        standaloneResults_.reset();
        removeResultLayerItem();
    }
    profileTool_->clearFrameData();
    profileTool_->setResultContext({}, {});
    coastTool_->setResultContext(tr("No result selected"), {}, false);
    scene_->clearOverlay();
    gradient_->setEnabled(true);
    if (grid_ && grid_->isLoaded()) gradient_->setRange(grid_->minValue(), grid_->maxValue());
    resultContextLabel_->setText(tr("No visible result selected"));
    coordLabel_->clear();
    emit terrainContextChanged();
}

void GridViewerWidget::syncWorkspaceLayerTree()
{
    if (workspaceSyncing_ || !catDocument_) return;
    workspaceSyncing_ = true;
    qDeleteAll(catDocument_->takeChildren());
    if (!workspaceProject_) {
        workspaceSyncing_ = false;
        return;
    }
    const WorkspaceViewState* view = workspaceProject_->view(workspaceViewId_);
    if (!view) {
        workspaceSyncing_ = false;
        return;
    }

    QHash<QString, QTreeWidgetItem*> items;
    for (const WorkspaceLayerState& state : view->layers) {
        const WorkspaceLayerData* layer = workspaceProject_->document().layer(state.layerId);
        if (!layer) continue;
        auto* item = new QTreeWidgetItem(catDocument_);
        item->setText(0, layer->name);
        item->setData(0, Qt::UserRole, layer->id);
        item->setData(0, Qt::UserRole + 1, WorkspaceLayerKindToString(layer->kind));
        item->setCheckState(0, state.visible ? Qt::Checked : Qt::Unchecked);
        Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable |
            Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled;
        if (layer->kind == WorkspaceLayerKind::Group) flags |= Qt::ItemIsDropEnabled;
        item->setFlags(flags);
        item->setToolTip(
            0, tr("opacity=%1 palette=%2 blend=%3\n%4")
                   .arg(state.opacity, 0, 'g', 3)
                   .arg(state.palette, state.blendMode, layer->sourcePath));
        items.insert(layer->id, item);
    }
    for (const WorkspaceLayerData& layer : workspaceProject_->layers()) {
        if (layer.parentId.isEmpty()) continue;
        QTreeWidgetItem* item = items.value(layer.id);
        QTreeWidgetItem* parent = items.value(layer.parentId);
        if (!item || !parent || item->parent() == parent) continue;
        if (QTreeWidgetItem* oldParent = item->parent()) oldParent->removeChild(item);
        parent->addChild(item);
    }
    catDocument_->setExpanded(true);
    for (QTreeWidgetItem* item : items) {
        if (item->data(0, Qt::UserRole + 1).toString() == QStringLiteral("group"))
            item->setExpanded(true);
    }
    if (items.contains(view->resultSelection.layerId))
        layerTree_->setCurrentItem(items.value(view->resultSelection.layerId));
    workspaceSyncing_ = false;
}

void GridViewerWidget::persistWorkspaceLayerOrder()
{
    if (workspaceSyncing_ || !workspaceProject_ || !catDocument_) return;
    QStringList order;
    std::function<void(QTreeWidgetItem*)> collect;
    collect = [&collect, &order](QTreeWidgetItem* parent) {
            for (int index = 0; index < parent->childCount(); ++index) {
                QTreeWidgetItem* child = parent->child(index);
                const QString id = child->data(0, Qt::UserRole).toString();
                if (!id.isEmpty()) order.push_back(id);
                collect(child);
            }
        };
    collect(catDocument_);
    workspaceSyncing_ = true;
    QString error;
    for (int index = 0; index < order.size(); ++index) {
        const WorkspaceViewState* view = workspaceProject_->view(workspaceViewId_);
        if (!view || index >= view->layers.size()) break;
        if (view->layers.at(index).layerId == order.at(index)) continue;
        if (!workspaceProject_->moveLayerInView(
                workspaceViewId_, order.at(index), index, &error)) {
            qWarning("Cannot persist layer order: %s", qPrintable(error));
            break;
        }
    }
    workspaceSyncing_ = false;
    syncWorkspaceLayerTree();
}

QPointF GridViewerWidget::viewCenter() const
{
    if (!view_ || !view_->viewport()) return {};
    return view_->mapToScene(view_->viewport()->rect().center());
}

double GridViewerWidget::viewZoom() const
{
    return view_ ? view_->transform().m11() : 1.0;
}

void GridViewerWidget::restoreView(const QPointF& center, const double zoom)
{
    if (!view_ || !std::isfinite(zoom) || zoom <= 0.0) return;
    restoringCamera_ = true;
    view_->resetTransform();
    view_->scale(zoom, zoom);
    view_->centerOn(center);
    restoringCamera_ = false;
}

void GridViewerWidget::removeResultLayerItem()
{
    if (!resultItem_) return;
    resultIsoAutoItem_ = nullptr;
    resultIsoItem_ = nullptr;
    delete resultItem_;
    resultItem_ = nullptr;
}

void GridViewerWidget::addParameterLayer(const QString& filename)
{
    removeParameterLayer();

    paramItem_ = new QTreeWidgetItem(catParameters_);
    paramItem_->setText(0, filename);
    paramItem_->setFlags(paramItem_->flags() | Qt::ItemIsEnabled);

    sourcesItem_ = new QTreeWidgetItem(paramItem_);
    sourcesItem_->setText(0, tr("Sources"));
    sourcesItem_->setCheckState(0, Qt::Checked);
    sourcesItem_->setIcon(0, colorIcon(Qt::red));
    sourcesItem_->setFlags(sourcesItem_->flags() | Qt::ItemIsUserCheckable);

    maskItem_ = new QTreeWidgetItem(paramItem_);
    maskItem_->setText(0, tr("Computation Mask"));
    maskItem_->setCheckState(0, Qt::Unchecked);
    maskItem_->setIcon(0, colorIcon(QColor(0, 200, 0)));
    maskItem_->setFlags(maskItem_->flags() | Qt::ItemIsUserCheckable);

    subgridItem_ = new QTreeWidgetItem(paramItem_);
    subgridItem_->setText(0, tr("Computational mesh / grid lines"));
    subgridItem_->setCheckState(0, computationalMeshAction_->isChecked() ? Qt::Checked : Qt::Unchecked);
    subgridItem_->setIcon(0, colorIcon(Qt::yellow));
    subgridItem_->setFlags(subgridItem_->flags() | Qt::ItemIsUserCheckable);
    subgridItem_->setToolTip(0, tr("Double-click to change color"));

    catParameters_->setExpanded(true);
    paramItem_->setExpanded(true);
}

void GridViewerWidget::removeParameterLayer()
{
    if (!paramItem_) return;
    sourcesItem_ = nullptr;
    maskItem_ = nullptr;
    subgridItem_ = nullptr;
    delete paramItem_;
    paramItem_ = nullptr;

    scene_->setParameterSet(nullptr);
    scene_->rebuildRaster();
}

void GridViewerWidget::onLayerItemChanged(QTreeWidgetItem* item, int)
{
    bool on = (item->checkState(0) == Qt::Checked);

    const QString workspaceLayerId = item->data(0, Qt::UserRole).toString();
    if (!workspaceSyncing_ && workspaceProject_ && !workspaceLayerId.isEmpty()) {
        const WorkspaceViewState* view = workspaceProject_->view(workspaceViewId_);
        if (view) {
            const auto found = std::find_if(
                view->layers.cbegin(), view->layers.cend(),
                [&workspaceLayerId](const WorkspaceLayerState& state) {
                    return state.layerId == workspaceLayerId;
                });
            if (found != view->layers.cend()) {
                WorkspaceLayerState state = *found;
                state.visible = on;
                workspaceProject_->setLayerState(workspaceViewId_, state);
                return;
            }
        }
    }

    if (item == bathItem_)           scene_->setShowBathymetry(on);
    else if (item == resultItem_)    { /* overlay visibility controlled by presence */ }
    else if (item == bathIsoItem_)   scene_->setShowBathIsolines(on);
    else if (item == resultIsoItem_) scene_->setShowOverlayIsolines(on);
    else if (item == sourcesItem_)   mapTools_->setSourcesVisible(on);
    else if (item == maskItem_)      scene_->setShowComputationMask(on);
    else if (item == subgridItem_)   computationalMeshAction_->setChecked(on);
}

void GridViewerWidget::onLayerItemDoubleClicked(QTreeWidgetItem* item, int)
{
    if (item == bathIsoItem_) {
        QColor c = QColorDialog::getColor(QColor(40,40,40), this, tr("Bath Isoline Color"));
        if (c.isValid()) {
            scene_->setBathIsolineColor(c);
            item->setIcon(0, colorIcon(c));
        }
    } else if (item == resultIsoItem_) {
        QColor c = QColorDialog::getColor(QColor(200,0,0), this, tr("Result Isoline Color"));
        if (c.isValid()) {
            scene_->setOverlayIsolineColor(c);
            item->setIcon(0, colorIcon(c));
        }
    } else if (item == subgridItem_) {
        QColor c = QColorDialog::getColor(Qt::yellow, this, tr("Subgrid Line Color"));
        if (c.isValid()) {
            scene_->setSubgridColor(c);
            item->setIcon(0, colorIcon(c));
        }
    } else if (item == bathIsoAutoItem_) {
        scene_->autoComputeBathIsolineLevels(10);
    } else if (item == resultIsoAutoItem_) {
        scene_->autoComputeOverlayIsolineLevels(10);
    }
}

void GridViewerWidget::onLayerTreeContextMenu(QPoint pos)
{
    auto* item = layerTree_->itemAt(pos);
    if (!item) return;

    QMenu menu;

    const QString workspaceLayerId = item->data(0, Qt::UserRole).toString();
    if (workspaceProject_ && !workspaceLayerId.isEmpty()) {
        const WorkspaceViewState* view = workspaceProject_->view(workspaceViewId_);
        if (view) {
            const auto found = std::find_if(
                view->layers.cbegin(), view->layers.cend(),
                [&workspaceLayerId](const WorkspaceLayerState& state) {
                    return state.layerId == workspaceLayerId;
                });
            if (found != view->layers.cend()) {
                WorkspaceLayerState original = *found;
                menu.addAction(tr("Set Opacity..."), this,
                    [this, original]() mutable {
                        bool accepted = false;
                        const double opacity = QInputDialog::getDouble(
                            this, tr("Layer Opacity"), tr("Opacity (0..1):"),
                            original.opacity, 0.0, 1.0, 2, &accepted);
                        if (!accepted) return;
                        original.opacity = opacity;
                        workspaceProject_->setLayerState(workspaceViewId_, original);
                    });
                QMenu* palette = menu.addMenu(tr("Palette"));
                for (const QString& value : {
                         QStringLiteral("ocean"), QStringLiteral("terrain"),
                         QStringLiteral("diverging"), QStringLiteral("hot")}) {
                    palette->addAction(value, this, [this, original, value]() mutable {
                        original.palette = value;
                        workspaceProject_->setLayerState(workspaceViewId_, original);
                    });
                }
                menu.addAction(tr("Set Palette Range..."), this,
                    [this, original]() mutable {
                        bool minimumAccepted = false;
                        const double currentMinimum =
                            original.rangeMinimum.value_or(0.0);
                        const double minimum = QInputDialog::getDouble(
                            this, tr("Palette Range"), tr("Minimum:"),
                            currentMinimum, -1.0e300, 1.0e300, 8,
                            &minimumAccepted);
                        if (!minimumAccepted) return;
                        bool maximumAccepted = false;
                        const double currentMaximum =
                            original.rangeMaximum.value_or(minimum + 1.0);
                        const double maximum = QInputDialog::getDouble(
                            this, tr("Palette Range"), tr("Maximum:"),
                            currentMaximum, -1.0e300, 1.0e300, 8,
                            &maximumAccepted);
                        if (!maximumAccepted) return;
                        if (!(minimum < maximum)) {
                            QMessageBox::warning(
                                this, tr("Invalid Palette Range"),
                                tr("Maximum must be greater than minimum."));
                            return;
                        }
                        original.rangeMinimum = minimum;
                        original.rangeMaximum = maximum;
                        workspaceProject_->setLayerState(
                            workspaceViewId_, original);
                    });
                menu.addAction(tr("Use Automatic Palette Range"), this,
                    [this, original]() mutable {
                        original.rangeMinimum.reset();
                        original.rangeMaximum.reset();
                        workspaceProject_->setLayerState(
                            workspaceViewId_, original);
                    });
                QMenu* blend = menu.addMenu(tr("Blend Mode"));
                for (const QString& value : {
                         QStringLiteral("normal"), QStringLiteral("multiply"),
                         QStringLiteral("screen")}) {
                    blend->addAction(value, this, [this, original, value]() mutable {
                        original.blendMode = value;
                        workspaceProject_->setLayerState(workspaceViewId_, original);
                    });
                }
                menu.addSeparator();
            }
        }
    }

    if (item == bathItem_ || item == catBathymetry_) {
        if (bathItem_) {
            menu.addAction(tr("Remove"), this, [this]() {
                removeBathymetryLayer();
            });
        }
    } else if (item == resultItem_ || item == catResults_) {
        if (resultItem_) {
            menu.addAction(tr("Remove"), this, [this]() {
                removeResultLayer();
            });
        }
    } else if (item == paramItem_ || item == catParameters_) {
        if (paramItem_) {
            menu.addAction(tr("Remove"), this, [this]() {
                removeParameterLayer();
            });
        }
    }

    if (!menu.isEmpty())
        menu.exec(layerTree_->viewport()->mapToGlobal(pos));
}

void GridViewerWidget::setGridDataset(GridDataset* grid, const QString& filename)
{
    clearSelection();
    grid_ = grid;
    mapTools_->setGridDataset(grid);
    scene_->setGridDataset(grid);
    profileTool_->setGridDataset(grid);
    coastTool_->setGridDataset(grid);
    if (grid && grid->isLoaded()) {
        if (!filename.isEmpty())
            addBathymetryLayer(filename);

        gradient_->setRange(grid->minValue(), grid->maxValue());

        // If results were loaded before bathymetry, update transpose dims
        // and reload the current frame with correct orientation
        if (standaloneResults_) {
            standaloneResults_->setExpectedGridDims(grid->rows(), grid->cols());
            onFrameChanged(animPlayer_->currentTimestep());
        } else if (results_ && results_->isLoaded()) {
            // New dimensions re-interpret every frame's orientation.
            results_->setExpectedGridDims(grid->rows(), grid->cols());
            int curFrame = animPlayer_->currentTimestep();
            auto frame = results_->frame(curFrame);
            if (frame) {
                scene_->setOverlayData(frame->values, frame->rows, frame->cols,
                                       frame->minVal, frame->maxVal);
                gradient_->setRange(frame->minVal, frame->maxVal);
                coastTool_->setEtaMaxData(frame->values, frame->rows, frame->cols);
                if (coastTool_->hasRegion()) {
                    coastTool_->updateEtaMaxData();
                }
            }
        }

        scene_->rebuildRaster();
        view_->fitInView(scene_->sceneRect(), Qt::KeepAspectRatio);
    }
    emit terrainContextChanged();
}

bool GridViewerWidget::terrainEditingPresentation() const
{
    return terrainPresentationAllowed_ && grid_ && grid_->isLoaded() && !activeResults_ && !activeFrame_ &&
        !scene_->hasOverlayData() && scene_->workspaceRasterLayerCount() == 0 &&
        scene_->sceneRect() == QRectF(0, 0, grid_->cols(), grid_->rows());
}

void GridViewerWidget::setTerrainEditingPresentation(const bool allowed)
{
    terrainPresentationAllowed_ = allowed;
    emit terrainContextChanged();
}

void GridViewerWidget::setBuildingMapStatus(const QString& text)
{
    buildingMapStatus_->setText(text);
}

void GridViewerWidget::setResultDataset(ResultDataset* results)
{
    // Any scan in flight is still reading the outgoing dataset.
    clearWorkspaceResult();

    results_ = results;
    animPlayer_->setResultDataset(results);
}

void GridViewerWidget::setParameterSet(ParameterSet* params, const QString& filename)
{
    mapTools_->setParameterSet(params);
    scene_->setParameterSet(params);
    if (params) {
        coastTool_->setMinDepth(params->minimumDepthToCalculate());
        if (!filename.isEmpty())
            addParameterLayer(filename);
    }
}

void GridViewerWidget::setTileProvider(TileProvider* provider)
{
    scene_->setTileProvider(provider);
}

void GridViewerWidget::setOverlayData(const std::vector<double>& values, int rows, int cols,
                                       double minVal, double maxVal)
{
    scene_->setOverlayData(values, rows, cols, minVal, maxVal);
    emit terrainContextChanged();
    scene_->rebuildRaster();
}

void GridViewerWidget::clearOverlay()
{
    scene_->clearOverlay();
    emit terrainContextChanged();
    scene_->rebuildRaster();
}

void GridViewerWidget::clearResults()
{
    if (standaloneResults_) {
        clearSelection();
        clearWorkspaceResult();
        emit workspacePresentationRequested();
        scene_->rebuildRaster();
        return;
    }
    clearSelection();
    clearWorkspaceResult();
    if (results_)
        results_->clear();
    // The tool keeps its own copy of the frame; without this a later selection
    // would plot a histogram of results that are no longer loaded.
    coastTool_->clearEtaMaxData();
    scene_->clearOverlay();
    animPlayer_->setResultDataset(nullptr);
    scene_->rebuildRaster();
    coordLabel_->setText(tr("Results cleared"));
}

void GridViewerWidget::onFrameChanged(int timestep, quint64 generation)
{
    if (!activeResultLayerId_.isEmpty()) return;
    ResultDataset* source = standaloneResults_ ? standaloneResults_.get() : results_;
    if (!source) return;

    const QString id = animPlayer_->currentDatasetId();
    auto frame = generation ? source->frame(id) : source->frame(timestep);
    if (!frame) return;
    if (generation && !animPlayer_->acceptPresentedDataset(source, id, generation)) return;
    if (standaloneResults_) activeFrame_ = frame;

    // Update gradient range to match overlay data
    gradient_->setRange(frame->minVal, frame->maxVal);
    gradient_->update();

    // Update map overlay
    scene_->setOverlayData(frame->values, frame->rows, frame->cols,
                           frame->minVal, frame->maxVal);
    scene_->rebuildRaster();
    emit terrainContextChanged();

    // Update profile tool
    profileTool_->setFrameData(frame->values, frame->rows, frame->cols);

    // Update coast histogram tool with current frame as eta data
    if (standaloneResults_) return;
    coastTool_->setEtaMaxData(frame->values, frame->rows, frame->cols);

    if (coastTool_ && coastTool_->hasRegion()) {
        coastTool_->updateEtaMaxData();
    }
}

void GridViewerWidget::updateStatusLabel(QPointF scenePos)
{
    int col = static_cast<int>(scenePos.x());
    int row = static_cast<int>(scenePos.y());

    if (!scene_ || !scene_->sceneRect().contains(scenePos)) {
        coordLabel_->setText(QString());
        return;
    }

    double depth = scene_->valueAt(row, col);
    QString text = tr("(%1, %2)").arg(row).arg(col);

    // Depth from bathymetry
    if (grid_ && grid_->isLoaded())
        text += tr("  D: %1 m").arg(depth, 0, 'f', 2);

    // Probe the exact selected dataset, including its units, not a stale eta frame.
    double probeValue = depth;
    if (activeFrame_ && row >= 0 && col >= 0 &&
        row < activeFrame_->rows && col < activeFrame_->cols) {
        probeValue = activeFrame_->value(row, col);
        text += tr("  %1: %2 %3").arg(activeDatasetId_)
            .arg(probeValue, 0, 'g', 12).arg(activeResultUnits_);
    } else if (scene_->hasOverlayData() && !activeFrame_) {
        double wave = scene_->overlayValueAt(row, col);
        text += tr("  Eta: %1 m").arg(wave, 0, 'f', 4);
        probeValue = wave;
    }

    // World coords if georeferenced
    if (grid_ && grid_->isGeoreferenced()) {
        double lon = grid_->worldX(col);
        double lat = grid_->worldY(row);
        text += tr("  |  %1, %2").arg(lon, 0, 'f', 4).arg(lat, 0, 'f', 4);
    }

    emit cellHovered(row, col, probeValue);
    coordLabel_->setText(text);
}

void GridViewerWidget::clearSelection() {
    cancelBackgroundWork();
    hasSelection_ = false;

    if (scene_) {
        scene_->clearSelectionRegion();
    }

    if (coastTool_) {
        coastTool_->clearRegion();
    }
}

// Scans every frame over the selected region for the largest |eta|, so the
// histogram keeps one scale across the whole animation instead of rescaling per
// frame. Runs off the GUI thread: it parses each frame from disk.
void GridViewerWidget::startRegionScan(int rowMin, int rowMax, int colMin, int colMax)
{
    cancelBackgroundWork();

    ResultDataset* scanDataset = activeResults_ ? activeResults_.data() : results_;
    if (!scanDataset || !scanDataset->isLoaded() || !coastTool_ ||
        (activeResults_ && !activeCoastSupported_)) {
        return;
    }

    const QStringList datasetIds = scanDataset->seriesDatasetIds(
        activeDatasetId_.isEmpty() ? scanDataset->defaultDatasetId() : activeDatasetId_);
    const int selectionId = coastTool_->currentSelectionId();

    auto cancelled = std::make_shared<std::atomic_bool>(false);
    regionScanCancelled_ = cancelled;

    QVector<ResultDataset::FrameReadRequest> requests;
    requests.reserve(datasetIds.size());
    for (const auto& id : datasetIds) {
        if (const auto request = scanDataset->frameReadRequest(id)) requests.push_back(*request);
    }

    regionScan_ = QtConcurrent::run(
        [requests = std::move(requests), cancelled, rowMin, rowMax, colMin, colMax]() {
            double globalMax = 0;
            LoadControl control;
            control.cancelled = [cancelled]() { return cancelled->load(); };

            for (const auto& request : requests) {
                if (cancelled->load()) {
                    return 0.0;
                }

                auto frame = ResultDataset::readFrame(request, control);
                if (!frame) continue;
                // An all-zero frame cannot hold the largest |eta|.
                if (frame->maxVal == 0 && frame->minVal == 0) continue;

                for (int r = rowMin; r <= rowMax; ++r) {
                    for (int c = colMin; c <= colMax; ++c) {
                        if ((c & 4095) == 0 && cancelled->load()) return 0.0;
                        if (r >= frame->rows || c >= frame->cols) {
                            continue;
                        }

                        const size_t idx = static_cast<size_t>(r) * frame->cols + c;
                        if (idx >= frame->values.size()) {
                            continue;
                        }

                        globalMax = std::max(globalMax, std::abs(frame->values[idx]));
                    }
                }
            }

            return globalMax;
        });

    regionScan_.then(this, [this, selectionId, cancelled](double globalMax) {
        if (cancelled->load()) {
            return;
        }
        coastTool_->setGlobalMaxEta(globalMax, selectionId);
    });
}

void GridViewerWidget::cancelBackgroundWork()
{
    if (regionScanCancelled_) {
        regionScanCancelled_->store(true);
    }

    // Immutable read requests own no QObject. Cancellation is checked inside
    // bounded read/decode chunks before joining this view's worker.
    if (regionScan_.isRunning()) {
        regionScan_.waitForFinished();
    }

    regionScanCancelled_.reset();
    regionScan_ = QFuture<double>();
}

bool GridViewerWidget::showFirstResultFrame()
{
    if (standaloneResults_) return activeFrame_ != nullptr;
    if (!activeResultLayerId_.isEmpty()) return activeFrame_ != nullptr;
    if (!results_) {
        return false;
    }

    // Frames are keyed by the timestep in the file name, so the first key is not
    // generally 0.
    const QList<int> timesteps = results_->timesteps();
    if (timesteps.isEmpty()) {
        return false;
    }

    // Routed through the frame-display path rather than pushing samples at the
    // tools directly: the map overlay and the gradient legend have to move to the
    // new result set too, or they keep showing the previous one.
    onFrameChanged(timesteps.first());
    return true;
}

// A new result set invalidates the scale the histogram was drawn against: the
// scan that produced it measured frames that are no longer loaded.
void GridViewerWidget::onResultSourceChanged()
{
    cancelBackgroundWork();

    if (!coastTool_) {
        return;
    }

    coastTool_->resetScaleAuthority();

    // Re-arm against the frames now loaded, so the selection keeps a scale
    // measured over the whole animation rather than one frame.
    if (hasSelection_) {
        startRegionScan(selRowMin_, selRowMax_, selColMin_, selColMax_);
    }
}
