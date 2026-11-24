#pragma once

#include <QJsonArray>
#include <QJsonValue>
#include <QList>
#include <QString>

// Physical coordinates use the registered input grid CRS; the backend resolves
// them to cells. Observation cadence is shared by the run profile.
struct GaugeDefinition
{
    QString id;
    double x = 0.0;
    double y = 0.0;
    bool operator==(const GaugeDefinition&) const = default;
};

namespace GaugeDefinitions {
inline constexpr qsizetype MaximumCount = 1024;
QString validate(const QList<GaugeDefinition>& points);
QJsonArray toJson(const QList<GaugeDefinition>& points);
bool fromJson(const QJsonValue& value, QList<GaugeDefinition>& points,
              QString* error = nullptr);
bool importCsv(const QString& path, QList<GaugeDefinition>& points,
               QString* error = nullptr);
bool exportCsv(const QString& path, const QList<GaugeDefinition>& points,
               QString* error = nullptr);
} // namespace GaugeDefinitions
