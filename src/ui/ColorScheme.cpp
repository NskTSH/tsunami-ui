#include "ColorScheme.h"

#include "model/PaletteReference.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

// Emphasize: how much faster than the rest the hue runs past red, green and blue.
constexpr double EmphasizeStrength = 0.5;
constexpr double Pi = 3.14159265358979323846;

double Clamp01(const double value)
{
    return std::isnan(value) ? 0.0 : std::clamp(value, 0.0, 1.0);
}

int ToByte(const double value)
{
    return static_cast<int>(std::clamp(std::round(value), 0.0, 255.0));
}

void ToHsv(const QRgb color, double& hue, double& saturation, double& value)
{
    const double r = qRed(color) / 255.0;
    const double g = qGreen(color) / 255.0;
    const double b = qBlue(color) / 255.0;
    const double maximum = std::max({r, g, b});
    const double minimum = std::min({r, g, b});
    const double delta = maximum - minimum;
    value = maximum;
    saturation = maximum > 0 ? delta / maximum : 0.0;
    if (delta < 1e-12) hue = 0.0;
    else if (maximum == r) hue = 60.0 * std::fmod((g - b) / delta, 6.0);
    else if (maximum == g) hue = 60.0 * ((b - r) / delta + 2.0);
    else hue = 60.0 * ((r - g) / delta + 4.0);
    if (hue < 0) hue += 360.0;
}

QRgb FromHsv(const int alpha, double hue, double saturation, double value)
{
    hue = std::fmod(hue, 360.0);
    if (hue < 0) hue += 360.0;
    saturation = Clamp01(saturation);
    value = Clamp01(value);
    const double c = value * saturation;
    const double x = c * (1.0 - std::abs(std::fmod(hue / 60.0, 2.0) - 1.0));
    const double m = value - c;
    double r = 0, g = 0, b = 0;
    switch (static_cast<int>(hue / 60.0) % 6) {
    case 0: r = c; g = x; break;
    case 1: r = x; g = c; break;
    case 2: g = c; b = x; break;
    case 3: g = x; b = c; break;
    case 4: r = x; b = c; break;
    default: r = c; b = x; break;
    }
    return qRgba(ToByte((r + m) * 255), ToByte((g + m) * 255), ToByte((b + m) * 255), alpha);
}

// How far, in degrees and which way, the hue turns on an HSV run from a to b:
// HsvMin the short way, HsvMax the long one. The hue it starts from.
double HueTurn(const QRgb a, const QRgb b, const ColorInterpolation interpolation, double& startHue)
{
    double h0 = 0, s0 = 0, v0 = 0, h1 = 0, s1 = 0, v1 = 0;
    ToHsv(a, h0, s0, v0);
    ToHsv(b, h1, s1, v1);
    // A grey has no hue of its own: it takes the other end's.
    if (s0 < 1e-6) h0 = h1;
    if (s1 < 1e-6) h1 = h0;
    double turn = h1 - h0;
    while (turn > 180) turn -= 360;
    while (turn <= -180) turn += 360;
    if (interpolation == ColorInterpolation::HsvMax && std::abs(turn) > 1e-9)
        turn = turn > 0 ? turn - 360 : turn + 360;
    startHue = h0;
    return turn;
}

// The HSV mode of a run from a to b that turns the hue the way given.
ColorInterpolation HsvTurning(const QRgb a, const QRgb b, const double direction,
                              const ColorInterpolation current)
{
    double ignored = 0;
    if (current == ColorInterpolation::Rgb || HueTurn(a, b, current, ignored) * direction >= 0)
        return current;
    return current == ColorInterpolation::HsvMax ? ColorInterpolation::HsvMin : ColorInterpolation::HsvMax;
}

double Sin3(const double degrees)
{
    return std::sin(3.0 * degrees * Pi / 180.0);
}

QRgb Mix(const QRgb a, const QRgb b, double u, const ColorSchemeInterval& interval)
{
    if (interval.solid) return a;
    if (interval.nonLinear) {
        // a*u / (1 + (a - 1)*u) puts the middle colour at the midpoint.
        const double midpoint = std::clamp(interval.midpoint, 0.02, 0.98);
        const double slope = (1.0 - midpoint) / midpoint;
        u = slope * u / (1.0 + (slope - 1.0) * u);
    }
    const double alpha = qAlpha(a) + (qAlpha(b) - qAlpha(a)) * u;
    if (interval.interpolation == ColorInterpolation::Rgb) {
        // Truncated as the palettes of earlier versions were: the same pixels.
        const auto channel = [u](int from, int to) {
            return static_cast<int>(std::clamp(from + (to - from) * u, 0.0, 255.0));
        };
        return qRgba(channel(qRed(a), qRed(b)), channel(qGreen(a), qGreen(b)),
                     channel(qBlue(a), qBlue(b)), channel(qAlpha(a), qAlpha(b)));
    }
    double ignoredHue = 0, s0 = 0, v0 = 0, s1 = 0, v1 = 0;
    ToHsv(a, ignoredHue, s0, v0);
    ToHsv(b, ignoredHue, s1, v1);
    double h0 = 0;
    const double turn = HueTurn(a, b, interval.interpolation, h0);
    double hue = h0 + turn * u;
    if (interval.emphasize) {
        // Faster past red, green and blue, slower between; ends keep their hues.
        hue += EmphasizeStrength * (60.0 / Pi) *
            (Sin3(hue) - (1.0 - u) * Sin3(h0) - u * Sin3(h0 + turn));
    }
    const double saturation = (s0 + (s1 - s0) * u) * Clamp01(interval.saturation);
    const double value = (v0 + (v1 - v0) * u) * Clamp01(interval.value);
    return FromHsv(ToByte(alpha), hue, saturation, value);
}

