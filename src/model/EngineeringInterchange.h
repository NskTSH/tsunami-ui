#pragma once
// STAGED CANDIDATE: NOT INTEGRATED / NOT COMPILED / NOT EXECUTED.
#include "model/EngineeringAuthoring.h"
#include "model/LoadControl.h"
#include <QBitArray>
#include <QMap>

struct EngineeringArtifact
{
    QString id, role, relativePath, sha256;
    quint64 bytes = 0;
    bool validate(QString* error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringArtifact&, QString* error = nullptr);
};

struct EngineeringLoadSample
{
    quint64 completedStep = 0;
    double timeS = std::numeric_limits<double>::quiet_NaN();
    std::array<double, 6> loads = engineeringUnsetVector<6>();
};
struct EngineeringLoadSnapshot
{
    EngineeringRecordedLoadSource source;
    QVector<EngineeringLoadSample> samples;
    bool validate(QString* error = nullptr) const;
    static bool capture(const BuildingLoadSeries&, const QString& objectId,
        const QString& geometryArtifactSha256, const QString& loadsArtifactSha256,
        EngineeringLoadSnapshot&, QString* error = nullptr);
    QByteArray encode(QString* error = nullptr) const;
    static bool decode(const QByteArray&, EngineeringLoadSnapshot&, QString* error = nullptr);
};

// Manifest bytes are exact, externally hashed. No circular manifest self-SHA.
// Artifact map keys are strict, flat package-relative file names, not origins.
struct EngineeringPackageBytes
{
    static constexpr qsizetype MaximumManifestBytes = 4 * 1024 * 1024;
    static constexpr quint64 MaximumPackageBytes = 128ULL * 1024 * 1024;
    QByteArray manifest;
    QMap<QString, QByteArray> artifacts;
    QString manifestSha256() const;
    bool validateEnvelope(QString* error = nullptr) const;
};

struct EngineeringRequest
{
    QString requestId, createdUtc, designSnapshotSha256, planBindingSha256;
    BuildingModel building;
    RfDesignProfile rfProfile;
    EngineeringDraft design; // Exactly one model/plan/object, captured values.
    QString structuralArtifactId;
    QMap<QString, QString> caseArtifactIds;
    QVector<EngineeringArtifact> artifacts;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringRequest&, QString* error = nullptr);
    bool validate(const EngineeringPackageBytes&, QString* error = nullptr) const;
    // No filesystem or provider. Exact admitted model bytes and owned snapshots.
    static bool capture(const QString& requestId, const QString& utc,
        const BuildingModel&, const RfDesignProfile&, const EngineeringDraft& oneObject,
        const QByteArray& admittedStructuralBytes,
        const QMap<QString, EngineeringLoadSnapshot>& snapshotsByCaseId,
        EngineeringRequest&, EngineeringPackageBytes&, QString* error = nullptr);
    QByteArray rowInputBindingSha256(const QString& combinationId, const QString& checkId) const;
};

struct EngineeringQuantity
{
    double value = std::numeric_limits<double>::quiet_NaN();
    QString units;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringQuantity&, QString* error = nullptr);
};
struct EngineeringGoverningSample
{
    QString caseBindingId;
    quint64 index = 0, completedStep = 0;
    double timeS = std::numeric_limits<double>::quiet_NaN();
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringGoverningSample&, QString* error = nullptr);
};
enum class EngineeringCheckStatus { Pass, Fail, NeedsInput, NotExecuted, NotApplicable };
QString engineeringStatusName(EngineeringCheckStatus);
struct EngineeringResultRow
{
    QString objectId, combinationId, checkId, methodId, methodVersion;
    QString inputBindingSha256, basisReferenceId, reason;
    QStringList clauses, missingInputIds, limitations, evidenceArtifactIds;
    EngineeringCheckStatus status = EngineeringCheckStatus::NotExecuted;
    std::optional<EngineeringQuantity> demand, resistance;
    std::optional<double> reportedUtilization;
    std::optional<EngineeringGoverningSample> governing;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringResultRow&, QString* error = nullptr);
};
struct EngineeringResult
{
    QString resultId, requestId, requestManifestSha256;
    QString providerId, providerName, providerVersion;
    std::optional<QString> declaredProviderBinarySha256; // Provenance, NOT execution proof.
    QString coverageStatus; // partial / complete = rows supplied, not successful checks.
    QVector<EngineeringResultRow> rows;
    QVector<EngineeringArtifact> artifacts;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonValue&, EngineeringResult&, QString* error = nullptr);
};
struct EngineeringCompleteness
{
    QStringList rowKeys; // Deterministic expected combination/check order.
    QBitArray passed, failed, needsInput, notExecuted, notApplicable;
    bool hasFailures = false;
    bool isComplete = false;
    bool allRequestedApplicablePassed = false; // Never overall RF compliance.
};

class EngineeringResultAdmission
{
public:
    static bool admit(const EngineeringPackageBytes& response,
        const EngineeringPackageBytes& exactRequest, EngineeringResult&,
        EngineeringCompleteness&, QString* error = nullptr);
};

// Windows x64 DRIVE_FIXED directory IO candidate. No ZIP/recursive cleanup.
// Semantic admission is separate: an envelope alone is not a checked result.
class EngineeringDirectoryPackage
{
public:
    static bool read(const QString& directory, EngineeringPackageBytes&,
        QString* error = nullptr, const LoadControl& control = {});
    static bool writeNew(const QString& destination, const EngineeringPackageBytes&,
        QString* error = nullptr, const LoadControl& control = {});
};
