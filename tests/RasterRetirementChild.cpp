#include "RasterCloseTestProgress_p.h"
#include "model/ApplicationRetirementCoordinator.h"
#include "model/Project.h"
#include "model/ProjectRasterRuntime.h"
#include "io/Hdf5Raster.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <mutex>

#ifndef TSUNAMI_UI_RASTER_CLOSE_TEST_HOOKS
#error Link this child only with the private controlled-progress session object.
#endif

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
struct ReadBarrier
{
    std::atomic_bool claimed{false}, entered{false};
    std::atomic_bool tailEntered{false};
    std::atomic<quint64> completed{0}, total{0};
    std::mutex mutex;
    std::condition_variable wake;
    bool released = false, tailReleased = false;
    void release() { { std::lock_guard lock(mutex); released = true; } wake.notify_all(); }
    void releaseTail() { { std::lock_guard lock(mutex); tailReleased = true; } wake.notify_all(); }
};
struct SessionNativeTail
{
    ReadBarrier* owner = nullptr;
    ~SessionNativeTail()
    {
        if (!owner) return;
        std::unique_lock lock(owner->mutex);
        owner->tailEntered.store(true, std::memory_order_release);
        owner->wake.wait(lock, [this] { return owner->tailReleased; });
    }
};
std::atomic<ReadBarrier*> ControlledRead{nullptr};

QString Birth()
{
#ifdef Q_OS_WIN
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return QString::number((static_cast<quint64>(created.dwHighDateTime) << 32) | created.dwLowDateTime);
#endif
    return {};
}
}