QString ModeText(const ColorInterpolation mode)
{
    switch (mode) {
    case ColorInterpolation::HsvMin: return QStringLiteral("hsv_min");
    case ColorInterpolation::HsvMax: return QStringLiteral("hsv_max");
    case ColorInterpolation::Rgb: break;
    }
    return QStringLiteral("rgb");
}

ColorInterpolation ModeFromText(const QString& text)
{
    if (text == QStringLiteral("hsv_min")) return ColorInterpolation::HsvMin;
    if (text == QStringLiteral("hsv_max")) return ColorInterpolation::HsvMax;
    return ColorInterpolation::Rgb;
}

constexpr QRgb Rgb(const int r, const int g, const int b)
{
    return 0xff000000u | (static_cast<QRgb>(r) << 16) | (static_cast<QRgb>(g) << 8) | static_cast<QRgb>(b);
}

std::vector<std::pair<double, QRgb>> Even(const std::vector<QRgb>& colors)
{
    std::vector<std::pair<double, QRgb>> stops;
    const auto count = colors.size();
    for (std::size_t i = 0; i < count; ++i)
        stops.emplace_back(count > 1 ? static_cast<double>(i) / static_cast<double>(count - 1) : 0.0, colors[i]);
    return stops;
}

} // namespace

bool ColorSchemeInterval::sameAs(const ColorSchemeInterval& other) const
{
    return interpolation == other.interpolation && solid == other.solid &&
        emphasize == other.emphasize && nonLinear == other.nonLinear &&
        std::abs(midpoint - other.midpoint) < 1e-9 &&
        std::abs(saturation - other.saturation) < 1e-9 &&
        std::abs(value - other.value) < 1e-9;
}

QRgb ColorScheme::evaluate(double t) const
{
    if (levels.empty()) return 0xff000000;
    if (levels.size() == 1) return levels.front().above;
    t = Clamp01(t);
    std::size_t i = 0;
    while (i + 2 < levels.size() && levels[i + 1].position <= t) ++i;
    const ColorSchemeLevel& low = levels[i];
    const ColorSchemeLevel& high = levels[i + 1];
    const double span = high.position - low.position;
    const double u = span > 1e-12 ? Clamp01((t - low.position) / span) : 1.0;
    return Mix(low.above, high.below, u, interval(static_cast<int>(i)));
}

std::vector<QRgb> ColorScheme::table(const int size) const
{
    std::vector<QRgb> colors(static_cast<std::size_t>(std::max(size, 1)));
    for (int i = 0; i < static_cast<int>(colors.size()); ++i)
        colors[static_cast<std::size_t>(i)] = evaluate(size > 1 ? static_cast<double>(i) / (size - 1) : 0.0);
    return colors;
}

ColorSchemeInterval& ColorScheme::intervalAt(const int index)
{
    while (intervals.size() + 1 < levels.size()) intervals.emplace_back();
    if (intervals.empty()) intervals.emplace_back();
    const int last = static_cast<int>(intervals.size()) - 1;
    return intervals[static_cast<std::size_t>(std::clamp(index, 0, last))];
}

ColorSchemeInterval ColorScheme::interval(const int index) const
{
    if (index < 0 || index >= static_cast<int>(intervals.size())) return {};
    return intervals[static_cast<std::size_t>(index)];
}

