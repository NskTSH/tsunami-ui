#include "model/Project.h"
#include "model/CanonicalScenarioCapture.h"
#include "model/ParameterSet.h"
#include "model/ProjectScenarioAdmission.h"
#include "model/ScenarioDocument.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <future>
#include <type_traits>

static_assert(!std::is_default_constructible_v<ProjectAuthoringCapture>);
static_assert(!std::is_default_constructible_v<ProjectScenarioCandidate>);

namespace {
const QByteArray TerrainBytes("ncols 3\nnrows 2\nxllcorner 100\nyllcorner 200\ncellsize 5\nNODATA_value -9999\n-2 -4 -8\n-16 -32 -64\n");
QString Sha(const QByteArray& bytes) { return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
bool Write(const QString& path, const QByteArray& bytes) { QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }

struct Edit
{
    WorkspaceScenarioDraft scenario;
    WorkspaceLayerData layer;
};
bool MakeEdit(const QString& path, Edit& output, QString* error = nullptr)
{
    WorkspaceSourceBinding binding; binding.sourceSha256 = Sha(TerrainBytes); binding.encodedBytes = static_cast<quint64>(TerrainBytes.size()); binding.format = "asc";
    WorkspaceTerrainSource source; auto& metadata = source.metadata;
    metadata.rows = 2; metadata.columns = 3; metadata.georeferenced = true;
    metadata.xllCorner = 100; metadata.yllCorner = 200; metadata.cellSize = 5; metadata.hasNoData = true; metadata.noDataValue = -9999;
    metadata.format = "asc"; metadata.sourceConvention = "positive_up"; metadata.sourceSha256 = binding.sourceSha256;
    source.horizontalCrs = "Declared Cartesian metres"; source.verticalDatum = "Declared datum"; binding.terrain = source;
    WorkspaceLayerData layer; layer.id = "terrain-main"; layer.name = "Terrain"; layer.kind = WorkspaceLayerKind::Bathymetry; layer.sourcePath = path; layer.rasterSource = binding;
    auto canonical = ScenarioDocument::newCoastalConfiguration();
    auto grid = canonical.value("grid").toObject(); grid.insert("rows", 2); grid.insert("columns", 3);
    grid.insert("x", QJsonObject{{"spacing_model", "constant"}, {"step", 5.0}}); grid.insert("y", QJsonObject{{"spacing_model", "constant"}, {"step", 5.0}});
    grid.insert("registration", QJsonObject{{"model", "axis_aligned_north_to_south_cell_center_v1"}, {"first_cell_center_x", 102.5}, {"first_cell_center_y", 207.5}});
    canonical.insert("grid", grid);
    const QJsonObject asset{{"role", "topobathymetry"}, {"path", path}, {"sha256", binding.sourceSha256}};
    canonical.insert("inputs", QJsonArray{asset}); auto coastal = canonical.value("coastal_data").toObject();
    auto raster = coastal.value("topobathymetry").toObject(); raster.insert("asset", asset); coastal.insert("topobathymetry", raster); canonical.insert("coastal_data", coastal);
    WorkspaceScenarioDraft scenario;
    if (!WorkspaceScenarioDraft::adoptCanonical("scenario-main", canonical, {{"topobathymetry", layer.id}}, {{layer.id, path, binding}}, scenario, error)) return false;
    output = {scenario, layer}; return true;
}
std::shared_ptr<const ProjectScenarioCandidate> Prepare(const std::shared_ptr<const ProjectAuthoringCapture>& capture,
    const Edit& edit, const ModelDraft& model, QString& error)
{
    return std::async(std::launch::async, [capture, edit, model, &error] {
        return ProjectScenarioAdmission::prepare(capture, edit.scenario, {edit.layer}, model, &error);
    }).get();
}
bool Apply(Project& project, const Edit& edit, QString& error)
{
    const auto capture = project.captureScenarioEdit(&error); if (!capture) return false;
    const auto candidate = Prepare(capture, edit, capture->document().modelDraft(), error);
    return candidate && project.applyScenarioEdit(candidate, &error);
}
bool ManagedTerrain(const QString& cache, ProjectMountLease& lease, QString& source, QString& error, bool verified = true)
{
    if (!ProjectMountStore::beginPrivate(cache, QString(64, QLatin1Char('a')), 123, 4096, "hdf5", lease, &error)) return false;
    source = QDir(lease->rootDirectory()).filePath("terrain.asc");
    return Write(source, TerrainBytes) && (!verified || ProjectMountStore::publishVerified(lease, &error));
}
QJsonObject Domain(const QString& source, const QString& manifest, const QString& output)
{
    return {{"schema_version", 1}, {"source_path", source}, {"output_directory", output},
        {"horizontal_crs", "Declared Cartesian metres"}, {"vertical_datum", "Declared datum"},
        {"crop_enabled", false}, {"crop_row", 0}, {"crop_column", 0}, {"crop_rows", 2}, {"crop_columns", 3},
        {"refinement_ratio", 2}, {"build_mesh", true}, {"definition_enabled", false},
        {"definition", QJsonObject{{"schema_version", 1}, {"levels", QJsonArray{}}, {"adaptation", QJsonObject{{"enabled", false}}}}},
        {"prepared_manifest_path", manifest}, {"runup", QJsonObject{
            {"solver_id", "coastal-fv-reference-cpu"}, {"still_water_level", 0.0}, {"step_seconds", 0.02}, {"steps", 50},
            {"max_cfl", 0.2}, {"hierarchy_time_stepping", "synchronous"}, {"dry_depth", 1e-5}, {"dynamic_adaptation", false},
            {"adaptation_interval", 10}, {"maximum_refinement_levels", 2}, {"maximum_elements", 2000},
            {"refine_threshold", 0.1}, {"coarsen_threshold", 0.01}, {"refine_wet_front", true}, {"boundary_model", "reflective"},
            {"patch_enabled", false}, {"interface_column", 3}, {"patch_ratio", 2}, {"source_license", "fixture"}, {"source_version", "1"},
            {"wave_enabled", false}, {"center_x", 105.0}, {"center_y", 205.0}, {"semi_axis_x", 1.0}, {"semi_axis_y", 1.0},
            {"amplitude", 0.1}, {"rotation_degrees", 0.0}}}};
}
}

class ProjectScenarioTransactionTests : public QObject
{
    Q_OBJECT
private slots:
    void ownerThreadCannotPerformRetentionAndNoProofCanBeFabricated();
    void compoundCommitIsOneUndoAndPreservesParameterSignals();
    void staleAndCrossProjectCandidatesCannotPublish();
    void scenarioCapturesStayBoundToTheirModelAcrossSwitches();
    void createAndStorageAdoptionInvalidateOldCaptures();
    void sameFilenamePromotedSaveInvalidatesCapture();
    void historyIsBoundedAndRevisionNeverRewinds();
    void managedSourcesSurviveUndoRedoAndReleaseAfterLastConsumer();
    void pendingManagedSourceCannotAcquireProof();
    void geometryInvalidationClearsKnownPreparedPortsAsOneUndo();
    void cancelledAndOversizedWorkersCannotPublish();
    void absentDatumReportIsNotAnInventedDependency();
    void legacySettersCannotBypassSharedSourceProof();
    void retainedValueEditsKeepBuildingRfAndScenarioUsableWithoutWorker();
    void ownerSubsetFiltersOnlyPreviouslyCheckedRootMappings();
    void changedLocatorCaseOrUnicodeFoldCannotReuseProof();
};

void ProjectScenarioTransactionTests::ownerThreadCannotPerformRetentionAndNoProofCanBeFabricated()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes));
    Edit edit; QVERIFY(MakeEdit(path, edit)); Project project; QString error; const auto before = project.document().encode();
    const auto capture = project.captureScenarioEdit(&error); QVERIFY2(capture, qPrintable(error));
    QVERIFY(!ProjectScenarioAdmission::prepare(capture, edit.scenario, {edit.layer}, {}, &error)); QVERIFY(error.contains("worker"));
    QVERIFY(!project.applyScenarioEdit({}, &error)); QCOMPARE(project.document().encode(), before); QVERIFY(!project.canUndo());
    const auto tampered = project.captureScenarioEdit();
    const_cast<WorkspaceDocument&>(tampered->document()).setName("Deliberately violated immutable capture contract");
    QVERIFY(!Prepare(tampered, edit, {}, error)); QVERIFY(error.contains("capture changed")); QCOMPARE(project.document().encode(), before);
    const auto candidate = Prepare(capture, edit, {}, error); QVERIFY2(candidate, qPrintable(error));
    QVERIFY2(project.applyScenarioEdit(candidate, &error), qPrintable(error));
    QVERIFY(!project.applyScenarioEdit(candidate, &error)); // Actual accepted edit consumes this revision.
}

