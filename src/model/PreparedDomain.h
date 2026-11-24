#pragma once

#include "LoadControl.h"
#include "ProjectMountLease.h"

#include <QJsonObject>
#include <QPointF>
#include <QString>
#include <QVector>

#include <optional>

struct RunupScenarioOptions
{
    QString solverId = QStringLiteral("coastal-legacy-fv-cpu");
    double stillWaterLevel = 0.0;
    double stepSeconds = 0.01;
    int steps = 100;
    double maxCfl = 0.4;
    QString boundaryModel = QStringLiteral("reflective");
    bool patchEnabled = false;
    int interfaceColumn = 3;
    int patchRatio = 2;
    QString sourceLicense = QStringLiteral("user-provided");
    QString sourceVersion = QStringLiteral("1");
    bool waveEnabled = false;
    double waveCenterX = 0.0;
    double waveCenterY = 0.0;
    double waveSemiAxisX = 1.0;
    double waveSemiAxisY = 1.0;
    double waveAmplitude = 0.1;
    double waveRotationRadians = 0.0;
    QString hierarchyTimeStepping = QStringLiteral("synchronous");
    double dryDepth = 1e-8;
    bool dynamicAdaptation = false;
    int adaptationIntervalSteps = 10;
    int maximumRefinementLevels = 2;
    int maximumElements = 20000;
    double refineThreshold = 0.05;
    double coarsenThreshold = 0.01;
    bool refineWetFront = true;
    // The application owns DLL result I/O. CLI-specific physical reservation
    // directives belong only to command-line configurations.
    bool applicationOwnedOutput = false;
};

struct PreparedDomainLevel
{
    QString id;
    QString parentId;
    int parentIndex = -1; // -1 denotes the root; otherwise an earlier level.
    int cropRow = 0;
    int cropColumn = 0;
    int cropRows = 0;
    int cropColumns = 0;
    int ratio = 2;
    int depth = 1;
    int rows = 0;
    int columns = 0;
    double xllCorner = 0.0;
    double yllCorner = 0.0;
    double cellSize = 0.0;
    QString gridPath;
    QString gridSha256;
    QVector<double> elevations;
};

struct PreparedMeshTriangle
{
    int a = 0;
    int b = 0;
    int c = 0;
};

// A bounded, hash-verified preparation package. Values remain elevations above
// the declared datum, in the ESRI northern-row-first order, never water depths.
// V1 meshes are exported assets. V2 binds a hierarchy and an actual conforming
// mesh to the corresponding native backend through individually hashed inputs.
class PreparedDomain
{
public:
    static std::optional<PreparedDomain> load(const QString& manifestPath,
        QString* error = nullptr, const LoadControl& control = {});
    std::optional<QJsonObject> buildRunupConfiguration(
        const RunupScenarioOptions& options, QString* error = nullptr) const;

    QString manifestPath;
    ProjectMountLeaseSet sourceLifetime;
    int schemaVersion = 1;
    QString manifestSha256;
    QString gridPath;
    QString meshPath;
    QString gridSha256;
    int rows = 0;
    int columns = 0;
    double cellSize = 0.0;
    double xllCorner = 0.0;
    double yllCorner = 0.0;
    QString horizontalCrs;
    QString verticalDatum;
    QString sourcePath;
    QString sourceSha256;
    QVector<double> elevations;
    QVector<PreparedDomainLevel> levels;
    QVector<QPointF> meshNodes;
    QVector<PreparedMeshTriangle> meshTriangles;
    QJsonObject adaptation;
    QJsonObject manifest;
};
