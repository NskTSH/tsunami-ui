#include "LayerPropertiesWidget.h"

#include "ColorSchemeCatalog.h"
#include "PropertyGrid.h"
#include "model/Project.h"
#include "model/ProjectNode.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QPainter>
#include <QSpinBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

#include <cmath>

namespace {

QString KindTitle(const WorkspaceLayerKind kind)
{
    switch (kind) {
    case WorkspaceLayerKind::Group: return LayerPropertiesWidget::tr("Group");
    case WorkspaceLayerKind::Bathymetry: return LayerPropertiesWidget::tr("Bathymetry");
    case WorkspaceLayerKind::ResultField: return LayerPropertiesWidget::tr("Result field");
    case WorkspaceLayerKind::TimeFrame: return LayerPropertiesWidget::tr("Result frames");
    case WorkspaceLayerKind::VectorStructures: return LayerPropertiesWidget::tr("Structures");
    case WorkspaceLayerKind::VectorGauges: return LayerPropertiesWidget::tr("Gauges");
    case WorkspaceLayerKind::Annotation: return LayerPropertiesWidget::tr("Annotation");
    case WorkspaceLayerKind::Parameters: return LayerPropertiesWidget::tr("Parameters");
    case WorkspaceLayerKind::InputRaster: return LayerPropertiesWidget::tr("Input raster");
    case WorkspaceLayerKind::MapOverlay: return LayerPropertiesWidget::tr("Map overlay");
    }
    return {};
}

// Overlays drawn as lines: their colour and width can be set.
bool HasLines(const WorkspaceLayerData& layer)
{
    if (layer.kind != WorkspaceLayerKind::MapOverlay) return false;
    const QString& role = layer.datasetId;
    return role == MapOverlayRole::Shoreline || role == MapOverlayRole::ComputationalGrid ||
           role == MapOverlayRole::HybridLines || role == MapOverlayRole::HybridMesh ||
           role == MapOverlayRole::HybridGrid;
}

// The colour a line overlay is drawn with when its style names none.
QColor DefaultLineColour(const QString& role)
{
    if (role == MapOverlayRole::ComputationalGrid) return QColor(255, 255, 0);
    if (role == MapOverlayRole::Shoreline) return QColor(40, 40, 40);
    if (role == MapOverlayRole::HybridMesh) return QColor(60, 60, 60);
    if (role == MapOverlayRole::HybridGrid) return QColor(90, 90, 90);
    return QColor(30, 30, 30);
}

QIcon ColourIcon(const QColor& colour)
{
    QPixmap pixmap(28, 14);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setPen(QColor(110, 110, 110));
    painter.setBrush(colour);
    painter.drawRect(0, 0, 27, 13);
    return QIcon(pixmap);
}

QString ColourText(const QColor& colour)
{
    return colour.alpha() == 255 ? colour.name(QColor::HexRgb) : colour.name(QColor::HexArgb);
}

// Only these layers are drawn with a colour scale.
bool HasColourScale(const WorkspaceLayerKind kind)
{
    return kind == WorkspaceLayerKind::Bathymetry || kind == WorkspaceLayerKind::ResultField ||
           kind == WorkspaceLayerKind::TimeFrame;
}

QString Number(const double value)
{
    return QString::number(value, 'g', 8);
}

// Accepts the decimal comma as well.
std::optional<double> ParseNumber(QString text)
{
    text = text.trimmed().replace(QLatin1Char(','), QLatin1Char('.'));
    bool ok = false;
    const double value = text.toDouble(&ok);
    if (!ok || !std::isfinite(value)) return std::nullopt;
    return value;
}

} // namespace

