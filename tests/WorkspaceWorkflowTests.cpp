#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/Project.h"
#include "ui/AnalysisPanel.h"
#include "ui/GaugePanel.h"
#include "ui/GridViewerWidget.h"
#include "ui/MainWindow.h"
#include "ui/ObjectTreeWidget.h"
#include "UiRetirementTestOwner.h"
#include "LegacyWorkspaceJson.h"
#include "ui/RunProfileEditor.h"
#include "ui/SimulationRunnerWidget.h"
#include "ui/WorkspaceMapTools.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QtTest>

namespace {

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray GridBytes()
{
    return QByteArrayLiteral("ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-10 -20\n-30 -40\n");
}

QString Hash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QJsonObject Artifact(const QString& id, const QString& relative, const QByteArray& bytes,
                     const QString& dtype, const QJsonArray& shape)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("path"), relative},
        {QStringLiteral("media_type"), QStringLiteral("text/plain; charset=utf-8")},
        {QStringLiteral("required"), true}, {QStringLiteral("sha256"), Hash(bytes)},
        {QStringLiteral("shape"), shape}, {QStringLiteral("dtype"), dtype},
        {QStringLiteral("size_bytes"), static_cast<double>(bytes.size())}};
}

QString MakePackage(const QString& root)
{
    const QString path = QDir(root).filePath(QStringLiteral("workflow-run"));
    if (!QDir().mkpath(QDir(path).filePath(QStringLiteral("results")))) return {};
    QStringList index{QStringLiteral("NSKTSH-RESULT-INDEX-V1"), QStringLiteral("schema_version=1"),
        QStringLiteral("run_id=workflow-run"), QStringLiteral("dataset_count=2")};
    QJsonArray artifacts;
    for (int i = 0; i < 2; ++i) {
        const bool velocity = i == 1;
        const QString id = velocity ? QStringLiteral("u_25") : QStringLiteral("eta_5");
        const QString type = velocity ? QStringLiteral("velocity_u") : QStringLiteral("water_surface_elevation");
        const QByteArray bytes = velocity ? QByteArray("101 102\n103 104\n") : QByteArray("1 2\n3 4\n");
        const QString relative = QStringLiteral("results/") + id + QStringLiteral(".txt");
        if (!Write(QDir(path).filePath(relative), bytes)) return {};
        artifacts.append(Artifact(id, relative, bytes, QStringLiteral("float64-text-matrix"), {2, 2}));
        const QString prefix = QStringLiteral("dataset.%1.").arg(i);
        index.append({prefix + QStringLiteral("id=") + id,
            prefix + QStringLiteral("artifact_id=") + id, prefix + QStringLiteral("dataset_type=") + type,
            prefix + (velocity ? QStringLiteral("timestep=25") : QStringLiteral("timestep=5")),
            prefix + (velocity ? QStringLiteral("time_seconds=8.5") : QStringLiteral("time_seconds=1.25")),
            prefix + QStringLiteral("rows=2"), prefix + QStringLiteral("columns=2"),
            prefix + QStringLiteral("orientation=x_rows_y_columns"), prefix + QStringLiteral("dtype=float64"),
            prefix + (velocity ? QStringLiteral("units=m/s") : QStringLiteral("units=m")),
            prefix + QStringLiteral("horizontal_crs=local_cartesian_unspecified"),
            prefix + QStringLiteral("vertical_datum=simulation_input_unspecified"),
            prefix + QStringLiteral("sha256=") + Hash(bytes)});
    }
    const QByteArray indexBytes = (index.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    if (!Write(QDir(path).filePath(QStringLiteral("results/index.v1")), indexBytes)) return {};
    artifacts.append(Artifact(QStringLiteral("result_index"), QStringLiteral("results/index.v1"),
        indexBytes, QStringLiteral("result-index-v1"), {2}));
    const QJsonObject manifest{{QStringLiteral("schema_version"), 1},
        {QStringLiteral("run_id"), QStringLiteral("workflow-run")},
        {QStringLiteral("artifacts"), artifacts}, {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("runtime"), QJsonObject{}}, {QStringLiteral("effective_config"), QJsonObject{}},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-09-22T00:00:00Z")},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-09-22T00:00:01Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{{QStringLiteral("code"), QStringLiteral("completed")},
            {QStringLiteral("status"), QStringLiteral("completed")}, {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("workspace workflow fixture")},
            {QStringLiteral("details"), QJsonArray{}}}}};
    return Write(QDir(path).filePath(QStringLiteral("run_manifest.json")), QJsonDocument(manifest).toJson())
        ? path : QString();
}

