#pragma once

#include <QString>
#include <QStringList>
#include <QWidget>
#include <QPointer>

#include <optional>
#include <atomic>
#include <memory>
#include <functional>

#include "model/RunRequest.h"
#include "model/RunDispatchClaim.h"
#include "model/RunnerProcessControl.h"
#include "model/ProjectStorage.h"
#include "model/ModelDraft.h"
#include "model/RasterSource.h"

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
class RunProfileEditor;
class SolverRunJob;
class SolverQueueDispatch;
class SolverDispatchAttempt;
class QTreeWidget;
struct SolverRunOptions;
struct SolverModelPreflightResult;
template <class T> class QFutureWatcher;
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
    // Assignment never loads native code. Inspection is an explicit operator
    // action (Browse/Check Solver), separate from project restoration.
    bool setSolverLibraryPath(const QString& path, bool inspect = false, QString* error = nullptr);
    void setProjectInputsAvailable(bool available);
    // The project holds an accepted scenario; launching runs an immutable
    // snapshot of it that the window hands over in prepareLaunch.
    void setSharedScenarioAvailable(bool available);
    // The RunConfig of the current launch or model check (prepareLaunch only).
    void useScenarioSnapshot(const QString& path) { scenarioSnapshot_ = path; }
    // Why the window did not let a launch start (shown in the status line).
    void reportLaunchProblem(const QString& text);
    void setModelPreparationError(const QString& error);
    void setModelIdentity(const QString& id, const QString& name);
    void setModelDraft(const ModelDraft& draft);
    void invalidateModelCheck();
    void checkModel();
    void cancelModelCheck();
    bool isModelCheckBusy() const;
    QJsonObject modelCheckReport() const { return modelCheckReport_; }
    bool projectInputsAvailable() const { return projectInputsAvailable_; }
    void setRunProfile(const RunProfile& profile);
    RunProfile runProfile() const;
    void setGauges(const QList<GaugeDefinition>& gauges) { if (gauges_ != gauges) { gauges_ = gauges; invalidateModelCheck(); } }
    void setRepeatedFrom(const QString& runId) { repeatedFrom_ = runId; }
    bool hasActiveRun() const;
    bool solverQueueRunning() const { return solverQueueRunning_; }
    bool isHistoryRefreshBusy() const { return historySnapshotWatcher_ != nullptr; }
    bool prepareForClose(QWidget* dialogParent = nullptr);
    void abortPendingClose();

    RunSession* runSession() const { return session_; }

signals:
    // Synchronous owner-thread guard; receivers may save current scenario edits
    // or veto and supply leases for the accepted inputs. Connect directly and
    // never retain the pointers.
    void prepareLaunch(bool* allowed, ProjectMountLeaseSet* sourceLifetime);
    void runProfileChanged(const RunProfile& profile);
    void openResultRequested(const QString& packageDirectory, const QString& runId);
    void openVerifiedSolverResultRequested(const QString& packageDirectory, const QString& runId,
                                          const QString& expectedManifestSha256);
    void restoreRunInputsRequested(const QString& parametersPath, const QString& bathymetryPath);
    void restoreRunGaugesRequested(const QList<GaugeDefinition>& gauges);
    // Repeat with changes of a run with a parameter file: its profile and gauges
    // belong to the project only together with its inputs (all or nothing).
    void restoreRunRequested(const RunProfile& profile, const QList<GaugeDefinition>& gauges,
                             const QString& parametersPath, const QString& bathymetryPath);
    void solverRunDraftRequested(ProjectStorageDocument storage, const QString& repeatedFrom);
    void historyOperationFinished(bool success, const QString& selectionKey);
    void historySnapshotStarted();
    void historySnapshotFinished(bool success, const QString& diagnostic);
    void closeReady();
    void solverInspectionFinished(bool success, const QString& diagnostic);
    void modelCheckFinished(bool ready, const QString& diagnostic);
    void simulationFinished(bool success, const QString& outputDir,
                            const QString& runId, RunEngine engine = RunEngine::CommandLine);

public slots:
    void launch();
    void cancel();
    void enqueueSolverRun();
    void startSolverQueue();
    void pauseSolverQueue();

