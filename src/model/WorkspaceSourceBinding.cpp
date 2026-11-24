#include "WorkspaceSourceBinding.h"
#include "WorkspaceScenarioJson_p.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <cmath>
#include <utility>

using namespace WorkspaceScenarioJson;

QString WorkspaceSourceBinding::quantityId() const
{
    switch (quantity) {
    case WorkspaceInputQuantity::BedElevation: return QStringLiteral("bed_elevation");
    case WorkspaceInputQuantity::ManningCoefficient: return QStringLiteral("manning_coefficient");
    case WorkspaceInputQuantity::ImpermeableFaceMask: return QStringLiteral("impermeable_face_mask");
    case WorkspaceInputQuantity::FluidPlanAreaPorosity: return QStringLiteral("fluid_plan_area_porosity");
    }
    return {};
}

QString WorkspaceSourceBinding::units() const
{
    switch (quantity) {
    case WorkspaceInputQuantity::BedElevation: return QStringLiteral("m");
    case WorkspaceInputQuantity::ManningCoefficient: return QStringLiteral("s_per_m_one_third");
    case WorkspaceInputQuantity::ImpermeableFaceMask: return QStringLiteral("bitmask_nesw");
    case WorkspaceInputQuantity::FluidPlanAreaPorosity: return QStringLiteral("dimensionless");
    }
    return {};
}

QString WorkspaceSourceBinding::kindId() const
{
    return quantity == WorkspaceInputQuantity::BedElevation
        ? QStringLiteral("terrain_elevation_v1") : QStringLiteral("opaque_typed_raster_asset_v1");
}

bool WorkspaceSourceBinding::acceptsRole(const QString& role) const
{
    if (role == QStringLiteral("topobathymetry")) return quantity == WorkspaceInputQuantity::BedElevation;
    if (role == QStringLiteral("roughness")) return quantity == WorkspaceInputQuantity::ManningCoefficient;
    if (role == QStringLiteral("structures"))
        return quantity == WorkspaceInputQuantity::ImpermeableFaceMask ||
               quantity == WorkspaceInputQuantity::FluidPlanAreaPorosity;
    return false;
}

bool WorkspaceSourceBinding::validate(QString* error) const
{
    if (error) error->clear();
    if (quantityId().isEmpty() || !Digest(sourceSha256) || encodedBytes == 0)
        return Fail(error, QStringLiteral("Source binding requires a known quantity, original lowercase SHA-256 and positive encoded size."));
    static const QRegularExpression formatId(QStringLiteral("\\A[a-z0-9][a-z0-9._+-]{0,63}\\z"));
    if (!formatId.match(format).hasMatch())
        return Fail(error, QStringLiteral("Source binding format must be a bounded stable identifier."));
    if (quantity == WorkspaceInputQuantity::BedElevation) {
        if (!terrain || encodedBytes > RasterSourceLimits{}.maximumFileBytes)
            return Fail(error, QStringLiteral("Terrain binding requires original metadata within the existing source admission bound."));
        const auto& metadata = terrain->metadata;
        if (metadata.rows <= 0 || metadata.columns <= 0 ||
            static_cast<quint64>(metadata.rows) > RasterSourceLimits{}.maximumSourceCells / static_cast<quint64>(metadata.columns) ||
            metadata.sourceSha256 != sourceSha256 || metadata.format != format ||
            !Text(terrain->horizontalCrs, 4096) || !Text(terrain->verticalDatum, 4096) ||
            !RasterSource::validateNormalizationRecord(metadata.normalizationRecord(), error))
            return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Terrain metadata, byte identity or declared context is inconsistent."));
        if (metadata.georeferenced) {
            const double east = metadata.xllCorner + metadata.columns * metadata.cellSize;
            const double north = metadata.yllCorner + metadata.rows * metadata.cellSize;
            if (!std::isfinite(east) || !std::isfinite(north) || east <= metadata.xllCorner || north <= metadata.yllCorner)
                return Fail(error, QStringLiteral("Terrain registration has a non-finite or collapsed original extent."));
        }
    } else {
        // Existing generic auxiliary/archive limit.72GiB terrain admission does
        // not silently enlarge the auxiliary asset reader/embedding contract.
        constexpr quint64 MaximumOpaqueBytes = 16ULL * 1024 * 1024 * 1024;
        if (terrain || encodedBytes > MaximumOpaqueBytes)
            return Fail(error, QStringLiteral("Opaque auxiliary assets cannot contain terrain normalization and retain the existing16GiB file bound."));
    }
    if (QJsonDocument(toJson()).toJson(QJsonDocument::Compact).size() > MaximumMetadataBytes)
        return Fail(error, QStringLiteral("Source binding exceeds its64KiB metadata bound."));
    return true;
}

