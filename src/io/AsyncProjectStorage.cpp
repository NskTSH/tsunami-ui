#include "AsyncProjectStorage.h"

#include <QElapsedTimer>

#include <exception>
#include <utility>

AsyncProjectStorage::AsyncProjectStorage(const QString& sourcePath, QObject* parent)
    : QThread(parent), path_(sourcePath)
{
}

AsyncProjectStorage::AsyncProjectStorage(WorkspaceDocument snapshot, const QString& sourceProjectPath,
                                       const QString& destination, const ProjectStorageMode mode,
                                       QObject* parent, ProjectMountLeaseSet sourceLifetime)
    : QThread(parent), saving_(true), path_(destination), sourceProjectPath_(sourceProjectPath),
      snapshot_(std::move(snapshot)), sourceLifetime_(std::move(sourceLifetime)), mode_(mode)
{
}

AsyncProjectStorage::~AsyncProjectStorage()
{
    cancel();
    wait();
}

void AsyncProjectStorage::cancel() { cancelled_.store(true); }

void AsyncProjectStorage::setExpectedRevision(const ProjectFileRevision& revision)
{
    Q_ASSERT(!isRunning());
    expectedRevision_ = revision;
}

ProjectStorageDocument AsyncProjectStorage::takeDocument()
{
    Q_ASSERT(!isRunning());
    return std::move(opened_);
}

void AsyncProjectStorage::run()
{
    QElapsedTimer clock;
    clock.start();
    qint64 lastReport = -50;
    quint64 lastFiles = 0;
    const LoadControl control{[this] { return cancelled_.load(); }, [&](const LoadProgress& progress) {
        const qint64 now = clock.elapsed();
        // Hash, source-read and ZIP-write callbacks interleave. Throttle the
        // entire stream so large files cannot flood the GUI event queue.
        if (progress.datasetsCompleted == lastFiles && now - lastReport < 50) return;
        lastFiles = progress.datasetsCompleted;
        lastReport = now;
        emit storageProgress(progress.bytesCompleted, progress.bytesTotal,
            progress.datasetsCompleted, progress.datasetsTotal);
    }};
    try {
        if (control.isCancelled()) {
            error_ = QStringLiteral("Project operation cancelled.");
            return;
        }
        if (saving_) {
            if (ProjectStorage::sameFilePath(sourceProjectPath_, path_) && !expectedRevision_.isValid()) {
                error_ = QStringLiteral("An existing project save requires its loaded source revision. Reopen it or choose another filename.");
                return;
            }
            ProjectStoragePlan plan;
            success_ = ProjectStorage::prepare(snapshot_, sourceProjectPath_, path_, mode_, plan, &error_, control) &&
                ProjectStorage::write(plan, path_, &error_, control, expectedRevision_, &writtenRevision_);
            if (success_) writtenDocument_ = std::move(plan.publishedDocument);
        } else {
            success_ = ProjectStorage::read(path_, opened_, &error_, control);
        }
    } catch (const std::exception& exception) {
        error_ = QStringLiteral("Project storage failed: %1").arg(QString::fromUtf8(exception.what()));
    } catch (...) {
        error_ = QStringLiteral("Project storage failed unexpectedly.");
    }
}
