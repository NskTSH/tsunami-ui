#include "GridViewerWidget.h"
#include "GridScene.h"
#include "GradientEditor.h"
#include "ColorSchemeCatalog.h"
#include "ColorSchemeEditor.h"
#include "LayerPropertiesWidget.h"
#include "MapLegend.h"
#include "MapToolBox.h"
#include "AnimationPlayer.h"
#include "ProfileTool.h"
#include "CoastHistogramTool.h"
#include "MarigramTool.h"
#include "WorkspaceMapTools.h"
#include "BuildingMapTools.h"
#include "DomainMapTools.h"
#include "model/GridDataset.h"
#include "model/NativeFilePath.h"
#include "model/ApplicationStateRepository.h"
#include "model/ResultDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "model/ProjectStorage.h"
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
#include <QLineF>
#include <QKeySequence>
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
#include <QToolButton>
#include <QFrame>
#include <QKeyEvent>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QTimer>
#include "HybridOverlay.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

// One line of text shortened in the middle to the available width; the whole
// text (with an explanation) is the tooltip.
class ElidedLabel final : public QLabel
{
public:
    using QLabel::QLabel;
    void setFullText(const QString& text, const QString& toolTip)
    {
        full_ = text;
        setToolTip(toolTip);
        elide();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        elide();
    }
    QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }

private:
    void elide() { setText(fontMetrics().elidedText(full_, Qt::ElideMiddle, std::max(0, contentsRect().width()))); }
    QString full_;
};

} // namespace

// Map view with mouse tracking and wheel zoom.
class TrackingGraphicsView : public QGraphicsView
{
public:
    using QGraphicsView::QGraphicsView;
    std::function<void(QPointF)> onMouseMove;
    std::function<void()> onCameraChanged;
    std::function<void()> onMouseLeave;
    std::function<void()> onMousePress;
    std::function<void()> onMouseRelease;
    // The user is moving the map (dragging it or turning the wheel), not the
    // window laying it out.
    bool navigating() const { return dragging_ || wheeling_ || keying_; }

protected:
    // Dragging moves the map under the ordinary arrow, not a hand.
    void mousePressEvent(QMouseEvent* event) override {
        if (onMousePress) onMousePress();
        dragging_ = dragMode() == QGraphicsView::ScrollHandDrag && event->button() == Qt::LeftButton;
        QGraphicsView::mousePressEvent(event);
        keepArrow();
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        QGraphicsView::mouseReleaseEvent(event);
        dragging_ = false;
        keepArrow();
        if (onMouseRelease) onMouseRelease();
    }

    void leaveEvent(QEvent* event) override {
        QGraphicsView::leaveEvent(event);
        if (onMouseLeave) onMouseLeave();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        QGraphicsView::mouseMoveEvent(event);
        if (onMouseMove) {
            onMouseMove(mapToScene(event->pos()));
        }
    }

    void keyPressEvent(QKeyEvent* event) override {
        keying_ = true;
        QGraphicsView::keyPressEvent(event);
        keying_ = false;
    }

    void wheelEvent(QWheelEvent* event) override {
        const double factor = (event->angleDelta().y() > 0) ? 1.25 : 0.8;
        wheeling_ = true;
        scale(factor, factor);
        if (onCameraChanged) onCameraChanged();
        wheeling_ = false;
        event->accept();
    }

private:
    void keepArrow() {
        if (dragMode() == QGraphicsView::ScrollHandDrag) viewport()->setCursor(Qt::ArrowCursor);
    }
    bool dragging_ = false;
    bool wheeling_ = false;
    bool keying_ = false;
};

GridViewerWidget::GridViewerWidget(QWidget* parent)
    : QWidget(parent)
{
    setupUI();
}

GridViewerWidget::~GridViewerWidget()
{
    delete marigramTool_.data();
    // Unwind the worker before either the shared source or the private preview
    // can be destroyed.
    cancelBackgroundWork();
    // Child teardown detaches the scene from the view, which moves the scroll
    // bars of a zoomed map; no camera change may reach the window then, since
    // it is being destroyed itself.
    blockSignals(true);
    if (view_) {
        view_->removeEventFilter(this);
        view_->viewport()->removeEventFilter(this);
        view_->horizontalScrollBar()->disconnect(this);
        view_->verticalScrollBar()->disconnect(this);
    }
    // The properties may live on in a dock: they must not ask this map any more.
    if (layerProperties_) {
        layerProperties_->disconnect(this);
        layerProperties_->setDataRangeProvider({});
        layerProperties_->bind(nullptr, {});
    }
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

    gradient_ = new GradientEditor(this);
    scene_ = new GridScene(this);
    scene_->setShowSources(false);
    // How each line overlay is drawn until its layer style says otherwise.
    lineDefaults_.insert(MapOverlayRole::ComputationalGrid, {scene_->subgridColor(), scene_->subgridWidth()});
    lineDefaults_.insert(MapOverlayRole::Shoreline, {scene_->shorelineColor(), scene_->shorelineWidth()});
    lineDefaults_.insert(MapOverlayRole::HybridLines, {scene_->stripSeamColor(), scene_->stripSeamWidth()});
    lineDefaults_.insert(MapOverlayRole::HybridMesh, {scene_->dgMeshColor(), scene_->dgMeshWidth()});
    lineDefaults_.insert(MapOverlayRole::HybridGrid, {scene_->cellGridColor(), scene_->cellGridWidth()});

    // Map + gradient legend side by side (the central working area)
    auto* mapRow = new QHBoxLayout;
    mapRow->setSpacing(2);

    auto* trackView = new TrackingGraphicsView(scene_, this);
    view_ = trackView;
    view_->setRenderHint(QPainter::Antialiasing, false);
    view_->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    view_->setDragMode(QGraphicsView::ScrollHandDrag);
    view_->viewport()->setCursor(Qt::ArrowCursor);
    view_->setMouseTracking(true);
    // The map can be moved past the raster's edges: one raster size of room on
    // every side. Dragging and the wheel move it, so there are no scroll bars.
    view_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // A new extent is no camera move: the map stays where it was and nothing
    // reaches the project (two windows on one view would otherwise hand each
    // other the intermediate positions of every reload).
    const auto roomAround = [this](const QRectF& rect) {
        const QPointF center = viewCenter();
        const QScopedValueRollback<bool> restoring(restoringCamera_, true);
        view_->setSceneRect(rect.isEmpty() ? QRectF()
            : rect.adjusted(-rect.width(), -rect.height(), rect.width(), rect.height()));
        if (!rect.isEmpty()) view_->centerOn(center);
    };
    connect(scene_, &QGraphicsScene::sceneRectChanged, view_, roomAround);
    roomAround(scene_->sceneRect());
    // The info cursor's label: what lies under the pointer.
    infoCursorLabel_ = new QLabel(view_->viewport());
    infoCursorLabel_->setObjectName(QStringLiteral("mapInfoCursorLabel"));
    infoCursorLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
    infoCursorLabel_->setTextFormat(Qt::PlainText);
    infoCursorLabel_->setStyleSheet(QStringLiteral(
        "QLabel { background: palette(base); color: palette(text); border: 1px solid palette(mid);"
        " border-radius: 3px; padding: 3px 6px; }"));
    infoCursorLabel_->hide();
    trackView->onMouseLeave = [this] { infoCursorLabel_->hide(); };
    mapTools_ = new WorkspaceMapTools(view_, scene_, this);
    marigramTool_ = new MarigramTool(this);
    marigramTool_->hide();
    connect(marigramTool_, &MarigramTool::markersChanged, this, [this] {
        mapTools_->setMarigramMarkers(marigramTool_->markers());
    });
    connect(marigramTool_, &MarigramTool::cancelRequested, this, &GridViewerWidget::cancelActiveTool);
    connect(this, &GridViewerWidget::terrainContextChanged, this, &GridViewerWidget::refreshMarigramSource);
    buildingMapTools_ = new BuildingMapTools(view_, scene_, this);
    domainMapTools_ = new DomainMapTools(view_, scene_, this);

    setupToolbar();
    mapRow->addWidget(toolBox_);
    setupToolHint();

    // The selected result is named in the status line under the map.
    resultContextLabel_ = new ElidedLabel(this);
    resultContextLabel_->setObjectName(QStringLiteral("activeResultContext"));
    setResultContext(tr("No result selected"));
    // Why building editing is unavailable: shown by the tool hint, not as a row.
    buildingMapStatus_ = new QLabel(tr("Building map: load registered terrain and declare its source CRS/datum."), this);
    buildingMapStatus_->setObjectName(QStringLiteral("buildingMapContext"));
    buildingMapStatus_->hide();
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
    connect(mapTools_, &WorkspaceMapTools::profilePolylineChanged, this, [this](const QVector<QPointF>& points) {
        if (workspaceProject_ && !stepToolsAvailable_) workspaceProject_->setProfilePolyline(workspaceViewId_, points);
    });
    connect(mapTools_, &WorkspaceMapTools::annotationsChanged, this, [this](const QList<WorkspaceAnnotation>& items) {
        if (workspaceProject_ && !stepToolsAvailable_) workspaceProject_->setAnnotations(items);
    });
    connect(mapTools_, &WorkspaceMapTools::gaugePlaced, this, [this](double x, double y) {
        // The main map routes placement through GaugePanel, which also selects
        // the new row. Secondary maps publish to the same project document.
        if (!workspaceProject_ || stepToolsAvailable_) return;
        auto gauges = workspaceProject_->document().gauges();
        qsizetype ordinal = 1;
        QString id;
        do {
            id = QStringLiteral("gauge-%1").arg(ordinal++);
        } while (std::any_of(gauges.cbegin(), gauges.cend(), [&id](const auto& gauge) { return gauge.id == id; }));
        gauges.append({id, x, y});
        QString error;
        if (!workspaceProject_->setGauges(gauges, &error)) {
            gestureMessage_ = error;
            refreshToolHint();
        }
    });
    // Only the user moves the camera. Dragging, the wheel and the keys move the
    // map in many small steps; the project records the camera once the
    // movement settles (each recorded step copies and compares the whole
    // workspace document and refreshes every panel), and a pending one before
    // the next press, so no edit ever lands between them. The commands (zoom,
    // fit, a new terrain fitted) record their camera themselves. A viewport
    // laid out anew or a new extent records nothing: two windows on one view
    // would hand each other the intermediate positions.
    cameraSettleTimer_ = new QTimer(this);
    cameraSettleTimer_->setSingleShot(true);
    cameraSettleTimer_->setInterval(250);
    connect(cameraSettleTimer_, &QTimer::timeout, this, &GridViewerWidget::commitCamera);
    auto notifyCamera = [this, trackView]() {
        reportMapViewport();
        if (restoringCamera_ || !trackView->navigating()) return;
        emit cameraMoving(viewCenter(), viewZoom());
        cameraSettleTimer_->start();
    };
    trackView->onCameraChanged = notifyCamera;
    const auto flushCamera = [this] {
        if (cameraSettleTimer_->isActive()) commitCamera();
    };
    trackView->onMousePress = flushCamera;
    trackView->onMouseRelease = flushCamera;
    connect(view_->horizontalScrollBar(), &QScrollBar::valueChanged, this, notifyCamera);
    connect(view_->verticalScrollBar(), &QScrollBar::valueChanged, this, notifyCamera);
    trackView->onMouseMove = [this](QPointF pos) { updateStatusLabel(pos); };

    mapRow->addWidget(view_, 1);
    // The colour model of the map and of exported legends; not shown beside the
    // map any more (the legend is a layer property drawn over the map).
    gradient_->hide();
    gradient_->resize(90, 260);
    mainLayout->addLayout(mapRow, 1);

    // Status line: cursor position and value on the left, selected result on the right.
    auto* statusRow = new QHBoxLayout;
    statusRow->setContentsMargins(4, 0, 4, 0);
    coordLabel_ = new QLabel(this);
    coordLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusRow->addWidget(coordLabel_, 1);
    statusRow->addWidget(resultContextLabel_, 1);
    mainLayout->addLayout(statusRow);

    // Dock-hosted panels: created here, placed into docks by MainWindow.
    setupLayerTree();

    // The time row under the map, shown while the selected result has frames.
    animPlayer_ = new AnimationPlayer(this);
    animPlayer_->setObjectName(QStringLiteral("mapTimeline"));
    animPlayer_->setVisible(false);
    mainLayout->insertWidget(mainLayout->count() - 1, animPlayer_);
    connect(animPlayer_, &AnimationPlayer::animatableChanged, animPlayer_, &QWidget::setVisible);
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

    auto* analysisPanels = new QWidget(this);
    analysisPanels->hide();   // MainWindow places each panel into a dock.
    profileTool_ = new ProfileTool(analysisPanels);
    coastTool_ = new CoastHistogramTool(analysisPanels);
    connect(coastTool_, &CoastHistogramTool::outlineChanged, this, &GridViewerWidget::updateAnalysisOutlines);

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
    // The start and end marks of the coast stretches; the bar under the pointer.
    connect(coastTool_, &CoastHistogramTool::coastEndsChanged, this, &GridViewerWidget::updateAnalysisOutlines);
    connect(coastTool_, &CoastHistogramTool::sampleHovered, this,
            [this](bool valid, const QPointF& point, const QString&) {
        if (mapTools_) mapTools_->setCoastHover(valid ? std::optional<QPointF>(point) : std::nullopt);
    });

    // Connect gradient changes to scene rebuild
    connect(gradient_, &GradientEditor::gradientChanged, this, [this]() {
        if (applyingResultPresentation_) return;
        scene_->setGradient(gradient_);
        scene_->rebuildRaster();
    });
    connect(gradient_, &GradientEditor::editRequested, this, [this] { openPaletteWindow(); });

    scene_->setGradient(gradient_);
}

void GridViewerWidget::setupToolbar()
{
    toolBox_ = new MapToolBox(this);
    auto* navigation = new QToolBar(this);
    navigation->setObjectName(QStringLiteral("mapViewToolbar"));
    auto* analysis = qobject_cast<QToolBar*>(mapTools_->toolsWidget());
    auto* domain = qobject_cast<QToolBar*>(domainMapTools_->toolsWidget());
    auto* buildings = qobject_cast<QToolBar*>(buildingMapTools_->toolsWidget());
    const auto configure = [this](QAction* action, const char* icon, const char* shortcut) {
        toolBox_->configureAction(action, QString::fromLatin1(icon), QKeySequence(QString::fromLatin1(shortcut)));
    };
    const auto add = [this, &configure](QToolBar* section, const QString& text, const char* name,
                                       const char* icon, const char* shortcut, bool checkable, auto callback) {
        auto* action = section->addAction(text, this, callback);
        action->setObjectName(QString::fromLatin1(name));
        action->setCheckable(checkable);
        configure(action, icon, shortcut);
        return action;
    };
    panAction_ = add(navigation, tr("Cursor"), "mapPanAction", "cursor", "Esc", true,
        [this] { cancelActiveTool(); });
    infoCursorAction_ = add(navigation, tr("Info cursor"), "mapInfoCursorAction", "info-cursor", "Alt+Shift+H", true,
        [this] { activateCanvasTool(CanvasTool::InfoCursor); });
    add(navigation, tr("Zoom in"), "mapZoomInAction", "zoom-in", "Alt+Shift+I", false, [this] {
        view_->scale(1.25, 1.25);
        reportMapViewport();
        emit cameraChanged(viewCenter(), viewZoom());
    });
    add(navigation, tr("Zoom out"), "mapZoomOutAction", "zoom-out", "Alt+Shift+O", false, [this] {
        view_->scale(0.8, 0.8);
        reportMapViewport();
        emit cameraChanged(viewCenter(), viewZoom());
    });
    zoomRectangleAction_ = add(navigation, tr("Zoom to rectangle"), "mapZoomRectangleAction", "zoom-box", "Alt+Shift+X", true,
        [this] { activateCanvasTool(CanvasTool::ZoomRectangle); });
    auto* fit = add(navigation, tr("Fit whole grid"), "mapFitAction", "fit", "Alt+Shift+F", false, [this] {
        view_->fitInView(scene_->sceneRect(), Qt::KeepAspectRatio);
        reportMapViewport();
        emit cameraChanged(viewCenter(), viewZoom());
    });
    // Keep the command name used by the existing map-capture entry points.
    fit->setText(tr("Fit"));
    struct ExistingTool { QToolBar* section; const char* name; const char* icon; const char* shortcut; };
    const ExistingTool tools[] = {
        {analysis, "drawMapProfileAction", "profile", "Alt+Shift+P"},
        {analysis, "placeMapGaugeAction", "gauge", "Alt+Shift+G"},
        {analysis, "addMapAnnotationAction", "label", "Alt+Shift+L"},
        {domain, "domainMapChooseTarget", "target", "Alt+Shift+T"},
        {domain, "domainMapDraw", "domain-draw", "Alt+Shift+D"},
        {domain, "domainMapMove", "domain-move", "Alt+Shift+U"},
        {domain, "domainMapResize", "domain-resize", "Alt+Shift+R"},
        {buildings, "buildingMapSelect", "building-select", "Alt+Shift+S"},
        {buildings, "buildingMapDraw", "building-draw", "Alt+Shift+B"},
        {buildings, "buildingMapMoveVertex", "building-vertex", "Alt+Shift+V"},
        {buildings, "buildingMapMoveBuilding", "building-move", "Alt+Shift+N"},
    };
    for (const auto& tool : tools)
        configure(tool.section->findChild<QAction*>(QString::fromLatin1(tool.name)), tool.icon, tool.shortcut);
    regionAction_ = add(analysis, tr("Coastal maximum heights in a polygon"), "regionHistogramAction",
                        "coast", "Alt+Shift+C", true, [this] { activateCanvasTool(CanvasTool::CoastPolygon); });
    measureAction_ = add(analysis, tr("Measure distance"), "mapMeasureDistanceAction",
                         "measure", "Alt+Shift+M", true, [this] { activateCanvasTool(CanvasTool::Measure); });
    marigramAction_ = new QAction(tr("Marigram"), analysis);
    marigramAction_->setObjectName(QStringLiteral("mapMarigramAction"));
    marigramAction_->setCheckable(true);
    connect(marigramAction_, &QAction::triggered, this, [this] { activateCanvasTool(CanvasTool::Marigram); });
    analysis->insertAction(analysis->findChild<QAction*>(QStringLiteral("addMapAnnotationAction")), marigramAction_);
    configure(marigramAction_, "marigram", "Alt+Shift+Y");
    refreshMarigramSource();
    toolBox_->addSection(navigation, false);
    toolBox_->addSection(analysis);
    toolBox_->setModelToolbars(domain, buildings);
    panAction_->setChecked(true);

    // Overlay switches; the layer tree shows them as checkable layers.
    computationalMeshAction_ = new QAction(tr("Computational mesh / grid"), this);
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
    setupHybridActions();
}

void GridViewerWidget::setupToolHint()
{
    // Shown over the top of the map while a tool is active (its hint, Finish,
    // Remove, Cancel), and briefly after an action reports a result or refusal.
    toolHint_ = new QFrame(view_);
    toolHint_->setObjectName(QStringLiteral("mapToolHint"));
    toolHint_->setStyleSheet(QStringLiteral(
        "QFrame#mapToolHint { background: palette(window); border: 1px solid palette(mid); border-radius: 6px; }"));
    auto* layout = new QHBoxLayout(toolHint_);
    layout->setContentsMargins(10, 4, 4, 4);
    layout->setSpacing(6);
    toolHintText_ = new QLabel(toolHint_);
    toolHintText_->setObjectName(QStringLiteral("mapToolHintText"));
    toolHintText_->setWordWrap(true);
    toolHintText_->setTextFormat(Qt::PlainText);
    layout->addWidget(toolHintText_, 1);
    const auto button = [this, layout](const QString& text, const QString& name, const QString& tip) {
        auto* item = new QPushButton(text, toolHint_);
        item->setObjectName(name);
        item->setToolTip(tip);
        item->setFocusPolicy(Qt::NoFocus);   // keys keep going to the map
        layout->addWidget(item);
        return item;
    };
    toolHintFinish_ = button(tr("Finish"), QStringLiteral("mapToolFinish"), tr("Enter, or double-click on the map"));
    toolHintRemove_ = button(tr("Remove"), QStringLiteral("mapToolRemove"), tr("Delete"));
    toolHintCancel_ = button(tr("Cancel"), QStringLiteral("mapToolCancel"), tr("Esc, or right-click on the map"));
    connect(toolHintFinish_, &QPushButton::clicked, this, [this] {
        if (drawingCanvasTool()) finishCanvasTool();
        else if (mapTools_->toolActive()) mapTools_->finishTool();
        else if (buildingToolActive()) buildingMapTools_->finishPolygon();
        else if (domainToolActive()) domainMapTools_->finishInteraction();
    });
    connect(toolHintRemove_, &QPushButton::clicked, this, [this] { buildingMapTools_->removeSelected(); });
    connect(toolHintCancel_, &QPushButton::clicked, this, &GridViewerWidget::cancelActiveTool);
    toolHint_->hide();
    toolHintTimer_ = new QTimer(this);
    toolHintTimer_->setSingleShot(true);
    toolHintTimer_->setInterval(8000);
    connect(toolHintTimer_, &QTimer::timeout, this, [this] {
        dismissedToolHint_ = toolHintText_->text();
        refreshToolHint();
    });
    view_->installEventFilter(this);
    view_->viewport()->installEventFilter(this);

    const auto stateChanged = [this] {
        if (mapTools_->toolActive() || buildingToolActive() || domainToolActive()) {
            gestureMessage_.clear();
            if (drawingCanvasTool()) {
                setCanvasTool(CanvasTool::Pan);
                return;
            }
        }
        syncToolState();
    };
    connect(mapTools_, &WorkspaceMapTools::toolStateChanged, this, stateChanged);
    connect(buildingMapTools_, &BuildingMapTools::toolStateChanged, this, stateChanged);
    connect(buildingMapTools_, &BuildingMapTools::interactionChanged, this, stateChanged);
    connect(buildingMapTools_, &BuildingMapTools::buildingSelected, this, stateChanged);
    connect(domainMapTools_, &DomainMapTools::toolStateChanged, this, stateChanged);
    connect(domainMapTools_, &DomainMapTools::interactionChanged, this, stateChanged);
    setToolGroup(MapToolGroup::Analysis);
}