LayerPropertiesWidget::LayerPropertiesWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("layerProperties"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    empty_ = new QLabel(tr("Select a document layer to see its properties."), this);
    empty_->setObjectName(QStringLiteral("layerPropertiesEmpty"));
    empty_->setWordWrap(true);
    empty_->setMargin(6);
    layout->addWidget(empty_);

    grid_ = new PropertyGrid(this);
    grid_->setObjectName(QStringLiteral("layerPropertyGrid"));
    layout->addWidget(grid_, 1);

    layerCategory_ = addCategory(tr("Layer"));
    name_ = new QLabel(this);
    name_->setTextFormat(Qt::PlainText);
    kind_ = new QLabel(this);
    source_ = new QLabel(this);
    dataset_ = new QLabel(this);
    for (QLabel* label : {name_, kind_, source_, dataset_})
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    addRow(layerCategory_, tr("Name"), name_);
    addRow(layerCategory_, tr("Kind"), kind_);
    addRow(layerCategory_, tr("Source"), source_);
    addRow(layerCategory_, tr("Dataset"), dataset_);

    displayCategory_ = addCategory(tr("Display"));
    visible_ = new QCheckBox(this);
    visible_->setObjectName(QStringLiteral("layerVisible"));
    connect(visible_, &QCheckBox::toggled, this, [this](bool on) {
        change([on](WorkspaceLayerState& state) { state.visible = on; });
    });
    addRow(displayCategory_, tr("Visible"), visible_);
    opacity_ = new QDoubleSpinBox(this);
    opacity_->setObjectName(QStringLiteral("layerOpacity"));
    opacity_->setRange(0.0, 1.0);
    opacity_->setSingleStep(0.05);
    opacity_->setDecimals(2);
    opacity_->setKeyboardTracking(false);
    connect(opacity_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        change([value](WorkspaceLayerState& state) { state.opacity = value; });
    });
    opacityRow_ = addRow(displayCategory_, tr("Opacity"), opacity_);
    blend_ = new QComboBox(this);
    blend_->setObjectName(QStringLiteral("layerBlend"));
    blend_->addItem(tr("Normal"), QStringLiteral("normal"));
    blend_->addItem(tr("Multiply"), QStringLiteral("multiply"));
    blend_->addItem(tr("Screen"), QStringLiteral("screen"));
    connect(blend_, &QComboBox::activated, this, [this](int index) {
        const QString mode = blend_->itemData(index).toString();
        change([mode](WorkspaceLayerState& state) { state.blendMode = mode; });
    });
    blendRow_ = addRow(displayCategory_, tr("Blend"), blend_);

    scaleCategory_ = addCategory(tr("Colour scale"));
    auto* paletteEditor = new QWidget(this);
    auto* paletteLayout = new QHBoxLayout(paletteEditor);
    paletteLayout->setContentsMargins(0, 0, 0, 0);
    paletteLayout->setSpacing(2);
    palette_ = new QComboBox(paletteEditor);
    palette_->setObjectName(QStringLiteral("layerPalette"));
    palette_->setIconSize(QSize(48, 12));
    palette_->setMaxVisibleItems(24);
    palette_->setPlaceholderText(tr("own scheme"));
    palette_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    palette_->setMinimumContentsLength(8);
    paletteWindow_ = new QToolButton(paletteEditor);
    paletteWindow_->setObjectName(QStringLiteral("layerPaletteWindow"));
    paletteWindow_->setText(QStringLiteral("..."));
    paletteWindow_->setToolTip(tr("Palette window: levels, intervals, limits, shared schemes"));
    paletteLayout->addWidget(palette_, 1);
    paletteLayout->addWidget(paletteWindow_);
    fillPalettes();
    connect(&ColorSchemeCatalog::instance(), &ColorSchemeCatalog::changed, this, [this] {
        fillPalettes();
        refresh();
    });
    connect(palette_, &QComboBox::activated, this, [this](int index) {
        const QString reference = ColorSchemeCatalog::instance().referenceOf(palette_->itemData(index).toString());
        if (reference.isEmpty()) return;
        change([reference](WorkspaceLayerState& state) { state.palette = reference; });
    });
    connect(paletteWindow_, &QToolButton::clicked, this, [this] {
        if (!layerId_.isEmpty()) emit paletteWindowRequested(layerId_);
    });
    addRow(scaleCategory_, tr("Palette"), paletteEditor);

    scale_ = new QComboBox(this);
    scale_->setObjectName(QStringLiteral("layerScale"));
    scale_->addItem(tr("Automatic (data range)"));
    scale_->addItem(tr("Defined limits"));
    connect(scale_, &QComboBox::activated, this, [this](int index) {
        if (index == 0) {
            change([](WorkspaceLayerState& state) {
                state.rangeMinimum.reset();
                state.rangeMaximum.reset();
            });
            return;
        }
        // Start from what the map shows now.
        double low = 0.0, high = 1.0;
        if (dataRange_) {
            if (const DataRange range = dataRange_(layerId_)) {
                low = range->first.first;
                high = range->first.second;
            }
        }
        if (!(std::isfinite(low) && std::isfinite(high) && low < high)) {
            low = 0.0;
            high = 1.0;
        }
        change([low, high](WorkspaceLayerState& state) {
            state.rangeMinimum = low;
            state.rangeMaximum = high;
        });
    });
    addRow(scaleCategory_, tr("Scale"), scale_);
    minimum_ = new QLineEdit(this);
    minimum_->setObjectName(QStringLiteral("layerMinimum"));
    maximum_ = new QLineEdit(this);
    maximum_->setObjectName(QStringLiteral("layerMaximum"));
    for (QLineEdit* edit : {minimum_, maximum_})
        connect(edit, &QLineEdit::editingFinished, this, &LayerPropertiesWidget::commitLimits);
    addRow(scaleCategory_, tr("Minimum"), minimum_);
    addRow(scaleCategory_, tr("Maximum"), maximum_);
    dataRangeLabel_ = new QLabel(this);
    dataRangeLabel_->setObjectName(QStringLiteral("layerDataRange"));
    addRow(scaleCategory_, tr("Automatic"), dataRangeLabel_);
    legend_ = new QCheckBox(this);
    legend_->setObjectName(QStringLiteral("layerLegend"));
    legend_->setToolTip(tr("Draw the colour scale of this layer over the map"));
    connect(legend_, &QCheckBox::toggled, this, [this](bool on) {
        change([on](WorkspaceLayerState& state) {
            if (on) state.style.insert(WorkspaceLayerStyle::Legend, true);
            else state.style.remove(WorkspaceLayerStyle::Legend);
        });
    });
    addRow(scaleCategory_, tr("Legend"), legend_);
    legendCorner_ = new QComboBox(this);
    legendCorner_->setObjectName(QStringLiteral("layerLegendCorner"));
    legendCorner_->addItem(tr("Bottom right"), QStringLiteral("bottom_right"));
    legendCorner_->addItem(tr("Bottom left"), QStringLiteral("bottom_left"));
    legendCorner_->addItem(tr("Top right"), QStringLiteral("top_right"));
    legendCorner_->addItem(tr("Top left"), QStringLiteral("top_left"));
    connect(legendCorner_, &QComboBox::activated, this, [this](int index) {
        const QString corner = legendCorner_->itemData(index).toString();
        change([corner](WorkspaceLayerState& state) {
            if (corner == QStringLiteral("bottom_right")) state.style.remove(WorkspaceLayerStyle::LegendCorner);
            else state.style.insert(WorkspaceLayerStyle::LegendCorner, corner);
        });
    });
    addRow(scaleCategory_, tr("Legend corner"), legendCorner_);
    // Comparing maps: the same palette and one range for this quantity everywhere.
    commonScale_ = new QToolButton(this);
    commonScale_->setObjectName(QStringLiteral("layerCommonScale"));
    commonScale_->setText(tr("Same scale in all maps"));
    commonScale_->setToolTip(tr("Give every field of this quantity shown in the map windows this palette "
                                "and one range from the lowest to the highest of their values, to compare colours"));
    connect(commonScale_, &QToolButton::clicked, this, [this] {
        if (!layerId_.isEmpty()) emit commonScaleRequested(layerId_);
    });
    commonScaleRow_ = addRow(scaleCategory_, tr("Compare"), commonScale_);

    // Line overlays: shoreline, calculation grid, mesh boundaries and edges.
    linesCategory_ = addCategory(tr("Lines"));
    lineColour_ = new QToolButton(this);
    lineColour_->setObjectName(QStringLiteral("layerLineColour"));
    lineColour_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    lineColour_->setToolTip(tr("Choose the colour of the lines"));
    connect(lineColour_, &QToolButton::clicked, this, [this] {
        const QColor current = lineColour_->property("colour").value<QColor>();
        const QColor chosen = QColorDialog::getColor(current, this, tr("Line Colour"), QColorDialog::ShowAlphaChannel);
        if (!chosen.isValid()) return;
        change([chosen](WorkspaceLayerState& state) { state.style.insert(WorkspaceLayerStyle::LineColor, ColourText(chosen)); });
    });
    addRow(linesCategory_, tr("Colour"), lineColour_);
    lineWidth_ = new QDoubleSpinBox(this);
    lineWidth_->setObjectName(QStringLiteral("layerLineWidth"));
    lineWidth_->setRange(0.5, 10.0);
    lineWidth_->setSingleStep(0.5);
    lineWidth_->setDecimals(1);
    lineWidth_->setSuffix(tr(" px"));
    lineWidth_->setKeyboardTracking(false);
    connect(lineWidth_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        change([value](WorkspaceLayerState& state) { state.style.insert(WorkspaceLayerStyle::LineWidth, value); });
    });
    addRow(linesCategory_, tr("Width"), lineWidth_);

    // Terrain isolines.
    isolinesCategory_ = addCategory(tr("Isolines"));
    isolines_ = new QCheckBox(this);
    isolines_->setObjectName(QStringLiteral("layerIsolines"));
    connect(isolines_, &QCheckBox::toggled, this, [this](bool on) {
        change([on](WorkspaceLayerState& state) {
            if (on) state.style.insert(WorkspaceLayerStyle::Isolines, true);
            else state.style.remove(WorkspaceLayerStyle::Isolines);
        });
    });
    addRow(isolinesCategory_, tr("Show"), isolines_);
    isolineCount_ = new QSpinBox(this);
    isolineCount_->setObjectName(QStringLiteral("layerIsolineCount"));
    isolineCount_->setRange(2, 50);
    isolineCount_->setKeyboardTracking(false);
    isolineCount_->setToolTip(tr("Number of evenly spaced depth levels"));
    connect(isolineCount_, &QSpinBox::valueChanged, this, [this](int value) {
        change([value](WorkspaceLayerState& state) { state.style.insert(WorkspaceLayerStyle::IsolineCount, value); });
    });
    addRow(isolinesCategory_, tr("Levels"), isolineCount_);
    isolineColour_ = new QToolButton(this);
    isolineColour_->setObjectName(QStringLiteral("layerIsolineColour"));
    isolineColour_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(isolineColour_, &QToolButton::clicked, this, [this] {
        const QColor current = isolineColour_->property("colour").value<QColor>();
        const QColor chosen = QColorDialog::getColor(current, this, tr("Isoline Colour"));
        if (!chosen.isValid()) return;
        change([chosen](WorkspaceLayerState& state) { state.style.insert(WorkspaceLayerStyle::IsolineColor, ColourText(chosen)); });
    });
    addRow(isolinesCategory_, tr("Colour"), isolineColour_);

    grid_->expandAll();
    refresh();
}