void ProjectScenarioTransactionTests::compoundCommitIsOneUndoAndPreservesParameterSignals()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(path, edit));
    Project project; QString error; QSignalSpy history(&project, &Project::historyChanged), changed(&project, &Project::projectChanged),
        layers(&project, &Project::layersChanged), model(&project, &Project::modelDraftChanged), accepted(&project, &Project::scenarioAuthoringCommitted),
        parameters(project.parameterSet(), &ParameterSet::parameterChanged);
    const auto initialRevision = project.authoringRevision(); QVERIFY2(Apply(project, edit, error), qPrintable(error));
    QCOMPARE(history.count(), 1); QCOMPARE(changed.count(), 1); QCOMPARE(layers.count(), 1); QCOMPARE(model.count(), 1); QCOMPARE(accepted.count(), 1); QCOMPARE(parameters.count(), 0);
    QCOMPARE(project.bathymetryPath(), path); QVERIFY(project.runProfile().canonicalConfigPath.isEmpty());
    QVERIFY(project.authoringRevision() > initialRevision); const auto committed = project.authoringRevision();
    QVERIFY(project.undo()); QVERIFY(!project.document().scenarioDraft()); QVERIFY(project.bathymetryPath().isEmpty()); QVERIFY(!project.canUndo());
    QVERIFY(project.authoringRevision() > committed); const auto undone = project.authoringRevision();
    QVERIFY(project.redo()); QVERIFY(project.document().scenarioDraft()); QCOMPARE(project.bathymetryPath(), path); QVERIFY(project.authoringRevision() > undone); QCOMPARE(parameters.count(), 0);
}

