#include "ColorSchemeEditor.h"

#include "ColorScaleWidget.h"
#include "ColorSchemeCatalog.h"
#include "model/PaletteReference.h"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QEvent>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadioButton>
#include <QShortcut>
#include <QSlider>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

constexpr int HistoryLimit = 200;

bool IsFinite(const double value)
{
    return std::isfinite(value);
}

QIcon SchemePreview(const ColorScheme& scheme, const QSize& size)
{
    QPixmap pixmap(size);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    for (int y = 1; y < size.height() - 1; y += 4)
        for (int x = 1; x < size.width() - 1; x += 4)
            painter.fillRect(x, y, 4, 4, ((x / 4) + (y / 4)) % 2 == 0 ? QColor(Qt::white) : QColor(Qt::lightGray));
    const int width = std::max(2, size.width() - 2);
    for (int x = 0; x < width; ++x) {
        painter.setPen(QColor::fromRgba(scheme.evaluate(static_cast<double>(x) / (width - 1))));
        painter.drawLine(x + 1, 1, x + 1, size.height() - 2);
    }
    painter.setPen(Qt::gray);
    painter.drawRect(0, 0, size.width() - 1, size.height() - 1);
    return QIcon(pixmap);
}

// Small drawn icons: the toolbar keeps to the look of the PetroGM window
// without image resources the application does not ship.
QIcon DrawnIcon(const std::function<void(QPainter&)>& draw)
{
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    draw(painter);
    return QIcon(pixmap);
}

QIcon TextIcon(const QString& text, const QColor& color = QColor(40, 40, 40), int pointSize = 10)
{
    return DrawnIcon([&](QPainter& painter) {
        QFont font = painter.font();
        font.setPointSize(pointSize);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(QRect(0, 0, 16, 16), Qt::AlignCenter, text);
    });
}

QIcon LogIcon()
{
    return DrawnIcon([](QPainter& painter) {
        painter.setPen(QColor(110, 110, 110));
        painter.drawLine(2, 1, 2, 14);
        painter.drawLine(2, 14, 15, 14);
        QPainterPath curve;
        for (int i = 0; i <= 24; ++i) {
            const double x = i / 24.0;
            const QPointF point(3 + x * 12, 13 - std::log(1 + x * 40) / std::log(41.0) * 11);
            if (i == 0) curve.moveTo(point);
            else curve.lineTo(point);
        }
        painter.setPen(QPen(QColor(0, 102, 204), 1.6));
        painter.drawPath(curve);
    });
}

QIcon TwoColorIcon()
{
    return DrawnIcon([](QPainter& painter) {
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.fillRect(3, 1, 10, 7, QColor(255, 69, 0));
        painter.fillRect(3, 8, 10, 7, QColor(65, 105, 225));
        painter.setPen(Qt::darkGray);
        painter.drawRect(3, 1, 9, 13);
        painter.setPen(Qt::black);
        painter.drawLine(0, 8, 15, 8);
    });
}

QIcon DiscreteIcon()
{
    return DrawnIcon([](QPainter& painter) {
        painter.setRenderHint(QPainter::Antialiasing, false);
        const QColor colors[] = {QColor(49, 54, 149), QColor(116, 173, 209), QColor(254, 224, 144), QColor(215, 48, 39)};
        for (int i = 0; i < 4; ++i) painter.fillRect(3, 12 - i * 3, 10, 3, colors[i]);
        painter.setPen(Qt::darkGray);
        painter.drawRect(3, 3, 9, 11);
    });
}

QIcon LockIcon(const QString& mark)
{
    return DrawnIcon([&](QPainter& painter) {
        QFont font = painter.font();
        font.setPointSize(7);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(QRect(0, 0, 9, 12), Qt::AlignCenter, mark);
        painter.setPen(QPen(QColor(120, 90, 20), 1.2));
        painter.drawArc(QRectF(8.5, 4, 5, 6), 0, 180 * 16);
        painter.fillRect(QRectF(8, 7.5, 6.5, 6), QColor(214, 170, 40));
    });
}

QToolButton* ToolButton(const QIcon& icon, const QString& tip, QWidget* parent, bool checkable = false)
{
    auto* button = new QToolButton(parent);
    button->setIcon(icon);
    button->setToolTip(tip);
    button->setCheckable(checkable);
    button->setAutoRaise(false);
    button->setFixedSize(26, 24);
    return button;
}

} // namespace

ColorSchemeEditor::ColorSchemeEditor(ColorSchemeEditContext context, QWidget* parent)
    : QWidget(parent), context_(std::move(context))
{
    catalog_ = context_.catalog ? context_.catalog : &ColorSchemeCatalog::instance();
    setObjectName(QStringLiteral("colorSchemeEditor"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);
    createTopBlock(layout);
    createLimitsBlock(layout);

    auto* body = new QHBoxLayout;
    body->setSpacing(8);
    body->addWidget(createIntervalColumn());
    body->addWidget(createTabs(), 1);
    body->addWidget(createToolbar());
    layout->addLayout(body, 1);
    createLevelMenu();

    auto* undoShortcut = new QShortcut(QKeySequence::Undo, this, this, [this] { undo(); });
    undoShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    auto* redoShortcut = new QShortcut(QKeySequence::Redo, this, this, [this] { redo(); });
    redoShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    auto* redoAlternative = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Y), this, this, [this] { redo(); });
    redoAlternative->setContext(Qt::WidgetWithChildrenShortcut);

    connect(catalog_, &ColorSchemeCatalog::changed, this, [this] { fillSchemeCombo(); refreshAll(); });
    loadInitialState();
}

ColorSchemeEditor::~ColorSchemeEditor() = default;

// ── Layout ──────────────────────────────────────────────────────────────────

void ColorSchemeEditor::createTopBlock(QVBoxLayout* layout)
{
    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("colorSchemeStatus"));
    statusLabel_->setWordWrap(true);
    layout->addWidget(statusLabel_);

    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(8);
    sharedRadio_ = new QRadioButton(tr("Shared scheme:"), this);
    sharedRadio_->setToolTip(tr("The layer is drawn in a standard or shared scheme; changing its colours makes an own copy."));
    ownRadio_ = new QRadioButton(tr("Own scheme of the layer"), this);
    ownRadio_->setToolTip(tr("The layer keeps a scheme of its own, stored in the project with the layer."));
    auto* group = new QButtonGroup(this);
    group->addButton(sharedRadio_);
    group->addButton(ownRadio_);
    connect(sharedRadio_, &QRadioButton::toggled, this, [this](bool on) { if (on) makeShared(); });
    connect(ownRadio_, &QRadioButton::toggled, this, [this](bool on) { if (on) makeOwn(); });

    schemeCombo_ = new QComboBox(this);
    schemeCombo_->setObjectName(QStringLiteral("colorSchemeCombo"));
    schemeCombo_->setIconSize(QSize(64, 14));
    schemeCombo_->setMaxVisibleItems(20);
    schemeCombo_->setMinimumWidth(260);
    connect(schemeCombo_, &QComboBox::activated, this, [this](int index) {
        if (!loading_) selectSharedScheme(schemeCombo_->itemData(index).toString());
    });

    nameLabel_ = new QLabel(tr("Name:"), this);
    nameEdit_ = new QLineEdit(this);
    nameEdit_->setObjectName(QStringLiteral("colorSchemeName"));
    nameEdit_->setToolTip(tr("The name the scheme is shared under."));
    saveSharedButton_ = new QPushButton(tr("Make shared"), this);
    saveSharedButton_->setToolTip(tr("Offer this scheme to every layer (kept in the user profile)."));
    connect(saveSharedButton_, &QPushButton::clicked, this, &ColorSchemeEditor::saveAsSharedFromUi);

    grid->addWidget(sharedRadio_, 0, 0);
    grid->addWidget(schemeCombo_, 0, 1, 1, 3);
    grid->addWidget(ownRadio_, 1, 0);
    grid->addWidget(nameLabel_, 2, 0, Qt::AlignRight);
    grid->addWidget(nameEdit_, 2, 1, 1, 2);
    grid->addWidget(saveSharedButton_, 2, 3);
    grid->setColumnStretch(1, 1);
    layout->addLayout(grid);
}

