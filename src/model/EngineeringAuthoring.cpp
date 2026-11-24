#include "EngineeringAuthoring.h"
#include "model/StrictEngineeringJson.h"
#include "model/BuildingLoadSeries.h"
#include "solver/PreparedBuildingGeometry.h"
#include <QByteArrayView>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>
#include <bit>
#include <cmath>
#include <initializer_list>
#include <utility>
#include <algorithm>

namespace {
bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }
bool Text(const QString& text, qsizetype limit, bool empty = true, bool multiline = false)
{
    if (!StrictEngineeringJson::wellFormedUtf16(text) || text.size() > limit || (!empty && text.trimmed().isEmpty())) return false;
    for (const auto c : text) {
        if (c.unicode() == 127) return false;
        if (c.unicode() < 32 && !(multiline && (c == '\n' || c == '\r' || c == '\t'))) return false;
    }
    return true;
}
bool Id(const QString& text)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[a-z0-9][a-z0-9._-]{0,127}\\z"));
    return pattern.match(text).hasMatch();
}
bool Sha(const QString& text)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return pattern.match(text).hasMatch();
}
bool JsonShape(const QJsonValue& value, QString* error)
{
    // Iterative admission BEFORE any writer sees untrusted JSON. The eventual
    // exact typed schemas are much shallower. These are parser work bounds,
    // not permission to raise the combined ModelDraft 4 MiB byte budget.
    constexpr qsizetype MaximumNodes = 262144;
    constexpr quint64 MaximumUtf16Bytes = 16ULL * 1024 * 1024;
    struct Node { QJsonValue value; int depth; };
    QVector<Node> pending; pending.append({value, 0});
    qsizetype visited = 0; quint64 textBytes = 0;
    const auto text = [&](const QString& s) {
        const auto bytes = static_cast<quint64>(s.size()) * sizeof(QChar);
        if (bytes > MaximumUtf16Bytes - textBytes) return false;
        textBytes += bytes; return true;
    };
    while (!pending.isEmpty()) {
        const auto node = pending.takeLast();
        if (++visited > MaximumNodes || node.depth > 64)
            return Fail(error, QStringLiteral("Engineering JSON exceeds depth/node admission limits."));
        if (node.value.isString() && !text(node.value.toString()))
            return Fail(error, QStringLiteral("Engineering JSON text exceeds its admission budget."));
        if (node.value.isObject()) {
            const auto object = node.value.toObject();
            if (object.size() > MaximumNodes - visited - pending.size())
                return Fail(error, QStringLiteral("Engineering JSON exceeds its node admission budget."));
            for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
                if (!text(it.key())) return Fail(error, QStringLiteral("Engineering JSON keys exceed the text admission budget."));
                pending.append({it.value(), node.depth + 1});
            }
        } else if (node.value.isArray()) {
            const auto array = node.value.toArray();
            if (array.size() > MaximumNodes - visited - pending.size())
                return Fail(error, QStringLiteral("Engineering JSON exceeds its node admission budget."));
            for (const auto& item : array) pending.append({item, node.depth + 1});
        }
    }
    return true;
}
bool JsonBytes(const QByteArray& bytes, qsizetype maximum, QJsonObject& output, QString* error)
{
    if (bytes.isEmpty() || bytes.size() > maximum)
        return Fail(error, QStringLiteral("Engineering JSON bytes exceed the admitted document budget."));
    QJsonObject candidate;
    if (!StrictEngineeringJson::parseObject(bytes, maximum, candidate, error) || !JsonShape(candidate, error)) return false;
    output = candidate; return true;
}
QStringList PropertyIds()
{ return {"mass_kg", "centre_of_mass_xyz_m", "friction_coefficient", "bearing_limit_pa", "tie_down_capacity_n"}; }
QStringList Components() { return {"Fx", "Fy", "Fz", "Mx", "My", "Mz"}; }
QJsonArray Strings(const QStringList& values)
{ QJsonArray a; for (const auto& value : values) a.append(value); return a; }
bool StringList(const QStringList& values, qsizetype maximum, bool identifiers, qsizetype textLimit = 256)
{
    if (values.size() > maximum) return false;
    QSet<QString> seen;
    for (const auto& value : values) {
        if (!(identifiers ? Id(value) : Text(value, textLimit, false)) || seen.contains(value)) return false;
        seen.insert(value);
    }
    return true;
}
bool Object(const QJsonValue& value, QJsonObject& output,
            std::initializer_list<const char*> required, QString* error,
            std::initializer_list<const char*> optional = {})
{
    if (!value.isObject()) return Fail(error, QStringLiteral("Engineering value must be an object."));
    const auto object = value.toObject(); QSet<QString> keys;
    for (const auto* name : required) {
        if (!object.contains(QLatin1String(name))) return Fail(error, QStringLiteral("Missing engineering field: %1").arg(QLatin1String(name)));
        keys.insert(QLatin1String(name));
    }
    for (const auto* name : optional) keys.insert(QLatin1String(name));
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key())) return Fail(error, QStringLiteral("Unknown engineering field: %1").arg(it.key()));
    output = object; return true;
}
bool S(const QJsonObject& object, const char* key, QString& output, QString* error)
{
    const auto value = object.value(QLatin1String(key));
    if (!value.isString()) return Fail(error, QStringLiteral("Engineering string required: %1").arg(QLatin1String(key)));
    output = value.toString(); return true;
}
bool D(const QJsonObject& object, const char* key, double& output, QString* error)
{
    const auto value = object.value(QLatin1String(key));
    if (!value.isDouble() || !std::isfinite(value.toDouble())) return Fail(error, QStringLiteral("Finite engineering number required: %1").arg(QLatin1String(key)));
    output = value.toDouble(); return true;
}
bool U(const QJsonObject& object, const char* key, quint64& output, QString* error)
{
    const auto value = object.value(QLatin1String(key));
    static const QRegularExpression decimal(QStringLiteral("\\A(?:0|[1-9][0-9]{0,19})\\z"));
    bool ok = false;
    if (!value.isString() || !decimal.match(value.toString()).hasMatch())
        return Fail(error, QStringLiteral("Canonical decimal string required: %1").arg(QLatin1String(key)));
    const auto number = value.toString().toULongLong(&ok);
    if (!ok) return Fail(error, QStringLiteral("Engineering integer overflow."));
    output = number; return true;
}
bool Version(const QJsonObject& object, QString* error)
{
    const auto value = object.value("schema_version");
    return (value.isDouble() && value.toDouble() == 1.0) || Fail(error, QStringLiteral("Unsupported engineering schema version."));
}
template<std::size_t N> bool Finite(const std::array<double, N>& a)
{ for (const auto value : a) if (!std::isfinite(value)) return false; return true; }
template<std::size_t N> QJsonArray Numbers(const std::array<double, N>& a)
{ QJsonArray result; for (const auto v : a) result.append(v); return result; }
template<std::size_t N> bool Vector(const QJsonValue& value, std::array<double, N>& output, QString* error)
{
    if (!value.isArray() || value.toArray().size() != static_cast<qsizetype>(N)) return Fail(error, QStringLiteral("Engineering vector dimension mismatch."));
    std::array<double, N> result; const auto array = value.toArray();
    for (std::size_t index = 0; index < N; ++index) {
        const auto item = array.at(static_cast<qsizetype>(index));
        if (!item.isDouble() || !std::isfinite(item.toDouble())) return Fail(error, QStringLiteral("Engineering vector requires finite numbers."));
        result[index] = item.toDouble();
    }
    output = result; return true;
}
bool List(const QJsonValue& value, QStringList& output, qsizetype maximum, QString* error)
{
    if (!value.isArray() || value.toArray().size() > maximum) return Fail(error, QStringLiteral("Engineering list exceeds its bound or is not an array."));
    QStringList result;
    for (const auto& entry : value.toArray()) {
        if (!entry.isString()) return Fail(error, QStringLiteral("Engineering list item must be a string."));
        result.append(entry.toString());
    }
    output = result; return true;
}
template<class T> QJsonArray Objects(const QVector<T>& values)
{ QJsonArray result; for (const auto& item : values) result.append(item.toJson()); return result; }
template<class T> bool Items(const QJsonValue& value, QVector<T>& output, qsizetype maximum, QString* error)
{
    if (!value.isArray() || value.toArray().size() > maximum) return Fail(error, QStringLiteral("Engineering object array exceeds its bound."));
    QVector<T> result;
    for (const auto& entry : value.toArray()) { T item; if (!T::fromJson(entry, item, error)) return false; result.append(std::move(item)); }
    output = std::move(result); return true;
}
bool Nullable(const QJsonValue& value, std::optional<double>& output, QString* error)
{
    if (value.isNull()) { output.reset(); return true; }
    if (!value.isDouble() || !std::isfinite(value.toDouble())) return Fail(error, QStringLiteral("Property requires a finite number or explicit null."));
    output = value.toDouble(); return true;
}
QJsonValue NullableJson(const std::optional<double>& value)
{ return value ? QJsonValue(*value) : QJsonValue(QJsonValue::Null); }
QJsonArray Polygon(const QVector<QPointF>& points)
{ QJsonArray result; for (const auto& p : points) result.append(QJsonArray{p.x(), p.y()}); return result; }
bool ReadPolygon(const QJsonValue& value, QVector<QPointF>& output, QString* error)
{
    if (!value.isArray() || value.toArray().size() < 3 || value.toArray().size() > BuildingModel::MaximumVertices)
        return Fail(error, QStringLiteral("Engineering support polygon requires 3..4096 vertices."));
    QVector<QPointF> points;
    for (const auto& row : value.toArray()) { std::array<double, 2> point; if (!Vector(row, point, error)) return false; points.append(QPointF(point[0], point[1])); }
    output = std::move(points); return true;
}
bool PolygonAdmission(const QString& id, const QString& crs, const QString& datum,
                      const QVector<QPointF>& polygon, double z, QString* error)
{
    // Reuse existing authoring polygon/extent validation, not a solver or a
    // structural calculation. The proxy's unit height has no physical meaning.
    BuildingModel proxy; proxy.id = id; proxy.horizontalCrs = crs; proxy.verticalDatum = datum;
    proxy.footprint = polygon; proxy.baseElevation = z; proxy.height = 1;
    return proxy.validate(error);
}
void HashU64(QCryptographicHash& hash, quint64 value)
{
    const quint64 little = qToLittleEndian(value);
    hash.addData(QByteArrayView(reinterpret_cast<const char*>(&little), static_cast<qsizetype>(sizeof(little))));
}
void HashText(QCryptographicHash& hash, const QString& value)
{ const auto bytes = value.toUtf8(); HashU64(hash, static_cast<quint64>(bytes.size())); hash.addData(bytes); }
void HashDouble(QCryptographicHash& hash, double value)
{
    static_assert(sizeof(double) == sizeof(quint64) && std::numeric_limits<double>::is_iec559);
    HashU64(hash, std::bit_cast<quint64>(value == 0.0 ? 0.0 : value));
}
bool Conventions(const QJsonObject& o, QString* error, const QString& action = QStringLiteral("fluid_on_building"))
{
    return (o.value("force_units") == QJsonValue("N") && o.value("moment_units") == QJsonValue("N*m") &&
        o.value("coordinate_system") == QJsonValue("right_handed_world_xyz_z_up_metres") &&
        o.value("action") == QJsonValue(action) &&
        o.value("moment_reference") == QJsonValue("fixed_object_reference_xyz") &&
        o.value("component_order") == QJsonValue(Strings(Components()))) || Fail(error, QStringLiteral("Unsupported units, axes, action, reference or component order."));
}
void AddConventions(QJsonObject& o, const QString& action = QStringLiteral("fluid_on_building"))
{
    o.insert("force_units", "N"); o.insert("moment_units", "N*m");
    o.insert("coordinate_system", "right_handed_world_xyz_z_up_metres"); o.insert("action", action);
    o.insert("moment_reference", "fixed_object_reference_xyz"); o.insert("component_order", Strings(Components()));
}
bool Reference(const QString& id, const QStringList& clauses, const RfDesignProfile& profile, QString* error)
{
    if (id.isEmpty()) return clauses.isEmpty() || Fail(error, QStringLiteral("Clauses need an explicit RF reference."));
    for (const auto& ref : profile.references) if (ref.id == id) {
        for (const auto& clause : clauses) if (!ref.clauses.contains(clause))
            return Fail(error, QStringLiteral("A requested clause is not in the captured RF reference."));
        return true;
    }
    return Fail(error, QStringLiteral("Engineering RF reference is missing."));
}
bool DraftJsonBudget(const EngineeringDraft& draft, QString* error)
{
    if(draft.models.size()>1024||draft.plans.size()>1024)return Fail(error,QStringLiteral("Engineering collection bound exceeded before serialization."));
    qsizetype used=QJsonDocument(QJsonObject{{"schema_version",1},{"models",QJsonArray{}},{"plans",QJsonArray{}}}).toJson(QJsonDocument::Compact).size();
    const auto take=[&](qsizetype bytes){if(bytes>EngineeringDraft::MaximumDocumentBytes-used)return Fail(error,QStringLiteral("Engineering aggregate JSON exceeds4 MiB before whole-tree serialization."));used+=bytes;return true;};
    const auto value=[&](const QJsonObject& object){return take(QJsonDocument(object).toJson(QJsonDocument::Compact).size());};
    // Each leaf is independently validated/bounded before its small encoding.
    // Root/plan shells include array brackets; adding leaf byte lengths and
    // per-array commas gives EXACT compact writer length, not an estimate.
    for(qsizetype i=0;i<draft.models.size();++i){const auto& model=draft.models[i];if(!model.validate(error)||!take(i?1:0)||!value(model.toJson()))return false;}
    for(qsizetype i=0;i<draft.plans.size();++i){const auto& plan=draft.plans[i];if(!plan.validate(error)||!take(i?1:0)||!value({{"object_id",plan.objectId},{"model_asset_id",plan.modelAssetId},{"case_bindings",QJsonArray{}},{"combinations",QJsonArray{}},{"requested_checks",QJsonArray{}}}))return false;
        for(qsizetype k=0;k<plan.caseBindings.size();++k)if(!take(k?1:0)||!value(plan.caseBindings[k].toJson()))return false;
        for(qsizetype k=0;k<plan.combinations.size();++k)if(!take(k?1:0)||!value(plan.combinations[k].toJson()))return false;
        for(qsizetype k=0;k<plan.requestedChecks.size();++k)if(!take(k?1:0)||!value(plan.requestedChecks[k].toJson()))return false;
    }
    return true;
}
}

