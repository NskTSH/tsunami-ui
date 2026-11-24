#include "AsyncScenarioSave.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QProgressDialog>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <utility>

namespace {

constexpr int ProgressIntervalMs = 40;

struct SaveProgress
{
    QMutex mutex;
    std::optional<LoadProgress> latest;
};

QString ProgressText(const LoadProgress& progress)
{
    QString text = QObject::tr("Saving scenario…");
    if (progress.phase == QLatin1String("asset-promotion-hash"))
        text = QObject::tr("Checking scenario assets…");
    else if (progress.phase == QLatin1String("asset-promotion-copy"))
        text = QObject::tr("Copying scenario assets…");
    if (progress.bytesTotal > 0) {
        constexpr double MiB = 1024.0 * 1024.0;
        text += QObject::tr("\n%1 / %2 MiB")
            .arg(static_cast<double>(progress.bytesCompleted) / MiB, 0, 'f', 1)
            .arg(static_cast<double>(progress.bytesTotal) / MiB, 0, 'f', 1);
    }
    return text;
}

} // namespace

AsyncScenarioSaveResult RunScenarioSave(QWidget* owner, ScenarioDocument snapshot, QString path,
    std::shared_ptr<std::atomic_bool> cancellation)
{
    ProjectMountLeaseSet destinationLifetime;
    QString admissionError;
    if (!ProjectMountStore::retainPaths({path}, destinationLifetime, &admissionError))
        return {{}, std::move(admissionError), false};
    if (!cancellation) cancellation = std::make_shared<std::atomic_bool>(false);
    const auto progressState = std::make_shared<SaveProgress>();
    const auto cancel = [cancellation] { cancellation->store(true); };

    QEventLoop loop;
    const QPointer<QProgressDialog> dialog(new QProgressDialog(QObject::tr("Saving scenario…"),
        QObject::tr("Cancel"), 0, 0, owner));
    dialog->setObjectName(QStringLiteral("scenarioSaveProgress"));
    dialog->setWindowModality(Qt::ApplicationModal);
    dialog->setMinimumDuration(0);
    dialog->setAutoClose(false);
    dialog->setAutoReset(false);
    QObject::connect(dialog.data(), &QProgressDialog::canceled, &loop, cancel);
    QObject::connect(dialog.data(), &QObject::destroyed, &loop, cancel);

    QTimer refresh;
    QObject::connect(&refresh, &QTimer::timeout, &loop, [&] {
        if (!dialog || cancellation->load()) return;
        std::optional<LoadProgress> latest;
        {
            const QMutexLocker lock(&progressState->mutex);
            latest = std::exchange(progressState->latest, std::nullopt);
        }
        if (latest) dialog->setLabelText(ProgressText(*latest));
    });
    dialog->show();
    refresh.start(ProgressIntervalMs);

    QFutureWatcher<AsyncScenarioSaveResult> watcher;
    QObject::connect(&watcher, &QFutureWatcher<AsyncScenarioSaveResult>::finished, &loop, &QEventLoop::quit);
    auto future = QtConcurrent::run([snapshot = std::move(snapshot), path = std::move(path),
                                     progressState, cancellation]() mutable {
        AsyncScenarioSaveResult result;
        QElapsedTimer progressClock;
        bool observedCancellation = false;
        LoadControl control;
        control.cancelled = [&] {
            observedCancellation = cancellation->load();
            return observedCancellation;
        };
        control.progress = [&](const LoadProgress& progress) {
            if (progressClock.isValid() && progressClock.elapsed() < ProgressIntervalMs) return;
            progressClock.start();
            const QMutexLocker lock(&progressState->mutex);
            progressState->latest = progress;
        };
        try {
            if (snapshot.save(path, &result.error, control)) result.saved.emplace(std::move(snapshot));
            else result.cancelled = observedCancellation;
        } catch (...) {
            result.error = QObject::tr("Scenario save failed unexpectedly.");
        }
        return result;
    });
    watcher.setFuture(future);
    if (!future.isFinished()) loop.exec();
    if (!future.isFinished()) cancel();
    future.waitForFinished();
    refresh.stop();
    if (dialog) {
        QObject::disconnect(dialog.data(), nullptr, &loop, nullptr);
        delete dialog.data();
    }
    return future.result();
}