void ProjectScenarioTransactionTests::staleAndCrossProjectCandidatesCannotPublish()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(path, edit));
    Project owner, other; QString error; const auto capture = owner.captureScenarioEdit(&error); QVERIFY(capture);
    const auto candidate = Prepare(capture, edit, {}, error); QVERIFY2(candidate, qPrintable(error));
    const auto otherBefore = other.document().encode(); QVERIFY(!other.applyScenarioEdit(candidate, &error)); QCOMPARE(other.document().encode(), otherBefore);
    owner.setName("Newer accepted edit"); const auto newer = owner.document().encode(); QVERIFY(!owner.applyScenarioEdit(candidate, &error)); QCOMPARE(owner.document().encode(), newer);
}

void ProjectScenarioTransactionTests::scenarioCapturesStayBoundToTheirModelAcrossSwitches()
{
    QTemporaryDir directory;
    const auto firstTerrain = directory.filePath(QStringLiteral("first.asc"));
    const auto secondTerrain = directory.filePath(QStringLiteral("second.asc"));
    QVERIFY(Write(firstTerrain, TerrainBytes));
    QVERIFY(Write(secondTerrain, TerrainBytes));
    Edit firstEdit, secondEdit;
    QVERIFY(MakeEdit(firstTerrain, firstEdit));
    QVERIFY(MakeEdit(secondTerrain, secondEdit));
    secondEdit.layer.id = QStringLiteral("terrain-alternative");
    secondEdit.scenario.rasterInputs.front().layerId = secondEdit.layer.id;
    secondEdit.scenario.scenarioId = QStringLiteral("scenario-alternative");

    Project project;
    const auto first = project.currentModelId();
    QString error;
    QVERIFY2(Apply(project, firstEdit, error), qPrintable(error));
    const auto second = project.addModel({}, &error);
    QVERIFY2(!second.isEmpty(), qPrintable(error));
    const auto firstCapture = project.captureScenarioEdit(&error);
    auto pending = firstEdit;
    pending.scenario.configuration.insert("after_capture", true);
    const auto candidate = Prepare(firstCapture, pending, {}, error);
    QVERIFY2(candidate, qPrintable(error));

    QVERIFY(project.setCurrentModel(second));
    QVERIFY(!project.scenarioDraft());
    QVERIFY(!project.applyScenarioEdit(candidate, &error));
    QVERIFY2(Apply(project, secondEdit, error), qPrintable(error));
    const auto saved = project.captureScenarioEdit(&error);
    QVERIFY(saved);
    QCOMPARE(saved->document().currentModelId(), second);
    QCOMPARE(saved->document().scenarioDraft()->scenarioId, secondEdit.scenario.scenarioId);
    QCOMPARE(firstCapture->document().currentModelId(), first);
    QCOMPARE(firstCapture->document().scenarioDraft()->scenarioId, firstEdit.scenario.scenarioId);
    const auto canonical = CanonicalScenarioCapture::fromAuthoring(saved, &error);
    QVERIFY2(canonical, qPrintable(error));
    QCOMPARE(canonical->workspace().currentModelId(), second);
    QCOMPARE(canonical->canonicalConfiguration().value("inputs").toArray().first().toObject().value("path").toString(), secondTerrain);

    const auto archive = directory.filePath(QStringLiteral("two-scenarios.tsunamiproj"));
    QVERIFY2(project.saveProject(archive, ProjectStorageMode::Hdf5EmbeddedInputs, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(archive, &error, true), qPrintable(error));
    QCOMPARE(reopened.scenarioDraft()->fingerprint(), secondEdit.scenario.fingerprint());
    QVERIFY(reopened.setCurrentModel(first));
    QCOMPARE(reopened.scenarioDraft()->fingerprint(), firstEdit.scenario.fingerprint());
    QVERIFY(QFileInfo::exists(reopened.bathymetryPath()));
    QVERIFY(!ProjectStorage::sameFilePath(reopened.bathymetryPath(), firstTerrain));
}

void ProjectScenarioTransactionTests::createAndStorageAdoptionInvalidateOldCaptures()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(path, edit)); QString error;
    Project project; auto capture = project.captureScenarioEdit(); auto candidate = Prepare(capture, edit, {}, error); QVERIFY(candidate);
    const auto old = project.authoringRevision(); project.createNew(); QVERIFY(project.authoringRevision() > old); QVERIFY(!project.applyScenarioEdit(candidate));
    capture = project.captureScenarioEdit(); candidate = Prepare(capture, edit, {}, error); QVERIFY(candidate); const auto previous = project.authoringRevision();
    ProjectStorageDocument storage; QVERIFY2(project.adoptProjectStorage({}, std::move(storage), &error, true), qPrintable(error));
    QVERIFY(project.authoringRevision() > previous); QVERIFY(!project.applyScenarioEdit(candidate));
    capture = project.captureScenarioEdit(); candidate = Prepare(capture, edit, {}, error); QVERIFY(candidate); const auto beforeDraft = project.authoringRevision();
    ProjectStorageDocument draftStorage; QVERIFY(project.adoptProjectDraft(std::move(draftStorage), &error, true));
    QVERIFY(project.authoringRevision() > beforeDraft); QVERIFY(!project.applyScenarioEdit(candidate));
}

