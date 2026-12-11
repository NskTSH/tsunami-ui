#pragma once

#include "ColorScheme.h"

#include <QColor>
#include <QLinearGradient>
#include <QWidget>

#include <optional>
#include <vector>

struct GradientStop {
    double position; // 0.0 .. 1.0
    QColor color;
};

// The legend beside the map: the colour scheme of the shown field as a vertical
// bar with its values. The scheme itself is edited in the palette window
// (ColorSchemeDialog); a double click or the context menu asks for it.
class GradientEditor : public QWidget
{
    Q_OBJECT

public:
    explicit GradientEditor(QWidget* parent = nullptr);

    // A palette reference (PaletteReference): a standard name or an inline
    // scheme. Unknown references fall back to the default scheme.
    void loadPreset(const QString& reference);
    QString paletteReference() const { return reference_; }
    void setScheme(const ColorScheme& scheme);
    const ColorScheme& scheme() const { return scheme_; }

    // Compatibility: a plain RGB gradient through the stops.
    std::vector<GradientStop> stops() const;
    void setStops(const std::vector<GradientStop>& stops);

    // Map a normalized value [0,1] to a color
    QColor colorAt(double t) const;
    // Map a raw value to color given data range (the scheme's log scale applies)
    QColor mapValue(double value, double minVal, double maxVal) const;
    ColorMapper mapper(double low, double high) const { return ColorMapper(scheme_, low, high); }

    // Build QLinearGradient
    QLinearGradient toLinearGradient(double x1, double y1, double x2, double y2) const;

    // The scale the legend shows: the defined limits, else the data range.
    double rangeMin() const { return definedLimits_ ? definedLimits_->first : rangeMin_; }
    double rangeMax() const { return definedLimits_ ? definedLimits_->second : rangeMax_; }
    // The data range (a new frame); it never overrides defined limits.
    void setRange(double min, double max);
    // Limits set in the palette window take precedence over the data range
    // for the legacy (non-document) views.
    void setDefinedLimits(std::optional<std::pair<double, double>> limits);
    bool hasDefinedLimits() const { return definedLimits_.has_value(); }
    std::optional<std::pair<double, double>> definedLimits() const { return definedLimits_; }

signals:
    void gradientChanged();
    // The user asked for the palette window (double click, context menu).
    void editRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    ColorScheme scheme_;
    QString reference_ = QStringLiteral("ocean");
    double rangeMin_ = 0.0;
    double rangeMax_ = 1.0;
    std::optional<std::pair<double, double>> definedLimits_;
};