bool EngineeringAssetLocator::validate(quint64 maximumBytes, QString* error) const
{
    return (Text(path, 4096, false) && Sha(expectedSha256) && sizeBytes > 0 && sizeBytes <= maximumBytes) ||
        Fail(error, QStringLiteral("Engineering asset requires a literal path, lowercase SHA and bounded nonzero size."));
}
QJsonObject EngineeringAssetLocator::toJson() const
{ return {{"path", path}, {"expected_sha256", expectedSha256}, {"size_bytes", QString::number(sizeBytes)}}; }
bool EngineeringAssetLocator::fromJson(const QJsonValue& v, EngineeringAssetLocator& out, QString* error)
{
    EngineeringAssetLocator c; QJsonObject o;
    if (!Object(v, o, {"path", "expected_sha256", "size_bytes"}, error) || !S(o, "path", c.path, error) ||
        !S(o, "expected_sha256", c.expectedSha256, error) || !U(o, "size_bytes", c.sizeBytes, error) ||
        !c.validate(EngineeringDraft::MaximumSnapshotBytes, error)) return false;
    out = std::move(c); return true;
}
bool StructuralModelProperties::validate(QString* error) const
{
    const auto good = [](const std::optional<double>& v, bool zero) { return !v || (std::isfinite(*v) && (zero ? *v >= 0 : *v > 0)); };
    return (good(massKg, false) && good(frictionCoefficient, true) && good(bearingLimitPa, false) &&
        good(tieDownCapacityN, true) && (!centreOfMassXyzM || Finite(*centreOfMassXyzM))) ||
        Fail(error, QStringLiteral("Declared structural properties require finite positive/nonnegative values or null."));
}
bool StructuralModelProperties::hasProperty(const QString& id) const
{
    if (id == "mass_kg") return massKg.has_value();
    if (id == "centre_of_mass_xyz_m") return centreOfMassXyzM.has_value();
    if (id == "friction_coefficient") return frictionCoefficient.has_value();
    if (id == "bearing_limit_pa") return bearingLimitPa.has_value();
    if (id == "tie_down_capacity_n") return tieDownCapacityN.has_value();
    return false;
}
QJsonObject StructuralModelProperties::toJson() const
{
    return {{"mass_kg", NullableJson(massKg)}, {"centre_of_mass_xyz_m", centreOfMassXyzM ? QJsonValue(Numbers(*centreOfMassXyzM)) : QJsonValue(QJsonValue::Null)},
        {"friction_coefficient", NullableJson(frictionCoefficient)}, {"bearing_limit_pa", NullableJson(bearingLimitPa)}, {"tie_down_capacity_n", NullableJson(tieDownCapacityN)}};
}
bool StructuralModelProperties::fromJson(const QJsonValue& v, StructuralModelProperties& out, QString* error)
{
    StructuralModelProperties c; QJsonObject o;
    if (!Object(v, o, {"mass_kg", "centre_of_mass_xyz_m", "friction_coefficient", "bearing_limit_pa", "tie_down_capacity_n"}, error) ||
        !Nullable(o.value("mass_kg"), c.massKg, error) || !Nullable(o.value("friction_coefficient"), c.frictionCoefficient, error) ||
        !Nullable(o.value("bearing_limit_pa"), c.bearingLimitPa, error) || !Nullable(o.value("tie_down_capacity_n"), c.tieDownCapacityN, error)) return false;
    if (!o.value("centre_of_mass_xyz_m").isNull()) { std::array<double, 3> xyz; if (!Vector(o.value("centre_of_mass_xyz_m"), xyz, error)) return false; c.centreOfMassXyzM = xyz; }
    if (!c.validate(error)) return false;
    out = std::move(c); return true;
}
QJsonObject StructuralModelPropertyBasis::toJson() const
{ return {{"property_id", propertyId}, {"reference_id", referenceId}, {"note", note}}; }
bool StructuralModelPropertyBasis::fromJson(const QJsonValue& v, StructuralModelPropertyBasis& out, QString* error)
{
    StructuralModelPropertyBasis c; QJsonObject o;
    if (!Object(v, o, {"property_id", "reference_id", "note"}, error) || !S(o, "property_id", c.propertyId, error) ||
        !S(o, "reference_id", c.referenceId, error) || !S(o, "note", c.note, error) ||
        !PropertyIds().contains(c.propertyId) || (!c.referenceId.isEmpty() && !Id(c.referenceId)) || !Text(c.note, 4096, false, true))
        return Fail(error, QStringLiteral("Structural property basis is invalid."));
    out = std::move(c); return true;
}
bool StructuralModelAsset::validate(QString* error) const
{
    if (!Id(modelId) || !Text(modelRevision, 64, false) || !Id(objectId) || !Sha(authoringGeometrySha256) ||
        !Text(horizontalCrs, 1024, false) || !Text(verticalDatum, 1024, false) || !properties.validate(error) ||
        !PolygonAdmission(objectId, horizontalCrs, verticalDatum, supportPolygonXyM, supportZM, error))
        return Fail(error, QStringLiteral("Structural model identity, frame, properties or support polygon is invalid."));
    if (propertyBasis.size() > 5) return Fail(error, QStringLiteral("Structural property basis exceeds its limit."));
    QSet<QString> ids;
    for (const auto& b : propertyBasis) {
        if (!PropertyIds().contains(b.propertyId) || ids.contains(b.propertyId) || (!b.referenceId.isEmpty() && !Id(b.referenceId)) || !Text(b.note, 4096, false, true))
            return Fail(error, QStringLiteral("Structural property basis is invalid or duplicated."));
        ids.insert(b.propertyId);
    }
    return static_cast<quint64>(QJsonDocument(toJson()).toJson(QJsonDocument::Compact).size()) <= MaximumBytes || Fail(error, QStringLiteral("Structural model exceeds 1 MiB."));
}
QJsonObject StructuralModelAsset::toJson() const
{
    return {{"format", "nsktsh-structural-model"}, {"schema_version", 1}, {"representation", "rigid_body_support_v1"},
        {"model_id", modelId}, {"model_revision", modelRevision}, {"object_id", objectId}, {"authoring_geometry_sha256", authoringGeometrySha256},
        {"horizontal_crs", horizontalCrs}, {"vertical_datum", verticalDatum}, {"support_polygon_xy_m", Polygon(supportPolygonXyM)},
        {"support_z_m", supportZM}, {"declared_properties", properties.toJson()}, {"property_basis", Objects(propertyBasis)}};
}
bool StructuralModelAsset::fromJson(const QJsonValue& v, StructuralModelAsset& out, QString* error)
{
    StructuralModelAsset c; QJsonObject o;
    if (!JsonShape(v, error) || !Object(v, o, {"format", "schema_version", "representation", "model_id", "model_revision", "object_id", "authoring_geometry_sha256", "horizontal_crs", "vertical_datum", "support_polygon_xy_m", "support_z_m", "declared_properties", "property_basis"}, error) ||
        !Version(o, error) || o.value("format") != QJsonValue("nsktsh-structural-model") || o.value("representation") != QJsonValue("rigid_body_support_v1") ||
        !S(o, "model_id", c.modelId, error) || !S(o, "model_revision", c.modelRevision, error) || !S(o, "object_id", c.objectId, error) ||
        !S(o, "authoring_geometry_sha256", c.authoringGeometrySha256, error) || !S(o, "horizontal_crs", c.horizontalCrs, error) || !S(o, "vertical_datum", c.verticalDatum, error) ||
        !ReadPolygon(o.value("support_polygon_xy_m"), c.supportPolygonXyM, error) || !D(o, "support_z_m", c.supportZM, error) ||
        !StructuralModelProperties::fromJson(o.value("declared_properties"), c.properties, error) || !Items(o.value("property_basis"), c.propertyBasis, 5, error) || !c.validate(error))
        return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Structural model schema is invalid."));
    out = std::move(c); return true;
}
bool StructuralModelAsset::fromJsonBytes(const QByteArray& bytes, StructuralModelAsset& out, QString* error)
{
    QJsonObject object;
    return JsonBytes(bytes, static_cast<qsizetype>(MaximumBytes), object, error) && fromJson(object, out, error);
}
bool StructuralModelAssetRef::validate(QString* error) const
{ return (Id(assetId) && Id(modelId) && Text(modelRevision, 64, false) && asset.validate(StructuralModelAsset::MaximumBytes, error)) || Fail(error, QStringLiteral("Structural model asset reference is invalid.")); }
QJsonObject StructuralModelAssetRef::toJson() const
{ return {{"asset_id", assetId}, {"model_id", modelId}, {"model_revision", modelRevision}, {"format", "nsktsh-structural-model"}, {"format_version", 1}, {"asset", asset.toJson()}}; }
bool StructuralModelAssetRef::fromJson(const QJsonValue& v, StructuralModelAssetRef& out, QString* error)
{
    StructuralModelAssetRef c; QJsonObject o;
    if (!Object(v, o, {"asset_id", "model_id", "model_revision", "format", "format_version", "asset"}, error) || o.value("format") != QJsonValue("nsktsh-structural-model") ||
        !o.value("format_version").isDouble() || o.value("format_version").toDouble() != 1 || !S(o, "asset_id", c.assetId, error) || !S(o, "model_id", c.modelId, error) ||
        !S(o, "model_revision", c.modelRevision, error) || !EngineeringAssetLocator::fromJson(o.value("asset"), c.asset, error) || !c.validate(error)) return Fail(error, QStringLiteral("Structural reference schema is invalid."));
    out = std::move(c); return true;
}