void ProjectScenarioTransactionTests::sameFilenamePromotedSaveInvalidatesCapture()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto pathA = directory.filePath("terrain-a.asc"), pathB = directory.filePath("terrain-b.asc");
    QVERIFY(Write(pathA, TerrainBytes)); QVERIFY(Write(pathB, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(pathA, edit)); Project project; QString error; QVERIFY(Apply(project, edit, error));
    const auto projectPath = directory.filePath("same-project.tsunamiproj"); auto snapshot = project.document(); QVERIFY(Write(projectPath, snapshot.encode()));
    ProjectFileRevision revision; QVERIFY(ProjectStorage::captureRevision(projectPath, revision, &error));
    QVERIFY(project.publishProjectSave(snapshot, projectPath, ProjectStorageMode::ExternalLinks, &error, revision, &snapshot));
    const auto capture = project.captureScenarioEdit(); auto pending = edit; pending.scenario.configuration.insert("unexposed_edit", "keep pending");
    const auto candidate = Prepare(capture, pending, capture->document().modelDraft(), error); QVERIFY2(candidate, qPrintable(error));
    auto promoted = project.document(); auto layer = *promoted.layer(edit.layer.id); layer.sourcePath = pathB;
    QVERIFY(promoted.applyScenarioInputs(promoted.scenarioDraft(), {layer})); promoted.execution().bathymetryFile = pathB;
    const auto before = project.authoringRevision(); snapshot = project.document(); QVERIFY(Write(projectPath, promoted.encode()));
    QVERIFY(ProjectStorage::captureRevision(projectPath, revision, &error)); QVERIFY(project.publishProjectSave(snapshot, projectPath, ProjectStorageMode::ExternalLinks, &error, revision, &promoted));
    QVERIFY(project.authoringRevision() > before); QCOMPARE(project.bathymetryPath(), pathB); QVERIFY(!project.applyScenarioEdit(candidate));
}

