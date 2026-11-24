#pragma once

#include "LoadControl.h"
#include "ProjectMountLease.h"

#include <QByteArray>
#include <QList>
#include <QString>

struct ProjectArchiveFile
{
    QString archivePath;
    QString sourcePath;
    QByteArray bytes;
    bool inMemory = false;
    QString expectedSha256;
};

struct ProjectArchiveContents
{
    QByteArray workspaceBytes;
    QString storageMode;
    // Private editable workspace. A model or task using directory paths must
    // retain mountLease; durable references are promoted before publication.
    QString directory;
    ProjectMountLease mountLease;
    // Hash/size of the exact source container already verified by read().
    QString sourceSha256;
    qint64 sourceSize = -1;
};

class ProjectArchive
{
public:
    static constexpr quint64 MaximumFileBytes = 16ULL * 1024 * 1024 * 1024;
    static constexpr quint64 MaximumTotalBytes = 64ULL * 1024 * 1024 * 1024;
    static constexpr int MaximumFiles = 20000;
    static constexpr qint64 MaximumManifestBytes = 8 * 1024 * 1024;

    static bool isArchive(const QString& path);
    static bool write(const QString& destination, const QByteArray& workspaceBytes,
                      const QString& storageMode, const QList<ProjectArchiveFile>& files,
                      QString* error = nullptr, const LoadControl& control = {});
    // A fresh persistent mount is published only after every entry verifies.
    // cacheBaseDirectory may be overridden by tests. Empty uses app cache.
    static bool read(const QString& path, ProjectArchiveContents& output,
                     QString* error = nullptr, const LoadControl& control = {},
                     const QString& cacheBaseDirectory = {});
};
