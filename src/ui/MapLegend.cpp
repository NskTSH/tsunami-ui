#include "MapLegend.h"

#include <QFontInfo>
#include <QHelpEvent>
#include <QImage>
#include <QLocale>
#include <QPainter>
#include <QTextDocument>
#include <QTimer>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

struct TickValue
{
    double value;
    int decimals = QLocale::FloatingPointShortest;
};

std::vector<TickValue> niceTicks(double minimum, double maximum, const PaletteValueScale& scale,
                                 double gap, bool powersOfTen)
{
    const double low = powersOfTen ? std::log10(minimum) : minimum;
    const double high = powersOfTen ? std::log10(maximum) : maximum;
    const double span = high - low;
    const double target = std::isfinite(span) ? span / 4.0 : high / 4.0 - low / 4.0;
    if (!(target > 0.0)) return {};

    const int exponent = static_cast<int>(std::floor(std::log10(target)));
    const double decade = std::pow(10.0, exponent);
    std::vector<TickValue> acceptable;
    for (const double factor : {10.0, 5.0, 2.5, 2.0, 1.0, 0.5}) {
        const double step = decade * factor;
        if (!(step > 0.0) || !std::isfinite(step) || target / step > 2.0) continue;
        if (powersOfTen && (step < 1.0 || step != std::round(step))) continue;

        const int stepExponent = exponent + (factor == 10.0 ? 1 : 0);
        const int decimals = std::max(0, -stepExponent + (factor == std::floor(factor) ? 0 : 1));
        const double first = std::floor(low / step);
        std::vector<TickValue> ticks{{minimum}};
        double previous = 0.0;
        for (int i = 1; i <= 8; ++i) {
            const double mark = (first + i) * step;
            if (mark >= high) break;
            const double value = powersOfTen ? std::pow(10.0, mark) : mark;
            const double position = scale.positionOf(value);
            if (!(position - previous >= gap && 1.0 - position >= gap)) continue;
            ticks.push_back({value, powersOfTen ? QLocale::FloatingPointShortest : decimals});
            previous = position;
        }
        ticks.push_back({maximum});
        if (ticks.size() == 5) return ticks;
        if (acceptable.empty() && (ticks.size() == 4 || ticks.size() == 6))
            acceptable = std::move(ticks);
    }
    return acceptable;
}

std::vector<TickValue> tickValues(double minimum, double maximum, const PaletteValueScale& scale,
                                  double gap)
{
    if (minimum == maximum) return {{minimum}};
    if (scale.isLogarithmic()) {
        auto ticks = niceTicks(minimum, maximum, scale, gap, true);
        if (!ticks.empty()) return ticks;
    }
    auto ticks = niceTicks(minimum, maximum, scale, gap, false);
    if (!ticks.empty()) return ticks;

    // Narrow or unusual ranges may have too few legible round grid marks.
    ticks.push_back({minimum});
    double previous = 0.0;
    for (const double fraction : {0.25, 0.5, 0.75}) {
        double value = scale.valueAt(fraction);
        const double rounded = QString::number(value, 'g', 4).toDouble();
        if (rounded > minimum && rounded < maximum &&
            std::abs(scale.positionOf(rounded) - fraction) < gap / 4.0)
            value = rounded;
        const double position = scale.positionOf(value);
        if (value <= ticks.back().value || value >= maximum ||
            !(position - previous >= gap && 1.0 - position >= gap)) continue;
        ticks.push_back({value});
        previous = position;
    }
    ticks.push_back({maximum});
    return ticks;
}

QString formatTick(const QLocale& locale, TickValue tick)
{
    if (tick.value == 0.0) tick.value = 0.0; // Suppress negative zero.
    const double magnitude = std::abs(tick.value);
    if (magnitude >= 1e12 || (magnitude > 0.0 && magnitude < 1e-5)) {
        if (tick.decimals == QLocale::FloatingPointShortest)
            return locale.toString(tick.value, 'g', tick.decimals);
        const int precision = tick.decimals + 1 + static_cast<int>(std::floor(std::log10(magnitude)));
        return locale.toString(tick.value, 'g',
                               std::clamp(precision, 1, std::numeric_limits<double>::max_digits10));
    }
    return locale.toString(tick.value, 'f', tick.decimals);
}

QFont titleFont(QFont font)
{
    font.setBold(true);
    return font;
}

} // namespace

MapLegend::MapLegend(QWidget* viewport)
    : QWidget(viewport), scheme_(ColorScheme::fromReference(QStringLiteral("ocean")))
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    hide();
    viewport->installEventFilter(this);
    rebuildScale();
}

void MapLegend::setScheme(const ColorScheme& scheme)
{
    scheme_ = scheme;
    rebuildScale();
}

void MapLegend::setRange(double minimum, double maximum)
{
    if (minimum_ == minimum && maximum_ == maximum) return;
    minimum_ = minimum;
    maximum_ = maximum;
    rebuildScale();
}

