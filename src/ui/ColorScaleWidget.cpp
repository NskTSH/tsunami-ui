#include "ColorScaleWidget.h"

#include <QColorDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygon>

#include <cmath>
#include <set>

namespace {

const QColor ThumbColor(Qt::white);
const QColor ThumbBorder(100, 100, 100);
const QColor SelectedThumbColor(70, 70, 70);
const QColor BarBorder(160, 160, 160);
const QColor ChequerLight(Qt::white);
const QColor ChequerDark(204, 204, 204);

std::function<bool(QRgb, QRgb*)>& PickerHook()
{
    static std::function<bool(QRgb, QRgb*)> hook;
    return hook;
}

void FillChequer(QPainter& painter, const QRect& area, const int cell)
{
    for (int y = area.top(); y <= area.bottom(); y += cell) {
        for (int x = area.left(); x <= area.right(); x += cell) {
            const bool odd = (((y - area.top()) / cell) + ((x - area.left()) / cell)) % 2 == 1;
            painter.fillRect(QRect(x, y, std::min(cell, area.right() + 1 - x), std::min(cell, area.bottom() + 1 - y)),
                             odd ? ChequerDark : ChequerLight);
        }
    }
}

} // namespace

ColorSwatchButton::ColorSwatchButton(QWidget* parent)
    : QToolButton(parent)
{
    setAutoRaise(false);
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::PointingHandCursor);
    connect(this, &QToolButton::clicked, this, &ColorSwatchButton::pick);
}

void ColorSwatchButton::setColor(const QRgb color)
{
    color_ = color;
    empty_ = false;
    setToolTip(tr("%1 (opacity %2 %)").arg(QColor::fromRgba(color).name(QColor::HexRgb))
               .arg(qRound(qAlpha(color) * 100.0 / 255.0)));
    update();
}

void ColorSwatchButton::setEmpty(const bool empty)
{
    empty_ = empty;
    update();
}

void ColorSwatchButton::setPicker(std::function<bool(QRgb, QRgb*)> picker)
{
    PickerHook() = std::move(picker);
}

void ColorSwatchButton::pick()
{
    QRgb picked = color_;
    if (PickerHook()) {
        if (!PickerHook()(color_, &picked)) return;
    } else {
        const QColor chosen = QColorDialog::getColor(QColor::fromRgba(color_), this, tr("Colour"),
                                                     QColorDialog::ShowAlphaChannel);
        if (!chosen.isValid()) return;
        picked = chosen.rgba();
    }
    setColor(picked);
    emit colorPicked(picked);
}

void ColorSwatchButton::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    const QRect area = rect().adjusted(1, 1, -2, -2);
    painter.fillRect(rect(), palette().button());
    if (empty_) {
        painter.fillRect(area, palette().base());
        painter.setPen(QPen(palette().mid().color(), 1));
        painter.drawLine(area.topLeft(), area.bottomRight());
        painter.drawLine(area.topRight(), area.bottomLeft());
    } else {
        FillChequer(painter, area, 4);
        painter.fillRect(area, QColor::fromRgba(color_));
    }
    painter.setPen(QPen(isEnabled() ? QColor(90, 90, 90) : QColor(170, 170, 170), 1));
    painter.drawRect(area);
}

ColorScaleWidget::ColorScaleWidget(QWidget* parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
}

void ColorScaleWidget::setScheme(ColorScheme* scheme)
{
    scheme_ = scheme;
    if (scheme_) {
        const int levels = static_cast<int>(scheme_->levels.size());
        if (selectedLevel_ >= levels) selectedLevel_ = -1;
        selectedInterval_ = std::clamp(selectedInterval_, 0, std::max(0, levels - 2));
    }
    layoutSwatches();
    update();
}

int ColorScaleWidget::yOf(const double position) const
{
    return barBottom() - static_cast<int>(std::lround(position * (barBottom() - barTop())));
}

double ColorScaleWidget::positionAt(const int y) const
{
    return std::clamp((barBottom() - y) / static_cast<double>(std::max(1, barBottom() - barTop())), 0.0, 1.0);
}

bool ColorScaleWidget::removeSelectedLevel()
{
    if (readOnly_ || !scheme_ || !scheme_->removeLevel(selectedLevel_)) return false;
    dragLevel_ = -1;
    dragMidpoint_ = false;
    releaseMouse();
    selectedInterval_ = std::clamp(selectedLevel_ - 1, 0, std::max(0, static_cast<int>(scheme_->levels.size()) - 2));
    selectedLevel_ = -1;
    afterChange(true);
    return true;
}