void GridViewerWidget::setStepToolsAvailable(const bool available)
{
    stepToolsAvailable_ = available;
    setToolGroup(toolGroup_);
}

void GridViewerWidget::setToolGroup(MapToolGroup group)
{
    const bool domainVisible = stepToolsAvailable_ && group == MapToolGroup::Domain;
    const bool buildingsVisible = stepToolsAvailable_ && group == MapToolGroup::Buildings;
    // Keep an unapplied model edit available for settlement, with map input
    // paused until the user returns to its step.
    domainMapTools_->setMapInputPaused(!stepToolsAvailable_ ||
        (!domainVisible && domainMapTools_->hasPendingInteraction()));
    buildingMapTools_->setMapInputPaused(!stepToolsAvailable_ ||
        (!buildingsVisible && buildingMapTools_->hasPendingInteraction()));
    if (!domainVisible && domainMapTools_->toolActive() && !domainMapTools_->hasPendingInteraction())
        domainMapTools_->cancelInteraction();
    if (!buildingsVisible && buildingMapTools_->toolActive() && !buildingMapTools_->hasPendingInteraction())
        buildingMapTools_->cancelInteraction();
    toolGroup_ = group;
    toolBox_->setModelSections(domainVisible, buildingsVisible);
    dismissedToolHint_.clear();
    syncToolState();
}

bool GridViewerWidget::domainToolActive() const
{
    return domainMapTools_->toolActive() && !domainMapTools_->mapInputPaused();
}

bool GridViewerWidget::buildingToolActive() const
{
    return buildingMapTools_->toolActive() && !buildingMapTools_->mapInputPaused();
}

void GridViewerWidget::activateCanvasTool(CanvasTool tool)
{
    if (canvasTool_ == tool) {
        syncToolState();
        view_->setFocus(Qt::ShortcutFocusReason);
        return;
    }
    bool allowed = true;
    if (domainMapTools_->hasPendingInteraction()) emit prepareDomainInteractionChange(&allowed);
    if (allowed && !domainMapTools_->hasPendingInteraction() && buildingMapTools_->hasPendingInteraction())
        emit prepareBuildingInteractionChange(&allowed);
    if (!allowed || domainMapTools_->hasPendingInteraction() || buildingMapTools_->hasPendingInteraction()) {
        syncToolState();
        return;
    }
    if (mapTools_->toolActive()) mapTools_->cancelInteraction();
    if (buildingMapTools_->toolActive()) buildingMapTools_->cancelInteraction();
    if (domainMapTools_->toolActive()) domainMapTools_->cancelInteraction();
    gestureMessage_.clear();
    setCanvasTool(tool);
    view_->setFocus(Qt::ShortcutFocusReason);
}

void GridViewerWidget::setCanvasTool(CanvasTool tool)
{
    if (canvasTool_ == CanvasTool::Marigram && tool != CanvasTool::Marigram) marigramTool_->cancel();
    canvasTool_ = tool;
    gestureVertices_.clear();
    gestureCursor_.reset();
    rectangleStart_.reset();
    updateAnalysisOutlines();
    syncToolState();
}

void GridViewerWidget::syncToolState()
{
    const bool delegated = mapTools_->toolActive() || buildingToolActive() || domainToolActive();
    const bool pan = (canvasTool_ == CanvasTool::Pan || canvasTool_ == CanvasTool::InfoCursor) && !delegated;
    panAction_->setChecked(canvasTool_ == CanvasTool::Pan && !delegated);
    infoCursorAction_->setChecked(canvasTool_ == CanvasTool::InfoCursor && !delegated);
    if (canvasTool_ != CanvasTool::InfoCursor || delegated) infoCursorLabel_->hide();
    zoomRectangleAction_->setChecked(canvasTool_ == CanvasTool::ZoomRectangle);
    regionAction_->setChecked(canvasTool_ == CanvasTool::CoastPolygon);
    measureAction_->setChecked(canvasTool_ == CanvasTool::Measure);
    marigramAction_->setChecked(canvasTool_ == CanvasTool::Marigram);
    view_->setDragMode(pan ? QGraphicsView::ScrollHandDrag : QGraphicsView::NoDrag);
    view_->viewport()->setCursor(pan ? Qt::ArrowCursor : Qt::CrossCursor);
    refreshToolHint();
}

MarigramTool* GridViewerWidget::marigramTool() const
{
    return marigramTool_.data();
}

void GridViewerWidget::refreshMarigramSource()
{
    marigramTool_->setSource(activeResults_, activeDatasetId_, activeFrame_.get(), grid_);
    const auto reason = marigramTool_->unavailableReason();
    marigramAction_->setEnabled(reason.isEmpty());
    toolBox_->setActionHint(marigramAction_, reason.isEmpty()
        ? tr("Plot water level over time at a map point.") : reason);
    if (!reason.isEmpty() && canvasTool_ == CanvasTool::Marigram) cancelActiveTool();
}

void GridViewerWidget::cancelActiveTool()
{
    gestureMessage_.clear();
    if (mapTools_->toolActive()) mapTools_->cancelInteraction();
    if (buildingToolActive()) buildingMapTools_->discardInteraction();
    if (domainToolActive()) domainMapTools_->cancelInteraction();
    setCanvasTool(CanvasTool::Pan);
    view_->setFocus(Qt::ShortcutFocusReason);
}

QString GridViewerWidget::terrainCoordinateReference() const
{
    if (workspaceProject_) {
        const QString path = workspaceProject_->bathymetryPath();
        for (const WorkspaceLayerData& layer : workspaceProject_->layers()) {
            if (layer.kind == WorkspaceLayerKind::Bathymetry && layer.rasterSource && layer.rasterSource->terrain &&
                ProjectStorage::sameFilePath(layer.sourcePath, path))
                return layer.rasterSource->terrain->horizontalCrs.trimmed().toUpper();
        }
    }
    return {};
}

QString GridViewerWidget::measurementText() const
{
    if (gestureVertices_.isEmpty()) return {};
    const QString crs = terrainCoordinateReference();
    const bool spherical = mapParameters_ && mapParameters_->coordSystem() == CoordSystem::Spherical;
    double length = 0.0;
    auto from = gestureVertices_.constFirst();
    for (const QPointF& point : gestureVertices_) {
        const auto km = WorkspaceMapTools::sceneDistanceKm(grid_, crs, spherical, from, point);
        if (!km) return tr("Distance in kilometres requires a grid with a supported coordinate reference.");
        length += *km;
        from = point;
    }
    return tr("Distance: %L1 km").arg(length, 0, 'f', 3);
}

void GridViewerWidget::finishCanvasTool()
{
    if (canvasTool_ == CanvasTool::Measure && gestureVertices_.size() >= 2) {
        gestureMessage_ = measurementText();
        setCanvasTool(CanvasTool::Pan);
    } else if (canvasTool_ == CanvasTool::CoastPolygon && gestureVertices_.size() >= 3) {
        const QPolygonF polygon = gestureVertices_;
        const QPointF origin = polygon.constFirst();
        // A series of clicks along one line cannot enclose any grid cells.
        bool enclosesArea = false;
        const QPointF baseline = polygon.at(1) - origin;
        for (const QPointF& point : polygon) {
            const QPointF offset = point - origin;
            if (std::abs(baseline.x() * offset.y() - baseline.y() * offset.x()) > 1e-9) {
                enclosesArea = true;
                break;
            }
        }
        if (!enclosesArea) {
            gestureMessage_ = tr("Choose at least three vertices that enclose an area.");
            refreshToolHint();
            return;
        }
        coastTool_->setCoordinateReference(terrainCoordinateReference(),
            mapParameters_ && mapParameters_->coordSystem() == CoordSystem::Spherical);
        coastTool_->setPolygon(polygon);
        setCanvasTool(CanvasTool::Pan);
        startRegionScan();
        emit coastAnalysisRequested();
    }
}

void GridViewerWidget::updateAnalysisOutlines()
{
    QPainterPath preview;
    if (rectangleStart_ && gestureCursor_) {
        preview.addRect(QRectF(*rectangleStart_, *gestureCursor_).normalized());
    } else if (!gestureVertices_.isEmpty()) {
        preview.moveTo(gestureVertices_.constFirst());
        for (const QPointF& point : gestureVertices_) preview.lineTo(point);
        if (gestureCursor_) preview.lineTo(*gestureCursor_);
        if (canvasTool_ == CanvasTool::CoastPolygon && gestureVertices_.size() >= 2) preview.closeSubpath();
    }
    const QPolygonF coast = coastTool_ && coastTool_->outlineVisible() ? coastTool_->polygon() : QPolygonF();
    mapTools_->setAnalysisOutlines(coast, preview);
    // Where the distance of the coast histogram starts (owner 15.12).
    QVector<WorkspaceMapTools::CoastMark> marks;
    if (!coast.isEmpty()) {
        const auto ends = coastTool_->coastEnds();
        for (const auto& end : ends) {
            const QString number = ends.size() > 1 ? QStringLiteral("%1: ").arg(end.componentId) : QString();
            marks.append({end.start, number + tr("start"), true});
            if (end.length > 0.0)
                marks.append({end.end, number + tr("end, %1").arg(coastTool_->distanceText(end.length)), false});
        }
    }
    mapTools_->setCoastMarks(marks);
    if (coast.isEmpty()) mapTools_->setCoastHover(std::nullopt);
}

int GridViewerWidget::coastVertexAt(const QPointF& viewPosition) const
{
    if (!coastTool_ || !coastTool_->outlineVisible()) return -1;
    const QPolygonF& polygon = coastTool_->polygon();
    const QTransform toView = view_->viewportTransform();
    int nearest = -1;
    double nearestDistance = 8.0;
    for (qsizetype index = 0; index < polygon.size(); ++index) {
        const QPointF offset = toView.map(polygon.at(index)) - viewPosition;
        const double distance = std::hypot(offset.x(), offset.y());
        if (distance <= nearestDistance) {
            nearestDistance = distance;
            nearest = static_cast<int>(index);
        }
    }
    return nearest;
}

