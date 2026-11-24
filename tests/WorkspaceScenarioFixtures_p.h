#pragma once

#include "model/ScenarioDocument.h"
#include "model/WorkspaceScenarioDraft.h"
#include "model/WorkspaceDocument.h"

#include <QJsonArray>

namespace WorkspaceScenarioFixtures {
inline WorkspaceSourceBinding Terrain()
{
    WorkspaceSourceBinding value;
    value.sourceSha256 = QString(64, QLatin1Char('a'));
    value.encodedBytes = 137;
    value.format = QStringLiteral("asc");
    WorkspaceTerrainSource terrain;
    terrain.metadata.rows = 2; terrain.metadata.columns = 3;
    terrain.metadata.georeferenced = true;
    terrain.metadata.xllCorner = 100; terrain.metadata.yllCorner = 200; terrain.metadata.cellSize = 5;
    terrain.metadata.hasNoData = true; terrain.metadata.noDataValue = -9999;
    terrain.metadata.format = value.format;
    terrain.metadata.sourceConvention = QStringLiteral("positive_up");
    terrain.metadata.sourceSha256 = value.sourceSha256;
    terrain.horizontalCrs = QStringLiteral("Declared local Cartesian metres");
    terrain.verticalDatum = QStringLiteral("Declared local datum");
    value.terrain = terrain;
    return value;
}
inline WorkspaceSourceBinding Opaque(WorkspaceInputQuantity quantity)
{
    WorkspaceSourceBinding value;
    value.quantity = quantity; value.sourceSha256 = QString(64, QLatin1Char('b'));
    value.encodedBytes = 93; value.format = QStringLiteral("esri_ascii_grid");
    return value;
}
inline QVector<WorkspaceScenarioAsset> Assets()
{
    return {{"terrain-1", "/never-opened/данные/terrain.asc", Terrain()},
        {"roughness-1", "/never-opened/manning.asc", Opaque(WorkspaceInputQuantity::ManningCoefficient)},
        {"structures-1", "/never-opened/faces.asc", Opaque(WorkspaceInputQuantity::ImpermeableFaceMask)}};
}
inline QVector<WorkspaceScenarioRasterInput> References()
{
    return {{"topobathymetry", "terrain-1"}, {"roughness", "roughness-1"}, {"structures", "structures-1"}};
}
inline QJsonObject Canonical()
{
    auto config = ScenarioDocument::newCoastalConfiguration();
    auto grid = config.value("grid").toObject(); grid.insert("rows", 2); grid.insert("columns", 3); config.insert("grid", grid);
    auto coastal = config.value("coastal_data").toObject();
    QJsonArray inputs;
    const auto assets = Assets(); const auto references = References();
    for (qsizetype index = 0; index < assets.size(); ++index) {
        const auto& source = assets[index]; const auto& reference = references[index];
        const QJsonObject asset{{"role", reference.role}, {"path", source.sourcePath}, {"sha256", source.binding.sourceSha256},
            {"provider_extension", QJsonObject{{"opaque", QJsonArray{3, true, QJsonValue(QJsonValue::Null)}}}}};
        inputs.append(asset);
        auto raster = coastal.value(reference.role).toObject();
        raster.insert("asset", asset); raster.insert("format", "esri_ascii_grid");
        raster.insert("value_semantics", QJsonObject{{"quantity", source.binding.quantityId()}, {"units", source.binding.units()},
            {"provider_note", "Preserve this quantity-specific metadata"}});
        coastal.insert(reference.role, raster);
    }
    // Both aliases must project the same SINGLE terrain binding.
    auto alias = inputs[0].toObject(); alias.insert("role", "bathymetry"); inputs.append(alias);
    config.insert("inputs", inputs); config.insert("coastal_data", coastal);
    config.insert("provider_unknown", QJsonObject{{"path", "/not-a-registered-dependency"},
        {"array", QJsonArray{4, "keep", false}}, {"null", QJsonValue(QJsonValue::Null)}});
    return config;
}
inline QVector<WorkspaceLayerData> Layers()
{
    QVector<WorkspaceLayerData> result;
    for (const auto& source : Assets()) {
        WorkspaceLayerData layer;
        layer.id = source.layerId; layer.name = source.layerId; layer.sourcePath = source.sourcePath;
        layer.kind = source.binding.quantity == WorkspaceInputQuantity::BedElevation
            ? WorkspaceLayerKind::Bathymetry : WorkspaceLayerKind::InputRaster;
        layer.rasterSource = source.binding;
        result.append(layer);
    }
    return result;
}
}
