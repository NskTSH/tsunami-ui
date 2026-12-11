#include "GradientEditor.h"

#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSizePolicy>

#include <algorithm>

GradientEditor::GradientEditor(QWidget* parent)
    : QWidget(parent)
{
    // Vertical bar: enough width for labels, stretch vertically
    setMinimumWidth(50);
    setMaximumWidth(70);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setToolTip(tr("Legend. Double-click to open the palette window."));
    loadPreset(QStringLiteral("ocean"));
}

void GradientEditor::loadPreset(const QString& reference)
{
    scheme_ = ColorScheme::fromReference(reference);
    reference_ = reference;
    update();
    emit gradientChanged();
}

void GradientEditor::setScheme(const ColorScheme& scheme)
{
    scheme_ = scheme;
    scheme_.normalize();
    reference_ = scheme_.reference();
    update();
    emit gradientChanged();
}

std::vector<GradientStop> GradientEditor::stops() const
{
    std::vector<GradientStop> result;
    for (const ColorSchemeLevel& level : scheme_.levels) {
        result.push_back({level.position, QColor::fromRgba(level.below)});
        if (level.isTwoColor()) result.push_back({level.position, QColor::fromRgba(level.above)});
    }
    return result;
}

void GradientEditor::setStops(const std::vector<GradientStop>& stops)
{
    std::vector<std::pair<double, QRgb>> converted;
    for (const GradientStop& stop : stops) converted.emplace_back(stop.position, stop.color.rgba());
    std::stable_sort(converted.begin(), converted.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    setScheme(ColorScheme::fromStops(QString(), converted));
}

void GradientEditor::setRange(double min, double max)
{
    rangeMin_ = min;
    rangeMax_ = max;
    update();
}

void GradientEditor::setDefinedLimits(std::optional<std::pair<double, double>> limits)
{
    definedLimits_ = limits;
    update();
    emit gradientChanged();
}

QColor GradientEditor::colorAt(double t) const
{
    return QColor::fromRgba(scheme_.evaluate(t));
}

QColor GradientEditor::mapValue(double value, double minVal, double maxVal) const
{
    if (maxVal <= minVal) return colorAt(0.5);
    const PaletteValueScale scale(minVal, maxVal, scheme_.logarithmic);
    return colorAt(scale.positionOf(value));
}

QLinearGradient GradientEditor::toLinearGradient(double x1, double y1, double x2, double y2) const
{
    QLinearGradient grad(x1, y1, x2, y2);
    for (const ColorSchemeLevel& level : scheme_.levels) {
        grad.setColorAt(level.position, QColor::fromRgba(level.below));
        if (level.isTwoColor()) grad.setColorAt(std::min(1.0, level.position + 1e-6), QColor::fromRgba(level.above));
    }
    return grad;
}

void GradientEditor::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    QRect r = rect().adjusted(2, 2, -2, -2);

    // Draw vertical gradient bar (top = t=1.0 (max), bottom = t=0.0 (min))
    for (int y = r.top(); y <= r.bottom(); ++y) {
        double t = 1.0 - static_cast<double>(y - r.top()) / r.height();
        p.setPen(colorAt(t));
        p.drawLine(r.left(), y, r.right(), y);
    }

    // Level markers on the right edge
    for (const ColorSchemeLevel& level : scheme_.levels) {
        const int y = r.bottom() - static_cast<int>(level.position * r.height());
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(QColor::fromRgba(level.above));
        QPolygon tri;
        tri << QPoint(r.right() + 2, y - 4) << QPoint(r.right() + 2, y + 4) << QPoint(r.right() - 4, y);
        p.drawPolygon(tri);
    }

    // Tick marks and value labels along the bar
    QFont f = font();
    f.setPointSize(7);
    p.setFont(f);
    const PaletteValueScale scale(rangeMin(), rangeMax(), scheme_.logarithmic);
    const int numTicks = 5; // top, bottom, and intermediate
    for (int i = 0; i <= numTicks; ++i) {
        const double frac = static_cast<double>(i) / numTicks;  // 0=top(max) .. 1=bottom(min)
        const int y = r.top() + static_cast<int>(frac * r.height());
        const double value = scale.valueAt(1.0 - frac);
        p.setPen(QPen(Qt::white, 1));
        p.drawLine(r.left(), y, r.left() + 4, y);
        // Value label with dark outline for readability
        const QString label = QString::number(value, 'g', 4);
        const QRect textRect(r.left(), y - 6, r.width() - 2, 12);
        p.setPen(Qt::black);
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                p.drawText(textRect.translated(dx, dy), Qt::AlignCenter, label);
        p.setPen(Qt::white);
        p.drawText(textRect, Qt::AlignCenter, label);
    }
}

void GradientEditor::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && isEnabled()) emit editRequested();
}

void GradientEditor::contextMenuEvent(QContextMenuEvent* event)
{
    QMenu menu(this);
    menu.addAction(tr("Palette..."), this, &GradientEditor::editRequested);
    menu.exec(event->globalPos());
}