void ColorSchemeEditor::createLimitsBlock(QVBoxLayout* layout)
{
    auto* box = new QGroupBox(tr("Scale limits"), this);
    auto* row = new QHBoxLayout(box);
    limitsDefinedRadio_ = new QRadioButton(tr("Defined"), box);
    limitsDefinedRadio_->setToolTip(tr("The ends of the scale are those set here (Max and Min)."));
    limitsAutoRadio_ = new QRadioButton(tr("Automatic (data range)"), box);
    limitsAutoRadio_->setToolTip(tr("The ends of the scale follow the values shown."));
    auto* group = new QButtonGroup(box);
    group->addButton(limitsDefinedRadio_);
    group->addButton(limitsAutoRadio_);
    connect(limitsDefinedRadio_, &QRadioButton::toggled, this, [this](bool on) { if (on && !loading_) setLimitsDefined(true); });
    connect(limitsAutoRadio_, &QRadioButton::toggled, this, [this](bool on) { if (on && !loading_) setLimitsDefined(false); });
    fromDataButton_ = new QPushButton(tr("From data"), box);
    fromDataButton_->setToolTip(tr("Set Max and Min to the range of the values."));
    connect(fromDataButton_, &QPushButton::clicked, this, &ColorSchemeEditor::takeLimitsFromData);
    row->addWidget(limitsDefinedRadio_);
    row->addWidget(limitsAutoRadio_);
    row->addStretch(1);
    row->addWidget(fromDataButton_);
    layout->addWidget(box);
}

QWidget* ColorSchemeEditor::createIntervalColumn()
{
    auto* column = new QWidget(this);
    column->setMinimumWidth(170);
    column->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    auto* layout = new QVBoxLayout(column);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* caption = new QLabel(tr("Selected interval"), column);
    QFont bold = caption->font();
    bold.setBold(true);
    caption->setFont(bold);
    layout->addWidget(caption);

    solidCheck_ = new QCheckBox(tr("One colour"), column);
    solidCheck_->setToolTip(tr("One colour over the selected interval, without a gradient."));
    connect(solidCheck_, &QCheckBox::toggled, this, [this](bool on) { setSolid(on); });
    layout->addWidget(solidCheck_);

    auto* interpolation = new QGroupBox(tr("Interpolation"), column);
    auto* radios = new QVBoxLayout(interpolation);
    hsvMaxRadio_ = new QRadioButton(tr("HSV (Max)"), interpolation);
    hsvMaxRadio_->setToolTip(tr("The hue goes the long way round the colour circle."));
    hsvMinRadio_ = new QRadioButton(tr("HSV (Min)"), interpolation);
    hsvMinRadio_->setToolTip(tr("The hue goes the short way round the colour circle."));
    rgbRadio_ = new QRadioButton(QStringLiteral("RGB"), interpolation);
    rgbRadio_->setToolTip(tr("Straight mix of red, green and blue."));
    auto* group = new QButtonGroup(interpolation);
    for (QRadioButton* radio : {hsvMaxRadio_, hsvMinRadio_, rgbRadio_}) {
        group->addButton(radio);
        radios->addWidget(radio);
    }
    connect(hsvMaxRadio_, &QRadioButton::toggled, this, [this](bool on) { if (on) setInterpolation(ColorInterpolation::HsvMax); });
    connect(hsvMinRadio_, &QRadioButton::toggled, this, [this](bool on) { if (on) setInterpolation(ColorInterpolation::HsvMin); });
    connect(rgbRadio_, &QRadioButton::toggled, this, [this](bool on) { if (on) setInterpolation(ColorInterpolation::Rgb); });
    layout->addWidget(interpolation);

    emphasizeCheck_ = new QCheckBox(tr("Emphasize"), column);
    emphasizeCheck_->setToolTip(tr("HSV: hues near red, green and blue take less of the interval."));
    connect(emphasizeCheck_, &QCheckBox::toggled, this, [this](bool on) {
        editInterval([on](ColorSchemeInterval& interval) { interval.emphasize = on; });
    });
    layout->addWidget(emphasizeCheck_);
    nonLinearCheck_ = new QCheckBox(tr("Non-linear"), column);
    nonLinearCheck_->setToolTip(tr("The colours are compressed towards one end; drag the middle line on the scale."));
    connect(nonLinearCheck_, &QCheckBox::toggled, this, [this](bool on) {
        editInterval([on](ColorSchemeInterval& interval) { interval.nonLinear = on; });
    });
    layout->addWidget(nonLinearCheck_);

    const auto slider = [this, column, layout](const QString& label, const QString& tip) {
        auto* row = new QHBoxLayout;
        row->addWidget(new QLabel(label, column));
        auto* made = new QSlider(Qt::Horizontal, column);
        made->setRange(0, 100);
        made->setTickInterval(10);
        made->setTickPosition(QSlider::TicksBelow);
        made->setToolTip(tip);
        connect(made, &QSlider::sliderReleased, this, &ColorSchemeEditor::commitSlider);
        row->addWidget(made, 1);
        layout->addLayout(row);
        return made;
    };
    saturationSlider_ = slider(QStringLiteral("S:"), tr("HSV: saturation taken off (left - as is, right - white)."));
    connect(saturationSlider_, &QSlider::valueChanged, this, [this](int value) {
        sliderMoved([value](ColorSchemeInterval& interval) { interval.saturation = 1.0 - value / 100.0; });
    });
    valueSlider_ = slider(QStringLiteral("V:"), tr("HSV: brightness taken off (left - as is, right - black)."));
    connect(valueSlider_, &QSlider::valueChanged, this, [this](int value) {
        sliderMoved([value](ColorSchemeInterval& interval) { interval.value = 1.0 - value / 100.0; });
    });
    layout->addStretch(1);

    auto* undefinedRow = new QHBoxLayout;
    undefinedLabel_ = new QLabel(tr("No value:"), column);
    undefinedLabel_->setToolTip(tr("Colour of places without a value (NaN); not set - transparent."));
    undefinedButton_ = new ColorSwatchButton(column);
    undefinedButton_->setFixedSize(46, 20);
    connect(undefinedButton_, &ColorSwatchButton::colorPicked, this, [this](QRgb color) { setUndefinedColor(color); });
    undefinedClearButton_ = new QToolButton(column);
    undefinedClearButton_->setText(tr("Not set"));
    undefinedClearButton_->setToolTip(tr("Places without a value stay transparent."));
    connect(undefinedClearButton_, &QToolButton::clicked, this, [this] { setUndefinedColor(std::nullopt); });
    undefinedRow->addWidget(undefinedLabel_);
    undefinedRow->addWidget(undefinedButton_);
    undefinedRow->addWidget(undefinedClearButton_);
    layout->addLayout(undefinedRow);
    return column;
}

QWidget* ColorSchemeEditor::createTabs()
{
    tabs_ = new QTabWidget(this);
    tabs_->setObjectName(QStringLiteral("colorSchemeTabs"));

    scale_ = new ColorScaleWidget;
    scale_->setObjectName(QStringLiteral("colorScale"));
    connect(scale_, &ColorScaleWidget::selectionChanged, this, [this] { if (!loading_) refreshSelection(); });
    connect(scale_, &ColorScaleWidget::changing, this, [this] { own_ = true; refreshAfterLiveChange(); });
    connect(scale_, &ColorScaleWidget::changed, this, [this] { own_ = true; commit(); });
    maxEdit_ = new QLineEdit(scale_);
    maxEdit_->setObjectName(QStringLiteral("colorScaleMax"));
    maxEdit_->setFixedWidth(96);
    maxEdit_->setToolTip(tr("The maximum of the scale. A number typed here fixes the limits."));
    minEdit_ = new QLineEdit(scale_);
    minEdit_->setObjectName(QStringLiteral("colorScaleMin"));
    minEdit_->setFixedWidth(96);
    minEdit_->setToolTip(tr("The minimum of the scale. A number typed here fixes the limits."));
    for (QLineEdit* edit : {maxEdit_, minEdit_}) {
        edit->setFocusPolicy(Qt::ClickFocus);
        connect(edit, &QLineEdit::editingFinished, this, &ColorSchemeEditor::endEditDone);
    }
    maxLabel_ = new QLabel(tr("Max"), scale_);
    minLabel_ = new QLabel(tr("Min"), scale_);
    scale_->installEventFilter(this);
    tabs_->addTab(scale_, tr("Scale"));

    auto* tablePage = new QWidget;
    auto* tableLayout = new QVBoxLayout(tablePage);
    tableLayout->setContentsMargins(2, 2, 2, 2);
    auto* buttons = new QHBoxLayout;
    addRowButton_ = ToolButton(TextIcon(QStringLiteral("+"), QColor(0, 120, 0), 12), tr("Add a level in the middle of the widest interval"), tablePage);
    addAboveButton_ = ToolButton(TextIcon(QStringLiteral("↑+"), QColor(0, 120, 0), 8), tr("Add a level above the selected one"), tablePage);
    addBelowButton_ = ToolButton(TextIcon(QStringLiteral("↓+"), QColor(0, 120, 0), 8), tr("Add a level below the selected one"), tablePage);
    removeRowButton_ = ToolButton(TextIcon(QStringLiteral("−"), QColor(180, 0, 0), 12), tr("Remove the selected level"), tablePage);
    connect(addRowButton_, &QToolButton::clicked, this, [this] { addLevel(TableInsert::Widest); });
    connect(addAboveButton_, &QToolButton::clicked, this, [this] { addLevel(TableInsert::Above); });
    connect(addBelowButton_, &QToolButton::clicked, this, [this] { addLevel(TableInsert::Below); });
    connect(removeRowButton_, &QToolButton::clicked, this, &ColorSchemeEditor::deleteSelectedLevel);
    for (QToolButton* button : {addRowButton_, addAboveButton_, addBelowButton_, removeRowButton_}) buttons->addWidget(button);
    buttons->addStretch(1);
    tableLayout->addLayout(buttons);

    table_ = new QTableWidget(0, 3, tablePage);
    table_->setObjectName(QStringLiteral("colorSchemeTable"));
    table_->setHorizontalHeaderLabels({tr("Value"), tr("Colour"), tr("Colour above")});
    table_->verticalHeader()->setVisible(false);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    table_->setColumnWidth(1, 90);
    table_->setColumnWidth(2, 90);
    connect(table_, &QTableWidget::cellChanged, this, &ColorSchemeEditor::tableItemChanged);
    connect(table_, &QTableWidget::currentCellChanged, this, [this] { if (!loading_) selectLevelOfRow(); });
    tableLayout->addWidget(table_, 1);
    tabs_->addTab(tablePage, tr("Table"));
    connect(tabs_, &QTabWidget::currentChanged, this, [this] { refreshAll(); });
    return tabs_;
}

QWidget* ColorSchemeEditor::createToolbar()
{
    auto* bar = new QWidget(this);
    auto* layout = new QVBoxLayout(bar);
    layout->setContentsMargins(0, 24, 0, 0);
    layout->setSpacing(2);
    autoApplyButton_ = ToolButton(TextIcon(QStringLiteral("✓"), QColor(0, 130, 0), 12),
        tr("Auto-apply: the map follows every change at once"), bar, true);
    discreteButton_ = ToolButton(DiscreteIcon(), tr("Make discrete: bands of one colour at a fixed step"), bar);
    logButton_ = ToolButton(LogIcon(), tr("Logarithmic scale (positive values only)"), bar, true);
    reverseButton_ = ToolButton(TextIcon(QStringLiteral("⇅")), tr("Reverse the scheme"), bar);
    anchorsButton_ = ToolButton(LockIcon(QStringLiteral("↕")), tr("Keep the levels on their values when the ends of the scale change"), bar, true);
    zeroButton_ = ToolButton(LockIcon(QStringLiteral("0")), tr("Keep a level at zero when the ends change"), bar, true);
    deleteLevelButton_ = ToolButton(TextIcon(QStringLiteral("✕"), QColor(190, 0, 0)), tr("Delete the selected level"), bar);
    twoColorButton_ = ToolButton(TwoColorIcon(), tr("Two-colour level: one colour below it, another above (a band edge)"), bar, true);
    resetButton_ = ToolButton(TextIcon(QStringLiteral("⟲")), tr("Back to the scheme the window opened with"), bar);
    undoButton_ = ToolButton(TextIcon(QStringLiteral("↶")), tr("Undo (Ctrl+Z)"), bar);
    redoButton_ = ToolButton(TextIcon(QStringLiteral("↷")), tr("Redo (Ctrl+Y)"), bar);
    logButton_->setVisible(context_.canUseLogarithmicScale);
    anchorsButton_->setChecked(context_.anchorLevelsByDefault);

    connect(autoApplyButton_, &QToolButton::toggled, this, [this](bool on) { if (on) applyNow(); });
    connect(discreteButton_, &QToolButton::clicked, this, &ColorSchemeEditor::makeDiscreteFromUi);
    connect(logButton_, &QToolButton::toggled, this, [this](bool on) { if (!loading_) setLogarithmic(on); });
    connect(reverseButton_, &QToolButton::clicked, this, &ColorSchemeEditor::reverseScheme);
    connect(deleteLevelButton_, &QToolButton::clicked, this, &ColorSchemeEditor::deleteSelectedLevel);
    connect(twoColorButton_, &QToolButton::toggled, this, [this] {
        if (!loading_ && !scale_->toggleTwoColor()) refreshSelection();
    });
    connect(resetButton_, &QToolButton::clicked, this, &ColorSchemeEditor::resetToInitial);
    connect(undoButton_, &QToolButton::clicked, this, &ColorSchemeEditor::undo);
    connect(redoButton_, &QToolButton::clicked, this, &ColorSchemeEditor::redo);
    for (QToolButton* button : {autoApplyButton_, discreteButton_, logButton_, reverseButton_, anchorsButton_,
                                zeroButton_, deleteLevelButton_, twoColorButton_, resetButton_, undoButton_, redoButton_})
        layout->addWidget(button);
    layout->addStretch(1);
    return bar;
}