int ColorScheme::insertLevel(double position)
{
    position = Clamp01(position);
    for (std::size_t i = 0; i < levels.size(); ++i)
        if (std::abs(levels[i].position - position) < 1e-9) return static_cast<int>(i);
    // A layer document holds at most this many levels: do not make more.
    if (static_cast<int>(levels.size()) >= PaletteReference::MaximumLevels) return -1;
    if (levels.size() < 2) normalize();
    std::size_t index = 0;
    while (index + 2 < levels.size() && levels[index + 1].position < position) ++index;

    ColorSchemeInterval settings = intervalAt(static_cast<int>(index));
    ColorSchemeInterval plain = settings;
    plain.saturation = 1.0;
    plain.value = 1.0;
    const ColorSchemeLevel low = levels[index];
    const ColorSchemeLevel high = levels[index + 1];
    const double span = high.position - low.position;
    const QRgb color = Mix(low.above, high.below,
        span > 1e-12 ? Clamp01((position - low.position) / span) : 1.0, plain);

    // HSV: each half turns the hue the way the whole did.
    if (settings.interpolation != ColorInterpolation::Rgb) {
        double ignored = 0;
        const double direction = HueTurn(low.above, high.below, settings.interpolation, ignored);
        ColorSchemeInterval& lower = intervalAt(static_cast<int>(index));
        lower.interpolation = HsvTurning(low.above, color, direction, lower.interpolation);
        settings.interpolation = HsvTurning(color, high.below, direction, settings.interpolation);
    }
    levels.insert(levels.begin() + static_cast<std::ptrdiff_t>(index + 1), ColorSchemeLevel(position, color));
    intervals.insert(intervals.begin() + static_cast<std::ptrdiff_t>(index + 1), settings);
    return static_cast<int>(index + 1);
}

bool ColorScheme::removeLevel(const int index)
{
    if (index <= 0 || index >= static_cast<int>(levels.size()) - 1) return false;
    intervalAt(index);
    levels.erase(levels.begin() + index);
    intervals.erase(intervals.begin() + index);
    return true;
}

bool ColorScheme::removeLevelBelowStart(const int index)
{
    if (index <= 0 || index >= static_cast<int>(levels.size()) - 1) return false;
    intervalAt(index);
    levels.erase(levels.begin() + index);
    intervals.erase(intervals.begin() + (index - 1));
    return true;
}

int ColorScheme::moveLevel(const int index, double position)
{
    if (index <= 0 || index >= static_cast<int>(levels.size()) - 1) return index;
    position = std::clamp(position, InnerMargin, 1.0 - InnerMargin);
    ColorSchemeLevel level = levels[static_cast<std::size_t>(index)];
    if (position > levels[static_cast<std::size_t>(index - 1)].position &&
        position < levels[static_cast<std::size_t>(index + 1)].position) {
        levels[static_cast<std::size_t>(index)].position = position;
        return index;
    }
    const ColorSchemeInterval settings = intervalAt(index);
    levels.erase(levels.begin() + index);
    intervals.erase(intervals.begin() + index);
    int at = 1;
    while (at < static_cast<int>(levels.size()) - 1 && levels[static_cast<std::size_t>(at)].position < position) ++at;
    level.position = position;
    levels.insert(levels.begin() + at, level);
    intervals.insert(intervals.begin() + at, settings);
    return at;
}

void ColorScheme::reverse()
{
    if (levels.size() >= 2) intervalAt(0);
    // Which way the hue of each HSV interval turns: turned over, it runs back.
    std::vector<double> turns(levels.size() > 1 ? levels.size() - 1 : 0, 0.0);
    for (std::size_t i = 0; i < turns.size(); ++i) {
        const ColorSchemeInterval current = intervalAt(static_cast<int>(i));
        double ignored = 0;
        turns[i] = current.interpolation == ColorInterpolation::Rgb || current.solid
            ? 0.0 : HueTurn(levels[i].above, levels[i + 1].below, current.interpolation, ignored);
    }
    std::reverse(levels.begin(), levels.end());
    for (ColorSchemeLevel& level : levels) {
        level.position = 1.0 - level.position;
        std::swap(level.below, level.above);
    }
    std::reverse(intervals.begin(), intervals.end());
    for (std::size_t i = 0; i < intervals.size(); ++i) {
        ColorSchemeInterval& current = intervals[i];
        current.midpoint = 1.0 - current.midpoint;
        // A one-colour interval takes the colour just above its lower level:
        // turned over the two change places, so it keeps its colour.
        if (current.solid && i + 1 < levels.size())
            std::swap(levels[i].above, levels[i + 1].below);
        if (i < turns.size() && i + 1 < levels.size()) {
            const double was = turns[turns.size() - 1 - i];
            if (std::abs(was) > 1e-9)
                current.interpolation = HsvTurning(levels[i].above, levels[i + 1].below, -was, current.interpolation);
        }
    }
}

void ColorScheme::makeDiscrete(const std::vector<double>& boundaries)
{
    std::vector<double> edges{0.0};
    std::vector<double> inner;
    for (const double p : boundaries)
        if (p > 1e-9 && p < 1.0 - 1e-9) inner.push_back(p);
    std::sort(inner.begin(), inner.end());
    inner.erase(std::unique(inner.begin(), inner.end(),
        [](double a, double b) { return std::abs(a - b) < 1e-12; }), inner.end());
    edges.insert(edges.end(), inner.begin(), inner.end());
    edges.push_back(1.0);

    std::vector<QRgb> bands;
    for (std::size_t i = 0; i + 1 < edges.size(); ++i)
        bands.push_back(evaluate((edges[i] + edges[i + 1]) / 2.0));
    std::vector<ColorSchemeLevel> made{ColorSchemeLevel(0.0, bands.front())};
    for (std::size_t i = 1; i + 1 < edges.size(); ++i) {
        ColorSchemeLevel level(edges[i], bands[i - 1], bands[i]);
        level.twoColor = true;
        made.push_back(level);
    }
    made.emplace_back(1.0, bands.back());
    levels = std::move(made);
    intervals.assign(levels.size() - 1, ColorSchemeInterval{});
    for (ColorSchemeInterval& current : intervals) current.solid = true;
}