QString LayerFor(const Project& project, const QString& id)
{
    for (const auto& layer : project.layers()) if (layer.datasetId == id) return layer.id;
    return {};
}

QVector<QStringList> ParseCsv(const QString& text)
{
    QVector<QStringList> rows;
    QStringList row;
    QString cell;
    bool quoted = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (ch == QLatin1Char('"')) {
            if (quoted && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('"')) {
                cell += ch;
                ++i;
            } else quoted = !quoted;
        } else if (!quoted && ch == QLatin1Char(',')) {
            row.append(cell);
            cell.clear();
        } else if (!quoted && ch == QLatin1Char('\n')) {
            if (cell.endsWith(QLatin1Char('\r'))) cell.chop(1);
            row.append(cell);
            rows.append(row);
            row.clear();
            cell.clear();
        } else cell += ch;
    }
    return rows;
}

bool ExportGraphThroughDialog(AnalysisPanel* panel, const QString& destination)
{
    QPushButton* exportButton = nullptr;
    for (auto* button : panel->findChildren<QPushButton*>())
        if (button->text() == QStringLiteral("Export graph")) exportButton = button;
    if (!exportButton) return false;
    bool selected = false;
    int attempts = 0;
    QTimer timer;
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, panel, [&] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (dialog) {
            dialog->setDirectory(QFileInfo(destination).absolutePath());
            dialog->selectFile(QFileInfo(destination).fileName());
            selected = QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
            timer.stop();
        } else if (++attempts > 500) {
            if (auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget())) modal->reject();
            timer.stop();
        }
    });
    timer.start();
    exportButton->click();
    timer.stop();
    return selected && QFileInfo(destination).isFile();
}

} // namespace

class WorkspaceWorkflowTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void profileAndGaugesShareAcrossWindowsAndPersist();
    void independentSavedPolylinesRestoreImmediately();
    void historyRestoreLoadsRequestedInputsAndGauges();
    void failedHistoryRestorePreservesInputAvailability_data();
    void failedHistoryRestorePreservesInputAvailability();
    void selectedMapFieldDrivesAnalysisAndExportedProvenance();
};

