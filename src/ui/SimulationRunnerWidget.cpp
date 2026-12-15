#include "SimulationRunnerWidget.h"
#include "RunProfileEditor.h"
#include "model/ApplicationStateRepository.h"
#include "model/RunSession.h"
#include "model/ParameterSet.h"
#include "model/ProjectAssetPromotion.h"
#include "model/RunCatalog.h"
#include "model/InstalledToolchainDiscovery.h"
#include "model/RunLifecycleControl.h"
#include "model/RunTelemetry.h"
#include "model/TerminalRunManifest.h"
#include "model/SolverRunStore.h"
#include "model/SolverRunQueue.h"
#include "model/SolverInputSnapshot.h"
#include "solver/SolverHostProtocol.h"
#include "solver/SolverModelPreflight.h"
#include "solver/SolverRunJob.h"

#include <QProcess>
#include <QPushButton>
#include <QProgressBar>
#include <QTextEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QTreeWidget>
#include <QJsonArray>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QFileDialog>
#include <QFileInfo>
#include <QRegularExpression>
#include <QDateTime>
#include <QMessageBox>
#include <QTimer>
#include <QCoreApplication>
#include <QDir>
#include <QDesktopServices>
#include <QFile>
#include <QFutureWatcher>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QSaveFile>
#include <QScrollArea>
#include <QJsonDocument>
#include <QSet>
#include <QMetaType>
#include <QUrl>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <exception>
#include <limits>
#include <utility>

namespace {

bool PersistDispatchOutcome(
    const RunRequest& request,
    const bool cancelled,
    const QString& code,
    QString* error = nullptr)
{
    const RunLifecycleWriteResult result =
        RunLifecycleControl::writeDispatchOutcome(request, cancelled, code);
    if (!result.succeeded && error) *error = result.error;
    return result.succeeded;
}

bool PersistCancellationRequest(const RunRequest& request, QString* error = nullptr)
{
    const RunLifecycleWriteResult result =
        RunLifecycleControl::requestCancellation(request);
    if (!result.succeeded && error) *error = result.error;
    return result.succeeded;
}

QString FormatBytes(const quint64 bytes)
{
    constexpr double Kibibyte = 1024.0;
    constexpr double Mebibyte = Kibibyte * 1024.0;
    constexpr double Gibibyte = Mebibyte * 1024.0;
    if (bytes >= static_cast<quint64>(Gibibyte))
        return QStringLiteral("%1 GiB").arg(bytes / Gibibyte, 0, 'f', 1);
    if (bytes >= static_cast<quint64>(Mebibyte))
        return QStringLiteral("%1 MiB").arg(bytes / Mebibyte, 0, 'f', 1);
    if (bytes >= static_cast<quint64>(Kibibyte))
        return QStringLiteral("%1 KiB").arg(bytes / Kibibyte, 0, 'f', 1);
    return QStringLiteral("%1 B").arg(bytes);
}

QString FormatDuration(const quint64 milliseconds)
{
    const quint64 totalSeconds = milliseconds / 1000U;
    if (totalSeconds >= 3600U) {
        return QStringLiteral("%1h %2m")
            .arg(totalSeconds / 3600U)
            .arg((totalSeconds % 3600U) / 60U);
    }
    if (totalSeconds >= 60U) {
        return QStringLiteral("%1m %2s")
            .arg(totalSeconds / 60U)
            .arg(totalSeconds % 60U);
    }
    return QStringLiteral("%1s").arg(totalSeconds);
}

QString TelemetryHistoryDetail(const RunTelemetry& telemetry)
{
    QString detail = telemetry.phase();
    if (telemetry.progressBasisPoints()) {
        detail += QStringLiteral(" %1%")
            .arg(*telemetry.progressBasisPoints() / 100.0, 0, 'f', 1);
    }
    detail += QStringLiteral(" %1").arg(telemetry.health());
    return detail;
}

QString RunHistoryStateText(const RunCatalogState state)
{
    switch (state) {
    case RunCatalogState::Queued: return SimulationRunnerWidget::tr("queued");
    case RunCatalogState::Preparing: return SimulationRunnerWidget::tr("preparing");
    case RunCatalogState::Active: return SimulationRunnerWidget::tr("active");
    case RunCatalogState::Cancelling: return SimulationRunnerWidget::tr("cancelling");
    case RunCatalogState::Completed: return SimulationRunnerWidget::tr("completed");
    case RunCatalogState::Failed: return SimulationRunnerWidget::tr("failed");
    case RunCatalogState::Cancelled: return SimulationRunnerWidget::tr("cancelled");
    case RunCatalogState::Interrupted: return SimulationRunnerWidget::tr("interrupted");
    case RunCatalogState::UnsupportedVersion: return SimulationRunnerWidget::tr("unsupported_version");
    case RunCatalogState::Corrupt: return SimulationRunnerWidget::tr("corrupt");
    }
    return SimulationRunnerWidget::tr("corrupt");
}

bool WritePreflightTranscript(const RunRequest& request, const QString& text)
{
    QSaveFile file(QDir(request.requestDirectory).filePath(QStringLiteral("preflight.log")));
    file.setDirectWriteFallback(false);
    const QByteArray bytes = text.toUtf8();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

} // namespace

struct SimulationRunnerWidget::HistoryOperationResult {
    bool success = false;
    QString error;
    SolverRunRecord record;
    QJsonObject prepared;
    ProjectStorageDocument inputs;
    std::optional<SolverQueuedRunRecord> queue;
    std::optional<SolverDispatcherRecord> dispatcher;
};
struct SimulationRunnerWidget::HistorySnapshotResult {
    QList<RunCatalogEntry> entries;
    QString error;
    quint64 generation = 0;
    bool cancelled = false;
};

struct SimulationRunnerWidget::QueuePreparationResult {
    bool success = false;
    SolverQueuedRunRecord record;
    QString error;
};
struct SimulationRunnerWidget::QueueDispatchResult {
    SolverRunOptions options;
    std::shared_ptr<SolverQueueDispatch> dispatch;
    std::shared_ptr<SolverDispatchAttempt> attempt;
    QString error;
};
struct SimulationRunnerWidget::QueueFinalizationResult { bool success = false; QString error; };

struct SimulationRunnerWidget::LibraryCheckResult {
    std::optional<SolverHostInspection> inspection;
    QString error;
};

struct SimulationRunnerWidget::PreflightPreparation {
    RunRequest request;
    QString error;
};

SimulationRunnerWidget::SimulationRunnerWidget(QWidget* parent)
    : QWidget(parent),
      session_(new RunSession(this)),
      process_(new QProcess(this))
{
    qRegisterMetaType<RunEngine>("RunEngine");
    setupUI();
    preflightProcess_ = new QProcess(this);
    preflightTimeout_ = new QTimer(this);
    preflightTimeout_->setSingleShot(true);
    connect(preflightProcess_, &QProcess::readyReadStandardOutput,
            this, &SimulationRunnerWidget::readPreflightOutput);
    connect(preflightProcess_, &QProcess::readyReadStandardError,
            this, &SimulationRunnerWidget::readPreflightOutput);
    connect(preflightProcess_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](const int code, QProcess::ExitStatus) { finishPreflightStage(code); });
    connect(preflightProcess_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            failPreflight(tr("Preflight tool could not start: %1").arg(preflightProcess_->errorString()));
    });
    connect(preflightTimeout_, &QTimer::timeout, this, [this] {
        failPreflight(tr("Configuration preflight exceeded its 120 second limit."));
    });

    connect(process_, &QProcess::started,
            this, &SimulationRunnerWidget::onProcessStarted);
    connect(process_, &QProcess::readyReadStandardOutput,
            this, &SimulationRunnerWidget::onProcessOutput);
    connect(process_, &QProcess::readyReadStandardError,
            this, &SimulationRunnerWidget::onProcessOutput);
    connect(process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) { onProcessFinished(code); });
    connect(process_, &QProcess::errorOccurred,
            this, [this](QProcess::ProcessError) { onProcessError(); });

    // Try to locate the simulator without requiring it: the UI is usable as a
    // standalone results viewer even when no simulator is installed.
    const QString sim = runProfile().engine == RunEngine::CommandLine ? discoverSimulator() : QString();
    if (!sim.isEmpty())
        simPathEdit_->setText(sim);
    updateLaunchState();
    historyTimer_ = new QTimer(this);
    connect(historyTimer_, &QTimer::timeout,this,[this]{requestHistoryRefresh(false);});
    historyTimer_->start(2000);
    refreshHistoryAndRecovery();
}

void SimulationRunnerWidget::setSimulatorPath(const QString& path)
{
    RunProfile profile = runProfile();
    profile.toolchain.backendExecutable = path.trimmed();
    setRunProfile(profile);
    updateLaunchState();
}

bool SimulationRunnerWidget::setSolverLibraryPath(const QString& path, const bool inspect, QString* error)
{
    if (error) error->clear();
    if (hasActiveRun()) {
        if (error) *error = tr("Wait for the active calculation before changing its solver.");
        return false;
    }
    RunProfile profile = runProfile();
    profile.engine = RunEngine::SolverLibrary;
    profile.solverLibraryPath = path.trimmed();
    if (inspect) {
        const QFileInfo module(profile.solverLibraryPath);
        if (!module.isFile() || module.isSymLink()) {
            if (error) *error = tr("Select an existing regular solver library file.");
            return false;
        }
    }
    setRunProfile(profile);
    emit runProfileChanged(profile);
    return !inspect || startSolverInspection(profile.solverLibraryPath, error);
}

bool SimulationRunnerWidget::startSolverInspection(const QString& path, QString* error)
{
    if (hasActiveRun()) {
        if (error) *error = tr("Wait for the active calculation or check to finish.");
        return false;
    }
    inspectionCancellation_ = std::make_shared<std::atomic_bool>(false);
    const auto cancellation = inspectionCancellation_;
    auto* watcher = new QFutureWatcher<LibraryCheckResult>(this);
    inspectionWatcher_ = watcher;
    connect(watcher, &QFutureWatcher<LibraryCheckResult>::finished, this, [this, watcher, path] {
        const auto result = watcher->result();
        if (inspectionWatcher_ != watcher) { watcher->deleteLater(); return; }
        inspectionWatcher_ = nullptr;
        const bool cancelled = inspectionCancellation_->load();
        inspectionCancellation_.reset();
        watcher->deleteLater();
        const auto profile = runProfile();
        const bool current = profile.engine == RunEngine::SolverLibrary &&
            ProjectStorage::sameFilePath(profile.solverLibraryPath, path);
        QString diagnostic = cancelled ? tr("Solver inspection cancelled.") : !current
            ? tr("Solver selection changed; the obsolete inspection was discarded.") : result.error;
        if (!cancelled && current && result.inspection) {
            inspectedFailurePath_.clear(); inspectedFailure_.clear();
            auto checked = profile;
            checked.solverId = result.inspection->id;
            checked.solverVersion = result.inspection->version;
            setRunProfile(checked);
            emit runProfileChanged(checked);
            diagnostic = tr("Solver %1 %2, ABI %3 checked in an isolated process.")
                .arg(checked.solverId, checked.solverVersion).arg(result.inspection->abiVersion);
        } else if (!cancelled && current) {
            inspectedFailurePath_ = path;
            inspectedFailure_ = diagnostic;
        }
        cancelBtn_->setEnabled(false);
        updateLaunchState();
        statusLabel_->setText(diagnostic);
        preflightView_->setPlainText(diagnostic);
        emit solverInspectionFinished(!cancelled && current && result.inspection.has_value(), diagnostic);
        completePendingClose();
    });
    updateLaunchState();
    statusLabel_->setText(tr("Checking solver identity and capabilities in an isolated process…"));
    cancelBtn_->setEnabled(true);
    watcher->setFuture(QtConcurrent::run([path, cancellation] {
        LibraryCheckResult result;
        result.inspection = SolverHostProtocol::inspect(path, &result.error, 5000, {},
            [cancellation] { return cancellation->load(); });
        return result;
    }));
    return true;
}

void SimulationRunnerWidget::setRunProfile(const RunProfile& profile)
{
    // Project changes also include camera and result selection. Reapplying an
    // identical valid profile must not discard unfinished numeric edits.
    if (profileEditor_->profile().toJson() == profile.toJson()) {
        updateLaunchState();
        return;
    }
    invalidateModelCheck();
    invalidateHistorySnapshot();
    if (!ProjectStorage::sameFilePath(profile.solverLibraryPath, profileEditor_->profile().solverLibraryPath)) {
        inspectedFailurePath_.clear(); inspectedFailure_.clear();
    }
    updatingProfile_ = true;
    profileEditor_->setProfile(profile);
    const QSignalBlocker blocker(simPathEdit_);
    simPathEdit_->setText(profile.engine == RunEngine::SolverLibrary
        ? profile.solverLibraryPath : profile.toolchain.backendExecutable);
    updatingProfile_ = false;
    updateLaunchState();
}

RunProfile SimulationRunnerWidget::runProfile() const
{
    return profileEditor_->profile();
}

bool SimulationRunnerWidget::hasActiveRun() const
{
    return inspectionWatcher_ || modelCheckWatcher_ || pluginJob_ || queuePreparationWatcher_ || queueDispatchWatcher_ || queueFinalizationWatcher_ || historyWatcher_ || pendingRequest_.has_value() || activeRequest_.has_value() ||
        process_->state() != QProcess::NotRunning ||
        (preflightProcess_ && preflightProcess_->state() != QProcess::NotRunning);
}

bool SimulationRunnerWidget::prepareForClose(QWidget* dialogParent)
{
    if (closeDecisionPending_) return false;
    if (!hasActiveRun()) {
        // MainWindow may still present its unsaved-project decision after an
        // idle admission. No passive snapshot may dispatch a successor there.
        solverQueueRunning_ = false;
        closeRequested_ = true;
        ++historySnapshotGeneration_;
        if(historySnapshotCancellation_)historySnapshotCancellation_->store(true);
        historyRefreshAgain_=false;
        updateLaunchState();
        return true;
    }
    if (closeRequested_) return false;
    QMessageBox dialog(QMessageBox::Question, tr("Close active simulation"),
        tr("This window owns an active calculation or data operation. Cancel it and close after it stops? "
           "Queued requests will remain available."), QMessageBox::NoButton,
        dialogParent ? dialogParent : this);
    auto* cancelAndClose = dialog.addButton(tr("Cancel Run and Close"), QMessageBox::DestructiveRole);
    dialog.addButton(tr("Keep Window Open"), QMessageBox::RejectRole);
    {
        const QScopedValueRollback<bool> deciding(closeDecisionPending_, true);
        dialog.exec();
    }
    const bool closing = dialog.clickedButton() == cancelAndClose;
    if (closing) {
        solverQueueRunning_ = false;
        closeRequested_ = true;
        ++historySnapshotGeneration_;if(historySnapshotCancellation_)historySnapshotCancellation_->store(true);historyRefreshAgain_=false;
        closeReadyEmitted_ = false;
        cancelPreflight();
        cancelQueuePreparation();
        cancel();
        completePendingClose();
    }
    if (deferredHistoryCompletion_) {
        auto complete = std::move(deferredHistoryCompletion_);
        deferredHistoryCompletion_ = {};
        QTimer::singleShot(0, this, std::move(complete));
    }
    return false;
}

void SimulationRunnerWidget::completePendingClose()
{
    if (!closeRequested_ || closeReadyEmitted_ || hasActiveRun()) return;
    closeReadyEmitted_ = true;
    QTimer::singleShot(0, this, [this] {
        if (closeRequested_) emit closeReady();
    });
}

void SimulationRunnerWidget::abortPendingClose()
{
    const bool wasClosing=closeRequested_;
    closeRequested_ = false;
    closeReadyEmitted_ = false;
    // Keep the durable queue paused after an abandoned close. Resuming it is
    // an explicit user operation, just as after reopening the application.
    if(wasClosing)refreshHistoryAndRecovery();
    updateLaunchState();
}

void SimulationRunnerWidget::setProjectInputsAvailable(const bool available)
{
    projectInputsAvailable_ = available;
    updateLaunchState();
}

void SimulationRunnerWidget::reportLaunchProblem(const QString& text)
{
    statusLabel_->setText(tr("Status: %1").arg(text));
}

void SimulationRunnerWidget::setSharedScenarioAvailable(const bool available)
{
    if (sharedScenarioAvailable_ == available) return;
    sharedScenarioAvailable_ = available;
    updateLaunchState();
}

