#pragma once

#include "model/EngineeringInterchange.h"
#include "model/ProjectMountLease.h"
#include <memory>

class BuildingLoadSeries;

// Worker-owned values. This receipt cannot be manufactured from caller hashes:
// openRecorded reads one verified terminal manifest and its admitted series.
struct EngineeringRecordedPackage final
{
    QString directory, runId, manifestSha256, geometryArtifactSha256, loadsArtifactSha256;
    std::shared_ptr<const BuildingLoadSeries> series;
    ProjectMountLeaseSet lifetime;
};

namespace EngineeringAssetIo {
// All functions below perform IO and MUST run off the application's owner thread.
// Returned bytes are owned, read once through a Windows no-write/no-delete handle.
bool readExact(const EngineeringAssetLocator&, quint64 maximum, QByteArray&,
               QString* error = nullptr, const LoadControl& control = {});
bool readSelectedModel(const QString& path, QByteArray&, QString* error = nullptr,
                       const LoadControl& control = {});
bool storeInput(const QByteArray& bytes, const QString& leaf, const QString& cacheBase,
                EngineeringAssetLocator&, ProjectMountLease& lifetime,
                QString* error = nullptr, const LoadControl& control = {});
std::shared_ptr<const EngineeringRecordedPackage> openRecorded(
    const QString& directory, const QString& expectedRunId,
    const QString& expectedManifestSha256, ProjectMountLeaseSet lifetime,
    QString* error = nullptr, const LoadControl& control = {});
}
