#pragma once

#include "LoadControl.h"

#include <QList>
#include <QMap>
#include <QStringList>

class TerminalRunManifest;

// An admitted observations_by_column_v1 table. It is never interpreted as a
// raster and carries its own physical time and run identity.
class GaugeSeries
{
public:
    static constexpr qint64 MaximumCsvBytes = 64LL * 1024LL * 1024LL;
    bool loadRunPackage(const QString& packageDirectory, const QString& expectedRunId,
                        QString* error = nullptr, const QString& datasetId = {},
                        const LoadControl& control = {},
                        const QString& expectedManifestSha256 = {});
    bool load(const TerminalRunManifest& manifest, QString* error = nullptr,
              const QString& datasetId = {}, const LoadControl& control = {});
    bool isLoaded() const { return !runId_.isEmpty(); }
    void clear() { *this = GaugeSeries{}; }
    QString runId() const { return runId_; }
    QString manifestSha256() const { return manifestSha256_; }
    QString datasetId() const { return datasetId_; }
    QString units() const { return QStringLiteral("m"); }
    QString timeUnits() const { return QStringLiteral("s"); }
    QString horizontalCrs() const { return horizontalCrs_; }
    QString verticalDatum() const { return verticalDatum_; }
    QStringList gaugeIds() const { return gaugeIds_; }
    const QList<quint64>& completedSteps() const { return completedSteps_; }
    const QList<double>& timeSeconds() const { return timeSeconds_; }
    QList<double> etaValues(const QString& gaugeId) const { return values_.value(gaugeId); }
    bool exportCsv(const QString& path, const QStringList& selectedIds,
                   QString* error = nullptr) const;

private:
    QString runId_;
    QString manifestSha256_;
    QString datasetId_;
    QString horizontalCrs_;
    QString verticalDatum_;
    QStringList gaugeIds_;
    QList<quint64> completedSteps_;
    QList<double> timeSeconds_;
    QMap<QString, QList<double>> values_;
};
