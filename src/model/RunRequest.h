#pragma once

#include <QString>
#include <QStringList>

struct RunToolchain
{
    QString configExecutable;
    QString runnerExecutable;
    QString backendExecutable;
};

// Immutable UI-to-runner request. It records operator intent and translates it
// only into the public tsunami-config / tsunami-run CLIs; solver configuration
// semantics remain owned by the simulator repositories.
struct RunRequest
{
    static constexpr int SchemaVersion = 6;

    QString runId;
    QString requestDirectory;
    QString packageDirectory;
    QString legacyParametersPath;
    QString bathymetryPath;
    RunToolchain toolchain;
    QString dispatcherExecutable;

    QString solverId = QStringLiteral("maccormack");
    QString solverVersion = QStringLiteral("1.0.0");
    QString executionMode = QStringLiteral("production");
    double maxCfl = 0.9;
    quint64 snapshotIntervalSteps = 1;
    bool saveVelocities = true;
    bool saveBathymetry = true;
    bool checkpointsEnabled = true;
    double checkpointIntervalSeconds = 300.0;
    quint64 minimumFreeBytes = 1024ULL * 1024ULL * 1024ULL;
    quint64 maximumStagingBytes = 64ULL * 1024ULL * 1024ULL * 1024ULL;
    quint64 maximumMemoryBytes = 32ULL * 1024ULL * 1024ULL * 1024ULL;
    quint64 hardTimeoutSeconds = 24ULL * 60ULL * 60ULL;

    QString configPath() const;
    QString cancellationPath() const;
    QString hostLockPath() const;
    QString runnerControlPath() const;
    QString dispatcherControlPath() const;
    QString dispatchLeasePath() const;
    QString dispatchOutcomePath() const;
    QString telemetryPath() const;
    QString requestDocumentPath() const;
    QString terminalManifestPath() const;

    QString validate() const;
    QString validateForDispatch() const;
    QStringList configArguments() const;
    QStringList runnerArguments() const;
    bool persist(QString* error) const;
};
