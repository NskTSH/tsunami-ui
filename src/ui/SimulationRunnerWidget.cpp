#include "SimulationRunnerWidget.h"
#include "model/ApplicationStateRepository.h"
#include "model/RunSession.h"
#include "model/ParameterSet.h"
#include "model/RunCatalog.h"
#include "model/InstalledToolchainDiscovery.h"
#include "model/RunLifecycleControl.h"
#include "model/RunTelemetry.h"
#include "model/TerminalRunManifest.h"

#include <QProcess>
#include <QPushButton>
#include <QProgressBar>
#include <QTextEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFileDialog>
#include <QFileInfo>
#include <QRegularExpression>
#include <QDateTime>
#include <QMessageBox>
#include <QTimer>
#include <QCoreApplication>
#include <QDir>
#include <QUuid>

#include <algorithm>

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

} // namespace

SimulationRunnerWidget::SimulationRunnerWidget(QWidget* parent)
    : QWidget(parent),
      session_(new RunSession(this)),
      process_(new QProcess(this))
{
    setupUI();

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
    const QString sim = discoverSimulator();
    if (!sim.isEmpty())
        simPathEdit_->setText(sim);
    updateLaunchState();
    historyTimer_ = new QTimer(this);
    connect(historyTimer_, &QTimer::timeout,
            this, &SimulationRunnerWidget::refreshHistoryAndRecovery);
    historyTimer_->start(2000);
    refreshHistoryAndRecovery();
}

void SimulationRunnerWidget::setSimulatorPath(const QString& path)
{
    simPathEdit_->setText(path.trimmed());
    updateLaunchState();
}

void SimulationRunnerWidget::setupUI()
{
    auto* layout = new QVBoxLayout(this);

    // Simulator path
    auto* pathRow = new QHBoxLayout;
    pathRow->addWidget(new QLabel(tr("Solver backend:")));
    simPathEdit_ = new QLineEdit;
    simPathEdit_->setPlaceholderText(tr("Path to simulator executable (optional — viewing works without it)..."));
    connect(simPathEdit_, &QLineEdit::textChanged, this, [this](const QString&) { updateLaunchState(); });
    pathRow->addWidget(simPathEdit_, 1);
    browseBtn_ = new QPushButton(tr("Browse..."));
    connect(browseBtn_, &QPushButton::clicked, this, [this]() {
        QString path = QFileDialog::getOpenFileName(
            this, tr("Select Simulator"), QString(),
            tr("Executables (*.exe);;All Files (*)"));
        if (!path.isEmpty())
            simPathEdit_->setText(path);
    });
    pathRow->addWidget(browseBtn_);
    layout->addLayout(pathRow);

    auto* bathRow = new QHBoxLayout;
    bathRow->addWidget(new QLabel(tr("Bathymetry:")));
    bathPathEdit_ = new QLineEdit;
    bathPathEdit_->setPlaceholderText(tr("Path to ASC/Z bathymetry used by the simulation..."));
    connect(bathPathEdit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        bathymetryPath_ = text.trimmed();
        updateLaunchState();
    });
    bathRow->addWidget(bathPathEdit_, 1);
    browseBathBtn_ = new QPushButton(tr("Browse..."));
    connect(browseBathBtn_, &QPushButton::clicked, this, [this]() {
        QString path = QFileDialog::getOpenFileName(
            this, tr("Select Bathymetry"), QString(),
            tr("Grid Files (*.asc *.z);;ASC Files (*.asc);;Z Files (*.z);;All Files (*)"));
        if (!path.isEmpty())
            bathPathEdit_->setText(path);
    });
    bathRow->addWidget(browseBathBtn_);
    layout->addLayout(bathRow);

    // Control buttons
    auto* btnRow = new QHBoxLayout;
    launchBtn_ = new QPushButton(tr("Queue Simulation"));
    connect(launchBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::launch);
    btnRow->addWidget(launchBtn_);

    cancelBtn_ = new QPushButton(tr("Cancel"));
    cancelBtn_->setEnabled(false);
    connect(cancelBtn_, &QPushButton::clicked, this, &SimulationRunnerWidget::cancel);
    btnRow->addWidget(cancelBtn_);

    cancelQueuedBtn_ = new QPushButton(tr("Cancel Selected Queued"));
    cancelQueuedBtn_->setEnabled(false);
    connect(cancelQueuedBtn_, &QPushButton::clicked,
            this, &SimulationRunnerWidget::cancelSelectedQueued);
    btnRow->addWidget(cancelQueuedBtn_);

    btnRow->addStretch();
    layout->addLayout(btnRow);

    // Status and progress
    statusLabel_ = new QLabel(tr("Status: Idle"));
    layout->addWidget(statusLabel_);

    progressBar_ = new QProgressBar;
    progressBar_->setRange(0, 100);
    progressBar_->setValue(0);
    layout->addWidget(progressBar_);

    layout->addWidget(new QLabel(tr("Run queue and history:")));
    historyList_ = new QListWidget;
    historyList_->setMaximumHeight(140);
    connect(historyList_, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem* current) {
        const bool queued = current != nullptr &&
            current->data(Qt::UserRole + 1).toInt() ==
                static_cast<int>(RunCatalogState::Queued);
        cancelQueuedBtn_->setEnabled(queued);
    });
    layout->addWidget(historyList_);

    // Log view
    logView_ = new QTextEdit;
    logView_->setReadOnly(true);
    logView_->setFont(QFont("Consolas", 9));
    layout->addWidget(logView_, 1);
}

