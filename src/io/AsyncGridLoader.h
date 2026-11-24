#pragma once

#include <QThread>
#include <QPointer>
#include <QString>
#include <atomic>
#include "model/GridDataset.h"
#include "model/ProjectMountLease.h"

class AsyncGridLoader : public QThread
{
    Q_OBJECT

public:
    enum FileType { ASC, Z, HDF5, Auto };

    AsyncGridLoader(GridDataset* dataset, const QString& path,
                    FileType type, QObject* parent = nullptr,
                    std::function<bool()> canPublish = {}, const RasterImportOptions& options = {});
    ~AsyncGridLoader() override;
    QString errorString() const { return error_; }

public slots:
    void cancel();

signals:
    void loadFinished(bool success);
    void loadProgress(const QString& message);
    void loadProgressBytes(qint64 bytesRead, qint64 totalBytes);

protected:
    void run() override;

private:
    QPointer<GridDataset> dataset_;
    QString path_;
    FileType type_;
    GridDataset::ParsedGrid parsed_;
    QString error_;
    bool success_ = false;
    std::atomic_bool cancelled_{false};
    std::function<bool()> canPublish_;
    ProjectMountLeaseSet sourceLifetime_;
    QString sourceLifetimeError_;
    bool sourceLifetimeReady_ = false;
    RasterImportOptions rasterImport_;
};
