#pragma once

#include <QThread>
#include <QString>
#include "model/ResultDataset.h"

#include <atomic>
#include <memory>

// Owns a private staging model. Only adoptInto(), on the owner thread after
// loadFinished, can publish admitted data to a live model.
class AsyncPackageLoader final : public QThread
{
    Q_OBJECT

public:
    AsyncPackageLoader(const QString& path, const QString& expectedRunId,
                       int gridRows, int gridColumns, QObject* parent = nullptr,
                       const QString& expectedManifestSha256 = {});
    ~AsyncPackageLoader() override;

    void cancel();
    bool isCancelled() const { return cancelled_.load(std::memory_order_acquire); }
    bool adoptInto(ResultDataset& target, QString* error = nullptr);
    QString admittedRunId() const;

signals:
    void loadProgress(const QString& phase, quint64 bytesCompleted,
                      quint64 bytesTotal, quint64 datasetsCompleted,
                      quint64 datasetsTotal);
    void loadFinished(bool success, const QString& error);

protected:
    void run() override;

private:
    QString path_;
    QString expectedRunId_;
    QString expectedManifestSha256_;
    std::unique_ptr<ResultDataset> staged_;
    std::atomic<bool> cancelled_{false};
    bool success_ = false;
    QString error_;
    ProjectMountLeaseSet sourceLifetime_;
    QString sourceLifetimeError_;
    bool sourceLifetimeReady_ = false;
};

class AsyncResultFrameLoader final : public QThread
{
    Q_OBJECT

public:
    explicit AsyncResultFrameLoader(const ResultDataset::FrameReadRequest& request,
                                    QObject* parent = nullptr);
    ~AsyncResultFrameLoader() override;
    void cancel();
    bool isCancelled() const { return cancelled_.load(std::memory_order_acquire); }
    bool publishInto(ResultDataset& target, QString* error = nullptr);
    std::shared_ptr<FrameData> loadedFrame() const;

signals:
    void loadProgress(const QString& phase, quint64 bytesCompleted, quint64 bytesTotal);
    void loadFinished(bool success, const QString& error);

protected:
    void run() override;

private:
    ResultDataset::FrameReadRequest request_;
    std::shared_ptr<FrameData> frame_;
    std::atomic<bool> cancelled_{false};
    QString error_;
    QString sourceLifetimeError_;
    bool sourceLifetimeReady_ = false;
};