void SimulationRunnerWidget::setupUI()
{
    auto* layout = new QVBoxLayout(this);

    // Simulator path
    auto* pathRow = new QHBoxLayout;
    solverPathLabel_ = new QLabel(tr("Solver library:"));
    pathRow->addWidget(solverPathLabel_);
    simPathEdit_ = new QLineEdit;
    simPathEdit_->setObjectName(QStringLiteral("solverLibraryPath"));
    simPathEdit_->setPlaceholderText(tr("Select a compatible solver library; preparation and viewing work without it..."));
    connect(simPathEdit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (profileEditor_ && !updatingProfile_) {
            auto profile = runProfile();
            if (profile.engine == RunEngine::SolverLibrary) profile.solverLibraryPath = text.trimmed();
            else profile.toolchain.backendExecutable = text.trimmed();
            profileEditor_->setProfile(profile);
            emit runProfileChanged(profile);
        }
        updateLaunchState();
    });
    pathRow->addWidget(simPathEdit_, 1);
    browseBtn_ = new QPushButton(tr("Browse..."));
    connect(browseBtn_, &QPushButton::clicked, this, [this]() {
        const bool library = runProfile().engine == RunEngine::SolverLibrary;
        QString path = QFileDialog::getOpenFileName(
            this, library ? tr("Select Solver Library") : tr("Select Simulator"), simPathEdit_->text(),
            library ? tr("Solver Libraries (*.dll *.so *.dylib);;All Files (*)") : tr("Executables (*.exe);;All Files (*)"));
        if (path.isEmpty()) return;
        if (library) {
            QString error;
            if (!setSolverLibraryPath(path, true, &error))
                QMessageBox::warning(this, tr("Solver Unavailable"), error);
        } else simPathEdit_->setText(path);
    });
    pathRow->addWidget(browseBtn_);
    inspectSolverBtn_ = new QPushButton(tr("Check Solver"));
    inspectSolverBtn_->setObjectName(QStringLiteral("inspectSolverLibraryButton"));
    connect(inspectSolverBtn_, &QPushButton::clicked, this, [this] {
        QString error;
        if (!setSolverLibraryPath(simPathEdit_->text(), true, &error))
            QMessageBox::warning(this, tr("Solver Unavailable"), error);
    });
    pathRow->addWidget(inspectSolverBtn_);
    layout->addLayout(pathRow);

    auto* bathRow = new QHBoxLayout;
    bathRow->addWidget(new QLabel(tr("Bathymetry:")));
    bathPathEdit_ = new QLineEdit;
    bathPathEdit_->setPlaceholderText(tr("Bathymetry prepared by the application (ASC, Z or HDF5)..."));
    connect(bathPathEdit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (bathymetryPath_ != text.trimmed()) invalidateModelCheck();
        bathymetryPath_ = text.trimmed();
        updateLaunchState();
    });
    bathRow->addWidget(bathPathEdit_, 1);
    browseBathBtn_ = new QPushButton(tr("Browse..."));
    connect(browseBathBtn_, &QPushButton::clicked, this, [this]() {
        QString path = QFileDialog::getOpenFileName(
            this, tr("Select Bathymetry"), QString(),
            tr("Grid Files (*.asc *.z *.h5 *.hdf5);;ASC Files (*.asc);;Z Files (*.z);;HDF5 Files (*.h5 *.hdf5);;All Files (*)"));
        if (!path.isEmpty())
            bathPathEdit_->setText(path);
    });
    bathRow->addWidget(browseBathBtn_);
    layout->addLayout(bathRow);

    profileEditor_ = new RunProfileEditor(this);
    auto* profileToggle = new QPushButton(tr("Run Profile — Input, Output, Checkpoints and Limits"), this);
    profileToggle->setCheckable(true);
    profileToggle->setObjectName(QStringLiteral("toggleRunProfileButton"));
    layout->addWidget(profileToggle);
    auto* profileScroll = new QScrollArea(this);
    profileScroll->setWidgetResizable(true);
    profileScroll->setWidget(profileEditor_);
    profileScroll->setMinimumHeight(160);
    profileScroll->setMaximumHeight(280);
    profileScroll->setVisible(false);
    connect(profileToggle, &QPushButton::toggled, profileScroll, &QWidget::setVisible);
    layout->addWidget(profileScroll);
    buildingMethodLabel_ = new QLabel(this);
    buildingMethodLabel_->setObjectName(QStringLiteral("buildingRunMethod"));
    buildingMethodLabel_->setWordWrap(true);
    layout->addWidget(buildingMethodLabel_);
    connect(profileEditor_, &RunProfileEditor::profileChanged, this, [this](const RunProfile& profile) {
        if (updatingProfile_) return;
        invalidateModelCheck();
        const QSignalBlocker blocker(simPathEdit_);
        simPathEdit_->setText(profile.engine == RunEngine::SolverLibrary
            ? profile.solverLibraryPath : profile.toolchain.backendExecutable);
        emit runProfileChanged(profile);
        updateLaunchState();
    });
    connect(profileEditor_, &RunProfileEditor::validityChanged,
            this, [this] { updateLaunchState(); });
    restartLabel_ = new QLabel(tr("New run (no restart parent)"), this);
    restartLabel_->setWordWrap(true);
    layout->addWidget(restartLabel_);
    clearRestartBtn_ = new QPushButton(tr("Clear Restart Parent"), this);
    connect(clearRestartBtn_, &QPushButton::clicked, this, [this] {
        if (pendingRequest_) return;
        restartFromPackage_.clear();
        restartLabel_->setText(tr("New run (no restart parent)"));
    });
    layout->addWidget(clearRestartBtn_);

    // Control buttons
    auto* btnRow = new QHBoxLayout;
    launchBtn_ = new QPushButton(tr("Queue Simulation"));
    launchBtn_->setObjectName(QStringLiteral("launchSimulationButton"));
    connect(launchBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::launch);
    btnRow->addWidget(launchBtn_);

    cancelBtn_ = new QPushButton(tr("Cancel"));
    cancelBtn_->setObjectName(QStringLiteral("cancelSimulationButton"));
    cancelBtn_->setEnabled(false);
    connect(cancelBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::cancel);
    btnRow->addWidget(cancelBtn_);

    cancelQueuedBtn_ = new QPushButton(tr("Cancel Selected Queued"));
    cancelQueuedBtn_->setObjectName(QStringLiteral("cancelSelectedQueuedButton"));
    cancelQueuedBtn_->setEnabled(false);
    connect(cancelQueuedBtn_, &QPushButton::clicked,
            this, &SimulationRunnerWidget::cancelSelectedQueued);
    btnRow->addWidget(cancelQueuedBtn_);

    cancelPreflightBtn_ = new QPushButton(tr("Cancel Preflight"), this);
    cancelPreflightBtn_->setObjectName(QStringLiteral("cancelPreflightButton"));
    cancelPreflightBtn_->setEnabled(false);
    connect(cancelPreflightBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::cancelPreflight);
    btnRow->addWidget(cancelPreflightBtn_);

    btnRow->addStretch();
    layout->addLayout(btnRow);

    auto* solverQueueRow = new QGridLayout;
    enqueueSolverBtn_ = new QPushButton(tr("Add to DLL queue"));
    enqueueSolverBtn_->setObjectName(QStringLiteral("enqueueSolverRunButton"));
    connect(enqueueSolverBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::enqueueSolverRun);
    solverQueueRow->addWidget(enqueueSolverBtn_, 0, 0);
    startSolverQueueBtn_ = new QPushButton(tr("Start DLL queue"));
    startSolverQueueBtn_->setObjectName(QStringLiteral("startSolverQueueButton"));
    connect(startSolverQueueBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::startSolverQueue);
    solverQueueRow->addWidget(startSolverQueueBtn_, 1, 0);
    pauseSolverQueueBtn_ = new QPushButton(tr("Pause after current"));
    pauseSolverQueueBtn_->setObjectName(QStringLiteral("pauseSolverQueueButton"));
    connect(pauseSolverQueueBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::pauseSolverQueue);
    solverQueueRow->addWidget(pauseSolverQueueBtn_, 1, 1);
    cancelQueuePreparationBtn_ = new QPushButton(tr("Cancel queue preparation"));
    cancelQueuePreparationBtn_->setObjectName(QStringLiteral("cancelQueuePreparationButton"));
    connect(cancelQueuePreparationBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::cancelQueuePreparation);
    solverQueueRow->addWidget(cancelQueuePreparationBtn_, 0, 1);
    layout->addLayout(solverQueueRow);
    solverQueueStatus_ = new QLabel;
    solverQueueStatus_->setObjectName(QStringLiteral("solverQueueStatus"));
    solverQueueStatus_->setWordWrap(true);
    layout->addWidget(solverQueueStatus_);

    // Status and progress
    statusLabel_ = new QLabel(tr("Status: Idle"));
    statusLabel_->setObjectName(QStringLiteral("simulationStatus"));
    layout->addWidget(statusLabel_);

    progressBar_ = new QProgressBar;
    progressBar_->setRange(0, 100);
    progressBar_->setValue(0);
    layout->addWidget(progressBar_);

    layout->addWidget(new QLabel(tr("Run queue and history:")));
    historyList_ = new QListWidget;
    historyList_->setObjectName(QStringLiteral("runHistoryList"));
    historyList_->setMaximumHeight(140);
    connect(historyList_, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem* current) {
        Q_UNUSED(current);
        updateHistoryActions();
    });
    layout->addWidget(historyList_);
    historyStatusLabel_=new QLabel(tr("History is loading…"));
    historyStatusLabel_->setObjectName(QStringLiteral("historySnapshotStatus"));historyStatusLabel_->setWordWrap(true);layout->addWidget(historyStatusLabel_);

    auto* historyActions = new QHBoxLayout;
    auto addHistoryAction = [this, &historyActions](const QString& title, auto action) {
        auto* button = new QPushButton(title, this);
        connect(button, &QPushButton::clicked, this, action);
        historyActions->addWidget(button);
        return button;
    };
    openResultBtn_ = addHistoryAction(tr("Open Result"), [this] { openSelectedResult(); });
    openResultBtn_->setObjectName(QStringLiteral("openHistoryResultButton"));
    addHistoryAction(tr("Inputs Folder"), [this] { openSelectedFolder(true); });
    addHistoryAction(tr("Diagnostics Folder"), [this] { openSelectedFolder(false); });
    repeatBtn_ = addHistoryAction(tr("Repeat with Changes"), [this] { repeatSelected(false); });
    repeatBtn_->setObjectName(QStringLiteral("repeatRunButton"));
    restartBtn_ = addHistoryAction(tr("Restart from Checkpoint"), [this] { repeatSelected(true); });
    restartBtn_->setObjectName(QStringLiteral("restartRunButton"));
    layout->addLayout(historyActions);
    historyActions = new QHBoxLayout;
    inspectRunBtn_ = addHistoryAction(tr("Inspect Run"), [this] { startHistoryOperation(HistoryOperation::Inspect); });
    inspectRunBtn_->setObjectName(QStringLiteral("inspectRunButton"));
    recoverRunBtn_ = addHistoryAction(tr("Recover Interrupted Run"), [this] { startHistoryOperation(HistoryOperation::Recover); });
    recoverRunBtn_->setObjectName(QStringLiteral("recoverRunButton"));
    cancelHistoryBtn_ = addHistoryAction(tr("Cancel History Operation"), [this] { cancelHistoryOperation(); });
    cancelHistoryBtn_->setObjectName(QStringLiteral("cancelHistoryOperationButton"));
    auto* refreshHistory = addHistoryAction(tr("Refresh History"), [this] { refreshHistoryAndRecovery(); });
    refreshHistory->setObjectName(QStringLiteral("refreshRunHistoryButton"));
    layout->addLayout(historyActions);
    closePolicyLabel_ = new QLabel(this);
    closePolicyLabel_->setWordWrap(true);
    layout->addWidget(closePolicyLabel_);

    layout->addWidget(new QLabel(tr("Configuration validation, effective config and diagnostics:"), this));
    preflightView_ = new QTextEdit(this);
    preflightView_->setObjectName(QStringLiteral("runPreflightDiagnostics"));
    preflightView_->setReadOnly(true);
    preflightView_->setMaximumHeight(180);
    layout->addWidget(preflightView_);

    checkModelBtn_ = new QPushButton(tr("Check Model and Solver"), this);
    checkModelBtn_->setObjectName(QStringLiteral("checkModelSolverButton"));
    connect(checkModelBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::checkModel);
    layout->addWidget(checkModelBtn_);
    modelCheckTree_ = new QTreeWidget(this);
    modelCheckTree_->setObjectName(QStringLiteral("modelSolverPreflightReport"));
    modelCheckTree_->setHeaderLabels({tr("Check"), tr("State"), tr("Details")});
    modelCheckTree_->setMaximumHeight(200);
    modelCheckTree_->setVisible(false);
    layout->addWidget(modelCheckTree_);

    // Log view
    logView_ = new QTextEdit;
    logView_->setReadOnly(true);
    logView_->setFont(QFont("Consolas", 9));
    layout->addWidget(logView_, 1);
}

void SimulationRunnerWidget::setParameterSet(ParameterSet* params)
{
    QObject::disconnect(parameterChangeConnection_);
    params_ = params;
    if (params_) parameterChangeConnection_ = connect(params_, &ParameterSet::parameterChanged,
        this, &SimulationRunnerWidget::invalidateModelCheck);
    invalidateModelCheck();
    updateLaunchState();
}

SimulationRunnerWidget::~SimulationRunnerWidget()
{
    closeRequested_ = true;
    solverQueueRunning_ = false;
    ++historySnapshotGeneration_;
    if(historySnapshotWatcher_){
        historySnapshotCancellation_->store(true);disconnect(historySnapshotWatcher_,nullptr,this,nullptr);
        delete historySnapshotWatcher_;historySnapshotWatcher_=nullptr;
        // This metadata-only worker owns captured paths/token, never this.
        // Destruction neither waits for it nor performs its filesystem work.
    }
    if (queuePreparationWatcher_) {
        queuePreparationCancellation_->store(true);
        disconnect(queuePreparationWatcher_, nullptr, this, nullptr);
        queuePreparationWatcher_->future().waitForFinished();
        delete queuePreparationWatcher_;
        queuePreparationWatcher_ = nullptr;
    }
    if (queueDispatchWatcher_) {
        queueDispatchCancellation_->store(true);
        disconnect(queueDispatchWatcher_, nullptr, this, nullptr);
        queueDispatchWatcher_->future().waitForFinished();
        const auto result = queueDispatchWatcher_->result();
        if (result.dispatch || result.attempt) {
            auto cleanup = QtConcurrent::run([result] {QString ignored;if(result.dispatch)result.dispatch->cancelBeforeStart(&ignored);if(result.attempt)result.attempt->revokeBeforeStart(&ignored);});
            cleanup.waitForFinished();
        }
        delete queueDispatchWatcher_;
        queueDispatchWatcher_ = nullptr;
    }
    if (queueFinalizationWatcher_) {
        disconnect(queueFinalizationWatcher_, nullptr, this, nullptr);
        queueFinalizationWatcher_->future().waitForFinished();
        delete queueFinalizationWatcher_;
        queueFinalizationWatcher_ = nullptr;
    }
    if (inspectionWatcher_) {
        inspectionCancellation_->store(true);
        disconnect(inspectionWatcher_, nullptr, this, nullptr);
        inspectionWatcher_->future().waitForFinished();
        delete inspectionWatcher_;
        inspectionWatcher_ = nullptr;
    }
    if (modelCheckWatcher_) {
        modelCheckCancellation_->store(true);
        disconnect(modelCheckWatcher_, nullptr, this, nullptr);
        modelCheckWatcher_->future().waitForFinished();
        delete modelCheckWatcher_;
        modelCheckWatcher_ = nullptr;
    }
    deferredHistoryCompletion_ = {};
    if (historyWatcher_) {
        historyCancellation_->store(true);
        disconnect(historyWatcher_, nullptr, this, nullptr);
        historyWatcher_->future().waitForFinished();
        delete historyWatcher_;
        historyWatcher_ = nullptr;
    }
    if (pluginJob_) {
        auto* job = pluginJob_.data();
        disconnect(job, nullptr, this, nullptr);
        job->cancel();
        job->wait();
        if (solverQueueDispatch_ || solverDispatchAttempt_) {
            const auto dispatch = solverQueueDispatch_; const auto lease = solverDispatchAttempt_;
            auto cleanup = QtConcurrent::run([dispatch,lease] {QString ignored;if(dispatch)dispatch->finish(&ignored);if(lease)lease->finish(&ignored);});
            cleanup.waitForFinished();
        }
        delete job;
    }
    solverQueueDispatch_.reset();
    solverDispatchAttempt_.reset();
    if (preflightWatcher_) {
        preflightCancellation_->store(true);
        disconnect(preflightWatcher_, nullptr, this, nullptr);
        preflightWatcher_->future().waitForFinished();
        delete preflightWatcher_;
        preflightWatcher_ = nullptr;
    }
    disconnect(preflightProcess_, nullptr, this, nullptr);
    if (preflightProcess_->state() != QProcess::NotRunning) {
        preflightProcess_->kill();
        preflightProcess_->waitForFinished(3000);
    }
    if (reattached_ && activeRequest_) {
        // Preserve the cooperative checkpoint path first, then enforce the
        // product's no-orphan policy against the authenticated process identity.
        writeCancellationRequest();
        if (reattachedProcess_ &&
            !RunnerProcessControl::waitForFinished(*reattachedProcess_, 3000)) {
            RunnerProcessControl::terminate(*reattachedProcess_, 70U);
            RunnerProcessControl::waitForFinished(*reattachedProcess_, 3000);
        }
        return;
    }
    if (process_->state() == QProcess::NotRunning)
        return;
    if (processStage_ == ProcessStage::Running)
        writeCancellationRequest();
    else
        process_->terminate();
    if (!process_->waitForFinished(3000)) {
        process_->kill();
        process_->waitForFinished(3000);
    }
}