bool ColorScaleWidget::toggleTwoColor()
{
    if (readOnly_ || !scheme_ || selectedLevel_ <= 0 ||
        selectedLevel_ >= static_cast<int>(scheme_->levels.size()) - 1) return false;
    ColorSchemeLevel& level = scheme_->levels[static_cast<std::size_t>(selectedLevel_)];
    if (level.isTwoColor()) {
        level.twoColor = false;
        level.setColor(level.above);
    } else {
        level.twoColor = true;
    }
    afterChange(true);
    return true;
}

void ColorScaleWidget::layoutSwatches()
{
    updatingSwatches_ = true;
    int used = 0;
    if (scheme_) {
        std::vector<std::pair<int, int>> placed;
        for (const int index : swatchOrder()) {
            const ColorSchemeLevel& level = scheme_->levels[static_cast<std::size_t>(index)];
            const int y = yOf(level.position);
            // Side 0: one colour; 1: above; 2: below.
            std::vector<std::pair<int, int>> boxes;
            if (level.isTwoColor()) {
                boxes.emplace_back(1, y - swatchHeight() - 1);
                boxes.emplace_back(2, y + 1);
            } else {
                boxes.emplace_back(0, y - swatchHeight() / 2);
            }
            bool fits = true;
            for (const auto& box : boxes)
                for (const auto& p : placed)
                    if (box.second < p.second + 2 && box.second + swatchHeight() + 2 > p.first) fits = false;
            if (!fits && index != selectedLevel_) continue;
            for (const auto& [side, top] : boxes) {
                ColorSwatchButton* box = swatch(used++);
                box->setProperty("level", index);
                box->setProperty("side", side);
                box->setGeometry(swatchLeft(), std::clamp(top, 0, std::max(0, height() - swatchHeight())),
                                 swatchWidth(), swatchHeight());
                box->setColor(side == 2 ? level.below : level.above);
                box->setEnabled(!readOnly_);
                box->show();
                placed.emplace_back(top, top + swatchHeight());
            }
        }
    }
    for (std::size_t i = static_cast<std::size_t>(used); i < swatches_.size(); ++i) swatches_[i]->hide();
    updatingSwatches_ = false;
}

void ColorScaleWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    layoutSwatches();
}

void ColorScaleWidget::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), palette().window());
    if (!scheme_ || scheme_->levels.size() < 2) return;
    drawBar(painter);
    drawMidpoint(painter);
    drawLevels(painter);
    drawValues(painter);
}