void WorkspaceWorkflowTests::profileAndGaugesShareAcrossWindowsAndPersist()
{
    QTemporaryDir root;
    auto project = QSharedPointer<Project>::create();
    const QString firstId = project->views().front().id;
    const QString secondId = project->addView(QStringLiteral("second"), QStringLiteral("Second"));
    RunProfile profile;
    profile.maximumMemoryBytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    profile.snapshotIntervalSteps = 13;
    profile.gaugeSampleIntervalSteps = 7;
    QVERIFY(project->setRunProfile(profile));
    QVERIFY(project->setGauges({{QStringLiteral("coast-a"), 10.0, 20.0}}));
    MainWindow first(project, firstId, nullptr, retirement_.coordinator());
    MainWindow second(project, secondId, nullptr, retirement_.coordinator());
    auto* runnerA = first.findChild<SimulationRunnerWidget*>();
    auto* runnerB = second.findChild<SimulationRunnerWidget*>();
    auto* gaugesA = first.findChild<GaugePanel*>();
    auto* gaugesB = second.findChild<GaugePanel*>();
    QVERIFY(runnerA && runnerB && gaugesA && gaugesB);
    QCOMPARE(runnerA->runProfile().toJson(), profile.toJson());
    QCOMPARE(runnerB->runProfile().toJson(), profile.toJson());
    QCOMPARE(gaugesA->sampleIntervalSteps(), 7ULL);
    QCOMPARE(gaugesB->points(), project->gauges());

    auto* editor = runnerA->findChild<RunProfileEditor*>();
    auto* memory = editor->findChild<QLineEdit*>(QStringLiteral("runProfile_maximum_memory_bytes"));
    QVERIFY(memory);
    memory->setText(QStringLiteral("4294967296"));
    QCOMPARE(project->runProfile().maximumMemoryBytes, 4294967296ULL);
    QCOMPARE(runnerB->runProfile().maximumMemoryBytes, 4294967296ULL);
    memory->setText(QStringLiteral("pending edit"));
    QVERIFY(!editor->isValid());
    auto camera = project->view(firstId)->camera;
    camera.centerX = 2.5;
    QVERIFY(project->setViewCamera(firstId, camera));
    QVERIFY(gaugesB->addPoint(30.0, 40.0));
    QCOMPARE(memory->text(), QStringLiteral("pending edit"));
    QCOMPARE(gaugesA->points(), project->gauges());
    QCOMPARE(project->gauges().size(), qsizetype(2));
    memory->setText(QStringLiteral("4294967296"));
    const QString document = root.filePath(QStringLiteral("shared.tsunamiproj"));
    QVERIFY(project->saveProject(document));
    auto reopened = QSharedPointer<Project>::create();
    QVERIFY(reopened->loadProject(document));
    MainWindow restored(reopened, firstId, nullptr, retirement_.coordinator());
    QCOMPARE(restored.findChild<SimulationRunnerWidget*>()->runProfile().toJson(), project->runProfile().toJson());
    QCOMPARE(restored.findChild<GaugePanel*>()->points(), project->gauges());
    QCOMPARE(restored.findChild<GaugePanel*>()->sampleIntervalSteps(), 7ULL);
}

void WorkspaceWorkflowTests::independentSavedPolylinesRestoreImmediately()
{
    QTemporaryDir root;
    Project original;
    const QString firstId = original.views().front().id;
    const QString secondId = original.addView(QStringLiteral("second"));
    const QVector<QPointF> firstLine{{0.0, 0.0}, {1.0, 1.0}};
    const QVector<QPointF> secondLine{{0.0, 1.0}, {1.0, 0.0}};
    QVERIFY(original.setProfilePolyline(firstId, firstLine));
    QVERIFY(original.setProfilePolyline(secondId, secondLine));
    const QString path = root.filePath(QStringLiteral("profiles.tsunamiproj"));
    QVERIFY(original.saveProject(path));
    auto project = QSharedPointer<Project>::create();
    QVERIFY(project->loadProject(path));
    MainWindow first(project, firstId, nullptr, retirement_.coordinator());
    MainWindow second(project, secondId, nullptr, retirement_.coordinator());
    QCOMPARE(first.findChild<AnalysisPanel*>()->profilePolyline(), firstLine);
    QCOMPARE(first.findChild<GridViewerWidget*>()->mapTools()->profilePolyline(), firstLine);
    QCOMPARE(second.findChild<AnalysisPanel*>()->profilePolyline(), secondLine);
    QCOMPARE(second.findChild<GridViewerWidget*>()->mapTools()->profilePolyline(), secondLine);
    const QVector<QPointF> changed{{0.0, 0.0}, {1.0, 0.0}, {1.0, 1.0}};
    first.findChild<GridViewerWidget*>()->mapTools()->profilePolylineChanged(changed);
    QCOMPARE(project->view(firstId)->profilePolyline, changed);
    QCOMPARE(first.findChild<AnalysisPanel*>()->profilePolyline(), changed);
    QCOMPARE(second.findChild<AnalysisPanel*>()->profilePolyline(), secondLine);
}