void ColorScheme::normalize()
{
    if (levels.empty()) levels.emplace_back(0.0, 0xff000000);
    if (levels.size() == 1) levels.emplace_back(1.0, levels.front().above);
    std::stable_sort(levels.begin(), levels.end(),
        [](const ColorSchemeLevel& a, const ColorSchemeLevel& b) { return a.position < b.position; });
    for (ColorSchemeLevel& level : levels) level.position = Clamp01(level.position);
    levels.front().position = 0.0;
    levels.back().position = 1.0;
    while (intervals.size() + 1 < levels.size()) intervals.emplace_back();
    while (intervals.size() + 1 > levels.size()) intervals.pop_back();
}

bool ColorScheme::sameColorsAs(const ColorScheme& other) const
{
    if (logarithmic != other.logarithmic || undefinedColor != other.undefinedColor ||
        levels.size() != other.levels.size()) return false;
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const auto& a = levels[i];
        const auto& b = other.levels[i];
        if (std::abs(a.position - b.position) > 1e-9 || a.twoColor != b.twoColor ||
            a.below != b.below || a.above != b.above) return false;
    }
    for (std::size_t i = 0; i + 1 < levels.size(); ++i)
        if (!interval(static_cast<int>(i)).sameAs(other.interval(static_cast<int>(i)))) return false;
    return true;
}

QString ColorToText(const QRgb color)
{
    return QStringLiteral("#%1").arg(color, 8, 16, QLatin1Char('0')).toUpper();
}

std::optional<QRgb> ColorFromText(const QString& text)
{
    if (text.size() != 9 || !text.startsWith(QLatin1Char('#'))) return std::nullopt;
    bool ok = false;
    const uint value = text.mid(1).toUInt(&ok, 16);
    if (!ok) return std::nullopt;
    return static_cast<QRgb>(value);
}

QJsonObject ColorScheme::toJson() const
{
    QJsonArray levelArray;
    for (const ColorSchemeLevel& level : levels) {
        QJsonObject object{{QStringLiteral("p"), level.position},
                           {QStringLiteral("below"), ColorToText(level.below)},
                           {QStringLiteral("above"), ColorToText(level.above)}};
        if (level.twoColor) object.insert(QStringLiteral("two"), true);
        levelArray.append(object);
    }
    QJsonArray intervalArray;
    for (std::size_t i = 0; i + 1 < levels.size(); ++i) {
        const ColorSchemeInterval current = interval(static_cast<int>(i));
        QJsonObject object;
        if (current.interpolation != ColorInterpolation::Rgb)
            object.insert(QStringLiteral("mode"), ModeText(current.interpolation));
        if (current.solid) object.insert(QStringLiteral("solid"), true);
        if (current.emphasize) object.insert(QStringLiteral("emph"), true);
        if (current.nonLinear) object.insert(QStringLiteral("nonlinear"), true);
        if (std::abs(current.midpoint - 0.5) > 1e-12) object.insert(QStringLiteral("mid"), current.midpoint);
        if (std::abs(current.saturation - 1.0) > 1e-12) object.insert(QStringLiteral("s"), current.saturation);
        if (std::abs(current.value - 1.0) > 1e-12) object.insert(QStringLiteral("v"), current.value);
        intervalArray.append(object);
    }
    QJsonObject object{{QStringLiteral("levels"), levelArray}, {QStringLiteral("intervals"), intervalArray}};
    if (!name.isEmpty()) object.insert(QStringLiteral("name"), name);
    if (!baseName.isEmpty()) object.insert(QStringLiteral("base"), baseName);
    if (logarithmic) object.insert(QStringLiteral("log"), true);
    if (undefinedColor) object.insert(QStringLiteral("undefined"), ColorToText(*undefinedColor));
    return object;
}

