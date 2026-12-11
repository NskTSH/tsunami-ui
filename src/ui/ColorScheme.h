#pragma once

#include <QColor>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <optional>
#include <utility>
#include <vector>

// How the colours run between two neighbouring levels.
enum class ColorInterpolation { Rgb, HsvMin, HsvMax };

// A level of a colour scheme: a place on the scale (0 - its minimum, 1 - its
// maximum) and the colour there. A two-colour level has one colour just below
// it and another just above, which is what makes a band edge.
struct ColorSchemeLevel
{
    double position = 0.0;
    QRgb below = 0xff000000;
    QRgb above = 0xff000000;
    // The level keeps a colour of its own on each side, even while they match.
    bool twoColor = false;

    ColorSchemeLevel() = default;
    ColorSchemeLevel(double p, QRgb color) : position(p), below(color), above(color) {}
    ColorSchemeLevel(double p, QRgb lower, QRgb upper) : position(p), below(lower), above(upper) {}

    bool isTwoColor() const { return twoColor || below != above; }
    QRgb color() const { return above; }
    void setColor(QRgb color) { below = color; above = color; }
};

struct ColorSchemeInterval
{
    ColorInterpolation interpolation = ColorInterpolation::Rgb;
    // One colour over the interval: the colour just above its lower level.
    bool solid = false;
    // HSV only: hues near red, green and blue take less of the interval.
    bool emphasize = false;
    // The middle colour sits at `midpoint` (part of the interval from below).
    bool nonLinear = false;
    double midpoint = 0.5;
    // HSV only: the saturation and brightness kept (1 - as is).
    double saturation = 1.0;
    double value = 1.0;

    bool sameAs(const ColorSchemeInterval& other) const;
};

// A colour scheme the user can edit: levels from the minimum (position 0) to the
// maximum (position 1) and one interval between each two of them. A port of
// PetroGM.XtraEditors.ColorSchemes.ColorScheme to Qt.
class ColorScheme
{
public:
    QString name;
    // The scheme this one was made from.
    QString baseName;
    // Colours follow the logarithm of the values (only on a positive scale).
    bool logarithmic = false;
    // Colour of places without a value; invalid - each view draws them as before.
    std::optional<QRgb> undefinedColor;
    std::vector<ColorSchemeLevel> levels;
    std::vector<ColorSchemeInterval> intervals;

    // Colour at a place on the scale (0 - minimum, 1 - maximum).
    QRgb evaluate(double t) const;
    // `size` evenly spread samples of the scale, minimum first.
    std::vector<QRgb> table(int size) const;

    // Settings of interval i (between level i and i + 1); grows the list.
    ColorSchemeInterval& intervalAt(int index);
    ColorSchemeInterval interval(int index) const;

    // A new level at the place, in the colour the scheme has there; its index.
    int insertLevel(double position);
    // Removes an inner level; the interval below takes over.
    bool removeLevel(int index);
    // Removes an inner level and the interval below it, keeping the one above.
    bool removeLevelBelowStart(int index);
    // Moves an inner level (past its neighbours too); the index it ends at.
    int moveLevel(int index, double position);
    // Turns the scheme upside down.
    void reverse();
    // Bands of one colour between the given places, each in its middle colour.
    void makeDiscrete(const std::vector<double>& boundaries);
    // Levels in order between 0 and 1, ends on 0 and 1, one interval between each two.
    void normalize();
    // Same levels, intervals, scale and undefined colour (names ignored).
    bool sameColorsAs(const ColorScheme& other) const;

    QJsonObject toJson() const;
    static std::optional<ColorScheme> fromJson(const QJsonObject& object, QString* error = nullptr);
    static ColorScheme fromStops(const QString& name,
                                 const std::vector<std::pair<double, QRgb>>& stops,
                                 ColorInterpolation interpolation = ColorInterpolation::Rgb);

    // The standard schemes, by the names of PaletteReference::StandardNames().
    static std::optional<ColorScheme> standard(const QString& name);
    // The palette reference a layer stores for the scheme: the standard name
    // when it is an unchanged standard scheme, else an inline definition.
    QString reference() const;
    // The scheme a stored layer reference describes; the default scheme (and
    // false in *ok) when the reference is unusable.
    static ColorScheme fromReference(const QString& reference, bool* ok = nullptr);

    static constexpr double InnerMargin = 1e-8;
};

// Value <-> place on a scale of low .. high, linear or logarithmic.
class PaletteValueScale
{
public:
    PaletteValueScale(double low, double high, bool logarithmic);
    static bool canUseLogarithm(double low, double high);
    bool isLogarithmic() const { return log_; }
    // Not clamped.
    double positionOf(double value) const;
    double valueAt(double position) const;

private:
    double low_;
    double high_;
    bool log_;
};

// A scheme prepared for drawing many values on one scale. The interval of a
// value is found exactly (band edges and narrow bands keep their places, RGB
// runs are computed as ColorScheme::evaluate does); HSV runs use a fine table.
class ColorMapper
{
public:
    ColorMapper() = default;
    ColorMapper(const ColorScheme& scheme, double low, double high);
    // NaN or infinite values take the undefined colour (transparent if not set).
    QRgb map(double value) const;
    bool isValid() const { return !segments_.empty(); }

private:
    struct Segment
    {
        double low = 0.0;
        double high = 1.0;
        QRgb from = 0;
        QRgb to = 0;
        ColorSchemeInterval interval;
        std::vector<QRgb> table; // HSV only
    };
    static constexpr int HsvTableSize = 1024;
    std::vector<double> inner_;
    std::vector<Segment> segments_;
    PaletteValueScale scale_{0.0, 1.0, false};
    QRgb undefined_ = 0;
};

QString ColorToText(QRgb color);
std::optional<QRgb> ColorFromText(const QString& text);