void ProjectScenarioTransactionTests::historyIsBoundedAndRevisionNeverRewinds()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(path, edit)); Project project; QString error;
    for (int index = 0; index < 35; ++index) {
        edit.scenario.configuration.insert("authoring_counter", index); const auto before = project.authoringRevision();
        QVERIFY2(Apply(project, edit, error), qPrintable(error)); QVERIFY(project.authoringRevision() > before);
    }
    int undos = 0; while (project.canUndo()) { const auto before = project.authoringRevision(); QVERIFY(project.undo()); QVERIFY(project.authoringRevision() > before); ++undos; }
    QCOMPARE(undos, 32); int redos = 0; while (project.canRedo()) { const auto before = project.authoringRevision(); QVERIFY(project.redo()); QVERIFY(project.authoringRevision() > before); ++redos; } QCOMPARE(redos, 32);
}

void ProjectScenarioTransactionTests::managedSourcesSurviveUndoRedoAndReleaseAfterLastConsumer()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error, first, second; ProjectMountLease one, two;
    QVERIFY2(ManagedTerrain(directory.filePath("cache-one"), one, first, error), qPrintable(error));
    QVERIFY2(ManagedTerrain(directory.filePath("cache-two"), two, second, error), qPrintable(error));
    const auto rootOne = one->rootDirectory(), rootTwo = two->rootDirectory(); Edit firstEdit, secondEdit;
    QVERIFY(MakeEdit(first, firstEdit)); QVERIFY(MakeEdit(second, secondEdit));
    {
        Project project; QVERIFY2(Apply(project, firstEdit, error), qPrintable(error)); QVERIFY2(Apply(project, secondEdit, error), qPrintable(error));
        one.reset(); two.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000));
        QVERIFY(QFileInfo::exists(rootOne)); QVERIFY(QFileInfo::exists(rootTwo));
        QVERIFY(project.undo()); QCOMPARE(project.bathymetryPath(), first); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(rootTwo));
        QVERIFY(project.redo()); QCOMPARE(project.bathymetryPath(), second);
        project.createNew(); QVERIFY(ProjectMountStore::waitForCleanup(10000));
        QVERIFY(!QFileInfo::exists(rootOne)); QVERIFY(!QFileInfo::exists(rootTwo));
    }
}

void ProjectScenarioTransactionTests::pendingManagedSourceCannotAcquireProof()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); ProjectMountLease pending; QString path, error;
    QVERIFY(ManagedTerrain(directory.filePath("pending"), pending, path, error, false)); Edit edit; QVERIFY(MakeEdit(path, edit)); Project project;
    const auto before = project.document().encode(); const auto capture = project.captureScenarioEdit();
    QVERIFY(!Prepare(capture, edit, {}, error)); QVERIFY(!error.isEmpty()); QCOMPARE(project.document().encode(), before); QVERIFY(!project.canUndo());
    pending.reset(); QVERIFY(ProjectMountStore::waitForCleanup(10000));
}

