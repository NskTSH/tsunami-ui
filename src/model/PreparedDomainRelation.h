#pragma once

#include "PreparedDomain.h"

#include <QByteArray>
#include <QJsonArray>
#include <memory>

// Existing canonical dependency file policy, shared with numeric admission.
// Worker-only; these functions perform filesystem I/O.
namespace PreparedDomainInputFiles {
bool safePath(const QString& path);
QString identity(const QString& path);
QString hashExact(const QString& path, const LoadControl& control);
bool validateCoastalAlias(const QJsonObject& configuration, const QString& rootPath,
    QString* error, const LoadControl& control);
}

// A worker-admitted relation between the declared canonical prepared ports and
// the actual existing PreparedDomain closure. It is NOT fresh original-source
// admission, a numeric snapshot, provider capability or a solver-ready flag.
class VerifiedPreparedDomainRelation final
{
public:
    static bool hasPreparedPorts(const QJsonObject& configuration);
    static QJsonArray preparedPorts(const QJsonObject& configuration);
    static std::shared_ptr<const VerifiedPreparedDomainRelation> load(
        const QJsonObject& canonical, QString* error = nullptr,
        const LoadControl& control = {}, const QString& builderManifest = {});

    const PreparedDomain& domain() const { return *domain_; }
    bool matchesConfiguration(const QJsonObject& canonical) const;
    // Worker-only. A relocated original locator is admitted only by the one
    // existing RasterSource reader matching original SHA/normalization; a
    // literal old manifest locator is never rewritten or treated as mounted.
    bool matchesAuthoring(const QJsonObject& domainDraft, QString* error = nullptr,
        const LoadControl& control = {}) const;
    // Private-construction immutable evidence for the EXACT bounded authoring
    // value, after worker source-relocation/geometry admission. The pure build
    // checks this digest; it cannot substitute a different model on the GUI.
    std::shared_ptr<const VerifiedPreparedDomainRelation> bindAuthoring(
        const QJsonObject& domainDraft, QString* error = nullptr,
        const LoadControl& control = {}) const;
    bool matchesAuthoringCapture(const QJsonObject& domainDraft) const;

    // Worker-only shared/legacy launch gate. A present builder draft requires
    // its actual current prepared artifact; clearing stale authoring evidence
    // cannot fall back to running an old derived raster as ordinary bathymetry.
    static bool requireCurrentAuthoring(const QJsonObject& domainDraft,
        const QJsonObject& canonical, const QString& selectedBathymetry,
        QString* error = nullptr, const LoadControl& control = {});

private:
    VerifiedPreparedDomainRelation() = default;
    std::shared_ptr<const PreparedDomain> domain_;
    QByteArray configurationSha256_, authoringSha256_;
};