void ColorSchemeEditor::createLevelMenu()
{
    levelMenu_ = new QMenu(this);
    deleteLevelAction_ = levelMenu_->addAction(tr("Delete level"), this, &ColorSchemeEditor::deleteSelectedLevel);
    twoColorAction_ = levelMenu_->addAction(tr("Two-colour level"));
    twoColorAction_->setCheckable(true);
    connect(twoColorAction_, &QAction::triggered, this, [this] { scale_->toggleTwoColor(); });
    connect(scale_, &ColorScaleWidget::levelMenuRequested, this, [this](const QPoint& position) {
        const int level = scale_->selectedLevel();
        const bool inner = level > 0 && level < static_cast<int>(scheme_.levels.size()) - 1;
        deleteLevelAction_->setEnabled(inner && own_);
        twoColorAction_->setEnabled(inner && own_);
        twoColorAction_->setChecked(inner && scheme_.levels[static_cast<std::size_t>(level)].isTwoColor());
        levelMenu_->popup(position);
    });
}

// ── State ───────────────────────────────────────────────────────────────────

ValueRange ColorSchemeEditor::range() const
{
    return context_.canDefineLimits && limitsDefined_ ? limits_ : ValueRange{context_.dataLow, context_.dataHigh};
}

bool ColorSchemeEditor::rangeValid() const
{
    const auto [low, high] = range();
    return IsFinite(low) && IsFinite(high) && high > low;
}

bool ColorSchemeEditor::logScale() const
{
    const auto [low, high] = range();
    return context_.canUseLogarithmicScale && scheme_.logarithmic && PaletteValueScale::canUseLogarithm(low, high);
}

void ColorSchemeEditor::loadInitialState()
{
    const QString reference = context_.paletteReference.isEmpty() ? catalog_->defaultName() : context_.paletteReference;
    const QString name = catalog_->nameOfReference(reference);
    if (!name.isEmpty()) {
        own_ = false;
        sharedName_ = name;
        scheme_ = *catalog_->scheme(name);
    } else {
        own_ = true;
        scheme_ = ColorScheme::fromReference(reference);
        sharedName_ = catalog_->exists(scheme_.baseName) ? scheme_.baseName : catalog_->defaultName();
    }
    limitsDefined_ = context_.canDefineLimits && context_.definedLimits.has_value();
    limits_ = context_.definedLimits.value_or(ValueRange{context_.dataLow, context_.dataHigh});
    fillSchemeCombo();
    resetHistory();
}

void ColorSchemeEditor::resetHistory()
{
    history_.clear();
    resetState_ = snapshot();
    history_.push_back(*resetState_);
    historyIndex_ = 0;
    refreshAll();
}

ColorSchemeEditor::State ColorSchemeEditor::snapshot() const
{
    return State{scheme_, own_, sharedName_, limitsDefined_, limits_};
}

void ColorSchemeEditor::restore(const State& state)
{
    scheme_ = state.scheme;
    own_ = state.own;
    sharedName_ = state.sharedName;
    limitsDefined_ = state.limitsDefined;
    limits_ = state.limits;
}

void ColorSchemeEditor::commit()
{
    if (historyIndex_ + 1 < static_cast<int>(history_.size()))
        history_.erase(history_.begin() + historyIndex_ + 1, history_.end());
    history_.push_back(snapshot());
    if (static_cast<int>(history_.size()) > HistoryLimit) history_.erase(history_.begin());
    historyIndex_ = static_cast<int>(history_.size()) - 1;
    refreshAll();
    if (autoApplyButton_->isChecked()) applyNow();
}

void ColorSchemeEditor::undo()
{
    if (historyIndex_ <= 0) return;
    restore(history_[static_cast<std::size_t>(--historyIndex_)]);
    afterHistoryMove();
}

void ColorSchemeEditor::redo()
{
    if (!canRedo()) return;
    restore(history_[static_cast<std::size_t>(++historyIndex_)]);
    afterHistoryMove();
}

void ColorSchemeEditor::afterHistoryMove()
{
    refreshAll();
    if (autoApplyButton_->isChecked()) applyNow();
}

void ColorSchemeEditor::resetToInitial()
{
    if (!resetState_) return;
    restore(*resetState_);
    commit();
}

ColorSchemeChoice ColorSchemeEditor::choice() const
{
    ColorSchemeChoice result;
    const auto shared = catalog_->scheme(sharedName_);
    // A shared scheme changed since it was shown goes as the colours shown.
    const bool own = own_ || !shared || !scheme_.sameColorsAs(*shared);
    if (own) {
        result.scheme = scheme_;
        result.scheme.name.clear();
        if (result.scheme.baseName.isEmpty()) result.scheme.baseName = sharedName_;
        result.reference = result.scheme.reference();
    } else {
        result.scheme = *shared;
        result.sharedName = sharedName_;
        result.reference = catalog_->referenceOf(sharedName_);
    }
    if (context_.canDefineLimits && limitsDefined_) result.limits = limits_;
    return result;
}

void ColorSchemeEditor::applyNow()
{
    const ColorSchemeChoice made = choice();
    if (context_.apply) context_.apply(made);
    emit applied(made);
}

bool ColorSchemeEditor::finishEdit()
{
    // Taking the focus off a cell editor commits what was typed into it.
    if (QWidget* focused = QApplication::focusWidget(); focused && focused != table_ && table_->isAncestorOf(focused))
        table_->setFocus();
    return true;
}

// ── Edits ───────────────────────────────────────────────────────────────────

void ColorSchemeEditor::editScheme(const std::function<void(ColorScheme&)>& change)
{
    if (loading_) return;
    change(scheme_);
    own_ = true;
    commit();
}

void ColorSchemeEditor::editInterval(const std::function<void(ColorSchemeInterval&)>& change)
{
    if (loading_) return;
    const int interval = scale_->selectedInterval();
    editScheme([&](ColorScheme& scheme) { change(scheme.intervalAt(interval)); });
}