QByteArray engineeringGeometrySha256(const QString& id, const QString& crs, const QString& datum,
    const QVector<QPointF>& points, double base, double top, QString* error)
{
    if (!Id(id) || !Text(crs, 1024, false) || !Text(datum, 1024, false) || !std::isfinite(top) || top <= base ||
        !PolygonAdmission(id, crs, datum, points, base, error)) { Fail(error, QStringLiteral("Geometry binding requires admitted world geometry.")); return {}; }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto canonical=PreparedBuildingGeometry::canonicalObjectFootprint(points,error);if(canonical.isEmpty())return{};
    HashText(hash, QStringLiteral("nsktsh-engineering-object-geometry-v2")); HashText(hash, id); HashText(hash, crs); HashText(hash, datum);
    HashU64(hash, static_cast<quint64>(canonical.size()));
    for (const auto& p : canonical) { HashDouble(hash, p.x()); HashDouble(hash, p.y()); }
    HashDouble(hash, base); HashDouble(hash, top); return hash.result().toHex();
}
QByteArray engineeringGeometrySha256(const BuildingModel& building, QString* error)
{
    if (!building.validate(error)) return {};
    return engineeringGeometrySha256(building.id, building.horizontalCrs, building.verticalDatum, building.footprint, building.baseElevation, building.baseElevation + building.height, error);
}
QByteArray engineeringTimeGridSha256(const QList<quint64>& steps, const QList<double>& times, QString* error)
{
    if (steps.size() != times.size() || steps.isEmpty() || static_cast<quint64>(times.size()) > BuildingLoadSeries::MaximumSamples) { Fail(error, QStringLiteral("Recorded time-grid dimension/budget mismatch.")); return {}; }
    QCryptographicHash hash(QCryptographicHash::Sha256); HashText(hash, QStringLiteral("nsktsh-engineering-time-grid-v1")); HashU64(hash, static_cast<quint64>(times.size()));
    for (qsizetype i = 0; i < times.size(); ++i) {
        if (!std::isfinite(times[i]) || times[i] < 0 || (i && (times[i] <= times[i - 1] || steps[i] <= steps[i - 1]))) { Fail(error, QStringLiteral("Recorded times/steps must strictly increase without interpolation.")); return {}; }
        HashU64(hash, steps[i]); HashDouble(hash, times[i]);
    }
    return hash.result().toHex();
}
bool StructuralModelAssetRef::validateAgainst(const StructuralModelAsset& model, const BuildingModel& building,
    const QString& actualSha256, quint64 actualBytes, QString* error) const
{
    if (!validate(error) || !model.validate(error)) return false;
    const auto geometry = engineeringGeometrySha256(building, error);
    return (!geometry.isEmpty() && Sha(actualSha256) && actualSha256 == asset.expectedSha256 && actualBytes == asset.sizeBytes && modelId == model.modelId && modelRevision == model.modelRevision &&
        model.objectId == building.id && model.horizontalCrs == building.horizontalCrs && model.verticalDatum == building.verticalDatum && model.authoringGeometrySha256 == QString::fromLatin1(geometry)) ||
        Fail(error, QStringLiteral("Structural model content/revision/object/geometry/frame binding mismatch."));
}

