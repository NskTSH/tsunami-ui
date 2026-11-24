#include "SharedScenarioStorageFixtures_p.h"
#include "model/Project.h"
#include "model/ProjectScenarioAdmission.h"

#include <QElapsedTimer>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest>

#include <optional>
#include <type_traits>
#include <utility>

using namespace SharedScenarioStorageFixtures;

namespace {
template<class Function>
auto OnWorker(Root& root, Function function) -> std::optional<std::invoke_result_t<Function>>
{
    auto future = QtConcurrent::run(std::move(function));
    QElapsedTimer timer; timer.start();
    while (!future.isFinished() && timer.elapsed() < 10000) QTest::qWait(5);
    if (!future.isFinished()) { root.preserve(); return {}; }
    return future.result();
}

struct ManagedFixture
{
    Fixture fixture;
    ProjectMountLease inputs, report;
    QString inputRoot, reportRoot, reportPath;
};

bool Managed(Root& root, const QString& name, ManagedFixture& output, QString* error)
{
    ManagedFixture candidate;
    if (!ProjectMountStore::beginPrivate(root.path(name + "-inputs-cache"), QString(64, QLatin1Char('a')), 1,
        1024 * 1024, "hdf5", candidate.inputs, error)) return false;
    candidate.inputRoot = candidate.inputs->rootDirectory();
    if (!Create(candidate.inputRoot, candidate.fixture, error, false) ||
        !ProjectMountStore::publishVerified(candidate.inputs, error)) return false;
    if (!ProjectMountStore::beginPrivate(root.path(name + "-report-cache"), QString(64, QLatin1Char('b')), 1,
        1024 * 1024, "hdf5", candidate.report, error)) return false;
    candidate.reportRoot = candidate.report->rootDirectory();
    candidate.reportPath = QDir(candidate.reportRoot).filePath("registered/datum.json");
    if (!Write(candidate.reportPath, candidate.fixture.reportBytes) ||
        !ProjectMountStore::publishVerified(candidate.report, error)) return false;
    auto scenario = *candidate.fixture.document.scenarioDraft();
    auto coastal = scenario.configuration.value("coastal_data").toObject();
    auto transformations = coastal.value("vertical_datum_transformations").toArray();
    auto transformation = transformations[0].toObject(); auto report = transformation.value("report").toObject();
    report.insert("path", candidate.reportPath); transformation.insert("report", report); transformations[0] = transformation;
    coastal.insert("vertical_datum_transformations", transformations); scenario.configuration.insert("coastal_data", coastal);
    if (!candidate.fixture.document.setScenarioDraft(scenario, error)) return false;
    output = std::move(candidate); return true;
}

struct Prepared
{
    std::shared_ptr<const ProjectScenarioCandidate> candidate;
    QString error;
};

bool Apply(Project& project, const Fixture& fixture, Root& root, QString* error)
{
    const auto capture = project.captureScenarioEdit(error);
    if (!capture) return false;
    QVector<WorkspaceLayerData> inputs;
    for (const auto& layer : fixture.document.layers()) if (layer.rasterSource) inputs.append(layer);
    const auto scenario = fixture.document.scenarioDraft();
    const auto model = fixture.document.modelDraft();
    const auto result = OnWorker(root, [capture, scenario, inputs, model] {
        Prepared output;
        output.candidate = ProjectScenarioAdmission::prepare(capture, scenario, inputs, model, &output.error);
        return output;
    });
    if (!result) { if (error) *error = "Worker admission did not complete within the fixed test bound."; return false; }
    if (!result->candidate) { if (error) *error = result->error; return false; }
    return project.applyScenarioEdit(result->candidate, error);
}

QString Report(const WorkspaceDocument& document)
{
    return document.scenarioDraft()->configuration.value("coastal_data").toObject()
        .value("vertical_datum_transformations").toArray()[0].toObject().value("report").toObject().value("path").toString();
}

struct Saved
{
    bool passed = false;
    QString error;
    ProjectStoragePlan plan;
    ProjectFileRevision written;
};

struct Opened
{
    bool passed = false;
    QString error;
    ProjectStorageDocument storage;
};
} // namespace

class SharedScenarioStorageProjectWorkflowTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void actualProjectUndoRedoAndColdEmbeddedSaveKeepExactlyTheRequiredMounts();
};