QJsonObject WorkspaceSourceBinding::toJson() const
{
    QJsonValue terrainJson(QJsonValue::Null);
    if (terrain) {
        terrainJson = QJsonObject{{"rows", terrain->metadata.rows}, {"columns", terrain->metadata.columns},
            {"normalization", terrain->metadata.normalizationRecord()},
            {"horizontal_crs", terrain->horizontalCrs}, {"vertical_datum", terrain->verticalDatum}};
    }
    return {{"schema_version", SchemaVersion}, {"kind", kindId()}, {"quantity", quantityId()},
        {"units", units()}, {"source_sha256", sourceSha256}, {"encoded_bytes", QString::number(encodedBytes)},
        {"format", format}, {"terrain", terrainJson}};
}

bool WorkspaceSourceBinding::fromJson(const QJsonValue& value, WorkspaceSourceBinding& output, QString* error)
{
    if (error) error->clear();
    if (!value.isObject()) return Fail(error, QStringLiteral("Source binding must be an object."));
    if (!Shape(value, MaximumDepth, error, MaximumMetadataBytes)) return false;
    const auto object = value.toObject();
    if (QJsonDocument(object).toJson(QJsonDocument::Compact).size() > MaximumMetadataBytes ||
        !Keys(object, {"schema_version", "kind", "quantity", "units", "source_sha256", "encoded_bytes", "format", "terrain"}) ||
        object.value("schema_version") != QJsonValue(SchemaVersion) ||
        !object.value("kind").isString() || !object.value("quantity").isString() ||
        !object.value("units").isString() || !object.value("source_sha256").isString() || !object.value("format").isString())
        return Fail(error, QStringLiteral("Source binding requires its exact known version1 schema and types."));
    WorkspaceSourceBinding candidate;
    const QString quantity = object.value("quantity").toString();
    bool found = false;
    for (const auto choice : {WorkspaceInputQuantity::BedElevation, WorkspaceInputQuantity::ManningCoefficient,
                              WorkspaceInputQuantity::ImpermeableFaceMask, WorkspaceInputQuantity::FluidPlanAreaPorosity}) {
        candidate.quantity = choice;
        if (candidate.quantityId() == quantity) { found = true; break; }
    }
    if (!found || object.value("kind") != QJsonValue(candidate.kindId()) || object.value("units") != QJsonValue(candidate.units()) ||
        !Decimal(object.value("encoded_bytes"), candidate.encodedBytes))
        return Fail(error, QStringLiteral("Source binding quantity, units, kind or exact encoded size is invalid."));
    candidate.sourceSha256 = object.value("source_sha256").toString();
    candidate.format = object.value("format").toString();
    const auto terrainValue = object.value("terrain");
    if (!terrainValue.isNull()) {
        if (!terrainValue.isObject()) return Fail(error, QStringLiteral("Terrain metadata must be an object or null."));
        const auto json = terrainValue.toObject();
        WorkspaceTerrainSource terrain;
        if (!Keys(json, {"rows", "columns", "normalization", "horizontal_crs", "vertical_datum"}) ||
            !PositiveInt(json.value("rows"), terrain.metadata.rows) || !PositiveInt(json.value("columns"), terrain.metadata.columns) ||
            !json.value("normalization").isObject() || !json.value("horizontal_crs").isString() || !json.value("vertical_datum").isString() ||
            !RasterSource::validateNormalizationRecord(json.value("normalization").toObject(), error))
            return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Terrain metadata has invalid fields or registration."));
        const auto normalization = json.value("normalization").toObject();
        auto& metadata = terrain.metadata;
        metadata.format = normalization.value("format").toString();
        metadata.sourceSha256 = candidate.sourceSha256;
        metadata.sourceConvention = normalization.value("source_convention").toString();
        metadata.georeferenced = normalization.value("georeferenced").toBool();
        metadata.xllCorner = normalization.value("xll_corner").toDouble();
        metadata.yllCorner = normalization.value("yll_corner").toDouble();
        metadata.cellSize = normalization.value("cell_size").toDouble();
        metadata.hasNoData = normalization.value("has_nodata").toBool();
        metadata.noDataValue = normalization.value("nodata_value").toDouble();
        if (!RasterImportOptions::fromJson(normalization.value("import_options").toObject(), metadata.importOptions, error)) return false;
        terrain.horizontalCrs = json.value("horizontal_crs").toString();
        terrain.verticalDatum = json.value("vertical_datum").toString();
        candidate.terrain = std::move(terrain);
    }
    if (!candidate.validate(error)) return false;
    output = std::move(candidate);
    return true;
}

QByteArray WorkspaceSourceBinding::fingerprint() const
{
    if (!validate()) return {};
    return QCryptographicHash::hash(QJsonDocument(toJson()).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex();
}

bool WorkspaceSourceBinding::operator==(const WorkspaceSourceBinding& other) const { return toJson() == other.toJson(); }

bool WorkspaceTerrainSource::operator==(const WorkspaceTerrainSource& other) const
{
    return metadata.rows == other.metadata.rows && metadata.columns == other.metadata.columns &&
        metadata.sourceSha256 == other.metadata.sourceSha256 && metadata.normalizationRecord() == other.metadata.normalizationRecord() &&
        horizontalCrs == other.horizontalCrs && verticalDatum == other.verticalDatum;
}
