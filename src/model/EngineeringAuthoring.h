#pragma once

// STAGED CANDIDATE ONLY. Not integrated, compiled or runtime-verified.
// Pure authoring/identity code: no file opening, provider or numerical checks.
#include "model/BuildingModel.h"
#include "model/RfDesignProfile.h"
#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>
#include <QVector>
#include <array>
#include <functional>
#include <limits>
#include <optional>

class BuildingLoadSeries;

template<std::size_t N> inline std::array<double, N> engineeringUnsetVector()
{
    std::array<double, N> value;
    value.fill(std::numeric_limits<double>::quiet_NaN());
    return value;
}

struct EngineeringAssetLocator
{
    QString path; // Literal project locator, including archive external: syntax.
    QString expectedSha256;
    quint64 sizeBytes = 0;
    bool validate(quint64 maximumBytes, QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringAssetLocator&, QString* error = nullptr);
};

struct StructuralModelProperties
{
    std::optional<double> massKg, frictionCoefficient, bearingLimitPa, tieDownCapacityN;
    std::optional<std::array<double, 3>> centreOfMassXyzM;
    bool validate(QString* error = nullptr) const;
    bool hasProperty(const QString& id) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, StructuralModelProperties&, QString* error = nullptr);
};

struct StructuralModelPropertyBasis
{
    QString propertyId, referenceId, note;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, StructuralModelPropertyBasis&, QString* error = nullptr);
};

struct StructuralModelAsset
{
    static constexpr quint64 MaximumBytes = 1024ULL * 1024;
    QString modelId, modelRevision, objectId, authoringGeometrySha256;
    QString horizontalCrs, verticalDatum;
    QVector<QPointF> supportPolygonXyM;
    double supportZM = std::numeric_limits<double>::quiet_NaN();
    StructuralModelProperties properties;
    QVector<StructuralModelPropertyBasis> propertyBasis;
    bool validate(QString* error = nullptr) const;
    bool validateBasis(const RfDesignProfile&, QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, StructuralModelAsset&, QString* error = nullptr);
    static bool fromJsonBytes(const QByteArray&, StructuralModelAsset&, QString* error = nullptr);
};

struct StructuralModelAssetRef
{
    QString assetId, modelId, modelRevision;
    EngineeringAssetLocator asset;
    bool validate(QString* error = nullptr) const;
    // actualSha256 must come from the future worker's admitted exact bytes.
    bool validateAgainst(const StructuralModelAsset&, const BuildingModel&,
                         const QString& actualSha256, quint64 actualBytes,
                         QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, StructuralModelAssetRef&, QString* error = nullptr);
};

struct EngineeringRecordedLoadSource
{
    QString runId, runManifestSha256, datasetId, objectId;
    QString geometrySha256, rootBindingSha256, geometryArtifactSha256, loadsArtifactSha256;
    QString authoringGeometrySha256, horizontalCrs, verticalDatum, timeGridSha256;
    std::array<double, 3> referenceXyzM = engineeringUnsetVector<3>();
    quint64 sampleCount = 0, firstCompletedStep = 0, lastCompletedStep = 0;
    double firstTimeS = std::numeric_limits<double>::quiet_NaN();
    double lastTimeS = std::numeric_limits<double>::quiet_NaN();
    bool validate(QString* error = nullptr) const;
    // No file IO. Artifact hashes are supplied by an admitted manifest caller.
    static bool fromSeries(const BuildingLoadSeries&, const QString& objectId,
                           const QString& geometryArtifactSha256,
                           const QString& loadsArtifactSha256,
                           EngineeringRecordedLoadSource&, QString* error = nullptr);
    bool matchesSeries(const BuildingLoadSeries&, const QString& geometryArtifactSha256,
                       const QString& loadsArtifactSha256, QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringRecordedLoadSource&, QString* error = nullptr);
};

