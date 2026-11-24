#pragma once

#include "RasterSourceSession.h"
#include "WorkspaceSourceBinding.h"

// Pure captured-value adapters. The canonical layer remains the sole locator;
// opaque Manning/mask/porosity assets cannot enter a terrain normalizer.
class RasterWorkspaceSourceAdapter final
{
public:
    static bool capture(const QString& layerSourcePath, const WorkspaceSourceBinding& binding,
        const ProjectMountLeaseSet& lifetime, RasterSessionOpenRequest& output, QString* error = nullptr);
    static bool admitted(const RasterSourceSession& session, const QString& declaredHorizontalCrs,
        const QString& declaredVerticalDatum, WorkspaceSourceBinding& output, QString* error = nullptr);
};
