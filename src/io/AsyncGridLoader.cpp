#include "AsyncGridLoader.h"

#include <QElapsedTimer>

#include <utility>

AsyncGridLoader::AsyncGridLoader(GridDataset* dataset, const QString& path,
                                 FileType type, QObject* parent,
                                 std::function<bool()> canPublish, const RasterImportOptions& options)
    : QThread(parent), dataset_(dataset), path_(path), type_(type),
      canPublish_(std::move(canPublish)), rasterImport_(options)
{
    // Retain before QThread::start can race with project replacement.
    sourceLifetimeReady_ = ProjectMountStore::retainPaths({path_}, sourceLifetime_, &sourceLifetimeError_);
    // Apply on the owning thread after run() has returned. In particular,
    // consumers may safely deleteLater() the loader from loadFinished.
    connect(this, &QThread::finished, this, [this]() {
        if (success_ && cancelled_.load()) {
            success_ = false;
            error_ = tr("Grid loading was cancelled.");
            parsed_ = {};
        }
        if (success_ && canPublish_ && !canPublish_()) {
            success_ = false;
            error_ = tr("Grid loading was superseded by a newer project request.");
            parsed_ = {};
        }
        if (success_ && dataset_) {
            dataset_->applyParsedData(std::move(parsed_));
        } else if (success_) {
            success_ = false;
            error_ = tr("The target grid was closed before loading finished.");
        }
        emit loadFinished(success_);
    }, Qt::QueuedConnection);
}

AsyncGridLoader::~AsyncGridLoader()
{
    // Reading checks cancellation at each bounded block/row. Join before the
    // worker-written members are destroyed when the owning window closes.
    cancel();
    wait();
}

void AsyncGridLoader::cancel()
{
    // Retain cancellation if the worker has ended but publication is queued.
    cancelled_.store(true);
    requestInterruption();
}

void AsyncGridLoader::run()
{
    if (!sourceLifetimeReady_) { error_ = sourceLifetimeError_.isEmpty() ? tr("Grid source lifetime is unavailable.") : sourceLifetimeError_; return; }
    emit loadProgress(tr("Loading grid: %1").arg(path_));

    QElapsedTimer progressTimer;
    progressTimer.start();
    qint64 lastReportedBytes = 0;
    GridDataset::LoadCallbacks callbacks;
    callbacks.isCancelled = [this]() {
        return cancelled_.load() || isInterruptionRequested();
    };
    callbacks.progress = [this, &progressTimer, &lastReportedBytes](qint64 bytesRead, qint64 totalBytes) {
        if (bytesRead == 0 || (bytesRead > 0 && lastReportedBytes == 0) ||
            bytesRead == totalBytes || progressTimer.elapsed() >= 100) {
            emit loadProgressBytes(bytesRead, totalBytes);
            const int percent = totalBytes > 0
                ? static_cast<int>(100.0 * static_cast<double>(bytesRead) / static_cast<double>(totalBytes))
                : 0;
            emit loadProgress(tr("Loading grid: %1 (%2%)").arg(path_).arg(percent));
            lastReportedBytes = bytesRead;
            progressTimer.restart();
        }
    };
    GridDataset staged;
    switch (type_) {
    case ASC: success_ = staged.loadASC(path_, &error_, callbacks, rasterImport_); break;
    case Z: success_ = staged.loadZ(path_, &error_, callbacks, rasterImport_); break;
    case HDF5: success_ = staged.loadHdf5(path_, &error_, callbacks, rasterImport_); break;
    case Auto: success_ = staged.loadFile(path_, &error_, callbacks, rasterImport_); break;
    }
    if (success_)
        parsed_ = staged.takeParsedData();
}