std::optional<ColorScheme> ColorScheme::fromJson(const QJsonObject& object, QString* error)
{
    if (!PaletteReference::ValidateDefinition(object, error)) return std::nullopt;
    ColorScheme scheme;
    scheme.name = object.value(QStringLiteral("name")).toString();
    scheme.baseName = object.value(QStringLiteral("base")).toString();
    scheme.logarithmic = object.value(QStringLiteral("log")).toBool(false);
    const QString undefined = object.value(QStringLiteral("undefined")).toString();
    if (!undefined.isEmpty()) scheme.undefinedColor = ColorFromText(undefined);
    for (const QJsonValue& value : object.value(QStringLiteral("levels")).toArray()) {
        const QJsonObject level = value.toObject();
        ColorSchemeLevel made(level.value(QStringLiteral("p")).toDouble(),
            ColorFromText(level.value(QStringLiteral("below")).toString()).value_or(0xff000000),
            ColorFromText(level.value(QStringLiteral("above")).toString()).value_or(0xff000000));
        made.twoColor = level.value(QStringLiteral("two")).toBool(false);
        scheme.levels.push_back(made);
    }
    for (const QJsonValue& value : object.value(QStringLiteral("intervals")).toArray()) {
        const QJsonObject source = value.toObject();
        ColorSchemeInterval made;
        made.interpolation = ModeFromText(source.value(QStringLiteral("mode")).toString());
        made.solid = source.value(QStringLiteral("solid")).toBool(false);
        made.emphasize = source.value(QStringLiteral("emph")).toBool(false);
        made.nonLinear = source.value(QStringLiteral("nonlinear")).toBool(false);
        made.midpoint = source.value(QStringLiteral("mid")).toDouble(0.5);
        made.saturation = source.value(QStringLiteral("s")).toDouble(1.0);
        made.value = source.value(QStringLiteral("v")).toDouble(1.0);
        scheme.intervals.push_back(made);
    }
    scheme.normalize();
    return scheme;
}

ColorScheme ColorScheme::fromStops(const QString& schemeName,
                                   const std::vector<std::pair<double, QRgb>>& stops,
                                   const ColorInterpolation interpolation)
{
    ColorScheme scheme;
    scheme.name = schemeName;
    scheme.baseName = schemeName;
    for (const auto& [position, color] : stops) {
        if (!scheme.levels.empty() && std::abs(scheme.levels.back().position - position) < 1e-9) {
            // Two colours at one place: a band edge.
            scheme.levels.back().above = color;
            scheme.levels.back().twoColor = true;
            continue;
        }
        scheme.levels.emplace_back(position, color);
    }
    scheme.normalize();
    for (ColorSchemeInterval& current : scheme.intervals) current.interpolation = interpolation;
    return scheme;
}