void MapLegend::setTitle(const QString& title)
{
    if (title_ == title) return;
    title_ = title;
    updateLayout();
}

void MapLegend::setUnit(const QString& unit)
{
    if (unit_ == unit) return;
    unit_ = unit;
    updateLayout();
}

void MapLegend::setCorner(Corner corner)
{
    corner_ = corner;
    placeInCorner();
}

void MapLegend::rebuildScale()
{
    scale_ = PaletteValueScale(minimum_, maximum_, scheme_.logarithmic);
    mapper_ = ColorMapper();
    updateLayout();
}

void MapLegend::updateLayout()
{
    panelSize_ = QSize(0, 0);
    ticks_.clear();
    if (!std::isfinite(minimum_) || !std::isfinite(maximum_) || minimum_ > maximum_) {
        placeInCorner();
        return;
    }

    const QFontMetrics textMetrics(font(), this);
    const QFontMetrics headingMetrics(titleFont(font()), this);
    const int lineHeight = textMetrics.height();
    const double fontScale = std::max(1.0, lineHeight / 16.0);
    const int padding = qRound(8.0 * fontScale);
    const int barWidth = qRound(14.0 * fontScale);
    const int barHeight = qRound(140.0 * fontScale);
    const int maxTitleWidth = qRound(152.0 * fontScale);
    const int labelLeft = padding + barWidth + qRound(10.0 * fontScale);
    margin_ = padding;
    tickLength_ = qRound(5.0 * fontScale);
    checkerCell_ = qRound(4.0 * fontScale);

    elidedTitle_ = headingMetrics.elidedText(title_, Qt::ElideRight, maxTitleWidth);
    setToolTip(elidedTitle_ == title_ ? QString() : title_);
    const int titleWidth = headingMetrics.horizontalAdvance(elidedTitle_);
    const int unitWidth = textMetrics.horizontalAdvance(unit_);
    int y = padding;
    titleRect_ = QRect(padding, y, titleWidth + 1, headingMetrics.height());
    if (!title_.isEmpty()) y += titleRect_.height();
    unitRect_ = QRect(padding, y, unitWidth + 1, lineHeight);
    if (!unit_.isEmpty()) y += lineHeight;
    if (!title_.isEmpty() || !unit_.isEmpty()) y += padding / 2;
    bar_ = QRect(padding, y + lineHeight / 2, barWidth, barHeight);

    const QLocale locale;
    const double gap = (lineHeight + 2.0 * fontScale) / (barHeight - 1);
    int labelWidth = 0;
    const auto values = tickValues(minimum_, maximum_, scale_, gap);
    for (auto it = values.rbegin(); it != values.rend(); ++it) {
        const double position = minimum_ == maximum_ ? 0.5
            : it->value == maximum_ ? 1.0
            : it->value == minimum_ ? 0.0 : scale_.positionOf(it->value);
        const int tickY = bar_.bottom() - qRound(position * (barHeight - 1));
        const QString label = formatTick(locale, *it);
        const int width = std::max(textMetrics.horizontalAdvance(label),
                                   textMetrics.boundingRect(label).right() + 1);
        ticks_.push_back({it->value, label, QRect(labelLeft, tickY - lineHeight / 2, width, lineHeight)});
        labelWidth = std::max(labelWidth, width);
    }
    panelSize_ = QSize(std::max({padding + titleWidth, padding + unitWidth, labelLeft + labelWidth}) + padding,
                       y + barHeight + lineHeight + padding);
    placeInCorner();
    update();
}

void MapLegend::placeInCorner()
{
    const QSize viewportSize = parentWidget()->size();
    if (panelSize_.isEmpty() || viewportSize.width() < panelSize_.width() + 2 * margin_ ||
        viewportSize.height() < panelSize_.height() + 2 * margin_) {
        resize(0, 0);
        return;
    }

    setGeometry(QRect(cornerOrigin(QRectF(parentWidget()->rect()), 1.0).toPoint(), panelSize_));
}

QPointF MapLegend::cornerOrigin(const QRectF& map, qreal scale) const
{
    const bool left = corner_ == Corner::TopLeft || corner_ == Corner::BottomLeft;
    const bool top = corner_ == Corner::TopLeft || corner_ == Corner::TopRight;
    const qreal x = left ? map.left() + margin_ * scale : map.right() - (panelSize_.width() + margin_) * scale;
    const qreal y = top ? map.top() + margin_ * scale : map.bottom() - (panelSize_.height() + margin_) * scale;
    return QPointF(x, y);
}

