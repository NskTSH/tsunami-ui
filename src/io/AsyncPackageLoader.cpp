#include "AsyncPackageLoader.h"

#include "model/ResultDataset.h"

#include <QElapsedTimer>

#include <exception>

AsyncPackageLoader::AsyncPackageLoader(
    const QString& path, const QString& expectedRunId,
    const int gridRows, const int gridColumns, QObject* parent,
    const QString& expectedManifestSha256)
    : QThread(parent), path_(path), expectedRunId_(expectedRunId),
      expectedManifestSha256_(expectedManifestSha256),
      staged_(std::make_unique<ResultDataset>())
{
    sourceLifetimeReady_ = ProjectMountStore::retainPaths({path_}, sourceLifetime_, &sourceLifetimeError_);
    staged_->setExpectedGridDims(gridRows, gridColumns);
    connect(this, &QThread::finished, this, [this]() {
        // Cancellation may arrive after run() returned but before the queued
        // completion is delivered. It must still prevent publication.
        if (isCancelled()) {
            success_ = false;
            error_ = tr("Result package loading was cancelled.");
        }
        emit loadFinished(success_, error_);
    }, Qt::QueuedConnection);
}

AsyncPackageLoader::~AsyncPackageLoader()
{
    cancel();
    wait();
}

void AsyncPackageLoader::cancel()
{
    cancelled_.store(true, std::memory_order_release);
    requestInterruption();
}

void AsyncPackageLoader::run()
{
    if (!sourceLifetimeReady_) { error_ = sourceLifetimeError_.isEmpty() ? tr("Result package source lifetime is unavailable.") : sourceLifetimeError_; return; }
    QElapsedTimer progressTimer;
    progressTimer.start();
    QString previousPhase;
    LoadControl control;
    control.cancelled = [this]() { return isCancelled(); };
    control.progress = [this, &progressTimer, &previousPhase](const LoadProgress& value) {
        // Bounded reads can produce thousands of reports. Limit queued UI work
        // without reducing the frequency of cancellation checks in the reader.
        if (value.phase != previousPhase || progressTimer.elapsed() >= 33 ||
            (value.datasetsTotal > 0 && value.datasetsCompleted == value.datasetsTotal)) {
            previousPhase = value.phase;
            progressTimer.restart();
            emit loadProgress(value.phase, value.bytesCompleted, value.bytesTotal,
                              value.datasetsCompleted, value.datasetsTotal);
        }
    };
    try {
        success_ = !isCancelled() &&
            staged_->loadRunPackage(path_, expectedRunId_, &error_, control, expectedManifestSha256_);
    } catch (const std::exception& exception) {
        error_ = tr("Result package loading failed: %1")
            .arg(QString::fromUtf8(exception.what()));
        success_ = false;
    } catch (...) {
        error_ = tr("Result package loading failed unexpectedly.");
        success_ = false;
    }
}

QString AsyncPackageLoader::admittedRunId() const
{
    return isFinished() && success_ && !isCancelled() ? staged_->runId() : QString();
}

bool AsyncPackageLoader::adoptInto(ResultDataset& target, QString* error)
{
    if (error) error->clear();
    if (QThread::currentThread() != thread() || target.thread() != thread() ||
        !isFinished() || !success_ || isCancelled()) {
        if (error) *error = isCancelled() ? tr("Result package loading was cancelled.")
            : tr("Result package admission is not ready for publication.");
        return false;
    }
    wait();
    return target.moveAdmittedDataFrom(*staged_, error);
}

AsyncResultFrameLoader::AsyncResultFrameLoader(
    const ResultDataset::FrameReadRequest& request, QObject* parent)
    : QThread(parent), request_(request)
{
    // The immutable request already owns its model's source lease; also admit
    // manually constructed requests before the thread is scheduled.
    sourceLifetimeReady_ = !request_.sourceLifetime.empty() ||
        ProjectMountStore::retainPaths({request_.path}, request_.sourceLifetime, &sourceLifetimeError_);
    connect(this, &QThread::finished, this, [this]() {
        if (isCancelled()) error_ = tr("Result frame loading was cancelled.");
        emit loadFinished(frame_ != nullptr && !isCancelled(), error_);
    }, Qt::QueuedConnection);
}

AsyncResultFrameLoader::~AsyncResultFrameLoader()
{
    cancel();
    wait();
}

void AsyncResultFrameLoader::cancel()
{
    cancelled_.store(true, std::memory_order_release);
    requestInterruption();
}

void AsyncResultFrameLoader::run()
{
    if (!sourceLifetimeReady_) { error_ = sourceLifetimeError_.isEmpty() ? tr("Result frame source lifetime is unavailable.") : sourceLifetimeError_; return; }
    QElapsedTimer progressTimer;
    progressTimer.start();
    QString previousPhase;
    LoadControl control;
    control.cancelled = [this]() { return isCancelled(); };
    control.progress = [this, &progressTimer, &previousPhase](const LoadProgress& value) {
        if (value.phase != previousPhase || progressTimer.elapsed() >= 33) {
            previousPhase = value.phase;
            progressTimer.restart();
            emit loadProgress(value.phase, value.bytesCompleted, value.bytesTotal);
        }
    };
    try {
        if (!isCancelled()) frame_ = ResultDataset::readFrame(request_, control);
        if (!frame_) error_ = tr("Result frame could not be verified or decoded.");
    } catch (const std::exception& exception) {
        error_ = tr("Result frame loading failed: %1")
            .arg(QString::fromUtf8(exception.what()));
    } catch (...) {
        error_ = tr("Result frame loading failed unexpectedly.");
    }
}

std::shared_ptr<FrameData> AsyncResultFrameLoader::loadedFrame() const
{
    return isFinished() && !isCancelled() ? frame_ : nullptr;
}

bool AsyncResultFrameLoader::publishInto(ResultDataset& target, QString* error)
{
    if (error) error->clear();
    if (QThread::currentThread() != thread() || target.thread() != thread() ||
        !isFinished() || !frame_ || isCancelled()) {
        if (error) *error = isCancelled() ? tr("Result frame loading was cancelled.")
            : tr("Result frame is not ready for publication.");
        return false;
    }
    wait();
    return target.publishFrame(request_, frame_, error);
}