void WorkspaceWorkflowTests::historyRestoreLoadsRequestedInputsAndGauges()
{
    QTemporaryDir root;
    const QString par = root.filePath(QStringLiteral("history.par"));
    const QString bath = root.filePath(QStringLiteral("history.asc"));
    ParameterSet snapshot;
    snapshot.setDeltaT(0.125);
    snapshot.setTimesteps(123);
    QVERIFY(snapshot.saveToFile(par));
    QVERIFY(Write(bath, GridBytes()));
    auto project = QSharedPointer<Project>::create();
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    QVERIFY(runner);
    runner->setProjectInputsAvailable(false);
    runner->restoreRunInputsRequested(par, bath);
    QTRY_VERIFY_WITH_TIMEOUT(project->gridDataset()->isLoaded() && project->bathymetryPath() == bath, 5000);
    QVERIFY(runner->projectInputsAvailable());
    QCOMPARE(project->parameterSet()->timesteps(), 123);
    QCOMPARE(project->parameterSet()->deltaT(), 0.125);
    QCOMPARE(project->parFilePath(), par);
    // The object tree: the terrain with its shoreline, the parameters with their
    // sources, computation mask and calculation grid.
    auto* tree = window.findChild<ObjectTreeWidget*>(QStringLiteral("objectTree"));
    QVERIFY(tree);
    const auto findLayer = [tree](const QString& id) -> QTreeWidgetItem* {
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            if ((*it)->data(0, Qt::UserRole).toString() == id) return *it;
        return nullptr;
    };
    const auto parentId = [&findLayer](const QString& id) {
        const QTreeWidgetItem* item = findLayer(id);
        return item && item->parent() ? item->parent()->data(0, Qt::UserRole).toString() : QString();
    };
    QTRY_COMPARE(parentId(WorkspaceDocument::ShorelineLayerId), QStringLiteral("bathymetry"));
    QTRY_COMPARE(parentId(WorkspaceDocument::SourcesLayerId), QStringLiteral("parameters"));
    QCOMPARE(parentId(WorkspaceDocument::ComputationMaskLayerId), QStringLiteral("parameters"));
    QCOMPARE(parentId(WorkspaceDocument::ComputationalGridLayerId), QStringLiteral("parameters"));
    // Shown at first: the shoreline and the sources; the mask and the grid are off.
    QCOMPARE(findLayer(WorkspaceDocument::ShorelineLayerId)->checkState(0), Qt::Checked);
    QCOMPARE(findLayer(WorkspaceDocument::ComputationalGridLayerId)->checkState(0), Qt::Unchecked);
    const QList<GaugeDefinition> points{{QStringLiteral("history-point"), 0.5, 1.5}};
    runner->restoreRunGaugesRequested(points);
    QCOMPARE(project->gauges(), points);
    QCOMPARE(window.findChild<GaugePanel*>()->points(), points);
    window.findChild<GridViewerWidget*>()->mapTools()->gaugePlaced(1.0, 2.0);
    QCOMPARE(project->gauges().size(), qsizetype(2));
    QCOMPARE(project->gauges().last().x, 1.0);
    QCOMPARE(project->gauges().last().y, 2.0);

    // Repeat with changes: the run's profile and gauges arrive with its inputs.
    RunProfile repeated = project->document().runProfile();
    repeated.gaugeSampleIntervalSteps += 3;
    const QList<GaugeDefinition> repeatedGauges{{QStringLiteral("repeated-point"), 0.5, 0.5}};
    runner->restoreRunRequested(repeated, repeatedGauges, par, bath);
    QTRY_VERIFY_WITH_TIMEOUT(project->gauges() == repeatedGauges, 5000);
    QCOMPARE(project->document().runProfile().gaugeSampleIntervalSteps, repeated.gaugeSampleIntervalSteps);
    QVERIFY(runner->projectInputsAvailable());
}