void ColorScaleWidget::mousePressEvent(QMouseEvent* event)
{
    QWidget::mousePressEvent(event);
    setFocus(Qt::MouseFocusReason);
    if (!scheme_) return;
    const QPoint point = event->position().toPoint();
    const int level = levelAt(point);
    const int last = static_cast<int>(scheme_->levels.size()) - 1;
    if (level >= 0) {
        selectLevel(level);
        if (readOnly_) return;
        if (event->button() == Qt::LeftButton && level > 0 && level < last) {
            dragLevel_ = level;
            moved_ = false;
        } else if (event->button() == Qt::RightButton) {
            emit levelMenuRequested(event->globalPosition().toPoint());
        }
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    if (!readOnly_ && onMidpoint(point)) {
        dragMidpoint_ = true;
        moved_ = false;
        return;
    }
    if (!readOnly_ && inRuler(point.x()) && point.y() >= barTop() - 4 && point.y() <= barBottom() + 4) {
        // A click on the ruler adds a level there.
        const int added = scheme_->insertLevel(positionAt(point.y()));
        if (added < 0) return; // the scheme is full
        selectedLevel_ = added;
        selectedInterval_ = std::clamp(added - 1, 0, std::max(0, static_cast<int>(scheme_->levels.size()) - 2));
        emit selectionChanged();
        afterChange(true);
        return;
    }
    if (point.x() >= barLeft() && point.x() <= barRight() && point.y() >= barTop() && point.y() <= barBottom()) {
        selectedInterval_ = intervalAt(positionAt(point.y()));
        selectedLevel_ = -1;
        emit selectionChanged();
        layoutSwatches();
        update();
    }
}

void ColorScaleWidget::mouseMoveEvent(QMouseEvent* event)
{
    QWidget::mouseMoveEvent(event);
    if (!scheme_) return;
    const QPoint point = event->position().toPoint();
    const int last = static_cast<int>(scheme_->levels.size()) - 1;
    if (dragLevel_ > 0 && dragLevel_ < last) {
        // Past its neighbours too: it goes in between those of its new place.
        const int moved = scheme_->moveLevel(dragLevel_, positionAt(point.y()));
        if (moved != dragLevel_) {
            dragLevel_ = moved;
            selectedLevel_ = moved;
            selectedInterval_ = std::clamp(moved - 1, 0, std::max(0, static_cast<int>(scheme_->levels.size()) - 2));
            emit selectionChanged();
        }
        moved_ = true;
        afterChange(false);
        return;
    }
    if (dragMidpoint_) {
        const auto [p0, p1] = intervalEnds(selectedInterval_);
        if (p1 > p0) {
            scheme_->intervalAt(selectedInterval_).midpoint =
                std::clamp((positionAt(point.y()) - p0) / (p1 - p0), 0.02, 0.98);
            moved_ = true;
            afterChange(false);
        }
        return;
    }
    const int level = levelAt(point);
    if (readOnly_) setCursor(Qt::ArrowCursor);
    else if ((level > 0 && level < last) || onMidpoint(point)) setCursor(Qt::SizeVerCursor);
    else if (level >= 0 || inRuler(point.x())) setCursor(Qt::PointingHandCursor);
    else setCursor(Qt::ArrowCursor);
}

void ColorScaleWidget::mouseReleaseEvent(QMouseEvent* event)
{
    QWidget::mouseReleaseEvent(event);
    const bool dragged = (dragLevel_ > 0 || dragMidpoint_) && moved_;
    dragLevel_ = -1;
    dragMidpoint_ = false;
    moved_ = false;
    if (dragged) afterChange(true);
}

void ColorScaleWidget::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Delete && removeSelectedLevel()) {
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void ColorScaleWidget::selectLevel(const int level)
{
    selectedLevel_ = level;
    if (selectedInterval_ != level - 1 && selectedInterval_ != level)
        selectedInterval_ = std::clamp(level - 1, 0, std::max(0, static_cast<int>(scheme_->levels.size()) - 2));
    emit selectionChanged();
    layoutSwatches();
    update();
}

void ColorScaleWidget::afterChange(const bool finished)
{
    layoutSwatches();
    update();
    if (finished) emit changed();
    else emit changing();
}

std::vector<int> ColorScaleWidget::swatchOrder() const
{
    // The selected level, the ends, then the others from the top.
    const int count = static_cast<int>(scheme_->levels.size());
    std::vector<int> order;
    std::set<int> seen;
    const auto add = [&](const int index) {
        if (index >= 0 && index < count && seen.insert(index).second) order.push_back(index);
    };
    add(selectedLevel_);
    add(count - 1);
    add(0);
    for (int i = count - 2; i > 0; --i) add(i);
    return order;
}

ColorSwatchButton* ColorScaleWidget::swatch(const int index)
{
    while (static_cast<int>(swatches_.size()) <= index) {
        auto* box = new ColorSwatchButton(this);
        box->hide();
        connect(box, &ColorSwatchButton::colorPicked, this, [this, box](QRgb color) {
            if (updatingSwatches_ || !scheme_) return;
            const int level = box->property("level").toInt();
            const int side = box->property("side").toInt();
            if (level < 0 || level >= static_cast<int>(scheme_->levels.size())) return;
            ColorSchemeLevel& target = scheme_->levels[static_cast<std::size_t>(level)];
            if (side == 1) target.above = color;
            else if (side == 2) target.below = color;
            else target.setColor(color);
            selectedLevel_ = level;
            emit selectionChanged();
            afterChange(true);
        });
        swatches_.push_back(box);
    }
    return swatches_[static_cast<std::size_t>(index)];
}

int ColorScaleWidget::levelAt(const QPoint& point) const
{
    const bool leftArrows = point.x() >= thumbsLeft() - 4 && point.x() <= barLeft() + 1;
    const bool rightArrows = point.x() >= barRight() - 1 && point.x() <= barRight() + thumbWidth() + 4;
    if (!leftArrows && !rightArrows) return -1;
    int best = -1;
    int bestDistance = 6;
    for (int i = 0; i < static_cast<int>(scheme_->levels.size()); ++i) {
        const int distance = std::abs(point.y() - yOf(scheme_->levels[static_cast<std::size_t>(i)].position));
        if (distance <= bestDistance) {
            best = i;
            bestDistance = distance;
        }
    }
    return best;
}

bool ColorScaleWidget::onMidpoint(const QPoint& point) const
{
    const ColorSchemeInterval current = scheme_->interval(selectedInterval_);
    if (!current.nonLinear || current.solid || point.x() < leaderStart() + 8 || point.x() >= thumbsLeft() - 6)
        return false;
    return std::abs(point.y() - midpointY()) <= 4;
}

int ColorScaleWidget::midpointY() const
{
    const auto [p0, p1] = intervalEnds(selectedInterval_);
    return yOf(p0 + scheme_->interval(selectedInterval_).midpoint * (p1 - p0));
}

std::pair<double, double> ColorScaleWidget::intervalEnds(const int interval) const
{
    const int i = std::clamp(interval, 0, std::max(0, static_cast<int>(scheme_->levels.size()) - 2));
    return {scheme_->levels[static_cast<std::size_t>(i)].position,
            scheme_->levels[static_cast<std::size_t>(i + 1)].position};
}

int ColorScaleWidget::intervalAt(const double position) const
{
    int i = 0;
    while (i + 2 < static_cast<int>(scheme_->levels.size()) &&
           scheme_->levels[static_cast<std::size_t>(i + 1)].position <= position) ++i;
    return i;
}

void ColorScaleWidget::drawBar(QPainter& painter)
{
    const int top = barTop();
    const int bottom = barBottom();
    FillChequer(painter, QRect(barLeft(), top, barWidth(), bottom - top + 1), 5);
    for (int y = top; y <= bottom; ++y) {
        painter.setPen(QColor::fromRgba(scheme_->evaluate(positionAt(y))));
        painter.drawLine(barLeft(), y, barRight() - 1, y);
    }
    painter.setPen(BarBorder);
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(barLeft() - 1, top - 1, barWidth() + 1, bottom - top + 2);
    // The selected interval, framed on the bar.
    const auto [p0, p1] = intervalEnds(selectedInterval_);
    const int y1 = yOf(p1);
    const int y0 = yOf(p0);
    painter.setPen(QColor(40, 40, 40));
    painter.drawRect(barLeft(), y1, barWidth() - 1, std::max(1, y0 - y1));
    if (y0 - y1 > 2) {
        painter.setPen(Qt::white);
        painter.drawRect(barLeft() + 1, y1 + 1, barWidth() - 3, y0 - y1 - 2);
    }
}

void ColorScaleWidget::drawMidpoint(QPainter& painter)
{
    const ColorSchemeInterval current = scheme_->interval(selectedInterval_);
    if (current.solid) return;
    const bool active = current.nonLinear;
    const int y = midpointY();
    painter.setPen(QPen(active ? QColor(Qt::black) : QColor(120, 120, 120), active ? 2 : 1));
    painter.drawLine(leaderStart() + 10, y, thumbsLeft() - 3, y);
}

void ColorScaleWidget::drawLevels(QPainter& painter)
{
    painter.setRenderHint(QPainter::Antialiasing, true);
    std::set<int> withSwatch;
    for (const auto* box : swatches_)
        if (box->isVisible()) withSwatch.insert(box->property("level").toInt());
    for (int i = 0; i < static_cast<int>(scheme_->levels.size()); ++i) {
        const int y = yOf(scheme_->levels[static_cast<std::size_t>(i)].position);
        const bool selected = i == selectedLevel_;
        if (withSwatch.count(i)) {
            // The leader from the colour box: an arrowhead at the box, a line to the arrows.
            painter.setPen(QPen(Qt::black, 1));
            painter.drawLine(leaderStart() + 6, y, thumbsLeft() - 1, y);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(60, 60, 60));
            painter.drawPolygon(QPolygon({QPoint(leaderStart(), y), QPoint(leaderStart() + 7, y - 5),
                                          QPoint(leaderStart() + 7, y + 5)}));
        }
        const QPolygon leftArrow({QPoint(barLeft() - 1, y), QPoint(thumbsLeft(), y - thumbHalfHeight()),
                                  QPoint(thumbsLeft(), y + thumbHalfHeight())});
        const QPolygon rightArrow({QPoint(barRight(), y), QPoint(barRight() + thumbWidth(), y - thumbHalfHeight()),
                                   QPoint(barRight() + thumbWidth(), y + thumbHalfHeight())});
        painter.setBrush(selected ? SelectedThumbColor : ThumbColor);
        painter.setPen(ThumbBorder);
        painter.drawPolygon(leftArrow);
        painter.drawPolygon(rightArrow);
        if (scheme_->levels[static_cast<std::size_t>(i)].isTwoColor()) {
            // A band edge: a notch across the left arrow.
            painter.setPen(selected ? QColor(Qt::white) : ThumbBorder);
            painter.drawLine(thumbsLeft() + 1, y, barLeft() - 3, y);
        }
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
}

void ColorScaleWidget::drawValues(QPainter& painter)
{
    if (!valueText_) return;
    const int lineHeight = fontMetrics().height();
    int lastTop = std::numeric_limits<int>::min() / 2;
    for (int i = static_cast<int>(scheme_->levels.size()) - 1; i >= 0; --i) {
        const bool end = i == 0 || i == static_cast<int>(scheme_->levels.size()) - 1;
        if (end && endValuesInBoxes_) continue;
        const int top = yOf(scheme_->levels[static_cast<std::size_t>(i)].position) - lineHeight / 2;
        if (top < lastTop + lineHeight) continue;
        painter.setPen(i == selectedLevel_ ? QColor(0, 90, 180) : palette().text().color());
        painter.drawText(QRect(valuesLeft(), top, std::max(10, width() - valuesLeft()), lineHeight),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         valueText_(scheme_->levels[static_cast<std::size_t>(i)].position));
        lastTop = top;
    }
}
