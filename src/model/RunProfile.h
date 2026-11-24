#pragma once

#include <QJsonObject>
#include <QString>

struct RunRequest;

struct RunToolchain
{
    QString configExecutable;
    QString runnerExecutable;
    QString backendExecutable;
};

enum class RunInputMode { LegacyParameters, CanonicalConfig };
enum class RunEngine { SolverLibrary, CommandLine };

// Operator preferences only. Backend validation remains authoritative for a
// canonical RunConfig and for checkpoint/simulation compatibility.
struct RunProfile
{
    static constexpr int SchemaVersion = 2;

    RunEngine engine = RunEngine::SolverLibrary;
    QString solverLibraryPath;
    RunToolchain toolchain;
    RunInputMode inputMode = RunInputMode::LegacyParameters;
    QString canonicalConfigPath;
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
    quint64 gaugeSampleIntervalSteps = 1;

    // Empty tool paths are valid for a project used only to inspect results.
    QString validate() const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject& object, RunProfile* result,
                         QString* error = nullptr);
    void applyTo(RunRequest& request) const;
    static RunProfile fromRequest(const RunRequest& request);
};
