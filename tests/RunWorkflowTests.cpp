#include "model/ApplicationStateRepository.h"
#include "model/InstalledToolchainDiscovery.h"
#include "model/RunCatalog.h"
#include "ui/RunProfileEditor.h"
#include "ui/SimulationRunnerWidget.h"

#include <QApplication>
#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <cstdio>

namespace {

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

// The helper is deliberately a separate process. It exercises asynchronous
// stage ordering and failure admission without starting a scientific solver.
int ConfigHelper(const QStringList& arguments)
{
    const QString command = arguments.value(1);
    if (qEnvironmentVariable("TSUNAMI_UI_WORKFLOW_DELAY") == command) QThread::msleep(1200);
    if (qEnvironmentVariable("TSUNAMI_UI_WORKFLOW_FAIL") == command) {
        std::fprintf(stderr, "error fixture_rejected config: requested rejection\n");
        return 2;
    }
    if (command == QStringLiteral("import-par")) {
        const int output = arguments.indexOf(QStringLiteral("--output-config"));
        return output >= 0 && Write(arguments.value(output + 1), QByteArrayLiteral("{\"output\":{}}")) ? 0 : 20;
    }
    if (command == QStringLiteral("validate")) { std::puts("valid"); return 0; }
    if (command == QStringLiteral("--dry-run")) {
        QFile config(arguments.value(arguments.indexOf(QStringLiteral("--config")) + 1));
        if (!config.open(QIODevice::ReadOnly)) return 20;
        auto effective = QJsonDocument::fromJson(config.readAll()).object();
        if (!effective.contains(QStringLiteral("solver"))) effective.insert(QStringLiteral("solver"),
            QJsonObject{{QStringLiteral("id"), QStringLiteral("maccormack")}, {QStringLiteral("version"), QStringLiteral("1.0.0")}});
        if (!effective.contains(QStringLiteral("execution_mode"))) effective.insert(QStringLiteral("execution_mode"), QStringLiteral("developer"));
        if (!effective.contains(QStringLiteral("safety"))) effective.insert(QStringLiteral("safety"), QJsonObject{{QStringLiteral("max_cfl"), 0.9}});
        auto output = effective.value(QStringLiteral("output")).toObject();
        const QJsonObject defaults{{QStringLiteral("save_velocities"), true}, {QStringLiteral("save_bathymetry"), true},
            {QStringLiteral("snapshot_interval_steps"), 1}, {QStringLiteral("checkpoints_enabled"), false},
            {QStringLiteral("checkpoint_interval_seconds"), 0}};
        for (auto it = defaults.begin(); it != defaults.end(); ++it)
            if (!output.contains(it.key())) output.insert(it.key(), it.value());
        effective.insert(QStringLiteral("output"), output);
        effective.insert(QStringLiteral("effective_fixture"), true);
        std::fprintf(stderr, "warning fixture_diagnostic: stderr is not JSON\n");
        const QByteArray encoded = QJsonDocument(effective).toJson();
        std::fwrite(encoded.constData(), 1, static_cast<size_t>(encoded.size()), stdout);
        return 0;
    }
    // No solver is started. Dispatch failure is recorded by the real UI path.
    return 70;
}

RunProfile CanonicalProfile(const QString& config)
{
    RunProfile profile;
    profile.engine = RunEngine::CommandLine;
    profile.inputMode = RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = config;
    const QString self = QCoreApplication::applicationFilePath();
    profile.toolchain = {self, self, self};
    return profile;
}

QStringList RequestDocuments()
{
    const QDir root(ApplicationStoragePaths::standard().requestsRoot);
    QStringList paths;
    for (const auto& name : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString path = root.filePath(name + QStringLiteral("/run-request.json"));
        if (QFileInfo(path).isFile()) paths.append(path);
    }
    return paths;
}

} // namespace

class RunWorkflowTests : public QObject
{
    Q_OBJECT
private slots:
    void cleanup();
    void editorPreservesIntegerPrecisionAndRejectsInvalidInput();
    void sharedProjectRefreshPreservesPendingProfileEdit();
    void consolidatedDiscoveryUsesOneExecutable();
    void canonicalPreflightQueuesOnlyAfterAllStagesPass();
    void canonicalQueueSurvivesPrivateWorkspaceRelease();
    void failedValidationCannotQueue();
    void cancelledPreflightCannotQueue();
    void closeWaitsForCancelledPreflight();
};

void RunWorkflowTests::cleanup()
{
    qunsetenv("TSUNAMI_UI_WORKFLOW_FAIL");
    qunsetenv("TSUNAMI_UI_WORKFLOW_DELAY");
}

void RunWorkflowTests::editorPreservesIntegerPrecisionAndRejectsInvalidInput()
{
    RunProfileEditor editor;
    RunProfile profile;
    profile.maximumMemoryBytes = 9007199254740991ULL;
    profile.snapshotIntervalSteps = 17;
    editor.setProfile(profile);
    QVERIFY(editor.isValid());
    QCOMPARE(editor.profile().maximumMemoryBytes, profile.maximumMemoryBytes);
    auto* memory = editor.findChild<QLineEdit*>(QStringLiteral("runProfile_maximum_memory_bytes"));
    QVERIFY(memory);
    memory->setText(QStringLiteral("9007199254740992"));
    QVERIFY(!editor.isValid());
    QCOMPARE(editor.profile().maximumMemoryBytes, profile.maximumMemoryBytes);
    memory->setText(QStringLiteral("4294967296"));
    QVERIFY(editor.isValid());
    QCOMPARE(editor.profile().maximumMemoryBytes, 4294967296ULL);
    auto* interval = editor.findChild<QLineEdit*>(QStringLiteral("runProfile_snapshot_interval_steps"));
    QVERIFY(interval);
    interval->setText(QStringLiteral("1.5"));
    QVERIFY(!editor.isValid());
    QCOMPARE(editor.profile().snapshotIntervalSteps, 17ULL);
}

void RunWorkflowTests::consolidatedDiscoveryUsesOneExecutable()
{
    QTemporaryDir directory;
    QVERIFY(QDir(directory.path()).mkpath(QStringLiteral("simulator")));
#ifdef Q_OS_WIN
    const QString path = directory.filePath(QStringLiteral("simulator/tsunami-cpu.exe"));
#else
    const QString path = directory.filePath(QStringLiteral("simulator/tsunami-cpu"));
#endif
    QVERIFY(Write(path, "fixture"));
    const auto tools = InstalledToolchainDiscovery::discoverAppLocal(directory.path());
    QCOMPARE(tools.configExecutable, path);
    QCOMPARE(tools.runnerExecutable, path);
    QCOMPARE(tools.backendExecutable, path);
}

void RunWorkflowTests::sharedProjectRefreshPreservesPendingProfileEdit()
{
    SimulationRunnerWidget runner;
    RunProfile profile;
    runner.setRunProfile(profile);
    auto* editor = runner.findChild<RunProfileEditor*>();
    QVERIFY(editor);
    auto* memory = editor->findChild<QLineEdit*>(QStringLiteral("runProfile_maximum_memory_bytes"));
    QVERIFY(memory);
    memory->setText(QStringLiteral("unfinished"));
    QVERIFY(!editor->isValid());
    runner.setRunProfile(profile);
    QCOMPARE(memory->text(), QStringLiteral("unfinished"));
    QVERIFY(!editor->isValid());
}

void RunWorkflowTests::canonicalPreflightQueuesOnlyAfterAllStagesPass()
{
    QTemporaryDir directory;
    const QString config = directory.filePath(QStringLiteral("source.json"));
    QVERIFY(Write(config, "{\"solver\":{\"id\":\"coastal-legacy-fv-cpu\",\"version\":\"0.1.0-gated\"},"
        "\"inputs\":[{\"path\":\"rasters/input.asc\"}],\"output\":{\"run_id\":\"source\",\"directory\":\"original\",\"save_velocities\":false}}"));
    const QStringList beforeDocuments = RequestDocuments();
    const qsizetype before = beforeDocuments.size();
    qputenv("TSUNAMI_UI_WORKFLOW_DELAY", "--dry-run");
    SimulationRunnerWidget runner;
    runner.setProjectInputsAvailable(false);
    runner.setRunProfile(CanonicalProfile(config));
    auto* launch = runner.findChild<QPushButton*>(QStringLiteral("launchSimulationButton"));
    QVERIFY(launch && launch->isEnabled());
    runner.launch();
    QVERIFY(runner.hasActiveRun());
    QCOMPARE(RequestDocuments().size(), before);
    auto* view = runner.findChild<QTextEdit*>(QStringLiteral("runPreflightDiagnostics"));
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(view->toPlainText().contains(QStringLiteral("--dry-run")), 10000);
    QCOMPARE(RequestDocuments().size(), before);
    QTRY_COMPARE_WITH_TIMEOUT(RequestDocuments().size(), before + 1, 10000);
    QVERIFY(view->toPlainText().contains(QStringLiteral("effective_fixture")));
    QString persistedPath;
    for (const auto& path : RequestDocuments())
        if (!beforeDocuments.contains(path)) persistedPath = path;
    QFile persisted(persistedPath);
    QVERIFY(persisted.open(QIODevice::ReadOnly));
    const auto request = QJsonDocument::fromJson(persisted.readAll()).object();
    QCOMPARE(request.value(QStringLiteral("solver_id")).toString(), QStringLiteral("coastal-legacy-fv-cpu"));
    QVERIFY(!request.value(QStringLiteral("policy")).toObject().value(QStringLiteral("save_velocities")).toBool());
    const QString snapshot = request.value(QStringLiteral("canonical_config")).toString();
    QVERIFY(snapshot != config);
    QVERIFY(QFileInfo(snapshot).isFile());
    const auto requestDirectory = QFileInfo(persistedPath).absoluteDir();
    QVERIFY(QFileInfo(requestDirectory.filePath(QStringLiteral("preflight.log"))).isFile());
    QFile staged(requestDirectory.filePath(QStringLiteral("run-config.json")));
    QVERIFY(staged.open(QIODevice::ReadOnly));
    const auto stagedObject = QJsonDocument::fromJson(staged.readAll()).object();
    QCOMPARE(stagedObject.value(QStringLiteral("inputs")).toArray().first().toObject().value(QStringLiteral("path")).toString(),
        directory.filePath(QStringLiteral("rasters/input.asc")));
    QFile source(config);
    QVERIFY(source.open(QIODevice::ReadOnly));
    QVERIFY(source.readAll().contains("original"));
}

void RunWorkflowTests::failedValidationCannotQueue()
{
    QTemporaryDir directory;
    const QString config = directory.filePath(QStringLiteral("source.json"));
    QVERIFY(Write(config, "{\"output\":{}}"));
    const auto before = RequestDocuments();
    qputenv("TSUNAMI_UI_WORKFLOW_FAIL", "validate");
    SimulationRunnerWidget runner;
    runner.setRunProfile(CanonicalProfile(config));
    runner.launch();
    auto* view = runner.findChild<QTextEdit*>(QStringLiteral("runPreflightDiagnostics"));
    QTRY_VERIFY_WITH_TIMEOUT(view->toPlainText().contains(QStringLiteral("fixture_rejected")), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!runner.hasActiveRun(), 10000);
    QCOMPARE(RequestDocuments(), before);
}

void RunWorkflowTests::canonicalQueueSurvivesPrivateWorkspaceRelease()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ProjectMountLease lease;
    QString error;
    QVERIFY2(ProjectMountStore::beginPrivate(directory.path(), QString(64, 'a'), 128, 128,
        QStringLiteral("hdf5"), lease, &error), qPrintable(error));
    const QString mount = lease->rootDirectory();
    const QString config = QDir(mount).filePath(QStringLiteral("source.json"));
    const QString raster = QDir(mount).filePath(QStringLiteral("input.asc"));
    const QByteArray payload("expected raster bytes\n");
    QVERIFY(Write(raster, payload));
    QVERIFY(Write(config, "{\"inputs\":[{\"path\":\"input.asc\"}],\"output\":{}}"));
    QVERIFY2(ProjectMountStore::publishVerified(lease, &error), qPrintable(error));

    const auto before = RequestDocuments();
    SimulationRunnerWidget runner;
    runner.setRunProfile(CanonicalProfile(config));
    runner.launch();
    QVERIFY(runner.hasActiveRun());
    lease.reset();
    QTRY_COMPARE_WITH_TIMEOUT(RequestDocuments().size(), before.size() + 1, 10000);
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(mount));

    QString requestPath;
    for (const auto& path : RequestDocuments())
        if (!before.contains(path)) requestPath = path;
    QFile persisted(requestPath);
    QVERIFY(persisted.open(QIODevice::ReadOnly));
    RunRequest request;
    QVERIFY2(RunRequest::fromJson(QJsonDocument::fromJson(persisted.readAll()).object(), &request, &error),
        qPrintable(error));
    for (const auto& path : {request.canonicalConfigPath, request.configPath()}) {
        QFile configuration(path);
        QVERIFY(configuration.open(QIODevice::ReadOnly));
        const auto input = QJsonDocument::fromJson(configuration.readAll()).object()
            .value(QStringLiteral("inputs")).toArray().first().toObject().value(QStringLiteral("path")).toString();
        QVERIFY(QFileInfo(input).isAbsolute());
        QVERIFY(input != raster);
        QFile copied(input);
        QVERIFY(copied.open(QIODevice::ReadOnly));
        QCOMPARE(copied.readAll(), payload);
    }
}

void RunWorkflowTests::cancelledPreflightCannotQueue()
{
    QTemporaryDir directory;
    const QString config = directory.filePath(QStringLiteral("source.json"));
    QVERIFY(Write(config, "{\"output\":{}}"));
    const auto before = RequestDocuments();
    qputenv("TSUNAMI_UI_WORKFLOW_DELAY", "validate");
    SimulationRunnerWidget runner;
    runner.setRunProfile(CanonicalProfile(config));
    runner.launch();
    auto* view = runner.findChild<QTextEdit*>(QStringLiteral("runPreflightDiagnostics"));
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(view->toPlainText().contains(QStringLiteral(" validate --config ")), 10000);
    auto* cancel = runner.findChild<QPushButton*>(QStringLiteral("cancelPreflightButton"));
    QVERIFY(cancel && cancel->isEnabled());
    cancel->click();
    QTRY_VERIFY_WITH_TIMEOUT(!runner.hasActiveRun(), 10000);
    QTest::qWait(50);
    QCOMPARE(RequestDocuments(), before);
}

void RunWorkflowTests::closeWaitsForCancelledPreflight()
{
    QTemporaryDir directory;
    const QString config = directory.filePath(QStringLiteral("source.json"));
    QVERIFY(Write(config, "{\"output\":{}}"));
    qputenv("TSUNAMI_UI_WORKFLOW_DELAY", "validate");
    SimulationRunnerWidget runner;
    runner.setRunProfile(CanonicalProfile(config));
    runner.launch();
    bool closeReady = false;
    connect(&runner, &SimulationRunnerWidget::closeReady, &runner, [&closeReady] { closeReady = true; });
    QTimer::singleShot(0, &runner, [&runner] {
        if (auto* dialog = runner.findChild<QMessageBox*>()) {
            for (auto* button : dialog->buttons())
                if (button->text() == QStringLiteral("Cancel Run and Close")) button->click();
        }
    });
    QVERIFY(!runner.prepareForClose(&runner));
    QTRY_VERIFY_WITH_TIMEOUT(closeReady, 10000);
    QVERIFY(!runner.hasActiveRun());
    QVERIFY(runner.prepareForClose(&runner));
}

int main(int argc, char** argv)
{
    if (argc > 1) {
        const QString command = QString::fromLocal8Bit(argv[1]);
        if (command == QStringLiteral("validate") || command == QStringLiteral("--dry-run") ||
            command == QStringLiteral("import-par") || command == QStringLiteral("run")) {
            QCoreApplication helper(argc, argv);
            return ConfigHelper(helper.arguments());
        }
    }
    QApplication application(argc, argv);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiRunWorkflow-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    RunWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "RunWorkflowTests.moc"