std::optional<ColorScheme> ColorScheme::standard(const QString& schemeName)
{
    // The first four reproduce the palettes of earlier versions stop for stop.
    if (schemeName == QStringLiteral("ocean"))
        return fromStops(schemeName, {{0.0, Rgb(0, 0, 80)}, {0.3, Rgb(0, 0, 200)},
            {0.5, Rgb(0, 128, 255)}, {0.7, Rgb(0, 200, 200)}, {1.0, Rgb(0, 255, 128)}});
    if (schemeName == QStringLiteral("terrain"))
        return fromStops(schemeName, {{0.0, Rgb(0, 100, 0)}, {0.3, Rgb(34, 139, 34)},
            {0.5, Rgb(160, 140, 80)}, {0.7, Rgb(139, 90, 43)}, {1.0, Rgb(255, 255, 255)}});
    if (schemeName == QStringLiteral("diverging"))
        return fromStops(schemeName, {{0.0, Rgb(0, 0, 200)}, {0.5, Rgb(255, 255, 255)}, {1.0, Rgb(200, 0, 0)}});
    if (schemeName == QStringLiteral("hot"))
        return fromStops(schemeName, {{0.0, Rgb(0, 0, 0)}, {0.33, Rgb(200, 0, 0)},
            {0.66, Rgb(255, 200, 0)}, {1.0, Rgb(255, 255, 255)}});
    // The project's own maps, as the figure scripts and notebooks define them.
    if (schemeName == QStringLiteral("water_cmap"))
        // «Наши цвета»: tsunami-analysis/linfront.py, CreateSandHeatMap.ipynb.
        return fromStops(schemeName, Even({Rgb(0, 0, 77), Rgb(0, 0, 153), Rgb(0, 0, 255),
            Rgb(0, 255, 0), Rgb(255, 255, 0), Rgb(255, 0, 0)}));
    if (schemeName == QStringLiteral("hmax_heatmap"))
        // HmaxHeatMap.ipynb: blue at zero, red at the maximum.
        return fromStops(schemeName, Even({Rgb(0, 0, 255), Rgb(0, 255, 0), Rgb(255, 255, 0), Rgb(255, 0, 0)}));
    if (schemeName == QStringLiteral("eta_wave")) {
        // plot_s2_eta_max.py: see-through at zero, then blue -> cyan -> yellow -> red -> magenta.
        const auto a = [](int r, int g, int b, double alpha) {
            return qRgba(r, g, b, static_cast<int>(std::lround(alpha * 255)));
        };
        return fromStops(schemeName, Even({a(255, 255, 255, 0), a(0, 0, 102, 0.5), a(0, 77, 230, 0.7),
            a(0, 179, 230, 0.85), a(0, 255, 102, 0.95), a(255, 255, 0, 1), a(255, 128, 0, 1),
            a(255, 0, 0, 1), a(255, 0, 179, 1)}));
    }
    if (schemeName == QStringLiteral("sth_hmax"))
        // Coriolis reply, plot_pacific_hmax.py.
        return fromStops(schemeName, {{0.0, Rgb(0, 0, 16)}, {0.10, Rgb(0, 0, 128)}, {0.25, Rgb(0, 40, 255)},
            {0.40, Rgb(0, 192, 96)}, {0.50, Rgb(255, 255, 0)}, {0.75, Rgb(255, 140, 0)}, {1.0, Rgb(255, 0, 0)}});
    if (schemeName == QStringLiteral("ocean_blue"))
        // Bathymetry of the hybrid MC/DG figures: shallow light, deep dark.
        return fromStops(schemeName, Even({Rgb(0x8a, 0xb9, 0xd6), Rgb(0x38, 0x78, 0xa8),
            Rgb(0x1d, 0x4a, 0x78), Rgb(0x0a, 0x25, 0x47)}));
    if (schemeName == QStringLiteral("terrain_gradient"))
        // HmaxHeatMap.ipynb: deep ocean -> coast -> lowland -> mountains -> snow.
        return fromStops(schemeName, Even({Rgb(0, 0, 13), Rgb(0, 0, 26), Rgb(0, 0, 38), Rgb(0, 0, 64),
            Rgb(0, 0, 89), Rgb(0, 0, 115), Rgb(0, 0, 153), Rgb(0, 0, 204), Rgb(0, 0, 230), Rgb(0, 0, 255),
            Rgb(128, 153, 255), Rgb(255, 217, 128), Rgb(0, 153, 0), Rgb(77, 128, 51), Rgb(128, 77, 26),
            Rgb(153, 102, 77), Rgb(128, 128, 128), Rgb(179, 179, 179), Rgb(255, 255, 255)}));
    if (schemeName == QStringLiteral("realistic_map"))
        // check_source_position.py: sea below the middle, land above (TwoSlopeNorm at 0).
        return fromStops(schemeName, {{0.0, Rgb(0, 0, 128)}, {0.20, Rgb(0, 0, 255)}, {0.40, Rgb(0, 191, 255)},
            {0.49, Rgb(173, 216, 230)}, {0.50, Rgb(245, 245, 220)}, {0.65, Rgb(0, 128, 0)},
            {0.85, Rgb(165, 42, 42)}, {1.0, Rgb(255, 255, 255)}});
    // matplotlib maps used by the scripts.
    if (schemeName == QStringLiteral("hot_r"))
        // matplotlib hot, reversed: white, yellow, red, near black.
        return fromStops(schemeName, {{0.0, Rgb(255, 255, 255)}, {0.253968, Rgb(255, 255, 0)},
            {0.634921, Rgb(255, 0, 0)}, {1.0, Rgb(11, 0, 0)}});
    if (schemeName == QStringLiteral("RdBu_r"))
        return fromStops(schemeName, Even({Rgb(0x05, 0x30, 0x61), Rgb(0x21, 0x66, 0xac), Rgb(0x43, 0x93, 0xc3),
            Rgb(0x92, 0xc5, 0xde), Rgb(0xd1, 0xe5, 0xf0), Rgb(0xf7, 0xf7, 0xf7), Rgb(0xfd, 0xdb, 0xc7),
            Rgb(0xf4, 0xa5, 0x82), Rgb(0xd6, 0x60, 0x4d), Rgb(0xb2, 0x18, 0x2b), Rgb(0x67, 0x00, 0x1f)}));
    if (schemeName == QStringLiteral("inferno"))
        return fromStops(schemeName, Even({Rgb(0x00, 0x00, 0x04), Rgb(0x1b, 0x0c, 0x41), Rgb(0x4a, 0x0c, 0x6b),
            Rgb(0x78, 0x1c, 0x6d), Rgb(0xa5, 0x2c, 0x60), Rgb(0xcf, 0x44, 0x46), Rgb(0xed, 0x69, 0x25),
            Rgb(0xfb, 0x9b, 0x06), Rgb(0xf7, 0xd1, 0x3d), Rgb(0xfc, 0xff, 0xa4)}));
    if (schemeName == QStringLiteral("YlOrRd"))
        return fromStops(schemeName, Even({Rgb(0xff, 0xff, 0xcc), Rgb(0xff, 0xed, 0xa0), Rgb(0xfe, 0xd9, 0x76),
            Rgb(0xfe, 0xb2, 0x4c), Rgb(0xfd, 0x8d, 0x3c), Rgb(0xfc, 0x4e, 0x2a), Rgb(0xe3, 0x1a, 0x1c),
            Rgb(0xbd, 0x00, 0x26), Rgb(0x80, 0x00, 0x26)}));
    if (schemeName == QStringLiteral("Reds"))
        return fromStops(schemeName, Even({Rgb(0xff, 0xf5, 0xf0), Rgb(0xfe, 0xe0, 0xd2), Rgb(0xfc, 0xbb, 0xa1),
            Rgb(0xfc, 0x92, 0x72), Rgb(0xfb, 0x6a, 0x4a), Rgb(0xef, 0x3b, 0x2c), Rgb(0xcb, 0x18, 0x1d),
            Rgb(0xa5, 0x0f, 0x15), Rgb(0x67, 0x00, 0x0d)}));
    if (schemeName == QStringLiteral("Blues"))
        return fromStops(schemeName, Even({Rgb(0xf7, 0xfb, 0xff), Rgb(0xde, 0xeb, 0xf7), Rgb(0xc6, 0xdb, 0xef),
            Rgb(0x9e, 0xca, 0xe1), Rgb(0x6b, 0xae, 0xd6), Rgb(0x42, 0x92, 0xc6), Rgb(0x21, 0x71, 0xb5),
            Rgb(0x08, 0x51, 0x9c), Rgb(0x08, 0x30, 0x6b)}));
    if (schemeName == QStringLiteral("YlGnBu"))
        return fromStops(schemeName, Even({Rgb(0xff, 0xff, 0xd9), Rgb(0xed, 0xf8, 0xb1), Rgb(0xc7, 0xe9, 0xb4),
            Rgb(0x7f, 0xcd, 0xbb), Rgb(0x41, 0xb6, 0xc4), Rgb(0x1d, 0x91, 0xc0), Rgb(0x22, 0x5e, 0xa8),
            Rgb(0x25, 0x34, 0x94), Rgb(0x08, 0x1d, 0x58)}));
    if (schemeName == QStringLiteral("Greys"))
        return fromStops(schemeName, Even({Rgb(0xff, 0xff, 0xff), Rgb(0xf0, 0xf0, 0xf0), Rgb(0xd9, 0xd9, 0xd9),
            Rgb(0xbd, 0xbd, 0xbd), Rgb(0x96, 0x96, 0x96), Rgb(0x73, 0x73, 0x73), Rgb(0x52, 0x52, 0x52),
            Rgb(0x25, 0x25, 0x25), Rgb(0x00, 0x00, 0x00)}));
    if (schemeName == QStringLiteral("terrain_mpl"))
        return fromStops(schemeName, {{0.0, Rgb(51, 51, 153)}, {0.15, Rgb(0, 153, 255)}, {0.25, Rgb(0, 204, 102)},
            {0.50, Rgb(255, 255, 153)}, {0.75, Rgb(128, 92, 84)}, {1.0, Rgb(255, 255, 255)}});
    if (schemeName == QStringLiteral("rainbow"))
        return fromStops(schemeName, {{0.0, Rgb(0, 0, 255)}, {1.0, Rgb(255, 0, 0)}}, ColorInterpolation::HsvMax);
    if (schemeName == QStringLiteral("turbo"))
        return fromStops(schemeName, Even({Rgb(48, 18, 59), Rgb(65, 69, 171), Rgb(70, 117, 237),
            Rgb(57, 162, 252), Rgb(27, 207, 212), Rgb(36, 236, 166), Rgb(97, 252, 108),
            Rgb(164, 252, 59), Rgb(209, 232, 52), Rgb(243, 198, 58), Rgb(254, 155, 45),
            Rgb(243, 99, 21), Rgb(217, 56, 6), Rgb(177, 25, 1), Rgb(122, 4, 3)}));
    if (schemeName == QStringLiteral("jet"))
        return fromStops(schemeName, {{0.0, Rgb(0, 0, 127)}, {0.11, Rgb(0, 0, 255)},
            {0.36, Rgb(0, 255, 255)}, {0.5, Rgb(125, 255, 122)}, {0.64, Rgb(255, 255, 0)},
            {0.89, Rgb(255, 0, 0)}, {1.0, Rgb(127, 0, 0)}});
    if (schemeName == QStringLiteral("viridis"))
        return fromStops(schemeName, Even({Rgb(68, 1, 84), Rgb(72, 40, 120), Rgb(62, 73, 137),
            Rgb(49, 104, 142), Rgb(38, 130, 142), Rgb(31, 158, 137), Rgb(53, 183, 121),
            Rgb(110, 206, 88), Rgb(181, 222, 43), Rgb(253, 231, 37)}));
    if (schemeName == QStringLiteral("seismic"))
        return fromStops(schemeName, {{0.0, Rgb(0, 0, 77)}, {0.25, Rgb(0, 0, 255)},
            {0.5, Rgb(255, 255, 255)}, {0.75, Rgb(255, 0, 0)}, {1.0, Rgb(128, 0, 0)}});
    if (schemeName == QStringLiteral("bathymetry"))
        // Depth grows upwards on the scale: shallow water light, the deep dark.
        return fromStops(schemeName, Even({Rgb(222, 235, 247), Rgb(198, 219, 239), Rgb(158, 202, 225),
            Rgb(107, 174, 214), Rgb(66, 146, 198), Rgb(33, 113, 181), Rgb(8, 81, 156), Rgb(8, 48, 107)}));
    if (schemeName == QStringLiteral("topo_bathy"))
        // Sea below the middle of the scale, land above: a band edge at 0.5.
        return fromStops(schemeName, {{0.0, Rgb(8, 48, 107)}, {0.25, Rgb(33, 113, 181)},
            {0.5, Rgb(158, 202, 225)}, {0.5, Rgb(26, 152, 80)}, {0.7, Rgb(166, 217, 106)},
            {0.85, Rgb(166, 120, 70)}, {1.0, Rgb(255, 255, 255)}});
    if (schemeName == QStringLiteral("gray"))
        return fromStops(schemeName, {{0.0, Rgb(0, 0, 0)}, {1.0, Rgb(255, 255, 255)}});
    return std::nullopt;
}