struct EngineeringStaticResultant
{
    QString horizontalCrs, verticalDatum;
    std::array<double, 3> referenceXyzM = engineeringUnsetVector<3>();
    std::array<double, 6> values = engineeringUnsetVector<6>(); // N then N*m.
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringStaticResultant&, QString* error = nullptr);
};

struct EngineeringCaseBinding
{
    QString id, rfCaseId, kind, actionId, basis;
    std::optional<EngineeringAssetLocator> loadSnapshot;
    std::optional<EngineeringRecordedLoadSource> recorded;
    std::optional<EngineeringStaticResultant> staticResultant;
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringCaseBinding&, QString* error = nullptr);
};

struct EngineeringCombinationTerm
{
    QString caseBindingId, purpose, basisReferenceId;
    QStringList clauses;
    double coefficient = std::numeric_limits<double>::quiet_NaN(); // Never implicit 1.
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringCombinationTerm&, QString* error = nullptr);
};

struct EngineeringCombination
{
    QString id, name;
    QVector<EngineeringCombinationTerm> terms;
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringCombination&, QString* error = nullptr);
};

struct EngineeringRequestedCheck
{
    QString checkId, methodId, methodVersion, basisKind, referenceId;
    QString applicability = QStringLiteral("needs_review"), justification;
    QStringList combinationIds, clauses, requiredPropertyIds;
    bool validate(QString* error = nullptr) const;
    QStringList missingProperties(const StructuralModelProperties&) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringRequestedCheck&, QString* error = nullptr);
};

struct EngineeringObjectPlan
{
    QString objectId, modelAssetId;
    QVector<EngineeringCaseBinding> caseBindings;
    QVector<EngineeringCombination> combinations;
    QVector<EngineeringRequestedCheck> requestedChecks;
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringObjectPlan&, QString* error = nullptr);
};

enum class EngineeringAssetRole { StructuralModelInput, RecordedLoadSnapshotInput };

struct EngineeringDraft
{
    static constexpr qsizetype MaximumDocumentBytes = 4 * 1024 * 1024;
    static constexpr quint64 MaximumSnapshotBytes = 128ULL * 1024 * 1024;
    QVector<StructuralModelAssetRef> models;
    QVector<EngineeringObjectPlan> plans;
    bool isEmpty() const { return models.isEmpty() && plans.isEmpty(); }
    bool validate(QString* error = nullptr) const;
    bool crossValidate(const QVector<BuildingModel>&, const RfDesignProfile&,
                       QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringDraft&, QString* error = nullptr);
    static bool fromJsonBytes(const QByteArray&, EngineeringDraft&, QString* error = nullptr);
    static bool readOptionalField(const QJsonObject&, std::optional<EngineeringDraft>&,
                                  QString* error = nullptr);
    static void writeOptionalField(QJsonObject&, const std::optional<EngineeringDraft>&);
    QByteArray metadataFingerprint() const; // Includes paths; editor CAS snapshot.
    QByteArray contentFingerprint() const;  // Excludes only known locators.
    // Hash-input clone only: empty known paths are NOT persisted/admitted locators.
    QJsonObject contentIdentityJson() const;
    // One transactional typed dependency visitor. Only the path is mutable;
    // role and expected all-byte SHA/size remain the captured metadata identity.
    bool visitAssetReferences(const std::function<bool(QString&, EngineeringAssetRole,
        const QString&, quint64)>&, QString* error = nullptr);
    // Transactional, exact known paths only. No filesystem admission/canonicalization.
    bool visitAssetLocators(const std::function<bool(QString&, EngineeringAssetRole)>&,
                            QString* error = nullptr);
};

QByteArray engineeringGeometrySha256(const BuildingModel&, QString* error = nullptr);
QByteArray engineeringGeometrySha256(const QString& objectId, const QString& crs,
    const QString& datum, const QVector<QPointF>& footprint, double base, double top,
    QString* error = nullptr);
QByteArray engineeringTimeGridSha256(const QList<quint64>& steps, const QList<double>& times,
                                    QString* error = nullptr);
