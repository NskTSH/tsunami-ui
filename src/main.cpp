#include "app/Application.h"
#include "app/CrashDumpHandler.h"
#include "model/ApplicationStateRepository.h"
#include "model/InstalledToolchainDiscovery.h"
#include "model/Project.h"
#include "model/ApplicationRetirementCoordinator.h"
#include "ui/GridScene.h"
#include "ui/GridViewerWidget.h"
#include "ui/Localization.h"
#include "ui/MainWindow.h"

#include <QCoreApplication>
#include <QApplication>
#include <QEventLoop>
#include <QTimer>
#include <cstdlib>
#include <exception>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>

#include <memory>

namespace {

QColor RenderCenter(GridScene* scene)
{
    if (!scene || scene->sceneRect().isEmpty()) return {};
    QImage image(32, 32, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    scene->render(&painter, QRectF(0, 0, image.width(), image.height()),
                  scene->sceneRect(), Qt::IgnoreAspectRatio);
    painter.end();
    return image.pixelColor(image.width() / 2, image.height() / 2);
}

std::shared_ptr<FrameData> SmokeFrame(const double value)
{
    auto frame = std::make_shared<FrameData>();
    frame->rows = 2;
    frame->cols = 2;
    frame->values.assign(4, value);
    frame->minVal = 0.0;
    frame->maxVal = 1.0;
    return frame;
}

WorkspaceRasterLayerPresentation SmokeLayer(
    const QString& id, const std::shared_ptr<FrameData>& frame,
    const QString& palette, const double z)
{
    WorkspaceRasterLayerPresentation layer;
    layer.id = id;
    layer.frame = frame;
    layer.palette = palette;
    layer.zValue = z;
    return layer;
}

int WorkspaceSmokeBody(ApplicationRetirementCoordinator& retirement)
{
    QTemporaryDir root;
    auto fail = [](const QString& reason) {
        QTextStream(stderr)
            << "PORTABLE_UI_WORKSPACE_SMOKE status=FAIL reason="
            << reason << '\n';
        return 78;
    };
    if (!root.isValid()) return fail(QStringLiteral("temporary_directory"));

    auto project = QSharedPointer<Project>::create();
    WorkspaceLayerData firstLayer;
    firstLayer.id = QStringLiteral("annotation-one");
    firstLayer.kind = WorkspaceLayerKind::Annotation;
    firstLayer.name = QStringLiteral("Annotation one");
    WorkspaceLayerData secondLayer = firstLayer;
    secondLayer.id = QStringLiteral("annotation-two");
    secondLayer.name = QStringLiteral("Annotation two");
    QString error;
    if (!project->upsertLayer(firstLayer, &error) ||
        !project->upsertLayer(secondLayer, &error)) {
        return fail(QStringLiteral("document_layer_setup"));
    }
    const QString firstViewId = project->views().front().id;
    const QString secondViewId = project->addView({}, QStringLiteral("Second"));
    if (secondViewId.isEmpty() ||
        !project->moveLayerInView(secondViewId, secondLayer.id, 0, &error)) {
        return fail(QStringLiteral("document_view_setup"));
    }

    const auto ocean = SmokeFrame(1.0);
    const auto red = SmokeFrame(1.0);
    const QString documentPath =
        QDir(root.path()).filePath(QStringLiteral("workspace.tsunamiproj"));
    {
        MainWindow firstWindow(project, firstViewId, nullptr, &retirement);
        MainWindow secondWindow(project, secondViewId, nullptr, &retirement);
        auto* firstViewer = firstWindow.findChild<GridViewerWidget*>();
        auto* secondViewer = secondWindow.findChild<GridViewerWidget*>();
        if (!firstViewer || !secondViewer || project->openViewWindowCount() != 2) {
            return fail(QStringLiteral("two_window_lifecycle"));
        }
        if (!firstViewer->scene()->setWorkspaceRasterLayers({
                SmokeLayer(QStringLiteral("ocean"), ocean,
                           QStringLiteral("ocean"), 1.0),
                SmokeLayer(QStringLiteral("red"), red,
                           QStringLiteral("diverging"), 2.0)}, &error) ||
            !secondViewer->scene()->setWorkspaceRasterLayers({
                SmokeLayer(QStringLiteral("red"), red,
                           QStringLiteral("diverging"), 1.0),
                SmokeLayer(QStringLiteral("ocean"), ocean,
                           QStringLiteral("ocean"), 2.0)}, &error)) {
            return fail(QStringLiteral("multi_layer_renderer"));
        }
        if (RenderCenter(firstViewer->scene()) ==
            RenderCenter(secondViewer->scene())) {
            return fail(QStringLiteral("independent_view_presentation"));
        }
        // aboutToSave is connected directly to both windows, so this captures
        // their real geometry, dock state and cameras before atomic encoding.
        if (!project->saveProject(documentPath, &error)) {
            return fail(QStringLiteral("workspace_save"));
        }
    }
    if (project->openViewWindowCount() != 0) {
        return fail(QStringLiteral("window_teardown"));
    }

    Project reopened;
    if (!reopened.loadProject(documentPath, &error) ||
        reopened.views().size() != 2 ||
        !reopened.view(firstViewId) || !reopened.view(secondViewId) ||
        reopened.view(firstViewId)->geometry.isEmpty() ||
        reopened.view(secondViewId)->geometry.isEmpty() ||
        reopened.view(firstViewId)->layers.front().layerId != firstLayer.id ||
        reopened.view(secondViewId)->layers.front().layerId != secondLayer.id) {
        return fail(QStringLiteral("workspace_reopen"));
    }
    return 0;
}

void DrainRetirementBeforeHeadlessReturn(ApplicationRetirementCoordinator& retirement)
{
    // No native join/GUI wait: keep the Qt event loop responsive while all
    // registered owners remain retained. Only smoke/startup-failure use this;
    // normal visible-window close is D's asynchronous closeReady handshake.
    QEventLoop loop;
    QObject::connect(&retirement, &ApplicationRetirementCoordinator::readyToQuit, &loop, &QEventLoop::quit);
    QTimer deadline; deadline.setSingleShot(true); deadline.setInterval(5000);
    QObject::connect(&deadline, &QTimer::timeout, &loop, [] {
        QTextStream(stderr) << "PORTABLE_UI_RETIREMENT status=FAIL reason=native_stop_not_proved\n";
        std::_Exit(78); // refuse static teardown of unknown/live native workers
    });
    retirement.requestApplicationRetirement();
    if (!retirement.isStopped()) { deadline.start(); loop.exec(); }
    if (!retirement.isStopped()) std::_Exit(78);
}

int WorkspaceSmoke()
{
    auto* application = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (!application) return 78;
    application->setQuitOnLastWindowClosed(false);
    ApplicationRetirementCoordinator retirement(*application);
    int result = 78;
    try { result = WorkspaceSmokeBody(retirement); }
    catch (const std::exception&) {
        QTextStream(stderr) << "PORTABLE_UI_WORKSPACE_SMOKE status=FAIL reason=runtime_registration\n";
    }
    // The body's real windows are gone. Their abandoned-view fallback retains
    // Project/runtime until actual stop; even failure returns cannot skip it.
    DrainRetirementBeforeHeadlessReturn(retirement);
    if (result == 0) QTextStream(stdout) << "PORTABLE_UI_WORKSPACE_SMOKE status=PASS windows=2 layers=2\n";
    return result;
}

} // namespace

int main(int argc, char* argv[])
{
    Application app(argc, argv);
    app.setApplicationName("TsunamiSimUI");
    app.setOrganizationName("PostGS");
#ifdef TSUNAMI_UI_VERSION
    app.setApplicationVersion(QStringLiteral(TSUNAMI_UI_VERSION));
#endif
    InstallTranslators(app, ApplicationStateRepository{}.language());

    const QString crashDumpDirectory =
        ApplicationStoragePaths::standard().crashDumpsRoot;
    QString crashDumpError;
    if (!CrashDumpHandler::install(crashDumpDirectory, &crashDumpError))
        qWarning("Crash dump handler unavailable: %s", qPrintable(crashDumpError));

    // Non-interactive package admission path. It deliberately does not create a
    // MainWindow: successful process creation alone cannot distinguish a usable
    // portable build from a loader-error dialog left waiting for user input.
    if (app.arguments().contains(QStringLiteral("--release-smoke"))) {
        const QDir appDirectory(QCoreApplication::applicationDirPath());
        const QStringList legacyPaths{QStringLiteral("tools/tsunami-config.exe"),
            QStringLiteral("tools/tsunami-run.exe"), QStringLiteral("simulator/MacCormackProduction.exe")};
        int legacyCount = 0;
        for (const auto& relative : legacyPaths)
            if (QFileInfo::exists(appDirectory.filePath(relative))) ++legacyCount;
        const bool consolidated = QFileInfo::exists(appDirectory.filePath(QStringLiteral("simulator/tsunami-cpu.exe")));
        if ((consolidated && legacyCount != 0) || (legacyCount != 0 && legacyCount != 3)) {
            QTextStream(stderr) << "PORTABLE_UI_RELEASE_SMOKE status=FAIL reason=mixed_or_incomplete_toolchain\n";
            return 78;
        }
        const QString layout = consolidated ? QStringLiteral("consolidated-cpu")
            : legacyCount == 3 ? QStringLiteral("legacy-three-tool") : QStringLiteral("viewer");
        const QString prefix = QStringLiteral("--expected-toolchain-layout=");
        QStringList expected;
        for (const auto& argument : app.arguments())
            if (argument.startsWith(prefix)) expected.push_back(argument.mid(prefix.size()));
        if (expected.size() > 1 || (!expected.isEmpty() && expected.front() != layout)) {
            QTextStream(stderr) << "PORTABLE_UI_RELEASE_SMOKE status=FAIL reason=unexpected_toolchain_layout\n";
            return 78;
        }
        const RunToolchain toolchain =
            InstalledToolchainDiscovery::discoverAppLocal(
                QCoreApplication::applicationDirPath());
        if (layout != QStringLiteral("viewer") && (toolchain.backendExecutable.isEmpty() ||
            toolchain.configExecutable.isEmpty() ||
            toolchain.runnerExecutable.isEmpty())) {
            QTextStream(stderr)
                << "PORTABLE_UI_RELEASE_SMOKE status=FAIL "
                   "reason=app_local_toolchain_missing\n";
            return 78;
        }
        QTextStream(stdout)
            << "PORTABLE_UI_RELEASE_SMOKE status=PASS "
               "toolchain_layout=" << layout << " solver_required=false app_version="
            << QCoreApplication::applicationVersion() << '\n';
        return 0;
    }
    if (app.arguments().contains(QStringLiteral("--workspace-smoke"))) {
        return WorkspaceSmoke();
    }

    ApplicationRetirementCoordinator retirement(app);
    app.setQuitOnLastWindowClosed(false);
    QObject::connect(&app, &QApplication::lastWindowClosed, &retirement,
        &ApplicationRetirementCoordinator::requestApplicationRetirement);
    QObject::connect(&retirement, &ApplicationRetirementCoordinator::readyToQuit, &app,
        &QCoreApplication::quit); // the single normal application quit authority
    auto project = QSharedPointer<Project>::create();
    std::unique_ptr<MainWindow> window;
    try { window = std::make_unique<MainWindow>(project, project->views().front().id, nullptr, &retirement); }
    catch (const std::exception&) {
        QTextStream(stderr) << "UI_STARTUP status=FAIL reason=runtime_registration\n";
        DrainRetirementBeforeHeadlessReturn(retirement);
        return 78;
    }
    window->show();
    return app.exec();
}