QString ColorScheme::reference() const
{
    if (PaletteReference::IsStandard(name)) {
        if (const auto builtIn = standard(name); builtIn && builtIn->sameColorsAs(*this)) return name;
    }
    return PaletteReference::MakeInline(toJson());
}

ColorScheme ColorScheme::fromReference(const QString& reference, bool* ok)
{
    if (ok) *ok = true;
    if (const auto builtIn = standard(reference)) return *builtIn;
    if (const auto definition = PaletteReference::InlineDefinition(reference)) {
        if (auto parsed = fromJson(*definition)) return *parsed;
    }
    if (ok) *ok = false;
    return *standard(QStringLiteral("ocean"));
}

PaletteValueScale::PaletteValueScale(const double low, const double high, const bool logarithmic)
    : low_(low), high_(high), log_(logarithmic && canUseLogarithm(low, high))
{
}

bool PaletteValueScale::canUseLogarithm(const double low, const double high)
{
    return std::isfinite(low) && std::isfinite(high) && low > 0.0 && high > low;
}

double PaletteValueScale::positionOf(const double value) const
{
    if (!(high_ > low_) || std::isnan(value)) return 0.5;
    if (log_) {
        const double lo = std::log(low_);
        const double hi = std::log(high_);
        // Ends too close for their logarithms to differ: one place for all.
        if (!(hi > lo)) return 0.5;
        if (!(value > 0.0)) return -std::numeric_limits<double>::infinity();
        return (std::log(value) - lo) / (hi - lo);
    }
    const double span = high_ - low_;
    if (std::isfinite(span)) return (value - low_) / span;
    // The span overflows (e.g. -DBL_MAX..DBL_MAX): the same ratio on halves.
    return (value / 2.0 - low_ / 2.0) / (high_ / 2.0 - low_ / 2.0);
}