void MapLegend::paintBar(QPainter& painter) const
{
    painter.fillRect(bar_, QColor(248, 248, 248));
    painter.save();
    painter.setClipRect(bar_, Qt::IntersectClip);
    for (int y = 0; y < bar_.height(); y += checkerCell_) {
        const int start = (y / checkerCell_ % 2 == 0) ? checkerCell_ : 0;
        for (int x = start; x < bar_.width(); x += 2 * checkerCell_)
            painter.fillRect(bar_.left() + x, bar_.top() + y, checkerCell_, checkerCell_, QColor(207, 207, 207));
    }
    painter.restore();

    // Snap both edges before sampling so the first and last device rows take
    // the endpoint colours even when the bar starts on a fractional pixel.
    const QTransform toDevice = painter.deviceTransform();
    const QRectF deviceBar = toDevice.mapRect(QRectF(bar_));
    const QRectF pixelBar(QPointF(qRound(deviceBar.left()), qRound(deviceBar.top())),
                          QPointF(qRound(deviceBar.right()), qRound(deviceBar.bottom())));
    const int rows = static_cast<int>(pixelBar.height());
    if (rows <= 0) return;
    QImage strip(1, rows, QImage::Format_ARGB32);
    strip.setPixel(0, 0, mapper_.map(maximum_));
    for (int row = 1; row < rows - 1; ++row) {
        const double position = 1.0 - static_cast<double>(row) / (rows - 1);
        strip.setPixel(0, row, mapper_.map(scale_.valueAt(position)));
    }
    strip.setPixel(0, rows - 1, mapper_.map(minimum_));
    painter.drawImage(toDevice.inverted().mapRect(pixelBar), strip);
}

void MapLegend::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    paintPanel(painter, font());
}

void MapLegend::paintOnMap(QPainter& painter, const QRectF& map) const
{
    if (!isVisible() || size().isEmpty() || map.isEmpty()) return;

    // Keep room for another legend on each axis at small export sizes.
    const qreal scale = std::min({1.0,
        map.width() / (2.0 * (panelSize_.width() + 2.0 * margin_)),
        map.height() / (2.0 * (panelSize_.height() + 2.0 * margin_))});
    QFont exportFont = font();
    exportFont.setPixelSize(fontInfo().pixelSize());
    painter.save();
    painter.translate(cornerOrigin(map, scale));
    painter.scale(scale, scale);
    paintPanel(painter, exportFont);
    painter.restore();
}

void MapLegend::paintPanel(QPainter& painter, const QFont& labelFont) const
{
    // Hidden legends don't need to prepare the mapper's interpolation tables.
    if (!mapper_.isValid()) mapper_ = ColorMapper(scheme_, minimum_, maximum_);
    painter.setRenderHint(QPainter::Antialiasing);
    QColor background = palette().color(QPalette::Window);
    background.setAlpha(238);
    painter.setBrush(background);
    painter.setPen(QPen(palette().color(QPalette::Mid), 1.0));
    painter.drawRoundedRect(QRectF(QPointF(0, 0), panelSize_).adjusted(0.5, 0.5, -0.5, -0.5), 5.0, 5.0);
    painter.setRenderHint(QPainter::Antialiasing, false);

    const int align = (Qt::AlignLeft | Qt::AlignVCenter).toInt() |
        (Qt::TextSingleLine | Qt::TextDontClip);
    painter.setPen(palette().color(QPalette::WindowText));
    painter.setFont(titleFont(labelFont));
    painter.drawText(titleRect_, align, elidedTitle_);
    painter.setFont(labelFont);
    painter.drawText(unitRect_, align, unit_);
    paintBar(painter);
    for (const Tick& tick : ticks_) {
        const int y = tick.label.top() + tick.label.height() / 2;
        painter.drawLine(bar_.right() + 1, y, bar_.right() + tickLength_, y);
        painter.drawText(tick.label, align, tick.text);
    }
}

void MapLegend::moveEvent(QMoveEvent* event)
{
    QWidget::moveEvent(event);
    // Restore the corner after QGraphicsView has finished scrolling its backing store.
    QTimer::singleShot(0, this, &MapLegend::placeInCorner);
}

void MapLegend::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    placeInCorner();
    raise();
}

void MapLegend::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::LocaleChange)
        updateLayout();
}

bool MapLegend::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != parentWidget()) return QWidget::eventFilter(watched, event);
    if (event->type() == QEvent::Resize) placeInCorner();

    // Let Qt target the viewport directly for normal map interaction.
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton && paletteReleasePending_) {
            paletteReleasePending_ = false;
            if (event->type() == QEvent::MouseButtonRelease) return true;
        }
    } else if (isVisible() && isEnabled() && event->type() == QEvent::MouseButtonDblClick) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton && QRectF(geometry()).contains(mouse->position())) {
            // The map treats a left release as a click even without a press.
            paletteReleasePending_ = true;
            emit paletteWindowRequested();
            return true;
        }
    }
    if (isVisible() && event->type() == QEvent::ToolTip && !toolTip().isEmpty()) {
        const auto* help = static_cast<QHelpEvent*>(event);
        if (geometry().contains(help->pos())) {
            QToolTip::showText(help->globalPos(), Qt::convertFromPlainText(toolTip()), parentWidget(), geometry());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