bool EngineeringRecordedLoadSource::validate(QString* error) const
{
    const bool hashes = Sha(runManifestSha256) && Sha(geometrySha256) && Sha(rootBindingSha256) && Sha(geometryArtifactSha256) &&
        Sha(loadsArtifactSha256) && Sha(authoringGeometrySha256) && Sha(timeGridSha256);
    const bool schedule = sampleCount > 0 && sampleCount <= BuildingLoadSeries::MaximumSamples &&
        std::isfinite(firstTimeS) && std::isfinite(lastTimeS) && firstTimeS >= 0 &&
        ((sampleCount == 1 && firstTimeS == lastTimeS && firstCompletedStep == lastCompletedStep) ||
         (sampleCount > 1 && firstTimeS < lastTimeS && firstCompletedStep < lastCompletedStep &&
          lastCompletedStep - firstCompletedStep >= sampleCount - 1));
    return (Text(runId, 256, false) && Text(datasetId, 256, false) && Id(objectId) && hashes && schedule &&
        Text(horizontalCrs, 1024, false) && Text(verticalDatum, 1024, false) && Finite(referenceXyzM)) ||
        Fail(error, QStringLiteral("Recorded load identity, frame or exact-time metadata is invalid."));
}
QJsonObject EngineeringRecordedLoadSource::toJson() const
{
    QJsonObject o{{"run_id", runId}, {"run_manifest_sha256", runManifestSha256}, {"dataset_id", datasetId}, {"object_id", objectId},
        {"geometry_sha256", geometrySha256}, {"root_binding_sha256", rootBindingSha256}, {"geometry_artifact_sha256", geometryArtifactSha256},
        {"loads_artifact_sha256", loadsArtifactSha256}, {"authoring_geometry_sha256", authoringGeometrySha256},
        {"load_method_id", "hydrostatic_exterior_pressure_v1"}, {"horizontal_crs", horizontalCrs}, {"vertical_datum", verticalDatum},
        {"reference_xyz_m", Numbers(referenceXyzM)}, {"time_grid_sha256", timeGridSha256}, {"time_units", "s"},
        {"time_policy", "exact_recorded_samples_no_interpolation"}, {"sample_count", QString::number(sampleCount)},
        {"first_completed_step", QString::number(firstCompletedStep)}, {"last_completed_step", QString::number(lastCompletedStep)},
        {"first_time_s", firstTimeS}, {"last_time_s", lastTimeS}};
    AddConventions(o); return o;
}
bool EngineeringRecordedLoadSource::fromJson(const QJsonValue& value, EngineeringRecordedLoadSource& out, QString* error)
{
    EngineeringRecordedLoadSource c; QJsonObject o;
    if (!Object(value, o, {"run_id", "run_manifest_sha256", "dataset_id", "object_id", "geometry_sha256", "root_binding_sha256", "geometry_artifact_sha256", "loads_artifact_sha256", "authoring_geometry_sha256", "load_method_id", "horizontal_crs", "vertical_datum", "reference_xyz_m", "time_grid_sha256", "time_units", "time_policy", "sample_count", "first_completed_step", "last_completed_step", "first_time_s", "last_time_s", "force_units", "moment_units", "coordinate_system", "action", "moment_reference", "component_order"}, error) ||
        !Conventions(o, error) || o.value("load_method_id") != QJsonValue("hydrostatic_exterior_pressure_v1") || o.value("time_units") != QJsonValue("s") ||
        o.value("time_policy") != QJsonValue("exact_recorded_samples_no_interpolation") ||
        !S(o, "run_id", c.runId, error) || !S(o, "run_manifest_sha256", c.runManifestSha256, error) || !S(o, "dataset_id", c.datasetId, error) ||
        !S(o, "object_id", c.objectId, error) || !S(o, "geometry_sha256", c.geometrySha256, error) || !S(o, "root_binding_sha256", c.rootBindingSha256, error) ||
        !S(o, "geometry_artifact_sha256", c.geometryArtifactSha256, error) || !S(o, "loads_artifact_sha256", c.loadsArtifactSha256, error) ||
        !S(o, "authoring_geometry_sha256", c.authoringGeometrySha256, error) || !S(o, "horizontal_crs", c.horizontalCrs, error) ||
        !S(o, "vertical_datum", c.verticalDatum, error) || !S(o, "time_grid_sha256", c.timeGridSha256, error) ||
        !Vector(o.value("reference_xyz_m"), c.referenceXyzM, error) || !U(o, "sample_count", c.sampleCount, error) ||
        !U(o, "first_completed_step", c.firstCompletedStep, error) || !U(o, "last_completed_step", c.lastCompletedStep, error) ||
        !D(o, "first_time_s", c.firstTimeS, error) || !D(o, "last_time_s", c.lastTimeS, error) || !c.validate(error))
        return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Recorded source schema/conventions invalid."));
    out = std::move(c); return true;
}
bool EngineeringRecordedLoadSource::fromSeries(const BuildingLoadSeries& series, const QString& object,
    const QString& geometryArtifact, const QString& loadsArtifact, EngineeringRecordedLoadSource& out, QString* error)
{
    if (!series.isLoaded() || !series.objectIds().contains(object) || !Sha(geometryArtifact) || !Sha(loadsArtifact))
        return Fail(error, QStringLiteral("An admitted load series/object and exact artifact digests are required."));
    EngineeringRecordedLoadSource c;
    c.runId = series.runId(); c.runManifestSha256 = series.manifestSha256(); c.datasetId = series.datasetId(); c.objectId = object;
    c.horizontalCrs = series.horizontalCrs(); c.verticalDatum = series.verticalDatum();
    const auto metadata = series.objectMetadata(object); QVector<QPointF> footprint;
    const auto raw = metadata.value("footprint_xy");
    if (!raw.isArray() || raw.toArray().size() < 6 || raw.toArray().size() % 2 != 0 || raw.toArray().size() / 2 > BuildingModel::MaximumVertices)
        return Fail(error, QStringLiteral("Recorded object footprint metadata is unavailable."));
    const auto points = raw.toArray();
    for (qsizetype i = 0; i < points.size(); i += 2) {
        if (!points[i].isDouble() || !points[i + 1].isDouble()) return Fail(error, QStringLiteral("Recorded geometry values must be numeric."));
        footprint.append(QPointF(points[i].toDouble(), points[i + 1].toDouble()));
    }
    double base = 0, top = 0;
    if (!D(metadata, "base_elevation", base, error) || !D(metadata, "top_elevation", top, error) ||
        !D(metadata, "reference_x", c.referenceXyzM[0], error) || !D(metadata, "reference_y", c.referenceXyzM[1], error) || !D(metadata, "reference_z", c.referenceXyzM[2], error)) return false;
    c.authoringGeometrySha256 = QString::fromLatin1(engineeringGeometrySha256(object, c.horizontalCrs, c.verticalDatum, footprint, base, top, error));
    c.geometrySha256 = metadata.value("geometry_sha256").toString(); c.rootBindingSha256 = metadata.value("root_binding_sha256").toString();
    c.geometryArtifactSha256 = geometryArtifact; c.loadsArtifactSha256 = loadsArtifact;
    const auto& times = series.timeSeconds(); const auto& steps = series.completedSteps();
    c.timeGridSha256 = QString::fromLatin1(engineeringTimeGridSha256(steps, times, error));
    if (c.timeGridSha256.isEmpty()) return false;
    c.sampleCount = static_cast<quint64>(times.size()); c.firstTimeS = times.first(); c.lastTimeS = times.last();
    c.firstCompletedStep = steps.first(); c.lastCompletedStep = steps.last();
    for (const auto component : {BuildingLoadComponent::ForceX, BuildingLoadComponent::ForceY, BuildingLoadComponent::ForceZ,
            BuildingLoadComponent::MomentX, BuildingLoadComponent::MomentY, BuildingLoadComponent::MomentZ}) {
        const auto values = series.values(object, component);
        if (values.size() != times.size()) return Fail(error, QStringLiteral("Recorded load component has a different sample count."));
        for (const auto v : values) if (!std::isfinite(v)) return Fail(error, QStringLiteral("Recorded loads must be finite."));
    }
    if (series.forceUnits() != "N" || series.momentUnits() != "N*m" || series.timeUnits() != "s" || series.method() != "hydrostatic_exterior_pressure_v1")
        return Fail(error, QStringLiteral("The admitted load method or units are unsupported by authoring schema1."));
    if (!c.validate(error)) return false;
    out = std::move(c); return true;
}
bool EngineeringRecordedLoadSource::matchesSeries(const BuildingLoadSeries& series, const QString& geometryArtifact, const QString& loadsArtifact, QString* error) const
{
    if (!validate(error)) return false;
    EngineeringRecordedLoadSource admitted;
    if (!fromSeries(series, objectId, geometryArtifact, loadsArtifact, admitted, error)) return false;
    return toJson() == admitted.toJson() || Fail(error, QStringLiteral("Recorded run/object/geometry/load/time/frame identity changed."));
}

