#include "solver/SolverHostProtocol.h"
#include "solver/SolverLibrary.h"

#include <QCoreApplication>
#include <QDir>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include <cstdlib>
#include <mutex>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_UNIX)
#include <sys/resource.h>
#endif

int main(int argc, char* argv[])
{
#ifdef Q_OS_WIN
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
#endif
#ifdef Q_OS_UNIX
    const rlimit noCore{0, 0};
    (void)setrlimit(RLIMIT_CORE, &noCore);
#endif
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    if (arguments.size() == 2 && arguments[1] == QStringLiteral("--protocol-info")) {
        const char info[] = "{\"format\":\"nsktsh-solver-host-info\",\"schema_version\":1,\"application_owned\":true,\"dll_loaded\":false,\"protocol\":\"json-lines-v1\"}\n";
        return std::fwrite(info, 1, sizeof(info) - 1, stdout) == sizeof(info) - 1 ? 0 : 2;
    }
    if (arguments.size() != 4 || arguments[1] != QStringLiteral("--request")) return 64;
    SolverHostRequest request;
    QString error;
    if (!SolverHostProtocol::readRequest(arguments[2], arguments[3], request, &error)) return 65;
    quint64 sequence = 0;
    std::mutex outputMutex;
    const auto send = [&](const QString& kind, const QJsonObject& payload) {
        std::lock_guard<std::mutex> lock(outputMutex);
        const QByteArray line = SolverHostProtocol::message(request.token, ++sequence, kind, payload);
        return line.size() <= SolverHostProtocol::MaximumLineBytes &&
            std::fwrite(line.constData(), 1, static_cast<std::size_t>(line.size()), stdout) == static_cast<std::size_t>(line.size());
    };
    if (!send(QStringLiteral("started"), {{"process_id", QString::number(QCoreApplication::applicationPid())}})) return 66;
    QTimer parentWatch;
    QObject::connect(&parentWatch, &QTimer::timeout, &app, [&] {
        // The main thread stays responsive while query/solve execute on the
        // worker. A dead UI cannot leave a noncooperative native worker behind.
        if (!RunnerProcessControl::isAlive(request.parent)) std::_Exit(72);
    });
    parentWatch.start(200);
    if (request.operation == QStringLiteral("inspect")) {
        auto worker = std::unique_ptr<QThread>(QThread::create([&] {
            QString failure;
            const auto library = SolverLibrary::load(request.libraryPath, &failure);
            QJsonObject payload{{"ok", static_cast<bool>(library)}, {"id", library ? library->id() : QString()},
                {"version", library ? library->version() : QString()}, {"display_name", library ? library->displayName() : QString()},
                {"capabilities", QString::number(library ? library->capabilities() : 0)},
                {"gauge_evaluation_method", library ? static_cast<int>(library->gaugeEvaluationMethod()) : 0},
                {"native_basis_mask", QString::number(library ? library->nativeBasisMask() : 0)},
                {"raster_quantity_mask", QString::number(library ? library->rasterQuantityMask() : 0)},
                {"abi_version", library ? static_cast<int>(library->abiVersion()) : 0}, {"error", failure.left(16384)}};
            (void)send(QStringLiteral("inspection"), payload);
        }));
        QObject::connect(worker.get(), &QThread::finished, &app, &QCoreApplication::quit);
        worker->start();
        const int exit = app.exec(); worker->wait(); return exit;
    }
    request.options.isolatedProcess = false;
    SolverRunJob job(request.options);
    QObject::connect(&job, &SolverRunJob::runProgress, &job, [&](quint64 step, quint64 total, double time) {
        if (!send(QStringLiteral("progress"), {{"step", QString::number(step)}, {"total", QString::number(total)}, {"time_seconds", time}})) job.cancel();
    }, Qt::DirectConnection);
    QObject::connect(&job, &SolverRunJob::runLog, &job, [&](const QString& message) {
        if (!send(QStringLiteral("log"), {{"text", message.left(4096)}})) job.cancel();
    }, Qt::DirectConnection);
    QObject::connect(&job, &QThread::finished, &app, [&] {
        const QString package = QDir(request.options.applicationDataDirectory).filePath("runs/" + request.options.runId);
        (void)send(QStringLiteral("finished"), {{"succeeded", job.succeeded()}, {"cancelled", job.cancelled()},
            {"error", job.errorString().left(16384)}, {"run_id", request.options.runId}, {"package_directory", package}});
        app.quit();
    });
    job.start();
    const int exit = app.exec(); job.wait(); return exit;
}