void SharedScenarioStorageProjectWorkflowTests::actualProjectUndoRedoAndColdEmbeddedSaveKeepExactlyTheRequiredMounts()
{
    Root root; ManagedFixture first, second; QString error;
    QVERIFY2(Managed(root, "first", first, &error), qPrintable(error));
    QVERIFY2(Managed(root, "second", second, &error), qPrintable(error));
    Project project;
    QVERIFY2(Apply(project, first.fixture, root, &error), qPrintable(error));
    first.inputs.reset(); first.report.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(10000));
    QVERIFY(QFileInfo::exists(first.inputRoot)); QVERIFY(QFileInfo::exists(first.reportPath));
    QVERIFY2(Apply(project, second.fixture, root, &error), qPrintable(error));
    second.inputs.reset(); second.report.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(10000));
    QVERIFY(QFileInfo::exists(first.inputRoot)); QVERIFY(QFileInfo::exists(first.reportPath)); // Undo owns both old roots
    QVERIFY(QFileInfo::exists(second.inputRoot)); QVERIFY(QFileInfo::exists(second.reportPath));
    QVERIFY(project.undo());
    QCOMPARE(project.document().layer("terrain")->sourcePath, first.fixture.original);
    QCOMPARE(project.bathymetryPath(), first.fixture.original);
    QCOMPARE(Report(project.document()), first.reportPath);
    QCOMPARE(Read(project.document().layer("roughness")->sourcePath), first.fixture.roughnessBytes);
    QVERIFY(project.redo());
    QCOMPARE(project.document().layer("terrain")->sourcePath, second.fixture.original);
    QCOMPARE(project.bathymetryPath(), second.fixture.original);
    QCOMPARE(Report(project.document()), second.reportPath);
    QCOMPARE(Read(project.document().layer("faces")->sourcePath), second.fixture.facesBytes);
    WorkspaceDocument snapshot;
    QVERIFY2(project.captureProjectSave(snapshot, &error), qPrintable(error));
    auto lifetime = project.sourceLifetime();
    const QString destination = root.path("cold-owned-project.tsunamiproj");
    auto saved = OnWorker(root, [snapshot, lifetime, destination] {
        Q_UNUSED(lifetime); // exact bridge until registered worker retention is acquired
        Saved output;
        output.passed = ProjectStorage::prepare(snapshot, {}, destination, ProjectStorageMode::Hdf5EmbeddedInputs,
            output.plan, &output.error) && ProjectStorage::write(output.plan, destination, &output.error, {}, {}, &output.written);
        return output;
    });
    QVERIFY(saved); QVERIFY2(saved->passed, qPrintable(saved->error));
    QVERIFY2(project.publishProjectSave(snapshot, destination, ProjectStorageMode::Hdf5EmbeddedInputs, &error,
        saved->written, &saved->plan.publishedDocument), qPrintable(error));
    saved.reset();
    lifetime.clear();
    project.createNew("closed authoring");
    QVERIFY(ProjectMountStore::waitForCleanup(10000));
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(first.inputRoot) && !QFileInfo::exists(first.reportRoot) &&
        !QFileInfo::exists(second.inputRoot) && !QFileInfo::exists(second.reportRoot), 10000);
    // No original private source, undo entry, capture, candidate or save bridge
    // remains. Cold decoding below must use the new embedded archive only.
    auto opened = OnWorker(root, [destination, cache = root.path("cold-cache")] {
        Opened output; output.passed = ProjectStorage::read(destination, output.storage, &output.error, {}, cache); return output;
    });
    QVERIFY(opened); QVERIFY2(opened->passed, qPrintable(opened->error));
    Project cold;
    QVERIFY2(cold.adoptProjectStorage(destination, std::move(opened->storage), &error, true), qPrintable(error));
    opened.reset();
    QVERIFY(cold.document().scenarioDraft()); QVERIFY(ProjectionSlotsEmpty(cold.document()));
    QCOMPARE(cold.document().layer("terrain")->rasterSource->fingerprint(), second.fixture.bindings.value("terrain").fingerprint());
    QCOMPARE(Read(cold.document().layer("roughness")->sourcePath), second.fixture.roughnessBytes);
    QCOMPARE(Read(cold.document().layer("faces")->sourcePath), second.fixture.facesBytes);
    QCOMPARE(Read(Report(cold.document())), second.fixture.reportBytes);
    QVERIFY(!cold.document().layer("terrain")->sourcePath.startsWith(second.inputRoot + '/'));
    QVERIFY(!Report(cold.document()).startsWith(second.reportRoot + '/'));
    cold.createNew("closed cold project");
    QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

QTEST_GUILESS_MAIN(SharedScenarioStorageProjectWorkflowTests)
#include "SharedScenarioStorageProjectWorkflowTests.moc"