void ColorSchemeEditor::setSolid(const bool solid)
{
    const int interval = scale_->selectedInterval();
    if (loading_ || scheme_.interval(interval).solid == solid) return;
    editScheme([interval, solid](ColorScheme& scheme) {
        scheme.intervalAt(interval).solid = solid;
        if (solid && interval > 0) scheme.levels[static_cast<std::size_t>(interval)].twoColor = true;
    });
}

void ColorSchemeEditor::setInterpolation(const ColorInterpolation interpolation)
{
    if (!loading_ && scheme_.interval(scale_->selectedInterval()).interpolation != interpolation)
        editInterval([interpolation](ColorSchemeInterval& interval) { interval.interpolation = interpolation; });
}

void ColorSchemeEditor::sliderMoved(const std::function<void(ColorSchemeInterval&)>& change)
{
    if (loading_) return;
    change(scheme_.intervalAt(scale_->selectedInterval()));
    own_ = true;
    sliderPending_ = true;
    refreshAfterLiveChange();
    // Keyboard and wheel steps have no release: keep each as its own step.
    if (!saturationSlider_->isSliderDown() && !valueSlider_->isSliderDown()) commitSlider();
}

void ColorSchemeEditor::commitSlider()
{
    if (!sliderPending_) return;
    sliderPending_ = false;
    commit();
}

void ColorSchemeEditor::makeShared()
{
    if (loading_ || !own_) return;
    const auto shared = catalog_->scheme(sharedName_);
    if (!shared) return;
    own_ = false;
    scheme_ = *shared;
    commit();
}

void ColorSchemeEditor::makeOwn()
{
    if (loading_ || own_) return;
    own_ = true;
    scheme_.baseName = sharedName_;
    commit();
}

void ColorSchemeEditor::selectSharedScheme(const QString& name)
{
    if (loading_ || name.isEmpty() || (!own_ && name == sharedName_)) return;
    const auto picked = catalog_->scheme(name);
    if (!picked) return;
    sharedName_ = name;
    scheme_ = *picked;
    own_ = false;
    commit();
}

void ColorSchemeEditor::saveAsSharedFromUi()
{
    const QString name = nameEdit_->text().trimmed();
    if (name.isEmpty()) {
        QMessageBox::warning(this, caption(), tr("Enter the name the scheme is shared under."));
        nameEdit_->setFocus();
        return;
    }
    if (catalog_->isReservedName(name)) {
        QMessageBox::warning(this, caption(), tr("«%1» is the name of a standard scheme; choose another.").arg(name));
        return;
    }
    if (catalog_->isShared(name) &&
        QMessageBox::question(this, caption(), tr("A shared scheme «%1» exists. Replace it?").arg(name)) != QMessageBox::Yes)
        return;
    saveAsShared(name, false);
}

bool ColorSchemeEditor::saveAsShared(const QString& name, const bool confirmReplace)
{
    if (catalog_->isReservedName(name) || (confirmReplace && catalog_->isShared(name))) return false;
    ColorScheme shared = scheme_;
    shared.name = name;
    if (shared.baseName.isEmpty()) shared.baseName = sharedName_;
    const auto saved = catalog_->saveShared(shared);
    if (saved == ColorSchemeCatalog::SaveResult::Refused) return false;
    if (saved == ColorSchemeCatalog::SaveResult::NotWritten)
        QMessageBox::warning(this, caption(), tr("«%1» is offered to the layers, but it was not written: %2")
                             .arg(name, catalog_->lastError()));
    sharedName_ = name;
    scheme_ = *catalog_->scheme(name);
    own_ = false;
    fillSchemeCombo();
    commit();
    return true;
}

void ColorSchemeEditor::setLimitsDefined(const bool defined)
{
    if (loading_ || limitsDefined_ == defined || !context_.canDefineLimits) return;
    const ValueRange before = range();
    const bool beforeValid = rangeValid();
    if (defined && !(IsFinite(limits_.first) && IsFinite(limits_.second) && limits_.second > limits_.first))
        limits_ = defaultLimits();
    limitsDefined_ = defined;
    if (beforeValid && rangeValid()) remapLevels(before, range());
    commit();
}

ValueRange ColorSchemeEditor::defaultLimits() const
{
    const double low = context_.dataLow;
    const double high = context_.dataHigh;
    if (IsFinite(low) && IsFinite(high) && high > low) return {low, high};
    const double value = IsFinite(low) ? low : IsFinite(high) ? high : 0.0;
    const double spread = std::max(1.0, std::abs(value) * 0.1);
    return {value - spread, value + spread};
}

void ColorSchemeEditor::takeLimitsFromData()
{
    if (!context_.canDefineLimits || !(IsFinite(context_.dataLow) && IsFinite(context_.dataHigh) &&
                                       context_.dataHigh > context_.dataLow)) return;
    setLimits(context_.dataLow, context_.dataHigh);
}

void ColorSchemeEditor::setLimits(const double low, const double high)
{
    if (!context_.canDefineLimits || !(IsFinite(low) && IsFinite(high) && high > low)) return;
    const ValueRange before = range();
    const bool beforeValid = rangeValid();
    limits_ = {low, high};
    limitsDefined_ = true;
    if (beforeValid && rangeValid()) remapLevels(before, range());
    commit();
}

void ColorSchemeEditor::remapLevels(const ValueRange before, const ValueRange after)
{
    // Standard and shared schemes keep their levels when a layer changes its range.
    if (!own_) return;
    const bool log = scheme_.logarithmic;
    const bool anchors = anchorsButton_->isChecked();
    const bool lockZero = zeroButton_->isChecked() && !log && before.first < 0 && before.second > 0 &&
        after.first < 0 && after.second > 0;
    if (!anchors && !lockZero) return;
    const PaletteValueScale was(before.first, before.second, log);
    const PaletteValueScale now(after.first, after.second, log);
    if (lockZero) {
        const double zero = was.positionOf(0.0);
        const bool present = std::any_of(scheme_.levels.begin(), scheme_.levels.end(),
            [zero](const ColorSchemeLevel& level) { return std::abs(level.position - zero) < 1e-9; });
        if (!present) scheme_.insertLevel(zero);
    }
    // A level the start has passed takes the interval below along, one the end
    // has passed the interval above: what stays keeps its colours, and the end
    // takes the colour of the nearest level passed on that side.
    bool startTaken = false;
    for (int i = static_cast<int>(scheme_.levels.size()) - 2; i >= 1; --i) {
        double value = was.valueAt(scheme_.levels[static_cast<std::size_t>(i)].position);
        if (!anchors) value = value < 0 ? value * (after.first / before.first) : value * (after.second / before.second);
        const double position = now.positionOf(value);
        if (position <= 0) {
            if (!startTaken) {
                scheme_.levels.front().setColor(scheme_.levels[static_cast<std::size_t>(i)].above);
                startTaken = true;
            }
            scheme_.removeLevelBelowStart(i);
            continue;
        }
        if (!(position < 1)) {
            if (position >= 1) scheme_.levels.back().setColor(scheme_.levels[static_cast<std::size_t>(i)].below);
            scheme_.removeLevel(i);
            continue;
        }
        scheme_.levels[static_cast<std::size_t>(i)].position = position;
    }
    scheme_.normalize();
}