QTreeWidgetItem* LayerPropertiesWidget::addCategory(const QString& title)
{
    return grid_->addCategory(title);
}

QTreeWidgetItem* LayerPropertiesWidget::addRow(QTreeWidgetItem* category, const QString& name, QWidget* editor)
{
    return grid_->addRow(category, name, editor);
}

void LayerPropertiesWidget::fillPalettes()
{
    const QSignalBlocker blocker(palette_);
    palette_->clear();
    const auto& catalog = ColorSchemeCatalog::instance();
    for (const QString& name : catalog.names())
        palette_->addItem(ColorSchemePreviewIcon(name), name, name);
}

void LayerPropertiesWidget::bind(Project* project, const QString& viewId)
{
    if (project_) disconnect(project_, nullptr, this, nullptr);
    project_ = project;
    viewId_ = viewId;
    if (project_) {
        // Queued: an edit made here returns before the grid is re-read.
        connect(project_, &Project::layersChanged, this, &LayerPropertiesWidget::refresh, Qt::QueuedConnection);
        connect(project_, &Project::viewChanged, this, [this](const QString& changed) {
            if (changed == viewId_) refresh();
        }, Qt::QueuedConnection);
    }
    refresh();
}

void LayerPropertiesWidget::setLayer(const QString& layerId)
{
    if (layerId == layerId_) return;
    layerId_ = layerId;
    refresh();
}

