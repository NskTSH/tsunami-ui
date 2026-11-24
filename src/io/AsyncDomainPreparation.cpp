#include "AsyncDomainPreparation.h"
#include <QElapsedTimer>
#include <utility>

AsyncDomainPreparation::AsyncDomainPreparation(LocalDomainPreparationOptions options, QObject* parent)
    : QThread(parent), options_(std::move(options))
{
    sourceLifetimeReady_ = ProjectMountStore::retainPaths({options_.inputPath, options_.outputDirectory}, sourceLifetime_, &sourceLifetimeError_);
}
AsyncDomainPreparation::~AsyncDomainPreparation() { cancel(); wait(); }
void AsyncDomainPreparation::run()
{
    if (!sourceLifetimeReady_) { error_ = sourceLifetimeError_.isEmpty() ? tr("Domain source lifetime is unavailable.") : sourceLifetimeError_; return; }
    QElapsedTimer clock;
    clock.start();
    qint64 previous = -50;
    const LoadControl control{[this] { return cancelled_.load(); }, [&](const LoadProgress& progress) {
        if (clock.elapsed() - previous < 50) return;
        previous = clock.elapsed();
        emit preparationProgress(progress.phase, progress.bytesCompleted, progress.bytesTotal);
    }};
    success_ = LocalDomainPreparation::prepare(options_, &manifestPath_, &error_, control);
}