void SimulationRunnerWidget::setParameterSet(ParameterSet* params)
{
    params_ = params;
    updateLaunchState();
}

SimulationRunnerWidget::~SimulationRunnerWidget()
{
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
    const QString backendPath = simPathEdit_->text().trimmed();
    if (!params_) {
        QMessageBox::warning(this, tr("Error"), tr("No parameter set is selected."));
        return;
    }
    const QString bathPath = bathymetryPath_.trimmed();
    if (bathPath.isEmpty()) {
        QMessageBox::warning(this, tr("Error"), tr("Please select a bathymetry file."));
        return;
    }
    if (!QFileInfo::exists(bathPath)) {
        QMessageBox::warning(this, tr("Error"), tr("Bathymetry file not found: %1").arg(bathPath));
        return;
    }
    const int bathType = bathymetryTypeForPath(bathPath);
    if (bathType < 0) {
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
    if (!QDir().mkpath(requestDirectory)) {
        QMessageBox::warning(
            this, tr("Error"),
            tr("Cannot create request directory: %1").arg(requestDirectory));
        return;
    }
    const QString runParPath =
        QDir(requestDirectory).filePath(QStringLiteral("scenario.par"));
    if (!params_->saveRunFile(runParPath, bathType)) {
        QMessageBox::warning(
            this, tr("Error"),
            tr("Cannot write immutable run parameter snapshot: %1").arg(runParPath));
        return;
    }

    RunRequest request;
    request.runId = runId;
    request.requestDirectory = QFileInfo(requestDirectory).absoluteFilePath();
    request.packageDirectory = QFileInfo(packageDirectory).absoluteFilePath();
    request.legacyParametersPath = QFileInfo(runParPath).absoluteFilePath();
    request.bathymetryPath = QFileInfo(bathPath).absoluteFilePath();
    request.toolchain = discoverToolchain(backendPath);
    request.dispatcherExecutable = QFileInfo(
        QCoreApplication::applicationFilePath()).absoluteFilePath();
    request.snapshotIntervalSteps = static_cast<quint64>(
        std::max(1, params_->timesteps() / 100));
    const double horizon = params_->deltaT() * params_->timesteps();
    request.checkpointIntervalSeconds =
        std::max(params_->deltaT(), std::min(300.0, horizon / 10.0));

    const QString validationError = request.validate();
    if (!validationError.isEmpty()) {
        QMessageBox::warning(
            this, tr("Run request rejected"), validationError);
        return;
    }
    QString persistError;
    if (!request.persist(&persistError)) {
        QMessageBox::warning(
            this, tr("Error"),
            tr("Cannot persist run request: %1").arg(persistError));
        return;
    }

    // Remember only the backend chosen by the operator. The versioned runner
    // and config adapter are discovered as one compatible toolchain.
    ApplicationStateRepository().setSimulatorPath(
        request.toolchain.backendExecutable);

    session_->appendLog(
        QStringLiteral("Queued durable run request %1.\n").arg(request.runId));
    statusLabel_->setText(
        tr("Status: Queued %1").arg(request.runId));
    refreshHistoryAndRecovery();
}

void SimulationRunnerWidget::cancel()
{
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

void SimulationRunnerWidget::refreshHistoryAndRecovery()
{
    const QList<RunCatalogEntry> entries = RunCatalog::scan(runsBaseDirectory());
    const QString selectedRunId = historyList_->currentItem()
        ? historyList_->currentItem()->data(Qt::UserRole).toString()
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
            detail = QStringLiteral("telemetry rejected: ") + entry.telemetryError;
        auto* item = new QListWidgetItem(
            QStringLiteral("%1  %2  %3%4")
                .arg(entry.updatedAtUtc.toLocalTime().toString(
                         QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                     entry.runId,
                     RunCatalog::stateText(entry.state),
                     detail.isEmpty()
                          ? QString()
                          : QStringLiteral("  [") + detail + QLatin1Char(']')),
            historyList_);
        item->setData(Qt::UserRole, entry.runId);
        item->setData(Qt::UserRole + 1, static_cast<int>(entry.state));
        if (entry.runId == selectedRunId)
            historyList_->setCurrentItem(item);
    }

    if (activeRequest_) {
        const auto current = std::find_if(
            entries.cbegin(), entries.cend(), [this](const RunCatalogEntry& entry) {
                return entry.runId == activeRequest_->runId;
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
                return entry.runId == activeRequest_->runId &&
                    (entry.state == RunCatalogState::Active ||
                     entry.state == RunCatalogState::Cancelling);
            });
        if (!stillActive) {
            finishLocalFailure(
                tr("Reattached runner ended without a terminal manifest."));
        }
        return;
    }

    if (processStage_ == ProcessStage::Idle && !activeRequest_) {
        const auto found = std::find_if(
            entries.cbegin(), entries.cend(), [](const RunCatalogEntry& entry) {
                return entry.state == RunCatalogState::Active ||
                    entry.state == RunCatalogState::Cancelling;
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
                return entry.state == RunCatalogState::Preparing;
            });
        if (!anotherDispatcherIsPreparing) {
            const auto queued = std::find_if(
                entries.crbegin(), entries.crend(), [](const RunCatalogEntry& entry) {
                    return entry.state == RunCatalogState::Queued &&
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
    const QListWidgetItem* item = historyList_->currentItem();
    if (item == nullptr) return;
    const QString runId = item->data(Qt::UserRole).toString();
    const QList<RunCatalogEntry> entries = RunCatalog::scan(runsBaseDirectory());
    const auto found = std::find_if(
        entries.cbegin(), entries.cend(), [&](const RunCatalogEntry& entry) {
            return entry.runId == runId &&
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

void SimulationRunnerWidget::updateLaunchState()
{
    // Never block startup or results viewing: only the Launch action depends
    // on the simulator being present.
    const QString p = simPathEdit_->text().trimmed();
    const QString b = bathymetryPath_.trimmed();
    const RunToolchain toolchain = discoverToolchain(p);
    const bool backendReady = !toolchain.backendExecutable.isEmpty();
    const bool toolsReady = !toolchain.configExecutable.isEmpty() &&
        !toolchain.runnerExecutable.isEmpty();
    const bool bathReady = !b.isEmpty() && QFileInfo::exists(b);
    const bool ready = backendReady && toolsReady && bathReady && params_;
    launchBtn_->setEnabled(ready);
    if (processStage_ != ProcessStage::Idle || activeRequest_)
        return;
    if (ready)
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
