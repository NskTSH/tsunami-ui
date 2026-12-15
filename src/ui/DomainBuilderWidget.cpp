#include "DomainBuilderWidget.h"
#include "DecimalSpinBox.h"
#include "model/QtThreadRetirementGroup.h"
#include "model/NativeFilePath.h"
#include <QThread>
#include <exception>
#include "DomainSourceInspectionTask_p.inc"
#include "AsyncScenarioSave.h"
#include "DomainHierarchyEditor.h"
#include "PreparedDomainInspector.h"
#include "PropertyGrid.h"

#include "model/ScenarioDocument.h"
#include "model/ModelDraft.h"
#include "model/DomainPreparationSpec.h"
#include "model/Project.h"
#include "io/AsyncDomainPreparation.h"

#include <QCheckBox>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QDir>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QDoubleValidator>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QCoreApplication>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QTemporaryFile>
#include <QVBoxLayout>
#include <QVariant>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace {

constexpr int PreparationTimeoutMs = 5 * 60 * 1000;

bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

QSpinBox* integerEditor(const char* name, int minimum, int maximum, int initial)
{
    auto* editor = new QSpinBox;
    editor->setObjectName(QString::fromLatin1(name));
    editor->setRange(minimum, maximum);
    editor->setValue(initial);
    return editor;
}

QDoubleSpinBox* numberEditor(const char* name, double minimum, double maximum,
                            double initial, int decimals = 6)
{
    auto* editor = new DecimalSpinBox;
    editor->setObjectName(QString::fromLatin1(name));
    editor->setDecimals(decimals);
    editor->setRange(minimum, maximum);
    editor->setValue(initial);
    return editor;
}

QLineEdit* exactNumberEditor(const char* name, double initial)
{
    auto* editor = new QLineEdit(QString::number(initial, 'g', 17));
    editor->setObjectName(QString::fromLatin1(name));
    auto* validator = new QDoubleValidator(-std::numeric_limits<double>::max(),
        std::numeric_limits<double>::max(), 323, editor);
    validator->setLocale(QLocale::c());
    validator->setNotation(QDoubleValidator::ScientificNotation);
    editor->setValidator(validator);
    return editor;
}

QWidget* pathEditor(QLineEdit* edit, QPushButton* browse)
{
    auto* widget = new QWidget;
    auto* layout = new QHBoxLayout(widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(edit, 1);
    layout->addWidget(browse);
    return widget;
}

QWidget* addScrollTab(QTabWidget* tabs, QWidget* content, const QString& title)
{
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(content);
    tabs->addTab(scroll, title);
    return scroll;
}

QJsonObject geometryDraft(QJsonObject state)
{
    state.remove(QStringLiteral("runup"));
    state.remove(QStringLiteral("prepared_manifest_path"));
    return state;
}

class DomainFormGrid final : public PropertyGrid
{
protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        // The scroll area forwards wheel events to its own scrollbars.
        // Let those finish scrolling without entering the editor wheel filter again.
        if (event->type() == QEvent::Wheel && qobject_cast<QScrollBar*>(watched))
            return QTreeWidget::eventFilter(watched, event);
        return PropertyGrid::eventFilter(watched, event);
    }
};

} // namespace

class DomainFormNote final : public QLabel
{
public:
    DomainFormNote(PropertyGrid* grid, QTreeWidgetItem* category, const QString& text = {})
        : QLabel(text)
    {
        setWordWrap(true);
        setMargin(3);
        row_ = grid->addSpanningRow(category, this);
        updateRow();
    }

    void setText(const QString& text)
    {
        QLabel::setText(text);
        updateRow();
    }

    QSize sizeHint() const override
    {
        return QSize(0, heightForWidth(width()));
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        if (row_ && event->size().width() != event->oldSize().width()) {
            // The view can resize index widgets while laying out the rows.
            QTimer::singleShot(0, this, [this] { updateRow(); });
        }
    }

private:
    void updateRow()
    {
        const bool empty = text().isEmpty();
        const auto hint = sizeHint();
        if (row_->isHidden() == empty && row_->sizeHint(0) == hint) return;
        if (row_->isHidden() != empty) row_->setHidden(empty);
        row_->setSizeHint(0, hint);
        auto* grid = row_->treeWidget();
        if (grid->isVisible()) grid->doItemsLayout();
    }

    QTreeWidgetItem* row_ = nullptr;
};

class DomainGeometryPreview final : public QWidget
{
    Q_DECLARE_TR_FUNCTIONS(DomainGeometryPreview)

public:
    explicit DomainGeometryPreview(QWidget* parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("domainGeometryPreview"));
        setMinimumSize(240, 220);
    }

    void setDomain(const PreparedDomain* domain)
    {
        image_ = {};
        meshEdges_.clear();
        regions_.clear();
        if (!domain) {
            rows_ = columns_ = 0;
            meshTriangleCount_ = 0;
            selectedLevel_.clear();
            setProperty("meshTriangleCount", 0);
            setProperty("meshPreviewEdgeCount", 0);
            setProperty("hierarchyRegionCount", 0);
            setProperty("selectedLevelId", QString());
            update(); return;
        }
        rows_ = domain->rows;
        columns_ = domain->columns;
        west_ = domain->xllCorner;
        south_ = domain->yllCorner;
        cellSize_ = domain->cellSize;
        meshTriangleCount_ = domain->meshTriangles.size();
        constexpr qsizetype MaximumPreviewTriangles = 8000;
        const qsizetype stride = std::max<qsizetype>(1, (meshTriangleCount_ + MaximumPreviewTriangles - 1) / MaximumPreviewTriangles);
        for (qsizetype index = 0; index < meshTriangleCount_; index += stride) {
            const auto& triangle = domain->meshTriangles.at(index);
            const auto a = domain->meshNodes.at(triangle.a);
            const auto b = domain->meshNodes.at(triangle.b);
            const auto c = domain->meshNodes.at(triangle.c);
            meshEdges_ << QLineF(a, b) << QLineF(b, c) << QLineF(c, a);
        }
        for (const auto& level : domain->levels)
            regions_.append({level.id, QRectF(level.xllCorner, level.yllCorner,
                level.columns * level.cellSize, level.rows * level.cellSize)});
        setProperty("meshTriangleCount", static_cast<qlonglong>(meshTriangleCount_));
        setProperty("meshPreviewEdgeCount", static_cast<qlonglong>(meshEdges_.size()));
        setProperty("hierarchyRegionCount", regions_.size());
        const int height = std::min(100, rows_);
        const int width = std::min(100, columns_);
        image_ = QImage(width, height, QImage::Format_RGB32);
        double low = 0, high = 0;
        bool first = true;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const qsizetype row = static_cast<qsizetype>(y) * rows_ / height;
                const qsizetype column = static_cast<qsizetype>(x) * columns_ / width;
                const double value = domain->elevations.at(row * columns_ + column);
                if (first) { low = high = value; first = false; }
                low = std::min(low, value);
                high = std::max(high, value);
            }
        }
        // Only a bounded preview is retained; the admitted domain owns values.
        const double scale = std::max({1.0, std::abs(low), std::abs(high)});
        const double span = (high / scale) - (low / scale);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const qsizetype row = static_cast<qsizetype>(y) * rows_ / height;
                const qsizetype column = static_cast<qsizetype>(x) * columns_ / width;
                const double value = domain->elevations.at(row * columns_ + column);
                const double fraction = span > 0 ? (value / scale - low / scale) / span : 0.5;
                const float hue = static_cast<float>((1.0 - fraction) * 0.65);
                image_.setPixelColor(x, y, QColor::fromHsvF(hue, 0.5F, 0.85F));
            }
        }
        update();
    }

    void setOptions(const RunupScenarioOptions& options) { options_ = options; update(); }
    void setSelectedLevel(const QString& id)
    {
        selectedLevel_ = id;
        setProperty("selectedLevelId", id);
        update();
    }
    void setMeshVisible(bool enabled) { showMesh_ = enabled; setProperty("meshVisible", enabled); update(); }
    void setHierarchyVisible(bool enabled) { showHierarchy_ = enabled; setProperty("hierarchyVisible", enabled); update(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().base());
        painter.setPen(palette().text().color());
        if (image_.isNull()) {
            painter.drawText(rect(), Qt::AlignCenter, tr("Prepare or open a domain to preview geometry."));
            return;
        }
        QRectF area = QRectF(rect()).adjusted(12, 27, -12, -27);
        const double ratio = static_cast<double>(columns_) / rows_;
        if (area.width() / area.height() > ratio) {
            const double width = area.height() * ratio;
            area.adjust((area.width() - width) * 0.5, 0, -(area.width() - width) * 0.5, 0);
        } else {
            const double height = area.width() / ratio;
            area.adjust(0, (area.height() - height) * 0.5, 0, -(area.height() - height) * 0.5);
        }
        painter.drawText(QRectF(0, 1, width(), 22), Qt::AlignCenter, tr("North ↑   Elevation preview"));
        painter.drawImage(area, image_);
        painter.save();
        painter.setClipRect(area);
        painter.setPen(QPen(QColor(20, 20, 20, 65), 0.5));
        const int drawColumns = std::min(columns_, 100);
        const int drawRows = std::min(rows_, 100);
        const double dx = area.width() / drawColumns;
        const double dy = area.height() / drawRows;
        for (int column = 0; meshEdges_.isEmpty() && column <= drawColumns; ++column)
            painter.drawLine(QPointF(area.left() + column * dx, area.top()),
                             QPointF(area.left() + column * dx, area.bottom()));
        const bool validPatch = options_.patchEnabled && options_.patchRatio >= 2 && rows_ >= 4 &&
            options_.interfaceColumn >= 3 && options_.interfaceColumn <= columns_ - 3 &&
            (rows_ - 2) % options_.patchRatio == 0;
        const double interfaceX = area.left() + area.width() * options_.interfaceColumn / columns_;
        for (int row = 0; meshEdges_.isEmpty() && row <= drawRows; ++row)
            painter.drawLine(QPointF(validPatch ? interfaceX : area.left(), area.top() + row * dy),
                             QPointF(area.right(), area.top() + row * dy));
        if (validPatch) {
            // The native patch bins only the tangential active rows; dx is
            // unchanged and the two outer ghost rows are separate.
            const int activeCoarseRows = (rows_ - 2) / options_.patchRatio;
            const int stride = std::max(1, (activeCoarseRows + 99) / 100);
            for (int row = 0; row <= activeCoarseRows; row += stride) {
                const double y = area.top() + area.height() * (1 + row * options_.patchRatio) / rows_;
                painter.drawLine(QPointF(area.left(), y), QPointF(interfaceX, y));
            }
            const double y = area.bottom() - area.height() / rows_;
            painter.drawLine(QPointF(area.left(), y), QPointF(interfaceX, y));
        }
        const auto mapped = [&](const QPointF& point) {
            return QPointF(area.left() + (point.x() - west_) / (columns_ * cellSize_) * area.width(),
                area.bottom() - (point.y() - south_) / (rows_ * cellSize_) * area.height());
        };
        if (showMesh_ && !options_.patchEnabled) {
            for (const auto& edge : meshEdges_) painter.drawLine(mapped(edge.p1()), mapped(edge.p2()));
        }
        for (qsizetype index = 0; showHierarchy_ && index < regions_.size(); ++index) {
            const auto& region = regions_.at(index);
            painter.setPen(QPen(QColor::fromHsv(static_cast<int>((index * 71) % 360), 220, 170), 1.8));
            const QRectF roi(mapped(region.second.topLeft()), mapped(region.second.bottomRight()));
            painter.drawRect(roi.normalized());
            painter.drawText(roi.normalized().topLeft() + QPointF(3, 14), region.first);
        }
        if (selectedLevel_ == QLatin1String("root")) {
            painter.setPen(QPen(QColor(245, 35, 110), 3));
            painter.drawRect(area.adjusted(2, 2, -2, -2));
        } else if (showHierarchy_) for (const auto& region : regions_) if (region.first == selectedLevel_) {
            const QRectF selected(mapped(region.second.topLeft()), mapped(region.second.bottomRight()));
            painter.fillRect(selected.normalized(), QColor(245, 35, 110, 55));
            painter.setPen(QPen(QColor(245, 35, 110), 3));
            painter.drawRect(selected.normalized());
        }
        if (options_.patchEnabled) {
            const double x = area.left() + area.width() * options_.interfaceColumn / columns_;
            painter.fillRect(QRectF(x, area.top(), area.right() - x, area.height()), QColor(255, 190, 0, 45));
            painter.setPen(QPen(QColor(185, 75, 0), 2.0));
            painter.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        }
        if (options_.waveEnabled) {
            const double north = south_ + rows_ * cellSize_;
            QPainterPath ellipse;
            constexpr int Segments = 96;
            const double rotationCos = std::cos(options_.waveRotationRadians);
            const double rotationSin = std::sin(options_.waveRotationRadians);
            for (int segment = 0; segment <= Segments; ++segment) {
                const double angle = segment * (2.0 * 3.14159265358979323846 / Segments);
                const double localX = options_.waveSemiAxisX * std::cos(angle);
                const double localY = options_.waveSemiAxisY * std::sin(angle);
                const double x = options_.waveCenterX + localX * rotationCos - localY * rotationSin;
                const double y = options_.waveCenterY + localX * rotationSin + localY * rotationCos;
                const QPointF point(area.left() + (x - west_) / (columns_ * cellSize_) * area.width(),
                    area.top() + (north - y) / (rows_ * cellSize_) * area.height());
                if (segment == 0) ellipse.moveTo(point); else ellipse.lineTo(point);
            }
            painter.setPen(QPen(QColor(175, 0, 175), 2.0));
            painter.drawPath(ellipse);
        }
        painter.restore();
        painter.setPen(palette().text().color());
        painter.drawRect(area);
        painter.drawText(QRectF(0, height() - 23, width(), 22), Qt::AlignCenter,
            meshEdges_.isEmpty() ? tr("Elevation preview: at most 100 × 100 samples")
                : !showMesh_ ? tr("Mesh hidden; %1 verified triangles").arg(meshTriangleCount_)
                : tr("Mesh: %1 triangles; %2 triangle edges shown").arg(meshTriangleCount_).arg(meshEdges_.size()));
    }

