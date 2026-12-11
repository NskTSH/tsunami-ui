#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QPointF>
#include <QString>
#include <QVector>

#include <optional>

// Authoring data only. Footprint coordinates are Cartesian metres in the
// explicitly declared CRS; orientation is descriptive and does not rotate them.
// P0 does not turn this object into a solver obstacle or a structural check.
struct BuildingModel
{
    static constexpr qsizetype MaximumVertices = 4096;

    QString id;
    QString name;
    QString type = QStringLiteral("building");
    QString purpose;
    QString horizontalCrs;
    QString verticalDatum;
    QVector<QPointF> footprint;
    double baseElevation = 0.0;
    double height = 10.0;
    std::optional<double> floorElevation;
    double openingsFraction = 0.0;
    double orientationDegrees = 0.0;
    QString representation = QStringLiteral("rigid_obstacle");
    QString material;
    QString foundation;
    // Free text identity/reference, not an imported file path or owned asset.
    QString structuralReference;
    QString geometrySource;
    QString notes;

    QString displayType() const;
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue& value, BuildingModel& output,
                         QString* error = nullptr);
    bool operator==(const BuildingModel&) const = default;
};
