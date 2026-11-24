#pragma once

#include "model/ProjectStorage.h"

#include <QThread>
#include <atomic>

// Owns only value snapshots. Project/QWidget publication stays on the GUI
// thread, after this worker has finished.
class AsyncProjectStorage : public QThread
{
    Q_OBJECT
public:
    explicit AsyncProjectStorage(const QString& sourcePath, QObject* parent = nullptr);
    AsyncProjectStorage(WorkspaceDocument snapshot, const QString& sourceProjectPath,
                        const QString& destination, ProjectStorageMode mode,
                        QObject* parent = nullptr,
                        ProjectMountLeaseSet sourceLifetime = {});
    ~AsyncProjectStorage() override;
    bool succeeded() const { return success_; } // after finished/wait only
    QString errorString() const { return error_; }
    ProjectStorageDocument takeDocument();
    void setExpectedRevision(const ProjectFileRevision& revision);
    ProjectFileRevision writtenRevision() const { return writtenRevision_; }
    const WorkspaceDocument& writtenDocument() const { return writtenDocument_; }
    bool cancellationRequested() const { return cancelled_.load(); }

public slots:
    void cancel();

signals:
    void storageProgress(quint64 bytesCompleted, quint64 bytesTotal,
                         quint64 filesCompleted, quint64 filesTotal);

protected:
    void run() override;

private:
    bool saving_ = false;
    QString path_;
    QString sourceProjectPath_;
    WorkspaceDocument snapshot_;
    ProjectMountLeaseSet sourceLifetime_;
    ProjectStorageMode mode_ = ProjectStorageMode::ExternalLinks;
    ProjectStorageDocument opened_;
    ProjectFileRevision expectedRevision_;
    ProjectFileRevision writtenRevision_;
    WorkspaceDocument writtenDocument_;
    QString error_;
    bool success_ = false;
    std::atomic_bool cancelled_{false};
};