private:
    QImage image_;
    int rows_ = 0, columns_ = 0;
    double west_ = 0, south_ = 0, cellSize_ = 1;
    qsizetype meshTriangleCount_ = 0;
    QVector<QLineF> meshEdges_;
    QVector<QPair<QString, QRectF>> regions_;
    QString selectedLevel_;
    bool showMesh_ = true, showHierarchy_ = true;
    RunupScenarioOptions options_;
};

DomainBuilderWidget::DomainBuilderWidget(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("domainBuilderWidget"));
    auto* layout = new QVBoxLayout(this);
    tabs_ = new QTabWidget;
    tabs_->setObjectName(QStringLiteral("domainBuilderTabs"));
    layout->addWidget(tabs_, 1);

    auto* form = new DomainFormGrid;
    preparationForm_ = form;
    form->setObjectName(QStringLiteral("domainPreparationPropertyGrid"));
    auto* source = form->addCategory(tr("Source raster"));
    input_ = new QLineEdit;
    input_->setObjectName(QStringLiteral("domainInputPath"));
    auto* browseInput = new QPushButton(tr("Browse…"));
    form->addRow(source, tr("Raster file"), pathEditor(input_, browseInput));
    new DomainFormNote(form, source, tr("Supported formats: ASC, Z matrix and numerical HDF5 rasters in metres."));
    sourcePreview_ = new QPushButton(tr("Preview source raster"));
    sourcePreview_->setObjectName(QStringLiteral("domainPreviewSourceButton"));
    form->addSpanningRow(source, sourcePreview_);

    auto* interpretation = form->addCategory(tr("Interpretation and registration"));
    sourceVertical_ = new QComboBox;
    sourceVertical_->setObjectName(QStringLiteral("domainSourceVerticalConvention"));
    sourceVertical_->addItem(tr("Auto from source format / metadata"), QStringLiteral("auto"));
    sourceVertical_->addItem(tr("Elevations positive upward"), QStringLiteral("positive_up"));
    sourceVertical_->addItem(tr("Depths positive downward"), QStringLiteral("positive_down"));
    form->addRow(interpretation, tr("Vertical values"), sourceVertical_);
    new DomainFormNote(form, interpretation, tr("Auto uses elevations for ASC and depths for Z and HDF5 bathymetry. HDF5 metadata takes precedence."));
    sourceRegistration_ = new QCheckBox(tr("Set grid coordinates for Z or unregistered HDF5"));
    sourceRegistration_->setObjectName(QStringLiteral("domainSourceRegistrationEnabled"));
    form->addSpanningRow(interpretation, sourceRegistration_);
    sourceX_ = exactNumberEditor("domainSourceXllCorner", 0);
    sourceY_ = exactNumberEditor("domainSourceYllCorner", 0);
    sourceCell_ = exactNumberEditor("domainSourceCellSize", 1);
    form->addRow(interpretation, tr("Lower-left corner X [m]"), sourceX_);
    form->addRow(interpretation, tr("Lower-left corner Y [m]"), sourceY_);
    form->addRow(interpretation, tr("Square cell size [m]"), sourceCell_);
    sourceNoData_ = new QCheckBox(tr("Declare a NODATA value for Z input"));
    sourceNoData_->setObjectName(QStringLiteral("domainSourceNoDataEnabled"));
    sourceNoDataValue_ = exactNumberEditor("domainSourceNoDataValue", -9999);
    form->addSpanningRow(interpretation, sourceNoData_);
    form->addRow(interpretation, tr("Source NODATA value"), sourceNoDataValue_);
    new DomainFormNote(form, interpretation, tr("Row 0 is north. Use the lower-left grid corner as the origin. Overrides must agree with embedded HDF5 metadata."));

    auto* coordinates = form->addCategory(tr("Coordinates"));
    crs_ = new QLineEdit;
    crs_->setObjectName(QStringLiteral("domainHorizontalCrs"));
    crs_->setPlaceholderText(tr("Declared Cartesian CRS in metres"));
    datum_ = new QLineEdit;
    datum_->setObjectName(QStringLiteral("domainVerticalDatum"));
    datum_->setPlaceholderText(tr("Declared vertical datum"));
    form->addRow(coordinates, tr("Horizontal CRS"), crs_);
    form->addRow(coordinates, tr("Vertical datum"), datum_);
    new DomainFormNote(form, coordinates, tr("Enter the raster’s existing Cartesian CRS and vertical datum. Preparation uses those coordinates as supplied."));

    auto* cropGroup = form->addCategory(tr("Crop / region"));
    crop_ = new QCheckBox(tr("Crop input (zero-based, northern row first)"));
    crop_->setObjectName(QStringLiteral("domainCropEnabled"));
    form->addSpanningRow(cropGroup, crop_);
    column_ = integerEditor("domainCropColumn", 0, std::numeric_limits<int>::max(), 0);
    row_ = integerEditor("domainCropRow", 0, std::numeric_limits<int>::max(), 0);
    columns_ = integerEditor("domainCropColumns", 1, std::numeric_limits<int>::max(), 100);
    rows_ = integerEditor("domainCropRows", 1, std::numeric_limits<int>::max(), 100);
    form->addRow(cropGroup, tr("First column"), column_);
    form->addRow(cropGroup, tr("First row"), row_);
    form->addRow(cropGroup, tr("Column count"), columns_);
    form->addRow(cropGroup, tr("Row count"), rows_);
    setCropEditorsEnabled(false);
    refinement_ = integerEditor("domainRefinement", 1, 64, 1);
    form->addRow(cropGroup, tr("Grid refinement ratio"), refinement_);
    new DomainFormNote(form, cropGroup, tr("Refinement repeats each input cell value across the finer cells."));

    auto* outputGroup = form->addCategory(tr("Output"));
    output_ = new QLineEdit;
    output_->setObjectName(QStringLiteral("domainOutputDirectory"));
    auto* browseOutput = new QPushButton(tr("Choose…"));
    form->addRow(outputGroup, tr("New output folder"), pathEditor(output_, browseOutput));
    mesh_ = new QCheckBox(tr("Export triangular mesh"));
    mesh_->setObjectName(QStringLiteral("domainExportMesh"));
    form->addSpanningRow(outputGroup, mesh_);
    new DomainFormNote(form, outputGroup, tr("Coastal FV profiles use grids. The prepared-mesh DG profile uses the verified mesh."));
    prepare_ = new QPushButton(tr("Prepare domain"));
    prepare_->setObjectName(QStringLiteral("domainPrepareButton"));
    inspect_ = new QPushButton(tr("Check source and inspect geometry"));
    inspect_->setObjectName(QStringLiteral("domainInspectSourceButton"));
    form->addSpanningRow(outputGroup, inspect_);
    form->addSpanningRow(outputGroup, prepare_);
    preparationQuality_ = new DomainFormNote(form, outputGroup);
    preparationQuality_->setObjectName(QStringLiteral("domainPreparationQuality"));
    preparationQuality_->setTextFormat(Qt::PlainText);
    preparationQuality_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    tabs_->addTab(form, tr("Preparation"));

    auto* hierarchyPage = new QWidget;
    auto* hierarchyLayout = new QVBoxLayout(hierarchyPage);
    definitionEnabled_ = new QCheckBox(tr("Prepare a hierarchy / adaptive mesh package"));
    definitionEnabled_->setObjectName(QStringLiteral("domainDefinitionEnabled"));
    hierarchyLayout->addWidget(definitionEnabled_);
    hierarchy_ = new DomainHierarchyEditor;
    hierarchyLayout->addWidget(hierarchy_);
    hierarchyPage_ = addScrollTab(tabs_, hierarchyPage, tr("Hierarchy and adaptation"));

    auto* runup = new DomainFormGrid;
    runupForm_ = runup;
    runup->setObjectName(QStringLiteral("domainRunupPropertyGrid"));
    auto* solverGroup = runup->addCategory(tr("Solver"));
    solver_ = new QComboBox;
    solver_->setObjectName(QStringLiteral("domainSolver"));
    solver_->addItem(tr("Legacy coastal FV (CPU)"), QStringLiteral("coastal-legacy-fv-cpu"));
    solver_->addItem(tr("Reference coastal FV (CPU)"), QStringLiteral("coastal-fv-reference-cpu"));
    solver_->addItem(tr("Buildings FV (CPU, hydrostatic pressure only)"), QStringLiteral("coastal-structures-reference-cpu"));
    solver_->addItem(tr("Prepared hierarchy FV (CPU)"), QStringLiteral("prepared-hierarchy-fv-cpu"));
    solver_->addItem(tr("Prepared mesh DG (CPU)"), QStringLiteral("prepared-mesh-dg-cpu"));
    solver_->addItem(tr("Adaptive wet/dry DG (CPU)"), QStringLiteral("prepared-adaptive-dg-cpu"));
    runup->addRow(solverGroup, tr("Solver profile"), solver_);
    profileNote_ = new DomainFormNote(runup, solverGroup);
    profileNote_->setObjectName(QStringLiteral("domainProfileNote"));
    auto* calculation = runup->addCategory(tr("Water level and time"));
    stillWater_ = numberEditor("domainStillWaterLevel", -1e12, 1e12, 0, 12);
    step_ = numberEditor("domainTimeStep", 1e-12, 1e12, 0.01, 12);
    steps_ = integerEditor("domainSteps", 1, std::numeric_limits<int>::max(), 100);
    maxCfl_ = numberEditor("domainMaximumCfl", 1e-12, 0.45, 0.4, 12);
    runup->addRow(calculation, tr("Still-water elevation [m]"), stillWater_);
    runup->addRow(calculation, tr("Time step [s]"), step_);
    runup->addRow(calculation, tr("Step count"), steps_);
    runup->addRow(calculation, tr("Maximum CFL"), maxCfl_);
    hierarchyTimeGroup_ = runup->addCategory(tr("Hierarchy time stepping"));
    timeStepping_ = new QComboBox;
    timeStepping_->setObjectName(QStringLiteral("domainHierarchyTimeStepping"));
    timeStepping_->addItem(tr("Synchronous SSPRK2"), QStringLiteral("synchronous"));
    timeStepping_->addItem(tr("Local conservative steps"), QStringLiteral("local"));
    runup->addRow(hierarchyTimeGroup_, tr("Time stepping"), timeStepping_);
    new DomainFormNote(runup, hierarchyTimeGroup_, tr("Local steps exchange integrated face fluxes and synchronize at each root interval. This coupling is first order in time."));

    dynamicMeshGroup_ = runup->addCategory(tr("Wet/dry mesh"));
    dryDepth_ = numberEditor("domainDgDryDepth", 1e-12, 1e-2, 1e-8, 12);
    runup->addRow(dynamicMeshGroup_, tr("Dry depth [m]"), dryDepth_,
        tr("Depth threshold for dry cells and the momentum limiter."));
    dynamicAdaptation_ = new QCheckBox(tr("Adapt the mesh during the calculation"));
    dynamicAdaptation_->setObjectName(QStringLiteral("domainDynamicAdaptation"));
    runup->addSpanningRow(dynamicMeshGroup_, dynamicAdaptation_);
    adaptationInterval_ = integerEditor("domainAdaptationInterval", 1, 100000, 10);
    adaptationLevels_ = integerEditor("domainAdaptationLevels", 0, 6, 2);
    adaptationElements_ = integerEditor("domainAdaptationElements", 2, 20000, 20000);
    refineThreshold_ = numberEditor("domainRefineThreshold", 1e-12, 1e12, 0.05, 12);
    coarsenThreshold_ = numberEditor("domainCoarsenThreshold", 0, 1e12, 0.01, 12);
    refineWetFront_ = new QCheckBox(tr("Refine the moving wet/dry front"));
    refineWetFront_->setObjectName(QStringLiteral("domainRefineWetFront"));
    refineWetFront_->setChecked(true);
    runup->addRow(dynamicMeshGroup_, tr("Adapt every N steps"), adaptationInterval_,
        tr("Number of output steps between mesh adaptations."));
    runup->addRow(dynamicMeshGroup_, tr("Max. refinement depth"), adaptationLevels_);
    runup->addRow(dynamicMeshGroup_, tr("Maximum triangles"), adaptationElements_);
    runup->addRow(dynamicMeshGroup_, tr("Refine threshold [m]"), refineThreshold_);
    runup->addRow(dynamicMeshGroup_, tr("Coarsen threshold [m]"), coarsenThreshold_);
    runup->addSpanningRow(dynamicMeshGroup_, refineWetFront_);
    new DomainFormNote(runup, dynamicMeshGroup_, tr("Each refined triangle inherits its parent’s bed elevation. Refining and coarsening conserve water. Each output step can contain several internal steps."));

    auto* boundaries = runup->addCategory(tr("Boundary and coastal patches"));
    boundary_ = new QComboBox;
    boundary_->setObjectName(QStringLiteral("domainBoundary"));
    boundary_->addItem(tr("Reflective"), QStringLiteral("reflective"));
    boundary_->addItem(tr("Absorbing"), QStringLiteral("absorbing"));
    runup->addRow(boundaries, tr("Outer boundary"), boundary_);
    patch_ = new QCheckBox(tr("Coupled coarse/fine coastal patches"));
    patch_->setObjectName(QStringLiteral("domainPatchEnabled"));
    runup->addSpanningRow(boundaries, patch_);
    interface_ = integerEditor("domainPatchInterface", 3, std::numeric_limits<int>::max(), 3);
    patchRatio_ = integerEditor("domainPatchRatio", 2, 64, 2);
    runup->addRow(boundaries, tr("Interface column"), interface_);
    runup->addRow(boundaries, tr("Y spacing / time step ratio"), patchRatio_);
    new DomainFormNote(runup, boundaries, tr("The western MacCormack patch uses coarser Y spacing. The eastern FV patch uses the input grid. Both use the same X spacing. Preflight checks the initial wave and wet offshore cells."));

    auto* initialWave = runup->addCategory(tr("Initial wave"));
    wave_ = new QCheckBox(tr("Add initial wave ellipse"));
    wave_->setObjectName(QStringLiteral("domainWaveEnabled"));
    runup->addSpanningRow(initialWave, wave_);
    waveX_ = numberEditor("domainWaveCenterX", -1e12, 1e12, 0, 12);
    waveY_ = numberEditor("domainWaveCenterY", -1e12, 1e12, 0, 12);
    waveA_ = numberEditor("domainWaveSemiAxisX", 1e-12, 1e12, 1, 12);
    waveB_ = numberEditor("domainWaveSemiAxisY", 1e-12, 1e12, 1, 12);
    waveAmplitude_ = numberEditor("domainWaveAmplitude", -1e12, 1e12, 0.1, 12);
    waveRotation_ = numberEditor("domainWaveRotation", -180, 180, 0, 12);
    runup->addRow(initialWave, tr("Wave centre X [m]"), waveX_);
    runup->addRow(initialWave, tr("Wave centre Y [m]"), waveY_);
    runup->addRow(initialWave, tr("Semi-axis X [m]"), waveA_);
    runup->addRow(initialWave, tr("Semi-axis Y [m]"), waveB_);
    runup->addRow(initialWave, tr("Amplitude [m]"), waveAmplitude_);
    runup->addRow(initialWave, tr("Rotation [degrees]"), waveRotation_);

    auto* scenario = runup->addCategory(tr("Scenario"));
    license_ = new QLineEdit(QStringLiteral("user-provided"));
    license_->setObjectName(QStringLiteral("domainSourceLicense"));
    version_ = new QLineEdit(QStringLiteral("1"));
    version_->setObjectName(QStringLiteral("domainSourceVersion"));
    runup->addRow(scenario, tr("Input licence"), license_);
    runup->addRow(scenario, tr("Input version"), version_);
    scenarioValidation_ = new DomainFormNote(runup, scenario);
    scenarioValidation_->setObjectName(QStringLiteral("domainScenarioValidation"));
    scenarioValidation_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    save_ = new QPushButton(tr("Save and open run scenario…"));
    save_->setObjectName(QStringLiteral("domainSaveScenarioButton"));
    runup->addSpanningRow(scenario, save_);
    tabs_->addTab(runup, tr("Runup"));

    auto* geometry = new QWidget;
    auto* geometryLayout = new QVBoxLayout(geometry);
    geometrySummary_ = new QLabel(tr("No prepared domain loaded."));
    geometrySummary_->setObjectName(QStringLiteral("domainGeometrySummary"));
    geometrySummary_->setWordWrap(true);
    geometrySummary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    geometryLayout->addWidget(geometrySummary_);
    inspector_ = new PreparedDomainInspector;
    geometryLayout->addWidget(inspector_);
    auto* displayOptions = new QHBoxLayout;
    auto* showMesh = new QCheckBox(tr("Show triangular mesh"));
    showMesh->setObjectName(QStringLiteral("domainPreviewMeshVisible"));
    showMesh->setChecked(true);
    auto* showHierarchy = new QCheckBox(tr("Show nested regions"));
    showHierarchy->setObjectName(QStringLiteral("domainPreviewHierarchyVisible"));
    showHierarchy->setChecked(true);
    displayOptions->addWidget(showMesh);
    displayOptions->addWidget(showHierarchy);
    displayOptions->addStretch();
    geometryLayout->addLayout(displayOptions);
    preview_ = new DomainGeometryPreview;
    preview_->setMeshVisible(true);
    preview_->setHierarchyVisible(true);
    geometryLayout->addWidget(preview_, 1);
    addScrollTab(tabs_, geometry, tr("Geometry and quality"));
    connect(inspector_, &PreparedDomainInspector::selectedLevelChanged, this, [this](const QString& id) { preview_->setSelectedLevel(id); });
    connect(inspector_, &PreparedDomainInspector::reportChanged, this, [this] { preparationQuality_->setText(inspector_->reportText()); });
    connect(showMesh, &QCheckBox::toggled, this, [this](bool enabled) { preview_->setMeshVisible(enabled); });
    connect(showHierarchy, &QCheckBox::toggled, this, [this](bool enabled) { preview_->setHierarchyVisible(enabled); });
    connect(inspect_, &QPushButton::clicked, this, [this] {
        QString error;
        if (!inspectSource(&error)) status_->setText(error);
    });

    auto* actions = new QGridLayout;
    open_ = new QPushButton(tr("Open prepared domain…"));
    open_->setObjectName(QStringLiteral("domainOpenButton"));
    showGrid_ = new QPushButton(tr("Show grid"));
    showGrid_->setObjectName(QStringLiteral("domainShowGridButton"));
    cancel_ = new QPushButton(tr("Cancel"));
    cancel_->setObjectName(QStringLiteral("domainCancelButton"));
    verifySavedDomain_ = new QPushButton(tr("Verify saved domain"));
    verifySavedDomain_->setObjectName(QStringLiteral("domainVerifySavedButton"));
    actions->addWidget(open_, 0, 0, 1, 2);
    actions->addWidget(showGrid_, 1, 0);
    actions->addWidget(cancel_, 1, 1);
    actions->addWidget(verifySavedDomain_, 2, 0, 1, 2);
    layout->addLayout(actions);
    auto* draftActions = new QHBoxLayout;
    draftStatus_ = new QLabel;
    draftStatus_->setObjectName(QStringLiteral("domainDraftStatus"));
    draftStatus_->setWordWrap(true);
    reloadDraft_ = new QPushButton(tr("Reload shared draft"));
    reloadDraft_->setObjectName(QStringLiteral("domainReloadDraftButton"));
    draftActions->addWidget(draftStatus_, 1);
    draftActions->addWidget(reloadDraft_);
    layout->addLayout(draftActions);
    status_ = new QLabel(tr("Choose an elevation grid and declare its coordinate systems."));
    status_->setObjectName(QStringLiteral("domainBuilderStatus"));
    status_->setWordWrap(true);
    layout->addWidget(status_);

    timeout_ = new QTimer(this);
    timeout_->setSingleShot(true);
    connect(timeout_, &QTimer::timeout, this, [this] {
        timedOut_ = true;
        cancelWork();
    });
    connect(crop_, &QCheckBox::toggled, this, &DomainBuilderWidget::setCropEditorsEnabled);
    connect(crop_, &QCheckBox::toggled, this, &DomainBuilderWidget::refreshRootGeometry);
    connect(input_, &QLineEdit::editingFinished, this, &DomainBuilderWidget::refreshRootGeometry);
    for (auto* edit : {rows_, columns_, refinement_})
        connect(edit, qOverload<int>(&QSpinBox::valueChanged), this, &DomainBuilderWidget::refreshRootGeometry);
    connect(hierarchy_, &DomainHierarchyEditor::definitionChanged, this, [this] {
        if (!updatingDefinition_ && hierarchy_->hasPreparationFeatures()) definitionEnabled_->setChecked(true);
    });
    connect(prepare_, &QPushButton::clicked, this, &DomainBuilderWidget::startPreparation);
    connect(cancel_, &QPushButton::clicked, this, &DomainBuilderWidget::cancelWork);
    connect(browseInput, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Input elevations"), input_->text(),
            tr("Raster data (*.asc *.grd *.z *.h5 *.hdf5);;ESRI ASCII grid (*.asc *.grd);;Z matrix (*.z);;Numerical HDF5 raster (*.h5 *.hdf5);;All files (*)"));
        if (!path.isEmpty()) setInputPath(WithoutUserLinks(path));
    });
    connect(browseOutput, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Parent folder for new domain"), output_->text());
        if (!path.isEmpty()) {
            output_->setText(QDir(path).filePath(QStringLiteral("prepared-domain")));
            draftEdited(true);
        }
    });
    connect(open_, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Open prepared domain"), {},
            tr("Prepared domain manifest (prepared-domain.json);;JSON files (*.json)"));
        if (path.isEmpty()) return;
        QString error;
        if (!openPreparedDomain(path, &error)) status_->setText(error);
    });
    connect(showGrid_, &QPushButton::clicked, this, [this] {
        if (domain_ && !busy_) emit gridOpenRequested(domain_->gridPath);
    });
    connect(save_, &QPushButton::clicked, this, [this] {
        if (busy_ || !domain_) return;
        const QPointer<DomainBuilderWidget> self(this);
        const QString suggested = QFileInfo(domain_->manifestPath).dir().filePath(QStringLiteral("runup.json"));
        const QString path = QFileDialog::getSaveFileName(this, tr("Save canonical run scenario"), suggested,
            tr("RunConfig JSON (*.json)"));
        if (!self || path.isEmpty()) return;
        QString error;
        if (!saveRunupScenario(path, &error) && self) status_->setText(error);
    });
    connect(solver_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { refreshProfile(); });
    connect(patch_, &QCheckBox::toggled, this, [this] { refreshProfile(); });
    connect(wave_, &QCheckBox::toggled, this, [this] { refreshProfile(); });
    connect(dynamicAdaptation_, &QCheckBox::toggled, this, [this] { refreshProfile(); });
    for (auto* editor : {interface_, patchRatio_})
        connect(editor, qOverload<int>(&QSpinBox::valueChanged), this, [this] { refreshPreview(); });
    for (auto* editor : {stillWater_, waveX_, waveY_, waveA_, waveB_, waveAmplitude_, waveRotation_})
        connect(editor, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this] { refreshPreview(); });
    scenarioValidationTimer_ = new QTimer(this);
    scenarioValidationTimer_->setSingleShot(true);
    scenarioValidationTimer_->setInterval(150);
    connect(scenarioValidationTimer_, &QTimer::timeout, this, &DomainBuilderWidget::refreshScenarioValidation);
    for (auto* editor : {stillWater_, step_, maxCfl_, dryDepth_, refineThreshold_, coarsenThreshold_,
                         waveX_, waveY_, waveA_, waveB_, waveAmplitude_, waveRotation_})
        connect(editor, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &DomainBuilderWidget::scheduleScenarioValidation);
    for (auto* editor : {steps_, interface_, patchRatio_, adaptationInterval_, adaptationLevels_, adaptationElements_})
        connect(editor, qOverload<int>(&QSpinBox::valueChanged), this, &DomainBuilderWidget::scheduleScenarioValidation);
    for (auto* editor : {solver_, timeStepping_, boundary_})
        connect(editor, qOverload<int>(&QComboBox::currentIndexChanged), this, &DomainBuilderWidget::scheduleScenarioValidation);
    for (auto* editor : {patch_, wave_, dynamicAdaptation_, refineWetFront_})
        connect(editor, &QCheckBox::toggled, this, &DomainBuilderWidget::scheduleScenarioValidation);
    for (auto* editor : {license_, version_})
        connect(editor, &QLineEdit::textChanged, this, &DomainBuilderWidget::scheduleScenarioValidation);
    connect(reloadDraft_, &QPushButton::clicked, this, &DomainBuilderWidget::restoreProjectDraft);
    connect(verifySavedDomain_, &QPushButton::clicked, this, [this] {
        QString error;
        if (!commitPendingDraft(&error)) { status_->setText(error); return; }
        preserveAdmissionDraft_ = true;
        if (!openPreparedDomain(preparedManifestPath_, &error)) {
            preserveAdmissionDraft_ = false;
            status_->setText(error);
        }
    });
    for (auto* editor : {input_, output_, crs_, datum_, license_, version_}) {
        connect(editor, &QLineEdit::textChanged, this, [this] { draftEdited(false); });
        connect(editor, &QLineEdit::editingFinished, this, [this] { draftEdited(true); });
    }
    for (auto* editor : {column_, row_, columns_, rows_, refinement_, steps_, interface_, patchRatio_,
                         adaptationInterval_, adaptationLevels_, adaptationElements_}) {
        connect(editor, qOverload<int>(&QSpinBox::valueChanged), this, [this] { draftEdited(false); });
        connect(editor, &QSpinBox::editingFinished, this, [this] { draftEdited(true); });
    }
    for (auto* editor : {dryDepth_, refineThreshold_, coarsenThreshold_, stillWater_, step_, maxCfl_,
                         waveX_, waveY_, waveA_, waveB_, waveAmplitude_, waveRotation_}) {
        connect(editor, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this] { draftEdited(false); });
        connect(editor, &QDoubleSpinBox::editingFinished, this, [this] { draftEdited(true); });
    }
    for (auto* editor : {crop_, mesh_, definitionEnabled_, dynamicAdaptation_, refineWetFront_, patch_, wave_})
        connect(editor, &QCheckBox::toggled, this, [this] { draftEdited(true); });
    for (auto* editor : {solver_, timeStepping_, boundary_})
        connect(editor, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { draftEdited(true); });
    connect(hierarchy_, &DomainHierarchyEditor::definitionChanged, this, [this] {
        draftEdited(!hierarchy_->hasPendingEdits());
    });
    connect(sourceVertical_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { rasterImportEdited(true); });
    for (auto* check : {sourceRegistration_, sourceNoData_})
        connect(check, &QCheckBox::toggled, this, [this] { refreshRasterControls(); rasterImportEdited(true); });
    for (auto* edit : {sourceX_, sourceY_, sourceCell_, sourceNoDataValue_}) {
        connect(edit, &QLineEdit::textChanged, this, [this] { rasterImportEdited(false); });
        connect(edit, &QLineEdit::editingFinished, this, [this] { rasterImportEdited(true); });
    }
    connect(sourcePreview_, &QPushButton::clicked, this, [this] {
        QString error;
        RasterImportOptions options;
        if (!commitPendingDraft(&error) || !rasterImportOptions(options, &error)) { status_->setText(error); return; }
        if (!QFileInfo(input_->text().trimmed()).isFile()) { status_->setText(tr("Choose an existing source raster.")); return; }
        emit sourcePreviewRequested(input_->text().trimmed(), options);
    });
    for (auto* spin : findChildren<QAbstractSpinBox*>())
        if (auto* edit = spin->findChild<QLineEdit*>())
            connect(edit, &QLineEdit::textEdited, this, [this] { draftEdited(false); });
    setBusy(false);
    refreshRasterControls();
    refreshProfile();
    initialDraftState_ = draftState();
    baselineDraftState_ = initialDraftState_;
    refreshDraftStatus();
    refreshInspection();
}