void ProjectScenarioTransactionTests::geometryInvalidationClearsKnownPreparedPortsAsOneUndo()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    const auto path = directory.filePath("terrain.asc"), manifest = directory.filePath("synthetic-expected-manifest.json");
    QVERIFY(Write(path, TerrainBytes)); QVERIFY(Write(manifest, "{}")); Edit edit; QVERIFY(MakeEdit(path, edit));
    // Synthetic authoring locator only: this is not an admitted physical domain.
    auto inputs = edit.scenario.configuration.value("inputs").toArray();
    for (const auto* role : {"prepared_domain", "prepared_mesh", "prepared_grid_child"})
        inputs.append(QJsonObject{{"role", role}, {"path", manifest}, {"sha256", Sha("{}")}});
    edit.scenario.configuration.insert("inputs", inputs); edit.scenario.configuration.insert("unexposed_keep", "retain metadata");
    WorkspaceDocument base; QVERIFY(base.applyScenarioInputs(edit.scenario, {edit.layer}));
    ModelDraft model; model.domainPreparation = Domain(path, manifest, directory.path()); QVERIFY(base.setModelDraft(model)); base.execution().bathymetryFile = path;
    auto profile = base.runProfile(); profile.inputMode = RunInputMode::CanonicalConfig; QVERIFY(base.setRunProfile(profile));
    Project project; ProjectStorageDocument storage; storage.document = base;
    QVERIFY2(project.adoptProjectStorage({}, std::move(storage), &error, true), qPrintable(error));
    auto capture = project.captureScenarioEdit(); auto warmup = Prepare(capture, edit, model, error); QVERIFY2(warmup, qPrintable(error));
    QVERIFY(project.applyScenarioEdit(warmup, &error)); QVERIFY(!project.canUndo()); warmup.reset(); capture.reset();
    capture = project.captureScenarioEdit(); auto runupOnly = model; auto runup = runupOnly.domainPreparation.value("runup").toObject();
    runup.insert("steps", 51); runupOnly.domainPreparation.insert("runup", runup);
    auto candidate = Prepare(capture, edit, runupOnly, error); QVERIFY2(candidate, qPrintable(error));
    QVERIFY(!candidate->preparationInvalidated()); QCOMPARE(candidate->document().modelDraft().domainPreparation.value("prepared_manifest_path"), QJsonValue(manifest));
    capture.reset(); candidate.reset(); capture = project.captureScenarioEdit(); auto geometry = model; geometry.domainPreparation.insert("refinement_ratio", 3);
    candidate = Prepare(capture, edit, geometry, error); QVERIFY2(candidate, qPrintable(error)); QVERIFY(candidate->preparationInvalidated());
    QVERIFY(candidate->document().modelDraft().domainPreparation.value("prepared_manifest_path").toString().isEmpty());
    QCOMPARE(candidate->document().scenarioDraft()->configuration.value("inputs").toArray().size(), 1);
    QCOMPARE(candidate->document().scenarioDraft()->configuration.value("unexposed_keep"), QJsonValue("retain metadata"));
    candidate.reset(); capture.reset(); QSignalSpy history(&project, &Project::historyChanged), accepted(&project, &Project::scenarioAuthoringCommitted);
    QVERIFY2(project.setModelDraft(geometry, &error), qPrintable(error)); QCOMPARE(history.count(), 1); QCOMPARE(accepted.count(), 1); QVERIFY(accepted[0][1].toBool());
    QVERIFY(project.undo()); QVERIFY(!project.canUndo()); QCOMPARE(project.modelDraft().domainPreparation.value("prepared_manifest_path"), QJsonValue(manifest));
    QCOMPARE(project.document().scenarioDraft()->configuration.value("inputs").toArray().size(), 4);
}

void ProjectScenarioTransactionTests::cancelledAndOversizedWorkersCannotPublish()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(path, edit)); Project project;
    const auto capture = project.captureScenarioEdit(); const auto before = project.document().encode(); const auto revision = project.authoringRevision(); QString error;
    LoadControl cancelled; cancelled.cancelled = [] { return true; };
    const auto stopped = std::async(std::launch::async, [&] { return ProjectScenarioAdmission::prepare(capture, edit.scenario, {edit.layer}, {}, &error, cancelled); }).get();
    QVERIFY(!stopped); QVERIFY(error.contains("cancelled"));
    ModelDraft oversized; oversized.domainPreparation.insert("too_large", QString(ModelDraft::MaximumDocumentBytes + 1, QLatin1Char('x')));
    QVERIFY(!Prepare(capture, edit, oversized, error)); QVERIFY(!error.isEmpty());
    QCOMPARE(project.document().encode(), before); QCOMPARE(project.authoringRevision(), revision); QVERIFY(!project.canUndo());
}

