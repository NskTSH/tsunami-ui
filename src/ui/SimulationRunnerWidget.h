#pragma once

#include <QString>
#include <QStringList>
#include <QWidget>

#include <optional>

#include "model/RunRequest.h"
#include "model/RunDispatchClaim.h"
#include "model/RunnerProcessControl.h"

class QProcess;
class QPushButton;
class QProgressBar;
class QTextEdit;
class QLabel;
class QLineEdit;
class QListWidget;
class QTimer;
class RunSession;
class ParameterSet;
class RunTelemetry;
struct RunCatalogEntry;

class SimulationRunnerWidget : public QWidget
{
    Q_OBJECT

public:
    explicit SimulationRunnerWidget(QWidget* parent = nullptr);
    ~SimulationRunnerWidget() override;

    void setParameterSet(ParameterSet* params);
    void setInputPaths(const QString& parFilePath, const QString& bathymetryPath);
    void setSimulatorPath(const QString& path);

    RunSession* runSession() const { return session_; }

signals:
    void simulationFinished(bool success, const QString& outputDir,
                            const QString& runId);

public slots:
    void launch();
    void cancel();

private slots:
    void onProcessStarted();
    void onProcessOutput();
    void onProcessFinished(int exitCode);
    void onProcessError();

private:
    enum class ProcessStage { Idle, PreparingConfig, Running };

    void setupUI();
    void parseProgressLine(const QString& line);
    QString runsBaseDirectory() const;
    QString makeRunId() const;
    int bathymetryTypeForPath(const QString& path) const;
    RunToolchain discoverToolchain(const QString& backendHint) const;
    void startStage(ProcessStage stage, const QString& executable,
                    const QStringList& arguments);
    void finishLocalFailure(const QString& message, bool cancelled = false);
    void finalizeFromTerminalManifest(int processExitCode);
    bool writeCancellationRequest(QString* error = nullptr) const;
    void refreshHistoryAndRecovery();
    bool dispatchQueued(const RunCatalogEntry& entry);
    void applyTelemetry(const RunTelemetry& telemetry, const QString& mode);
    void cancelSelectedQueued();

    // Locate the production backend lazily (saved setting -> app-local
    // simulator/ -> $TSUNAMI_SIMULATOR_HOME -> sibling build -> PATH).
    // Returns an empty string if none is found; the UI still runs as a
    // standalone results viewer in that case.
    QString discoverSimulator() const;
    // Enable/disable the Launch button and update the status line based on
    // whether a valid simulator path is currently set.
    void updateLaunchState();

    ParameterSet* params_ = nullptr;
    RunSession* session_ = nullptr;
    QProcess* process_ = nullptr;
    ProcessStage processStage_ = ProcessStage::Idle;
    std::optional<RunRequest> activeRequest_;
    bool cancellationRequested_ = false;
    bool reattached_ = false;
    std::optional<RunnerProcessIdentity> reattachedProcess_;
    std::unique_ptr<RunDispatchClaim> dispatchClaim_;
    QString parFilePath_;
    QString bathymetryPath_;

    QLineEdit* simPathEdit_ = nullptr;
    QLineEdit* bathPathEdit_ = nullptr;
    QPushButton* browseBtn_ = nullptr;
    QPushButton* browseBathBtn_ = nullptr;
    QPushButton* launchBtn_ = nullptr;
    QPushButton* cancelBtn_ = nullptr;
    QPushButton* cancelQueuedBtn_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QTextEdit* logView_ = nullptr;
    QListWidget* historyList_ = nullptr;
    QTimer* historyTimer_ = nullptr;
    QLabel* statusLabel_ = nullptr;
};