void SimulationRunnerWidget::setInputPaths(const QString& parFilePath, const QString& bathymetryPath)
{
    if (parFilePath_ != parFilePath || bathymetryPath_ != bathymetryPath) invalidateModelCheck();
    parFilePath_ = parFilePath;
    bathymetryPath_ = bathymetryPath;
    if (bathPathEdit_ && bathPathEdit_->text() != bathymetryPath_)
        bathPathEdit_->setText(bathymetryPath_);
    if (!parFilePath_.isEmpty())
        session_->setParFilePath(parFilePath_);
    updateLaunchState();
}

void SimulationRunnerWidget::launch()
{
    if (inspectionWatcher_ || modelCheckWatcher_ || queuePreparationWatcher_ || queueDispatchWatcher_) return;
    if (preparingLaunch_) return;
    if (pluginJob_ || historyWatcher_) {
        updateLaunchState();
        return;
    }
    const QScopedValueRollback<bool> preparing(preparingLaunch_, true);
    // A scenario snapshot belongs to this launch only.
    scenarioSnapshot_.clear();
    const auto forgetSnapshot = qScopeGuard([this] { scenarioSnapshot_.clear(); });
    bool allowed = true;
    ProjectMountLeaseSet sourceLifetime;
    emit prepareLaunch(&allowed, &sourceLifetime);
    if (!allowed) return;
    if (!modelPreparationError_.isEmpty() || !modelLaunchError().isEmpty() || !rasterLaunchError().isEmpty()) {
        updateLaunchState();
        return;
    }
    // Saving a new scenario can change its path and the selected profile.
    const RunProfile profile = launchProfile();
    if (profile.engine == RunEngine::SolverLibrary) {
        launchSolverLibrary(std::move(sourceLifetime));
        return;
    }
    const bool canonical = profile.inputMode == RunInputMode::CanonicalConfig;
    if (closeRequested_ || pluginJob_ || historyWatcher_ || pendingRequest_ || preflightProcess_->state() != QProcess::NotRunning ||
        !profileEditor_->isValid() || (!canonical && !projectInputsAvailable_)) {
        updateLaunchState();
        return;
    }
    const QString backendPath = simPathEdit_->text().trimmed();
    if (!canonical && !params_) {
        QMessageBox::warning(this, tr("Error"), tr("No parameter set is selected."));
        return;
    }
    const QString bathPath = bathymetryPath_.trimmed();
    if (!canonical && bathPath.isEmpty()) {
        QMessageBox::warning(this, tr("Error"), tr("Please select a bathymetry file."));
        return;
    }
    if (!canonical && !QFileInfo::exists(bathPath)) {
        QMessageBox::warning(this, tr("Error"), tr("Bathymetry file not found: %1").arg(bathPath));
        return;
    }
    const int bathType = bathymetryTypeForPath(bathPath);
    if (!canonical && bathType < 0) {
        QMessageBox::warning(this, tr("Error"),
            tr("Unsupported bathymetry extension for %1. Use .asc or .z.").arg(bathPath));
        return;
    }

    const QString runId = makeRunId();
    const QString base = runsBaseDirectory();
    const QString requestDirectory =
        QDir(base).filePath(QStringLiteral("requests/") + runId);
    const QString packageDirectory =
        QDir(base).filePath(QStringLiteral("runs/") + runId);
    QString admissionError;
    QString managedDestination;
    if (!ProjectAssetPromotion::validatePath(requestDirectory, true, &admissionError) ||
        !ProjectAssetPromotion::validatePath(packageDirectory, true, &admissionError) ||
        !ProjectMountStore::managedRoot(base, managedDestination, &admissionError) || !managedDestination.isEmpty()) {
        statusLabel_->setText(tr("Status: Cannot use durable run storage. %1").arg(admissionError));
        return;
    }
    if (!QDir().mkpath(QFileInfo(requestDirectory).absolutePath()) || !QDir().mkdir(requestDirectory)) {
        QMessageBox::warning(
            this, tr("Error"),
            tr("Cannot create request directory: %1").arg(requestDirectory));
        return;
    }
    QFile marker(QDir(requestDirectory).filePath(QStringLiteral("ui-preflight.pending")));
    const QByteArray markerBytes("NSKTSH-UI-PREFLIGHT-V1\n");
    if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) || marker.write(markerBytes) != markerBytes.size()) {
        QMessageBox::warning(this, tr("Error"), tr("Cannot create the private preflight marker: %1").arg(marker.errorString()));
        return;
    }
    marker.close();
    const QString runParPath =
        QDir(requestDirectory).filePath(QStringLiteral("scenario.par"));
    QString snapshotError;
    if (!canonical && !params_->saveRunFile(runParPath, bathType, &snapshotError)) {
        QMessageBox::warning(
            this, tr("Error"),
            tr("Cannot write immutable run parameter snapshot: %1\n%2")
                .arg(runParPath, snapshotError));
        return;
    }

    RunRequest request;
    profile.applyTo(request);
    request.runId = runId;
    request.requestDirectory = QFileInfo(requestDirectory).absoluteFilePath();
    request.packageDirectory = QFileInfo(packageDirectory).absoluteFilePath();
    request.legacyParametersPath = canonical ? QString() : QFileInfo(runParPath).absoluteFilePath();
    request.bathymetryPath = canonical ? QString() : QFileInfo(bathPath).absoluteFilePath();
    const auto discovered = discoverToolchain(backendPath);
    if (request.toolchain.configExecutable.isEmpty()) request.toolchain.configExecutable = discovered.configExecutable;
    if (request.toolchain.runnerExecutable.isEmpty()) request.toolchain.runnerExecutable = discovered.runnerExecutable;
    if (request.toolchain.backendExecutable.isEmpty()) request.toolchain.backendExecutable = discovered.backendExecutable;
    request.gauges = canonical ? QList<GaugeDefinition>{} : gauges_;
    request.restartFromPackage = restartFromPackage_;
    request.dispatcherExecutable = QFileInfo(
        QCoreApplication::applicationFilePath()).absoluteFilePath();
    const QString validationError = request.validate();
    if (!validationError.isEmpty()) {
        QMessageBox::warning(
            this, tr("Run request rejected"), validationError);
        return;
    }
    ProjectMountLeaseSet retained;
    if (!ProjectMountStore::retainPaths({request.canonicalConfigPath, request.bathymetryPath,
            request.restartFromPackage}, retained, &admissionError)) {
        statusLabel_->setText(tr("Status: Cannot retain run inputs. %1").arg(admissionError));
        return;
    }
    sourceLifetime.insert(sourceLifetime.end(), retained.begin(), retained.end());
    pendingRequest_ = request;
    preflightStopReason_.clear();
    preflightView_->clear();
    preflightOutput_.clear();
    cancelPreflightBtn_->setEnabled(true);
    profileEditor_->setEnabled(false);
    updateLaunchState();
    preflightStage_ = -1;
    preflightCancellation_ = std::make_shared<std::atomic_bool>(false);
    const auto cancellation = preflightCancellation_;
    preflightView_->append(tr("Preparing durable run inputs and checking restart data..."));
    statusLabel_->setText(tr("Status: Preparing run inputs %1").arg(runId));
    auto* watcher = new QFutureWatcher<PreflightPreparation>(this);
    preflightWatcher_ = watcher;
    connect(watcher, &QFutureWatcher<PreflightPreparation>::finished, this, [this, watcher, canonical] {
        auto prepared = watcher->result();
        preflightWatcher_ = nullptr;
        preflightCancellation_.reset();
        watcher->deleteLater();
        if (!preflightStopReason_.isEmpty() || !prepared.error.isEmpty()) {
            failPreflight(prepared.error);
            return;
        }
        pendingRequest_ = std::move(prepared.request);
        startPreflightStage(canonical ? 0 : 1);
    });
    watcher->setFuture(QtConcurrent::run([request = std::move(request), cancellation,
            sourceLifetime = std::move(sourceLifetime), canonical]() mutable {
        PreflightPreparation result{std::move(request), {}};
        LoadControl control;
        control.cancelled = [cancellation] { return cancellation->load(); };
        QString canonicalSourceDirectory;
        if (canonical) {
            const auto sourcePath = result.request.canonicalConfigPath;
            if (!ProjectAssetPromotion::validatePath(sourcePath, false, &result.error)) return result;
            canonicalSourceDirectory = QFileInfo(sourcePath).absolutePath();
            QFile source(sourcePath);
            if (!source.open(QIODevice::ReadOnly)) { result.error = source.errorString(); return result; }
            constexpr qint64 MaximumConfigBytes = 4LL * 1024LL * 1024LL;
            QByteArray bytes;
            if (!LoadIo::ReadDocument(source, MaximumConfigBytes, bytes, control, QStringLiteral("cli_config_capture"))) {
                result.error = control.isCancelled() ? tr("Preflight cancelled.") : tr("RunConfig exceeds 4 MiB or cannot be read.");
                return result;
            }
            const QString snapshot = QDir(result.request.requestDirectory).filePath(QStringLiteral("source-config.json"));
            if (!ProjectAssetPromotion::validatePath(snapshot, true, &result.error)) return result;
            QSaveFile destination(snapshot);
            destination.setDirectWriteFallback(false);
            if (!destination.open(QIODevice::WriteOnly) || destination.write(bytes) != bytes.size() || !destination.commit()) {
                result.error = destination.errorString();
                return result;
            }
            result.request.canonicalConfigPath = snapshot;
        }
        if (result.request.prepareDurableInputs(&result.error, control, canonicalSourceDirectory))
            result.request.validateRestartParent(&result.error, control);
        sourceLifetime.clear();
        return result;
    }));
}

void SimulationRunnerWidget::launchSolverLibrary(ProjectMountLeaseSet sourceLifetime)
{
    const RunProfile profile = launchProfile();
    if (closeRequested_ || hasActiveRun() || !profileEditor_->isValid()) {
        updateLaunchState();
        return;
    }
    const bool canonical = profile.inputMode == RunInputMode::CanonicalConfig;
    const QFileInfo library(profile.solverLibraryPath);
    if (!library.isFile() || library.isSymLink() ||
        (canonical ? !QFileInfo(profile.canonicalConfigPath).isFile()
                   : !projectInputsAvailable_ || !params_ || !QFileInfo(bathymetryPath_).isFile())) {
        updateLaunchState();
        return;
    }
    SolverRunOptions options = solverOptions(std::move(sourceLifetime));
    if (options.applicationDataDirectory.isEmpty() || !QFileInfo(options.applicationDataDirectory).isAbsolute()) {
        statusLabel_->setText(tr("Status: Durable application storage is unavailable; the calculation cannot be journaled."));
        return;
    }
    beginSolverDispatch(false, std::move(options));
}

void SimulationRunnerWidget::startSolverLibraryJob(SolverRunOptions options)
{
    const QString libraryPath = options.libraryPath;
    const QString solverId = options.requiredSolverId;
    const QString bathymetry = options.bathymetryPath;
    auto* job = new SolverRunJob(std::move(options), this);
    pluginJob_ = job;
    cancellationRequested_ = false;
    session_->reset();
    session_->setSimulatorPath(libraryPath);
    session_->setParFilePath(solverQueueDispatch_ ? QString() : parFilePath_);
    session_->setBathymetryPath(bathymetry);
    session_->setOutputDirectory(job->packageDirectory());
    session_->setStartTime(QDateTime::currentDateTime());
    session_->setState(RunSession::State::Preparing);
    session_->appendLog(tr("Preparing calculation data in the application for solver %1.\n").arg(solverId));
    preflightView_->clear();
    progressBar_->setRange(0, 1000);
    progressBar_->setValue(0);
    connect(job, &SolverRunJob::runLog, this, [this, job](const QString& text) {
        if (pluginJob_ != job) return;
        session_->appendLog(text + QLatin1Char('\n'));
        logView_->append(text.toHtmlEscaped());
    });
    connect(job, &SolverRunJob::runProgress, this, [this, job](quint64 step, quint64 total, double time) {
        if (pluginJob_ != job) return;
        session_->setState(RunSession::State::Running);
        session_->setTotalTimesteps(static_cast<int>(std::min(total, static_cast<quint64>(std::numeric_limits<int>::max()))));
        session_->setCurrentTimestep(static_cast<int>(std::min(step, static_cast<quint64>(std::numeric_limits<int>::max()))));
        progressBar_->setValue(total ? static_cast<int>(std::min(1000.0,
            1000.0 * static_cast<double>(step) / static_cast<double>(total))) : 0);
        statusLabel_->setText(cancellationRequested_
            ? tr("Status: Cancellation requested; waiting for the solver to stop.")
            : tr("Status: Calculating %1/%2, t = %3 s").arg(step).arg(total).arg(time, 0, 'g', 10));
    });
    connect(job, &QThread::finished, this, [this, job] { finishSolverLibrary(job); });
    cancelBtn_->setEnabled(true);
    updateLaunchState();
    statusLabel_->setText(tr("Status: Preparing data for %1").arg(solverId));
    job->start();
}

void SimulationRunnerWidget::finishSolverLibrary(SolverRunJob* job)
{
    job->wait();
    if (pluginJob_ != job) { job->deleteLater(); return; }
    if (queueFinalizationWatcher_) return;
    if (solverQueueDispatch_ || solverDispatchAttempt_) {
        auto* watcher = new QFutureWatcher<QueueFinalizationResult>(this);
        queueFinalizationWatcher_ = watcher;
        const auto dispatch = solverQueueDispatch_;
        const auto lease = std::move(solverDispatchAttempt_);
        connect(watcher, &QFutureWatcher<QueueFinalizationResult>::finished, this, [this, watcher, job] {
            QueueFinalizationResult result;
            try { result = watcher->result(); } catch (...) { result.error = tr("Queue finalization failed unexpectedly."); }
            queueFinalizationWatcher_ = nullptr; watcher->deleteLater();
            solverQueueDispatch_.reset();
            completeSolverLibrary(job, result.error);
        });
        watcher->setFuture(QtConcurrent::run([dispatch, lease] {
            QueueFinalizationResult result;
            try { result.success = !dispatch || dispatch->finish(&result.error); }
            catch (const std::exception& error) { result.error = QString::fromUtf8(error.what()); }
            catch (...) { result.error = QStringLiteral("Queue finalization failed unexpectedly."); }
            if (lease && !lease->finish(&result.error)) result.success = false;
            return result;
        }));
        cancelBtn_->setEnabled(false);
        updateLaunchState();
        statusLabel_->setText(tr("Status: The solver stopped; saving its queue outcome…"));
        return;
    }
    completeSolverLibrary(job);
}