void ProjectScenarioTransactionTests::absentDatumReportIsNotAnInventedDependency()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(path, edit));
    auto coastal = edit.scenario.configuration.value("coastal_data").toObject();
    coastal.insert("vertical_datum_transformations", QJsonArray{QJsonObject{{"id", "unfinished-report"}, {"provider_metadata", "no file yet"}}});
    edit.scenario.configuration.insert("coastal_data", coastal); Project project; QString error;
    QVERIFY2(Apply(project, edit, error), qPrintable(error));
    QCOMPARE(project.document().scenarioDraft()->configuration.value("coastal_data"), QJsonValue(coastal));
}

void ProjectScenarioTransactionTests::legacySettersCannotBypassSharedSourceProof()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(path, edit)); Project project; QString error;
    QVERIFY(Apply(project, edit, error)); const auto before = project.document().encode(); const auto revision = project.authoringRevision();
    project.setBathymetryPath(directory.filePath("different.asc")); QCOMPARE(project.document().encode(), before); QCOMPARE(project.authoringRevision(), revision);
    auto model = project.modelDraft(); model.domainPreparation = Domain(directory.filePath("new-source.asc"), {}, directory.path());
    QVERIFY(!project.setModelDraft(model, &error)); QVERIFY(error.contains("worker"));
    auto profile = project.runProfile(); profile.canonicalConfigPath = directory.filePath("other.json"); QVERIFY(!project.setRunProfile(profile, &error));
    auto replacement = edit.layer; replacement.sourcePath = directory.filePath("other.asc"); QVERIFY(!project.upsertLayer(replacement, &error));
    QCOMPARE(project.document().encode(), before); QCOMPARE(project.authoringRevision(), revision);
    auto renamed = edit.layer; renamed.name = "Metadata rename keeps exact source proof"; QVERIFY(project.upsertLayer(renamed, &error));
    QCOMPARE(project.document().layer(edit.layer.id)->sourcePath, path); QVERIFY(project.authoringRevision() > revision);
}

void ProjectScenarioTransactionTests::retainedValueEditsKeepBuildingRfAndScenarioUsableWithoutWorker()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(path, edit)); Project project; QString error;
    QVERIFY(Apply(project, edit, error)); QSignalSpy parameters(project.parameterSet(), &ParameterSet::parameterChanged);
    auto model = project.modelDraft(); model.rfProfile.notes = "Owner-thread metadata edit, no new source retention";
    BuildingModel building; building.id = "building-1"; building.name = "Manual building"; building.horizontalCrs = "Declared Cartesian metres"; building.verticalDatum = "Declared datum";
    building.footprint = {{101, 201}, {104, 201}, {104, 204}, {101, 204}}; model.buildings.append(building);
    const auto before = project.authoringRevision(); QVERIFY2(project.setModelDraft(model, &error), qPrintable(error));
    QCOMPARE(project.modelDraft().buildings.size(), 1); QVERIFY(project.authoringRevision() > before); QCOMPARE(parameters.count(), 0);
    auto scenario = *project.document().scenarioDraft(); scenario.configuration.insert("unexposed_value_edit", "all pending views have already merged");
    QVERIFY2(project.applyScenarioValues(scenario, project.modelDraft(), &error), qPrintable(error)); QCOMPARE(parameters.count(), 0);
    QVERIFY(project.undo()); QVERIFY(project.setModelDraft(model, &error)); // Undo restored its private source proof as well.
    auto interpretation = project.modelDraft(); interpretation.domainPreparation = Domain(path, {}, directory.path());
    QVERIFY(!project.setModelDraft(interpretation, &error)); QVERIFY(error.contains("worker"));
}