void RasterCloseTestProgress(const LoadProgress& progress)
{
    auto* barrier = ControlledRead.load(std::memory_order_acquire);
    if (!barrier || progress.phase != "hdf5_raster_read" || !progress.bytesCompleted ||
        progress.bytesCompleted >= progress.bytesTotal || barrier->claimed.exchange(true)) return;
    // This progress point is inside Hdf5Raster::ReadImpl after a successful
    // nonzero ReadSlice, with HDF Guard/file/dataset still live and more rows
    // left. It is not an empty queue or a thread waiting to enter HDF5.
    barrier->completed = progress.bytesCompleted; barrier->total = progress.bytesTotal;
    thread_local SessionNativeTail nativeTail;
    nativeTail.owner = barrier;
    std::unique_lock lock(barrier->mutex);
    barrier->entered.store(true, std::memory_order_release);
    barrier->wake.wait(lock, [barrier] { return barrier->released; });
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    const auto arguments = app.arguments();
    const int rootIndex = arguments.indexOf("--fixture-root");
    if (rootIndex < 0 || rootIndex + 1 >= arguments.size()) return 78;
    const QString root = arguments[rootIndex + 1];
    if (!QDir::isAbsolutePath(root) || !QFileInfo(root).isDir()) return 78;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir(root).filePath("settings"));
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, QDir(root).filePath("settings"));
    QStandardPaths::setTestModeEnabled(true);
    app.setApplicationName(QStringLiteral("RasterRetirementChild-") + QFileInfo(root).fileName());
    const bool negative = arguments.contains("--negative-early-quit");
    const QString birth = Birth(); if (birth.isEmpty()) return 78;
    QElapsedTimer elapsed; elapsed.start(); quint64 sequence = 0;
    const auto record = [&](const QString& event, QJsonObject extra = {}) {
        extra.insert("event", event); extra.insert("sequence", QString::number(++sequence));
        extra.insert("process_id", QString::number(QCoreApplication::applicationPid())); extra.insert("birth_filetime", birth);
        extra.insert("elapsed_ns", QString::number(elapsed.nsecsElapsed()));
        QTextStream stream(stdout); stream << QJsonDocument(extra).toJson(QJsonDocument::Compact) << '\n'; stream.flush();
    };
    record("started", {{"negative_control", negative}});
    const QString source = QDir(root).filePath("active-close-source.h5");
    if (QFileInfo::exists(source)) return 78;
    Hdf5RasterMetadata metadata; metadata.rows = 8; metadata.columns = 8;
    metadata.georeferenced = true; metadata.xllCorner = 10; metadata.yllCorner = 20; metadata.cellSize = 2;
    QString error;
    if (!Hdf5Raster::write(source, metadata, [](int row, int column, int count, double* output) {
            for (int index = 0; index < count; ++index) output[index] = row * 10.0 + column + index;
            return true;
        }, &error)) return 78;
    if (QFileInfo(source).size() <= 0 || QFileInfo(source).size() > 1024 * 1024) return 78;

    ReadBarrier barrier;
    ApplicationRetirementCoordinator retirement(app);
    auto project = QSharedPointer<Project>::create();
    MainWindow window(project, project->views().front().id, nullptr, &retirement);
    window.setAttribute(Qt::WA_DontShowOnScreen); window.show();
    RetirementProjectToken projectToken;
    QSharedPointer<ProjectRasterRuntime> runtime;
    if (!retirement.ensureProject(qSharedPointerCast<QObject>(project), projectToken, &error) ||
        !ProjectRasterRuntime::ensureRuntime(retirement, projectToken, runtime, &error)) return 78;
    ControlledRead.store(&barrier, std::memory_order_release);
    RasterSourceSession session;
    quint64 openRequest = 0, exactRequest = 0;
    bool closing = false, released = false, tailObserved = false, tailReleased = false, failure = false, authorized = false;
    int heartbeats = 0, tailHeartbeats = 0;
    const auto fail = [&](const QString& reason) {
        if (!failure) record("failure", {{"reason", reason}});
        failure = true; barrier.release(); barrier.releaseTail(); released = tailReleased = true; window.close();
    };
    QObject::connect(runtime.data(), &ProjectRasterRuntime::completionReady, &app,
        [&](const RasterSourceCompletion& completion) {
            if (completion.requestId != openRequest) return;
            if (completion.status != RasterSourceCompletion::Status::Ready || !completion.session.isValid()) {
                fail("source open did not admit the real HDF fixture"); return;
            }
            session = completion.session;
            record("source-opened", {{"source_sha256", session.descriptor()->source.sourceSha256},
                {"encoded_bytes", QString::number(session.descriptor()->encodedBytes)},
                {"full_payload_validated", session.descriptor()->completePayloadValidated}});
            exactRequest = runtime->enqueueExact(session, {1, 1, 4, 4}, &error);
            if (!exactRequest) fail(error);
        });
    QObject::connect(&retirement, &ApplicationRetirementCoordinator::closeReady, &app,
        [&](const RetirementViewToken&, quint64) {
            if (!closing || !released || !tailReleased || !runtime->isStopped() || !retirement.isStopped()) {
                fail("closeReady preceded real worker retirement"); return;
            }
            record("all-workers-stopped", {{"runtime_stopped", runtime->isStopped()}, {"all_stopped", retirement.isStopped()}});
        });
    QObject::connect(&app, &QApplication::lastWindowClosed, &retirement, &ApplicationRetirementCoordinator::requestApplicationRetirement);
    QObject::connect(&app, &QApplication::lastWindowClosed, &app, [&] {
        record("window-closed", {{"all_stopped", retirement.isStopped()}, {"runtime_stopped", runtime->isStopped()}});
        if (!retirement.isStopped()) failure = true;
    });
    QObject::connect(&retirement, &ApplicationRetirementCoordinator::readyToQuit, &app, [&] {
        authorized = retirement.isStopped();
        record("quit-authorized", {{"all_stopped", authorized}}); app.quit();
    });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, [&] {
        record("about-to-quit", {{"all_stopped", retirement.isStopped()}, {"authorized", authorized}});
        if (!retirement.isStopped() || !authorized) failure = true;
    });
    QTimer pulse; pulse.setInterval(1);
    QObject::connect(&pulse, &QTimer::timeout, &app, [&] {
        if (!barrier.entered.load(std::memory_order_acquire) || tailReleased) return;
        if (released) {
            if (!barrier.tailEntered.load(std::memory_order_acquire)) return;
            const bool cleanupComplete = runtime->stats().cleanupComplete;
            if (!cleanupComplete || runtime->isStopped() || !window.isVisible()) {
                fail("backend cleanup was mistaken for native/TLS thread exit"); return;
            }
            if (!tailObserved) {
                tailObserved = true;
                record("native-tls-held", {{"cleanup_complete", cleanupComplete}, {"runtime_stopped", false}, {"visible", true}});
                return;
            }
            ++tailHeartbeats;
            record("tls-heartbeat", {{"index", tailHeartbeats}, {"cleanup_complete", cleanupComplete},
                {"runtime_stopped", runtime->isStopped()}, {"visible", window.isVisible()}});
            if (tailHeartbeats >= 2) { record("native-tls-release"); barrier.releaseTail(); tailReleased = true; }
            return;
        }
        if (!closing) {
            closing = true;
            record("hdf-read-held", {{"bytes_completed", QString::number(barrier.completed.load())},
                {"bytes_total", QString::number(barrier.total.load())}, {"request_id", QString::number(exactRequest)}});
            const bool accepted = window.close(); // real MainWindow::closeEvent, D settlement and barrier
            record("close-requested", {{"accepted", accepted}, {"visible", window.isVisible()}, {"runtime_stopped", runtime->isStopped()}});
            if (accepted || !window.isVisible() || runtime->isStopped()) fail("active HDF close was accepted prematurely");
            return;
        }
        ++heartbeats;
        record("ui-heartbeat", {{"index", heartbeats}, {"visible", window.isVisible()}, {"runtime_stopped", runtime->isStopped()}});
        if (!window.isVisible() || runtime->isStopped()) { fail("window/event loop retired while controlled HDF read was held"); return; }
        if (heartbeats < 2) return;
        if (negative) { record("negative-early-quit"); app.quit(); return; }
        record("hdf-read-release"); barrier.release(); released = true;
    });
    pulse.start();
    QTimer watchdog; watchdog.setSingleShot(true); watchdog.setInterval(5000);
    QObject::connect(&watchdog, &QTimer::timeout, &app, [&] { fail("predeclared child deadline expired"); }); watchdog.start();
    RasterSessionOpenRequest open; open.locator = source;
    openRequest = runtime->enqueueOpen(open, &error);
    if (!openRequest) fail(error);
    const int result = app.exec();
    record("event-loop-returned", {{"all_stopped", retirement.isStopped()}, {"result", result}});
    if (!retirement.isStopped()) {
        // Negative control still cleans up safely: it records the forbidden
        // early quit, releases the actual I/O barrier and runs the retirement
        // event loop to completion. It does not permit static teardown early.
        barrier.release(); barrier.releaseTail(); released = tailReleased = true; failure = true;
        QEventLoop drain; QTimer probe; probe.setInterval(1);
        QObject::connect(&probe, &QTimer::timeout, &drain, [&] {
            if (retirement.isStopped() && !window.isVisible()) drain.quit();
        });
        QTimer::singleShot(2000, &drain, [&] {
            if (!retirement.isStopped()) { record("unsafe-cleanup-refused"); std::_Exit(78); }
            drain.quit();
        });
        probe.start(); drain.exec();
        record("negative-cleanup-stopped", {{"all_stopped", retirement.isStopped()}});
    }
    ControlledRead.store(nullptr, std::memory_order_release);
    session = {}; runtime.clear(); project.clear();
    if (!retirement.isStopped()) std::_Exit(78);
    return !negative && !failure && authorized && heartbeats >= 2 && tailHeartbeats >= 2 ? 0 : 78;
}