// Owner 15.12: the coast polygon is changed by dragging its vertices (the
// white squares) with the cursor tools.
bool GridViewerWidget::dragCoastVertex(QMouseEvent* event)
{
    const auto type = event->type();
    if (!grid_ || !grid_->isLoaded()) {
        coastVertex_ = -1;
        return false;
    }
    if (coastVertex_ < 0) {
        const bool cursorTool = (canvasTool_ == CanvasTool::Pan || canvasTool_ == CanvasTool::InfoCursor) &&
            !mapTools_->toolActive() && !buildingToolActive() && !domainToolActive();
        if (!cursorTool) return false;
        const int vertex = coastVertexAt(event->position());
        if (type == QEvent::MouseMove && event->buttons() == Qt::NoButton) {
            const Qt::CursorShape shape = vertex >= 0 ? Qt::SizeAllCursor : Qt::ArrowCursor;
            if (view_->viewport()->cursor().shape() != shape) view_->viewport()->setCursor(shape);
            return false;
        }
        if (type != QEvent::MouseButtonPress || event->button() != Qt::LeftButton || vertex < 0) return false;
        coastVertex_ = vertex;
        coastDrag_ = coastTool_->polygon();
        return true;
    }
    QPointF point = view_->mapToScene(event->position().toPoint());
    point.setX(std::clamp(point.x(), 0.0, double(grid_->cols())));
    point.setY(std::clamp(point.y(), 0.0, double(grid_->rows())));
    if (coastVertex_ < coastDrag_.size()) coastDrag_[coastVertex_] = point;
    if (type == QEvent::MouseMove) {
        mapTools_->setAnalysisOutlines(coastDrag_, {});
        updateStatusLabel(point);
        return true;
    }
    if (type == QEvent::MouseButtonRelease && event->button() == Qt::LeftButton) {
        const QPolygonF polygon = std::exchange(coastDrag_, {});
        coastVertex_ = -1;
        if (polygon != coastTool_->polygon()) {
            coastTool_->setPolygon(polygon);
            startRegionScan();
        }
        updateAnalysisOutlines();
    }
    return true;
}

bool GridViewerWidget::handleCanvasMouse(QMouseEvent* event)
{
    if (dragCoastVertex(event)) return true;
    const auto type = event->type();
    const bool left = event->button() == Qt::LeftButton;
    if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick)
        consumeGestureRelease_ = false;
    if (type == QEvent::MouseButtonRelease && left && consumeGestureRelease_) {
        consumeGestureRelease_ = false;
        if (!drawingCanvasTool()) return true;
    }
    if (!drawingCanvasTool()) return false;
    if (type == QEvent::MouseButtonPress && event->button() == Qt::RightButton) {
        cancelActiveTool();
        return true;
    }
    QPointF point = view_->mapToScene(event->position().toPoint());
    if (canvasTool_ == CanvasTool::Marigram) {
        if (type == QEvent::MouseMove) updateStatusLabel(point);
        if (left && (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick)) {
            consumeGestureRelease_ = true;
            if (type == QEvent::MouseButtonPress)
                marigramTool_->sample(point, event->modifiers().testFlag(Qt::ShiftModifier), grid_);
        }
        return true;
    }
    if (canvasTool_ != CanvasTool::ZoomRectangle) {
        if (!grid_ || !grid_->isLoaded()) {
            gestureMessage_ = tr("Load a calculation grid before picking map points.");
            refreshToolHint();
            return true;
        }
        point.setX(std::clamp(point.x(), 0.0, double(grid_->cols())));
        point.setY(std::clamp(point.y(), 0.0, double(grid_->rows())));
    }
    if (type == QEvent::MouseMove) {
        gestureCursor_ = point;
        updateAnalysisOutlines();
        updateStatusLabel(point);
    } else if (left && (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick)) {
        consumeGestureRelease_ = true;
        gestureMessage_.clear();
        if (canvasTool_ == CanvasTool::ZoomRectangle ||
            (canvasTool_ == CanvasTool::CoastPolygon && event->modifiers().testFlag(Qt::ShiftModifier))) {
            rectangleStart_ = point;
            gestureCursor_ = point;
        } else {
            if (gestureVertices_.isEmpty() || gestureVertices_.constLast() != point) gestureVertices_.append(point);
            if (type == QEvent::MouseButtonDblClick) finishCanvasTool();
        }
        updateAnalysisOutlines();
        refreshToolHint();
    } else if (left && type == QEvent::MouseButtonRelease && rectangleStart_) {
        const QRectF box = QRectF(*rectangleStart_, point).normalized();
        rectangleStart_.reset();
        if (box.width() > 0.0 && box.height() > 0.0) {
            if (canvasTool_ == CanvasTool::ZoomRectangle) {
                const QRect pixels = view_->mapFromScene(box).boundingRect();
                if (pixels.width() >= 5 && pixels.height() >= 5) {
                    view_->fitInView(box, Qt::KeepAspectRatio);
                    reportMapViewport();
                    emit cameraChanged(viewCenter(), viewZoom());
                    setCanvasTool(CanvasTool::Pan);
                }
            } else {
                gestureVertices_ = QPolygonF{box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()};
                finishCanvasTool();
            }
        }
        updateAnalysisOutlines();
        refreshToolHint();
    }
    return true;
}

void GridViewerWidget::refreshToolHint()
{
    if (!toolHint_) return;
    QString text;
    bool active = true, finish = false, remove = false;
    if (drawingCanvasTool()) {
        switch (canvasTool_) {
        case CanvasTool::ZoomRectangle:
            text = tr("Drag a rectangle to zoom in. Esc returns to the cursor.");
            break;
        case CanvasTool::CoastPolygon:
            text = tr("Click polygon vertices. Enter or double-click finishes, Backspace removes a vertex. Shift-drag draws a rectangle.");
            finish = gestureVertices_.size() >= 3;
            break;
        case CanvasTool::Measure:
            text = tr("Click points along the route. Enter or double-click finishes, Backspace removes a point.");
            if (const QString length = measurementText(); !length.isEmpty()) text = length + QLatin1Char('\n') + text;
            finish = gestureVertices_.size() >= 2;
            break;
        case CanvasTool::Pan:
        case CanvasTool::InfoCursor:
            break;
        case CanvasTool::Marigram:
            text = tr("Click a cell for its marigram. Shift+click adds a point. Esc cancels reading and returns to the cursor.");
            break;
        }
        if (!gestureMessage_.isEmpty()) text = gestureMessage_ + QLatin1Char('\n') + text;
    } else if (mapTools_->toolActive()) {
        text = mapTools_->statusText();
        finish = mapTools_->canFinishTool();
    } else if (buildingToolActive()) {
        text = buildingMapTools_->statusText();
        finish = buildingMapTools_->canFinishTool();
        remove = buildingMapTools_->canRemoveTool();
    } else if (domainToolActive()) {
        text = domainMapTools_->statusText();
        finish = domainMapTools_->canFinishTool();
    } else {
        active = false;
        text = gestureMessage_.isEmpty() ? mapTools_->statusText() : gestureMessage_;
        if (text.isEmpty() && stepToolsAvailable_ && toolGroup_ == MapToolGroup::Buildings) {
            text = buildingMapTools_->statusText();
            if (text.isEmpty() && !buildingMapTools_->editingAvailable()) text = buildingMapStatus_->text();
        } else if (text.isEmpty() && stepToolsAvailable_ && toolGroup_ == MapToolGroup::Domain) {
            text = domainMapTools_->statusText();
            if (text.isEmpty() && !domainMapTools_->editingAvailable())
                text = tr("Region editing needs the verified source terrain on the map (see Data Sources).");
        }
    }
    if (!active && (text.isEmpty() || text == dismissedToolHint_)) {
        toolHintTimer_->stop();
        toolHint_->hide();
        return;
    }
    if (active) dismissedToolHint_.clear();
    toolHintText_->setText(text.isEmpty() ? tr("Esc cancels the tool.") : text);
    toolHintFinish_->setVisible(active && finish);
    toolHintRemove_->setVisible(active && remove);
    toolHintCancel_->setVisible(active);
    if (active) toolHintTimer_->stop();
    else toolHintTimer_->start();
    placeToolHint();
    toolHint_->show();
    toolHint_->raise();
}

void GridViewerWidget::placeToolHint()
{
    if (!toolHint_ || !view_) return;
    const QRect area = view_->viewport()->geometry();
    const int width = std::min(area.width() - 16, 640);
    if (width <= 0) return;
    toolHint_->setFixedWidth(width);
    toolHint_->adjustSize();
    toolHint_->move(area.left() + (area.width() - toolHint_->width()) / 2, area.top() + 8);
}