DomainBuilderWidget::~DomainBuilderWidget()
{
    ++epoch_;
    if (cancellation_) cancellation_->store(true);
    if (preparation_) {
        disconnect(preparation_, nullptr, this, nullptr);
        preparation_->cancel();
        if (preparationOwner_ && preparationOwner_->owns(preparation_)) preparationOwner_->releaseAfterExit(preparation_);
        else preparation_->wait(); // standalone safety fallback
    }
    load_.waitForFinished();
    if (inspectionTask_) {
        inspectionTask_->disconnect(this); inspectionTask_->cancel();
        if (inspectionOwner_ && inspectionOwner_->owns(inspectionTask_)) inspectionOwner_->releaseAfterExit(inspectionTask_);
        else { inspectionTask_->wait(); inspectionTask_->deleteLater(); }
    }
}

QJsonObject DomainBuilderWidget::draftState() const
{
    const auto integer=[this](QSpinBox* edit) {
        if(!sharedAuthoringCommit_ || !edit->hasAcceptableInput())return edit->value();
        bool ok=false;const int value=edit->locale().toInt(edit->cleanText(),&ok);
        return ok?value:edit->value();
    };
    const auto number=[this](QDoubleSpinBox* edit) {
        if(!sharedAuthoringCommit_ || !edit->hasAcceptableInput())return edit->value();
        bool ok=false;const double value=edit->locale().toDouble(edit->cleanText(),&ok);
        return ok && std::isfinite(value)?value:edit->value();
    };
    QJsonObject runup{{"solver_id", solver_->currentData().toString()},
        {"still_water_level", number(stillWater_)}, {"step_seconds", number(step_)},
        {"steps", integer(steps_)}, {"max_cfl", number(maxCfl_)},
        {"hierarchy_time_stepping", timeStepping_->currentData().toString()},
        {"dry_depth", number(dryDepth_)}, {"dynamic_adaptation", dynamicAdaptation_->isChecked()},
        {"adaptation_interval", integer(adaptationInterval_)}, {"maximum_refinement_levels", integer(adaptationLevels_)},
        {"maximum_elements", integer(adaptationElements_)}, {"refine_threshold", number(refineThreshold_)},
        {"coarsen_threshold", number(coarsenThreshold_)}, {"refine_wet_front", refineWetFront_->isChecked()},
        {"boundary_model", boundary_->currentData().toString()}, {"patch_enabled", patch_->isChecked()},
        {"interface_column", integer(interface_)}, {"patch_ratio", integer(patchRatio_)},
        {"source_license", license_->text()}, {"source_version", version_->text()},
        {"wave_enabled", wave_->isChecked()}, {"center_x", number(waveX_)}, {"center_y", number(waveY_)},
        {"semi_axis_x", number(waveA_)}, {"semi_axis_y", number(waveB_)},
        {"amplitude", number(waveAmplitude_)}, {"rotation_degrees", number(waveRotation_)}};
    // Spin boxes render a bounded decimal representation. Preserve every
    // admitted JSON number until that particular control changes, so editing
    // provenance cannot round a high-precision saved physical parameter.
    for (auto it = restoredNumbers_.constBegin(); it != restoredNumbers_.constEnd(); ++it)
        if (it.value().isDouble() && runup.value(it.key()) == restoredDisplayNumbers_.value(it.key()))
            runup.insert(it.key(), it.value());
    QJsonObject state{{"schema_version", 1}, {"source_path", input_->text()}, {"output_directory", output_->text()},
        {"horizontal_crs", crs_->text()}, {"vertical_datum", datum_->text()},
        {"crop_enabled", crop_->isChecked()}, {"crop_row", integer(row_)}, {"crop_column", integer(column_)},
        {"crop_rows", integer(rows_)}, {"crop_columns", integer(columns_)},
        {"refinement_ratio", integer(refinement_)}, {"build_mesh", mesh_->isChecked()},
        {"definition_enabled", definitionEnabled_->isChecked()}, {"definition", hierarchy_->definition()},
        {"prepared_manifest_path", preparedManifestPath_}, {"runup", runup}};
    if (rasterImportPresent_) {
        auto options = restoredRasterImport_;
        rasterImportOptions(options);
        state.insert("raster_import", options.toJson());
    }
    return state;
}