double PaletteValueScale::valueAt(const double position) const
{
    if (log_) {
        const double lo = std::log(low_);
        const double hi = std::log(high_);
        if (!(hi > lo)) return low_;
        return std::exp(lo + position * (hi - lo));
    }
    // Weighted ends: no overflowing span.
    return (1.0 - position) * low_ + position * high_;
}

ColorMapper::ColorMapper(const ColorScheme& scheme, const double low, const double high)
    : scale_(low, high, scheme.logarithmic), undefined_(scheme.undefinedColor.value_or(0u))
{
    ColorScheme normal = scheme;
    normal.normalize();
    for (std::size_t i = 1; i + 1 < normal.levels.size(); ++i) inner_.push_back(normal.levels[i].position);
    for (std::size_t i = 0; i + 1 < normal.levels.size(); ++i) {
        Segment segment;
        segment.low = normal.levels[i].position;
        segment.high = normal.levels[i + 1].position;
        segment.from = normal.levels[i].above;
        segment.to = normal.levels[i + 1].below;
        segment.interval = normal.interval(static_cast<int>(i));
        if (!segment.interval.solid && segment.interval.interpolation != ColorInterpolation::Rgb) {
            segment.table.resize(HsvTableSize);
            for (int k = 0; k < HsvTableSize; ++k)
                segment.table[static_cast<std::size_t>(k)] =
                    Mix(segment.from, segment.to, static_cast<double>(k) / (HsvTableSize - 1), segment.interval);
        }
        segments_.push_back(std::move(segment));
    }
}

QRgb ColorMapper::map(const double value) const
{
    if (segments_.empty()) return 0;
    if (!std::isfinite(value)) return undefined_;
    double position = scale_.positionOf(value);
    position = std::isnan(position) ? 0.0 : std::clamp(position, 0.0, 1.0);
    // As ColorScheme::evaluate: past every inner level at or below the place.
    const auto index = static_cast<std::size_t>(
        std::upper_bound(inner_.begin(), inner_.end(), position) - inner_.begin());
    const Segment& segment = segments_[std::min(index, segments_.size() - 1)];
    const double span = segment.high - segment.low;
    const double u = span > 1e-12 ? std::clamp((position - segment.low) / span, 0.0, 1.0) : 1.0;
    if (segment.table.empty()) return Mix(segment.from, segment.to, u, segment.interval);
    return segment.table[static_cast<std::size_t>(std::lround(u * (HsvTableSize - 1)))];
}
