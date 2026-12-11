#include "PaletteReference.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QRegularExpression>

#include <cmath>

namespace PaletteReference {
namespace {

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool IsColorText(const QJsonValue& value, const bool allowEmpty)
{
    static const QRegularExpression pattern(QStringLiteral("^#[0-9A-Fa-f]{8}$"));
    if (!value.isString()) return false;
    const QString text = value.toString();
    return (allowEmpty && text.isEmpty()) || pattern.match(text).hasMatch();
}

bool IsFiniteIn(const QJsonValue& value, const double minimum, const double maximum)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    return std::isfinite(number) && number >= minimum && number <= maximum;
}

bool OptionalBool(const QJsonObject& object, const QString& key)
{
    return !object.contains(key) || object.value(key).isBool();
}

} // namespace

const QStringList& StandardNames()
{
    static const QStringList names{
        // The project's own (Python figure scripts and heat-map notebooks).
        QStringLiteral("water_cmap"), QStringLiteral("hmax_heatmap"), QStringLiteral("eta_wave"),
        QStringLiteral("sth_hmax"), QStringLiteral("ocean_blue"), QStringLiteral("terrain_gradient"),
        QStringLiteral("realistic_map"),
        // matplotlib maps the scripts use.
        QStringLiteral("hot_r"), QStringLiteral("turbo"), QStringLiteral("RdBu_r"),
        QStringLiteral("seismic"), QStringLiteral("viridis"), QStringLiteral("inferno"),
        QStringLiteral("YlOrRd"), QStringLiteral("Reds"), QStringLiteral("Blues"),
        QStringLiteral("YlGnBu"), QStringLiteral("Greys"), QStringLiteral("terrain_mpl"),
        // Earlier versions of the application (kept for their documents).
        QStringLiteral("ocean"), QStringLiteral("terrain"), QStringLiteral("diverging"),
        QStringLiteral("hot"), QStringLiteral("rainbow"), QStringLiteral("jet"),
        QStringLiteral("bathymetry"), QStringLiteral("topo_bathy"), QStringLiteral("gray")};
    return names;
}

bool IsStandard(const QString& reference)
{
    return StandardNames().contains(reference);
}

bool IsInline(const QString& reference)
{
    return reference.startsWith(InlinePrefix());
}

QString MakeInline(const QJsonObject& definition)
{
    return InlinePrefix() + QString::fromUtf8(QJsonDocument(definition).toJson(QJsonDocument::Compact));
}