void LayerPropertiesWidget::setDataRangeProvider(std::function<DataRange(const QString&)> provider)
{
    dataRange_ = std::move(provider);
    refresh();
}

void LayerPropertiesWidget::refresh()
{
    const WorkspaceLayerData* layer = project_ && !layerId_.isEmpty() ? project_->document().layer(layerId_) : nullptr;
    const WorkspaceViewState* view = project_ ? project_->view(viewId_) : nullptr;
    const WorkspaceLayerState* state = nullptr;
    if (layer && view)
        for (const WorkspaceLayerState& candidate : view->layers)
            if (candidate.layerId == layerId_) state = &candidate;
    grid_->setVisible(state != nullptr);
    empty_->setVisible(state == nullptr);
    if (!state) return;

    const QString displayName = ProjectNode::DisplayName(*layer);
    name_->setText(displayName);
    name_->setToolTip(QStringLiteral("<qt>%1</qt>").arg(displayName.toHtmlEscaped()));
    kind_->setText(KindTitle(layer->kind));
    source_->setText(layer->sourcePath.isEmpty() ? QString() : QFileInfo(layer->sourcePath).fileName());
    source_->setToolTip(layer->sourcePath);
    dataset_->setText(layer->datasetId);

    const QSignalBlocker blockVisible(visible_), blockOpacity(opacity_), blockBlend(blend_),
        blockPalette(palette_), blockScale(scale_), blockMinimum(minimum_), blockMaximum(maximum_),
        blockLegend(legend_), blockWidth(lineWidth_), blockIsolines(isolines_), blockCount(isolineCount_);
    visible_->setChecked(state->visible);
    opacity_->setValue(state->opacity);
    blend_->setCurrentIndex(std::max(0, blend_->findData(state->blendMode)));
    // Opacity and blending apply to the rasters only (fields, terrain, inputs).
    const bool raster = HasColourScale(layer->kind) || layer->kind == WorkspaceLayerKind::InputRaster;
    opacityRow_->setHidden(!raster);
    blendRow_->setHidden(!raster);

    const bool lines = HasLines(*layer);
    linesCategory_->setHidden(!lines);
    if (lines) {
        const auto [defaultColour, defaultWidth] = lineDefaults_ ? lineDefaults_(layer->datasetId)
            : std::make_pair(DefaultLineColour(layer->datasetId), 1.0);
        const QString text = state->style.value(WorkspaceLayerStyle::LineColor).toString();
        const QColor colour = QColor::isValidColorName(text) ? QColor::fromString(text) : defaultColour;
        lineColour_->setProperty("colour", colour);
        lineColour_->setIcon(ColourIcon(colour));
        lineColour_->setText(ColourText(colour));
        lineWidth_->setValue(state->style.value(WorkspaceLayerStyle::LineWidth).toDouble(defaultWidth));
    }
    const bool terrain = layer->kind == WorkspaceLayerKind::Bathymetry;
    isolinesCategory_->setHidden(!terrain);
    if (terrain) {
        isolines_->setChecked(state->style.value(WorkspaceLayerStyle::Isolines).toBool(false));
        isolineCount_->setValue(state->style.value(WorkspaceLayerStyle::IsolineCount).toInt(10));
        const QString text = state->style.value(WorkspaceLayerStyle::IsolineColor).toString();
        const QColor colour = QColor::isValidColorName(text) ? QColor::fromString(text) : QColor(40, 40, 40);
        isolineColour_->setProperty("colour", colour);
        isolineColour_->setIcon(ColourIcon(colour));
        isolineColour_->setText(ColourText(colour));
    }

    const bool scaled = HasColourScale(layer->kind);
    scaleCategory_->setHidden(!scaled);
    if (!scaled) return;
    // Results compared between map windows.
    commonScaleRow_->setHidden(project_->views().size() < 2 ||
        (layer->kind != WorkspaceLayerKind::ResultField && layer->kind != WorkspaceLayerKind::TimeFrame));
    legend_->setChecked(state->style.value(WorkspaceLayerStyle::Legend).toBool(false));
    {
        const QSignalBlocker blockCorner(legendCorner_);
        const QString corner = state->style.value(WorkspaceLayerStyle::LegendCorner).toString(QStringLiteral("bottom_right"));
        legendCorner_->setCurrentIndex(std::max(0, legendCorner_->findData(corner)));
        legendCorner_->setEnabled(legend_->isChecked());
    }
    palette_->setCurrentIndex(palette_->findData(ColorSchemeCatalog::instance().nameOfReference(state->palette)));
    palette_->setToolTip(palette_->currentIndex() < 0 ? tr("The layer's own scheme (edited in the palette window)")
                                                      : palette_->currentText());
    const DataRange range = dataRange_ ? dataRange_(layerId_) : DataRange{};
    const bool defined = state->rangeMinimum && state->rangeMaximum;
    scale_->setCurrentIndex(defined ? 1 : 0);
    if (defined) {
        minimum_->setText(Number(*state->rangeMinimum));
        maximum_->setText(Number(*state->rangeMaximum));
    } else if (range) {
        minimum_->setText(Number(range->first.first));
        maximum_->setText(Number(range->first.second));
    } else {
        minimum_->clear();
        maximum_->clear();
    }
    minimum_->setToolTip(defined ? QString() : tr("Automatic now: a number typed here fixes the limits"));
    maximum_->setToolTip(minimum_->toolTip());
    dataRangeLabel_->setText(range ? tr("%1 .. %2 %3").arg(Number(range->first.first), Number(range->first.second),
                                                           range->second).trimmed()
                                   : tr("not loaded"));
}

