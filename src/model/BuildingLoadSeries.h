#pragma once

#include "LoadControl.h"

#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QStringList>

#include <array>

class TerminalRunManifest;

enum class BuildingLoadComponent { ForceX, ForceY, ForceZ, MomentX, MomentY, MomentZ };

// Result-owned, strictly admitted object loads. No current project/model is
// consulted; the original and mapped geometry belongs to the result package.
class BuildingLoadSeries
{
public:
    static constexpr qint64 MaximumCsvBytes = 128LL * 1024 * 1024;
    static constexpr qint64 MaximumGeometryBytes = 64LL * 1024 * 1024;
    static constexpr quint64 MaximumSamples = 100000;
    static constexpr quint64 MaximumLoadValues = 4000000;
    bool loadRunPackage(const QString& packageDirectory, const QString& expectedRunId,
                        QString* error = nullptr, const QString& datasetId = {},
                        const LoadControl& control = {},
                        const QString& expectedManifestSha256 = {});
    bool load(const TerminalRunManifest& manifest, QString* error = nullptr,
              const QString& datasetId = {}, const LoadControl& control = {});
    bool isLoaded() const { return !runId_.isEmpty(); }
    void clear() { *this = BuildingLoadSeries{}; }
    QString runId() const { return runId_; }
    QString manifestSha256() const { return manifestSha256_; }
    QString datasetId() const { return datasetId_; }
    QString horizontalCrs() const { return horizontalCrs_; }
    QString verticalDatum() const { return verticalDatum_; }
    QString method() const { return QStringLiteral("hydrostatic_exterior_pressure_v1"); }
    QString forceUnits() const { return QStringLiteral("N"); }
    QString momentUnits() const { return QStringLiteral("N*m"); }
    QString timeUnits() const { return QStringLiteral("s"); }
    QStringList objectIds() const { return objectIds_; }
    QJsonObject objectMetadata(const QString& id) const { return objectMetadata_.value(id); }
    const QList<quint64>& completedSteps() const { return completedSteps_; }
    const QList<double>& timeSeconds() const { return timeSeconds_; }
    QList<double> values(const QString& id, BuildingLoadComponent component) const;
    bool exportCsv(const QString& path, const QStringList& selectedIds,
                   QString* error = nullptr) const;

private:
    QString runId_, manifestSha256_, datasetId_, horizontalCrs_, verticalDatum_;
    QStringList objectIds_;
    QMap<QString, QJsonObject> objectMetadata_;
    QList<quint64> completedSteps_;
    QList<double> timeSeconds_;
    QMap<QString, std::array<QList<double>, 6>> values_;
};
