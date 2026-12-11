#include "BuildingModel.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace {
bool Fail(QString* error, const QString& text)
{
    if (error) *error = text;
    return false;
}

bool Text(const QString& value, const qsizetype maximum, const bool multiline = false)
{
    if (value.size() > maximum) return false;
    for (const QChar c : value) {
        if (c.unicode() < 32 && !(multiline && (c == '\n' || c == '\r' || c == '\t'))) return false;
        if (c.unicode() == 127) return false;
    }
    return true;
}

int Side(const QPointF& a, const QPointF& b, const QPointF& c)
{
    const long double cross = (static_cast<long double>(b.x()) - a.x()) *
                                  (static_cast<long double>(c.y()) - a.y()) -
                              (static_cast<long double>(b.y()) - a.y()) *
                                  (static_cast<long double>(c.x()) - a.x());
    return cross > 0 ? 1 : cross < 0 ? -1 : 0;
}

bool OnSegment(const QPointF& a, const QPointF& b, const QPointF& p)
{
    return p.x() >= std::min(a.x(), b.x()) && p.x() <= std::max(a.x(), b.x()) &&
           p.y() >= std::min(a.y(), b.y()) && p.y() <= std::max(a.y(), b.y());
}

bool Intersects(const QPointF& a, const QPointF& b, const QPointF& c, const QPointF& d)
{
    if (std::max(a.x(), b.x()) < std::min(c.x(), d.x()) ||
        std::max(c.x(), d.x()) < std::min(a.x(), b.x()) ||
        std::max(a.y(), b.y()) < std::min(c.y(), d.y()) ||
        std::max(c.y(), d.y()) < std::min(a.y(), b.y())) return false;
    const int abc = Side(a, b, c), abd = Side(a, b, d);
    const int cda = Side(c, d, a), cdb = Side(c, d, b);
    return (abc * abd < 0 && cda * cdb < 0) ||
           (abc == 0 && OnSegment(a, b, c)) || (abd == 0 && OnSegment(a, b, d)) ||
           (cda == 0 && OnSegment(c, d, a)) || (cdb == 0 && OnSegment(c, d, b));
}

const QSet<QString>& Keys()
{
    static const QSet<QString> value{
        "id", "name", "type", "purpose", "horizontal_crs", "vertical_datum", "footprint",
        "base_elevation", "height", "floor_elevation", "openings_fraction", "orientation_degrees",
        "representation", "material", "foundation", "structural_reference", "geometry_source", "notes"};
    return value;
}
}

QString BuildingModel::displayType() const
{
    return type == QLatin1String("building") ? QCoreApplication::translate("BuildingModel", "Building") : type;
}

bool BuildingModel::validate(QString* error) const
{
    if (error) error->clear();
    static const QRegularExpression stableId(QStringLiteral("\\A[a-z0-9][a-z0-9._-]{0,127}\\z"));
    if (!stableId.match(id).hasMatch())
        return Fail(error, QStringLiteral("Building ID must contain 1..128 lowercase ASCII letters, digits, '.', '_' or '-'."));
    if (!Text(name, 256) || !Text(type, 128) || !Text(purpose, 1024) ||
        !Text(horizontalCrs, 1024) || !Text(verticalDatum, 1024) ||
        !Text(material, 2048) || !Text(foundation, 2048) ||
        !Text(structuralReference, 2048) || !Text(geometrySource, 2048) || !Text(notes, 8192, true))
        return Fail(error, QStringLiteral("Building text is oversized or contains unsupported control characters."));
    if (type.isEmpty() || !QStringList{"rigid_obstacle", "face_barrier", "porous_approximation"}.contains(representation))
        return Fail(error, QStringLiteral("Building type and a supported descriptive representation are required."));
    if (!std::isfinite(baseElevation) || std::abs(baseElevation) > 1e7 ||
        !std::isfinite(height) || height <= 0 || height > 1e6 ||
        !std::isfinite(openingsFraction) || openingsFraction < 0 || openingsFraction > 1 ||
        !std::isfinite(orientationDegrees) || orientationDegrees < 0 || orientationDegrees > 360)
        return Fail(error, QStringLiteral("Building elevations, positive height, openings fraction 0..1 and orientation 0..360 must be finite and bounded."));
    if (floorElevation && (!std::isfinite(*floorElevation) || *floorElevation < baseElevation ||
                           *floorElevation > baseElevation + height))
        return Fail(error, QStringLiteral("Building floor elevation must lie between its base and top."));
    if (footprint.size() < 3 || footprint.size() > MaximumVertices)
        return Fail(error, QStringLiteral("A building footprint requires 3..4096 vertices, without a repeated closing point."));
    std::set<std::pair<double, double>> unique;
    for (const QPointF& p : footprint) {
        if (!std::isfinite(p.x()) || !std::isfinite(p.y()) || std::abs(p.x()) > 1e9 || std::abs(p.y()) > 1e9 ||
            !unique.emplace(p.x(), p.y()).second)
            return Fail(error, QStringLiteral("Building footprint coordinates must be finite, bounded and distinct."));
    }
    const QPointF origin = footprint.front();
    long double twiceArea = 0;
    for (qsizetype i = 0; i < footprint.size(); ++i) {
        const auto& a = footprint.at(i);
        const auto& b = footprint.at((i + 1) % footprint.size());
        twiceArea += (static_cast<long double>(a.x()) - origin.x()) * (static_cast<long double>(b.y()) - origin.y()) -
                     (static_cast<long double>(a.y()) - origin.y()) * (static_cast<long double>(b.x()) - origin.x());
    }
    if (twiceArea == 0)
        return Fail(error, QStringLiteral("Building footprint must have nonzero area."));
    const qsizetype count = footprint.size();
    for (qsizetype i = 0; i < count; ++i) {
        for (qsizetype j = i + 1; j < count; ++j) {
            if (j == i + 1 || (i == 0 && j == count - 1)) continue;
            if (Intersects(footprint.at(i), footprint.at((i + 1) % count),
                           footprint.at(j), footprint.at((j + 1) % count)))
                return Fail(error, QStringLiteral("Building footprint edges must not cross or touch non-adjacent edges."));
        }
    }
    return true;
}

