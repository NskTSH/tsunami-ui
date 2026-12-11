#pragma once

#include "ResultDataset.h"

#include <QJsonObject>
#include <QPointF>
#include <QVector>
#include <array>
#include <limits>
#include <cstdint>
#include <optional>
class SolverGridProvenance;

// Provenance travels with derived values and is included in every export.
// Unknown physical time remains NaN; it is never inferred from a frame index.
struct AnalysisContext {
    QString runId;
    QString referenceRunId;
    QString datasetId;
    QString field;
    QString units;
    QString horizontalCrs;
    QString verticalDatum;
    QString gridIdentity;
    QString operation;
    double timeSeconds = std::numeric_limits<double>::quiet_NaN();
    QString sourceManifestSha256, referenceManifestSha256;
    QString sourceDatasetId, referenceDatasetId;
    QString distanceUnits = QStringLiteral("cell");
    QString distanceBasis = QStringLiteral("Grid sample coordinates; registration or metric CRS is unverified.");
    QJsonObject recipe, comparisonNorms, profileGridGeometry;

    QString caption() const;
    QJsonObject toJson() const;
    static AnalysisContext fromDataset(const QString& runId,
                                       const TerminalResultDataset& metadata,
                                       const QString& gridIdentity = {});
};

struct InundationSupport {
    std::shared_ptr<const FrameData> land;
    std::shared_ptr<const FrameData> extent;

    bool matches(int rows, int columns) const;
    // A row-major sample is observed only when both masks are one.
    bool contains(std::size_t sample) const;
};

struct ResultComparisonInput {
    QString runId;
    TerminalResultDataset metadata;
    std::shared_ptr<const FrameData> frame;
    // Identity of the actual horizontal grid, e.g. an admitted bathymetry
    // SHA-256. Equal matrix shapes and CRS labels alone do not prove alignment.
    QString gridIdentity;
    QString manifestSha256;
    std::shared_ptr<const std::vector<std::uint8_t>> validMask;
    double cellArea = 1;
    QString areaUnits = QStringLiteral("cell2");
    InundationSupport inundationSupport; // Required for inundation fields.
};

struct ComparisonNorms {
    double l1 = 0, l2 = 0, rms = 0, maximumAbsolute = 0, supportArea = 0;
    quint64 validSamples = 0, excludedSamples = 0;
    QString fieldUnits, areaUnits, supportMaskSha256;
    QJsonObject toJson() const;
};

struct ResultComparisonOutput {
    FrameData frame;
    AnalysisContext context;
    ComparisonNorms norms;
    std::vector<std::uint8_t> validMask;
};

// Explicit sample-center coordinates: x = origin.x + col * columnStep,
// y = origin.y + row * rowStep. Negative steps are supported. For grid-index
// coordinates use (0,0), steps 1, and coordinateUnits="cell". No CRS conversion
// or geographic distance interpretation is performed by the sampler.
struct ProfileGridGeometry {
    QPointF origin;
    double columnStep = 1.0;
    double rowStep = 1.0;
    QString coordinateUnits = QStringLiteral("cell");
    std::shared_ptr<const std::vector<std::uint8_t>> validMask;
    std::optional<InundationSupport> inundationSupport;
};

enum class ProfileInterpolation { Nearest, Bilinear };

struct ProfileSample {
    double distance = 0.0;
    double x = 0.0;
    double y = 0.0;
    double value = 0.0;
};

class ResultComparison {
public:
    // Resolve the unique land and same-epoch extent mask, in that order.
    static std::optional<std::array<QString, 2>> inundationMaskIds(
        const ResultDataset& dataset, const TerminalResultDataset& field, QString* error = nullptr);
    // Only already admitted metric root provenance can produce physical axes.
    static std::optional<ProfileGridGeometry> metricProfileGeometry(
        const FrameData& frame, const SolverGridProvenance& provenance, QString* error = nullptr);
    // Rejects mismatched type, shape, orientation, dtype, units, CRS, datum,
    // grid identity or physical time. No resampling and no tolerance-based
    // alignment. Maximum/static fields must also have exactly equal time.
    static std::optional<ResultComparisonOutput> subtract(
        const ResultComparisonInput& a, const ResultComparisonInput& b,
        QString* error = nullptr);

    // Uniform arc-length samples including both endpoints. All vertices must
    // lie within sample-center bounds. Distance is in coordinateUnits, not
    // automatically metres. Invalid requests leave the caller's data intact.
    static std::optional<QVector<ProfileSample>> samplePolyline(
        const FrameData& frame, const ProfileGridGeometry& geometry,
        const QVector<QPointF>& vertices, int sampleCount,
        ProfileInterpolation interpolation, QString* error = nullptr);

    // Atomic UTF-8 RFC4180-style CSV with full provenance on every record and
    // round-trip double precision. Existing files survive failed exports.
    static bool writeProfileCsv(const QString& path,
                                const QVector<ProfileSample>& samples,
                                const AnalysisContext& context,
                                const QString& coordinateUnits,
                                QString* error = nullptr);
};