void ColorSchemeEditor::endEditDone()
{
    if (loading_ || !context_.canDefineLimits) return;
    // Typing an end fixes the limits; on an automatic scale the shown data
    // range is where they start.
    const ValueRange shown = range();
    double high = 0, low = 0;
    bool maxTyped = false, minTyped = false;
    if (!typedValue(maxEdit_, shown.second, &high, &maxTyped) ||
        !typedValue(minEdit_, shown.first, &low, &minTyped) || !(high > low)) {
        refreshAll();
        return;
    }
    if ((maxTyped || minTyped) && (!limitsDefined_ || high != limits_.second || low != limits_.first))
        setLimits(low, high);
}

bool ColorSchemeEditor::typedValue(QLineEdit* edit, const double limit, double* value, bool* typed) const
{
    // A box shows its limit rounded: only text the user typed gives a new limit.
    const QString shown = IsFinite(limit) ? format(limit) : QString();
    *typed = !edit->isReadOnly() && edit->text() != shown;
    if (!*typed) {
        *value = limit;
        return true;
    }
    return parse(edit->text(), value);
}

void ColorSchemeEditor::makeDiscreteFromUi()
{
    if (rangeValid()) {
        const auto [low, high] = range();
        const double suggested = niceStep((high - low) / 10.0);
        bool accepted = false;
        const QString unit = context_.unit.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(context_.unit);
        const QString text = QInputDialog::getText(this, tr("Discrete scheme"), tr("Band step%1:").arg(unit),
                                                   QLineEdit::Normal, format(suggested), &accepted);
        double step = 0;
        if (!accepted || !parse(text, &step) || !(step > 0)) return;
        if ((high - low) / step > 255) {
            QMessageBox::warning(this, caption(), tr("The step is too small: at most 256 bands."));
            return;
        }
        makeDiscreteWithStep(step);
        return;
    }
    bool accepted = false;
    const int count = QInputDialog::getInt(this, tr("Discrete scheme"), tr("Number of bands:"), 10, 2, 256, 1, &accepted);
    if (!accepted) return;
    std::vector<double> boundaries;
    for (int i = 1; i < count; ++i) boundaries.push_back(static_cast<double>(i) / count);
    editScheme([&boundaries](ColorScheme& scheme) { scheme.makeDiscrete(boundaries); });
}

void ColorSchemeEditor::makeDiscreteWithStep(const double step)
{
    if (!rangeValid() || !(step > 0)) return;
    const auto [low, high] = range();
    if ((high - low) / step > 255) return;
    const PaletteValueScale scale(low, high, logScale());
    std::vector<double> boundaries;
    // Counted, not added up: a step too fine must not keep the loop going.
    const double first = std::floor(low / step) + 1;
    for (int k = 0; k < 256; ++k) {
        const double value = (first + k) * step;
        if (value >= high - step * 1e-9) break;
        if (value > low) boundaries.push_back(scale.positionOf(value));
    }
    editScheme([&boundaries](ColorScheme& scheme) { scheme.makeDiscrete(boundaries); });
}

void ColorSchemeEditor::reverseScheme()
{
    editScheme([](ColorScheme& scheme) { scheme.reverse(); });
}

void ColorSchemeEditor::setLogarithmic(const bool logarithmic)
{
    if (scheme_.logarithmic == logarithmic) return;
    editScheme([logarithmic](ColorScheme& scheme) { scheme.logarithmic = logarithmic; });
}

void ColorSchemeEditor::setUndefinedColor(const std::optional<QRgb> color)
{
    if (scheme_.undefinedColor == color) return;
    editScheme([color](ColorScheme& scheme) { scheme.undefinedColor = color; });
}

void ColorSchemeEditor::selectLevel(const int index)
{
    if (index < 0 || index >= static_cast<int>(scheme_.levels.size())) return;
    scale_->setSelectedLevel(index);
    scale_->setSelectedInterval(std::clamp(index - 1, 0, static_cast<int>(scheme_.levels.size()) - 2));
    refreshAll();
}

void ColorSchemeEditor::setLevelColor(const int index, const QRgb color, const int side)
{
    if (index < 0 || index >= static_cast<int>(scheme_.levels.size())) return;
    editScheme([index, color, side](ColorScheme& scheme) {
        ColorSchemeLevel& level = scheme.levels[static_cast<std::size_t>(index)];
        if (side == 1) level.above = color;
        else if (side == 2 || level.isTwoColor()) level.below = color;
        else level.setColor(color);
    });
}

void ColorSchemeEditor::setLevelValue(const int index, const double value)
{
    const int last = static_cast<int>(scheme_.levels.size()) - 1;
    if (index < 0 || index > last) return;
    if (index == 0 || index == last) {
        // An end typed on an automatic scale fixes the limits from what is shown.
        const auto [low, high] = range();
        if (context_.canDefineLimits && (index == 0 ? value < high : value > low))
            setLimits(index == 0 ? value : low, index == 0 ? high : value);
        else refreshAll();
        return;
    }
    const double position = rangeValid() ? PaletteValueScale(range().first, range().second, logScale()).positionOf(value) : value;
    if (!(position >= ColorScheme::InnerMargin && position <= 1.0 - ColorScheme::InnerMargin)) {
        QMessageBox::warning(this, caption(), tr("%1 is outside the scale.").arg(format(value)));
        refreshAll();
        return;
    }
    scale_->setSelectedLevel(scheme_.moveLevel(index, position));
    own_ = true;
    commit();
}

void ColorSchemeEditor::deleteSelectedLevel()
{
    if (tabs_->currentIndex() == 1) selectLevelOfRow();
    scale_->removeSelectedLevel();
}

void ColorSchemeEditor::addLevel(const TableInsert where)
{
    const int row = table_->currentRow();
    const int last = static_cast<int>(scheme_.levels.size()) - 1;
    const int level = tabs_->currentIndex() == 1 && row >= 0 ? last - row : scale_->selectedLevel();
    int interval = widestInterval();
    if (where == TableInsert::Above && level >= 0) interval = std::min(level, last - 1);
    else if (where == TableInsert::Below && level >= 0) interval = std::max(level - 1, 0);
    const double position = (scheme_.levels[static_cast<std::size_t>(interval)].position +
                             scheme_.levels[static_cast<std::size_t>(interval + 1)].position) / 2.0;
    const int added = scheme_.insertLevel(position);
    if (added < 0) {
        QMessageBox::warning(this, caption(), tr("A scheme holds at most %1 levels.").arg(PaletteReference::MaximumLevels));
        return;
    }
    scale_->setSelectedLevel(added);
    scale_->setSelectedInterval(std::max(0, added - 1));
    own_ = true;
    commit();
}