bool DomainBuilderWidget::rasterImportOptions(RasterImportOptions& output, QString* error) const
{
    if (error) error->clear();
    RasterImportOptions options;
    options.verticalConvention = sourceVertical_->currentData().toString();
    options.registrationEnabled = sourceRegistration_->isChecked();
    options.noDataEnabled = sourceNoData_->isChecked();
    for (const auto& field : {std::pair<QLineEdit*, double*>{sourceX_, &options.xllCorner},
             {sourceY_, &options.yllCorner}, {sourceCell_, &options.cellSize}, {sourceNoDataValue_, &options.noDataValue}}) {
        bool valid = false;
        const double value = field.first->text().trimmed().toDouble(&valid);
        if (!valid || !std::isfinite(value))
            return fail(error, tr("Complete the finite numeric source field %1.").arg(field.first->objectName()));
        *field.second = value;
    }
    if (!options.validate(error)) return false;
    output = options;
    return true;
}

void DomainBuilderWidget::refreshRasterControls()
{
    for (auto* edit : {sourceX_, sourceY_, sourceCell_}) edit->setEnabled(sourceRegistration_->isChecked());
    sourceNoDataValue_->setEnabled(sourceNoData_->isChecked());
}

void DomainBuilderWidget::rasterImportEdited(const bool commit)
{
    if (restoringDraft_ || publishingDraft_) return;
    rasterImportPresent_ = true;
    refreshRootGeometry();
    draftEdited(commit);
}

bool DomainBuilderWidget::hasPendingDraft() const
{
    RasterImportOptions options;
    if (!rasterImportOptions(options)) return true;
    for (auto* spin : findChildren<QAbstractSpinBox*>())
        if (!spin->hasAcceptableInput()) return true;
    if(sharedAuthoringCommit_) {
        QJsonObject pending;
        if(!hierarchy_->pendingDefinition(pending,nullptr) || pending!=hierarchy_->definition())return true;
    }
    return hierarchy_->hasPendingEdits() || draftState() != baselineDraftState_;
}

bool DomainBuilderWidget::applyDraftState(const QJsonObject& value, QString* error)
{
    if (error) error->clear();
    if (!ModelDraft::validateDomainPreparation(value, error)) return false;
    const auto state = value.isEmpty() ? initialDraftState_ : value;
    if (state.isEmpty()) return fail(error, tr("The domain editor has not finished initialization."));
    const QScopedValueRollback<bool> restoring(restoringDraft_, true);
    std::vector<std::unique_ptr<QSignalBlocker>> blockers;
    for (QObject* object : QList<QObject*>{input_, output_, crs_, datum_, sourceVertical_, sourceRegistration_,
            sourceX_, sourceY_, sourceCell_, sourceNoData_, sourceNoDataValue_, crop_, column_, row_, columns_, rows_,
            refinement_, mesh_, definitionEnabled_, hierarchy_, solver_, timeStepping_, dryDepth_,
            dynamicAdaptation_, adaptationInterval_, adaptationLevels_, adaptationElements_, refineThreshold_,
            coarsenThreshold_, refineWetFront_, stillWater_, step_, steps_, maxCfl_, boundary_, patch_,
            interface_, patchRatio_, wave_, waveX_, waveY_, waveA_, waveB_, waveAmplitude_, waveRotation_,
            license_, version_})
        blockers.push_back(std::make_unique<QSignalBlocker>(object));

    // Authoring admission does not require the external terrain to exist. The
    // definition is validated independently before controls are changed.
    const auto definition = state.value("definition").toObject();
    hierarchy_->setRootGrid(0, 0);
    if (!hierarchy_->setDefinition(definition, error)) return false;
    restoredNumbers_ = {};
    restoredDisplayNumbers_ = {};
    input_->setText(state.value("source_path").toString());
    output_->setText(state.value("output_directory").toString());
    crs_->setText(state.value("horizontal_crs").toString());
    datum_->setText(state.value("vertical_datum").toString());
    RasterImportOptions rasterImport;
    if (state.contains("raster_import"))
        RasterImportOptions::fromJson(state.value("raster_import").toObject(), rasterImport);
    rasterImportPresent_ = state.contains("raster_import");
    restoredRasterImport_ = rasterImport;
    sourceVertical_->setCurrentIndex(sourceVertical_->findData(rasterImport.verticalConvention));
    sourceRegistration_->setChecked(rasterImport.registrationEnabled);
    sourceX_->setText(QString::number(rasterImport.xllCorner, 'g', 17));
    sourceY_->setText(QString::number(rasterImport.yllCorner, 'g', 17));
    sourceCell_->setText(QString::number(rasterImport.cellSize, 'g', 17));
    sourceNoData_->setChecked(rasterImport.noDataEnabled);
    sourceNoDataValue_->setText(QString::number(rasterImport.noDataValue, 'g', 17));
    refreshRasterControls();
    crop_->setChecked(state.value("crop_enabled").toBool());
    row_->setValue(state.value("crop_row").toInt());
    column_->setValue(state.value("crop_column").toInt());
    rows_->setValue(state.value("crop_rows").toInt());
    columns_->setValue(state.value("crop_columns").toInt());
    refinement_->setValue(state.value("refinement_ratio").toInt());
    mesh_->setChecked(state.value("build_mesh").toBool());
    definitionEnabled_->setChecked(state.value("definition_enabled").toBool());
    const auto runup = state.value("runup").toObject();
    solver_->setCurrentIndex(solver_->findData(runup.value("solver_id").toString()));
    stillWater_->setValue(runup.value("still_water_level").toDouble());
    step_->setValue(runup.value("step_seconds").toDouble());
    steps_->setValue(runup.value("steps").toInt());
    maxCfl_->setMaximum(0.45);
    maxCfl_->setValue(runup.value("max_cfl").toDouble());
    timeStepping_->setCurrentIndex(timeStepping_->findData(runup.value("hierarchy_time_stepping").toString()));
    dryDepth_->setValue(runup.value("dry_depth").toDouble());
    dynamicAdaptation_->setChecked(runup.value("dynamic_adaptation").toBool());
    adaptationInterval_->setValue(runup.value("adaptation_interval").toInt());
    adaptationLevels_->setValue(runup.value("maximum_refinement_levels").toInt());
    adaptationElements_->setValue(runup.value("maximum_elements").toInt());
    refineThreshold_->setValue(runup.value("refine_threshold").toDouble());
    coarsenThreshold_->setValue(runup.value("coarsen_threshold").toDouble());
    refineWetFront_->setChecked(runup.value("refine_wet_front").toBool());
    boundary_->setCurrentIndex(boundary_->findData(runup.value("boundary_model").toString()));
    patch_->setChecked(runup.value("patch_enabled").toBool());
    interface_->setMaximum(std::numeric_limits<int>::max());
    interface_->setValue(runup.value("interface_column").toInt());
    patchRatio_->setValue(runup.value("patch_ratio").toInt());
    license_->setText(runup.value("source_license").toString());
    version_->setText(runup.value("source_version").toString());
    wave_->setChecked(runup.value("wave_enabled").toBool());
    waveX_->setValue(runup.value("center_x").toDouble());
    waveY_->setValue(runup.value("center_y").toDouble());
    waveA_->setValue(runup.value("semi_axis_x").toDouble());
    waveB_->setValue(runup.value("semi_axis_y").toDouble());
    waveAmplitude_->setValue(runup.value("amplitude").toDouble());
    waveRotation_->setValue(runup.value("rotation_degrees").toDouble());
    restoredDisplayNumbers_ = draftState().value("runup").toObject();
    restoredNumbers_ = runup;
    preparedManifestPath_ = state.value("prepared_manifest_path").toString();
    if (domain_ && (domain_->manifestPath != preparedManifestPath_ ||
        admittedGeometryState_ != geometryDraft(draftState()))) {
        domain_.reset();
        admittedGeometryState_ = {};
        preview_->setDomain(nullptr);
        geometrySummary_->setText(tr("The saved authoring draft needs explicit prepared-domain verification."));
    }
    setCropEditorsEnabled(crop_->isChecked());
    refreshRootGeometry();
    refreshProfile();
    setBusy(false);
    refreshInspection();
    return true;
}

