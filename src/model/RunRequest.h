#pragma once

#include "GaugeDefinition.h"
#include "LoadControl.h"
#include "RunProfile.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <memory>
#include <vector>

class ProjectAssetPromotion;

// Immutable UI-to-runner request. It records operator intent and translates it
// only into the public tsunami-config / tsunami-run CLIs; solver configuration
// semantics remain owned by the simulator repositories.
struct RunRequest
{
    static constexpr int SchemaVersion = 7;
    static constexpr int OldestSupportedSchemaVersion = 6;

    QString runId;
    QString modelId, modelName;
    QString requestDirectory;
    QString packageDirectory;
    QString legacyParametersPath;
    QString bathymetryPath;
    RunInputMode inputMode = RunInputMode::LegacyParameters;
    QString canonicalConfigPath;
    QString restartFromPackage;
    QList<GaugeDefinition> gauges;
    quint64 gaugeSampleIntervalSteps = 1;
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
    QStringList configValidationArguments() const;
    QStringList configDryRunArguments() const;
    QStringList runnerArguments() const;
    bool stageCanonicalConfig(QString* error = nullptr,
                              const QString& sourceDirectory = {}) const;
    // Mirror backend-admitted effective intent for truthful queue/history
    // metadata. Resource ceilings remain operator-owned runner arguments.
    bool applyEffectiveConfiguration(const QJsonObject& configuration,
                                     QString* error = nullptr);
    bool validateRestartParent(QString* error = nullptr,
                               const LoadControl& control = {}) const;
    // Host-only lifetime step. Call before staging/preflight; it never changes
    // an already validated staged configuration. Not part of schemas 6/7.
    // Pass the original directory when canonicalConfigPath is a raw snapshot
    // captured in the request directory with relative input paths.
    bool prepareDurableInputs(QString* error = nullptr,
                              const LoadControl& control = {},
                              const QString& canonicalSourceDirectory = {});
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject& object, RunRequest* result,
                         QString* error = nullptr);
    bool persist(QString* error) const;

private:
    std::vector<std::shared_ptr<ProjectAssetPromotion>> durablePromotions_;
};
