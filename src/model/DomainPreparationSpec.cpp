#include "DomainPreparationSpec.h"

#include <QJsonArray>
#include <QMap>
#include <QSet>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace {
bool fail(QString* error, const QString& text)
{
    if (error) *error = text;
    return false;
}

bool integer(const QJsonValue& value, int minimum, int maximum, int& result)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || number < minimum || number > maximum || number != std::floor(number)) return false;
    result = static_cast<int>(number);
    return true;
}

bool identifier(const QString& id)
{
    const auto letter = [](QChar c) {
        return c >= QLatin1Char('a') && c <= QLatin1Char('z');
    };
    return !id.isEmpty() && id.size() <= 48 && letter(id.front()) &&
        std::all_of(id.cbegin(), id.cend(), [&](QChar c) {
            return letter(c) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('_');
        });
}

bool keys(const QJsonObject& object, const QSet<QString>& allowed)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return false;
    return true;
}
}

bool DomainPreparationSpec::validateDefinition(const QJsonObject& definition,
    const int rootRows, const int rootColumns, QString* error)
{
    if (error) error->clear();
    int schema = 0;
    if (!keys(definition, {"schema_version", "levels", "adaptation"}) ||
        !integer(definition.value("schema_version"), 1, 1, schema) ||
        !definition.value("levels").isArray() || !definition.value("adaptation").isObject() ||
        rootRows < 0 || rootColumns < 0 || (rootRows == 0) != (rootColumns == 0))
        return fail(error, QStringLiteral("A definition requires schema_version 1, levels and adaptation objects."));
    const auto levels = definition.value("levels").toArray();
    if (levels.size() > 31)
        return fail(error, QStringLiteral("A hierarchy supports at most 32 grids including the root."));
    struct Level { QString id; QString parent; int row; int column; int roiRows; int roiColumns; int rows; int columns; int depth; };
    QVector<Level> accepted{{QStringLiteral("root"), {}, 0, 0, rootRows, rootColumns, rootRows, rootColumns, 0}};
    QMap<QString, int> index{{QStringLiteral("root"), 0}};
    qint64 total = static_cast<qint64>(rootRows) * rootColumns;
    if (total > 1000000)
        return fail(error, QStringLiteral("Hierarchy exceeds the total budget of 1000000 cells."));
    for (const auto& entry : levels) {
        if (!entry.isObject()) return fail(error, QStringLiteral("Every hierarchy level must be an object."));
        const auto value = entry.toObject();
        Level level{value.value("id").toString(), value.value("parent").toString(), 0, 0, 0, 0, 0, 0, 0};
        int ratio = 0;
        if (!keys(value, {"id", "parent", "row", "column", "rows", "columns", "ratio"}) ||
            !identifier(level.id) || index.contains(level.id) || !index.contains(level.parent) ||
            !integer(value.value("row"), 1, 1000000, level.row) ||
            !integer(value.value("column"), 1, 1000000, level.column) ||
            !integer(value.value("rows"), 1, 1000000, level.roiRows) ||
            !integer(value.value("columns"), 1, 1000000, level.roiColumns) ||
            !integer(value.value("ratio"), 2, 8, ratio))
            return fail(error, QStringLiteral("Hierarchy IDs must be unique lowercase ASCII names with an earlier parent; ROI integers and ratio 2..8 are required."));
        const auto& parent = accepted.at(index.value(level.parent));
        level.depth = parent.depth + 1;
        if (level.depth > 6 || (parent.rows > 0 &&
            (static_cast<qint64>(level.row) + level.roiRows >= parent.rows ||
             static_cast<qint64>(level.column) + level.roiColumns >= parent.columns)))
            return fail(error, QStringLiteral("Every child needs a one-cell interior margin and at most six nested levels."));
        for (const auto& sibling : accepted) {
            if (sibling.parent == level.parent &&
                level.row < sibling.row + sibling.roiRows && sibling.row < level.row + level.roiRows &&
                level.column < sibling.column + sibling.roiColumns && sibling.column < level.column + level.roiColumns)
                return fail(error, QStringLiteral("Sibling hierarchy regions must not overlap."));
        }
        const qint64 childRows = static_cast<qint64>(level.roiRows) * ratio;
        const qint64 childColumns = static_cast<qint64>(level.roiColumns) * ratio;
        if (childRows > 1000000 || childColumns > 1000000 || childRows * childColumns > 1000000 - total)
            return fail(error, QStringLiteral("Hierarchy exceeds the total budget of 1000000 cells."));
        level.rows = static_cast<int>(childRows);
        level.columns = static_cast<int>(childColumns);
        total += childRows * childColumns;
        index.insert(level.id, static_cast<int>(accepted.size()));
        accepted.push_back(level);
    }
    const auto adaptation = definition.value("adaptation").toObject();
    if (!keys(adaptation, {"enabled", "max_passes", "max_triangles", "coast_band_m", "slope_threshold", "target_size"}) ||
        !adaptation.value("enabled").isBool())
        return fail(error, QStringLiteral("Adaptation requires a boolean enabled flag and known refinement options."));
    int ignored = 0;
    if ((adaptation.contains("max_passes") && !integer(adaptation.value("max_passes"), 1, 64, ignored)) ||
        (adaptation.contains("max_triangles") && !integer(adaptation.value("max_triangles"), 2, 2000000, ignored)))
        return fail(error, QStringLiteral("Adaptive limits require max_passes 1..64 and max_triangles 2..2000000."));
    for (const QString& key : {QStringLiteral("coast_band_m"), QStringLiteral("slope_threshold"), QStringLiteral("target_size")}) {
        if (!adaptation.contains(key)) continue;
        const auto value = adaptation.value(key);
        if (!value.isDouble() || !std::isfinite(value.toDouble()) || value.toDouble() < 0.0)
            return fail(error, QStringLiteral("Adaptive physical criteria must be finite and nonnegative."));
    }
    if (adaptation.value("enabled").toBool() &&
        (adaptation.value("coast_band_m").toDouble() > 0.0 || adaptation.value("slope_threshold").toDouble() > 0.0) &&
        adaptation.value("target_size").toDouble() <= 0.0)
        return fail(error, QStringLiteral("Coast or slope adaptation requires a positive target_size."));
    return true;
}