void ProjectScenarioTransactionTests::ownerSubsetFiltersOnlyPreviouslyCheckedRootMappings()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error, terrainPath, reportA, reportB; ProjectMountLease terrain, first, second;
    QVERIFY(ManagedTerrain(directory.filePath("terrain-cache"), terrain, terrainPath, error));
    QVERIFY(ManagedTerrain(directory.filePath("report-a-cache"), first, reportA, error));
    QVERIFY(ManagedTerrain(directory.filePath("report-b-cache"), second, reportB, error));
    const auto rootA = first->rootDirectory(), rootB = second->rootDirectory(); Edit edit; QVERIFY(MakeEdit(terrainPath, edit));
    auto coastal = edit.scenario.configuration.value("coastal_data").toObject();
    const auto report = [&](const QString& id, const QString& path) { return QJsonObject{{"id", id}, {"report", QJsonObject{{"path", path}, {"sha256", Sha(TerrainBytes)}}}}; };
    coastal.insert("vertical_datum_transformations", QJsonArray{report("a", reportA), report("b", reportB)});
    edit.scenario.configuration.insert("coastal_data", coastal); Project project; QVERIFY2(Apply(project, edit, error), qPrintable(error));
    terrain.reset(); first.reset(); second.reset();
    auto invalid = *project.document().scenarioDraft(); auto invalidCoastal = invalid.configuration.value("coastal_data").toObject();
    invalidCoastal.insert("vertical_datum_transformations", QJsonArray{report("prefix-is-not-proof", reportA + "-different")}); invalid.configuration.insert("coastal_data", invalidCoastal);
    const auto before = project.document().encode(); QVERIFY(!project.applyScenarioValues(invalid, project.modelDraft(), &error)); QCOMPARE(project.document().encode(), before);
    auto subset = *project.document().scenarioDraft(); coastal.insert("vertical_datum_transformations", QJsonArray{report("b", reportB)}); subset.configuration.insert("coastal_data", coastal);
    QVERIFY2(project.applyScenarioValues(subset, project.modelDraft(), &error), qPrintable(error));
    QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(QFileInfo::exists(rootA)); // Undo still owns a.
    for (int index = 0; index < 33; ++index) {
        auto next = *project.document().scenarioDraft(); next.configuration.insert("metadata_counter", index);
        QVERIFY2(project.applyScenarioValues(next, project.modelDraft(), &error), qPrintable(error));
    }
    QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(!QFileInfo::exists(rootA)); QVERIFY(QFileInfo::exists(rootB));
    project.createNew(); QVERIFY(ProjectMountStore::waitForCleanup(10000)); QVERIFY(!QFileInfo::exists(rootB));
}

void ProjectScenarioTransactionTests::changedLocatorCaseOrUnicodeFoldCannotReuseProof()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path = directory.filePath("terrain.asc"); QVERIFY(Write(path, TerrainBytes)); Edit edit; QVERIFY(MakeEdit(path, edit)); QString error;
    const auto original = directory.filePath(QStringLiteral("Straße.json"));
    const auto withReport = [&](const QString& reportPath) {
        auto value = edit.scenario; auto coastal = value.configuration.value("coastal_data").toObject();
        coastal.insert("vertical_datum_transformations", QJsonArray{QJsonObject{{"id", "expected-offline-report"}, {"report", QJsonObject{{"path", reportPath}}}}});
        value.configuration.insert("coastal_data", coastal); return value;
    };
    // Ordinary missing external files remain EXPECTED editable metadata; they
    // are not admitted as numerical/report contents by this retention proof.
    edit.scenario = withReport(original); Project project; QVERIFY2(Apply(project, edit, error), qPrintable(error));
    const auto before = project.document().encode();
    for (const auto& file : {QStringLiteral("STRASSE.json"), QStringLiteral("straße.json")}) {
        const auto changed = withReport(directory.filePath(file));
        QVERIFY(!project.applyScenarioValues(changed, project.modelDraft(), &error)); QVERIFY(error.contains("worker", Qt::CaseInsensitive));
        QCOMPARE(project.document().encode(), before);
    }
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv); QCoreApplication::setOrganizationName("NskTshProjectScenarioTests");
    QCoreApplication::setApplicationName(QStringLiteral("ProjectScenario-") + QUuid::createUuid().toString(QUuid::Id128));
    QStandardPaths::setTestModeEnabled(true); QSettings::setDefaultFormat(QSettings::IniFormat);
    ProjectScenarioTransactionTests tests; const int result = QTest::qExec(&tests, argc, argv);
    ProjectMountStore::waitForCleanup(10000); return result;
}

#include "ProjectScenarioTransactionTests.moc"
