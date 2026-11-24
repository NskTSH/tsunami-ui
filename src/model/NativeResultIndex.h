#pragma once

#include "LoadControl.h"
#include "TerminalRunManifest.h"
#include "ProjectMountLease.h"
#include <QList>
#include <QString>
#include <memory>
#include <vector>

struct NativeResultEpoch
{
    quint64 epochId = 0;
    quint64 firstStep = 0;
    double timeSeconds = 0;
    QString meshArtifactId;
    QString meshSha256;
    QString depthArtifactId;
    QString depthSha256;
    quint64 nodeCount = 0;
    quint64 triangleCount = 0;
};

struct NativeResultField
{
    QString artifactId;
    QString sha256;
    quint64 epochId = 0;
    quint64 step = 0;
    double timeSeconds = 0;
    quint32 quantity = 0;
    quint32 basis = 0;
    quint64 elementCount = 0;
    quint64 dofsPerElement = 0;
    quint64 valueCount = 0;
};

struct NativeGeometryData
{
    std::vector<double> xy;
    std::vector<double> nodeDepth;
    std::vector<quint64> triangles;
    std::vector<quint64> boundaryEdges;
    std::vector<quint32> boundaryTags;
};

// The admitted index retains metadata, not every numerical field/mesh. Lazy
// reads recheck each immutable ledger binding and publish caller output only
// on success. It is safe to use from a cancellable worker.
class NativeResultIndex final
{
public:
    static constexpr qint64 MaximumIndexBytes = 4LL * 1024 * 1024;
    static constexpr quint64 MaximumGeometryBytes = 256ULL * 1024 * 1024;
    static constexpr quint64 MaximumFieldBytes = 256ULL * 1024 * 1024;
    static bool load(const TerminalRunManifest& manifest,
        std::shared_ptr<const NativeResultIndex>& output, QString* error = nullptr,
        const LoadControl& control = {});
    const QList<NativeResultEpoch>& epochs() const { return epochs_; }
    const QList<NativeResultField>& fields() const { return fields_; }
    quint64 rows() const { return rows_; }
    quint64 columns() const { return columns_; }
    double spacingX() const { return dx_; }
    double spacingY() const { return dy_; }
    double xllCorner() const { return x_; }
    double yllCorner() const { return y_; }
    QString horizontalCrs() const { return crs_; }
    QString verticalDatum() const { return datum_; }
    quint64 quantityMask() const { return quantityMask_; }
    quint64 basisMask() const { return basisMask_; }
    quint64 steps() const { return steps_; }
    quint64 snapshotIntervalSteps() const { return interval_; }
    double stepSeconds() const { return stepSeconds_; }
    bool readGeometry(quint64 epochId, NativeGeometryData& output,
                      QString* error = nullptr, const LoadControl& control = {}) const;
    bool readField(qsizetype fieldIndex, std::vector<double>& output,
                   QString* error = nullptr, const LoadControl& control = {}) const;
    bool projectField(qsizetype fieldIndex, std::vector<double>& northFirstValues,
                      QString* error = nullptr, const LoadControl& control = {}) const;

private:
    TerminalRunManifest manifest_;
    ProjectMountLeaseSet sourceLifetime_;
    QList<NativeResultEpoch> epochs_;
    QList<NativeResultField> fields_;
    quint64 rows_ = 0, columns_ = 0;
    double x_ = 0, y_ = 0, dx_ = 0, dy_ = 0;
    double stepSeconds_ = 0;
    quint64 steps_ = 0, interval_ = 0, quantityMask_ = 0, basisMask_ = 0;
    QString crs_, datum_;
};
