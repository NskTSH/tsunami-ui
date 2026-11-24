#pragma once

#include "LoadControl.h"

#include <QStringList>
#include <QJsonObject>
#include <memory>
#include <vector>

// Host-side lifetime only. No handle or filesystem operation crosses the
// public solver ABI. Copies share one durable process lease record.
class ProjectMountHandle final
{
public:
    ~ProjectMountHandle();
    QString rootDirectory() const;
    QString workspaceId() const;
    ProjectMountHandle(const ProjectMountHandle&) = delete;
    ProjectMountHandle& operator=(const ProjectMountHandle&) = delete;

private:
    friend class ProjectMountStore;
    ProjectMountHandle(QString storeDirectory, QString workspaceId, QString leaseName);
    QString storeDirectory_;
    QString workspaceId_;
    QString leaseName_;
};

using ProjectMountLease = std::shared_ptr<const ProjectMountHandle>;
using ProjectMountLeaseSet = std::vector<ProjectMountLease>;

class ProjectMountStore final
{
public:
    static constexpr quint64 DefaultQuotaBytes = 128ULL * 1024 * 1024 * 1024;
    static constexpr quint64 MaximumPayloadBytes = 64ULL * 1024 * 1024 * 1024 + 32ULL * 1024 * 1024;
    static constexpr quint64 WorkspaceOverheadBytes = 64ULL * 1024;
    static constexpr quint64 DiskReserveBytes = 64ULL * 1024 * 1024;

    // Always creates an independent editable payload directory. The marker and
    // process lease live outside rootDirectory(). No deduplication is performed.
    // Output arguments are unchanged on failure. Creation reserves payloadBytes
    // plus overhead against the persistent per-cache quota and real disk space.
    static bool beginPrivate(const QString& cacheBase, const QString& sourceSha256,
                             qint64 sourceSize, quint64 payloadBytes, const QString& codec,
                             ProjectMountLease& outLease, QString* error = nullptr,
                             const LoadControl& control = {});
    // Call only after the codec's complete byte/hash/source checks. Other
    // processes can retain paths only after this pending -> verified transition.
    static bool publishVerified(const ProjectMountLease& lease, QString* error = nullptr,
                                const LoadControl& control = {});
    // Acquires all managed roots before a path-only task is scheduled. Ordinary
    // unmanaged paths succeed without leases. Invalid ownership metadata,
    // expired or pending roots, and aliases into managed roots fail closed.
    // One record per distinct root is added.
    static bool retainPaths(const QStringList& paths, ProjectMountLeaseSet& outSet,
                            QString* error = nullptr, const LoadControl& control = {});
    // Empty outRoot means an ordinary unmanaged path. Recognized but invalid or
    // expired managed paths fail instead of being mistaken for external files.
    static bool managedRoot(const QString& path, QString& outRoot, QString* error = nullptr);
    // Drops only leases whose process is proven exited/reused, then retires
    // unleased owned roots. Unknown owners and unmarked legacy directories stay.
    // Actual trash traversal/deletion and ordinary last-release run off the GUI
    // thread. Durable project/CLI references must be promoted before publication.
    static bool reclaim(const QString& cacheBase, QString* error = nullptr,
                        const LoadControl& control = {});
    // Persistently changes the cache budget; does not evict a live workspace.
    // Also permits small deterministic quota tests without huge fixture files.
    static bool setQuotaBytes(const QString& cacheBase, quint64 quotaBytes,
                              QString* error = nullptr, const LoadControl& control = {});
    // Waits only for this process's queued release/trash tasks. A timeout never
    // authorizes deletion; a later reclaim can finish interrupted owned trash.
    static bool waitForCleanup(int timeoutMs);
    // Bounded, path-free telemetry only. It neither waits nor changes cleanup
    // policy; stage/task durations use this process's monotonic clock.
    static QJsonObject cleanupDiagnostics();
};