bool DomainBuilderWidget::setDraftState(const QJsonObject& value, QString* error)
{
    if (busy_) return fail(error, tr("Wait for the current domain operation to finish."));
    if (!applyDraftState(value, error)) return false;
    noteAuthoringEdit();
    refreshDraftStatus();
    emit pendingDraftChanged(hasPendingDraft());
    return true;
}

void DomainBuilderWidget::setProject(Project* project)
{
    if (project_ == project) return;
    if (project_) disconnect(project_, nullptr, this, nullptr);
    project_ = project;
    if (project_) connect(project_, &Project::modelDraftChanged, this, &DomainBuilderWidget::sharedDraftChanged);
    restoreProjectDraft();
}

void DomainBuilderWidget::restoreProjectDraft()
{
    if (busy_) { pendingProjectRefresh_ = true; cancelWork(); return; }
    const auto state = project_ ? project_->modelDraft().domainPreparation : QJsonObject{};
    auto displayedState = state;
    if (state.isEmpty() && project_ && !project_->bathymetryPath().isEmpty()) {
        displayedState = initialDraftState_;
        displayedState.insert("source_path", project_->bathymetryPath());
        const QFileInfo input(project_->bathymetryPath());
        displayedState.insert("output_directory", input.dir().filePath(input.completeBaseName() + QStringLiteral("-prepared")));
    }
    QString error;
    if (!applyDraftState(displayedState, &error)) {
        draftStatus_->setText(tr("Shared domain draft could not be restored: %1").arg(error));
        return;
    }
    publishedDomainState_ = state;
    baselineDraftState_ = draftState();
    pendingProjectRefresh_ = false;
    refreshDraftStatus();
    emit pendingDraftChanged(false);
}

void DomainBuilderWidget::discardPendingDraft()
{
    restoreProjectDraft();
}

void DomainBuilderWidget::sharedDraftChanged()
{
    if (!project_ || publishingDraft_ || restoringDraft_) return;
    if (project_->modelDraft().domainPreparation == publishedDomainState_) return;
    if (busy_) { pendingProjectRefresh_ = true; cancelWork(); return; }
    if (hasPendingDraft()) {
        draftStatus_->setText(tr("Another window changed the shared domain draft. Commit is blocked; reload the shared draft to discard this local edit."));
        reloadDraft_->setEnabled(true);
        emit pendingDraftChanged(true);
        return;
    }
    restoreProjectDraft();
}

bool DomainBuilderWidget::captureDomainState(QJsonObject& output,QString* error) const
{
    if(error)error->clear();
    if(busy_)return fail(error,tr("Wait for the current domain operation before saving its draft."));
    RasterImportOptions rasterImport;
    if (!rasterImportOptions(rasterImport, error)) return false;
    for (auto* spin : findChildren<QAbstractSpinBox*>())
        if (!spin->hasAcceptableInput())
            return fail(error, tr("Complete the numeric field %1 before saving the domain draft.").arg(spin->objectName()));
    QJsonObject definition;
    if (!hierarchy_->pendingDefinition(definition,error)) return false;
    auto state = draftState();
    state.insert("definition",definition);
    if(sharedAuthoringCommit_ && state.value("definition_enabled").toBool()) {
        qint64 rootRows=0,rootColumns=0;
        if(state.value("crop_enabled").toBool()) {
            rootRows=state.value("crop_rows").toInteger();rootColumns=state.value("crop_columns").toInteger();
        } else if(project_) {
            for(const auto& asset:project_->document().scenarioAssets())
                if(asset.sourcePath==state.value("source_path").toString() && asset.binding.terrain) {
                    rootRows=asset.binding.terrain->metadata.rows;rootColumns=asset.binding.terrain->metadata.columns;break;
                }
        }
        if(rootRows==0 && sourceInspectionKey_.value("path").toString()==state.value("source_path").toString() &&
           sourceInspectionKey_.value("raster_import")==rasterImport.toJson()) {
            rootRows=sourceInspection_.value("rows").toInteger();rootColumns=sourceInspection_.value("columns").toInteger();
        }
        const qint64 ratio=state.value("refinement_ratio").toInteger(1);
        rootRows*=ratio;rootColumns*=ratio;
        if(rootRows<0 || rootColumns<0 || rootRows>std::numeric_limits<int>::max() || rootColumns>std::numeric_limits<int>::max())
            return fail(error,tr("The authored hierarchy root dimensions exceed their integer range."));
        if(!DomainPreparationSpec::validateDefinition(definition,static_cast<int>(rootRows),static_cast<int>(rootColumns),error))return false;
    }
    // A locator admitted for the previous authoring geometry must not become
    // a verification shortcut for an edited ROI, hierarchy or coordinate
    // declaration. This applies after reopening a project as well, when no
    // in-memory domain has been admitted yet.
    if (!preparedManifestPath_.isEmpty() &&
        preparedManifestPath_ == baselineDraftState_.value("prepared_manifest_path").toString() &&
        geometryDraft(state) != geometryDraft(baselineDraftState_) &&
        (!domain_ || admittedGeometryState_ != geometryDraft(state)))
        state.insert("prepared_manifest_path", QString());
    if (!ModelDraft::validateDomainPreparation(state, error)) return false;
    output=state; return true;
}

bool DomainBuilderWidget::commitPendingDraft(QString* error)
{
    if (error) error->clear();
    if (restoringDraft_ || publishingDraft_) return true;
    if(sharedAuthoringCommit_)return sharedAuthoringCommit_(error);
    if (!hasPendingDraft()) return true;
    if (busy_) return fail(error, tr("Wait for the current domain operation before saving its draft."));
    RasterImportOptions rasterImport;
    if (!rasterImportOptions(rasterImport, error)) return false;
    for (auto* spin : findChildren<QAbstractSpinBox*>())
        if (!spin->hasAcceptableInput())
            return fail(error, tr("Complete the numeric field %1 before saving the domain draft.").arg(spin->objectName()));
    const QScopedValueRollback<bool> publishing(publishingDraft_, true);
    if (project_ && project_->modelDraft().domainPreparation != publishedDomainState_ &&
        project_->modelDraft().domainPreparation != draftState())
        return fail(error, tr("Another window changed the domain draft. Reload it before committing these local edits."));
    if (!hierarchy_->commitPendingEdits(error)) return false;
    auto state = draftState();
    // A locator admitted for the previous authoring geometry must not become
    // a verification shortcut for an edited ROI, hierarchy or coordinate
    // declaration. This applies after reopening a project as well, when no
    // in-memory domain has been admitted yet.
    if (!preparedManifestPath_.isEmpty() &&
        preparedManifestPath_ == baselineDraftState_.value("prepared_manifest_path").toString() &&
        geometryDraft(state) != geometryDraft(baselineDraftState_) &&
        (!domain_ || admittedGeometryState_ != geometryDraft(state)))
        state.insert("prepared_manifest_path", QString());
    if (!ModelDraft::validateDomainPreparation(state, error)) return false;
    if (project_) {
        auto draft = project_->modelDraft();
        draft.domainPreparation = state;
        if (!project_->setModelDraft(draft, error)) return false;
    }
    preparedManifestPath_ = state.value("prepared_manifest_path").toString();
    if (domain_ && admittedGeometryState_ != geometryDraft(state)) {
        domain_.reset();
        admittedGeometryState_ = {};
        preview_->setDomain(nullptr);
        geometrySummary_->setText(tr("Domain preparation settings changed. Prepare or verify the matching domain before saving a scenario."));
        setBusy(false);
    }
    publishedDomainState_ = state;
    baselineDraftState_ = state;
    refreshDraftStatus();
    refreshInspection();
    emit pendingDraftChanged(false);
    return true;
}

void DomainBuilderWidget::draftEdited(const bool commit)
{
    if (restoringDraft_ || publishingDraft_) return;
    noteAuthoringEdit();
    refreshDraftStatus();
    refreshInspection();
    emit pendingDraftChanged(hasPendingDraft());
    if (!commit || !project_ || sharedAuthoringCommit_) return;
    QString error;
    if (!commitPendingDraft(&error)) draftStatus_->setText(error);
}

void DomainBuilderWidget::refreshDraftStatus()
{
    reloadDraft_->setEnabled(project_ && !busy_ && hasPendingDraft());
    verifySavedDomain_->setEnabled(!busy_ && !preparedManifestPath_.isEmpty());
    draftStatus_->setText(!project_ ? tr("Domain settings are local to this editor.")
        : hasPendingDraft() ? tr("Domain edits are pending. Apply the field or save the project to commit them.")
        : tr("Domain draft belongs to the shared project. Undo/Redo restores its settings."));
}

void DomainBuilderWidget::setApplicationOwnedOutput(const bool enabled)
{
    if (applicationOwnedOutput_ == enabled) return;
    applicationOwnedOutput_ = enabled;
    scheduleScenarioValidation();
}

void DomainBuilderWidget::setToolPath(const QString& path) { Q_UNUSED(path) }

void DomainBuilderWidget::setInputPath(const QString& path)
{
    if (busy_) return;
    input_->setText(path);
    if (output_->text().isEmpty() && !path.isEmpty())
        output_->setText(QFileInfo(path).dir().filePath(QFileInfo(path).completeBaseName() + QStringLiteral("-prepared")));
    refreshRootGeometry();
    draftEdited(true);
}

void DomainBuilderWidget::showHierarchyPage()
{
    tabs_->setCurrentWidget(hierarchyPage_);
}

void DomainBuilderWidget::setCropEditorsEnabled(bool enabled)
{
    for (auto* editor : {column_, row_, columns_, rows_}) editor->setEnabled(enabled);
}