bool ValidateDefinition(const QJsonObject& definition, QString* error)
{
    for (auto it = definition.constBegin(); it != definition.constEnd(); ++it) {
        static const QStringList known{QStringLiteral("name"), QStringLiteral("base"),
            QStringLiteral("log"), QStringLiteral("undefined"), QStringLiteral("levels"),
            QStringLiteral("intervals")};
        if (!known.contains(it.key()))
            return Fail(error, QStringLiteral("Palette definition has an unknown key '%1'.").arg(it.key()));
    }
    for (const QString& key : {QStringLiteral("name"), QStringLiteral("base")}) {
        const QJsonValue value = definition.value(key);
        if (!value.isUndefined() && (!value.isString() || value.toString().size() > MaximumNameLength))
            return Fail(error, QStringLiteral("Palette %1 must be a short string.").arg(key));
    }
    if (!OptionalBool(definition, QStringLiteral("log")))
        return Fail(error, QStringLiteral("Palette 'log' must be boolean."));
    if (definition.contains(QStringLiteral("undefined")) &&
        !IsColorText(definition.value(QStringLiteral("undefined")), true))
        return Fail(error, QStringLiteral("Palette undefined colour must be #AARRGGBB or empty."));

    const QJsonValue levelsValue = definition.value(QStringLiteral("levels"));
    if (!levelsValue.isArray()) return Fail(error, QStringLiteral("Palette levels are missing."));
    const QJsonArray levels = levelsValue.toArray();
    if (levels.size() < 2 || levels.size() > MaximumLevels)
        return Fail(error, QStringLiteral("A palette needs 2 to %1 levels.").arg(MaximumLevels));
    double previous = -1.0;
    for (const QJsonValue& value : levels) {
        if (!value.isObject()) return Fail(error, QStringLiteral("Palette level must be an object."));
        const QJsonObject level = value.toObject();
        for (auto it = level.constBegin(); it != level.constEnd(); ++it) {
            if (it.key() != QStringLiteral("p") && it.key() != QStringLiteral("below") &&
                it.key() != QStringLiteral("above") && it.key() != QStringLiteral("two"))
                return Fail(error, QStringLiteral("Palette level has an unknown key '%1'.").arg(it.key()));
        }
        if (!IsFiniteIn(level.value(QStringLiteral("p")), 0.0, 1.0))
            return Fail(error, QStringLiteral("Palette level position must be in [0,1]."));
        const double position = level.value(QStringLiteral("p")).toDouble();
        if (position < previous) return Fail(error, QStringLiteral("Palette levels must be ordered."));
        previous = position;
        if (!IsColorText(level.value(QStringLiteral("below")), false) ||
            !IsColorText(level.value(QStringLiteral("above")), false))
            return Fail(error, QStringLiteral("Palette level colours must be #AARRGGBB."));
        if (!OptionalBool(level, QStringLiteral("two")))
            return Fail(error, QStringLiteral("Palette level 'two' must be boolean."));
    }
    if (levels.first().toObject().value(QStringLiteral("p")).toDouble() != 0.0 ||
        levels.last().toObject().value(QStringLiteral("p")).toDouble() != 1.0)
        return Fail(error, QStringLiteral("Palette levels must start at 0 and end at 1."));

    const QJsonValue intervalsValue = definition.value(QStringLiteral("intervals"));
    if (!intervalsValue.isUndefined()) {
        if (!intervalsValue.isArray()) return Fail(error, QStringLiteral("Palette intervals must be an array."));
        const QJsonArray intervals = intervalsValue.toArray();
        if (intervals.size() != levels.size() - 1)
            return Fail(error, QStringLiteral("A palette needs one interval between each two levels."));
        for (const QJsonValue& value : intervals) {
            if (!value.isObject()) return Fail(error, QStringLiteral("Palette interval must be an object."));
            const QJsonObject interval = value.toObject();
            for (auto it = interval.constBegin(); it != interval.constEnd(); ++it) {
                static const QStringList known{QStringLiteral("mode"), QStringLiteral("solid"),
                    QStringLiteral("emph"), QStringLiteral("nonlinear"), QStringLiteral("mid"),
                    QStringLiteral("s"), QStringLiteral("v")};
                if (!known.contains(it.key()))
                    return Fail(error, QStringLiteral("Palette interval has an unknown key '%1'.").arg(it.key()));
            }
            const QJsonValue mode = interval.value(QStringLiteral("mode"));
            if (!mode.isUndefined() && mode != QJsonValue(QStringLiteral("rgb")) &&
                mode != QJsonValue(QStringLiteral("hsv_min")) && mode != QJsonValue(QStringLiteral("hsv_max")))
                return Fail(error, QStringLiteral("Palette interval mode must be rgb, hsv_min or hsv_max."));
            for (const QString& key : {QStringLiteral("solid"), QStringLiteral("emph"), QStringLiteral("nonlinear")})
                if (!OptionalBool(interval, key))
                    return Fail(error, QStringLiteral("Palette interval '%1' must be boolean.").arg(key));
            for (const QString& key : {QStringLiteral("mid"), QStringLiteral("s"), QStringLiteral("v")})
                if (interval.contains(key) && !IsFiniteIn(interval.value(key), 0.0, 1.0))
                    return Fail(error, QStringLiteral("Palette interval '%1' must be in [0,1].").arg(key));
        }
    }
    return true;
}

std::optional<QJsonObject> InlineDefinition(const QString& reference, QString* error)
{
    if (!IsInline(reference)) {
        Fail(error, QStringLiteral("Palette reference is not an inline definition."));
        return std::nullopt;
    }
    if (reference.size() > MaximumInlineBytes) {
        Fail(error, QStringLiteral("Inline palette definition is too large."));
        return std::nullopt;
    }
    QJsonParseError parse{};
    const QJsonDocument document = QJsonDocument::fromJson(
        reference.mid(InlinePrefix().size()).toUtf8(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        Fail(error, QStringLiteral("Inline palette definition is not a JSON object."));
        return std::nullopt;
    }
    const QJsonObject definition = document.object();
    if (!ValidateDefinition(definition, error)) return std::nullopt;
    return definition;
}

bool Validate(const QString& reference, QString* error)
{
    if (IsStandard(reference)) return true;
    if (IsInline(reference)) return InlineDefinition(reference, error).has_value();
    return Fail(error, QStringLiteral("layer palette is unsupported"));
}

} // namespace PaletteReference
