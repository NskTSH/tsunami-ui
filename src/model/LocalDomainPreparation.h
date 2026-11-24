#pragma once

#include "LoadControl.h"
#include "RasterSource.h"
#include <QJsonObject>
#include <QString>

struct LocalDomainPreparationOptions
{
    QString inputPath;
    QString outputDirectory;
    QString horizontalCrs;
    QString verticalDatum;
    RasterImportOptions rasterImport;
    bool cropEnabled = false;
    int cropRow = 0, cropColumn = 0, cropRows = 0, cropColumns = 0;
    int refinementRatio = 1;
    bool mesh = false;
    QJsonObject definition; // Existing public DomainPreparationSpec; empty means V1.
};

class LocalDomainPreparation
{
public:
    // Checks metadata/path policy only; never creates/removes files or reads contents.
    static bool validatePaths(const QString& inputPath, const QString& outputDirectory,
                              QString* error = nullptr);
    // Pure data preparation in this application. A new destination is published
    // only after public readers admit every produced grid/mesh and manifest.
    static bool prepare(const LocalDomainPreparationOptions& options,
                        QString* manifestPath, QString* error = nullptr,
                        const LoadControl& control = {});
};
