#pragma once

#include "ProjectArchive.h"

// HDF5 stores the same immutable source bytes as the ZIP64 project container.
// It does not convert mesh/result payloads or change their existing bindings.
class Hdf5ProjectArchive
{
public:
    static bool isArchive(const QString& path);
    static bool write(const QString& destination, const QByteArray& workspaceBytes,
                      const QString& storageMode, const QList<ProjectArchiveFile>& files,
                      QString* error = nullptr, const LoadControl& control = {});
    static bool read(const QString& path, ProjectArchiveContents& output,
                     QString* error = nullptr, const LoadControl& control = {},
                     const QString& cacheBaseDirectory = {});
};
