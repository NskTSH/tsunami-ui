#include "PropertyGrid.h"

#include <QAbstractSpinBox>
#include <QComboBox>
#include <QEvent>
#include <QHeaderView>
#include <QPainter>
#include <QScopedValueRollback>
#include <QStyledItemDelegate>
#include <QTextLayout>
#include <QTimer>
#include <QTreeWidgetItemIterator>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>

namespace {

int LabelMargin(const PropertyGrid& grid)
{
    return grid.style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, &grid) + 1;
}

int BranchWidth(const PropertyGrid& grid, const QTreeWidgetItem* item)
{
    int depth = grid.rootIsDecorated() ? 1 : 0;
    for (auto* parent = item->parent(); parent; parent = parent->parent()) ++depth;
    return depth * grid.indentation();
}

qreal LayoutLabel(QTextLayout& layout, int width, Qt::LayoutDirection direction)
{
    QTextOption option;
    option.setTextDirection(direction);
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);
    layout.beginLayout();
    qreal height = 0;
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(std::max(width, 1));
        line.setPosition(QPointF(0, height));
        height += line.height();
    }
    layout.endLayout();
    return height;
}

class PropertyNameDelegate final : public QStyledItemDelegate
{
public:
    explicit PropertyNameDelegate(PropertyGrid* grid) : QStyledItemDelegate(grid), grid_(grid) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const QSize base = QStyledItemDelegate::sizeHint(option, index);
        QStyleOptionViewItem cell(option);
        initStyleOption(&cell, index);
        if (cell.text.isEmpty()) return base;

        const auto* item = grid_->itemFromIndex(index);
        const int width = item->isFirstColumnSpanned() ? grid_->viewport()->width() : grid_->columnWidth(0);
        const int textWidth = width - BranchWidth(*grid_, item) - 2 * LabelMargin(*grid_);
        if (cell.fontMetrics.horizontalAdvance(cell.text) <= textWidth) return base;
        QTextLayout layout(cell.text, cell.font);
        const int height = qCeil(LayoutLabel(layout, textWidth, cell.direction));
        return {base.width(), std::max(height, base.height())};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem cell(option);
        initStyleOption(&cell, index);
        const int margin = LabelMargin(*grid_);
        const QRect rect = cell.rect.adjusted(margin, 0, -margin, 0);
        if (cell.fontMetrics.horizontalAdvance(cell.text) <= rect.width()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        QTextLayout layout(cell.text, cell.font);
        const qreal height = LayoutLabel(layout, rect.width(), cell.direction);
        cell.text.clear();
        grid_->style()->drawControl(QStyle::CE_ItemViewItem, &cell, painter, grid_);
        painter->save();
        painter->setClipRect(rect, Qt::IntersectClip);
        const auto group = cell.state.testFlag(QStyle::State_Enabled) ? QPalette::Current : QPalette::Disabled;
        const auto role = cell.state.testFlag(QStyle::State_Selected) ? QPalette::HighlightedText : QPalette::Text;
        painter->setPen(cell.palette.color(group, role));
        layout.draw(painter, QPointF(rect.left(), rect.top() + std::max<qreal>(0, (rect.height() - height) / 2)));
        painter->restore();
    }

private:
    const PropertyGrid* grid_;
};

} // namespace

PropertyGrid::PropertyGrid(QWidget* parent)
    : QTreeWidget(parent)
{
    setColumnCount(2);
    setHeaderLabels({tr("Property"), tr("Value")});
    setRootIsDecorated(true);
    setIndentation(10);
    setSelectionMode(QAbstractItemView::NoSelection);
    setFocusPolicy(Qt::NoFocus);
    setAlternatingRowColors(true);
    setUniformRowHeights(false);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    header()->setSectionResizeMode(0, QHeaderView::Interactive);
    header()->setStretchLastSection(true);
    // The stretch starts at Qt's stored section size. Let values shrink with a narrow viewport.
    header()->resizeSection(1, header()->minimumSectionSize());
    setItemDelegateForColumn(0, new PropertyNameDelegate(this));
    connect(header(), &QHeaderView::sectionResized, this, [this](int column, int, int size) {
        if (column != 0) return;
        if (!fittingNameColumn_ && isVisible()) userNameWidth_ = size;
        scheduleDelayedItemsLayout();
    });
    connect(model(), &QAbstractItemModel::rowsInserted, this, &PropertyGrid::scheduleColumnFit);
    connect(model(), &QAbstractItemModel::rowsRemoved, this, &PropertyGrid::scheduleColumnFit);
    connect(model(), &QAbstractItemModel::modelReset, this, &PropertyGrid::scheduleColumnFit);
    connect(model(), &QAbstractItemModel::dataChanged, this, &PropertyGrid::scheduleColumnFit);
    connect(model(), &QAbstractItemModel::headerDataChanged, this, &PropertyGrid::scheduleColumnFit);
}

