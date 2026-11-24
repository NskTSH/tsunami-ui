#pragma once
// Pure syntax boundary shared by capture and its numeric-object facade.
// Not file admission/retention and not a recursive arbitrary-JSON path visitor.
#include "model/WorkspaceScenarioJson_p.h"
#include <QDir>
namespace CanonicalScenarioPaths {
inline bool resolved(const QJsonObject& config,QString* error=nullptr)
{
    const auto path=[&](const QJsonValue& v){return v.isUndefined()||(v.isString()&&WorkspaceScenarioJson::Text(v.toString(),4096)&&(v.toString().isEmpty()||QDir::isAbsolutePath(v.toString())));};
    for(const auto& input:config.value("inputs").toArray())if(!path(input.toObject().value("path")))return WorkspaceScenarioJson::Fail(error,"Captured registered input requires a resolved absolute locator.");
    const auto coastal=config.value("coastal_data").toObject();
    for(const auto* role:{"topobathymetry","roughness","structures"})if(!path(coastal.value(QLatin1String(role)).toObject().value("asset").toObject().value("path")))return WorkspaceScenarioJson::Fail(error,"Captured raster alias requires a resolved absolute locator.");
    for(const auto& item:coastal.value("vertical_datum_transformations").toArray())if(!path(item.toObject().value("report").toObject().value("path")))return WorkspaceScenarioJson::Fail(error,"Captured datum report requires a resolved absolute locator.");
    return true;
}
}