int ColorSchemeEditor::widestInterval() const
{
    int widest = 0;
    for (int i = 1; i + 1 < static_cast<int>(scheme_.levels.size()); ++i) {
        const auto width = [this](int k) {
            return scheme_.levels[static_cast<std::size_t>(k + 1)].position - scheme_.levels[static_cast<std::size_t>(k)].position;
        };
        if (width(i) > width(widest)) widest = i;
    }
    return widest;
}

void ColorSchemeEditor::selectLevelOfRow()
{
    const int row = table_->currentRow();
    if (row < 0) return;
    const int index = static_cast<int>(scheme_.levels.size()) - 1 - row;
    scale_->setSelectedLevel(index);
    scale_->setSelectedInterval(std::clamp(index - 1, 0, static_cast<int>(scheme_.levels.size()) - 2));
    refreshSelection();
}

void ColorSchemeEditor::tableItemChanged(const int row, const int column)
{
    if (loading_ || column != 0) return;
    const int index = static_cast<int>(scheme_.levels.size()) - 1 - row;
    double value = 0;
    if (!parse(table_->item(row, 0)->text(), &value)) {
        QTimer::singleShot(0, this, [this] { refreshAll(); });
        return;
    }
    // The table is filled anew on a commit: not from inside its own signal.
    QTimer::singleShot(0, this, [this, index, value] { setLevelValue(index, value); });
}

// ── Showing the state ───────────────────────────────────────────────────────

bool ColorSchemeEditor::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == scale_ && event->type() == QEvent::Resize) placeEndEdits();
    return QWidget::eventFilter(watched, event);
}

void ColorSchemeEditor::placeEndEdits()
{
    const int x = scale_->valuesLeft();
    maxEdit_->move(x, std::max(0, scale_->barTop() - maxEdit_->height() / 2));
    minEdit_->move(x, std::min(scale_->height() - minEdit_->height(), scale_->barBottom() - minEdit_->height() / 2));
    const int labelX = x + maxEdit_->width() + 6;
    maxLabel_->move(labelX, maxEdit_->y() + (maxEdit_->height() - maxLabel_->sizeHint().height()) / 2);
    minLabel_->move(labelX, minEdit_->y() + (minEdit_->height() - minLabel_->sizeHint().height()) / 2);
}

void ColorSchemeEditor::refreshAfterLiveChange()
{
    scale_->update();
    statusLabel_->setText(statusText());
}

void ColorSchemeEditor::refreshSelection()
{
    loading_ = true;
    refreshIntervalControls();
    refreshToolbar();
    scale_->layoutSwatches();
    scale_->update();
    loading_ = false;
}

void ColorSchemeEditor::refreshAll()
{
    loading_ = true;
    const bool canDefine = context_.canDefineLimits;
    statusLabel_->setText(statusText());
    sharedRadio_->setChecked(!own_);
    ownRadio_->setChecked(own_);
    schemeCombo_->setEnabled(!own_);
    schemeCombo_->setCurrentIndex(schemeCombo_->findData(sharedName_));
    const bool canPublish = own_ && context_.canPublishShared;
    nameLabel_->setVisible(canPublish);
    nameEdit_->setVisible(canPublish);
    saveSharedButton_->setVisible(canPublish);
    if (canPublish && nameEdit_->text().trimmed().isEmpty())
        nameEdit_->setText(catalog_->freeSharedName(scheme_.baseName.isEmpty() ? sharedName_ : scheme_.baseName));
    else if (!own_) nameEdit_->clear();

    limitsDefinedRadio_->setEnabled(canDefine);
    limitsAutoRadio_->setEnabled(canDefine);
    limitsDefinedRadio_->setChecked(canDefine && limitsDefined_);
    limitsAutoRadio_->setChecked(!canDefine || !limitsDefined_);
    fromDataButton_->setEnabled(canDefine && IsFinite(context_.dataLow) && IsFinite(context_.dataHigh) &&
                                context_.dataHigh > context_.dataLow);

    if (scheme_.undefinedColor) undefinedButton_->setColor(*scheme_.undefinedColor);
    else undefinedButton_->setEmpty(true);
    undefinedButton_->setEnabled(own_);
    undefinedClearButton_->setEnabled(own_ && scheme_.undefinedColor.has_value());

    scale_->setReadOnly(!own_);
    scale_->setScheme(&scheme_);
    const bool valid = rangeValid();
    const ValueRange current = range();
    const bool log = logScale();
    scale_->setValueText([this, valid, current, log](double position) {
        return valid ? format(PaletteValueScale(current.first, current.second, log).valueAt(position))
                     : QLocale().toString(position, 'g', 3);
    });
    scale_->setEndValuesInBoxes(valid);
    const bool endBoxes = valid || (canDefine && limitsDefined_);
    maxEdit_->setVisible(endBoxes);
    minEdit_->setVisible(endBoxes);
    maxLabel_->setVisible(endBoxes);
    minLabel_->setVisible(endBoxes);
    maxEdit_->setReadOnly(!canDefine);
    minEdit_->setReadOnly(!canDefine);
    maxEdit_->setText(IsFinite(current.second) ? format(current.second) : QString());
    minEdit_->setText(IsFinite(current.first) ? format(current.first) : QString());
    placeEndEdits();

    refreshTable();
    refreshIntervalControls();
    refreshToolbar();
    scale_->update();
    loading_ = false;
}

void ColorSchemeEditor::refreshTable()
{
    const bool twoColors = std::any_of(scheme_.levels.begin(), scheme_.levels.end(),
                                       [](const ColorSchemeLevel& level) { return level.isTwoColor(); });
    table_->setColumnHidden(2, !twoColors);
    table_->horizontalHeaderItem(1)->setText(twoColors ? tr("Colour below") : tr("Colour"));
    const QString unit = context_.unit.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(context_.unit);
    table_->horizontalHeaderItem(0)->setText(tr("Value") + unit);
    const int count = static_cast<int>(scheme_.levels.size());
    table_->setRowCount(count);
    const bool valid = rangeValid();
    const PaletteValueScale scale(range().first, range().second, logScale());
    // Every value is typed in place: a level of a shared scheme makes the layer's
    // own copy, an end fixes the limits of the scale (see setLevelValue).
    const bool endsEditable = context_.canDefineLimits && valid;
    for (int row = 0; row < count; ++row) {
        const int index = count - 1 - row;
        const ColorSchemeLevel& level = scheme_.levels[static_cast<std::size_t>(index)];
        auto* value = new QTableWidgetItem(valid ? format(scale.valueAt(level.position))
                                                 : QLocale().toString(level.position, 'g', 6));
        const bool end = index == 0 || index == count - 1;
        Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
        if (!end || endsEditable) flags |= Qt::ItemIsEditable;
        value->setFlags(flags);
        table_->setItem(row, 0, value);
        for (int side = 1; side <= 2; ++side) {
            const int column = side;
            auto* swatch = qobject_cast<ColorSwatchButton*>(table_->cellWidget(row, column));
            if (!swatch) {
                swatch = new ColorSwatchButton(table_);
                table_->setCellWidget(row, column, swatch);
                connect(swatch, &ColorSwatchButton::colorPicked, this, [this, swatch](QRgb color) {
                    const int at = swatch->property("level").toInt();
                    const int which = swatch->property("side").toInt();
                    QTimer::singleShot(0, this, [this, at, color, which] { setLevelColor(at, color, which); });
                });
            }
            // Column 1 is the colour below (side 2) of a two-colour level, else its one colour.
            const int levelSide = column == 1 ? (level.isTwoColor() ? 2 : 0) : 1;
            swatch->setProperty("level", index);
            swatch->setProperty("side", levelSide);
            swatch->setColor(levelSide == 1 ? level.above : level.below);
            swatch->setEnabled(own_ && (column == 1 || level.isTwoColor()));
            swatch->setEmpty(column == 2 && !level.isTwoColor());
        }
    }
    const int selected = scale_->selectedLevel();
    if (selected >= 0 && selected < count) table_->setCurrentCell(count - 1 - selected, 0);
}

