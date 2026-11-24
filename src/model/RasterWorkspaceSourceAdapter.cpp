#include "RasterWorkspaceSourceAdapter.h"

#include <utility>

namespace {
bool Fail(QString* error, const QString& message)
{ if (error) *error = message; return false; }
}

bool RasterWorkspaceSourceAdapter::capture(const QString& layerSourcePath,
    const WorkspaceSourceBinding& binding, const ProjectMountLeaseSet& lifetime,
    RasterSessionOpenRequest& output, QString* error)
{
    if (!binding.validate(error)) return false;
    if (binding.quantity != WorkspaceInputQuantity::BedElevation || !binding.terrain)
        return Fail(error, QStringLiteral("Only a typed bed-elevation source can enter the terrain session. Auxiliary inputs use their quantity-specific reader."));
    if (layerSourcePath.isEmpty() || layerSourcePath.size() > 32767 || layerSourcePath.contains(QChar::Null))
        return Fail(error, QStringLiteral("The source layer has no bounded captured locator."));
    RasterSessionOpenRequest candidate;
    candidate.locator = layerSourcePath;
    candidate.expectedSourceSha256 = binding.sourceSha256;
    candidate.expectedEncodedBytes = binding.encodedBytes;
    candidate.expectedMetadata = binding.terrain->metadata;
    candidate.importOptions = binding.terrain->metadata.importOptions;
    candidate.capturedLifetime = lifetime;
    output = std::move(candidate);
    return true;
}

bool RasterWorkspaceSourceAdapter::admitted(const RasterSourceSession& session,
    const QString& declaredHorizontalCrs, const QString& declaredVerticalDatum,
    WorkspaceSourceBinding& output, QString* error)
{
    const auto* descriptor = session.descriptor();
    if (!descriptor) return Fail(error, QStringLiteral("Open and admit the terrain source before creating its project binding."));
    WorkspaceSourceBinding candidate;
    candidate.quantity = WorkspaceInputQuantity::BedElevation;
    candidate.sourceSha256 = descriptor->source.sourceSha256;
    candidate.encodedBytes = descriptor->encodedBytes;
    candidate.format = descriptor->source.format;
    WorkspaceTerrainSource terrain;
    terrain.metadata = descriptor->source;
    terrain.horizontalCrs = declaredHorizontalCrs;
    terrain.verticalDatum = declaredVerticalDatum;
    candidate.terrain = std::move(terrain);
    if (!candidate.validate(error)) return false;
    output = std::move(candidate);
    return true;
}