private slots:
    void onProcessStarted();
    void onProcessOutput();
    void onProcessFinished(int exitCode);
    void onProcessError();

private:
    enum class ProcessStage { Idle, PreparingConfig, Running };

    void setupUI();
    bool startSolverInspection(const QString& path, QString* error);
    SolverRunOptions solverOptions(ProjectMountLeaseSet sourceLifetime) const;
    // The selected profile, with the scenario snapshot of this launch as its RunConfig.
    RunProfile launchProfile() const;
    void showModelCheck(const QJsonObject& report);
    void launchSolverLibrary(ProjectMountLeaseSet sourceLifetime);
    void startSolverLibraryJob(SolverRunOptions options);
    void beginSolverDispatch(bool queued, SolverRunOptions options);
    void dispatchNextSolverRun();
    void cancelQueuePreparation();
    void finishSolverLibrary(SolverRunJob* job);
    void completeSolverLibrary(SolverRunJob* job, const QString& queueError = {});
    void abandonSolverDispatch(const std::shared_ptr<SolverQueueDispatch>& dispatch,
                               const std::shared_ptr<SolverDispatchAttempt>& lease);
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
    void requestHistoryRefresh(bool invalidate);
    void applyHistorySnapshot();
    void invalidateHistorySnapshot();
    QList<RunCatalogEntry> historyEntries() const;
    void updateHistoryActions();
    enum class HistoryOperation { Inspect, Recover, Repeat, OpenResult };
    struct HistoryOperationResult;
    void startHistoryOperation(HistoryOperation operation);
    void cancelHistoryOperation();
    bool dispatchQueued(const RunCatalogEntry& entry);
    void applyTelemetry(const RunTelemetry& telemetry, const QString& mode);
    void cancelSelectedQueued();
    void startPreflightStage(int stage);
    void readPreflightOutput();
    void finishPreflightStage(int exitCode);
    void failPreflight(const QString& error);
    void cancelPreflight();
    void repeatSelected(bool restart);
    void openSelectedResult();
    void openSelectedFolder(bool inputs);
    void completePendingClose();
    std::optional<RunCatalogEntry> selectedHistoryEntry() const;

    // Locate the production backend lazily (saved setting -> app-local
    // simulator/ -> $TSUNAMI_SIMULATOR_HOME -> sibling build -> PATH).
    // Returns an empty string if none is found; the UI still runs as a
    // standalone results viewer in that case.
    QString discoverSimulator() const;
    // Enable/disable the Launch button and update the status line based on
    // whether a valid simulator path is currently set.
    void updateLaunchState();
    RasterImportOptions selectedRasterImport() const;
    QString rasterLaunchError() const;
    QString modelLaunchError() const;

    ParameterSet* params_ = nullptr;
    RunSession* session_ = nullptr;
    QProcess* process_ = nullptr;
    QPointer<SolverRunJob> pluginJob_;
    struct QueuePreparationResult;
    struct QueueDispatchResult;
    struct QueueFinalizationResult;
    QFutureWatcher<QueuePreparationResult>* queuePreparationWatcher_ = nullptr;
    QFutureWatcher<QueueDispatchResult>* queueDispatchWatcher_ = nullptr;
    QFutureWatcher<QueueFinalizationResult>* queueFinalizationWatcher_ = nullptr;
    std::shared_ptr<std::atomic_bool> queuePreparationCancellation_, queueDispatchCancellation_;
    std::shared_ptr<SolverQueueDispatch> solverQueueDispatch_;
    std::shared_ptr<SolverDispatchAttempt> solverDispatchAttempt_;
    bool solverQueueRunning_ = false;
    qsizetype queuedSolverCount_ = 0;
    QPushButton* enqueueSolverBtn_ = nullptr;
    QPushButton* startSolverQueueBtn_ = nullptr;
    QPushButton* pauseSolverQueueBtn_ = nullptr;
    QPushButton* cancelQueuePreparationBtn_ = nullptr;
    QLabel* solverQueueStatus_ = nullptr;
    QString solverQueueDiagnostic_;
    struct LibraryCheckResult;
    QFutureWatcher<LibraryCheckResult>* inspectionWatcher_ = nullptr;
    std::shared_ptr<std::atomic_bool> inspectionCancellation_;
    QFutureWatcher<SolverModelPreflightResult>* modelCheckWatcher_ = nullptr;
    std::shared_ptr<std::atomic_bool> modelCheckCancellation_;
    QJsonObject modelCheckReport_;
    QString modelCheckFailure_;
    QString inspectedFailurePath_, inspectedFailure_;
    quint64 modelCheckGeneration_ = 0;
    QTreeWidget* modelCheckTree_ = nullptr;
    QPushButton* checkModelBtn_ = nullptr;
    QMetaObject::Connection parameterChangeConnection_;
    QFutureWatcher<HistoryOperationResult>* historyWatcher_ = nullptr;
    std::shared_ptr<std::atomic_bool> historyCancellation_;
    std::function<void()> deferredHistoryCompletion_;
    struct HistorySnapshotResult;
    QFutureWatcher<HistorySnapshotResult>* historySnapshotWatcher_ = nullptr;
    std::shared_ptr<std::atomic_bool> historySnapshotCancellation_;
    std::shared_ptr<const QList<RunCatalogEntry>> historyCache_;
    quint64 historySnapshotGeneration_ = 0;
    bool historyRefreshAgain_ = false;
    QString historySnapshotError_;
    QString historyContextKey_;
    bool closeDecisionPending_ = false;
    QString repeatedFrom_;
    ProcessStage processStage_ = ProcessStage::Idle;
    std::optional<RunRequest> activeRequest_;
    bool cancellationRequested_ = false;
    bool projectInputsAvailable_ = true;
    bool sharedScenarioAvailable_ = false;
    QString scenarioSnapshot_;
    bool reattached_ = false;
    std::optional<RunnerProcessIdentity> reattachedProcess_;
    std::unique_ptr<RunDispatchClaim> dispatchClaim_;
    QString parFilePath_;
    QString bathymetryPath_;
    RunProfileEditor* profileEditor_ = nullptr;
    QList<GaugeDefinition> gauges_;
    QString restartFromPackage_;
    QLabel* restartLabel_ = nullptr;
    QProcess* preflightProcess_ = nullptr;
    QTimer* preflightTimeout_ = nullptr;
    std::optional<RunRequest> pendingRequest_;
    int preflightStage_ = 0;
    QByteArray preflightOutput_;
    QByteArray preflightStdout_;
    struct PreflightPreparation;
    QFutureWatcher<PreflightPreparation>* preflightWatcher_ = nullptr;
    std::shared_ptr<std::atomic_bool> preflightCancellation_;
    QString preflightStopReason_;
    QTextEdit* preflightView_ = nullptr;
    QPushButton* cancelPreflightBtn_ = nullptr;
    bool updatingProfile_ = false;
    bool preparingLaunch_ = false;
    bool closeRequested_ = false;
    bool closeReadyEmitted_ = false;

    QLineEdit* simPathEdit_ = nullptr;
    QLabel* solverPathLabel_ = nullptr;
    QPushButton* inspectSolverBtn_ = nullptr;
    QLineEdit* bathPathEdit_ = nullptr;
    QPushButton* browseBtn_ = nullptr;
    QPushButton* browseBathBtn_ = nullptr;
    QPushButton* launchBtn_ = nullptr;
    QPushButton* cancelBtn_ = nullptr;
    QPushButton* cancelQueuedBtn_ = nullptr;
    QPushButton* repeatBtn_ = nullptr;
    QPushButton* inspectRunBtn_ = nullptr;
    QPushButton* recoverRunBtn_ = nullptr;
    QPushButton* cancelHistoryBtn_ = nullptr;
    QPushButton* openResultBtn_ = nullptr;
    QPushButton* restartBtn_ = nullptr;
    QPushButton* clearRestartBtn_ = nullptr;
    QLabel* closePolicyLabel_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QTextEdit* logView_ = nullptr;
    QListWidget* historyList_ = nullptr;
    QLabel* historyStatusLabel_ = nullptr;
    QTimer* historyTimer_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QLabel* buildingMethodLabel_ = nullptr;
    QString modelPreparationError_;
    QString modelId_, modelName_;
    std::optional<ModelDraft> modelDraft_;
};
