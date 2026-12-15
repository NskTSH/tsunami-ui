#pragma once

#include "model/GaugeDefinition.h"
#include "model/ModelDraft.h"
#include "model/ProjectMountLease.h"
#include "model/RasterSource.h"
#include "model/RunnerProcessControl.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QThread>

#include <atomic>
#include <optional>
#include <functional>
#include <memory>

class WorkspaceDocument;
class SolverRunSourceSnapshot final
{
private:
    friend class SolverRunJob;
    SolverRunSourceSnapshot() = default;
    QStringList locators_;
    ProjectMountLeaseSet leases_;
};

struct SolverRunOptions
{
    // Required durable application root. Results live at runs/<runId> and the
    // application journal at solver-jobs/<runId>; there is no temporary fallback.
    QString applicationDataDirectory;
    QJsonObject requestedProfileJson;
    QString modelId, modelName;
    QList<GaugeDefinition> gauges;
    QString repeatedFrom;
    QJsonObject parameterSnapshot;
    QString bathymetryPath;
    RasterImportOptions rasterImport;
    // Full authoring state is retained by the owned project snapshot. Nondefault
    // legacy raster interpretation requires its matching source/import draft so
    // restoration and repeat cannot silently revert to automatic interpretation.
    std::optional<ModelDraft> modelDraft;
    QString canonicalConfigPath;
    QString libraryPath;
    QString requiredSolverId;
    QString requiredSolverVersion;
    QString runId;
    QString packageDirectory;
    // Legacy/editor preferences may override preparation's default interval.
    // Canonical RunConfig owns its output policy and must leave this unset.
    // Zero requests final-only output, rather than disabling all snapshots.
    std::optional<quint64> snapshotIntervalOverride;
    quint64 maximumMemoryBytes = 512ULL * 1024 * 1024;
    quint64 maximumStagingBytes = 64ULL * 1024 * 1024 * 1024;
    // The GUI never loads a provider. Direct mode is reserved for the owned
    // host process and bounded unit fixtures.
    bool isolatedProcess = true;
    QString hostExecutablePath; // Empty selects adjacent NskTshSolverHost.
    quint64 hardTimeoutSeconds = 24ULL * 60 * 60;
    int cancellationGraceMilliseconds = 2000;
    ProjectMountLeaseSet sourceLifetime;
    // Worker-created immutable retention for the exact locator set. This is
    // application-only lifetime state and is never serialized to a provider.
    std::shared_ptr<const SolverRunSourceSnapshot> retainedSources;
    // Application-private queued execution. All four fields are required
    // together; the host rechecks the recorded directory, native snapshot and
    // exact provider before using these arrays. No authoring re-preparation.
    QString queuedPreparedInputDirectory;
    QString queuedPreparedManifestSha256;
    QString queuedProviderSha256;
    quint32 queuedAbiVersion = 0;
    QString dispatcherAttemptDirectory;
    QString dispatcherIntentSha256;
    // Application-only dispatch observation. Never serialized into the host
    // request or public solver ABI. Failure stops this launch before solve.
    std::function<bool(const RunnerProcessIdentity&, QString*)> onHostStarted;
};

// The worker owns preparation, DLL lifetime and package staging. Getters are
// consumed only after finished/wait, and cancellation is cooperative.
class SolverRunJob : public QThread
{
    Q_OBJECT
public:
    explicit SolverRunJob(SolverRunOptions options, QObject* parent = nullptr);
    static WorkspaceDocument workspaceIntent(const SolverRunOptions& options, QString& admissionError);
    // Acquires native project leases on an application worker before handing
    // the immutable options to a GUI-owned SolverRunJob constructor.
    static bool retainSourcesForDispatch(SolverRunOptions& options, QString* error = nullptr);
    ~SolverRunJob() override;
    void cancel();
    bool succeeded() const { return succeeded_; }
    bool cancelled() const { return cancelled_; }
    QString errorString() const { return error_; }
    QString packageDirectory() const { return options_.packageDirectory; }
    QString runId() const { return options_.runId; }

signals:
    void runProgress(quint64 step, quint64 total, double timeSeconds);
    void runLog(const QString& text);

protected:
    void run() override;

private:
    SolverRunOptions options_;
    QString sourceAdmissionError_;
    std::atomic_bool cancelRequested_{false};
    bool succeeded_ = false;
    bool cancelled_ = false;
    QString error_;
    void runDirect();
    void runIsolated();
};