bool GridViewerWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == view_) {
        if (event->type() == QEvent::Resize) {
            placeToolHint();
            // After the view has taken its new size.
            QTimer::singleShot(0, this, &GridViewerWidget::reportMapViewport);
        }
        if (event->type() == QEvent::DevicePixelRatioChange)
            QTimer::singleShot(0, this, &GridViewerWidget::reportMapViewport);
    }
    // A camera still settling after the wheel is recorded before a press
    // starts any edit on the map.
    if (watched == view_->viewport() && event->type() == QEvent::MouseButtonPress &&
        cameraSettleTimer_ && cameraSettleTimer_->isActive())
        commitCamera();
    if (watched == view_ || watched == view_->viewport()) {
        if (event->type() == QEvent::KeyPress) {
            const int key = static_cast<QKeyEvent*>(event)->key();
            if (key == Qt::Key_Escape) { cancelActiveTool(); return true; }
            if (drawingCanvasTool() && (key == Qt::Key_Return || key == Qt::Key_Enter)) {
                finishCanvasTool();
                return true;
            }
            if (drawingCanvasTool() && key == Qt::Key_Backspace) {
                if (!gestureVertices_.isEmpty()) gestureVertices_.removeLast();
                gestureMessage_.clear();
                updateAnalysisOutlines();
                refreshToolHint();
                return true;
            }
        }
        if (watched == view_->viewport()) {
            const auto type = event->type();
            if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonRelease ||
                type == QEvent::MouseButtonDblClick || type == QEvent::MouseMove) {
                if (handleCanvasMouse(static_cast<QMouseEvent*>(event))) return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void GridViewerWidget::setResultContext(const QString& text, const QString& explanation)
{
    static_cast<ElidedLabel*>(resultContextLabel_)->setFullText(text,
        explanation.isEmpty() ? text : text + QStringLiteral("\n\n") + explanation);
}

void GridViewerWidget::setupLayerTree()
{
    // The former per-window layer tree. The window shows the object tree and the
    // layer list instead; this one stays hidden and keeps the legacy controls
    // (bathymetry/result/parameter files outside a project) working.
    layerTree_ = new QTreeWidget(this);
    layerTree_->setObjectName(QStringLiteral("legacyLayerTree"));
    layerTree_->hide();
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
    // Drawn over every field: computational mesh, shoreline, an opened computational mesh.
    catOverlays_    = makeCategory(tr("Map overlays"));
    const auto overlay = [this](const QString& text, bool checked, const QString& tip) {
        auto* item = new QTreeWidgetItem(catOverlays_);
        item->setText(0, text);
        item->setToolTip(0, tip);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(0, checked ? Qt::Checked : Qt::Unchecked);
        return item;
    };
    subgridItem_ = overlay(tr("Computational mesh / grid"), computationalMeshAction_->isChecked(),
        tr("Computed triangular mesh or nested grid outlines. Double-click to change the colour."));
    subgridItem_->setIcon(0, colorIcon(Qt::yellow));
    shorelineItem_ = overlay(tr("Shoreline"), scene_->showShoreline(), tr("Water / land boundary of the open terrain"));
    catOverlays_->setExpanded(true);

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

    // The property grid of the layer under the cursor of the tree.
    layerProperties_ = new LayerPropertiesWidget(this);
    layerProperties_->setDataRangeProvider([this](const QString& id) -> LayerPropertiesWidget::DataRange {
        if (id.isEmpty()) return std::nullopt;
        if (id == activeResultLayerId_ && activeFrame_)
            return std::make_pair(std::make_pair(activeFrame_->minVal, activeFrame_->maxVal), activeResultUnits_);
        const WorkspaceLayerData* layer = workspaceProject_ ? workspaceProject_->document().layer(id) : nullptr;
        // The automatic bathymetry scale runs over the water depths.
        if (layer && layer->kind == WorkspaceLayerKind::Bathymetry && grid_ && grid_->isLoaded())
            return std::make_pair(std::make_pair(0.0, grid_->maxValue()), QStringLiteral("m"));
        return std::nullopt;
    });
    connect(layerProperties_, &LayerPropertiesWidget::paletteWindowRequested,
            this, [this](const QString& id) { openPaletteWindow(id); });
    layerProperties_->setLineDefaultsProvider([this](const QString& role) { return defaultLineStyle(role); });
    connect(layerTree_, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
                if (workspaceSyncing_) return;
                inspectedLayerId_ = current ? current->data(0, Qt::UserRole).toString() : QString();
                if (layerProperties_) layerProperties_->setLayer(inspectedLayerId_);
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
    const QSignalBlocker blocker(layerTree_);
    removeBathymetryLayerItem();

    bathItem_ = new QTreeWidgetItem(catBathymetry_);
    bathItem_->setText(0, filename);
    bathItem_->setCheckState(0, scene_->showBathymetry() ? Qt::Checked : Qt::Unchecked);
    bathItem_->setIcon(0, colorIcon(QColor(0, 100, 200)));
    bathItem_->setFlags(bathItem_->flags() | Qt::ItemIsUserCheckable);

    bathIsoItem_ = new QTreeWidgetItem(bathItem_);
    bathIsoItem_->setText(0, tr("Isolines"));
    bathIsoItem_->setCheckState(0, scene_->showBathIsolines() ? Qt::Checked : Qt::Unchecked);
    bathIsoItem_->setIcon(0, colorIcon(QColor(40, 40, 40)));
    bathIsoItem_->setFlags(bathIsoItem_->flags() | Qt::ItemIsUserCheckable);
    bathIsoItem_->setToolTip(0, tr("Double-click to change color"));

    bathIsoAutoItem_ = new QTreeWidgetItem(bathIsoItem_);
    bathIsoAutoItem_->setText(0, tr("Auto 10 levels [dbl-click]"));
    bathIsoAutoItem_->setFlags(bathIsoAutoItem_->flags() & ~Qt::ItemIsUserCheckable);

    catBathymetry_->setExpanded(true);
    bathItem_->setExpanded(true);
    rehostLegacyItems();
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
    parkLegacyItems();   // hosted children go with their group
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
    rehostLegacyItems();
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
    marigramTool_->setProject(project);
    workspaceViewId_ = viewId;
    if (workspaceProject_) {
        const auto syncMarkers = [this] {
            mapTools_->setGauges(workspaceProject_->document().gauges());
            mapTools_->setAnnotations(workspaceProject_->document().annotations());
        };
        syncMarkers();
        connect(workspaceProject_, &Project::projectChanged, this, syncMarkers);
        if (const auto* view = workspaceProject_->view(workspaceViewId_))
            mapTools_->setProfilePolyline(view->profilePolyline);
        connect(workspaceProject_, &Project::sharedDataAboutToChange,
                this, &GridViewerWidget::clearWorkspaceResult);
        connect(workspaceProject_, &Project::layersChanged,
                this, &GridViewerWidget::syncWorkspaceLayerTree, Qt::QueuedConnection);
        connect(workspaceProject_, &Project::viewChanged, this,
                [this](const QString& changedView) {
                    if (!workspaceProject_ || changedView != workspaceViewId_) return;
                    if (const auto* view = workspaceProject_->view(workspaceViewId_))
                        mapTools_->setProfilePolyline(view->profilePolyline);
                    syncWorkspaceLayerTree();
                }, Qt::QueuedConnection);
    }
    if (layerProperties_) layerProperties_->bind(project, viewId);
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
    activeProbeRun_.clear();
    activeProbeTitle_ = QFileInfo(path).fileName();
    activeResultDescription_ = tr("Standalone preview: %1 | units unknown | physical time unavailable")
        .arg(QFileInfo(path).fileName());
    setResultContext(activeResultDescription_,
        tr("This preview is not saved in the project. Select a document result layer to return to its map."));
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
    emit previewChanged(QFileInfo(path).fileName());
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
    applyingResultPresentation_ = true;
    gradient_->setDefinedLimits(std::nullopt);
    gradient_->loadPreset(state.palette);
    const double paletteMinimum = state.rangeMinimum.value_or(frame->minVal);
    const double paletteMaximum = state.rangeMaximum.value_or(frame->maxVal);
    gradient_->setRange(paletteMinimum, paletteMaximum);
    gradient_->setEnabled(true);
    applyingResultPresentation_ = false;
    scene_->setDgFieldPalette(state.palette, paletteMinimum, paletteMaximum);

    // A style edit can reuse the selected frame and its analysis inputs.
    if (activeResults_ == dataset && activeDatasetId_ == datasetId &&
        activeResultLayerId_ == layerId && activeFrame_ == frame) return true;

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
    activeProbeRun_ = dataset->runId();
    activeProbeTitle_ = maximum ? tr("Maximum water level")
        : metadata->datasetType == QStringLiteral("water_surface_elevation") ? tr("Water level")
        : metadata->datasetType;
    if (metadata->requiresInundationMask())
        activeResultDescription_ += tr(" | Values apply only where land and inundation-extent masks are 1; zero outside is not an observed value");
    if (metadata->datasetType == QStringLiteral("first_inundation_arrival_time"))
        activeResultDescription_ += tr(" | Arrival is the first observed wet time (upper bound)");
    if (metadata->datasetType == QStringLiteral("inundation_duration"))
        activeResultDescription_ += tr(" | Duration uses right-endpoint wet intervals");
    if (metadata->datasetType == QStringLiteral("scientific_unreliable_region_mask"))
        activeResultDescription_ += tr(" | 1 marks output without scientific qualification");
    setResultContext(tr("Selected: %1").arg(activeResultDescription_),
        tr("Legend, cursor probe and analysis use this selected layer. Other visible layers may be composited on the map."));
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
    if ((seriesChanged || regionScanPending_) && coastTool_->hasRegion() && activeCoastSupported_)
        startRegionScan();
    regionScanPending_ = false;
    coordLabel_->clear();
    if (layerProperties_) layerProperties_->refresh();
    emit terrainContextChanged();
    return true;
}

void GridViewerWidget::presentWorkspaceResultLoading(const QString& layerId,
    ResultDataset* dataset, const QString& datasetId, quint64 generation)
{
    if (!generation) generation = prepareWorkspaceResultPresentation(layerId, dataset, datasetId);
    if (!acceptWorkspaceResultPresentation(layerId, dataset, datasetId, generation)) return;
    cancelBackgroundWork();
    regionScanPending_ = coastTool_->hasRegion();
    activeResults_ = dataset;
    activeResultLayerId_ = layerId;
    activeDatasetId_ = datasetId;
    activeFrame_.reset();
    activeCoastSupported_ = false;
    activeResultDescription_ = tr("Loading %1 / %2").arg(dataset->runId(), datasetId);
    activeProbeRun_.clear();
    activeProbeTitle_.clear();
    setResultContext(activeResultDescription_);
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
        emit previewChanged({});
    }
    profileTool_->clearFrameData();
    profileTool_->setResultContext({}, {});
    coastTool_->setResultContext(tr("No result selected"), {}, false);
    scene_->clearOverlay();
    gradient_->setEnabled(true);
    if (grid_ && grid_->isLoaded()) gradient_->setRange(grid_->minValue(), grid_->maxValue());
    setResultContext(tr("No visible result selected"));
    coordLabel_->clear();
    emit terrainContextChanged();
}

void GridViewerWidget::syncWorkspaceLayerTree()
{
    if (workspaceSyncing_ || !catDocument_) return;
    workspaceSyncing_ = true;
    // The controls hosted by document layers survive their rebuild.
    parkLegacyItems();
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
    rehostLegacyItems();
    for (QTreeWidgetItem* item : items) {
        if (item->data(0, Qt::UserRole + 1).toString() == QStringLiteral("group"))
            item->setExpanded(true);
    }
    // The properties keep the layer being inspected; a new result selection,
    // or a removed layer, moves them to the selected result (or the terrain).
    const QString selection = view->resultSelection.layerId;
    QString inspected = inspectedLayerId_;
    if (selection != syncedSelection_ || !items.contains(inspected)) inspected = selection;
    if (!items.contains(inspected)) inspected = paletteTargetLayerId();
    syncedSelection_ = selection;
    const QString previous = inspectedLayerId_;
    inspectedLayerId_ = items.contains(inspected) ? inspected : QString();
    if (!inspectedLayerId_.isEmpty()) layerTree_->setCurrentItem(items.value(inspectedLayerId_));
    if (layerProperties_) layerProperties_->setLayer(inspectedLayerId_);
    workspaceSyncing_ = false;
    if (previous != inspectedLayerId_) emit inspectedLayerChanged(inspectedLayerId_);
}

void GridViewerWidget::presentLegends(const QVector<LegendRequest>& legends)
{
    QHash<QString, const LegendRequest*> byCorner;
    for (const LegendRequest& legend : legends) {
        const QString corner = legend.corner.isEmpty() ? QStringLiteral("bottom_right") : legend.corner;
        byCorner.insert(corner, &legend);   // the layer drawn above wins its corner
    }
    const QHash<QString, MapLegend::Corner> corners{
        {QStringLiteral("top_left"), MapLegend::Corner::TopLeft},
        {QStringLiteral("top_right"), MapLegend::Corner::TopRight},
        {QStringLiteral("bottom_left"), MapLegend::Corner::BottomLeft},
        {QStringLiteral("bottom_right"), MapLegend::Corner::BottomRight}};
    for (auto it = corners.cbegin(); it != corners.cend(); ++it) {
        const LegendRequest* request = byCorner.value(it.key());
        MapLegend* legend = legends_.value(it.key());
        if (!request) {
            if (legend) legend->hide();
            legendLayers_.remove(it.key());
            continue;
        }
        if (!legend) {
            legend = new MapLegend(view_->viewport());
            legend->setObjectName(QStringLiteral("mapLegend-") + it.key());
            legend->setCorner(it.value());
            const QString corner = it.key();
            connect(legend, &MapLegend::paletteWindowRequested, this, [this, corner] {
                openPaletteWindow(legendLayers_.value(corner));
            });
            legends_.insert(it.key(), legend);
        }
        legendLayers_.insert(it.key(), request->layerId);
        legend->setScheme(ColorScheme::fromReference(request->palette));
        legend->setRange(request->minimum, request->maximum);
        legend->setTitle(request->title);
        legend->setUnit(request->unit);
        legend->show();
        legend->raise();
    }
    if (toolHint_) toolHint_->raise();
}

std::pair<QColor, double> GridViewerWidget::defaultLineStyle(const QString& role) const
{
    return lineDefaults_.value(role, {QColor(30, 30, 30), 1.0});
}

void GridViewerWidget::inspectLayer(const QString& layerId)
{
    inspectedLayerId_ = layerId;
    if (layerProperties_) layerProperties_->setLayer(layerId);
}

bool GridViewerWidget::presentMapOverlays(const MapOverlayPresentation& overlays, QString* error)
{
    if (error) error->clear();
    const auto colourOf = [](const QJsonObject& style, const QString& key, const QColor& fallback) {
        const QString text = style.value(key).toString();
        return QColor::isValidColorName(text) ? QColor::fromString(text) : fallback;
    };
    // Line colour and width of each line overlay (the scene's own defaults when
    // the style names none). Each change redraws a part of the scene: only what differs.
    const auto line = [this, &colourOf](const QString& role, const QJsonObject& style,
                                        QColor (GridScene::*colour)() const, void (GridScene::*setColour)(const QColor&),
                                        double (GridScene::*width)() const, void (GridScene::*setWidth)(double)) {
        const auto [defaultColour, defaultWidth] = defaultLineStyle(role);
        const QColor wantedColour = colourOf(style, WorkspaceLayerStyle::LineColor, defaultColour);
        const double wantedWidth = style.value(WorkspaceLayerStyle::LineWidth).toDouble(defaultWidth);
        if ((scene_->*colour)() != wantedColour) (scene_->*setColour)(wantedColour);
        if (std::abs((scene_->*width)() - wantedWidth) > 1e-9) (scene_->*setWidth)(wantedWidth);
    };
    line(MapOverlayRole::ComputationalGrid, overlays.gridStyle, &GridScene::subgridColor, &GridScene::setSubgridColor,
         &GridScene::subgridWidth, &GridScene::setSubgridWidth);
    line(MapOverlayRole::Shoreline, overlays.shorelineStyle, &GridScene::shorelineColor, &GridScene::setShorelineColor,
         &GridScene::shorelineWidth, &GridScene::setShorelineWidth);
    line(MapOverlayRole::HybridLines, overlays.linesStyle, &GridScene::stripSeamColor, &GridScene::setStripSeamColor,
         &GridScene::stripSeamWidth, &GridScene::setStripSeamWidth);
    line(MapOverlayRole::HybridMesh, overlays.meshStyle, &GridScene::dgMeshColor, &GridScene::setDgMeshColor,
         &GridScene::dgMeshWidth, &GridScene::setDgMeshWidth);
    line(MapOverlayRole::HybridGrid, overlays.cellsStyle, &GridScene::cellGridColor, &GridScene::setCellGridColor,
         &GridScene::cellGridWidth, &GridScene::setCellGridWidth);
    scene_->setOverlayOrder(overlays.order);
    if (computationalMeshAction_->isChecked() != overlays.grid) computationalMeshAction_->setChecked(overlays.grid);
    if (scene_->showShoreline() != overlays.shoreline) scene_->setShowShoreline(overlays.shoreline);
    mapTools_->setSourcesZ(overlays.order.value(MapOverlayRole::Sources, 5.0));
    mapTools_->setSourcesVisible(overlays.sources);
    if (maskShown_ != overlays.mask) {
        maskShown_ = overlays.mask;
        scene_->setShowComputationMask(overlays.mask);
    }

    // Terrain isolines: a style of the bathymetry layer.
    const bool isolines = overlays.bathymetryStyle.value(WorkspaceLayerStyle::Isolines).toBool(false);
    const QColor isolineColour = colourOf(overlays.bathymetryStyle, WorkspaceLayerStyle::IsolineColor, QColor(40, 40, 40));
    const int isolineCount = overlays.bathymetryStyle.value(WorkspaceLayerStyle::IsolineCount).toInt(10);
    if (isolines && (isolineCount != isolineCount_ || !scene_->showBathIsolines())) {
        scene_->autoComputeBathIsolineLevels(isolineCount);
        isolineCount_ = isolineCount;
    }
    if (isolineColour != appliedIsolineColour_) {
        appliedIsolineColour_ = isolineColour;
        scene_->setBathIsolineColor(isolineColour);
    }
    scene_->setShowBathIsolines(isolines);
    if (bathIsoItem_) {
        const QSignalBlocker blocker(layerTree_);
        bathIsoItem_->setCheckState(0, isolines ? Qt::Checked : Qt::Unchecked);
    }

    bool loaded = true;
    if (overlays.hybridPath.isEmpty()) {
        if (!hybridOverlayPath_.isEmpty()) {
            removeHybridOverlay();
            hybridOverlayPath_.clear();
        }
    } else if (overlays.hybridPath == failedHybridPath_) {
        // Not retried until the description or the terrain changes; nothing
        // of another overlay stays on the map meanwhile.
        loaded = false;
        if (error) *error = failedHybridReason_;
        if (!hybridOverlayPath_.isEmpty() || scene_->hybridOverlay()) {
            removeHybridOverlay();
            hybridOverlayPath_.clear();
        }
    } else if (hybridOverlayPath_ != overlays.hybridPath || !scene_->hybridOverlay()) {
        QString failure;
        if (loadHybridOverlay(overlays.hybridPath, &failure)) {
            hybridOverlayPath_ = overlays.hybridPath;
        } else {
            loaded = false;
            removeHybridOverlay();
            hybridOverlayPath_.clear();
            failedHybridPath_ = overlays.hybridPath;
            failedHybridReason_ = failure;
            if (error) *error = failure;
        }
    }
    if (loaded && !hybridOverlayPath_.isEmpty()) {
        hybridGroupId_ = overlays.hybridGroupId;
        if (hybridItem_ && !overlays.hybridTitle.isEmpty()) hybridItem_->setText(0, overlays.hybridTitle);
        hybridStripsAction_->setChecked(overlays.lines);
        hybridFieldAction_->setChecked(overlays.field);
        hybridMeshAction_->setChecked(overlays.mesh);
        hybridGridAction_->setChecked(overlays.cells);
    }
    return loaded;
}

void GridViewerWidget::parkLegacyItems()
{
    const auto park = [](QTreeWidgetItem* item, QTreeWidgetItem* home) {
        if (!item || !home || item->parent() == home) return;
        if (QTreeWidgetItem* parent = item->parent()) parent->removeChild(item);
        home->addChild(item);
    };
    park(bathIsoItem_, bathItem_);
    park(sourcesItem_, paramItem_);
    park(maskItem_, paramItem_);
}

void GridViewerWidget::rehostLegacyItems()
{
    // One tree: isolines belong to the document's terrain layer, sources and
    // the computation mask to its parameters layer. The old per-file groups stay
    // hidden unless something could not be placed (or a preview file is open).
    QTreeWidgetItem* terrain = nullptr;
    QTreeWidgetItem* parameters = nullptr;
    std::function<void(QTreeWidgetItem*)> find = [&](QTreeWidgetItem* parent) {
        for (int index = 0; index < parent->childCount(); ++index) {
            QTreeWidgetItem* child = parent->child(index);
            const QString kind = child->data(0, Qt::UserRole + 1).toString();
            if (!terrain && kind == QStringLiteral("bathymetry")) terrain = child;
            if (!parameters && kind == QStringLiteral("parameters")) parameters = child;
            find(child);
        }
    };
    if (workspaceProject_) find(catDocument_);
    const QSignalBlocker blocker(layerTree_);
    const auto host = [](QTreeWidgetItem* item, QTreeWidgetItem* layer) {
        if (!item || !layer || item->parent() == layer) return;
        if (QTreeWidgetItem* parent = item->parent()) parent->removeChild(item);
        item->setFlags(item->flags() & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled));
        layer->addChild(item);
    };
    host(bathIsoItem_, terrain);
    host(sourcesItem_, parameters);
    host(maskItem_, parameters);
    if (terrain) terrain->setExpanded(true);
    if (parameters) parameters->setExpanded(true);
    catBathymetry_->setHidden(workspaceProject_ && (!bathItem_ || (terrain && bathItem_->childCount() == 0)));
    catParameters_->setHidden(workspaceProject_ && (!paramItem_ || (parameters && paramItem_->childCount() == 0)));
    catResults_->setHidden(workspaceProject_ && !resultItem_);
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

void GridViewerWidget::flushCamera()
{
    if (cameraSettleTimer_ && cameraSettleTimer_->isActive()) commitCamera();
}

void GridViewerWidget::commitCamera()
{
    cameraSettleTimer_->stop();
    emit cameraChanged(viewCenter(), viewZoom());
}

void GridViewerWidget::restoreView(const QPointF& center, const double zoom)
{
    if (!view_ || !std::isfinite(zoom) || zoom <= 0.0) return;
    // The user's hand wins over a camera recorded before the movement.
    if (cameraSettleTimer_ && cameraSettleTimer_->isActive()) return;
    restoringCamera_ = true;
    view_->resetTransform();
    view_->scale(zoom, zoom);
    view_->centerOn(center);
    restoringCamera_ = false;
    reportMapViewport();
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

    catParameters_->setExpanded(true);
    paramItem_->setExpanded(true);
    rehostLegacyItems();
}

void GridViewerWidget::removeParameterLayer()
{
    if (!paramItem_) return;
    parkLegacyItems();   // hosted children go with their group
    sourcesItem_ = nullptr;
    maskItem_ = nullptr;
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
    else if (item == shorelineItem_) scene_->setShowShoreline(on);
    else if (QAction* overlay = overlayItems_.value(item)) overlay->setChecked(on);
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
                palette->addAction(tr("Palette window..."), this, [this, workspaceLayerId]() {
                    openPaletteWindow(workspaceLayerId);
                });
                palette->addSeparator();
                const auto& catalog = ColorSchemeCatalog::instance();
                const QString current = catalog.nameOfReference(original.palette);
                for (const QString& name : catalog.names()) {
                    const QString reference = catalog.referenceOf(name);
                    auto* action = palette->addAction(ColorSchemePreviewIcon(name), name, this,
                        [this, original, reference]() mutable {
                            original.palette = reference;
                            workspaceProject_->setLayerState(workspaceViewId_, original);
                        });
                    action->setCheckable(true);
                    action->setChecked(name == current);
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

    if (hybridItem_ && (item == hybridItem_ || item->parent() == hybridItem_)) {
        menu.addAction(tr("Remove Computational Mesh"), this, [this, groupId = hybridGroupId_] {
            if (workspaceProject_ && !groupId.isEmpty()) {
                QString error;
                if (!workspaceProject_->removeLayer(groupId, &error)) QMessageBox::warning(this, tr("Computational mesh"), error);
            } else removeHybridOverlay();
        });
        menu.exec(layerTree_->viewport()->mapToGlobal(pos));
        return;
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

void GridViewerWidget::setGridDataset(GridDataset* grid, const QString& filename, const bool fitCamera)
{
    GridScene::RasterUpdate rasterUpdate(*scene_);
    if (drawingCanvasTool()) cancelActiveTool();
    if (grid_ != grid) marigramTool_->resetSource();
    clearSelection();
    grid_ = grid;
    isolineCount_ = 0;
    // Another terrain may fit an overlay that did not fit the previous one, and
    // the shown one may not fit the new terrain: the next presentation checks again.
    failedHybridPath_.clear();
    if (!hybridOverlayPath_.isEmpty()) {
        removeHybridOverlay();
        hybridOverlayPath_.clear();
    }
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

    }
    rasterUpdate.finish();
    if (fitCamera) fitTerrainInView();
    emit terrainContextChanged();
}

void GridViewerWidget::fitTerrainInView()
{
    if (!grid_ || !grid_->isLoaded()) return;
    view_->fitInView(scene_->sceneRect(), Qt::KeepAspectRatio);
    reportMapViewport();
    if (!restoringCamera_) emit cameraChanged(viewCenter(), viewZoom());
}

void GridViewerWidget::reportMapViewport()
{
    // The OSM tiles follow what the map shows and how closely.
    if (!view_ || !scene_ || !view_->viewport()) return;
    scene_->setVisibleArea(view_->mapToScene(view_->viewport()->rect()).boundingRect(),
                           viewZoom() * view_->viewport()->devicePixelRatioF());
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
    if (buildingMapStatus_->text() == text) return;
    buildingMapStatus_->setText(text);
    // Building tools explain themselves by their tooltips and the map hint.
    if (auto* tools = qobject_cast<QToolBar*>(buildingMapTools_->toolsWidget())) tools->setToolTip(text);
    if (toolGroup_ == MapToolGroup::Buildings) {
        dismissedToolHint_.clear();
        refreshToolHint();
    }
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
    mapParameters_ = params;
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
        updateInfoCursor(scenePos, false);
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
    updateInfoCursor(scenePos, true);
}

void GridViewerWidget::updateInfoCursor(QPointF scenePos, bool inside)
{
    const bool delegated = mapTools_->toolActive() || buildingToolActive() || domainToolActive();
    if (!inside || canvasTool_ != CanvasTool::InfoCursor || delegated || !grid_ || !grid_->isLoaded()) {
        infoCursorLabel_->hide();
        return;
    }
    const int col = static_cast<int>(scenePos.x());
    const int row = static_cast<int>(scenePos.y());
    QStringList lines;
    if (activeFrame_ && row >= 0 && col >= 0 && row < activeFrame_->rows && col < activeFrame_->cols) {
        const double value = activeFrame_->value(row, col);
        if (!activeProbeRun_.isEmpty()) lines << activeProbeRun_;
        lines << tr("%1: %2").arg(activeProbeTitle_.isEmpty() ? activeDatasetId_ : activeProbeTitle_,
            std::isfinite(value) ? tr("%1 %2").arg(value, 0, 'f', 3).arg(activeResultUnits_) : tr("no value"));
    }
    if (grid_->isValidCell(row, col)) {
        const double depth = grid_->value(row, col);
        lines << (depth > 0.0 ? tr("Depth: %1 m").arg(depth, 0, 'f', 1)
                              : tr("Land elevation: %1 m").arg(-depth, 0, 'f', 1));
    }
    if (grid_->isGeoreferenced())
        lines << tr("Longitude %1°, latitude %2°")
                     .arg(grid_->worldX(col), 0, 'f', 4).arg(grid_->worldY(row), 0, 'f', 4);
    lines << tr("Cell: row %1, column %2").arg(row).arg(col);
    infoCursorLabel_->setText(lines.join(QLatin1Char('\n')));
    infoCursorLabel_->adjustSize();
    const QSize area = view_->viewport()->size();
    QPoint at = view_->mapFromScene(scenePos) + QPoint(16, 18);
    if (at.x() + infoCursorLabel_->width() > area.width()) at.rx() -= infoCursorLabel_->width() + 24;
    if (at.y() + infoCursorLabel_->height() > area.height()) at.ry() -= infoCursorLabel_->height() + 28;
    infoCursorLabel_->move(at);
    infoCursorLabel_->raise();
    infoCursorLabel_->show();
}

void GridViewerWidget::clearSelection() {
    cancelBackgroundWork();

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
void GridViewerWidget::startRegionScan()
{
    cancelBackgroundWork();

    ResultDataset* scanDataset = activeResults_ ? activeResults_.data() : results_;
    if (!scanDataset || !scanDataset->isLoaded() || !coastTool_ || !coastTool_->hasRegion() ||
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
        [requests = std::move(requests), cancelled, polygon = coastTool_->polygon()]() {
            double globalMax = 0;
            const QRectF bounds = polygon.boundingRect();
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

                const QRect cells = CoastHistogramTool::cellBounds(bounds, frame->rows, frame->cols);
                for (int r = cells.top(); r <= cells.bottom(); ++r) {
                    if (cancelled->load()) return 0.0;
                    for (int c = cells.left(); c <= cells.right(); ++c) {
                        if ((c & 4095) == 0 && cancelled->load()) return 0.0;

                        const size_t idx = static_cast<size_t>(r) * frame->cols + c;
                        if (idx >= frame->values.size()) {
                            continue;
                        }

                        const double candidate = std::abs(frame->values[idx]);
                        if (candidate > globalMax && CoastHistogramTool::containsCell(polygon, r, c))
                            globalMax = candidate;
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
    if (coastTool_->hasRegion()) {
        startRegionScan();
    }
}

// ── Opening results (File menu) ─────────────────────────────────────────────

// The calculation folders a chosen folder stands for: the folder itself when it
// holds run_manifest.json, its package when it is the package's "results"
// folder, otherwise every calculation folder directly inside it (by name).
static QStringList ResultPackagesIn(const QString& chosen)
{
    const auto isPackage = [](const QString& folder) {
        return QFileInfo(QDir(folder).filePath(QStringLiteral("run_manifest.json"))).isFile();
    };
    const QDir dir(chosen);
    if (isPackage(chosen)) return {dir.absolutePath()};
    const QString parent = QFileInfo(dir.absolutePath()).absolutePath();
    if (dir.dirName().compare(QStringLiteral("results"), Qt::CaseInsensitive) == 0 && isPackage(parent))
        return {parent};
    QStringList packages;
    for (const QFileInfo& entry : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase))
        if (isPackage(entry.absoluteFilePath())) packages.append(entry.absoluteFilePath());
    return packages;
}

void GridViewerWidget::openResultPackageDialog()
{
    ApplicationStateRepository state;
    const QString last = state.lastDirectory(PersistentDialogDirectory::ResultDirectory);
    const QString chosen = WithoutUserLinks(QFileDialog::getExistingDirectory(this, tr("Open Result Package"), last));
    if (chosen.isEmpty() || !results_) return;
    state.setLastDirectory(PersistentDialogDirectory::ResultDirectory, chosen);
    const QStringList packages = ResultPackagesIn(chosen);
    if (packages.isEmpty()) {
        QMessageBox::warning(this, tr("Open Result Package"),
            tr("No calculation results in %1.\nChoose the calculation folder that contains run_manifest.json, "
               "or the folder above several such folders to open them all.").arg(QDir::toNativeSeparators(chosen)));
        return;
    }
    // A document window adds each package as layers.
    if (workspaceProject_) {
        for (const QString& package : packages) emit resultPackageOpenRequested(package, {});
        return;
    }
    const QString dir = packages.first();
    // A scan may still be reading the dataset that is about to be re-indexed underneath it.
    cancelBackgroundWork();
    // Tell ResultDataset about grid dimensions for auto-transpose.
    if (grid_ && grid_->isLoaded()) results_->setExpectedGridDims(grid_->rows(), grid_->cols());
    coordLabel_->setText(tr("Scanning %1...").arg(dir));
    QString loadError;
    if (!results_->loadRunPackage(dir, {}, &loadError)) {
        coordLabel_->setText(tr("Rejected result package: %1").arg(loadError));
        QMessageBox::warning(this, tr("Rejected result package"), loadError);
        return;
    }
    if (standaloneResults_) clearWorkspaceResult();
    animPlayer_->setResultDataset(results_);
    addResultLayer(QFileInfo(dir).fileName() + tr(" (%1 frames)").arg(results_->frameCount()));
    coordLabel_->setText(tr("Loaded: %1 frames from %2")
        .arg(results_->frameCount()).arg(QFileInfo(dir).fileName()));
    // Loading a directory does not move the animation player off frame 0, so
    // nothing emits frameChanged and nothing would repaint: the map would keep
    // showing the previous result set while the tools showed this one.
    showFirstResultFrame();
    // These are different frames, so any scale measured over the previous
    // result set no longer describes them.
    onResultSourceChanged();
}

void GridViewerWidget::openResultFileDialog()
{
    // Standalone files are unsaved previews owned by this window.
    ApplicationStateRepository state;
    const QString last = state.lastDirectory(PersistentDialogDirectory::ResultFile);
    const QString path = WithoutUserLinks(QFileDialog::getOpenFileName(this, tr("Open Result File (Preview)"), last,
        tr("Text Files (*.txt);;All Files (*)")));
    if (path.isEmpty()) return;
    QString error;
    if (!openStandaloneResult(path, &error)) {
        QMessageBox::warning(this, tr("Rejected result file"), error);
        return;
    }
    state.setLastDirectory(PersistentDialogDirectory::ResultFile, QFileInfo(path).absolutePath());
}

// ── Palette window and combined-computation overlay ─────────────────────────

std::optional<WorkspaceLayerState> GridViewerWidget::workspaceLayerState(const QString& layerId) const
{
    if (!workspaceProject_ || layerId.isEmpty()) return std::nullopt;
    const WorkspaceViewState* view = workspaceProject_->view(workspaceViewId_);
    if (!view) return std::nullopt;
    for (const WorkspaceLayerState& state : view->layers)
        if (state.layerId == layerId) return state;
    return std::nullopt;
}

void GridViewerWidget::openPaletteWindow(const QString& requestedLayerId)
{
    ColorSchemeEditContext context;
    const QString layerId = requestedLayerId.isEmpty() ? paletteTargetLayerId() : requestedLayerId;
    const std::optional<WorkspaceLayerState> state = workspaceLayerState(layerId);
    if (state) {
        const WorkspaceLayerData* layer = workspaceProject_->document().layer(layerId);
        context.propertyName = layer && !layer->name.isEmpty() ? layer->name : layerId;
        context.paletteReference = state->palette;
        if (state->rangeMinimum && state->rangeMaximum)
            context.definedLimits = ValueRange{*state->rangeMinimum, *state->rangeMaximum};
        if (layerId == activeResultLayerId_ && activeFrame_) {
            context.dataLow = activeFrame_->minVal;
            context.dataHigh = activeFrame_->maxVal;
            context.unit = activeResultUnits_;
        } else if (layer && layer->kind == WorkspaceLayerKind::Bathymetry && grid_ && grid_->isLoaded()) {
            // Water cells are positive depths.
            context.dataLow = 0.0;
            context.dataHigh = grid_->maxValue();
            context.unit = QStringLiteral("m");
        }
        const QPointer<Project> project = workspaceProject_;
        const QPointer<GridViewerWidget> self(this);
        const QString viewId = workspaceViewId_;
        context.apply = [project, self, viewId, layerId](const ColorSchemeChoice& choice) {
            if (!project) return;
            const WorkspaceViewState* view = project->view(viewId);
            if (!view) return;
            for (WorkspaceLayerState changed : view->layers) {
                if (changed.layerId != layerId) continue;
                changed.palette = choice.reference;
                changed.rangeMinimum = choice.limits ? std::optional<double>(choice.limits->first) : std::nullopt;
                changed.rangeMaximum = choice.limits ? std::optional<double>(choice.limits->second) : std::nullopt;
                QString error;
                // Returns at once: the change replaces the document `view` points into.
                if (!project->setLayerState(viewId, changed, &error) && self)
                    QMessageBox::warning(self, tr("Palette"), tr("The palette was not applied: %1").arg(error));
                return;
            }
        };
    } else {
        // Standalone preview or the legacy viewer: the legend's scheme colours it.
        context.propertyName = activeResultDescription_.isEmpty() ? tr("Map") : activeResultDescription_;
        context.paletteReference = gradient_->paletteReference();
        if (activeFrame_) {
            context.dataLow = activeFrame_->minVal;
            context.dataHigh = activeFrame_->maxVal;
        } else if (grid_ && grid_->isLoaded()) {
            context.dataLow = grid_->minValue();
            context.dataHigh = grid_->maxValue();
        }
        if (gradient_->hasDefinedLimits())
            context.definedLimits = ValueRange{gradient_->rangeMin(), gradient_->rangeMax()};
        const QPointer<GradientEditor> legend = gradient_;
        const QPointer<GridScene> scene = scene_;
        context.apply = [legend, scene](const ColorSchemeChoice& choice) {
            if (!legend) return;
            legend->setScheme(choice.scheme);
            legend->setDefinedLimits(choice.limits);
            if (scene && choice.limits) scene->setDgFieldPalette(choice.reference, choice.limits->first, choice.limits->second);
        };
    }
    ColorSchemeDialog dialog(std::move(context), this);
    dialog.exec();
}

void GridViewerWidget::setupHybridActions()
{
    // The layer tree shows these as the layers of an opened computational mesh.
    const auto toggle = [this](const QString& text, const QString& name, bool checked,
                               void (GridScene::*setter)(bool)) {
        auto* action = new QAction(text, this);
        action->setObjectName(name);
        action->setCheckable(true);
        action->setChecked(checked);
        action->setEnabled(false);
        connect(action, &QAction::toggled, this, [this, setter, action](bool on) {
            (scene_->*setter)(on);
            if (QTreeWidgetItem* item = overlayItems_.key(action)) {
                const QSignalBlocker blocker(layerTree_);
                item->setCheckState(0, on ? Qt::Checked : Qt::Unchecked);
            }
        });
        return action;
    };
    hybridStripsAction_ = toggle(tr("Subdomain boundaries"), QStringLiteral("hybridStrips"), true, &GridScene::setShowStrips);
    hybridMeshAction_ = toggle(tr("Unstructured mesh"), QStringLiteral("hybridMesh"), false, &GridScene::setShowDgMesh);
    hybridGridAction_ = toggle(tr("Structured grid (zoom in)"), QStringLiteral("hybridGrid"), false, &GridScene::setShowCellGrid);
    hybridFieldAction_ = toggle(tr("Field on the unstructured mesh"), QStringLiteral("hybridField"), true, &GridScene::setShowDgField);
}

void GridViewerWidget::openHybridOverlayDialog()
{
    ApplicationStateRepository state;
    const QString path = WithoutUserLinks(QFileDialog::getOpenFileName(this, tr("Open Computational Mesh"),
        state.lastDirectory(PersistentDialogDirectory::ResultDirectory),
        tr("Computational mesh (*.json);;All Files (*)")));
    if (path.isEmpty()) return;
    QString error;
    // In a project the overlay becomes its layers (kept with the project).
    if (workspaceProject_) {
        auto overlay = LoadHybridOverlay(path, &error);
        if (!overlay) {
            QMessageBox::warning(this, tr("Computational mesh"), error);
            return;
        }
        const QString title = overlay->title.isEmpty() ? QFileInfo(path).completeBaseName() : overlay->title;
        if (workspaceProject_->addMapOverlayLayers(path, title, &error).isEmpty())
            QMessageBox::warning(this, tr("Computational mesh"), error);
        return;
    }
    if (!loadHybridOverlay(path, &error))
        QMessageBox::warning(this, tr("Computational mesh"), error);
}

void GridViewerWidget::removeHybridOverlay()
{
    hybridGroupId_.clear();
    scene_->setHybridOverlay(nullptr);
    for (QAction* action : {hybridStripsAction_, hybridMeshAction_, hybridGridAction_, hybridFieldAction_})
        action->setEnabled(false);
    if (hybridItem_) {
        for (int index = 0; index < hybridItem_->childCount(); ++index) overlayItems_.remove(hybridItem_->child(index));
        delete hybridItem_;
        hybridItem_ = nullptr;
    }
}

bool GridViewerWidget::loadHybridOverlay(const QString& path, QString* error)
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    auto overlay = LoadHybridOverlay(path, error);
    QApplication::restoreOverrideCursor();
    if (!overlay) return false;
    if (grid_ && grid_->isLoaded() && (grid_->rows() != overlay->rows || grid_->cols() != overlay->columns)) {
        if (error) *error = tr("The computational mesh uses a %1 x %2 grid. The open bathymetry uses a %3 x %4 grid.")
            .arg(overlay->rows).arg(overlay->columns).arg(grid_->rows()).arg(grid_->cols());
        return false;
    }
    if (grid_ && grid_->isLoaded() && grid_->isGeoreferenced() && overlay->georeference) {
        const auto& [xll, yll, cell] = *overlay->georeference;
        const double tolerance = std::max(1e-9, cell * 1e-6);
        if (std::abs(grid_->xllCorner() - xll) > tolerance || std::abs(grid_->yllCorner() - yll) > tolerance ||
            std::abs(grid_->cellSize() - cell) > tolerance) {
            if (error) *error = tr("The computational mesh uses a different georeference (xllcorner %1, yllcorner %2, cellsize %3) "
                                   "than the open bathymetry.").arg(xll, 0, 'g', 12).arg(yll, 0, 'g', 12).arg(cell, 0, 'g', 12);
            return false;
        }
    }
    scene_->setHybridOverlay(std::move(overlay));
    for (QAction* action : {hybridStripsAction_, hybridMeshAction_, hybridGridAction_, hybridFieldAction_})
        action->setEnabled(true);
    // Keep the toggles and the scene in step after a reload.
    scene_->setShowStrips(hybridStripsAction_->isChecked());
    scene_->setShowDgMesh(hybridMeshAction_->isChecked());
    scene_->setShowCellGrid(hybridGridAction_->isChecked());
    scene_->setShowDgField(hybridFieldAction_->isChecked());
    // The overlay and its parts are layers of the "Map overlays" group.
    const QSignalBlocker blocker(layerTree_);
    if (!hybridItem_) {
        hybridItem_ = new QTreeWidgetItem(catOverlays_);
        hybridItem_->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        for (QAction* action : {hybridStripsAction_, hybridFieldAction_, hybridMeshAction_, hybridGridAction_}) {
            auto* item = new QTreeWidgetItem(hybridItem_);
            item->setText(0, action->text());
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            overlayItems_.insert(item, action);
        }
    }
    const QString title = scene_->hybridOverlay()->title;
    hybridItem_->setText(0, title.isEmpty() ? QFileInfo(path).completeBaseName() : title);
    hybridItem_->setToolTip(0, tr("%1\nRight-click to remove the computational mesh.").arg(QDir::toNativeSeparators(path)));
    for (int index = 0; index < hybridItem_->childCount(); ++index) {
        QTreeWidgetItem* item = hybridItem_->child(index);
        item->setCheckState(0, overlayItems_.value(item)->isChecked() ? Qt::Checked : Qt::Unchecked);
    }
    hybridItem_->setExpanded(true);
    catOverlays_->setExpanded(true);
    return true;
}

QString GridViewerWidget::paletteTargetLayerId() const
{
    if (!activeResultLayerId_.isEmpty()) return activeResultLayerId_;
    // A standalone preview is coloured by the legend itself.
    if (!workspaceProject_ || standaloneResults_) return {};
    const WorkspaceViewState* view = workspaceProject_->view(workspaceViewId_);
    if (!view) return {};
    for (const WorkspaceLayerState& state : view->layers) {
        const WorkspaceLayerData* layer = workspaceProject_->document().layer(state.layerId);
        if (layer && layer->kind == WorkspaceLayerKind::Bathymetry && state.visible) return state.layerId;
    }
    return {};
}

void GridViewerWidget::showBathymetryLegend(const QString& palette, const std::optional<double> minimum,
                                            const std::optional<double> maximum)
{
    // A selected result or a preview owns the legend.
    if (!activeResultLayerId_.isEmpty() || standaloneResults_ || !grid_ || !grid_->isLoaded()) return;
    applyingResultPresentation_ = true;
    gradient_->setDefinedLimits(std::nullopt);
    gradient_->loadPreset(palette);
    gradient_->setRange(minimum.value_or(0.0), maximum.value_or(grid_->maxValue()));
    applyingResultPresentation_ = false;
    if (layerProperties_) layerProperties_->refresh();
}