QTreeWidgetItem* PropertyGrid::addCategory(const QString& title)
{
    auto* item = new QTreeWidgetItem(this);
    item->setText(0, title);
    item->setFirstColumnSpanned(true);
    item->setFlags(Qt::ItemIsEnabled);
    QFont font = item->font(0);
    font.setBold(true);
    item->setFont(0, font);
    item->setBackground(0, palette().brush(QPalette::Button));
    item->setExpanded(true);
    return item;
}

QTreeWidgetItem* PropertyGrid::addRow(QTreeWidgetItem* category, const QString& name, QWidget* editor,
                                      const QString& toolTip)
{
    auto* item = new QTreeWidgetItem(category);
    item->setText(0, name);
    item->setFlags(Qt::ItemIsEnabled);
    if (!toolTip.isEmpty()) item->setToolTip(0, toolTip);
    setItemWidget(item, 1, editor);
    guardWheel(editor);
    category->setExpanded(true);
    return item;
}

QTreeWidgetItem* PropertyGrid::addSpanningRow(QTreeWidgetItem* category, QWidget* widget)
{
    auto* item = new QTreeWidgetItem(category);
    item->setFirstColumnSpanned(true);
    item->setFlags(Qt::ItemIsEnabled);
    setItemWidget(item, 0, widget);
    guardWheel(widget);
    category->setExpanded(true);
    return item;
}

void PropertyGrid::guardWheel(QWidget* editor)
{
    QList<QWidget*> editors;
    if (qobject_cast<QAbstractSpinBox*>(editor) || qobject_cast<QComboBox*>(editor)) editors.append(editor);
    for (QAbstractSpinBox* spin : editor->findChildren<QAbstractSpinBox*>()) editors.append(spin);
    for (QComboBox* combo : editor->findChildren<QComboBox*>()) editors.append(combo);
    for (QWidget* widget : editors) {
        widget->setFocusPolicy(Qt::StrongFocus);
        widget->installEventFilter(this);
    }
}

bool PropertyGrid::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Wheel) {
        auto* widget = qobject_cast<QWidget*>(watched);
        if (widget && !widget->hasFocus()) {
            wheelEvent(static_cast<QWheelEvent*>(event));
            return true;
        }
    }
    return QTreeWidget::eventFilter(watched, event);
}

bool PropertyGrid::viewportEvent(QEvent* event)
{
    if (event->type() == QEvent::Resize || event->type() == QEvent::Show) scheduleColumnFit();
    return QTreeWidget::viewportEvent(event);
}

void PropertyGrid::changeEvent(QEvent* event)
{
    QTreeWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) scheduleColumnFit();
}

void PropertyGrid::scheduleColumnFit()
{
    if (columnFitPending_) return;
    columnFitPending_ = true;
    QTimer::singleShot(0, this, [this] {
        columnFitPending_ = false;
        fitNameColumn();
    });
}

void PropertyGrid::fitNameColumn()
{
    const int padding = 2 * LabelMargin(*this) + 1;
    int width = header()->sectionSizeHint(0);
    for (QTreeWidgetItemIterator it(this); *it; ++it) {
        const auto* item = *it;
        if (item->isFirstColumnSpanned()) continue;
        const QFontMetrics metrics(item->font(0).resolve(font()));
        width = std::max(width, metrics.horizontalAdvance(item->text(0)) + BranchWidth(*this, item) + padding);
    }
    // A scroll area may clip the form at its own minimum width. Leave room for
    // values in the part of the grid the user can actually see.
    const int visibleWidth = viewport()->visibleRegion().boundingRect().width();
    const int available = visibleWidth > 0 ? visibleWidth : viewport()->width();
    const int maximum = available * 3 / 5;
    const QScopedValueRollback<bool> fitting(fittingNameColumn_, true);
    setColumnWidth(0, std::min(userNameWidth_ > 0 ? userNameWidth_ : width, maximum));
    scheduleDelayedItemsLayout();
}
