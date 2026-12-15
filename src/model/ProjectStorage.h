#pragma once

#include "ProjectArchive.h"
#include "WorkspaceDocument.h"

#include <QCoreApplication>
#include <array>

class ProjectAssetPromotion;

enum class ProjectStorageMode {
    ExternalLinks, EmbeddedInputs, EmbeddedAll,
    Hdf5EmbeddedInputs, Hdf5EmbeddedAll
};

// Exact bytes admitted from/published to one project file. Not workspace data:
// it stays in memory and cannot be supplied by a project container itself.
struct ProjectFileRevision
{
    QString path;
    qint64 size = -1;
    QString sha256;
    bool isValid() const;
};

struct ProjectStoragePlan
{
    QByteArray workspaceBytes;
    QList<ProjectArchiveFile> files;
    ProjectStorageMode mode = ProjectStorageMode::ExternalLinks;
    ProjectMountLeaseSet sourceLifetime;
    std::shared_ptr<ProjectAssetPromotion> promotion;
    WorkspaceDocument publishedDocument;
};

struct ProjectStorageDocument
{
    WorkspaceDocument document;
    ProjectStorageMode mode = ProjectStorageMode::ExternalLinks;
    bool migratedLegacy = false;
    QString assetDirectory;
    ProjectFileRevision revision;
    ProjectMountLeaseSet sourceLifetime;
};

// The grid and subdomains are inline. These are all file references in
// version 1. The archive collector and the renderer share this interpretation.
namespace HybridOverlayFormat {
inline constexpr qint64 MaximumDescriptionBytes = 1024 * 1024;
inline constexpr qint64 MaximumTableBytes = 512LL * 1024LL * 1024LL;
bool Decode(const QByteArray& bytes, const QString& path, QJsonObject& root, QString* error);
std::array<QString, 3> TablePaths(const QJsonObject& mesh);
}

class ProjectStorage
{
    Q_DECLARE_TR_FUNCTIONS(ProjectStorage)

public:
    static QString modeId(ProjectStorageMode mode);
    static bool sameFilePath(const QString& first, const QString& second);
    // Unique computational mesh descriptions that the selected storage mode links to.
    // Relative locators are resolved against the current project directory.
    static QStringList externalHybridOverlayLinks(const WorkspaceDocument& document,
        const QString& sourceProjectPath, ProjectStorageMode mode);
    static bool captureRevision(const QString& path, ProjectFileRevision& output,
                                QString* error = nullptr, const LoadControl& control = {});
    // Retain known workspace and registered canonical dependencies before a
    // path-only operation can outlive its originating project/document.
    static bool retainDocumentSources(const WorkspaceDocument& document,
                                      const QString& sourceProjectPath,
                                      ProjectMountLeaseSet& output,
                                      QString* error = nullptr, const LoadControl& control = {});
    // sourceProjectPath supplies the base for relative live references.
    // Embedded canonical configs relocate only registered input paths/aliases.
    // Prepared and terminal result manifests retain their original bytes.
    static bool prepare(const WorkspaceDocument& document, const QString& sourceProjectPath,
                        const QString& destination, ProjectStorageMode mode,
                        ProjectStoragePlan& output, QString* error = nullptr,
                        const LoadControl& control = {});
    // A supplied revision is checked under a destination lock and again before
    // atomic replacement. An omitted revision is an explicit export/Save As;
    // existing callers keep that policy. writtenRevision is assigned on success.
    static bool write(const ProjectStoragePlan& plan, const QString& destination,
                      QString* error = nullptr, const LoadControl& control = {},
                      const ProjectFileRevision& expectedRevision = {},
                      ProjectFileRevision* writtenRevision = nullptr);
    // Returned data paths are ordinary absolute filesystem paths. Absolute
    // machine settings from another OS remain literal for later reconfiguration.
    // External archive references are resolved against the container's parent;
    // embedded references against the persistent mount. The archive workspace
    // uses the reserved "external:" tag for its outside data references.
    static bool read(const QString& path, ProjectStorageDocument& output,
                     QString* error = nullptr, const LoadControl& control = {},
                     const QString& cacheBaseDirectory = {});
};
