#pragma once

#include "LoadControl.h"

#include <QList>
#include <QString>

class TerminalRunManifest;

struct TerminalResultDataset
{
    QString id;
    QString artifactId;
    QString datasetType;
    quint64 timestep = 0;
    double timeSeconds = 0.0;
    quint64 rows = 0;
    quint64 columns = 0;
    QString orientation;
    QString dtype;
    QString units;
    QString horizontalCrs;
    QString verticalDatum;
    QString sha256;

    bool isMask() const
    {
        return datasetType == QStringLiteral("wet_dry_mask") ||
            datasetType == QStringLiteral("land_mask") ||
            datasetType == QStringLiteral("inundation_extent_mask") ||
            datasetType == QStringLiteral("scientific_unreliable_region_mask");
    }

    bool requiresInundationMask() const
    {
        return datasetType == QStringLiteral("maximum_inundation_depth") ||
            datasetType == QStringLiteral("time_of_maximum_inundation_depth") ||
            datasetType == QStringLiteral("maximum_inundation_speed") ||
            datasetType == QStringLiteral("first_inundation_arrival_time") ||
            datasetType == QStringLiteral("inundation_duration");
    }

    bool isAccumulated() const
    {
        return requiresInundationMask() || datasetType == QStringLiteral("inundation_extent_mask") ||
            datasetType == QStringLiteral("maximum_water_surface_elevation") ||
            datasetType == QStringLiteral("segment_maximum_water_surface_elevation");
    }

    bool isStatic() const
    {
        return isAccumulated() || datasetType == QStringLiteral("bathymetry_depth") ||
            datasetType == QStringLiteral("land_mask") ||
            datasetType == QStringLiteral("scientific_unreliable_region_mask");
    }

    int presentationPriority() const
    {
        return datasetType == QStringLiteral("maximum_inundation_depth") ? 0
            : datasetType == QStringLiteral("maximum_water_surface_elevation") ? 1
            : datasetType == QStringLiteral("water_surface_elevation") ? 2
            : datasetType == QStringLiteral("segment_maximum_water_surface_elevation") ? 3
            : datasetType == QStringLiteral("bathymetry_depth") ? 5 : 4;
    }

    QString displayName() const
    {
        if (datasetType == QStringLiteral("water_surface_elevation")) return QStringLiteral("Water surface elevation");
        if (datasetType == QStringLiteral("maximum_water_surface_elevation")) return QStringLiteral("Maximum water surface elevation (full run)");
        if (datasetType == QStringLiteral("segment_maximum_water_surface_elevation")) return QStringLiteral("Maximum water surface elevation (current segment)");
        if (datasetType == QStringLiteral("velocity_u")) return QStringLiteral("X velocity");
        if (datasetType == QStringLiteral("velocity_v")) return QStringLiteral("Y velocity");
        if (datasetType == QStringLiteral("bathymetry_depth")) return QStringLiteral("Result bathymetry depth");
        if (datasetType == QStringLiteral("water_depth")) return QStringLiteral("Water depth");
        if (datasetType == QStringLiteral("wet_dry_mask")) return QStringLiteral("Wet/dry mask");
        if (datasetType == QStringLiteral("land_mask")) return QStringLiteral("Initial land mask");
        if (datasetType == QStringLiteral("inundation_extent_mask")) return QStringLiteral("Observed inundation extent");
        if (datasetType == QStringLiteral("maximum_inundation_depth")) return QStringLiteral("Maximum inundation depth");
        if (datasetType == QStringLiteral("time_of_maximum_inundation_depth")) return QStringLiteral("Time of maximum inundation depth");
        if (datasetType == QStringLiteral("maximum_inundation_speed")) return QStringLiteral("Maximum inundation speed");
        if (datasetType == QStringLiteral("first_inundation_arrival_time")) return QStringLiteral("First observed inundation arrival time");
        if (datasetType == QStringLiteral("inundation_duration")) return QStringLiteral("Observed inundation duration");
        if (datasetType == QStringLiteral("scientific_unreliable_region_mask")) return QStringLiteral("Scientifically unreliable region mask");
        return datasetType;
    }
};

class TerminalResultIndex
{
public:
    static constexpr int SchemaVersion = 1;
    static constexpr qint64 MaximumDocumentBytes = 4LL * 1024LL * 1024LL;

    static TerminalResultIndex load(const TerminalRunManifest& manifest,
                                    const LoadControl& control = {});

    bool isValid() const { return error_.isEmpty(); }
    QString error() const { return error_; }
    QString runId() const { return runId_; }
    QList<TerminalResultDataset> datasets() const { return datasets_; }

private:
    QString runId_;
    QList<TerminalResultDataset> datasets_;
    QString error_;
};