bool LayerPropertiesWidget::change(const std::function<void(WorkspaceLayerState&)>& edit)
{
    if (!project_ || layerId_.isEmpty()) return false;
    const WorkspaceViewState* view = project_->view(viewId_);
    if (!view) return false;
    for (const WorkspaceLayerState& current : view->layers) {
        if (current.layerId != layerId_) continue;
        WorkspaceLayerState changed = current;
        edit(changed);
        if (changed.visible == current.visible && changed.opacity == current.opacity &&
            changed.palette == current.palette && changed.blendMode == current.blendMode &&
            changed.rangeMinimum == current.rangeMinimum && changed.rangeMaximum == current.rangeMaximum &&
            changed.style == current.style)
            return true;
        QString error;
        // `view` dangles after this call: the document is replaced.
        const bool applied = project_->setLayerState(viewId_, changed, &error);
        if (!applied) {
            qWarning("Layer property not applied: %s", qPrintable(error));
            refresh();
        }
        return applied;
    }
    return false;
}

void LayerPropertiesWidget::commitLimits()
{
    const std::optional<double> low = ParseNumber(minimum_->text());
    const std::optional<double> high = ParseNumber(maximum_->text());
    if (!low || !high || !(*low < *high)) {
        // Not a valid scale: show the stored one again.
        refresh();
        return;
    }
    // Automatic: the boxes show the data range. A number typed over it fixes
    // the limits ("Defined limits"); boxes left as shown change nothing.
    if (scale_->currentIndex() == 0) {
        const DataRange range = dataRange_ ? dataRange_(layerId_) : DataRange{};
        if (range && minimum_->text() == Number(range->first.first) &&
            maximum_->text() == Number(range->first.second)) return;
    }
    change([low, high](WorkspaceLayerState& state) {
        state.rangeMinimum = low;
        state.rangeMaximum = high;
    });
}
