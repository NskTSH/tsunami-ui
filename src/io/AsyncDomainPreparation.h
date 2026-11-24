#pragma once

#include "model/LocalDomainPreparation.h"
#include "model/ProjectMountLease.h"
#include <QThread>
#include <atomic>

class AsyncDomainPreparation : public QThread
{
    Q_OBJECT
public:
    explicit AsyncDomainPreparation(LocalDomainPreparationOptions options, QObject* parent = nullptr);
    ~AsyncDomainPreparation() override;
    bool succeeded() const { return success_; } // Inspect after finished()/wait().
    QString errorString() const { return error_; }
    QString manifestPath() const { return manifestPath_; }
    void cancel() { cancelled_.store(true); }
signals:
    void preparationProgress(const QString& phase, quint64 completed, quint64 total);
protected:
    void run() override;
private:
    LocalDomainPreparationOptions options_;
    std::atomic_bool cancelled_{false};
    bool success_ = false;
    QString manifestPath_, error_;
    ProjectMountLeaseSet sourceLifetime_;
    QString sourceLifetimeError_;
    bool sourceLifetimeReady_ = false;
};
