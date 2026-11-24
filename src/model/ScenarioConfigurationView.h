#pragma once

#include "ScenarioDocument.h"

// Shared pure authoring operations, extracted from ScenarioDocument. These
// methods never retain a source, open a file, normalize terrain or admit a run.
// The legacy document delegates here before its own source-lifetime boundary.
class ScenarioConfigurationView final
{
public:
    static QJsonValue value(const QJsonObject&, const QString& path);
    static bool setValue(QJsonObject&, const QString&, const QJsonValue&, QString* error = nullptr);
    static bool removeValue(QJsonObject&, const QString&, QString* error = nullptr);
    static bool bindRasterInput(QJsonObject&, const QString& raster, const QString& path,
                                const QString& sha256, QString* error = nullptr);
    static bool setSectionEnabled(QJsonObject&, const QString& section, bool enabled,
                                  QString* error = nullptr);
    static ScenarioGeometry geometry(const QJsonObject&);
};

// Internal implementation seam used by the legacy document's projection and
// defaults. Only bounded JSON values are accepted by the public methods above.
namespace ScenarioConfigurationOps {
QJsonValue atPath(QJsonValue, const QStringList&);
bool replacePath(QJsonValue&, const QStringList&, qsizetype, const QJsonValue&, bool remove);
void put(QJsonObject&, const QString&, const QJsonValue&);
QJsonObject rasterDefaults(const QString&);
QJsonObject coastalDefaults();
}
