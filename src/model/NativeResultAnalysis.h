#pragma once

#include "NativeResultIndex.h"
#include <QJsonObject>
#include <QPointF>
#include <QVector>
#include <array>
#include <limits>
#include <optional>

// These policies are about the two (or more at a vertex) one-sided DG values.
// No averaging, raster projection or extrapolation is implicit.
enum class NativeBoundaryPolicy { RejectAmbiguous, LowestElementIndex, SelectedElement };
enum class NativeSampleStatus { Valid, OutsideMesh, Masked, AmbiguousBoundary, SelectedElementMiss };

struct NativePointQuery
{
    QPointF point;
    NativeBoundaryPolicy boundaryPolicy = NativeBoundaryPolicy::RejectAmbiguous;
    // An element number is meaningful in exactly one recorded mesh epoch.
    std::optional<quint64> elementIndex;
    std::optional<quint64> elementEpochId;
};

struct NativeAnalysisSample
{
    QPointF point;
    double distance = 0;
    double value = std::numeric_limits<double>::quiet_NaN();
    NativeSampleStatus status = NativeSampleStatus::OutsideMesh;
    NativeBoundaryPolicy boundaryPolicy = NativeBoundaryPolicy::RejectAmbiguous;
    quint64 boundaryMatches = 0;
    quint64 elementIndex = std::numeric_limits<quint64>::max();
    quint64 epochId = 0, step = 0;
    double timeSeconds = 0;
    quint32 basis = 0, quantity = 0;
    bool isValid() const { return status == NativeSampleStatus::Valid; }
    QJsonObject toJson() const;
};

struct NativeAnalysisElement
{
    quint64 elementIndex = 0, epochId = 0;
    quint32 basis = 0;
    std::array<QPointF, 3> vertices;
    std::array<double, 3> nodeDepth{};
    QVector<double> nodalValues; // P0: constant; P1: vertices; P2: vertices, ab,bc,ca.
    double area = 0;
    QJsonObject context;
};

struct NativeAnalysisSamples
{
    QVector<NativeAnalysisSample> samples;
    QJsonObject context;
};

// One immutable, verified native field plus its actual epoch geometry and a
// bounded triangle search tree. Safe to share with cancellable analysis workers.
class NativeAnalysisFrame final
{
public:
    bool evaluate(const NativePointQuery& query, NativeAnalysisSample& output,
                  QString* error = nullptr, const LoadControl& control = {}) const;
    bool element(quint64 elementIndex, NativeAnalysisElement& output,
                 QString* error = nullptr) const;
    QJsonObject context() const;
    quint64 workingBytes() const;

private:
    friend class NativeResultAnalysis;
    struct State;
    explicit NativeAnalysisFrame(std::shared_ptr<const State> state);
    std::shared_ptr<const State> state_;
};

// Analysis reads saved native DOFs, never calls a solver DLL and never samples
// root projections. Failure/cancellation preserves every caller-owned output.
class NativeResultAnalysis final
{
public:
    static constexpr quint64 MaximumWorkingBytes = 256ULL * 1024 * 1024;
    static constexpr int MaximumSamples = 1000000;
    static constexpr qsizetype MaximumProfileVertices = 4096;
    static bool load(const TerminalRunManifest& manifest,
                     std::shared_ptr<const NativeResultAnalysis>& output,
                     QString* error = nullptr, const LoadControl& control = {});
    static bool loadRunPackage(const QString& directory, const QString& expectedRunId,
                              std::shared_ptr<const NativeResultAnalysis>& output,
                              QString* error = nullptr, const LoadControl& control = {},
                              const QString& expectedManifestSha256 = {});
    const QList<NativeResultField>& fields() const;
    QJsonObject context() const;
    bool frame(qsizetype fieldIndex, std::shared_ptr<const NativeAnalysisFrame>& output,
               QString* error = nullptr, const LoadControl& control = {},
               quint64 maximumWorkingBytes = MaximumWorkingBytes) const;
    bool samplePolyline(qsizetype fieldIndex, const QVector<QPointF>& vertices, int sampleCount,
                        NativeBoundaryPolicy boundaryPolicy, NativeAnalysisSamples& output,
                        QString* error = nullptr, const LoadControl& control = {}) const;
    // Exact saved physical times only. Each frame uses its own epoch; no
    // interpolation in time and no element-index transfer between epochs.
    bool pointTimeSeries(quint32 quantity, const NativePointQuery& query,
                         NativeAnalysisSamples& output, QString* error = nullptr,
                         const LoadControl& control = {}) const;

private:
    NativeResultAnalysis() = default;
    struct State;
    std::shared_ptr<const State> state_;
};