bool EngineeringStaticResultant::validate(QString* error) const
{ return (Text(horizontalCrs, 1024, false) && Text(verticalDatum, 1024, false) && Finite(referenceXyzM) && Finite(values)) || Fail(error, QStringLiteral("Static resultant requires an explicit finite whole vector/reference and frame.")); }
QJsonObject EngineeringStaticResultant::toJson() const
{
    QJsonObject o{{"horizontal_crs", horizontalCrs}, {"vertical_datum", verticalDatum}, {"reference_xyz_m", Numbers(referenceXyzM)}, {"values", Numbers(values)}};
    AddConventions(o, QStringLiteral("declared_action_on_building")); return o;
}
bool EngineeringStaticResultant::fromJson(const QJsonValue& value, EngineeringStaticResultant& out, QString* error)
{
    EngineeringStaticResultant c; QJsonObject o;
    if (!Object(value, o, {"horizontal_crs", "vertical_datum", "reference_xyz_m", "values", "force_units", "moment_units", "coordinate_system", "action", "moment_reference", "component_order"}, error) ||
        !Conventions(o, error, QStringLiteral("declared_action_on_building")) || !S(o, "horizontal_crs", c.horizontalCrs, error) || !S(o, "vertical_datum", c.verticalDatum, error) ||
        !Vector(o.value("reference_xyz_m"), c.referenceXyzM, error) || !Vector(o.value("values"), c.values, error) || !c.validate(error)) return false;
    out = std::move(c); return true;
}
bool EngineeringCaseBinding::validate(QString* error) const
{
    if (!Id(id) || !Id(rfCaseId) || !Id(actionId) || !Text(basis, 4096, false, true)) return Fail(error, QStringLiteral("Case binding identity/basis invalid."));
    if (kind == "recorded_object_loads") return (loadSnapshot && recorded && !staticResultant && loadSnapshot->validate(EngineeringDraft::MaximumSnapshotBytes, error) && recorded->validate(error)) || Fail(error, QStringLiteral("Recorded case requires only snapshot and source."));
    if (kind == "declared_static_resultant") return (staticResultant && !loadSnapshot && !recorded && staticResultant->validate(error)) || Fail(error, QStringLiteral("Static case requires only an explicit static resultant."));
    return Fail(error, QStringLiteral("Unsupported engineering case kind."));
}
QJsonObject EngineeringCaseBinding::toJson() const
{
    QJsonObject o{{"id", id}, {"rf_case_id", rfCaseId}, {"kind", kind}, {"action_id", actionId}, {"basis", basis}};
    if (loadSnapshot) o.insert("load_snapshot", loadSnapshot->toJson());
    if (recorded) o.insert("source", recorded->toJson());
    if (staticResultant) o.insert("static_resultant", staticResultant->toJson());
    return o;
}
bool EngineeringCaseBinding::fromJson(const QJsonValue& value, EngineeringCaseBinding& out, QString* error)
{
    EngineeringCaseBinding c; QJsonObject o;
    if (!Object(value, o, {"id", "rf_case_id", "kind", "action_id", "basis"}, error, {"load_snapshot", "source", "static_resultant"}) ||
        !S(o, "id", c.id, error) || !S(o, "rf_case_id", c.rfCaseId, error) || !S(o, "kind", c.kind, error) || !S(o, "action_id", c.actionId, error) || !S(o, "basis", c.basis, error)) return false;
    if (o.contains("load_snapshot")) { EngineeringAssetLocator item; if (!EngineeringAssetLocator::fromJson(o.value("load_snapshot"), item, error)) return false; c.loadSnapshot = item; }
    if (o.contains("source")) { EngineeringRecordedLoadSource item; if (!EngineeringRecordedLoadSource::fromJson(o.value("source"), item, error)) return false; c.recorded = item; }
    if (o.contains("static_resultant")) { EngineeringStaticResultant item; if (!EngineeringStaticResultant::fromJson(o.value("static_resultant"), item, error)) return false; c.staticResultant = item; }
    if (!c.validate(error)) return false;
    out = std::move(c); return true;
}
bool EngineeringCombinationTerm::validate(QString* error) const
{
    return (Id(caseBindingId) && std::isfinite(coefficient) && Text(purpose, 1024, false, true) &&
        (basisReferenceId.isEmpty() || Id(basisReferenceId)) && StringList(clauses, 64, false) && (!basisReferenceId.isEmpty() || clauses.isEmpty())) ||
        Fail(error, QStringLiteral("Combination terms require an explicit finite coefficient/purpose and reference-bound clauses."));
}
QJsonObject EngineeringCombinationTerm::toJson() const
{ return {{"case_binding_id", caseBindingId}, {"coefficient", coefficient}, {"purpose", purpose}, {"basis_reference_id", basisReferenceId}, {"clauses", Strings(clauses)}}; }
bool EngineeringCombinationTerm::fromJson(const QJsonValue& value, EngineeringCombinationTerm& out, QString* error)
{
    EngineeringCombinationTerm c; QJsonObject o;
    if (!Object(value, o, {"case_binding_id", "coefficient", "purpose", "basis_reference_id", "clauses"}, error) || !S(o, "case_binding_id", c.caseBindingId, error) ||
        !D(o, "coefficient", c.coefficient, error) || !S(o, "purpose", c.purpose, error) || !S(o, "basis_reference_id", c.basisReferenceId, error) ||
        !List(o.value("clauses"), c.clauses, 64, error) || !c.validate(error)) return false;
    out = std::move(c); return true;
}
bool EngineeringCombination::validate(QString* error) const
{
    if (!Id(id) || !Text(name, 256, false) || terms.isEmpty() || terms.size() > 16) return Fail(error, QStringLiteral("Combination identity/term bound invalid."));
    QSet<QString> ids;
    for (const auto& term : terms) {
        if (!term.validate(error)) return false;
        if (ids.contains(term.caseBindingId)) return Fail(error, QStringLiteral("A combination repeats the same case binding."));
        ids.insert(term.caseBindingId);
    }
    return true;
}
QJsonObject EngineeringCombination::toJson() const
{ return {{"id", id}, {"name", name}, {"evaluation", "one_recorded_history_plus_static_terms_v1"}, {"action_policy", "supplied_terms_only"}, {"terms", Objects(terms)}}; }
bool EngineeringCombination::fromJson(const QJsonValue& value, EngineeringCombination& out, QString* error)
{
    EngineeringCombination c; QJsonObject o;
    if (!Object(value, o, {"id", "name", "evaluation", "action_policy", "terms"}, error) ||
        o.value("evaluation") != QJsonValue("one_recorded_history_plus_static_terms_v1") || o.value("action_policy") != QJsonValue("supplied_terms_only") ||
        !S(o, "id", c.id, error) || !S(o, "name", c.name, error) || !Items(o.value("terms"), c.terms, 16, error) || !c.validate(error))
        return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Combination policy is unsupported."));
    out = std::move(c); return true;
}
bool EngineeringRequestedCheck::validate(QString* error) const
{
    if (!Id(checkId) || !Id(methodId) || !Text(methodVersion, 64, false) || !StringList(combinationIds, 16, true) || combinationIds.isEmpty() ||
        !StringList(clauses, 64, false) || !StringList(requiredPropertyIds, 5, true) || (!referenceId.isEmpty() && !Id(referenceId)) ||
        !QStringList{"normative_reference", "declared_engineering_criterion", "artificial_contract_test"}.contains(basisKind) ||
        !QStringList{"applicable", "needs_review", "not_applicable"}.contains(applicability) || !Text(justification, 4096, true, true))
        return Fail(error, QStringLiteral("Requested check identity/policy/bounds invalid."));
    for (const auto& property : requiredPropertyIds) if (!PropertyIds().contains(property)) return Fail(error, QStringLiteral("Unsupported required structural property."));
    if (basisKind == "normative_reference" && (referenceId.isEmpty() || clauses.isEmpty())) return Fail(error, QStringLiteral("Normative check needs an explicit captured reference/clause."));
    if (referenceId.isEmpty() && !clauses.isEmpty()) return Fail(error, QStringLiteral("Check clauses need a reference."));
    if (basisKind == "artificial_contract_test" && (!referenceId.isEmpty() || !clauses.isEmpty())) return Fail(error, QStringLiteral("Artificial fixtures must not claim normative basis."));
    if ((basisKind != "normative_reference" || applicability == "not_applicable") && justification.trimmed().isEmpty()) return Fail(error, QStringLiteral("Declared/excluded checks need an explicit justification."));
    return true;
}
QStringList EngineeringRequestedCheck::missingProperties(const StructuralModelProperties& properties) const
{ QStringList result; for (const auto& id : requiredPropertyIds) if (!properties.hasProperty(id)) result.append(id); return result; }
QJsonObject EngineeringRequestedCheck::toJson() const
{
    return {{"check_id", checkId}, {"combination_ids", Strings(combinationIds)}, {"method_id", methodId}, {"method_version", methodVersion},
        {"basis_kind", basisKind}, {"reference_id", referenceId}, {"clauses", Strings(clauses)}, {"applicability", applicability},
        {"justification", justification}, {"required_property_ids", Strings(requiredPropertyIds)}};
}
bool EngineeringRequestedCheck::fromJson(const QJsonValue& value, EngineeringRequestedCheck& out, QString* error)
{
    EngineeringRequestedCheck c; QJsonObject o;
    if (!Object(value, o, {"check_id", "combination_ids", "method_id", "method_version", "basis_kind", "reference_id", "clauses", "applicability", "justification", "required_property_ids"}, error) ||
        !S(o, "check_id", c.checkId, error) || !List(o.value("combination_ids"), c.combinationIds, 16, error) || !S(o, "method_id", c.methodId, error) ||
        !S(o, "method_version", c.methodVersion, error) || !S(o, "basis_kind", c.basisKind, error) || !S(o, "reference_id", c.referenceId, error) ||
        !List(o.value("clauses"), c.clauses, 64, error) || !S(o, "applicability", c.applicability, error) || !S(o, "justification", c.justification, error) ||
        !List(o.value("required_property_ids"), c.requiredPropertyIds, 5, error) || !c.validate(error)) return false;
    out = std::move(c); return true;
}