QJsonObject BuildingModel::toJson() const
{
    QJsonArray vertices;
    for (const auto& p : footprint) vertices.append(QJsonArray{p.x(), p.y()});
    return {{"id", id}, {"name", name}, {"type", type}, {"purpose", purpose},
            {"horizontal_crs", horizontalCrs}, {"vertical_datum", verticalDatum}, {"footprint", vertices},
            {"base_elevation", baseElevation}, {"height", height},
            {"floor_elevation", floorElevation ? QJsonValue(*floorElevation) : QJsonValue(QJsonValue::Null)},
            {"openings_fraction", openingsFraction}, {"orientation_degrees", orientationDegrees},
            {"representation", representation}, {"material", material}, {"foundation", foundation},
            {"structural_reference", structuralReference}, {"geometry_source", geometrySource}, {"notes", notes}};
}

bool BuildingModel::fromJson(const QJsonValue& value, BuildingModel& output, QString* error)
{
    if (!value.isObject()) return Fail(error, QStringLiteral("Building must be an object."));
    const auto object = value.toObject();
    if (object.size() != Keys().size()) return Fail(error, QStringLiteral("Building fields are missing or unknown."));
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!Keys().contains(it.key())) return Fail(error, QStringLiteral("Unknown building field: %1").arg(it.key()));
    for (const QString& key : {QStringLiteral("id"), QStringLiteral("name"), QStringLiteral("type"), QStringLiteral("purpose"),
             QStringLiteral("horizontal_crs"), QStringLiteral("vertical_datum"), QStringLiteral("representation"),
             QStringLiteral("material"), QStringLiteral("foundation"), QStringLiteral("structural_reference"),
             QStringLiteral("geometry_source"), QStringLiteral("notes")})
        if (!object.value(key).isString()) return Fail(error, QStringLiteral("Building text field has an invalid type: %1").arg(key));
    for (const QString& key : {QStringLiteral("base_elevation"), QStringLiteral("height"),
             QStringLiteral("openings_fraction"), QStringLiteral("orientation_degrees")})
        if (!object.value(key).isDouble()) return Fail(error, QStringLiteral("Building numeric field has an invalid type: %1").arg(key));
    if ((!object.value("floor_elevation").isNull() && !object.value("floor_elevation").isDouble()) ||
        !object.value("footprint").isArray() || object.value("footprint").toArray().size() > MaximumVertices)
        return Fail(error, QStringLiteral("Building floor elevation or footprint representation is invalid."));
    BuildingModel candidate;
    candidate.id = object.value("id").toString(); candidate.name = object.value("name").toString();
    candidate.type = object.value("type").toString(); candidate.purpose = object.value("purpose").toString();
    candidate.horizontalCrs = object.value("horizontal_crs").toString(); candidate.verticalDatum = object.value("vertical_datum").toString();
    candidate.baseElevation = object.value("base_elevation").toDouble(); candidate.height = object.value("height").toDouble();
    if (!object.value("floor_elevation").isNull()) candidate.floorElevation = object.value("floor_elevation").toDouble();
    candidate.openingsFraction = object.value("openings_fraction").toDouble();
    candidate.orientationDegrees = object.value("orientation_degrees").toDouble();
    candidate.representation = object.value("representation").toString(); candidate.material = object.value("material").toString();
    candidate.foundation = object.value("foundation").toString(); candidate.structuralReference = object.value("structural_reference").toString();
    candidate.geometrySource = object.value("geometry_source").toString(); candidate.notes = object.value("notes").toString();
    for (const auto& point : object.value("footprint").toArray()) {
        if (!point.isArray() || point.toArray().size() != 2 || !point.toArray().at(0).isDouble() || !point.toArray().at(1).isDouble())
            return Fail(error, QStringLiteral("Building footprint vertices require exactly two numeric Cartesian coordinates."));
        candidate.footprint.append({point.toArray().at(0).toDouble(), point.toArray().at(1).toDouble()});
    }
    if (!candidate.validate(error)) return false;
    output = std::move(candidate);
    if (error) error->clear();
    return true;
}