void SimulationRunnerWidget::completeSolverLibrary(SolverRunJob* job, const QString& queueError)
{
    if (pluginJob_ != job) { job->deleteLater(); return; }
    const bool succeeded = job->succeeded();
    const bool cancelled = job->cancelled();
    const QString error = job->errorString();
    const QString directory = job->packageDirectory();
    const QString runId = job->runId();
    if (!queueError.isEmpty()) session_->appendLog(tr("Queue receipt requires attention: %1\n").arg(queueError));
    pluginJob_.clear();
    cancellationRequested_ = false;
    cancelBtn_->setEnabled(false);
    session_->setEndTime(QDateTime::currentDateTime());
    session_->setExitCode(succeeded ? 0 : cancelled ? 1 : 70);
    session_->setState(succeeded ? RunSession::State::Finished
                                : cancelled ? RunSession::State::Cancelled : RunSession::State::Failed);
    if (!error.isEmpty()) {
        session_->appendLog(error + QLatin1Char('\n'));
        preflightView_->append(error.toHtmlEscaped());
    }
    job->deleteLater();
    refreshHistoryAndRecovery();
    updateLaunchState();
    statusLabel_->setText(succeeded ? tr("Status: Calculation finished; results are ready.")
        : cancelled ? tr("Status: Calculation cancelled.") : tr("Status: Solver failed — %1").arg(error));
    completePendingClose();
    emit simulationFinished(succeeded, directory, runId, RunEngine::SolverLibrary);
}

void SimulationRunnerWidget::enqueueSolverRun()
{
    if (closeRequested_ || preparingLaunch_ || queuePreparationWatcher_ || queueDispatchWatcher_ ||
        inspectionWatcher_ || modelCheckWatcher_ || historyWatcher_ || runProfile().engine != RunEngine::SolverLibrary ||
        activeRequest_ || pendingRequest_ || !profileEditor_->isValid()) return;
    const QScopedValueRollback<bool> preparing(preparingLaunch_, true);
    // A scenario snapshot belongs to this queue entry only.
    scenarioSnapshot_.clear();
    const auto forgetSnapshot = qScopeGuard([this] { scenarioSnapshot_.clear(); });
    bool allowed = true; ProjectMountLeaseSet lifetime;
    emit prepareLaunch(&allowed, &lifetime);
    if (!allowed || !modelPreparationError_.isEmpty() || !modelLaunchError().isEmpty()) return;
    auto options = solverOptions(std::move(lifetime));
    const auto cancellation = std::make_shared<std::atomic_bool>(false);
    queuePreparationCancellation_ = cancellation;
    auto* watcher = new QFutureWatcher<QueuePreparationResult>(this);
    queuePreparationWatcher_ = watcher;
    connect(watcher, &QFutureWatcher<QueuePreparationResult>::finished, this, [this, watcher] {
        QueuePreparationResult result;
        try { result = watcher->result(); } catch (...) { result.error = tr("Queue preparation failed unexpectedly."); }
        queuePreparationWatcher_ = nullptr; queuePreparationCancellation_.reset(); watcher->deleteLater();
        solverQueueDiagnostic_ = result.success ? tr("Queued %1 with owned sources and numerical input. Start the DLL queue explicitly.").arg(result.record.runId)
            : tr("Queue preparation stopped: %1").arg(result.error);
        refreshHistoryAndRecovery(); updateLaunchState();
        completePendingClose();
    });
    watcher->setFuture(QtConcurrent::run([options = std::move(options), cancellation] {
        QueuePreparationResult result;
        const LoadControl control{[cancellation] { return cancellation->load(); }, {}};
        try { result.success = SolverRunQueue::prepare(options, result.record, &result.error, control); }
        catch (const std::exception& error) { result.error = QString::fromUtf8(error.what()); }
        catch (...) { result.error = SimulationRunnerWidget::tr("Queue preparation failed unexpectedly."); }
        return result;
    }));
    solverQueueDiagnostic_ = tr("Preparing an immutable queued model; no calculation is running for this new entry.");
    updateLaunchState();
}

void SimulationRunnerWidget::cancelQueuePreparation()
{
    if (queuePreparationCancellation_) queuePreparationCancellation_->store(true);
    if (cancelQueuePreparationBtn_) cancelQueuePreparationBtn_->setEnabled(false);
}

void SimulationRunnerWidget::startSolverQueue()
{
#ifndef Q_OS_WIN
    statusLabel_->setText(tr("Pinned-provider DLL queues currently require Windows. Immediate solver runs remain available."));
    return;
#else
    if (closeRequested_) return;
    solverQueueRunning_ = true;
    updateLaunchState();
    dispatchNextSolverRun();
#endif
}

void SimulationRunnerWidget::pauseSolverQueue()
{
    solverQueueRunning_ = false;
    updateLaunchState();
}

void SimulationRunnerWidget::dispatchNextSolverRun()
{
    if (!solverQueueRunning_ || closeRequested_ || closeDecisionPending_ || hasActiveRun() || preparingLaunch_) return;
    SolverRunOptions options;
    options.applicationDataDirectory = ApplicationStoragePaths::standard().durableRoot;
    beginSolverDispatch(true, std::move(options));
}

void SimulationRunnerWidget::beginSolverDispatch(bool queued, SolverRunOptions options)
{
    if (hasActiveRun() || closeRequested_) return;
    const auto cancellation = std::make_shared<std::atomic_bool>(false);
    queueDispatchCancellation_ = cancellation;
    auto* watcher = new QFutureWatcher<QueueDispatchResult>(this);
    queueDispatchWatcher_ = watcher;
    connect(watcher, &QFutureWatcher<QueueDispatchResult>::finished, this, [this, watcher, cancellation, queued] {
        QueueDispatchResult result;
        try { result = watcher->result(); } catch (...) { result.error = tr("DLL dispatch failed unexpectedly."); }
        queueDispatchWatcher_ = nullptr; queueDispatchCancellation_.reset(); watcher->deleteLater();
        if (closeRequested_ || cancellation->load()) {
            abandonSolverDispatch(result.dispatch, result.attempt);
            return;
        }
        if (!result.dispatch && !result.attempt) {
            if (queued && result.error.isEmpty()) solverQueueRunning_ = false;
            updateLaunchState();
            if (!result.error.isEmpty()) statusLabel_->setText(tr("Status: %1").arg(result.error));
            if (result.error.isEmpty()) refreshHistoryAndRecovery(); // Busy dispatcher retries on the normal 2 s history timer.
            return;
        }
        solverQueueDispatch_ = result.dispatch;
        solverDispatchAttempt_ = result.attempt;
        startSolverLibraryJob(std::move(result.options));
    });
    watcher->setFuture(QtConcurrent::run([queued, options = std::move(options), cancellation]() mutable {
        QueueDispatchResult result;
        try {
            if (queued) {
                const LoadControl control{[cancellation] { return cancellation->load(); }, {}};
                result.dispatch = SolverRunQueue::claimNext(options.applicationDataDirectory, &result.error, control);
                if (result.dispatch) result.options = result.dispatch->options();
            } else {
                result.attempt = SolverDispatcher::claimImmediate(options, &result.error);
                result.options = std::move(options);
            }
        } catch (const std::exception& error) { result.error = QString::fromUtf8(error.what()); }
        catch (...) { result.error = SimulationRunnerWidget::tr("DLL dispatch failed unexpectedly."); }
        return result;
    }));
    cancelBtn_->setEnabled(true);
    updateLaunchState();
    statusLabel_->setText(queued ? tr("Status: Verifying the next queued numerical snapshot and provider…") : tr("Status: Acquiring the DLL calculation dispatcher…"));
}

void SimulationRunnerWidget::abandonSolverDispatch(const std::shared_ptr<SolverQueueDispatch>& dispatch,
    const std::shared_ptr<SolverDispatchAttempt>& lease)
{
    if (!dispatch && !lease) { updateLaunchState(); completePendingClose(); return; }
    auto* watcher = new QFutureWatcher<QueueFinalizationResult>(this);
    queueFinalizationWatcher_ = watcher;
    connect(watcher, &QFutureWatcher<QueueFinalizationResult>::finished, this, [this, watcher] {
        QString error;
        try { error = watcher->result().error; } catch (...) { error = tr("Queue cancellation finalization failed unexpectedly."); }
        queueFinalizationWatcher_ = nullptr; watcher->deleteLater();
        refreshHistoryAndRecovery(); updateLaunchState(); completePendingClose();
        if (!error.isEmpty()) statusLabel_->setText(error);
    });
    watcher->setFuture(QtConcurrent::run([dispatch, lease] {
        QueueFinalizationResult result;
        try { result.success = !dispatch || dispatch->cancelBeforeStart(&result.error); }
        catch (...) { result.error = SimulationRunnerWidget::tr("Queue cancellation finalization failed unexpectedly."); }
        if (lease && !lease->revokeBeforeStart(&result.error)) result.success = false;
        return result;
    }));
    updateLaunchState();
}

void SimulationRunnerWidget::startPreflightStage(const int stage)
{
    if (!pendingRequest_) return;
    preflightStage_ = stage;
    preflightOutput_.clear();
    preflightStdout_.clear();
    QStringList arguments;
    if (stage == 0) arguments = {QStringLiteral("validate"), QStringLiteral("--config"), pendingRequest_->canonicalConfigPath};
    else if (stage == 1) arguments = pendingRequest_->configArguments();
    else if (stage == 2) arguments = pendingRequest_->configValidationArguments();
    else arguments = pendingRequest_->configDryRunArguments();
    preflightView_->append(tr("\n%1 %2").arg(pendingRequest_->toolchain.configExecutable,
                                             arguments.join(QLatin1Char(' '))).toHtmlEscaped());
    statusLabel_->setText(tr("Status: Validating new request %1 (stage %2/3)")
        .arg(pendingRequest_->runId).arg(std::max(1, stage)));
    preflightProcess_->setWorkingDirectory(pendingRequest_->requestDirectory);
    preflightProcess_->start(pendingRequest_->toolchain.configExecutable, arguments);
    preflightTimeout_->start(120000);
}

void SimulationRunnerWidget::readPreflightOutput()
{
    const QByteArray output = preflightProcess_->readAllStandardOutput();
    const QByteArray errors = preflightProcess_->readAllStandardError();
    if (!pendingRequest_ || !preflightStopReason_.isEmpty()) return;
    constexpr qsizetype MaximumOutputBytes = 4 * 1024 * 1024;
    if (preflightOutput_.size() + output.size() + errors.size() > MaximumOutputBytes) {
        failPreflight(tr("Configuration tool output exceeded the 4 MiB diagnostic limit."));
        return;
    }
    preflightOutput_.append(output);
    preflightOutput_.append(errors);
    preflightStdout_.append(output);
    if (!output.isEmpty()) preflightView_->append(QString::fromUtf8(output).toHtmlEscaped());
    if (!errors.isEmpty()) preflightView_->append(QString::fromUtf8(errors).toHtmlEscaped());
}

void SimulationRunnerWidget::finishPreflightStage(const int exitCode)
{
    preflightTimeout_->stop();
    readPreflightOutput();
    if (!pendingRequest_) { updateLaunchState(); completePendingClose(); return; }
    if (!preflightStopReason_.isEmpty()) { failPreflight(preflightStopReason_); return; }
    if (exitCode != 0 || preflightProcess_->exitStatus() != QProcess::NormalExit) {
        failPreflight(tr("Configuration preflight failed (exit %1). The request was not queued.").arg(exitCode));
        return;
    }
    if (preflightStage_ == 0) {
        QString error;
        if (!pendingRequest_->stageCanonicalConfig(&error)) { failPreflight(error); return; }
        startPreflightStage(2);
        return;
    }
    if (preflightStage_ < 3) {
        startPreflightStage(preflightStage_ + 1);
        return;
    }
    QString error;
    QJsonParseError parseError;
    const auto effective = QJsonDocument::fromJson(preflightStdout_, &parseError);
    if (parseError.error != QJsonParseError::NoError || !effective.isObject() ||
        !pendingRequest_->applyEffectiveConfiguration(effective.object(), &error)) {
        failPreflight(error.isEmpty() ? tr("The backend dry-run did not return a canonical effective config.") : error);
        return;
    }
    if (!WritePreflightTranscript(*pendingRequest_, preflightView_->toPlainText())) {
        failPreflight(tr("Could not persist the configuration preflight diagnostics."));
        return;
    }
    if (!pendingRequest_->persist(&error)) { failPreflight(error); return; }
    QFile::remove(QDir(pendingRequest_->requestDirectory).filePath(QStringLiteral("ui-preflight.pending")));
    const QString runId = pendingRequest_->runId;
    ApplicationStateRepository().setSimulatorPath(pendingRequest_->toolchain.backendExecutable);
    preflightView_->append(tr("Validation and dry-run passed. Queued %1.").arg(runId));
    session_->appendLog(QStringLiteral("Preflight passed; queued durable run request %1.\n").arg(runId));
    pendingRequest_.reset();
    preflightStage_ = 0;
    profileEditor_->setEnabled(true);
    cancelPreflightBtn_->setEnabled(false);
    statusLabel_->setText(tr("Status: Queued %1").arg(runId));
    updateLaunchState();
    refreshHistoryAndRecovery();
}

void SimulationRunnerWidget::failPreflight(const QString& error)
{
    if (!pendingRequest_) return;
    if (preflightStopReason_.isEmpty()) preflightStopReason_ = error;
    preflightTimeout_->stop();
    cancelPreflightBtn_->setEnabled(false);
    if (preflightWatcher_) {
        preflightCancellation_->store(true);
        statusLabel_->setText(tr("Status: Waiting for run input preparation to stop."));
        return;
    }
    if (preflightProcess_->state() != QProcess::NotRunning) {
        preflightProcess_->kill();
        return;
    }
    // Keep the durable promotion alive until neither worker nor config process
    // can be using its files. Failed preflights never publish a request.
    const QString reason = std::exchange(preflightStopReason_, QString());
    preflightView_->append(reason.toHtmlEscaped());
    WritePreflightTranscript(*pendingRequest_, preflightView_->toPlainText());
    pendingRequest_.reset();
    preflightStage_ = 0;
    profileEditor_->setEnabled(true);
    updateLaunchState();
    statusLabel_->setText(tr("Status: Preflight stopped — %1").arg(reason));
    completePendingClose();
}

void SimulationRunnerWidget::cancelPreflight()
{
    failPreflight(tr("Preflight cancelled. No request was queued."));
}

void SimulationRunnerWidget::cancel()
{
    if (queueFinalizationWatcher_) return;
    if (queueDispatchCancellation_) {
        queueDispatchCancellation_->store(true);
        cancelBtn_->setEnabled(false);
        return;
    }
    if (queuePreparationCancellation_ && !pluginJob_) { cancelQueuePreparation(); return; }
    if (pluginJob_) {
        pluginJob_->cancel();
        cancellationRequested_ = true;
        cancelBtn_->setEnabled(false);
        statusLabel_->setText(tr("Status: Cancellation requested; the isolated solver will be stopped after its grace period."));
        return;
    }
    if (inspectionWatcher_) {
        inspectionCancellation_->store(true);
        cancelBtn_->setEnabled(false);
        statusLabel_->setText(tr("Stopping the isolated solver inspection…"));
        return;
    }
    if (modelCheckWatcher_) { cancelModelCheck(); return; }
    if (historyWatcher_) {
        cancelHistoryOperation();
        return;
    }
    if (activeRequest_ &&
        (process_->state() != QProcess::NotRunning || reattached_)) {
        cancellationRequested_ = true;
        statusLabel_->setText(tr("Status: Cancellation requested..."));
        cancelBtn_->setEnabled(false);
        if (processStage_ == ProcessStage::Running) {
            QString error;
            if (!writeCancellationRequest(&error)) {
                session_->appendLog(
                    QStringLiteral("Unable to persist cancellation request: %1\n")
                        .arg(error));
                process_->kill();
            }
        } else {
            // The config adapter has no solver child and can stop directly.
            process_->terminate();
        }

        if (reattached_) {
            const QString cancelledRunId = activeRequest_->runId;
            const auto identity = reattachedProcess_;
            auto* killTimer = new QTimer(this);
            killTimer->setSingleShot(true);
            connect(killTimer, &QTimer::timeout, this,
                    [this, killTimer, cancelledRunId, identity]() {
                killTimer->deleteLater();
                if (!identity || !activeRequest_ || !reattached_ ||
                    activeRequest_->runId != cancelledRunId)
                    return;
                QString terminateError;
                if (RunnerProcessControl::isAlive(*identity) &&
                    !RunnerProcessControl::terminate(
                        *identity, 70U, &terminateError)) {
                    session_->appendLog(
                        QStringLiteral("Authenticated runner hard-stop failed: %1\n")
                            .arg(terminateError));
                } else {
                    session_->appendLog(
                        QStringLiteral(
                            "Authenticated runner exceeded cancellation grace period; "
                            "hard-stop enforced.\n"));
                }
            });
            killTimer->start(10000);
            refreshHistoryAndRecovery();
            return;
        }

        const QString cancelledRunId = activeRequest_->runId;
        // The runner normally observes cancel.request and finalizes a typed
        // cancelled manifest. This timer is only the no-orphan hard fallback.
        auto* killTimer = new QTimer(this);
        killTimer->setSingleShot(true);
        connect(killTimer, &QTimer::timeout, this,
                [this, killTimer, cancelledRunId]() {
            killTimer->deleteLater();
            if (activeRequest_ && activeRequest_->runId == cancelledRunId &&
                process_->state() != QProcess::NotRunning) {
                process_->kill();
            }
        });
        connect(process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                 killTimer, &QTimer::stop);
        connect(process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                killTimer, &QObject::deleteLater);
        killTimer->start(10000);
    }
}

void SimulationRunnerWidget::onProcessStarted()
{
    session_->appendLog(
        processStage_ == ProcessStage::PreparingConfig
            ? QStringLiteral("RunConfig adapter started.\n")
            : QStringLiteral("Isolated simulation runner started.\n"));
}

void SimulationRunnerWidget::onProcessOutput()
{
    // Read stdout
    QByteArray stdOut = process_->readAllStandardOutput();
    if (!stdOut.isEmpty()) {
        QString text = QString::fromUtf8(stdOut);
        logView_->append(text);
        session_->appendLog(text);

        // Parse both newline output and carriage-return progress updates.
        const auto lines = text.split(QRegularExpression(QStringLiteral("[\\r\\n]+")),
                                      Qt::SkipEmptyParts);
        for (const QString& line : lines)
            parseProgressLine(line.trimmed());
    }

    // Read stderr
    QByteArray stdErr = process_->readAllStandardError();
    if (!stdErr.isEmpty()) {
        QString text = QString::fromUtf8(stdErr);
        logView_->append("<span style='color:red'>" + text.toHtmlEscaped() + "</span>");
        session_->appendLog(text);
    }
}

void SimulationRunnerWidget::onProcessFinished(int exitCode)
{
    onProcessOutput();
    if (processStage_ == ProcessStage::Idle || !activeRequest_)
        return;

    if (processStage_ == ProcessStage::PreparingConfig) {
        if (cancellationRequested_) {
            finishLocalFailure(tr("Run preparation cancelled before solver launch."), true);
            return;
        }
        if (process_->exitStatus() != QProcess::NormalExit || exitCode != 0 ||
            !QFileInfo(activeRequest_->configPath()).isFile()) {
            finishLocalFailure(
                tr("RunConfig adapter failed (process exit %1).").arg(exitCode));
            return;
        }
        startStage(
            ProcessStage::Running,
            activeRequest_->toolchain.runnerExecutable,
            activeRequest_->runnerArguments());
        session_->setState(RunSession::State::Running);
        statusLabel_->setText(tr("Status: Running in isolated job..."));
        return;
    }
    finalizeFromTerminalManifest(exitCode);
}

void SimulationRunnerWidget::onProcessError()
{
    session_->appendLog(QStringLiteral("Process error: %1\n").arg(process_->errorString()));
    statusLabel_->setText(tr("Status: Error - %1").arg(process_->errorString()));
    if (process_->error() == QProcess::FailedToStart) {
        finishLocalFailure(
            tr("Required run tool could not be started: %1")
                .arg(process_->errorString()));
    }
}

void SimulationRunnerWidget::parseProgressLine(const QString& line)
{
    static QRegularExpression progressRe(
        R"(Simulation\s+progress:\s*(\d{1,3})\s*%)",
        QRegularExpression::CaseInsensitiveOption);
    auto progressMatches = progressRe.globalMatch(line);
    while (progressMatches.hasNext()) {
        const auto match = progressMatches.next();
        const int pct = std::clamp(match.captured(1).toInt(), 0, 100);
        progressBar_->setValue(pct);
    }

    // Try to match "timestep N" or "Timestep: N"
    static QRegularExpression re(R"(timestep\s*:?\s*(\d+))", QRegularExpression::CaseInsensitiveOption);
    auto match = re.match(line);
    if (match.hasMatch()) {
        int ts = match.captured(1).toInt();
        session_->setCurrentTimestep(ts);

        int total = session_->totalTimesteps();
        if (total > 0) {
            int pct = std::min(99, ts * 100 / total);
            progressBar_->setValue(pct);
        }
    }
}

QString SimulationRunnerWidget::discoverSimulator() const
{
    const QString saved = ApplicationStateRepository().simulatorPath();
    return InstalledToolchainDiscovery::discoverBackend(
        saved, QCoreApplication::applicationDirPath());
}

QString SimulationRunnerWidget::runsBaseDirectory() const
{
    QString base = ApplicationStoragePaths::standard().durableRoot;
    if (base.isEmpty())
        base = QDir::tempPath() + QStringLiteral("/TsunamiSimUI");
    return QFileInfo(base).absoluteFilePath();
}

QString SimulationRunnerWidget::makeRunId() const
{
    const QString timestamp = QDateTime::currentDateTimeUtc().toString(
        QStringLiteral("yyyyMMdd-hhmmss-zzz"));
    const QString suffix = QUuid::createUuid()
        .toString(QUuid::WithoutBraces).left(8);
    return QStringLiteral("ui-") + timestamp + QLatin1Char('-') + suffix;
}

RunToolchain SimulationRunnerWidget::discoverToolchain(
    const QString& backendHint) const
{
    return InstalledToolchainDiscovery::discover(
        backendHint, QCoreApplication::applicationDirPath());
}

void SimulationRunnerWidget::startStage(
    const ProcessStage stage,
    const QString& executable,
    const QStringList& arguments)
{
    processStage_ = stage;
    process_->setWorkingDirectory(activeRequest_->requestDirectory);
    session_->setArguments(arguments);
    session_->appendLog(
        QStringLiteral("Command: %1 %2\n")
            .arg(QDir::toNativeSeparators(executable),
                 arguments.join(QLatin1Char(' '))));
    process_->start(executable, arguments);
}

void SimulationRunnerWidget::finishLocalFailure(
    const QString& message,
    const bool cancelled)
{
    const ProcessStage failedStage = processStage_;
    const QString packageDirectory = activeRequest_
        ? activeRequest_->packageDirectory : QString();
    const QString runId = activeRequest_ ? activeRequest_->runId : QString();
    if (activeRequest_) {
        QString outcomeError;
        const QString code = cancelled
            ? QStringLiteral("dispatch_cancelled")
            : failedStage == ProcessStage::PreparingConfig
                ? QStringLiteral("config_adapter_failed")
                : QStringLiteral("runner_manifest_missing");
        if (!PersistDispatchOutcome(
                *activeRequest_, cancelled, code, &outcomeError)) {
            session_->appendLog(
                QStringLiteral("Unable to persist dispatch outcome: %1\n")
                    .arg(outcomeError));
        }
    }
    processStage_ = ProcessStage::Idle;
    session_->setExitCode(-1);
    session_->setEndTime(QDateTime::currentDateTime());
    session_->setState(
        cancelled ? RunSession::State::Cancelled : RunSession::State::Failed);
    session_->appendLog(message + QLatin1Char('\n'));
    statusLabel_->setText(
        cancelled ? tr("Status: Cancelled before solver launch")
                  : tr("Status: Request failed - %1").arg(message));
    launchBtn_->setEnabled(true);
    cancelBtn_->setEnabled(false);
    activeRequest_.reset();
    dispatchClaim_.reset();
    cancellationRequested_ = false;
    reattached_ = false;
    reattachedProcess_.reset();
    updateLaunchState();
    refreshHistoryAndRecovery();
    emit simulationFinished(false, packageDirectory, runId);
}

void SimulationRunnerWidget::finalizeFromTerminalManifest(
    const int processExitCode)
{
    const RunRequest request = *activeRequest_;
    const TerminalRunManifest manifest = TerminalRunManifest::load(
        request.packageDirectory, request.runId);
    processStage_ = ProcessStage::Idle;
    session_->setEndTime(QDateTime::currentDateTime());
    launchBtn_->setEnabled(true);
    cancelBtn_->setEnabled(false);

    if (!manifest.isValid()) {
        if (!QFileInfo(request.terminalManifestPath()).exists()) {
            QString outcomeError;
            if (!PersistDispatchOutcome(
                    request, false, QStringLiteral("runner_manifest_missing"),
                    &outcomeError)) {
                session_->appendLog(
                    QStringLiteral("Unable to persist dispatch outcome: %1\n")
                        .arg(outcomeError));
            }
        }
        session_->setExitCode(processExitCode);
        session_->setState(RunSession::State::Failed);
        session_->appendLog(
            QStringLiteral("Terminal manifest rejected: %1\n")
                .arg(manifest.error()));
        statusLabel_->setText(
            tr("Status: Untrusted result package - %1").arg(manifest.error()));
        activeRequest_.reset();
        dispatchClaim_.reset();
        cancellationRequested_ = false;
        reattached_ = false;
        reattachedProcess_.reset();
        updateLaunchState();
        refreshHistoryAndRecovery();
        emit simulationFinished(false, request.packageDirectory, request.runId);
        return;
    }

    session_->setExitCode(manifest.exitCode());
    if (processExitCode != manifest.exitCode()) {
        session_->appendLog(
            QStringLiteral("Runner process exit %1 differs from terminal manifest exit %2; "
                           "the manifest outcome is authoritative.\n")
                .arg(processExitCode)
                .arg(manifest.exitCode()));
    }
    const bool success = manifest.succeeded();
    if (success) {
        session_->setState(RunSession::State::Finished);
        progressBar_->setValue(100);
    } else if (manifest.status() == QStringLiteral("cancelled")) {
        session_->setState(RunSession::State::Cancelled);
    } else {
        session_->setState(RunSession::State::Failed);
    }
    statusLabel_->setText(
        tr("Status: %1 (%2, exit %3)")
            .arg(manifest.status(), manifest.code())
            .arg(manifest.exitCode()));
    session_->appendLog(
        QStringLiteral("Terminal outcome: status=%1 code=%2 exit=%3 message=%4\n")
            .arg(manifest.status(), manifest.code())
            .arg(manifest.exitCode())
            .arg(manifest.message()));
    activeRequest_.reset();
    dispatchClaim_.reset();
    cancellationRequested_ = false;
    reattached_ = false;
    reattachedProcess_.reset();
    updateLaunchState();
    refreshHistoryAndRecovery();
    emit simulationFinished(success, request.packageDirectory, request.runId);
}

bool SimulationRunnerWidget::writeCancellationRequest(QString* error) const
{
    if (!activeRequest_) {
        if (error) *error = QStringLiteral("no active run request");
        return false;
    }
    return PersistCancellationRequest(*activeRequest_, error);
}

QList<RunCatalogEntry> SimulationRunnerWidget::historyEntries() const
{
    return historyCache_?*historyCache_:QList<RunCatalogEntry>{};
}

void SimulationRunnerWidget::refreshHistoryAndRecovery()
{
    requestHistoryRefresh(true);
}

void SimulationRunnerWidget::invalidateHistorySnapshot()
{
    ++historySnapshotGeneration_;
    if(historySnapshotCancellation_)historySnapshotCancellation_->store(true);
    if(historySnapshotWatcher_)historyRefreshAgain_=true;
    else if(historyTimer_&&!closeRequested_)requestHistoryRefresh(false);
}

void SimulationRunnerWidget::requestHistoryRefresh(bool invalidate)
{
    if(closeRequested_||!historyList_)return;
    const QString durable=ApplicationStoragePaths::standard().durableRoot;const QString legacy=runsBaseDirectory();
    const QString context=QDir::cleanPath(durable)+QLatin1Char('\n')+QDir::cleanPath(legacy);
    if(historyContextKey_!=context){
        historyContextKey_=context;invalidate=true;historyCache_.reset();historySnapshotError_.clear();queuedSolverCount_=0;historyList_->clear();
        updateHistoryActions();
    }
    if(invalidate){++historySnapshotGeneration_;if(historySnapshotCancellation_)historySnapshotCancellation_->store(true);}
    if(historySnapshotWatcher_){historyRefreshAgain_=true;return;}
    const quint64 generation=++historySnapshotGeneration_;const auto cancellation=std::make_shared<std::atomic_bool>(false);
    historySnapshotCancellation_=cancellation;auto* watcher=new QFutureWatcher<HistorySnapshotResult>(this);historySnapshotWatcher_=watcher;
    historyStatusLabel_->setText(tr("Refreshing run history…"));emit historySnapshotStarted();
    connect(watcher,&QFutureWatcher<HistorySnapshotResult>::finished,this,[this,watcher,cancellation,generation,context]{
        HistorySnapshotResult result;
        try{result=watcher->result();}catch(const std::exception& error){result.error=QString::fromUtf8(error.what());}catch(...){result.error=tr("History refresh failed unexpectedly.");}
        historySnapshotWatcher_=nullptr;historySnapshotCancellation_.reset();watcher->deleteLater();
        const QString currentContext=QDir::cleanPath(ApplicationStoragePaths::standard().durableRoot)+QLatin1Char('\n')+QDir::cleanPath(runsBaseDirectory());
        if(currentContext!=context){++historySnapshotGeneration_;historyRefreshAgain_=true;}
        if(!closeRequested_&&!cancellation->load()&&generation==historySnapshotGeneration_&&context==currentContext&&!result.cancelled){
            historySnapshotError_=result.error;
            if(result.error.isEmpty()||!historyCache_)historyCache_=std::make_shared<const QList<RunCatalogEntry>>(std::move(result.entries));
            historyStatusLabel_->setText(result.error.isEmpty()?tr("Run history is current."):tr("Run history is incomplete: %1").arg(result.error));
            applyHistorySnapshot();emit historySnapshotFinished(result.error.isEmpty(),result.error);
        }else emit historySnapshotFinished(false,tr("History refresh was superseded or cancelled."));
        if(historyRefreshAgain_&&!closeRequested_){historyRefreshAgain_=false;requestHistoryRefresh(false);}
    });
    watcher->setFuture(QtConcurrent::run([durable,legacy,generation,cancellation]{
        HistorySnapshotResult result;result.generation=generation;const LoadControl control{[cancellation]{return cancellation->load();},{}};
        if(!durable.isEmpty())result.entries=RunCatalog::scan(durable,&result.error,control);
        if(!control.isCancelled()&&!ProjectStorage::sameFilePath(legacy,durable)){
            QString error;result.entries.append(RunCatalog::scan(legacy,&error,control));if(!error.isEmpty())result.error=error;
        }
        if(control.isCancelled()){result.cancelled=true;result.entries.clear();return result;}
        QSet<QString> keys;
        result.entries.erase(std::remove_if(result.entries.begin(),result.entries.end(),[&keys](const auto& entry){const QString key=entry.selectionKey();if(keys.contains(key))return true;keys.insert(key);return false;}),result.entries.end());
        std::stable_sort(result.entries.begin(),result.entries.end(),[](const auto& left,const auto& right){return left.updatedAtUtc==right.updatedAtUtc?left.selectionKey()<right.selectionKey():left.updatedAtUtc>right.updatedAtUtc;});
        return result;
    }));
}

void SimulationRunnerWidget::applyHistorySnapshot()
{
    const QList<RunCatalogEntry> entries = historyEntries();
    queuedSolverCount_ = std::count_if(entries.cbegin(), entries.cend(), [](const auto& entry) {
        return entry.solverQueue && entry.solverQueue->valid && entry.solverQueue->state == QStringLiteral("queued");
    });
    const QString selectedKey = historyList_->currentItem()
        ? historyList_->currentItem()->data(Qt::UserRole + 2).toString()
        : QString();
    historyList_->clear();
    const qsizetype visibleCount = std::min<qsizetype>(entries.size(), 50);
    for (qsizetype position = 0; position < visibleCount; ++position) {
        const RunCatalogEntry& entry = entries[position];
        QString detail = entry.terminalCode;
        if (detail.isEmpty()) detail = entry.error;
        if (detail.isEmpty() && entry.telemetry)
            detail = TelemetryHistoryDetail(*entry.telemetry);
        if (detail.isEmpty() && !entry.telemetryError.isEmpty())
            detail = tr("telemetry rejected: %1").arg(entry.telemetryError);
        auto* item = new QListWidgetItem(
            QStringLiteral("%1  %2  %3  %4%5")
                .arg(entry.updatedAtUtc.toLocalTime().toString(
                         QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                     entry.sourceKind == RunCatalogSourceKind::SolverLibrary ? tr("Library") : tr("CLI"),
                     entry.runId,
                     RunHistoryStateText(entry.state),
                     detail.isEmpty()
                          ? QString()
                          : QStringLiteral("  [") + detail + QLatin1Char(']')),
            historyList_);
        item->setData(Qt::UserRole, entry.runId);
        item->setData(Qt::UserRole + 1, static_cast<int>(entry.state));
        item->setData(Qt::UserRole + 2, entry.selectionKey());
        item->setData(Qt::UserRole + 3, static_cast<int>(entry.sourceKind));
        if (entry.selectionKey() == selectedKey)
            historyList_->setCurrentItem(item);
    }
    updateLaunchState();

    if(closeDecisionPending_)return;
    if (solverQueueRunning_ && !hasActiveRun() && !closeRequested_ && !preparingLaunch_) {
        dispatchNextSolverRun();
        return;
    }

    // The command-line dispatcher owns legacy queued requests. A library run
    // never starts or reattaches an external toolchain as an implicit fallback.
    if (pluginJob_ || historyWatcher_ || (runProfile().engine == RunEngine::SolverLibrary && !activeRequest_ && !pendingRequest_))
        return;

    if (activeRequest_) {
        const auto current = std::find_if(
            entries.cbegin(), entries.cend(), [this](const RunCatalogEntry& entry) {
                return entry.sourceKind == RunCatalogSourceKind::CommandLine && entry.runId == activeRequest_->runId;
            });
        if (current != entries.cend()) {
            if (current->telemetry) {
                applyTelemetry(
                    *current->telemetry,
                    cancellationRequested_
                        ? tr("Cancelling %1").arg(current->runId)
                        : reattached_
                            ? tr("Reattached %1").arg(current->runId)
                            : tr("Running %1").arg(current->runId));
            } else if (!current->telemetryError.isEmpty()) {
                statusLabel_->setText(
                    tr("Status: Telemetry for %1 was rejected: %2")
                        .arg(current->runId, current->telemetryError));
            }
        }
    }

    if (reattached_ && activeRequest_) {
        if (QFileInfo(activeRequest_->terminalManifestPath()).isFile()) {
            const TerminalRunManifest terminal = TerminalRunManifest::load(
                activeRequest_->packageDirectory, activeRequest_->runId,
                ManifestVerification::ContractOnly);
            finalizeFromTerminalManifest(
                terminal.isValid() ? terminal.exitCode() : -1);
            return;
        }
        const bool stillActive = std::any_of(
            entries.cbegin(), entries.cend(), [this](const RunCatalogEntry& entry) {
                return entry.sourceKind == RunCatalogSourceKind::CommandLine && entry.runId == activeRequest_->runId &&
                    (entry.state == RunCatalogState::Active ||
                     entry.state == RunCatalogState::Cancelling);
            });
        if (!stillActive) {
            finishLocalFailure(
                tr("Reattached runner ended without a terminal manifest."));
        }
        return;
    }

    if (closeRequested_ && !activeRequest_) {
        completePendingClose();
        return;
    }
    if (processStage_ == ProcessStage::Idle && !activeRequest_) {
        const auto found = std::find_if(
            entries.cbegin(), entries.cend(), [](const RunCatalogEntry& entry) {
                return entry.sourceKind == RunCatalogSourceKind::CommandLine &&
                    (entry.state == RunCatalogState::Active || entry.state == RunCatalogState::Cancelling);
            });
        if (found != entries.cend() && found->runnerProcess) {
            const quint64 currentProcess = static_cast<quint64>(
                QCoreApplication::applicationPid());
            if (found->dispatcherProcess &&
                found->dispatcherProcess->processId != currentProcess) {
                if (found->telemetry) {
                    applyTelemetry(
                        *found->telemetry,
                        tr("Monitoring %1 (owned by another UI)").arg(found->runId));
                } else {
                    statusLabel_->setText(
                        tr("Status: Run %1 is owned by another live UI; monitoring only")
                            .arg(found->runId));
                }
                cancelBtn_->setEnabled(false);
                updateLaunchState();
                return;
            }
            if (!found->request) return;
            activeRequest_ = *found->request;
            reattached_ = true;
            reattachedProcess_ = found->runnerProcess;
            cancellationRequested_ =
                found->state == RunCatalogState::Cancelling;
            processStage_ = ProcessStage::Running;
            session_->reset();
            session_->setState(RunSession::State::Running);
            session_->setOutputDirectory(found->packageDirectory);
            session_->setStartTime(found->updatedAtUtc.toLocalTime());
            cancelBtn_->setEnabled(!cancellationRequested_);
            statusLabel_->setText(
                cancellationRequested_
                    ? tr("Status: Reattached; cancellation pending")
                    : tr("Status: Reattached to runner via durable run contract"));
            session_->appendLog(
                QStringLiteral(
                    "Reattached to run %1; polling its terminal manifest.\n")
                    .arg(found->runId));
            updateLaunchState();
            return;
        }
        const bool anotherDispatcherIsPreparing = std::any_of(
            entries.cbegin(), entries.cend(), [](const RunCatalogEntry& entry) {
                return entry.sourceKind == RunCatalogSourceKind::CommandLine && entry.state == RunCatalogState::Preparing;
            });
        if (!anotherDispatcherIsPreparing) {
            const auto queued = std::find_if(
                entries.crbegin(), entries.crend(), [](const RunCatalogEntry& entry) {
                    return entry.sourceKind == RunCatalogSourceKind::CommandLine && entry.state == RunCatalogState::Queued &&
                        entry.request.has_value();
                });
            if (queued != entries.crend() && dispatchQueued(*queued))
                return;
        }
        updateLaunchState();
    }
}

void SimulationRunnerWidget::cancelSelectedQueued()
{
    if(!historySnapshotError_.isEmpty())return;
    if (const auto entry = selectedHistoryEntry(); entry && entry->solverQueue &&
        entry->sourceKind == RunCatalogSourceKind::SolverLibrary && entry->state == RunCatalogState::Queued && !entry->ownershipConflict) {
        if (historyWatcher_ || closeRequested_) return;
        const QString directory = entry->solverQueue->directory;
        const QString requestSha = entry->solverQueue->requestSha256;
        const QString key = entry->selectionKey();
        const auto cancellation = std::make_shared<std::atomic_bool>(false);
        historyCancellation_ = cancellation;
        auto* watcher = new QFutureWatcher<HistoryOperationResult>(this);
        historyWatcher_ = watcher;
        connect(watcher, &QFutureWatcher<HistoryOperationResult>::finished, this, [this, watcher, key] {
            HistoryOperationResult result;
            try { result = watcher->result(); } catch (...) { result.error = tr("Queued cancellation failed unexpectedly."); }
            historyWatcher_ = nullptr; historyCancellation_.reset(); watcher->deleteLater();
            solverQueueDiagnostic_ = result.success ? tr("Queued DLL calculation cancelled before dispatch.") : result.error;
            refreshHistoryAndRecovery(); updateLaunchState(); completePendingClose();
            emit historyOperationFinished(result.success, key);
        });
        watcher->setFuture(QtConcurrent::run([directory, requestSha, cancellation] {
            HistoryOperationResult result;
            if (cancellation->load()) {
                result.error = SimulationRunnerWidget::tr("Queued cancellation was withdrawn before publication.");
                return result;
            }
            const auto record = SolverRunQueue::readSummary(directory);
            if (!record.valid || record.requestSha256 != requestSha) {
                result.error = SimulationRunnerWidget::tr("Queued intent changed before cancellation.");
                return result;
            }
            result.success = SolverRunQueue::cancelQueued(directory, &result.error);
            return result;
        }));
        updateLaunchState();
        return;
    }
    if (runProfile().engine != RunEngine::CommandLine || pluginJob_ || historyWatcher_) return;
    const QListWidgetItem* item = historyList_->currentItem();
    if (item == nullptr) return;
    const QString runId = item->data(Qt::UserRole).toString();
    if (item->data(Qt::UserRole + 3).toInt() != static_cast<int>(RunCatalogSourceKind::CommandLine)) return;
    const QList<RunCatalogEntry> entries = historyEntries();
    const auto found = std::find_if(
        entries.cbegin(), entries.cend(), [&](const RunCatalogEntry& entry) {
            return !entry.ownershipConflict && entry.sourceKind == RunCatalogSourceKind::CommandLine && entry.runId == runId &&
                entry.state == RunCatalogState::Queued && entry.request.has_value();
        });
    if (found == entries.cend()) {
        statusLabel_->setText(
            tr("Status: %1 is no longer queued; catalog refreshed").arg(runId));
        refreshHistoryAndRecovery();
        return;
    }

    QString error;
    const RunLifecycleWriteResult cancelled =
        RunLifecycleControl::cancelQueued(*found->request);
    if (!cancelled.succeeded) {
        error = cancelled.error;
        statusLabel_->setText(
            tr("Status: Unable to cancel queued run %1: %2").arg(runId, error));
        return;
    }
    statusLabel_->setText(
        tr("Status: Queued run %1 cancelled before dispatch").arg(runId));
    session_->appendLog(
        QStringLiteral("Cancelled queued run %1 before dispatch.\n").arg(runId));
    refreshHistoryAndRecovery();
}

std::optional<RunCatalogEntry> SimulationRunnerWidget::selectedHistoryEntry() const
{
    const auto* item = historyList_->currentItem();
    if (!item) return std::nullopt;
    QString key = item->data(Qt::UserRole + 2).toString();
    if (key.isEmpty()) key = QStringLiteral("cli:") + item->data(Qt::UserRole).toString();
    const auto entries = historyEntries();
    const auto found = std::find_if(entries.cbegin(), entries.cend(),
        [&key](const RunCatalogEntry& entry) { return entry.selectionKey() == key; });
    return found == entries.cend() ? std::nullopt : std::optional<RunCatalogEntry>(*found);
}

void SimulationRunnerWidget::updateHistoryActions()
{
    if (!repeatBtn_ || !inspectRunBtn_ || !recoverRunBtn_ || !cancelHistoryBtn_ || !openResultBtn_) return;
    const auto entry = selectedHistoryEntry();
    const bool dll = entry && entry->sourceKind == RunCatalogSourceKind::SolverLibrary;
    const bool idle = !hasActiveRun() && !closeRequested_;
    const bool fresh=historySnapshotError_.isEmpty();
    const bool queueInputs = entry && entry->solverQueue && entry->solverQueue->valid && !entry->solverQueue->ready.isEmpty();
    const bool repeatable = entry && !entry->ownershipConflict && (dll ? queueInputs || (entry->solverJob && entry->solverJob->valid && entry->solverJob->inputsAvailable)
                                               : entry->request.has_value());
    repeatBtn_->setEnabled(idle && fresh && repeatable);
    restartBtn_->setEnabled(idle && fresh && entry && !entry->ownershipConflict && !dll && entry->request.has_value());
    restartBtn_->setToolTip(dll ? tr("Solver-library checkpoint restart is not supported. Repeat with Changes creates a new calculation.") : QString());
    inspectRunBtn_->setEnabled(idle && dll && !entry->ownershipConflict);
    inspectRunBtn_->setToolTip(entry && entry->ownershipConflict
        ? tr("Run ownership is inconsistent; preserve its files and inspect the history diagnostic: %1").arg(entry->error)
        : QString());
    const bool recovery = dll && ((entry->solverJob && entry->solverJob->needsRecovery) ||
        (entry->solverQueue && entry->solverQueue->needsRecovery) || (entry->dispatcherAttempt && entry->dispatcherAttempt->needsRecovery));
    recoverRunBtn_->setVisible(recovery);
    recoverRunBtn_->setEnabled(idle && fresh && recovery && !entry->ownershipConflict);
    recoverRunBtn_->setToolTip(entry && entry->ownershipConflict
        ? tr("Recovery is unavailable while the run ownership records disagree: %1").arg(entry->error)
        : QString());
    cancelHistoryBtn_->setVisible(historyWatcher_ != nullptr);
    cancelHistoryBtn_->setEnabled(historyWatcher_ && historyCancellation_ && !historyCancellation_->load());
    openResultBtn_->setEnabled(!historyWatcher_ && entry && !entry->ownershipConflict && entry->state == RunCatalogState::Completed);
    cancelQueuedBtn_->setEnabled(fresh && entry && !entry->ownershipConflict && entry->state == RunCatalogState::Queued && !historyWatcher_ &&
        (queueInputs || (!dll && runProfile().engine == RunEngine::CommandLine && !pluginJob_)));
}

void SimulationRunnerWidget::startHistoryOperation(const HistoryOperation operation)
{
    if (hasActiveRun() || closeRequested_) return;
    if(!historySnapshotError_.isEmpty()&&operation!=HistoryOperation::Inspect&&operation!=HistoryOperation::OpenResult)return;
    const auto entry = selectedHistoryEntry();
    if (!entry || entry->ownershipConflict || entry->sourceKind != RunCatalogSourceKind::SolverLibrary) return;
    const bool queueOperation = entry->solverQueue && entry->solverQueue->valid &&
        (!entry->solverJob || !entry->solverJob->valid ||
            (operation == HistoryOperation::Repeat && !entry->solverJob->inputsAvailable) ||
            (operation == HistoryOperation::Recover && !entry->solverJob->needsRecovery && entry->solverQueue->needsRecovery));
    const bool dispatcherOnly=!queueOperation&&!entry->solverJob&&entry->dispatcherAttempt.has_value();
    if (!queueOperation && !entry->solverJob && !dispatcherOnly) return;
    if(dispatcherOnly&&operation!=HistoryOperation::Recover&&operation!=HistoryOperation::Inspect)return;
    const SolverRunRecord record = entry->solverJob.value_or(SolverRunRecord{});
    if (operation == HistoryOperation::Recover && !(record.needsRecovery||(entry->solverQueue&&entry->solverQueue->needsRecovery)||(entry->dispatcherAttempt&&entry->dispatcherAttempt->needsRecovery))) return;
    if (operation == HistoryOperation::Repeat && (queueOperation ? entry->solverQueue->ready.isEmpty() : !record.valid || !record.inputsAvailable)) return;
    if (operation == HistoryOperation::OpenResult && (queueOperation || !record.valid || record.status != QStringLiteral("completed"))) return;
    const QString key = entry->selectionKey();
    const QString jobDirectory = record.jobDirectory;
    const QString queueDirectory = entry->solverQueue ? entry->solverQueue->directory : QString();
    const QString dispatcherDirectory=entry->dispatcherAttempt?entry->dispatcherAttempt->directory:QString();
    const auto cancellation = std::make_shared<std::atomic_bool>(false);
    historyCancellation_ = cancellation;
    auto* watcher = new QFutureWatcher<HistoryOperationResult>(this);
    historyWatcher_ = watcher;
    progressBar_->setRange(0, 0);
    cancelBtn_->setEnabled(true);
    updateLaunchState();
    statusLabel_->setText(operation == HistoryOperation::Repeat ? tr("Status: Verifying and restoring the run's owned inputs…")
        : operation == HistoryOperation::Recover ? tr("Status: Reconciling the abandoned run…")
        : operation == HistoryOperation::OpenResult ? tr("Status: Verifying the result against the completed run record…")
        : tr("Status: Verifying run diagnostics…"));
    const auto complete = [this, watcher, cancellation, key, operation] {
        auto result = watcher->result();
        historyWatcher_ = nullptr;
        historyCancellation_.reset();
        watcher->deleteLater();
        progressBar_->setRange(0, 100);
        progressBar_->setValue(0);
        cancelBtn_->setEnabled(false);
        bool success = result.success && !cancellation->load() && !closeRequested_;
        if (success && operation == HistoryOperation::OpenResult) {
            const auto selected = selectedHistoryEntry();
            if (!selected || selected->ownershipConflict || selected->selectionKey() != key ||
                selected->state != RunCatalogState::Completed || !selected->solverJob || !selected->solverJob->valid ||
                !ProjectStorage::sameFilePath(selected->solverJob->jobDirectory, result.record.jobDirectory) ||
                selected->solverJob->request != result.record.request || selected->solverJob->outcome != result.record.outcome) {
                success = false;
                result.error = tr("The selected solver result or its completed record changed during verification.");
            }
        }
        if (success && operation == HistoryOperation::Repeat) {
            emit solverRunDraftRequested(std::move(result.inputs), result.queue ? QStringLiteral("dll:") + result.queue->runId : result.record.selectionKey());
        } else if (success && operation == HistoryOperation::OpenResult) {
            emit openVerifiedSolverResultRequested(result.record.packageDirectory, result.record.runId,
                result.record.outcome.value(QStringLiteral("package_manifest_sha256")).toString());
        } else if (success && operation == HistoryOperation::Inspect) {
            QJsonObject diagnostics{{QStringLiteral("request"), result.record.request},
                {QStringLiteral("state"), result.record.state}, {QStringLiteral("outcome"), result.record.outcome},
                {QStringLiteral("prepared_input"), result.prepared}};
            if (result.queue) diagnostics.insert(QStringLiteral("queue"), QJsonObject{{"request", result.queue->request},
                {"ready", result.queue->ready}, {"dispatch", result.queue->dispatch}, {"outcome", result.queue->outcome}});
            if(result.dispatcher)diagnostics.insert(QStringLiteral("dispatcher"),QJsonObject{{"intent",result.dispatcher->intent},{"host",result.dispatcher->hostReceipt},{"admission",result.dispatcher->admission},{"revocation",result.dispatcher->revocation}});
            preflightView_->setPlainText(QString::fromUtf8(QJsonDocument(diagnostics).toJson(QJsonDocument::Indented)));
        } else if (!success && !cancellation->load() && !result.error.isEmpty()) {
            preflightView_->setPlainText(result.error);
        }
        refreshHistoryAndRecovery();
        updateLaunchState();
        statusLabel_->setText(cancellation->load() ? tr("Status: History operation cancelled.")
            : !success ? tr("Status: History operation failed: %1").arg(result.error)
            : operation == HistoryOperation::Repeat ? tr("Status: Run inputs opened in a new unsaved project.")
            : operation == HistoryOperation::Recover ? tr("Status: Run recovery completed; the durable history has been refreshed.")
            : operation == HistoryOperation::OpenResult ? tr("Status: Verified solver result sent to the result viewer.")
            : tr("Status: Verified run diagnostics are available below."));
        completePendingClose();
        emit historyOperationFinished(success, key);
    };
    connect(watcher, &QFutureWatcher<HistoryOperationResult>::finished, this, [this, complete] {
        // A completed restore must not open a new draft behind the close
        // decision dialog. Keep ownership until Save/Cancel is settled.
        if (closeDecisionPending_) deferredHistoryCompletion_ = complete;
        else complete();
    });
    watcher->setFuture(QtConcurrent::run([jobDirectory, queueDirectory, dispatcherDirectory, dispatcherOnly, queueOperation, operation, cancellation] {
        HistoryOperationResult result;
        const LoadControl control{[cancellation] { return cancellation->load(); }, {}};
        try {
            if (!queueDirectory.isEmpty()) result.queue = SolverRunQueue::readSummary(queueDirectory);
            if(!dispatcherDirectory.isEmpty())result.dispatcher=SolverDispatcherIndex::readSummary(dispatcherDirectory);
            if(operation==HistoryOperation::Recover&&result.dispatcher&&result.dispatcher->needsRecovery&&
                !SolverDispatcher::recoverAbandoned(dispatcherDirectory,&result.error))return result;
            if(dispatcherOnly){
                result.success=result.dispatcher&&result.dispatcher->valid;
                if (!result.success)
                    result.error = result.dispatcher ? result.dispatcher->error
                        : SimulationRunnerWidget::tr("Run-start ownership record disappeared.");
                return result;
            }
            if (queueOperation) {
                if (!result.queue || !result.queue->valid) {
                    result.error = SimulationRunnerWidget::tr("Queued origin is no longer admitted.");
                    return result;
                }
                if (operation == HistoryOperation::Repeat)
                    result.success = SolverRunQueue::restoreInputs(queueDirectory, result.inputs, &result.error, control);
                else if (operation == HistoryOperation::Recover)
                    result.success = !result.queue->needsRecovery || SolverRunQueue::recoverAbandoned(queueDirectory, &result.error);
                else if (!result.queue->ready.isEmpty()) {
                    const QString native = QDir(queueDirectory).filePath(QStringLiteral("prepared-input"));
                    ProjectFileRevision revision;
                    result.success = ProjectStorage::captureRevision(QDir(native).filePath(QStringLiteral("manifest.json")), revision, &result.error, control) &&
                        revision.sha256 == result.queue->ready.value("prepared_manifest_sha256").toString() &&
                        SolverInputSnapshot::verify(native, result.prepared, &result.error, control);
                } else result.success = true;
                return result;
            }
            result.record = SolverRunStore::readSummary(jobDirectory);
            if (!result.record.valid) {
                result.error = result.record.error.isEmpty()
                    ? SimulationRunnerWidget::tr("Run journal is invalid or unsupported.") : result.record.error;
                return result;
            }
            if (control.isCancelled()) return result;
            if (operation == HistoryOperation::Repeat)
                result.success = SolverRunStore::restoreInputs(jobDirectory, result.inputs, &result.error, control);
            else if (operation == HistoryOperation::Recover)
                result.success = !result.record.needsRecovery || SolverRunStore::recoverAbandoned(jobDirectory, &result.error, control);
            else if (operation == HistoryOperation::OpenResult)
                result.success = SolverRunStore::verifyResult(jobDirectory, &result.error, control);
            else if (result.record.preparedAvailable)
                result.success = SolverRunStore::verifyPrepared(jobDirectory, result.prepared, &result.error, control);
            else result.success = true;
            if (result.success && operation == HistoryOperation::Recover && result.queue && result.queue->needsRecovery) {
                result.success = SolverRunQueue::recoverAbandoned(queueDirectory, &result.error);
            }
        } catch (const std::exception& exception) {
            result.error = QString::fromUtf8(exception.what());
        } catch (...) {
            result.error = SimulationRunnerWidget::tr("History operation failed unexpectedly.");
        }
        return result;
    }));
}

void SimulationRunnerWidget::cancelHistoryOperation()
{
    if (!historyCancellation_) return;
    historyCancellation_->store(true);
    cancelBtn_->setEnabled(false);
    updateHistoryActions();
    statusLabel_->setText(tr("Status: Cancelling the history operation…"));
}

void SimulationRunnerWidget::openSelectedResult()
{
    const auto entry = selectedHistoryEntry();
    if (!entry || entry->ownershipConflict || entry->state != RunCatalogState::Completed) return;
    if (entry->sourceKind == RunCatalogSourceKind::SolverLibrary) {
        startHistoryOperation(HistoryOperation::OpenResult);
        return;
    }
    const auto manifest = TerminalRunManifest::load(entry->packageDirectory, entry->runId,
        ManifestVerification::ContractOnly);
    if (!manifest.isValid() || !manifest.succeeded()) {
        statusLabel_->setText(tr("Status: Selected run has no completed result package: %1").arg(manifest.error()));
        return;
    }
    // The shared result loader verifies the artifact ledger asynchronously.
    emit openResultRequested(entry->packageDirectory, entry->runId);
}

void SimulationRunnerWidget::openSelectedFolder(const bool inputs)
{
    const auto entry = selectedHistoryEntry();
    if (!entry) return;
    const QString path = inputs || !QFileInfo(entry->packageDirectory).isDir()
        ? entry->requestDirectory : entry->packageDirectory;
    if (!QFileInfo(path).isDir() || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        statusLabel_->setText(tr("Status: Could not open %1").arg(path));
}

void SimulationRunnerWidget::repeatSelected(const bool restart)
{
    if (hasActiveRun()) return;
    const auto entry = selectedHistoryEntry();
    if (entry && entry->ownershipConflict) return;
    if (entry && entry->sourceKind == RunCatalogSourceKind::SolverLibrary) {
        if (restart) {
            statusLabel_->setText(tr("Status: Solver-library checkpoint restart is not supported. Use Repeat with Changes."));
            return;
        }
        startHistoryOperation(HistoryOperation::Repeat);
        return;
    }
    if (!entry || !entry->request) return;
    const auto& request = *entry->request;
    RunProfile profile = RunProfile::fromRequest(request);
    if (profile.inputMode == RunInputMode::CanonicalConfig && QFileInfo(request.configPath()).isFile())
        profile.canonicalConfigPath = request.configPath();
    setRunProfile(profile);
    // A run with a parameter file is restored as a whole (see below).
    if (profile.inputMode != RunInputMode::LegacyParameters) emit runProfileChanged(profile);
    restartFromPackage_ = restart ? entry->packageDirectory : QString();
    restartLabel_->setText(restart
        ? tr("Restart parent: %1. Its manifest/checkpoint will be verified before queuing; the runner checks compatibility.")
            .arg(restartFromPackage_)
        : tr("New run (no restart parent)"));
    if (profile.inputMode == RunInputMode::LegacyParameters) {
        // Profile, gauges and inputs reach the project together, once its
        // parameters and terrain have loaded; a failed restore changes nothing.
        gauges_ = request.gauges;
        setProjectInputsAvailable(false);
        emit restoreRunRequested(profile, request.gauges, request.legacyParametersPath, request.bathymetryPath);
    }
    updateLaunchState();
}

void SimulationRunnerWidget::applyTelemetry(
    const RunTelemetry& telemetry,
    const QString& mode)
{
    session_->setTelemetry(telemetry);
    if (telemetry.progressBasisPoints()) {
        progressBar_->setValue(std::clamp(
            static_cast<int>(*telemetry.progressBasisPoints() / 100U), 0, 100));
    }
    QStringList details{
        telemetry.phase(),
        tr("elapsed %1").arg(FormatDuration(telemetry.elapsedMilliseconds())),
        tr("RAM %1 (peak %2)")
            .arg(FormatBytes(telemetry.workingSetBytes()),
                 FormatBytes(telemetry.peakWorkingSetBytes())),
        tr("staging %1").arg(FormatBytes(telemetry.stagingBytes())),
        tr("health %1").arg(telemetry.health()),
    };
    if (telemetry.progressBasisPoints()) {
        details.insert(
            1, tr("%1%").arg(
                *telemetry.progressBasisPoints() / 100.0, 0, 'f', 2));
    }
    if (telemetry.etaMilliseconds())
        details.append(tr("ETA %1").arg(FormatDuration(*telemetry.etaMilliseconds())));
    if (telemetry.lastCheckpointStep() > 0U) {
        details.append(
            tr("checkpoint %1").arg(telemetry.lastCheckpointStep()));
    }
    if (telemetry.maxCflObserved()) {
        details.append(
            tr("max CFL %1").arg(*telemetry.maxCflObserved(), 0, 'g', 6));
    }
    statusLabel_->setText(
        tr("Status: %1 - %2").arg(mode, details.join(QStringLiteral(" | "))));
}

bool SimulationRunnerWidget::dispatchQueued(const RunCatalogEntry& entry)
{
    if (entry.ownershipConflict || entry.sourceKind != RunCatalogSourceKind::CommandLine) return false;
    if (pluginJob_ || historyWatcher_ || runProfile().engine != RunEngine::CommandLine) return false;
    if (!entry.request || activeRequest_ || processStage_ != ProcessStage::Idle ||
        process_->state() != QProcess::NotRunning) {
        return false;
    }
    const RunRequest request = *entry.request;
    const QString validationError = request.validateForDispatch();
    if (!validationError.isEmpty()) {
        QString outcomeError;
        PersistDispatchOutcome(
            request, false, QStringLiteral("request_not_dispatchable"),
            &outcomeError);
        statusLabel_->setText(
            tr("Status: Queued request %1 is not dispatchable: %2")
                .arg(request.runId, validationError));
        return false;
    }
    RunDispatchClaimResult claim = AcquireRunDispatchClaim(
        request.dispatchLeasePath(), request.dispatcherControlPath(),
        request.runId, request.dispatcherExecutable);
    if (!claim.succeeded()) {
        session_->appendLog(
            QStringLiteral("Queue claim deferred for %1: %2 (%3)\n")
                .arg(request.runId, claim.code, claim.error));
        return false;
    }

    activeRequest_ = request;
    dispatchClaim_ = std::move(claim.claim);
    reattached_ = false;
    reattachedProcess_.reset();
    cancellationRequested_ = false;
    session_->reset();
    logView_->clear();
    progressBar_->setValue(0);
    session_->setState(RunSession::State::Preparing);
    session_->setStartTime(QDateTime::currentDateTime());
    session_->setParFilePath(request.legacyParametersPath);
    session_->setBathymetryPath(request.bathymetryPath);
    session_->setSimulatorPath(request.toolchain.runnerExecutable);
    session_->setOutputDirectory(request.packageDirectory);
    cancelBtn_->setEnabled(true);

    const QFileInfo existingConfig(request.configPath());
    if (existingConfig.exists() && existingConfig.isFile() &&
        !existingConfig.isSymLink()) {
        session_->setState(RunSession::State::Running);
        startStage(
            ProcessStage::Running,
            request.toolchain.runnerExecutable,
            request.runnerArguments());
        statusLabel_->setText(
            tr("Status: Resuming queued dispatch from validated RunConfig..."));
    } else {
        startStage(
            ProcessStage::PreparingConfig,
            request.toolchain.configExecutable,
            request.configArguments());
        statusLabel_->setText(tr("Status: Preparing queued RunConfig..."));
    }
    updateLaunchState();
    return true;
}

int SimulationRunnerWidget::bathymetryTypeForPath(const QString& path) const
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("z"))
        return 0;
    if (suffix == QStringLiteral("asc"))
        return 1;
    return -1;
}

RunProfile SimulationRunnerWidget::launchProfile() const
{
    RunProfile profile = runProfile();
    if (!scenarioSnapshot_.isEmpty() && profile.inputMode == RunInputMode::CanonicalConfig)
        profile.canonicalConfigPath = scenarioSnapshot_;
    return profile;
}

SolverRunOptions SimulationRunnerWidget::solverOptions(ProjectMountLeaseSet sourceLifetime) const
{
    const auto profile = launchProfile();
    const bool canonical = profile.inputMode == RunInputMode::CanonicalConfig;
    SolverRunOptions options;
    options.applicationDataDirectory = ApplicationStoragePaths::standard().durableRoot;
    options.requestedProfileJson = profile.toJson();
    options.gauges = gauges_;
    options.repeatedFrom = repeatedFrom_;
    options.parameterSnapshot = params_ ? params_->toSnapshot() : QJsonObject{};
    options.modelDraft = modelDraft_;
    options.modelId = modelId_;
    options.modelName = modelName_;
    options.rasterImport = selectedRasterImport();
    options.bathymetryPath = canonical ? QString() : bathymetryPath_;
    options.canonicalConfigPath = canonical ? profile.canonicalConfigPath : QString();
    options.libraryPath = profile.solverLibraryPath.trimmed().isEmpty() ? QString() : QFileInfo(profile.solverLibraryPath).absoluteFilePath();
    options.requiredSolverId = profile.solverId;
    options.requiredSolverVersion = profile.solverVersion;
    options.runId = makeRunId();
    options.packageDirectory = QDir(options.applicationDataDirectory).filePath(QStringLiteral("runs/") + options.runId);
    if (!canonical) options.snapshotIntervalOverride = profile.snapshotIntervalSteps;
    options.maximumMemoryBytes = profile.maximumMemoryBytes;
    options.maximumStagingBytes = profile.maximumStagingBytes;
    options.hardTimeoutSeconds = profile.hardTimeoutSeconds;
    options.sourceLifetime = std::move(sourceLifetime);
    return options;
}

void SimulationRunnerWidget::invalidateModelCheck()
{
    ++modelCheckGeneration_;
    if (modelCheckCancellation_) modelCheckCancellation_->store(true);
    const bool hadReport = !modelCheckReport_.isEmpty();
    modelCheckReport_ = {};
    modelCheckFailure_.clear();
    if (hadReport && modelCheckTree_) {
        modelCheckTree_->clear();
        new QTreeWidgetItem(modelCheckTree_, {tr("Model changed"), tr("Recheck"), tr("Run checks its final owned input again.")});
    }
}

bool SimulationRunnerWidget::isModelCheckBusy() const { return modelCheckWatcher_ != nullptr; }

void SimulationRunnerWidget::showModelCheck(const QJsonObject& report)
{
    modelCheckTree_->clear();
    for (const auto& value : report.value(QStringLiteral("stages")).toArray()) {
        const auto stage = value.toObject();
        auto* item = new QTreeWidgetItem(modelCheckTree_, {
            stage.value(QStringLiteral("id")).toString(), stage.value(QStringLiteral("status")).toString(),
            stage.value(QStringLiteral("message")).toString()});
        const auto details = stage.value(QStringLiteral("details")).toObject();
        if (!details.isEmpty()) item->setToolTip(2, QString::fromUtf8(QJsonDocument(details).toJson(QJsonDocument::Indented)).left(16384));
    }
    modelCheckTree_->setVisible(true);
    modelCheckTree_->resizeColumnToContents(0);
    modelCheckTree_->resizeColumnToContents(1);
    preflightView_->setPlainText(QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Indented)).left(1024 * 1024));
}

void SimulationRunnerWidget::checkModel()
{
    if (hasActiveRun() || closeRequested_ || preparingLaunch_ || runProfile().engine != RunEngine::SolverLibrary) return;
    // A scenario snapshot belongs to this check only.
    scenarioSnapshot_.clear();
    const auto forgetSnapshot = qScopeGuard([this] { scenarioSnapshot_.clear(); });
    ProjectMountLeaseSet lifetime;
    bool allowed = true;
    {
        const QScopedValueRollback<bool> preparing(preparingLaunch_, true);
        emit prepareLaunch(&allowed, &lifetime);
    }
    if (!allowed) return;
    auto options = solverOptions(std::move(lifetime));
    const auto generation = ++modelCheckGeneration_;
    modelCheckCancellation_ = std::make_shared<std::atomic_bool>(false);
    const auto cancellation = modelCheckCancellation_;
    auto* watcher = new QFutureWatcher<SolverModelPreflightResult>(this);
    modelCheckWatcher_ = watcher;
    connect(watcher, &QFutureWatcher<SolverModelPreflightResult>::finished, this, [this, watcher, generation] {
        const auto result = watcher->result();
        if (modelCheckWatcher_ != watcher) { watcher->deleteLater(); return; }
        modelCheckWatcher_ = nullptr;
        modelCheckCancellation_.reset();
        watcher->deleteLater();
        const bool current = generation == modelCheckGeneration_;
        if (current) {
            modelCheckReport_ = result.report;
            modelCheckFailure_ = !result.ready && !result.cancelled ? result.error : QString();
            showModelCheck(result.report);
        }
        const QString diagnostic = !current ? tr("Model changed; the obsolete check was discarded.")
            : result.cancelled ? tr("Model check cancelled.") : result.ready
            ? tr("Model and provider capabilities checked. Run prepares and validates its final owned snapshot.")
            : result.error;
        cancelBtn_->setEnabled(false);
        updateLaunchState();
        statusLabel_->setText(diagnostic);
        emit modelCheckFinished(current && result.ready && !result.cancelled, diagnostic);
        completePendingClose();
    });
    updateLaunchState();
    statusLabel_->setText(tr("Checking input data, effective output, resources and provider capabilities…"));
    cancelBtn_->setEnabled(true);
    watcher->setFuture(QtConcurrent::run([options = std::move(options), cancellation] {
        return SolverModelPreflight::check(options, LoadControl{[cancellation] { return cancellation->load(); }, {}});
    }));
}

void SimulationRunnerWidget::cancelModelCheck()
{
    if (!modelCheckWatcher_) return;
    modelCheckCancellation_->store(true);
    cancelBtn_->setEnabled(false);
    statusLabel_->setText(tr("Cancelling the model check…"));
}

void SimulationRunnerWidget::setModelIdentity(const QString& id, const QString& name)
{
    if (modelId_ != id) invalidateModelCheck();
    modelId_ = id;
    modelName_ = name;
}

void SimulationRunnerWidget::setModelDraft(const ModelDraft& draft)
{
    if (!modelDraft_ || *modelDraft_ != draft) invalidateModelCheck();
    modelDraft_ = draft;
    updateLaunchState();
}

RasterImportOptions SimulationRunnerWidget::selectedRasterImport() const
{
    RasterImportOptions options;
    if (modelDraft_) {
        const auto& domain = modelDraft_->domainPreparation;
        const auto source = domain.value(QStringLiteral("source_path")).toString();
        if (!source.isEmpty() && !bathymetryPath_.isEmpty() && ProjectStorage::sameFilePath(source, bathymetryPath_) &&
            domain.contains(QStringLiteral("raster_import")))
            RasterImportOptions::fromJson(domain.value(QStringLiteral("raster_import")).toObject(), options);
    }
    return options;
}

QString SimulationRunnerWidget::rasterLaunchError() const
{
    if (runProfile().engine != RunEngine::CommandLine || runProfile().inputMode != RunInputMode::LegacyParameters) return {};
    const auto options = selectedRasterImport();
    if (options.verticalConvention != QStringLiteral("auto") || options.registrationEnabled || options.noDataEnabled)
        return tr("These source import settings require a prepared canonical scenario for the CLI engine. Prepare the domain and save its scenario first.");
    return {};
}

QString SimulationRunnerWidget::modelLaunchError() const
{
    if (runProfile().engine == RunEngine::SolverLibrary && !inspectedFailure_.isEmpty() &&
        ProjectStorage::sameFilePath(runProfile().solverLibraryPath, inspectedFailurePath_))
        return inspectedFailure_;
    if (runProfile().engine == RunEngine::SolverLibrary && !modelCheckFailure_.isEmpty()) return modelCheckFailure_;
    if (runProfile().engine == RunEngine::SolverLibrary && runProfile().hardTimeoutSeconds > 604800)
        return tr("The isolated solver timeout must be between 1 second and 7 days. Update the run profile before starting.");
    if (modelDraft_ && !modelDraft_->buildings.isEmpty() && runProfile().engine == RunEngine::CommandLine)
        return tr("Building geometry requires a solver library supporting the building API. The CLI engine cannot accept this catalog; choose a compatible solver library before running.");
    return {};
}

void SimulationRunnerWidget::setModelPreparationError(const QString& error)
{
    modelPreparationError_ = error;
    updateLaunchState();
}

void SimulationRunnerWidget::updateLaunchState()
{
    // Never block startup or results viewing: only the Launch action depends
    // on the simulator being present.
    const QString p = simPathEdit_->text().trimmed();
    const QString b = bathymetryPath_.trimmed();
    const RunProfile profile = runProfile();
    const bool library = profile.engine == RunEngine::SolverLibrary;
    const bool hasBuildings = modelDraft_ && !modelDraft_->buildings.isEmpty();
    buildingMethodLabel_->setVisible(hasBuildings);
    buildingMethodLabel_->setText(tr("Building method: sealed rigid obstacles on one Cartesian grid. "
        "Published object forces and moments contain the hydrostatic pressure component only, about each recorded reference point. "
        "Solver support and geometry are checked before calculation. Structural strength and RF compliance are not calculated."));
    solverPathLabel_->setText(library ? tr("Solver library:") : tr("Solver backend:"));
    simPathEdit_->setPlaceholderText(library
        ? tr("Select a compatible solver library; preparation and viewing work without it...")
        : tr("Path to simulator executable (optional — viewing works without it)..."));
    inspectSolverBtn_->setVisible(library);
    launchBtn_->setText(library ? tr("Run Simulation") : tr("Queue Simulation"));
    cancelQueuedBtn_->setVisible(!library || queuedSolverCount_ > 0);
    const bool queueVisible = library || queuedSolverCount_ > 0 || solverQueueRunning_ || solverQueueDispatch_;
    enqueueSolverBtn_->setVisible(library);
    startSolverQueueBtn_->setVisible(queueVisible);
    pauseSolverQueueBtn_->setVisible(queueVisible);
    solverQueueStatus_->setVisible(queueVisible);
    startSolverQueueBtn_->setEnabled(!closeRequested_ && !solverQueueRunning_ && queuedSolverCount_ > 0);
#ifndef Q_OS_WIN
    startSolverQueueBtn_->setEnabled(false);
#endif
    pauseSolverQueueBtn_->setEnabled(solverQueueRunning_);
    cancelQueuePreparationBtn_->setVisible(queuePreparationWatcher_ != nullptr);
    cancelQueuePreparationBtn_->setEnabled(queuePreparationWatcher_ && queuePreparationCancellation_ && !queuePreparationCancellation_->load());
    solverQueueStatus_->setText(tr("DLL queue: %1; %2 pending. Opening the application leaves it paused. Each entry keeps its own model and solver identity. Checkpoint continuation is unavailable. Pinned-provider queue support currently requires Windows.")
        .arg(solverQueueRunning_ ? tr("started by this window") : tr("paused")).arg(queuedSolverCount_) +
        (solverQueueDiagnostic_.isEmpty() ? QString() : QLatin1Char('\n') + solverQueueDiagnostic_));
    cancelPreflightBtn_->setVisible(!library);
    repeatBtn_->setVisible(true);
    restartBtn_->setVisible(true);
    restartLabel_->setVisible(!library);
    clearRestartBtn_->setVisible(!library);
    closePolicyLabel_->setText(library || pluginJob_
        ? tr("Solver libraries run in a separate application process. Cancel requests a cooperative stop, then ends an unresponsive host after a grace period. The run profile sets the hard time limit.")
        : tr("Closing this window requests cancellation of its active run and stops the runner after a grace period. Queued requests stay in history and resume when a UI dispatcher is available."));
    const bool checking = inspectionWatcher_ || modelCheckWatcher_;
    const bool configurationEditable = !checking && !pluginJob_ && !queuePreparationWatcher_ && !queueDispatchWatcher_ && !historyWatcher_ && !closeRequested_ && !pendingRequest_ &&
        (!preflightProcess_ || preflightProcess_->state() == QProcess::NotRunning);
    profileEditor_->setEnabled(configurationEditable);
    simPathEdit_->setEnabled(configurationEditable);
    browseBtn_->setEnabled(configurationEditable);
    inspectSolverBtn_->setEnabled(configurationEditable);
    bathPathEdit_->setEnabled(configurationEditable);
    browseBathBtn_->setEnabled(configurationEditable);
    checkModelBtn_->setVisible(library);
    checkModelBtn_->setEnabled(library && !hasActiveRun() && !closeRequested_ && profileEditor_->isValid());
    updateHistoryActions();
    const bool queueSourceReady = profile.inputMode == RunInputMode::CanonicalConfig
        ? QFileInfo(profile.canonicalConfigPath).isFile() || sharedScenarioAvailable_
        : projectInputsAvailable_ && params_ && QFileInfo(b).isFile();
    enqueueSolverBtn_->setEnabled(library && !closeRequested_ && !checking && !queuePreparationWatcher_ && !queueDispatchWatcher_ &&
        !historyWatcher_ && !activeRequest_ && !pendingRequest_ && queueSourceReady && QFileInfo(profile.solverLibraryPath).isFile() &&
        profileEditor_->isValid() && modelPreparationError_.isEmpty() && modelLaunchError().isEmpty());
#ifndef Q_OS_WIN
    enqueueSolverBtn_->setEnabled(false);
    enqueueSolverBtn_->setToolTip(tr("Pinned-provider DLL queues currently require Windows."));
#endif
    if (checking) { launchBtn_->setEnabled(false); return; }
    const QString preparationError = !modelPreparationError_.isEmpty() ? modelPreparationError_
        : !modelLaunchError().isEmpty() ? modelLaunchError() : rasterLaunchError();
    if (!preparationError.isEmpty() && !pluginJob_ && !activeRequest_ && !pendingRequest_) {
        launchBtn_->setEnabled(false);
        launchBtn_->setToolTip(preparationError);
        statusLabel_->setText(tr("Status: %1").arg(preparationError));
        return;
    }
    if (library && !activeRequest_ && !pendingRequest_) {
        const bool canonical = profile.inputMode == RunInputMode::CanonicalConfig;
        const QFileInfo module(profile.solverLibraryPath);
        const bool modulePresent = module.isFile() && !module.isSymLink();
        const bool inputsReady = canonical ? QFileInfo(profile.canonicalConfigPath).isFile() || sharedScenarioAvailable_
            : projectInputsAvailable_ && params_ && QFileInfo(b).isFile();
        launchBtn_->setEnabled(!closeRequested_ && !pluginJob_ && !queuePreparationWatcher_ && !queueDispatchWatcher_ && !historyWatcher_ && inputsReady && modulePresent && profileEditor_->isValid());
        launchBtn_->setToolTip(modulePresent
            ? tr("The application prepares the data and checks solver compatibility before calculation.")
            : tr("No compatible solver is configured. Preparation and result viewing are available."));
        if (pluginJob_ || queuePreparationWatcher_ || queueDispatchWatcher_ || historyWatcher_) return;
        if (!profileEditor_->isValid())
            statusLabel_->setText(tr("Status: Correct the run profile values before starting."));
        else if (!modulePresent)
            statusLabel_->setText(tr("Status: No compatible solver installed — select a solver library. Preparation and viewing are available."));
        else if (!inputsReady)
            statusLabel_->setText(tr("Status: Select valid calculation inputs before starting."));
        else
            statusLabel_->setText(tr("Status: Ready to prepare data; solver compatibility will be checked at start."));
        return;
    }
    RunToolchain toolchain = discoverToolchain(p);
    if (!profile.toolchain.configExecutable.isEmpty()) toolchain.configExecutable = profile.toolchain.configExecutable;
    if (!profile.toolchain.runnerExecutable.isEmpty()) toolchain.runnerExecutable = profile.toolchain.runnerExecutable;
    if (!profile.toolchain.backendExecutable.isEmpty()) toolchain.backendExecutable = profile.toolchain.backendExecutable;
    const bool canonical = profile.inputMode == RunInputMode::CanonicalConfig;
    const bool backendReady = canonical || QFileInfo(toolchain.backendExecutable).isFile();
    const bool toolsReady = QFileInfo(toolchain.configExecutable).isFile() &&
        QFileInfo(toolchain.runnerExecutable).isFile();
    const bool bathReady = !b.isEmpty() && QFileInfo::exists(b);
    const bool inputsReady = canonical ? QFileInfo(profile.canonicalConfigPath).isFile() || sharedScenarioAvailable_
        : projectInputsAvailable_ && bathReady && params_;
    const bool ready = !closeRequested_ && !pluginJob_ && !historyWatcher_ && inputsReady && backendReady && toolsReady && profileEditor_->isValid() &&
        !pendingRequest_ && (!preflightProcess_ || preflightProcess_->state() == QProcess::NotRunning);
    launchBtn_->setEnabled(ready);
    launchBtn_->setToolTip(canonical || projectInputsAvailable_ ? QString() :
        tr("Repair the project inputs before queuing a new simulation."));
    if (pluginJob_ || historyWatcher_ || processStage_ != ProcessStage::Idle || activeRequest_ || pendingRequest_)
        return;
    if (!profileEditor_->isValid())
        statusLabel_->setText(tr("Status: Correct the run profile values before queuing."));
    else if (canonical && !inputsReady)
        statusLabel_->setText(tr("Status: Select an existing canonical RunConfig JSON."));
    else if (!canonical && !projectInputsAvailable_)
        statusLabel_->setText(tr("Status: Idle - repair the project inputs before queuing a simulation"));
    else if (ready)
        statusLabel_->setText(tr("Status: Idle (stable runner toolchain and inputs ready)"));
    else if (backendReady && !toolsReady)
        statusLabel_->setText(
            tr("Status: Idle - tsunami-config/tsunami-run toolchain not found"));
    else if (backendReady && b.isEmpty())
        statusLabel_->setText(tr("Status: Idle - bathymetry not selected"));
    else if (backendReady && !bathReady)
        statusLabel_->setText(tr("Status: Idle - bathymetry not found at the given path"));
    else if (backendReady)
        statusLabel_->setText(tr("Status: Idle - parameters not selected"));
    else if (p.isEmpty())
        statusLabel_->setText(tr("Status: Idle — solver backend not configured (results viewing available)"));
    else
        statusLabel_->setText(tr("Status: Idle — solver backend not found at the given path"));
}