void WorkspaceWorkflowTests::failedHistoryRestorePreservesInputAvailability_data()
{
    QTest::addColumn<QString>("previousState");
    QTest::addColumn<bool>("expectedAvailable");
    QTest::newRow("valid-previous-inputs") << QString("valid") << true;
    QTest::newRow("unloaded-previous-grid") << QString("unloaded-grid") << false;
    QTest::newRow("unavailable-previous-parameters") << QString("missing-parameters") << false;
}

void WorkspaceWorkflowTests::failedHistoryRestorePreservesInputAvailability()
{
    QFETCH(QString, previousState);
    QFETCH(bool, expectedAvailable);
    QTemporaryDir root;
    auto project = QSharedPointer<Project>::create();
    const QString oldBath = root.filePath(QStringLiteral("previous.asc"));
    QVERIFY(Write(oldBath, GridBytes()));
    if (previousState == QStringLiteral("missing-parameters")) {
        // Loading a legacy document without a snapshot creates the real
        // unavailable-parameters state. setParFilePath() means a repair.
        WorkspaceDocument legacy;
        legacy.execution().parameterFile = root.filePath("missing-original.par");
        legacy.execution().bathymetryFile = oldBath;
        auto object = QJsonDocument::fromJson(legacy.encode()).object();
        DropSchemaEightFields(object);
        object.insert("schema_version", 1);
        for (const auto* key : {"parameter_snapshot", "run_profile", "gauges", "annotations_grid", "model_draft", "scenario_draft"})
            object.remove(QLatin1String(key));
        auto views = object.value("views").toArray();
        for (qsizetype i = 0; i < views.size(); ++i) {
            auto view = views.at(i).toObject();
            view.remove("result_selection");
            view.remove("profile_polyline_grid");
            views[i] = view;
        }
        object.insert("views", views);
        const QString path = root.filePath("legacy.tsunamiproj");
        QVERIFY(Write(path, QJsonDocument(object).toJson()));
        QString error;
        QVERIFY2(project->loadProject(path, &error), qPrintable(error));
        QVERIFY(!project->parametersAvailable());
        QVERIFY(project->gridDataset()->isLoaded());
    } else {
        if (previousState == QStringLiteral("valid"))
            QVERIFY(project->gridDataset()->loadASC(oldBath));
        project->setBathymetryPath(oldBath);
    }
    auto profile = project->runProfile();
    const QString self = QCoreApplication::applicationFilePath();
    profile.engine = RunEngine::CommandLine;
    profile.toolchain = {self, self, self};
    QVERIFY(project->setRunProfile(profile));
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    QVERIFY(runner);
    auto* launch = runner->findChild<QPushButton*>(QStringLiteral("launchSimulationButton"));
    QVERIFY(launch);
    QCOMPARE(runner->projectInputsAvailable(), expectedAvailable);
    QCOMPARE(launch->isEnabled(), expectedAvailable);
    const auto previous = project->parameterSet()->toSnapshot();
    const auto previousParPath = project->parFilePath();
    runner->restoreRunInputsRequested(root.filePath(QStringLiteral("missing.par")), oldBath);
    QCOMPARE(runner->projectInputsAvailable(), expectedAvailable);
    QCOMPARE(launch->isEnabled(), expectedAvailable);
    project->setName(QStringLiteral("Renamed after failed history restore"));
    QCOMPARE(runner->projectInputsAvailable(), expectedAvailable);
    QCOMPARE(project->parameterSet()->toSnapshot(), previous);

    const QString par = root.filePath(QStringLiteral("history.par"));
    ParameterSet parameters;
    parameters.setTimesteps(777);
    QVERIFY(parameters.saveToFile(par));
    QTimer dismissErrors;
    dismissErrors.setInterval(10);
    connect(&dismissErrors, &QTimer::timeout, &window, [&window] {
        for (auto* dialog : window.findChildren<QMessageBox*>()) dialog->accept();
    });
    dismissErrors.start();
    runner->restoreRunInputsRequested(par, root.filePath(QStringLiteral("missing.asc")));
    QVERIFY(!runner->projectInputsAvailable());
    QVERIFY(!launch->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QPushButton*>(QStringLiteral("cancelDataLoadingButton"))->isHidden(), 5000);
    QTest::qWait(100);
    project->setName(QStringLiteral("Still failed"));
    QCOMPARE(runner->projectInputsAvailable(), expectedAvailable);
    QCOMPARE(launch->isEnabled(), expectedAvailable);
    QCOMPARE(project->bathymetryPath(), oldBath);
    QCOMPARE(project->parFilePath(), previousParPath);
    QCOMPARE(project->parameterSet()->toSnapshot(), previous);

    // Repeat with changes of another run whose inputs cannot be restored: its
    // profile and gauges are not taken over, the runner shows the project's own again.
    const RunProfile ownProfile = project->document().runProfile();
    const auto ownGauges = project->gauges();
    RunProfile otherProfile = ownProfile;
    otherProfile.gaugeSampleIntervalSteps = ownProfile.gaugeSampleIntervalSteps + 7;
    const QList<GaugeDefinition> otherGauges{{QStringLiteral("other-run"), 0.5, 0.5}};
    runner->setRunProfile(otherProfile);   // what Repeat with changes shows at once
    runner->restoreRunRequested(otherProfile, otherGauges, root.filePath(QStringLiteral("missing.par")), oldBath);
    QCOMPARE(project->document().runProfile().gaugeSampleIntervalSteps, ownProfile.gaugeSampleIntervalSteps);
    QCOMPARE(project->gauges(), ownGauges);
    QCOMPARE(runner->runProfile().gaugeSampleIntervalSteps, ownProfile.gaugeSampleIntervalSteps);
}