void DomainBuilderWidget::refreshRootGeometry()
{
    if (!hierarchy_ || busy_) return;
    qint64 rows = 0, columns = 0;
    if (domain_ && admittedGeometryState_ == geometryDraft(draftState())) {
        hierarchy_->setRootGrid(domain_->rows, domain_->columns);
        return;
    }
    if (crop_->isChecked()) { rows = rows_->value(); columns = columns_->value(); }
    else if (!sourceInspection_.isEmpty() && sourceInspectionKey_ == sourceInspectionKey() &&
             sourceInspection_.value("error").toString().isEmpty()) {
        rows = sourceInspection_.value("rows").toInteger();
        columns = sourceInspection_.value("columns").toInteger();
    }
    else if (!sharedAuthoringCommit_ && (input_->text().endsWith(QStringLiteral(".asc"), Qt::CaseInsensitive) ||
             input_->text().endsWith(QStringLiteral(".grd"), Qt::CaseInsensitive))) {
        QFile file(input_->text().trimmed());
        if (file.open(QIODevice::ReadOnly)) {
            const QString header = QString::fromLatin1(file.read(8192));
            const QRegularExpression rowPattern(QStringLiteral("(?:^|[\\r\\n])\\s*nrows\\s+(\\d+)"), QRegularExpression::CaseInsensitiveOption);
            const QRegularExpression columnPattern(QStringLiteral("(?:^|[\\r\\n])\\s*ncols\\s+(\\d+)"), QRegularExpression::CaseInsensitiveOption);
            rows = rowPattern.match(header).captured(1).toLongLong();
            columns = columnPattern.match(header).captured(1).toLongLong();
        }
    }
    const int ratio = refinement_->value();
    if (rows <= 0 || columns <= 0 || rows > 1000000 / ratio || columns > 1000000 / ratio) {
        hierarchy_->setRootGrid(0, 0);
        return;
    }
    hierarchy_->setRootGrid(static_cast<int>(rows * ratio), static_cast<int>(columns * ratio));
}

QJsonObject DomainBuilderWidget::preparationDefinition() const { return hierarchy_->definition(); }

bool DomainBuilderWidget::setPreparationDefinition(const QJsonObject& definition, QString* error)
{
    if (busy_) return fail(error, tr("Wait for the current preparation to finish."));
    {
        const QScopedValueRollback<bool> restoring(restoringDraft_, true);
        if (!hierarchy_->setDefinition(definition, error)) return false;
        definitionEnabled_->setChecked(true);
    }
    draftEdited(true);
    return true;
}

std::optional<LocalDomainPreparationOptions> DomainBuilderWidget::preparationOptions(QString* error) const
{
    if (error) error->clear();
    if (busy_) { fail(error, tr("A preparation is already running.")); return std::nullopt; }
    const QFileInfo input(input_->text().trimmed());
    const QFileInfo output(output_->text().trimmed());
    if (!LocalDomainPreparation::validatePaths(input_->text().trimmed(), output_->text().trimmed(), error)) return std::nullopt;
    if (!input.exists() || !input.isFile()) {
        fail(error, tr("Choose an existing ASC, Z or numerical HDF5 raster."));
        return std::nullopt;
    }
    if (output_->text().trimmed().isEmpty() || output.exists() || !output.dir().exists()) {
        fail(error, tr("Choose a new output folder inside an existing parent folder."));
        return std::nullopt;
    }
    if (crs_->text().trimmed().isEmpty() || datum_->text().trimmed().isEmpty()) {
        fail(error, tr("Declare the Cartesian horizontal CRS and vertical datum before preparation."));
        return std::nullopt;
    }
    for (auto* spin : findChildren<QAbstractSpinBox*>())
        if (!spin->hasAcceptableInput()) { fail(error, tr("Complete the numeric field %1.").arg(spin->objectName())); return std::nullopt; }
    LocalDomainPreparationOptions options;
    options.inputPath = input.absoluteFilePath();
    options.outputDirectory = output.absoluteFilePath();
    options.horizontalCrs = crs_->text().trimmed();
    options.verticalDatum = datum_->text().trimmed();
    if (!rasterImportOptions(options.rasterImport, error)) return std::nullopt;
    if (input.suffix().compare(QStringLiteral("z"), Qt::CaseInsensitive) == 0 && !options.rasterImport.registrationEnabled) {
        fail(error, tr("Z preparation requires explicit lower-left grid coordinates and cell size."));
        return std::nullopt;
    }
    options.cropEnabled = crop_->isChecked();
    options.cropColumn = column_->value(); options.cropRow = row_->value();
    options.cropColumns = columns_->value(); options.cropRows = rows_->value();
    options.refinementRatio = refinement_->value();
    options.mesh = mesh_->isChecked() || definitionEnabled_->isChecked();
    if (definitionEnabled_->isChecked()) {
        const auto validation = hierarchy_->validationError();
        if (!validation.isEmpty()) { fail(error, validation); return std::nullopt; }
        options.definition = hierarchy_->definition();
    }
    return options;
}

QStringList DomainBuilderWidget::preparationArguments(QString* error, const bool materializeDefinition) const
{
    const auto options = preparationOptions(error);
    if (!options) return {};
    const QFileInfo input(options->inputPath), output(options->outputDirectory);
    if ((input.suffix().compare(QStringLiteral("asc"), Qt::CaseInsensitive) != 0 &&
         input.suffix().compare(QStringLiteral("grd"), Qt::CaseInsensitive) != 0) ||
        options->rasterImport != RasterImportOptions{}) {
        fail(error, tr("Legacy preparation arguments describe default ASC input. Use the local Prepare domain workflow for other raster interpretations."));
        return {};
    }
    QStringList args{QStringLiteral("prepare-domain"), QStringLiteral("--input"), input.absoluteFilePath(),
        QStringLiteral("--output-dir"), output.absoluteFilePath(), QStringLiteral("--crs"), crs_->text().trimmed(),
        QStringLiteral("--vertical-datum"), datum_->text().trimmed(), QStringLiteral("--refinement"),
        QString::number(refinement_->value())};
    if (crop_->isChecked()) {
        args << QStringLiteral("--column") << QString::number(column_->value())
             << QStringLiteral("--row") << QString::number(row_->value())
             << QStringLiteral("--columns") << QString::number(columns_->value())
             << QStringLiteral("--rows") << QString::number(rows_->value());
    }
    if (mesh_->isChecked() || definitionEnabled_->isChecked()) args << QStringLiteral("--mesh");
    if (materializeDefinition) definitionFile_.reset();
    if (definitionEnabled_->isChecked()) {
        const QString validation = hierarchy_->validationError();
        if (!validation.isEmpty()) { fail(error, validation); return {}; }
        if (!materializeDefinition) return args;
        auto file = std::make_unique<QTemporaryFile>(output.dir().filePath(QStringLiteral(".nsktsh-domain-definition-XXXXXX.json")));
        const auto bytes = QJsonDocument(hierarchy_->definition()).toJson(QJsonDocument::Indented);
        if (!file->open() || file->write(bytes) != bytes.size() || !file->flush()) {
            fail(error, tr("Could not create the private preparation definition: %1").arg(file->errorString()));
            return {};
        }
        args << QStringLiteral("--definition") << file->fileName();
        file->close();
        definitionFile_ = std::move(file);
    }
    return args;
}

QJsonObject DomainBuilderWidget::sourceInspectionKey() const
{
    RasterImportOptions options;
    if (!rasterImportOptions(options)) return {};
    if(sharedAuthoringCommit_) {
        // This is a value-bound inspection snapshot key, never a fresh stat.
        return {{"path",input_->text().trimmed()}, {"authoring_revision",QString::number(project_?project_->authoringRevision():0)},
            {"raster_import",options.toJson()}, {"crop_enabled",crop_->isChecked()},
            {"crop_row",row_->value()}, {"crop_column",column_->value()},
            {"crop_rows",rows_->value()}, {"crop_columns",columns_->value()}};
    }
    const QFileInfo source(input_->text().trimmed());
    return {{"path", source.absoluteFilePath()}, {"size", static_cast<double>(source.size())},
        {"modified", source.lastModified().toMSecsSinceEpoch()}, {"raster_import", options.toJson()},
        {"crop_enabled", crop_->isChecked()}, {"crop_row", row_->value()}, {"crop_column", column_->value()},
        {"crop_rows", rows_->value()}, {"crop_columns", columns_->value()}};
}

QJsonObject DomainBuilderWidget::inspectionReport() const { return inspector_->report(); }

void DomainBuilderWidget::refreshInspection()
{
    if (!inspector_) return;
    const auto key = sourceInspectionKey();
    const bool matches = !key.isEmpty() && key == sourceInspectionKey_;
    inspector_->setSourceInspection(matches ? sourceInspection_ : QJsonObject{});
    const auto state = draftState();
    QString error;
    RasterImportOptions options;
    rasterImportOptions(options, &error);
    for (auto* spin : {column_, row_, columns_, rows_, refinement_})
        if (!spin->hasAcceptableInput()) { error = tr("Complete the numeric field %1.").arg(spin->objectName()); break; }
    if (error.isEmpty() && hierarchy_->hasPendingEdits())
        error = tr("The hierarchy form has unapplied edits. Apply the region to include it in this report.");
    if (error.isEmpty() && definitionEnabled_->isChecked()) error = hierarchy_->validationError();
    const bool verified = domain_ && error.isEmpty() && admittedGeometryState_ == geometryDraft(state);
    if (previewDomainShown_ != verified) {
        preview_->setDomain(verified ? &*domain_ : nullptr);
        previewDomainShown_ = verified;
    }
    inspector_->setDraftState(state, error);
    inspector_->setPreparedDomain(verified ? &*domain_ : nullptr);
}

bool DomainBuilderWidget::inspectSource(QString* error)
{
    if (error) error->clear();
    if (busy_) return fail(error, tr("Wait for the current domain operation to finish."));
    const auto group = project_ ? project_->ioRetirementGroup() : QSharedPointer<QtThreadRetirementGroup>{};
    if (!group || !group->isAdmissionOpen()) return fail(error, tr("Source inspection is unavailable while this workspace closes."));
    RasterImportOptions options;
    if (!rasterImportOptions(options, error)) return false;
    for (auto* spin : {column_, row_, columns_, rows_})
        if (!spin->hasAcceptableInput()) return fail(error, tr("Complete the crop rectangle before checking source quality."));
    const QString path = input_->text().trimmed();
    if (!QFileInfo(path).isFile()) return fail(error, tr("Choose an existing source raster to inspect."));
    ProjectMountLeaseSet lifetime;
    if (!ProjectMountStore::retainPaths({path}, lifetime, error)) return false;
    const auto key = sourceInspectionKey();
    const auto state = draftState();
    cancelled_ = timedOut_ = false;
    cancellation_ = std::make_shared<std::atomic_bool>(false);
    const auto cancellation = cancellation_;
    const quint64 epoch = ++epoch_;
    setBusy(true);
    status_->setText(tr("Checking source registration, terrain validity and selected crop…"));
    tabs_->setCurrentIndex(tabs_->count() - 1);
    auto operation = [path, options, state, cancellation, lifetime = std::move(lifetime)] {
        (void)lifetime;
        InspectionOutcome outcome;
        LoadControl control;
        control.cancelled = [cancellation] { return cancellation->load(); };
        NormalizedRaster source;
        QString error;
        if (!RasterSource::read(path, source, &error, options, control, {256ULL * 1024 * 1024, 16000000})) {
            outcome.report.insert("error", error);
            return outcome;
        }
        const bool cropped = state.value("crop_enabled").toBool();
        const int top = cropped ? state.value("crop_row").toInt() : 0;
        const int left = cropped ? state.value("crop_column").toInt() : 0;
        const int rows = cropped ? state.value("crop_rows").toInt() : source.rows;
        const int columns = cropped ? state.value("crop_columns").toInt() : source.columns;
        const bool bounds = top >= 0 && left >= 0 && rows > 0 && columns > 0 && top < source.rows && left < source.columns &&
            rows <= source.rows - top && columns <= source.columns - left;
        quint64 invalid = 0, selectedInvalid = 0;
        int firstRow = -1, firstColumn = -1;
        double low = std::numeric_limits<double>::infinity(), high = -low;
        for (int row = 0; row < source.rows; ++row) {
            if (control.isCancelled()) return InspectionOutcome{};
            for (int column = 0; column < source.columns; ++column) {
                const auto index = static_cast<std::size_t>(row) * source.columns + column;
                const bool valid = source.valid.at(index) != 0 && std::isfinite(source.elevations.at(index));
                if (!valid) ++invalid;
                if (!bounds || row < top || row - top >= rows || column < left || column - left >= columns) continue;
                if (!valid) {
                    ++selectedInvalid;
                    if (firstRow < 0) { firstRow = row; firstColumn = column; }
                } else { low = std::min(low, source.elevations.at(index)); high = std::max(high, source.elevations.at(index)); }
            }
        }
        outcome.report = {{"rows", source.rows}, {"columns", source.columns}, {"cell_size", source.cellSize},
            {"xll_corner", source.xllCorner}, {"yll_corner", source.yllCorner}, {"georeferenced", source.georeferenced},
            {"format", source.format}, {"vertical_convention", source.sourceConvention}, {"source_sha256", source.sourceSha256},
            {"invalid_cells", static_cast<qint64>(invalid)}, {"crop_in_bounds", bounds},
            {"selected_invalid_cells", static_cast<qint64>(selectedInvalid)}, {"first_invalid_row", firstRow}, {"first_invalid_column", firstColumn},
            {"minimum_elevation", std::isfinite(low) ? low : 0}, {"maximum_elevation", std::isfinite(high) ? high : 0}};
        return outcome;
    };
    auto* task = new InspectionTask(std::move(operation), cancellation);
    const QPointer<InspectionTask> observedTask(task);
    QString admissionError;
    if (!group->adoptBeforeStart(task, QtThreadRetirementGroup::Kind::DomainInspection,
            [observedTask] { if (observedTask) observedTask->cancel(); }, &admissionError)) {
        task->deleteLater(); finishWork(admissionError); return fail(error, admissionError);
    }
    inspectionTask_ = task; inspectionOwner_ = group;
    const QPointer<DomainBuilderWidget> observed(this);
    connect(task, &QThread::finished, this, [observed, task, epoch, cancellation, key, group] {
        group->afterNativeExit(task, [observed, task, epoch, cancellation, key, group] {
            if (!observed || observed->inspectionTask_ != task) return;
            const auto outcome = task->takeOutcome();
            observed->inspectionTask_.clear(); observed->inspectionOwner_.clear();
            if (epoch != observed->epoch_) return;
            observed->timeout_->stop();
            const bool current = !cancellation->load() && !observed->cancelled_ && !observed->pendingProjectRefresh_ &&
                key == observed->sourceInspectionKey();
            if (current) { observed->sourceInspectionKey_ = key; observed->sourceInspection_ = outcome.report; }
            const QString failure = outcome.report.value("error").toString();
            observed->finishWork(!current ? tr("Source inspection cancelled or superseded; its result was discarded.")
                : failure.isEmpty() ? tr("Source inspection finished. Review geometry, quality and budgets before preparation.")
                    : tr("Source inspection failed: %1").arg(failure));
            if (!observed || epoch != observed->epoch_) return;
            observed->refreshRootGeometry();
            if (!observed || epoch != observed->epoch_) return;
            observed->refreshInspection();
            if (observed && epoch == observed->epoch_) emit observed->inspectionFinished();
        });
    });
    if (!group->requestStart(task, &admissionError)) {
        group->releaseAfterExit(task); inspectionTask_.clear(); inspectionOwner_.clear();
        finishWork(admissionError); return fail(error, admissionError);
    }
    timeout_->start(PreparationTimeoutMs);
    return true;
}

void DomainBuilderWidget::startPreparation()
{
    if (busy_) return;
    const auto group = project_ ? project_->ioRetirementGroup() : QSharedPointer<QtThreadRetirementGroup>{};
    if (!group || !group->isAdmissionOpen()) { status_->setText(tr("Preparation is unavailable while this workspace closes.")); return; }
    QString error;
    if (!commitPendingDraft(&error)) { status_->setText(error); return; }
    auto options = preparationOptions(&error);
    if (!options) { status_->setText(error); return; }
    cancelled_ = timedOut_ = false;
    preserveAdmissionDraft_ = true;
    setBusy(true);
    status_->setText(tr("Preparing grid and geometry…"));
    const quint64 epoch = ++epoch_;
    auto* worker = new AsyncDomainPreparation(std::move(*options), nullptr);
    const QPointer<AsyncDomainPreparation> observedWorker(worker);
    if (!group->adoptBeforeStart(worker, QtThreadRetirementGroup::Kind::Preparation,
            [observedWorker] { if (observedWorker) observedWorker->cancel(); }, &error)) {
        worker->deleteLater(); finishWork(error); return;
    }
    preparationOwner_ = group;
    preparation_ = worker;
    connect(worker, &AsyncDomainPreparation::preparationProgress, this,
        [this, worker](const QString& phase, quint64, quint64) {
            if (preparation_ == worker && !cancelled_) status_->setText(phase);
        });
    const QPointer<DomainBuilderWidget> observed(this);
    connect(worker, &QThread::finished, this, [observed, worker, epoch, group] {
        group->afterNativeExit(worker, [observed, worker, epoch] {
            if (!observed || observed->preparation_ != worker) return;
            observed->preparation_.clear(); observed->preparationOwner_.clear();
            if (epoch != observed->epoch_) return;
            observed->timeout_->stop();
            if (observed->timedOut_) { observed->finishWork(tr("Preparation timed out. No domain was opened.")); return; }
            if (observed->cancelled_) { observed->finishWork(tr("Preparation cancelled. No domain was opened.")); return; }
            if (!worker->succeeded()) { observed->finishWork(tr("Preparation failed: %1").arg(worker->errorString())); return; }
            observed->startManifestLoad(worker->manifestPath());
        });
    });
    if (!group->requestStart(worker, &error)) {
        group->releaseAfterExit(worker); preparation_.clear(); preparationOwner_.clear(); finishWork(error); return;
    }
    timeout_->start(PreparationTimeoutMs);
}

bool DomainBuilderWidget::openPreparedDomain(const QString& path, QString* error)
{
    if (error) error->clear();
    if (busy_) return fail(error, tr("Wait for the current preparation or cancel it first."));
    if (!QFileInfo(path).isFile()) return fail(error, tr("Prepared-domain manifest does not exist."));
    if (!commitPendingDraft(error)) return false;
    cancelled_ = timedOut_ = false;
    setBusy(true);
    return startManifestLoad(QFileInfo(path).absoluteFilePath(), error);
}

bool DomainBuilderWidget::startManifestLoad(const QString& path, QString* error)
{
    ProjectMountLeaseSet sourceLifetime;
    QString leaseError;
    if (!ProjectMountStore::retainPaths({path}, sourceLifetime, &leaseError)) {
        finishWork(tr("Domain could not be opened: %1").arg(leaseError));
        return fail(error, leaseError);
    }
    status_->setText(tr("Verifying prepared grid, hashes and geometry…"));
    cancellation_ = std::make_shared<std::atomic_bool>(false);
    const auto cancellation = cancellation_;
    const quint64 epoch = ++epoch_;
    auto* watcher = new QFutureWatcher<LoadOutcome>(this);
    connect(watcher, &QFutureWatcher<LoadOutcome>::finished, this, [this, watcher, epoch, cancellation] {
        const LoadOutcome outcome = watcher->result();
        watcher->deleteLater();
        if (epoch != epoch_) return;
        if (cancellation->load() || cancelled_) { finishWork(tr("Domain loading cancelled.")); return; }
        if (!outcome.domain) { finishWork(tr("Domain could not be opened: %1").arg(outcome.error)); return; }
        if (pendingProjectRefresh_) { finishWork(tr("The shared domain draft changed; the previous admission was discarded.")); return; }
        {
        const QScopedValueRollback<bool> restoring(restoringDraft_, true);
        domain_ = outcome.domain;
        preparedManifestPath_ = domain_->manifestPath;
        preview_->setDomain(&*domain_);
        updatingDefinition_ = true;
        hierarchy_->setRootGrid(domain_->rows, domain_->columns);
        if (!preserveAdmissionDraft_ && domain_->schemaVersion >= 2) {
            QJsonArray levels;
            for (const auto& level : domain_->levels)
                levels.append(QJsonObject{{"id", level.id}, {"parent", level.parentId},
                    {"row", level.cropRow}, {"column", level.cropColumn}, {"rows", level.cropRows},
                    {"columns", level.cropColumns}, {"ratio", level.ratio}});
            const auto adaptation = domain_->adaptation.value("options").isObject()
                ? domain_->adaptation.value("options").toObject() : domain_->adaptation;
            hierarchy_->setDefinition(QJsonObject{{"schema_version", 1}, {"levels", levels}, {"adaptation", adaptation}});
            definitionEnabled_->setChecked(true);
        } else if (!preserveAdmissionDraft_) {
            auto definition = hierarchy_->definition();
            definition.insert("levels", QJsonArray{});
            auto adaptation = definition.value("adaptation").toObject();
            adaptation.insert("enabled", false);
            definition.insert("adaptation", adaptation);
            hierarchy_->setDefinition(definition);
            definitionEnabled_->setChecked(false);
        }
        updatingDefinition_ = false;
        if (!preserveAdmissionDraft_) {
        interface_->setMaximum(std::numeric_limits<int>::max());
        interface_->setValue(std::max(3, domain_->columns / 2));
        waveX_->setValue(domain_->xllCorner + domain_->columns * domain_->cellSize * 0.25);
        waveY_->setValue(domain_->yllCorner + domain_->rows * domain_->cellSize * 0.5);
        waveA_->setValue(domain_->columns * domain_->cellSize * 0.1);
        waveB_->setValue(domain_->rows * domain_->cellSize * 0.2);
        }
        admittedGeometryState_ = geometryDraft(draftState());
        refreshPreview();
        refreshProfile();
        tabs_->setCurrentIndex(tabs_->count() - 1);
        }
        setBusy(false);
        QString draftError;
        if (!commitPendingDraft(&draftError)) { finishWork(tr("Domain verified, but its draft could not be saved: %1").arg(draftError)); return; }
        finishWork(tr("Prepared domain verified. Configure the runup scenario or show the grid."));
    });
    load_ = QtConcurrent::run([path, cancellation, lifetime = std::move(sourceLifetime)] {
        (void)lifetime;
        LoadOutcome outcome;
        LoadControl control;
        control.cancelled = [cancellation] { return cancellation->load(); };
        outcome.domain = PreparedDomain::load(path, &outcome.error, control);
        return outcome;
    });
    watcher->setFuture(load_);
    return true;
}

void DomainBuilderWidget::cancelWork()
{
    if (!busy_) return;
    cancelled_ = true;
    if (cancellation_) cancellation_->store(true);
    cancel_->setEnabled(false);
    status_->setText(timedOut_ ? tr("Preparation timed out; stopping…") : tr("Cancelling…"));
    if (preparation_) preparation_->cancel();
}

void DomainBuilderWidget::setBusy(bool busy)
{
    busy_ = busy;
    preparationForm_->setEnabled(!busy);
    runupForm_->setEnabled(!busy);
    hierarchy_->setEnabled(!busy);
    definitionEnabled_->setEnabled(!busy);
    open_->setEnabled(!busy);
    showGrid_->setEnabled(!busy && domain_.has_value());
    cancel_->setEnabled(busy);
    refreshScenarioValidation();
    refreshDraftStatus();
    refreshInspection();
}

void DomainBuilderWidget::scheduleScenarioValidation()
{
    // Invalidate the previous admission immediately; a pending check must not
    // leave Save enabled for settings that have just changed. Debounce the
    // in-memory terrain scans while the operator is editing numeric values.
    save_->setEnabled(false);
    if (busy_ || !domain_) {
        refreshScenarioValidation();
        return;
    }
    scenarioValidation_->setText(tr("Checking scenario settings…"));
    save_->setToolTip(tr("Wait for the scenario settings check."));
    scenarioValidationTimer_->start();
}

void DomainBuilderWidget::refreshScenarioValidation()
{
    scenarioValidationTimer_->stop();
    save_->setEnabled(false);
    if (busy_) {
        scenarioValidation_->setText(tr("Wait for domain preparation or verification to finish."));
    } else if (!domain_) {
        scenarioValidation_->setText(tr("Prepare or open a verified domain before saving a scenario."));
    } else {
        QString error;
        // Use the same authoritative admission as Save. This reads only the
        // already admitted in-memory domain and never opens or rehashes assets.
        const bool valid = domain_->buildRunupConfiguration(scenarioOptions(), &error).has_value();
        save_->setEnabled(valid);
        scenarioValidation_->setText(valid
            ? tr("Scenario is ready to save. Validate and dry-run it before launch.")
            : tr("Scenario needs attention: %1").arg(error));
    }
    save_->setToolTip(scenarioValidation_->text());
}

void DomainBuilderWidget::finishWork(const QString& message)
{
    definitionFile_.reset();
    preserveAdmissionDraft_ = false;
    setBusy(false);
    if (pendingProjectRefresh_) restoreProjectDraft();
    status_->setText(message);
    emit workFinished();
}

RunupScenarioOptions DomainBuilderWidget::scenarioOptions() const
{
    const auto state = draftState().value("runup").toObject();
    RunupScenarioOptions options;
    options.applicationOwnedOutput = applicationOwnedOutput_;
    options.solverId = solver_->currentData().toString();
    options.stillWaterLevel = state.value("still_water_level").toDouble();
    options.stepSeconds = state.value("step_seconds").toDouble();
    options.steps = state.value("steps").toInt();
    options.maxCfl = state.value("max_cfl").toDouble();
    if (options.solverId == QStringLiteral("prepared-hierarchy-fv-cpu"))
        options.hierarchyTimeStepping = timeStepping_->currentData().toString();
    if (options.solverId == QStringLiteral("prepared-adaptive-dg-cpu")) {
        options.dryDepth = state.value("dry_depth").toDouble();
        options.dynamicAdaptation = dynamicAdaptation_->isChecked();
        options.adaptationIntervalSteps = adaptationInterval_->value();
        options.maximumRefinementLevels = adaptationLevels_->value();
        options.maximumElements = adaptationElements_->value();
        options.refineThreshold = state.value("refine_threshold").toDouble();
        options.coarsenThreshold = state.value("coarsen_threshold").toDouble();
        options.refineWetFront = refineWetFront_->isChecked();
    }
    options.boundaryModel = boundary_->currentData().toString();
    options.patchEnabled = patch_->isChecked();
    options.interfaceColumn = interface_->value();
    options.patchRatio = patchRatio_->value();
    options.sourceLicense = license_->text().trimmed();
    options.sourceVersion = version_->text().trimmed();
    options.waveEnabled = wave_->isChecked();
    options.waveCenterX = state.value("center_x").toDouble();
    options.waveCenterY = state.value("center_y").toDouble();
    options.waveSemiAxisX = state.value("semi_axis_x").toDouble();
    options.waveSemiAxisY = state.value("semi_axis_y").toDouble();
    options.waveAmplitude = state.value("amplitude").toDouble();
    options.waveRotationRadians = state.value("rotation_degrees").toDouble() * 3.14159265358979323846 / 180.0;
    return options;
}

bool DomainBuilderWidget::saveRunupScenario(const QString& path, QString* error)
{
    if (error) error->clear();
    if (busy_) return fail(error, tr("Wait for the current domain operation to finish."));
    if (!commitPendingDraft(error)) return false;
    if (!domain_) return fail(error, tr("Open a verified prepared domain first."));
    if (path.trimmed().isEmpty()) return fail(error, tr("Choose a scenario file path."));
    const QFileInfo targetInfo(path);
    const QString target = targetInfo.absoluteFilePath();
    for (const auto& asset : {domain_->manifestPath, domain_->gridPath, domain_->meshPath, domain_->sourcePath}) {
        if (asset.isEmpty()) continue;
        const QFileInfo assetInfo(asset);
        const bool samePath = QDir::cleanPath(target).compare(QDir::cleanPath(assetInfo.absoluteFilePath()),
            Qt::CaseInsensitive) == 0;
        const bool sameCanonical = targetInfo.exists() && assetInfo.exists() &&
            targetInfo.canonicalFilePath().compare(assetInfo.canonicalFilePath(), Qt::CaseInsensitive) == 0;
        if (samePath || sameCanonical)
            return fail(error, tr("The scenario must not overwrite a prepared-domain asset or input grid."));
    }
    for (const auto& level : domain_->levels) {
        if (targetInfo.canonicalFilePath() == QFileInfo(level.gridPath).canonicalFilePath() ||
            target.compare(QFileInfo(level.gridPath).absoluteFilePath(), Qt::CaseInsensitive) == 0)
            return fail(error, tr("The scenario must not overwrite a child-grid asset."));
    }
    const auto configuration = domain_->buildRunupConfiguration(scenarioOptions(), error);
    if (!configuration) return false;
    ScenarioDocument document;
    if (!document.setConfiguration(*configuration, error)) return false;

    const QPointer<DomainBuilderWidget> self(this);
    const bool libraryOutput = applicationOwnedOutput_;
    cancelled_ = timedOut_ = false;
    const auto cancellation = std::make_shared<std::atomic_bool>(false);
    cancellation_ = cancellation;
    setBusy(true);
    status_->setText(tr("Saving scenario…"));
    auto result = RunScenarioSave(this, std::move(document), target, cancellation);
    if (error) *error = result.error;
    if (!self) return result.saved.has_value();

    cancellation_.reset();
    setBusy(false);
    const bool sharedDraftChangedDuringSave = pendingProjectRefresh_;
    if (sharedDraftChangedDuringSave) restoreProjectDraft();
    if (result.saved) {
        status_->setText(libraryOutput
            ? tr("Scenario saved. Review it, then start with a compatible solver library.")
            : tr("Scenario saved. Review it, then use Validate / Dry-run in the run panel."));
        if (!sharedDraftChangedDuringSave) emit scenarioCreated(result.saved->filePath());
    } else {
        status_->setText(result.error);
    }
    if (self) emit workFinished();
    return result.saved.has_value();
}

void DomainBuilderWidget::refreshProfile()
{
    const bool restoring = restoringDraft_;
    const QScopedValueRollback<bool> quiet(restoringDraft_, true);
    const QString solverId = solver_->currentData().toString();
    const bool solverChanged = solverId != normalizedSolver_;
    normalizedSolver_ = solverId;
    const bool legacy = solver_->currentData().toString() == QStringLiteral("coastal-legacy-fv-cpu");
    const bool dg = solver_->currentData().toString() == QStringLiteral("prepared-mesh-dg-cpu");
    const bool hierarchy = solver_->currentData().toString() == QStringLiteral("prepared-hierarchy-fv-cpu");
    const bool adaptiveDg = solver_->currentData().toString() == QStringLiteral("prepared-adaptive-dg-cpu");
    const bool structures = solverId == QStringLiteral("coastal-structures-reference-cpu");
    hierarchyTimeGroup_->setHidden(!hierarchy);
    dynamicMeshGroup_->setHidden(!adaptiveDg);
    for (auto* editor : QList<QWidget*>{adaptationInterval_, adaptationLevels_, adaptationElements_,
             refineThreshold_, coarsenThreshold_, refineWetFront_})
        editor->setEnabled(adaptiveDg && dynamicAdaptation_->isChecked());
    if (!restoring && solverChanged) maxCfl_->setMaximum(adaptiveDg ? 0.25 : 0.45);
    if (!restoring && solverChanged && (dg || hierarchy || adaptiveDg)) {
        definitionEnabled_->setChecked(true);
        boundary_->setCurrentIndex(boundary_->findData(QStringLiteral("reflective")));
    }
    boundary_->setEnabled(!dg && !hierarchy && !adaptiveDg);
    if (!restoring && solverChanged && !legacy && !structures && patch_->isChecked()) {
        const QSignalBlocker blocker(patch_);
        patch_->setChecked(false);
    }
    patch_->setEnabled(legacy || (structures && patch_->isChecked()));
    interface_->setEnabled(legacy && patch_->isChecked());
    patchRatio_->setEnabled(legacy && patch_->isChecked());
    profileNote_->setText(structures ? tr("Requires a compatible solver library. One static Cartesian grid, sealed rigid buildings and hydrostatic pressure loads only; no mesh, hierarchy, coastal patch, openings or raised floors. The current geometry is retained and incompatible inputs block scenario generation. Structural strength and RF compliance are not calculated.")
        : adaptiveDg ? tr("Developer profile: P1 DG with moving wet/dry shoreline, optional mesh refinement and coarsening during the run, and reflective walls. Scientific qualification is not complete.")
        : dg ? tr("Developer profile: P2 DG on the prepared triangular mesh; fully wet domains only, reflective boundary. Mesh adaptation occurs before the run.")
        : hierarchy ? tr("Conservative FV on the prepared hierarchy leaves; choose synchronous or local time stepping. Reflective boundary.")
        : legacy
        ? tr("Wet/dry coastal FV; optional coupled coarse/fine patches.")
        : tr("Reference wet/dry FV on one structured grid."));
    for (auto* editor : {waveX_, waveY_, waveA_, waveB_, waveAmplitude_, waveRotation_})
        editor->setEnabled(wave_->isChecked());
    refreshPreview();
}

void DomainBuilderWidget::refreshPreview()
{
    preview_->setOptions(scenarioOptions());
    if (!domain_) return;
    if (admittedGeometryState_ != geometryDraft(draftState())) {
        geometrySummary_->setText(tr("Geometry settings have changed. The previous prepared package is not a preview of these edits; prepare or verify matching geometry."));
        return;
    }
    const quint64 cellCount = static_cast<quint64>(domain_->rows) * static_cast<quint64>(domain_->columns);
    QString summary = tr("%1 × %2 cells (%3 total); spacing %4 m\nX: %5 … %6 m; Y: %7 … %8 m\nCRS: %9; vertical datum: %10")
        .arg(domain_->columns).arg(domain_->rows).arg(cellCount).arg(domain_->cellSize, 0, 'g', 10)
        .arg(domain_->xllCorner, 0, 'g', 12).arg(domain_->xllCorner + domain_->columns * domain_->cellSize, 0, 'g', 12)
        .arg(domain_->yllCorner, 0, 'g', 12).arg(domain_->yllCorner + domain_->rows * domain_->cellSize, 0, 'g', 12)
        .arg(domain_->horizontalCrs, domain_->verticalDatum);
    if (!domain_->meshPath.isEmpty()) {
        const auto mesh = domain_->manifest.value(QStringLiteral("mesh")).toObject();
        summary += tr("\nPrepared mesh: %1 triangles, %2 vertices. DG uses this mesh; FV uses grid cells.")
            .arg(mesh.value(QStringLiteral("triangle_count")).toInteger())
            .arg(mesh.value(QStringLiteral("node_count")).toInteger());
    }
    if (!domain_->levels.isEmpty()) summary += tr("\nHierarchy: root + %1 child regions.").arg(domain_->levels.size());
    if (patch_->isChecked())
        summary += tr("\nCoastal coupling: interface column %1; western dy = %2 m, eastern dy = %3 m; equal dx = %3 m. Time-step ratio %4.")
            .arg(interface_->value()).arg(domain_->cellSize * patchRatio_->value(), 0, 'g', 10)
            .arg(domain_->cellSize, 0, 'g', 10).arg(patchRatio_->value());
    geometrySummary_->setText(summary);
}

void DomainBuilderWidget::noteAuthoringEdit()
{
    if(restoringDraft_ || publishingDraft_ || !sharedAuthoringCommit_)return;
    if(authoringGeneration_!=std::numeric_limits<quint64>::max())++authoringGeneration_;
    emit pendingDraftChanged(hasPendingDraft());
}
void DomainBuilderWidget::setSharedAuthoringCommit(std::function<bool(QString*)> callback)
{
    sharedAuthoringCommit_=std::move(callback);
    if(generationConnected_ || !sharedAuthoringCommit_)return;
    generationConnected_=true;
    for(auto* edit:findChildren<QLineEdit*>())connect(edit,&QLineEdit::textChanged,this,[this]{noteAuthoringEdit();});
    for(auto* edit:findChildren<QComboBox*>())connect(edit,&QComboBox::currentTextChanged,this,[this]{noteAuthoringEdit();});
    for(auto* edit:findChildren<QCheckBox*>())connect(edit,&QCheckBox::toggled,this,[this]{noteAuthoringEdit();});
    for(auto* edit:findChildren<QSpinBox*>())connect(edit,qOverload<int>(&QSpinBox::valueChanged),this,[this]{noteAuthoringEdit();});
    for(auto* edit:findChildren<QDoubleSpinBox*>())connect(edit,qOverload<double>(&QDoubleSpinBox::valueChanged),this,[this]{noteAuthoringEdit();});
    connect(hierarchy_,&DomainHierarchyEditor::definitionChanged,this,[this]{noteAuthoringEdit();});
}
bool DomainBuilderWidget::capturePendingModel(ModelDraft& base,ModelDraft& proposed,QString* error) const
{
    if(error)error->clear();
    if(!project_)return fail(error,tr("No project is attached."));
    if(authoringGeneration_==std::numeric_limits<quint64>::max())return fail(error,tr("Authoring generation exhausted; reopen the editor."));
    auto baseline=project_->modelDraft();auto candidate=baseline;
    if(hasPendingDraft()) {
        QJsonObject state;if(!captureDomainState(state,error))return false;
        baseline.domainPreparation=publishedDomainState_;
        candidate.domainPreparation=state;
    }
    base=std::move(baseline);proposed=std::move(candidate);return true;
}
void DomainBuilderWidget::acceptSharedModel(const ModelDraft& accepted)
{
    if(!sharedAuthoringCommit_)return;
    // Restore from the already accepted value only. Pure shared refresh paths
    // above do not open headers, stat the source or acquire any mount lease.
    const QScopedValueRollback<bool> publishing(publishingDraft_,true);
    QString error;
    auto displayed=accepted.domainPreparation;
    if(displayed.isEmpty() && project_ && !project_->bathymetryPath().isEmpty()) {
        displayed=initialDraftState_;displayed.insert("source_path",project_->bathymetryPath());
        const QFileInfo input(project_->bathymetryPath());
        displayed.insert("output_directory",input.dir().filePath(input.completeBaseName()+QStringLiteral("-prepared")));
    }
    if(!applyDraftState(displayed,&error)) { draftStatus_->setText(error); return; }
    publishedDomainState_=accepted.domainPreparation;
    baselineDraftState_=draftState();
    if(authoringGeneration_!=std::numeric_limits<quint64>::max())++authoringGeneration_;
    refreshDraftStatus();emit pendingDraftChanged(false);
}