bool StructuralModelAsset::validateBasis(const RfDesignProfile& profile, QString* error) const
{
    if (!validate(error) || !profile.validate(error)) return false;
    for (const auto& basis : propertyBasis)
        if (!Reference(basis.referenceId, {}, profile, error)) return false;
    return true;
}

bool EngineeringObjectPlan::validate(QString* error) const
{
    if (!Id(objectId) || !Id(modelAssetId) || caseBindings.size() > 16 || combinations.size() > 16 || requestedChecks.size() > 512)
        return Fail(error, QStringLiteral("Engineering plan identity or authoring bounds invalid."));
    // Empty arrays are a valid unfinished authoring plan, never a ready request.
    QMap<QString, const EngineeringCaseBinding*> cases;
    quint64 scalarValues = 0;
    for (const auto& binding : caseBindings) {
        if (!binding.validate(error)) return false;
        if (cases.contains(binding.id)) return Fail(error, QStringLiteral("Case binding IDs must be unique inside an object plan."));
        cases.insert(binding.id, &binding);
        if (binding.recorded) {
            if (binding.recorded->objectId != objectId) return Fail(error, QStringLiteral("Recorded loads belong to another object."));
            if (binding.recorded->sampleCount > (BuildingLoadSeries::MaximumLoadValues - scalarValues) / 6)
                return Fail(error, QStringLiteral("Selected case schedules exceed 4000000 scalar load values."));
            scalarValues += binding.recorded->sampleCount * 6;
        }
    }
    QSet<QString> combinationIds;
    for (const auto& combination : combinations) {
        if (!combination.validate(error)) return false;
        if (combinationIds.contains(combination.id)) return Fail(error, QStringLiteral("Combination IDs must be unique."));
        combinationIds.insert(combination.id);
        const EngineeringRecordedLoadSource* recorded = nullptr;
        QSet<QString> actions;
        for (const auto& term : combination.terms) {
            const auto item = cases.constFind(term.caseBindingId);
            if (item == cases.constEnd()) return Fail(error, QStringLiteral("Combination references a missing case binding."));
            const auto* source = item.value();
            if (actions.contains(source->actionId)) return Fail(error, QStringLiteral("The same declared action is included twice."));
            actions.insert(source->actionId);
            if (source->recorded) {
                if (recorded) return Fail(error, QStringLiteral("Version1 never mixes two recorded histories/time grids."));
                recorded = &*source->recorded;
            }
        }
        if (!recorded) return Fail(error, QStringLiteral("Version1 combination requires exactly one recorded history."));
        for (const auto& term : combination.terms) {
            const auto* source = cases.value(term.caseBindingId);
            if (source->staticResultant && (source->staticResultant->horizontalCrs != recorded->horizontalCrs ||
                source->staticResultant->verticalDatum != recorded->verticalDatum || source->staticResultant->referenceXyzM != recorded->referenceXyzM))
                return Fail(error, QStringLiteral("Static/recorded CRS, datum or reference point differ; no implicit transform is allowed."));
        }
    }
    QSet<QString> checks; QMap<QString, qsizetype> counts; qsizetype rows = 0;
    for (const auto& check : requestedChecks) {
        if (!check.validate(error)) return false;
        if (checks.contains(check.checkId)) return Fail(error, QStringLiteral("Requested check IDs must be unique."));
        checks.insert(check.checkId);
        for (const auto& id : check.combinationIds) {
            if (!combinationIds.contains(id)) return Fail(error, QStringLiteral("A requested check references a missing combination."));
            if (++counts[id] > 32 || ++rows > 512) return Fail(error, QStringLiteral("Expected check matrix exceeds 32 checks/combination or 512 rows."));
        }
    }
    return true;
}
QJsonObject EngineeringObjectPlan::toJson() const
{
    return {{"object_id", objectId}, {"model_asset_id", modelAssetId}, {"case_bindings", Objects(caseBindings)},
        {"combinations", Objects(combinations)}, {"requested_checks", Objects(requestedChecks)}};
}
bool EngineeringObjectPlan::fromJson(const QJsonValue& value, EngineeringObjectPlan& out, QString* error)
{
    EngineeringObjectPlan c; QJsonObject o;
    if (!Object(value, o, {"object_id", "model_asset_id", "case_bindings", "combinations", "requested_checks"}, error) ||
        !S(o, "object_id", c.objectId, error) || !S(o, "model_asset_id", c.modelAssetId, error) || !Items(o.value("case_bindings"), c.caseBindings, 16, error) ||
        !Items(o.value("combinations"), c.combinations, 16, error) || !Items(o.value("requested_checks"), c.requestedChecks, 512, error) || !c.validate(error)) return false;
    out = std::move(c); return true;
}
bool EngineeringDraft::validate(QString* error) const
{
    if (error) error->clear();
    if(!DraftJsonBudget(*this,error))return false;
    if (models.size() > 1024 || plans.size() > 1024) return Fail(error, QStringLiteral("Engineering draft exceeds 1024 model/plan entries."));
    QSet<QString> assets, revisions, objects;
    for (const auto& model : models) {
        if (!model.validate(error)) return false;
        // modelId is an ASCII ID and revision cannot contain controls, so this
        // separator cannot collide with either component.
        const QString key = model.modelId + QChar(0x1f) + model.modelRevision;
        if (assets.contains(model.assetId) || revisions.contains(key)) return Fail(error, QStringLiteral("Engineering asset ID or model revision is duplicated."));
        assets.insert(model.assetId); revisions.insert(key);
    }
    QMap<QString, QString> assetOwners;
    for (const auto& plan : plans) {
        if (!plan.validate(error)) return false;
        if (objects.contains(plan.objectId)) return Fail(error, QStringLiteral("An object has more than one engineering plan."));
        objects.insert(plan.objectId);
        if (!assets.contains(plan.modelAssetId)) return Fail(error, QStringLiteral("Engineering plan refers to a missing structural asset."));
        if (assetOwners.contains(plan.modelAssetId) && assetOwners.value(plan.modelAssetId) != plan.objectId)
            return Fail(error, QStringLiteral("A version1 structural asset cannot bind two object identities."));
        assetOwners.insert(plan.modelAssetId, plan.objectId);
    }
    return true; // Exact aggregate budget was admitted before any whole writer.
}
bool EngineeringDraft::crossValidate(const QVector<BuildingModel>& buildings, const RfDesignProfile& profile, QString* error) const
{
    if (!validate(error) || !profile.validate(error)) return false;
    if (buildings.size() > 1024) return Fail(error, QStringLiteral("Building catalogue exceeds its bound."));
    QMap<QString, const BuildingModel*> catalogue;
    for (const auto& building : buildings) {
        if (!building.validate(error) || catalogue.contains(building.id)) return Fail(error, QStringLiteral("Building catalogue is invalid or duplicated."));
        catalogue.insert(building.id, &building);
    }
    QSet<QString> rfCases;
    for (const auto& item : profile.cases) rfCases.insert(item.id);
    for (const auto& plan : plans) {
        const auto entry = catalogue.constFind(plan.objectId);
        if (entry == catalogue.constEnd()) return Fail(error, QStringLiteral("Engineering plan refers to a missing building."));
        const auto* building = entry.value();
        const auto geometry = engineeringGeometrySha256(*building, error);
        if (geometry.isEmpty()) return false;
        for (const auto& binding : plan.caseBindings) {
            if (!rfCases.contains(binding.rfCaseId)) return Fail(error, QStringLiteral("Engineering load case refers to a missing RF design case."));
            if (binding.recorded && (binding.recorded->authoringGeometrySha256 != QString::fromLatin1(geometry) ||
                binding.recorded->horizontalCrs != building->horizontalCrs || binding.recorded->verticalDatum != building->verticalDatum))
                return Fail(error, QStringLiteral("Recorded geometry/frame does not match the building; rebind explicitly."));
            if (binding.staticResultant && (binding.staticResultant->horizontalCrs != building->horizontalCrs || binding.staticResultant->verticalDatum != building->verticalDatum))
                return Fail(error, QStringLiteral("Static action frame does not match the building."));
        }
        for (const auto& combination : plan.combinations)
            for (const auto& term : combination.terms)
                if (!Reference(term.basisReferenceId, term.clauses, profile, error)) return false;
        for (const auto& check : plan.requestedChecks)
            if (!Reference(check.referenceId, check.clauses, profile, error)) return false;
    }
    return true;
}
QJsonObject EngineeringDraft::toJson() const
{ if(!DraftJsonBudget(*this,nullptr))return{};return {{"schema_version", 1}, {"models", Objects(models)}, {"plans", Objects(plans)}}; }
bool EngineeringDraft::fromJson(const QJsonValue& value, EngineeringDraft& out, QString* error)
{
    if (!JsonShape(value, error)) return false;
    EngineeringDraft c; QJsonObject o;
    if (!Object(value, o, {"schema_version", "models", "plans"}, error) || !Version(o, error) ||
        !Items(o.value("models"), c.models, 1024, error) || !Items(o.value("plans"), c.plans, 1024, error) || !c.validate(error)) return false;
    out = std::move(c); return true;
}
bool EngineeringDraft::fromJsonBytes(const QByteArray& bytes, EngineeringDraft& out, QString* error)
{
    QJsonObject object;
    return JsonBytes(bytes, MaximumDocumentBytes, object, error) && fromJson(object, out, error);
}
bool EngineeringDraft::readOptionalField(const QJsonObject& root, std::optional<EngineeringDraft>& output, QString* error)
{
    if (!root.contains("engineering")) { output.reset(); return true; }
    EngineeringDraft candidate;
    if (!fromJson(root.value("engineering"), candidate, error)) return false;
    output = std::move(candidate); return true;
}
void EngineeringDraft::writeOptionalField(QJsonObject& root, const std::optional<EngineeringDraft>& draft)
{ if (draft) root.insert("engineering", draft->toJson()); else root.remove("engineering"); }
QByteArray EngineeringDraft::metadataFingerprint() const
{
    if (!validate()) return {};
    return QCryptographicHash::hash(QJsonDocument(toJson()).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex();
}
QByteArray EngineeringDraft::contentFingerprint() const
{
    const auto identity=contentIdentityJson();if(identity.isEmpty())return{};
    return QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
QJsonObject EngineeringDraft::contentIdentityJson() const
{
    if(!validate())return{};auto identity=toJson();
    // Normalize only known locator strings in a bounded admitted clone. Empty
    // strings shrink it; no synthetic locator is re-admitted under4MiB rules.
    auto assets=identity.value("models").toArray();
    for(qsizetype i=0;i<assets.size();++i){auto model=assets[i].toObject();auto asset=model.value("asset").toObject();asset.insert("path",QString());model.insert("asset",asset);assets[i]=model;}identity.insert("models",assets);
    auto objects=identity.value("plans").toArray();
    for(qsizetype i=0;i<objects.size();++i){auto plan=objects[i].toObject();auto cases=plan.value("case_bindings").toArray();for(qsizetype k=0;k<cases.size();++k){auto binding=cases[k].toObject();if(binding.value("kind")==QJsonValue("recorded_object_loads")){auto asset=binding.value("load_snapshot").toObject();asset.insert("path",QString());binding.insert("load_snapshot",asset);cases[k]=binding;}}plan.insert("case_bindings",cases);objects[i]=plan;}identity.insert("plans",objects);
    return identity;
}
bool EngineeringDraft::visitAssetReferences(const std::function<bool(QString&, EngineeringAssetRole,
    const QString&, quint64)>& visit, QString* error)
{
    if (!visit || !validate(error)) return false;
    auto candidate = *this;
    for (auto& model : candidate.models)
        if (!visit(model.asset.path, EngineeringAssetRole::StructuralModelInput,
                model.asset.expectedSha256, model.asset.sizeBytes))
            return Fail(error, QStringLiteral("Structural reference visitor refused; draft unchanged."));
    for (auto& plan : candidate.plans) for (auto& binding : plan.caseBindings)
        if (binding.kind == "recorded_object_loads" && binding.loadSnapshot &&
            !visit(binding.loadSnapshot->path, EngineeringAssetRole::RecordedLoadSnapshotInput,
                binding.loadSnapshot->expectedSha256, binding.loadSnapshot->sizeBytes))
            return Fail(error, QStringLiteral("Load reference visitor refused; draft unchanged."));
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate); return true;
}
bool EngineeringDraft::visitAssetLocators(const std::function<bool(QString&, EngineeringAssetRole)>& visit, QString* error)
{
    if (!visit) return Fail(error, QStringLiteral("An engineering locator visitor is required."));
    return visitAssetReferences([&](QString& path, EngineeringAssetRole role, const QString&, quint64) {
        return visit(path, role);
    }, error);
}