void WorkspaceWorkflowTests::selectedMapFieldDrivesAnalysisAndExportedProvenance()
{
    QTemporaryDir root;
    const QString package = MakePackage(root.path());
    QVERIFY(!package.isEmpty());
    auto project = QSharedPointer<Project>::create();
    MainWindow window(project, {}, nullptr, retirement_.coordinator());
    auto* runner = window.findChild<SimulationRunnerWidget*>();
    auto* viewer = window.findChild<GridViewerWidget*>();
    auto* analysis = window.findChild<AnalysisPanel*>();
    QVERIFY(runner && viewer && analysis);
    runner->openResultRequested(package, QStringLiteral("workflow-run"));
    QTRY_VERIFY_WITH_TIMEOUT(!LayerFor(*project, QStringLiteral("eta_5")).isEmpty(), 5000);
    QString error;
    QVERIFY2(viewer->selectWorkspaceResult(LayerFor(*project, QStringLiteral("eta_5")), {}, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(viewer->activeFrame() && viewer->activeDatasetId() == QStringLiteral("eta_5"), 5000);
    analysis->setProfilePolyline({QPointF(0, 0), QPointF(1, 1)});
    QVERIFY2(analysis->calculateProfile(&error), qPrintable(error));
    QCOMPARE(analysis->curves().first().points.first().y(), 1.0);
    QCOMPARE(analysis->curves().first().points.last().y(), 4.0);
    QVERIFY2(viewer->selectWorkspaceResult(LayerFor(*project, QStringLiteral("u_25")), {}, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(viewer->activeFrame() && viewer->activeDatasetId() == QStringLiteral("u_25"), 5000);
    QVERIFY(analysis->curves().isEmpty());
    QVERIFY2(analysis->calculateProfile(&error), qPrintable(error));
    QCOMPARE(analysis->curves().first().points.first().y(), 101.0);
    QCOMPARE(analysis->curves().first().points.last().y(), 104.0);
    QCOMPARE(analysis->analysisContext().datasetId, QStringLiteral("u_25"));
    const auto* view = project->view(window.viewId());
    QVERIFY(view && view->analysisRecipe);
    QCOMPARE(view->analysisRecipe->sourceA.layerId, LayerFor(*project, QStringLiteral("u_25")));
    QCOMPARE(view->analysisRecipe->sourceA.datasetId, QStringLiteral("u_25"));
    const QString csv = root.filePath(QStringLiteral("selected-profile.csv"));
    QVERIFY2(ExportGraphThroughDialog(analysis, csv), qPrintable(analysis->statusText()));
    QFile exported(csv);
    QVERIFY(exported.open(QIODevice::ReadOnly));
    const QByteArray bytes = exported.readAll();
    QVERIFY(bytes.startsWith("run_id,reference_run_id,dataset_id,field,time_seconds,value_units"));
    QVERIFY(bytes.contains("\"workflow-run\",\"\",\"u_25\",\"velocity_u\",8.5,\"m/s\","));
    const auto records = ParseCsv(QString::fromUtf8(bytes));
    const auto points = analysis->curves().first().points;
    QCOMPARE(records.size(), points.size() + 1);
    const auto header = records.first();
    const auto valueColumn = header.indexOf(QStringLiteral("value"));
    const auto xColumn = header.indexOf(QStringLiteral("x"));
    const auto datasetColumn = header.indexOf(QStringLiteral("dataset_id"));
    const auto hashColumn = header.indexOf(QStringLiteral("analysis_context_sha256"));
    const auto contextColumn = header.indexOf(QStringLiteral("analysis_context_json"));
    QVERIFY(valueColumn >= 0 && xColumn >= 0 && datasetColumn >= 0 && hashColumn >= 0 && contextColumn >= 0);
    for (qsizetype i = 0; i < points.size(); ++i) {
        const auto& row = records.at(i + 1);
        QCOMPARE(row.size(), header.size());
        QCOMPARE(row.at(datasetColumn), QStringLiteral("u_25"));
        bool xOk = false, valueOk = false;
        const double x = row.at(xColumn).toDouble(&xOk), value = row.at(valueColumn).toDouble(&valueOk);
        QVERIFY(xOk && valueOk);
        QCOMPARE(x, points.at(i).x());
        QCOMPARE(value, points.at(i).y());
    }
    QCOMPARE(records.at(1).at(valueColumn).toDouble(), 101.0);
    QCOMPARE(records.last().at(valueColumn).toDouble(), 104.0);
    const auto contextBytes = records.at(1).at(contextColumn).toUtf8();
    QCOMPARE(records.at(1).at(hashColumn), Hash(contextBytes));
    const auto context = QJsonDocument::fromJson(contextBytes).object();
    QCOMPARE(context.value(QStringLiteral("dataset_id")).toString(), QStringLiteral("u_25"));
    QCOMPARE(context.value(QStringLiteral("analysis_recipe")).toObject(), analysis->analysisContext().recipe);
    QVERIFY(!bytes.contains("water_surface_elevation"));
    const QString screenshot = qEnvironmentVariable("TSUNAMI_UI_TEST_SCREENSHOT");
    if (!screenshot.isEmpty()) {
        window.resize(1600, 1000);
        window.show();
        auto* analysisDock = window.findChild<QDockWidget*>(QStringLiteral("analysisDock"));
        QVERIFY(analysisDock);
        analysisDock->show();
        analysisDock->raise();
        QCoreApplication::processEvents();
        QToolButton* fit = nullptr;
        for (auto* button : viewer->findChildren<QToolButton*>())
            if (button->text() == QStringLiteral("Fit")) fit = button;
        QVERIFY(fit);
        fit->click();
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(screenshot));
    }
}

int main(int argc, char** argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc, argv);
    if (!qEnvironmentVariable("TSUNAMI_UI_TEST_SCREENSHOT").isEmpty())
        application.setFont(QFont(QStringLiteral("Segoe UI"), 9));
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiWorkspaceWorkflow-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces));
    WorkspaceWorkflowTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "WorkspaceWorkflowTests.moc"
