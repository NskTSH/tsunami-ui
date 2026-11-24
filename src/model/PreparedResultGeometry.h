#pragma once

#include "LoadControl.h"

#include <QLineF>
#include <QString>
#include <QVector>
#include <memory>

class TerminalRunManifest;
class QJsonObject;
class PreparedResultGeometryTimeline;

// Geometry belongs to the admitted run package, independently of any currently
// open bathymetry. FrameData remains the explicitly registered raster projection.
class PreparedResultGeometry
{
public:
    static constexpr qint64 MaximumDescriptorBytes = 1024LL * 1024LL;
    static constexpr qint64 MaximumMeshBytes = 256LL * 1024LL * 1024LL;

    // A package without this optional artifact succeeds with a null result.
    // A present but malformed, unbound or corrupt geometry fails admission.
    static bool load(const TerminalRunManifest& manifest,
                     std::shared_ptr<const PreparedResultGeometry>& result,
                     QString* error = nullptr, const LoadControl& control = {});

    int columns() const { return columns_; }
    int rows() const { return rows_; }
    double xllCorner() const { return xllCorner_; }
    double yllCorner() const { return yllCorner_; }
    double cellSize() const { return cellSize_; }
    double spacingX() const { return cellSize_; }
    double spacingY() const { return spacingY_; }
    bool rasterSouthToNorth() const { return rasterSouthToNorth_; }
    QString projectionMethod() const { return projectionMethod_; }
    QString sourceArtifactId() const { return sourceArtifactId_; }
    QString sourceSha256() const { return sourceSha256_; }
    qsizetype triangleCount() const { return triangleCount_; }
    int hierarchyLevelCount() const { return hierarchyLevelCount_; }
    const QVector<QLineF>& edges() const { return edges_; }
    QPointF scenePoint(double x, double y) const;
    bool sameRegistration(const PreparedResultGeometry& other) const;

private:
    friend class PreparedResultGeometryTimeline;
    static bool loadDescriptor(const TerminalRunManifest& manifest, const QJsonObject& object,
        std::shared_ptr<const PreparedResultGeometry>& result, QString* error, const LoadControl& control);
    int columns_ = 0;
    int rows_ = 0;
    double xllCorner_ = 0;
    double yllCorner_ = 0;
    double cellSize_ = 0;
    double spacingY_ = 0;
    bool rasterSouthToNorth_ = false;
    QString projectionMethod_;
    QString sourceArtifactId_;
    QString sourceSha256_;
    qsizetype triangleCount_ = 0;
    int hierarchyLevelCount_ = 0;
    QVector<QLineF> edges_;
};

struct PreparedResultGeometryEpoch
{
    quint64 firstStep = 0;
    double timeSeconds = 0;
    std::shared_ptr<const PreparedResultGeometry> geometry;
};

// One immutable geometry per mesh epoch, never one mesh copy per raster frame.
// Schema 1 is represented by one epoch; schemas 2/3 validate their complete timeline
// (schema 3 carries separate X/Y spacing and typed triangle nodal projections)
// before publishing any geometry to ResultDataset.
class PreparedResultGeometryTimeline
{
public:
    static constexpr qsizetype MaximumEpochs = 64;
    static constexpr quint64 MaximumTotalMeshBytes = 256ULL * 1024ULL * 1024ULL;
    static constexpr quint64 MaximumRetainedEdgeBytes = 256ULL * 1024ULL * 1024ULL;

    static bool load(const TerminalRunManifest& manifest,
        std::shared_ptr<const PreparedResultGeometryTimeline>& result,
        QString* error = nullptr, const LoadControl& control = {});
    std::shared_ptr<const PreparedResultGeometry> atStep(quint64 step) const;
    std::shared_ptr<const PreparedResultGeometry> finalGeometry() const;
    const QVector<PreparedResultGeometryEpoch>& epochs() const { return epochs_; }
    bool acceptsSample(quint64 step, double timeSeconds) const;
    quint64 retainedEdgeBytes() const { return retainedEdgeBytes_; }

private:
    bool dynamic_ = false;
    quint64 retainedEdgeBytes_ = 0;
    QVector<PreparedResultGeometryEpoch> epochs_;
};