void ColorSchemeEditor::refreshIntervalControls()
{
    const ColorSchemeInterval interval = scheme_.interval(scale_->selectedInterval());
    hsvMaxRadio_->setChecked(interval.interpolation == ColorInterpolation::HsvMax);
    hsvMinRadio_->setChecked(interval.interpolation == ColorInterpolation::HsvMin);
    rgbRadio_->setChecked(interval.interpolation == ColorInterpolation::Rgb);
    const bool hsv = interval.interpolation != ColorInterpolation::Rgb;
    solidCheck_->setChecked(interval.solid);
    solidCheck_->setEnabled(own_);
    // A one-colour interval has no gradient to set.
    const bool editable = own_ && !interval.solid;
    hsvMaxRadio_->setEnabled(editable);
    hsvMinRadio_->setEnabled(editable);
    rgbRadio_->setEnabled(editable);
    emphasizeCheck_->setChecked(interval.emphasize);
    emphasizeCheck_->setEnabled(editable && hsv);
    nonLinearCheck_->setChecked(interval.nonLinear);
    nonLinearCheck_->setEnabled(editable);
    saturationSlider_->setValue(static_cast<int>(std::lround((1.0 - interval.saturation) * 100)));
    valueSlider_->setValue(static_cast<int>(std::lround((1.0 - interval.value) * 100)));
    saturationSlider_->setEnabled(editable && hsv);
    valueSlider_->setEnabled(editable && hsv);
}

void ColorSchemeEditor::refreshToolbar()
{
    const int selected = scale_->selectedLevel();
    const bool editable = own_;
    const bool inner = editable && selected > 0 && selected < static_cast<int>(scheme_.levels.size()) - 1;
    const auto [low, high] = range();
    autoApplyButton_->setEnabled(true);
    discreteButton_->setEnabled(editable);
    reverseButton_->setEnabled(editable);
    anchorsButton_->setEnabled(editable);
    logButton_->setEnabled(context_.canUseLogarithmicScale && editable &&
                           (scheme_.logarithmic || (rangeValid() && PaletteValueScale::canUseLogarithm(low, high))));
    logButton_->setChecked(scheme_.logarithmic);
    zeroButton_->setEnabled(editable && rangeValid() && low < 0 && high > 0 && !logScale());
    deleteLevelButton_->setEnabled(inner);
    removeRowButton_->setEnabled(inner);
    addRowButton_->setEnabled(editable);
    addAboveButton_->setEnabled(editable && selected >= 0);
    addBelowButton_->setEnabled(editable && selected >= 0);
    twoColorButton_->setEnabled(inner);
    twoColorButton_->setChecked(inner && scheme_.levels[static_cast<std::size_t>(selected)].isTwoColor());
    undoButton_->setEnabled(canUndo());
    redoButton_->setEnabled(canRedo());
    resetButton_->setEnabled(resetState_.has_value() && historyIndex_ > 0);
}

void ColorSchemeEditor::fillSchemeCombo()
{
    const bool wasLoading = loading_;
    loading_ = true;
    schemeCombo_->clear();
    for (const QString& name : catalog_->names()) {
        const auto scheme = catalog_->scheme(name);
        if (!scheme) continue;
        const QString label = catalog_->isShared(name) ? tr("%1 (shared)").arg(name) : name;
        schemeCombo_->addItem(SchemePreview(*scheme, QSize(64, 14)), label, name);
    }
    schemeCombo_->setCurrentIndex(schemeCombo_->findData(sharedName_));
    loading_ = wasLoading;
}

QString ColorSchemeEditor::statusText() const
{
    const QString property = context_.propertyName.isEmpty() ? tr("the layer") : context_.propertyName;
    return own_ ? tr("«%1» is drawn in its own scheme, made from «%2».")
                      .arg(property, scheme_.baseName.isEmpty() ? sharedName_ : scheme_.baseName)
                : tr("«%1» is drawn in the shared scheme «%2».").arg(property, sharedName_);
}

QString ColorSchemeEditor::caption() const
{
    return window() ? window()->windowTitle() : tr("Palette");
}

QString ColorSchemeEditor::format(const double value) const
{
    if (context_.decimals) return QLocale().toString(value, 'f', std::clamp(*context_.decimals, 0, 15));
    return QLocale().toString(value, 'g', 6);
}

bool ColorSchemeEditor::parse(const QString& text, double* value)
{
    const QString trimmed = text.trimmed();
    bool ok = false;
    double parsed = QLocale().toDouble(trimmed, &ok);
    if (!ok) parsed = QLocale::c().toDouble(QString(trimmed).replace(QLatin1Char(','), QLatin1Char('.')), &ok);
    if (!ok || !std::isfinite(parsed)) return false;
    *value = parsed;
    return true;
}

double ColorSchemeEditor::niceStep(const double raw)
{
    if (!(raw > 0) || !std::isfinite(raw)) return 1.0;
    const double power = std::pow(10.0, std::floor(std::log10(raw)));
    const double unit = raw / power;
    const double nice = unit < 1.5 ? 1 : unit < 3.5 ? 2 : unit < 7.5 ? 5 : 10;
    return nice * power;
}

// ── The window ──────────────────────────────────────────────────────────────

ColorSchemeDialog::ColorSchemeDialog(ColorSchemeEditContext context, QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("colorSchemeDialog"));
    setWindowTitle(context.propertyName.isEmpty() ? tr("Palette") : tr("Palette — %1").arg(context.propertyName));
    setSizeGripEnabled(true);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 8);
    editor_ = new ColorSchemeEditor(std::move(context), this);
    layout->addWidget(editor_, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->setContentsMargins(8, 0, 8, 0);
    layout->addWidget(buttons);
    // Only what the layer document accepts leaves the window.
    const auto valid = [this] {
        QString error;
        if (PaletteReference::Validate(editor_->choice().reference, &error)) return true;
        QMessageBox::warning(this, windowTitle(), tr("This scheme cannot be stored with the layer: %1").arg(error));
        return false;
    };
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [this, valid] {
        if (editor_->finishEdit() && valid()) editor_->applyNow();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, [this, valid] {
        if (!editor_->finishEdit() || !valid()) return;
        editor_->applyNow();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    resize(640, 720);
}
