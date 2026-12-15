#include "model/Project.h"
#include "model/ProjectNode.h"
#include "model/GridDataset.h"
#include "model/ParameterSet.h"
#include "model/ResultDataset.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <limits>

namespace {

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

WorkspaceCameraState Camera(const QString& group, const double center)
{
    WorkspaceCameraState result;
    result.centerX = center;
    result.centerY = center + 1;
    result.zoom = center + 2;
    result.synchronized = !group.isEmpty();
    result.synchronizationGroup = group;
    return result;
}

QString SeriesPackage(const QString& root, const QString& runId, const double finalSeconds,
                      const QString& maximumType = {}, const bool includeCoastal = false)
{
    const QString path = QDir(root).filePath(runId);
    if (!QDir().mkpath(QDir(path).filePath(QStringLiteral("results")))) return {};
    const auto hash = [](const QByteArray& bytes) {
        return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    };
    const auto artifact = [&hash](const QString& id, const QString& relativePath,
                                   const QByteArray& bytes, const QString& dtype,
                                   const QJsonArray& shape) {
        return QJsonObject{{"id", id}, {"path", relativePath}, {"dtype", dtype},
            {"media_type", "text/plain; charset=utf-8"}, {"shape", shape},
            {"required", true}, {"sha256", hash(bytes)},
            {"size_bytes", static_cast<double>(bytes.size())}};
    };
    QStringList ids{QStringLiteral("eta0"), QStringLiteral("eta10"), QStringLiteral("u10")};
    QStringList types{QStringLiteral("water_surface_elevation"),
                      QStringLiteral("water_surface_elevation"), QStringLiteral("velocity_u")};
    QStringList units{QStringLiteral("m"), QStringLiteral("m"), QStringLiteral("m/s")};
    if (!maximumType.isEmpty()) {
        ids.append(QStringLiteral("coastal_eta_max"));
        types.append(maximumType);
        units.append(QStringLiteral("m"));
    }
    if (includeCoastal) {
        ids.append({QStringLiteral("coastal_bathymetry"),
                    QStringLiteral("coastal_water_depth"), QStringLiteral("coastal_wet_mask")});
        types.append({QStringLiteral("bathymetry_depth"),
                      QStringLiteral("water_depth"), QStringLiteral("wet_dry_mask")});
        units.append({QStringLiteral("m"), QStringLiteral("m"), QStringLiteral("1")});
    }
    QJsonArray artifacts;
    QByteArray index = QStringLiteral(
        "NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=%2\n")
        .arg(runId).arg(ids.size()).toUtf8();
    for (qsizetype field = 0; field < ids.size(); ++field) {
        const QString id = ids.at(field);
        const QString relativePath = QStringLiteral("results/%1.txt").arg(id);
        const QByteArray matrix = types.at(field) == QStringLiteral("wet_dry_mask")
            ? QByteArray("0 1\n1 0\n")
            : (field == 0 ? QByteArray("1 2\n3 4\n") : QByteArray("5 6\n7 8\n"));
        if (!Write(QDir(path).filePath(relativePath), matrix)) return {};
        artifacts.append(artifact(id, relativePath, matrix,
            QStringLiteral("float64-text-matrix"), QJsonArray{2, 2}));
        const QString prefix = QStringLiteral("dataset.%1.").arg(field);
        const auto append = [&](const QString& key, const QString& value) {
            index += (prefix + key + QLatin1Char('=') + value + QLatin1Char('\n')).toUtf8();
        };
        append("id", id);
        append("artifact_id", id);
        append("dataset_type", types.at(field));
        append("timestep", field == 0 ? "0" : "10");
        append("time_seconds", QString::number(field == 0 ? 0.0 : finalSeconds));
        append("rows", "2");
        append("columns", "2");
        append("orientation", "x_rows_y_columns");
        append("dtype", "float64");
        append("units", units.at(field));
        append("horizontal_crs", "local_cartesian_unspecified");
        append("vertical_datum", "simulation_input_unspecified");
        append("sha256", hash(matrix));
    }
    artifacts.append(artifact("result_index", "results/index.v1", index,
        "result-index-v1", QJsonArray{static_cast<int>(ids.size())}));
    const QJsonObject manifest{
        {"schema_version", 1}, {"run_id", runId}, {"artifacts", artifacts},
        {"build", QJsonObject{}}, {"runtime", QJsonObject{}}, {"effective_config", QJsonObject{}},
        {"started_at_utc", "2026-09-22T00:00:00Z"}, {"finished_at_utc", "2026-09-22T00:00:01Z"},
        {"terminal_outcome", QJsonObject{{"code", "completed"}, {"status", "completed"},
            {"exit_code", 0}, {"message", "workspace synchronization fixture"},
            {"details", QJsonArray{}}}}};
    if (!Write(QDir(path).filePath(QStringLiteral("results/index.v1")), index) ||
        !Write(QDir(path).filePath(QStringLiteral("run_manifest.json")),
               QJsonDocument(manifest).toJson(QJsonDocument::Compact))) return {};
    return path;
}

QString RasterLayer(const Project& project, const QString& package, const QString& datasetId)
{
    for (const auto& layer : project.layers()) {
        if (layer.sourcePath == package && layer.datasetId == datasetId) return layer.id;
    }
    return {};
}

} // namespace

class WorkspaceEditingTests final : public QObject
{
    Q_OBJECT

private slots:
    void validatedProjectWrappersPersistAndRejectBadEdits();
    void removingGaugeLayerAndUndoRestoreItsPayload();
    void historyIsBoundedAndNewEditDropsRedo();
    void movingTheMapIsOneUndoStepAndKeepsEdits();
    void parameterUndoKeepsLiveModelAndGridIdentities();
    void inputPathsAreHistoryBoundariesAndMapWindowsAreUndoable();
    void cameraSynchronizationPreservesWindowLayoutsAndOtherGroups();
    void deferredBathymetryOpenKeepsTheDocumentClean();
    void timeAndLegendSynchronizationPreserveFieldUnitsAndAvoidFeedback();
    void groupedLegendSourceEditIsOneUndoRedoOperation();
    void groupedTimeSourceEditIsOneUndoRedoOperation();
    void metadataChoosesPrimaryAndLabelsCoastalAndTemporalLayers();
    void buildingGeometryEditsSignalUndoAndPersistWithoutStripping();
    void typedFoldersRoundTripAndEditInSingleUndoSteps();
    void modelFoldersUseTheWorkspaceHistoryAndStorage();
    void aFolderOnlyShowsOneHybridOverlayPerMap();
    void modelsCopySwitchAndUseUndo();
    void multipleModelsRoundTrip_data();
    void multipleModelsRoundTrip();
    void modelCountIsBounded();
};

void WorkspaceEditingTests::typedFoldersRoundTripAndEditInSingleUndoSteps()
{
    QTemporaryDir root;
    Project project;
    const QList<WorkspaceAnnotation> notes{{QStringLiteral("label-1"), QStringLiteral("Harbor"), 2, 3}};
    QVERIFY(project.setAnnotations(notes));
    const auto labels = ProjectNode::TypeRootId(ProjectObjectType::Labels);
    const auto gauges = ProjectNode::TypeRootId(ProjectObjectType::Gauges);
    const auto snapshot = [&] { return project.document().encode(); };
    const auto verifyOneUndo = [&project, &snapshot](const QByteArray& before) {
        const auto after = snapshot();
        QVERIFY(after != before);
        QVERIFY(project.undo());
        QCOMPARE(snapshot(), before);
        QVERIFY(project.redo());
        QCOMPARE(snapshot(), after);
    };

    auto before = snapshot();
    const QString first = project.createObjectFolder(labels, QStringLiteral("Survey"));
    QVERIFY(!first.isEmpty());
    verifyOneUndo(before);
    before = snapshot();
    const QString nested = project.createObjectFolder(first, QStringLiteral("South"));
    QVERIFY(!nested.isEmpty());
    verifyOneUndo(before);
    before = snapshot();
    QVERIFY(project.renameObjectFolder(nested, QStringLiteral("South shore")));
    verifyOneUndo(before);
    before = snapshot();
    QVERIFY(project.moveObjects({QStringLiteral("annotations")}, first));
    verifyOneUndo(before);
    before = snapshot();
    QVERIFY(project.moveObjects({QStringLiteral("annotations")}, nested));
    verifyOneUndo(before);
    before = snapshot();
    QVERIFY(!project.moveObjects({QStringLiteral("annotations")}, gauges));
    QCOMPARE(snapshot(), before);
    QVERIFY(project.moveObjects({QStringLiteral("annotations")}, labels));
    verifyOneUndo(before);
    QVERIFY(project.document().layer(QStringLiteral("annotations"))->parentId.isEmpty());
    QVERIFY(project.moveObjects({QStringLiteral("annotations")}, nested));

    before = snapshot();
    QVERIFY(project.deleteObjectFolder(nested));
    QVERIFY(!project.document().layer(nested));
    QCOMPARE(project.document().layer(QStringLiteral("annotations"))->parentId, first);
    QCOMPARE(project.document().annotations(), notes);
    verifyOneUndo(before);
    QVERIFY(project.undo());
    QCOMPARE(project.document().layer(QStringLiteral("annotations"))->parentId, nested);

    // Schema 7 uses ordinary group layers and keeps the view-state invariant.
    const auto path = root.filePath(QStringLiteral("folders.tsunamiproj"));
    QString error;
    QVERIFY2(project.saveProject(path, &error), qPrintable(error));
    QCOMPARE(QJsonDocument::fromJson(snapshot()).object().value(QStringLiteral("schema_version")).toInt(), WorkspaceDocument::CurrentSchemaVersion);
    QVERIFY(!snapshot().contains("@objects/"));
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QVERIFY(reopened.document().layer(first)->isObjectFolder());
    QCOMPARE(reopened.document().layer(nested)->parentId, first);
    QCOMPARE(reopened.document().layer(nested)->name, QStringLiteral("South shore"));
    QCOMPARE(reopened.document().layer(QStringLiteral("annotations"))->parentId, nested);
    const auto* view = reopened.view(reopened.views().front().id);
    for (const auto& state : view->layers)
        if (state.layerId == first || state.layerId == nested) QVERIFY(!state.visible);
}

void WorkspaceEditingTests::modelFoldersUseTheWorkspaceHistoryAndStorage()
{
    QTemporaryDir root;
    Project project;
    const QByteArray before = project.document().encode();
    const QString folder = project.createObjectFolder(ProjectNode::ModelFolderId, QStringLiteral("Review"));
    QVERIFY(!folder.isEmpty());
    QVERIFY(project.undo());
    QCOMPARE(project.document().encode(), before);
    QVERIFY(project.redo());

    const QString nested = project.createObjectFolder(folder, QStringLiteral("Drafts"));
    QVERIFY(!nested.isEmpty());
    const QString path = root.filePath(QStringLiteral("model-folders.tsunamiproj"));
    QString error;
    QVERIFY2(project.saveProject(path, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error, true), qPrintable(error));
    const auto nodes = ProjectNode::Collect(reopened, reopened.views().front().id);
    const auto parentOf = [&nodes](const QString& id) {
        const auto node = std::find_if(nodes.cbegin(), nodes.cend(), [&id](const ProjectNode& entry) {
            return entry.id == id;
        });
        return node == nodes.cend() ? QString{} : node->parentId;
    };
    QCOMPARE(parentOf(folder), ProjectNode::ModelFolderId);
    QCOMPARE(parentOf(nested), folder);
    QCOMPARE(parentOf(reopened.currentModelId()), ProjectNode::ModelFolderId);
    QCOMPARE(parentOf(ProjectNode::ModelObjectId(reopened.currentModelId(), ProjectNode::ScenarioId)), reopened.currentModelId());
}

void WorkspaceEditingTests::modelsCopySwitchAndUseUndo()
{
    Project project;
    const auto first = project.currentModelId();
    QVERIFY(!project.removeModel(first));
    auto draft = project.modelDraft();
    draft.rfProfile.applicationBasis = QStringLiteral("Reference site");
    QVERIFY(project.setModelDraft(draft));
    QVERIFY(project.setGauges({{QStringLiteral("first"), 1, 2}}));
    auto baseline = project.document().encode();
    const auto fresh = project.addModel();
    QVERIFY(!fresh.isEmpty());
    QCOMPARE(project.models().size(), 2);
    QCOMPARE(project.document().model(fresh)->name, QStringLiteral("Model 2"));
    QVERIFY(project.undo());
    QCOMPARE(project.document().encode(), baseline);
    QVERIFY(project.redo());
    QVERIFY(project.document().model(fresh));

    QSignalSpy switches(&project, &Project::currentModelChanged);
    QSignalSpy history(&project, &Project::historyChanged);
    QVERIFY(project.setCurrentModel(fresh));
    QCOMPARE(switches.count(), 1);
    QCOMPARE(history.count(), 0);
    QVERIFY(project.modelDraft().rfProfile.applicationBasis.isEmpty());
    QVERIFY(project.document().gauges().isEmpty());
    QVERIFY(project.setCurrentModel(first));
    QCOMPARE(project.modelDraft().fingerprint(), draft.fingerprint());

    const auto copy = project.copyModel(first);
    QVERIFY(!copy.isEmpty());
    QCOMPARE(project.document().model(copy)->name, QStringLiteral("Model 1 (copy)"));
    QVERIFY(project.undo());
    QVERIFY(!project.document().model(copy));
    QVERIFY(project.redo());
    QVERIFY(project.setCurrentModel(copy));
    QCOMPARE(project.document().gauges(), project.document().model(first)->gauges);
    QCOMPARE(project.modelDraft().fingerprint(), draft.fingerprint());
    draft.rfProfile.applicationBasis = QStringLiteral("Alternative site");
    QVERIFY(project.setModelDraft(draft));
    QVERIFY(project.document().model(first)->draft.fingerprint() != draft.fingerprint());

    QVERIFY(!project.renameModel(copy, QStringLiteral("Model 2")));
    QVERIFY(project.renameModel(copy, QStringLiteral("Alternative")));
    QVERIFY(project.undo());
    QCOMPARE(project.document().model(copy)->name, QStringLiteral("Model 1 (copy)"));
    QVERIFY(project.redo());
    const auto folder = project.createObjectFolder(ProjectNode::ModelFolderId, QStringLiteral("Alternatives"));
    QVERIFY(project.moveObjects({copy}, folder));
    QCOMPARE(project.document().model(copy)->parentId, folder);
    QVERIFY(project.undo());
    QVERIFY(project.document().model(copy)->parentId.isEmpty());
    QVERIFY(project.redo());
    QVERIFY(project.deleteObjectFolder(folder));
    QVERIFY(project.document().model(copy)->parentId.isEmpty());
    QVERIFY(project.undo());
    QCOMPARE(project.document().model(copy)->parentId, folder);
    QVERIFY(project.removeModel(copy));
    QVERIFY(!project.document().model(copy));
    QCOMPARE(project.currentModelId(), first);
    QVERIFY(project.undo());
    QVERIFY(project.document().model(copy));
    QVERIFY(project.redo());
    QVERIFY(!project.document().model(copy));
}

void WorkspaceEditingTests::multipleModelsRoundTrip_data()
{
    QTest::addColumn<bool>("archive");
    QTest::newRow("JSON") << false;
    QTest::newRow("HDF5") << true;
}

void WorkspaceEditingTests::multipleModelsRoundTrip()
{
    QFETCH(bool, archive);
    QTemporaryDir root;
    Project project;
    const auto first = project.currentModelId();
    auto firstDraft = project.modelDraft();
    firstDraft.rfProfile.applicationBasis = QStringLiteral("First model");
    const auto source = root.filePath(QStringLiteral("inactive.asc"));
    QVERIFY(Write(source, "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-1 -2\n-3 -4\n"));
    project.setBathymetryPath(source);
    QVERIFY(project.setModelDraft(firstDraft));
    QVERIFY(project.setGauges({{QStringLiteral("first"), 1, 2}}));
    const auto folder = project.createObjectFolder(ProjectNode::ModelFolderId, QStringLiteral("Alternatives"));
    const auto second = project.addModel(folder);
    QVERIFY(project.setCurrentModel(second));
    const auto alternate = root.filePath(QStringLiteral("active.asc"));
    QVERIFY(Write(alternate, "ncols 2\nnrows 2\nxllcorner 1\nyllcorner 1\ncellsize 1\nNODATA_value -9999\n-4 -3\n-2 -1\n"));
    project.setBathymetryPath(alternate);
    auto secondDraft = project.modelDraft();
    secondDraft.rfProfile.applicationBasis = QStringLiteral("Second model");
    QVERIFY(project.setModelDraft(secondDraft));
    auto profile = project.runProfile();
    profile.gaugeSampleIntervalSteps = 17;
    QVERIFY(project.setRunProfile(profile));
    const auto path = root.filePath(QStringLiteral("two-models.tsunamiproj"));
    QString error;
    QVERIFY2(project.saveProject(path, archive ? ProjectStorageMode::Hdf5EmbeddedInputs : ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    QVERIFY(!project.isDirty());
    QVERIFY(project.setCurrentModel(first));
    QVERIFY(!project.isDirty());

    Project opened;
    QVERIFY2(opened.loadProject(path, &error, true), qPrintable(error));
    QCOMPARE(opened.models().size(), 2);
    QCOMPARE(opened.currentModelId(), second);
    QCOMPARE(opened.document().model(second)->parentId, folder);
    QCOMPARE(opened.modelDraft().fingerprint(), secondDraft.fingerprint());
    QCOMPARE(opened.runProfile().gaugeSampleIntervalSteps, quint64(17));
    QVERIFY(opened.setCurrentModel(first));
    QCOMPARE(opened.modelDraft().fingerprint(), firstDraft.fingerprint());
    QCOMPARE(opened.document().gauges().size(), 1);
    QVERIFY(QFileInfo::exists(opened.bathymetryPath()));
    if (archive) QVERIFY(!ProjectStorage::sameFilePath(opened.bathymetryPath(), source));
    else QVERIFY(ProjectStorage::sameFilePath(opened.bathymetryPath(), source));
}

void WorkspaceEditingTests::modelCountIsBounded()
{
    WorkspaceDocument document;
    auto values = document.models();
    for (qsizetype i = 1; i < WorkspaceDocument::MaximumModels; ++i) {
        WorkspaceModel value;
        value.id = QStringLiteral("model-%1").arg(i);
        value.name = QStringLiteral("Model %1").arg(i + 1);
        values.append(value);
    }
    QVERIFY(document.replaceModels(values));
    const auto accepted = document.encode();
    values.append(values.front());
    QVERIFY(!document.replaceModels(values));
    QCOMPARE(document.encode(), accepted);
}

void WorkspaceEditingTests::aFolderOnlyShowsOneHybridOverlayPerMap()
{
    Project project;
    QTemporaryDir root;
    const QString folder = project.createObjectFolder(ProjectNode::TypeRootId(ProjectObjectType::Hybrid), QStringLiteral("Overlays"));
    QVERIFY(!folder.isEmpty());
    const auto first = root.filePath(QStringLiteral("first.json"));
    const auto second = root.filePath(QStringLiteral("second.json"));
    QVERIFY(Write(first, "{}") && Write(second, "{}"));
    const auto a = project.addMapOverlayLayers(first, QStringLiteral("First"));
    const auto b = project.addMapOverlayLayers(second, QStringLiteral("Second"));
    QVERIFY(!a.isEmpty() && !b.isEmpty());
    QVERIFY(project.moveObjects({a, b}, folder));
    const QString viewId = project.views().front().id;
    const auto shownSources = [&] {
        QSet<QString> shown;
        for (const auto& state : project.view(viewId)->layers) {
            const auto* layer = project.document().layer(state.layerId);
            if (state.visible && layer && MapOverlayRole::IsHybrid(layer->datasetId)) shown.insert(layer->sourcePath);
        }
        return shown;
    };
    QCOMPARE(shownSources().size(), 1);
    QVERIFY(project.showObjectsInView(viewId, {folder}, false));
    QVERIFY(shownSources().isEmpty());
    QVERIFY(project.showObjectsInView(viewId, {folder}, true));
    QCOMPARE(shownSources().size(), 1);
    QVERIFY(project.undo());
    QVERIFY(shownSources().isEmpty());
}

void WorkspaceEditingTests::buildingGeometryEditsSignalUndoAndPersistWithoutStripping()
{
    QTemporaryDir root;
    Project project;
    BuildingModel building;
    building.id = "coastal-building"; building.name = "Stable building";
    building.horizontalCrs = "LOCAL_METRES"; building.verticalDatum = "MSL";
    building.footprint = {{0, 0}, {3, 0}, {3, 2}, {0, 2}};
    ModelDraft draft = project.modelDraft();
    draft.buildings = {building};
    draft.rfProfile.applicationBasis = "Site-specific draft, no compliance result.";
    QString error;
    QVERIFY2(project.setModelDraft(draft, &error), qPrintable(error));
    QSignalSpy changes(&project, &Project::modelDraftChanged);
    auto edited = draft;
    edited.buildings[0].footprint[1] = QPointF(4, 0);
    edited.buildings[0].footprint[2] = QPointF(4, 2);
    edited.buildings[0].height = 15;
    QVERIFY2(project.setModelDraft(edited, &error), qPrintable(error));
    QCOMPARE(changes.count(), 1);
    QVERIFY(project.undo());
    QCOMPARE(project.modelDraft().toJson(), draft.toJson());
    QVERIFY(project.redo());
    QCOMPARE(project.modelDraft().toJson(), edited.toJson());
    QCOMPARE(changes.count(), 3);
    const auto path = root.filePath("geometry-edits.tsunamiproj");
    QVERIFY2(project.saveProject(path, ProjectStorageMode::ExternalLinks, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QCOMPARE(reopened.modelDraft().buildings.size(), 1);
    QCOMPARE(reopened.modelDraft().buildings.first().toJson(), edited.buildings.first().toJson());
    QCOMPARE(reopened.modelDraft().rfProfile.toJson(), edited.rfProfile.toJson());
}

void WorkspaceEditingTests::validatedProjectWrappersPersistAndRejectBadEdits()
{
    QTemporaryDir directory;
    Project project;
    RunProfile profile = project.runProfile();
    profile.maxCfl = 0.75;
    profile.snapshotIntervalSteps = 7;
    QVERIFY(project.setRunProfile(profile));
    const QList<GaugeDefinition> gauges{{QStringLiteral("harbor"), 10, 20}};
    const QList<WorkspaceAnnotation> notes{{QStringLiteral("note-1"), QStringLiteral("Harbor"), 2, 3}};
    const QList<QPointF> polyline{{0, 0}, {2, 1}, {2, 3}};
    QVERIFY(project.setGauges(gauges));
    QVERIFY(project.setAnnotations(notes));
    QVERIFY(project.setProfilePolyline(QStringLiteral("view-1"), polyline));
    const QByteArray before = project.document().encode();
    QString error;
    RunProfile invalid = profile;
    invalid.maxCfl = std::numeric_limits<double>::quiet_NaN();
    QVERIFY(!project.setRunProfile(invalid, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!project.setGauges({{QStringLiteral("same"), 1, 2},
                               {QStringLiteral("same"), 3, 4}}, &error));
    QVERIFY(!project.setProfilePolyline(QStringLiteral("missing-view"), polyline, &error));
    QCOMPARE(project.document().encode(), before);
    const QString path = QDir(directory.path()).filePath(QStringLiteral("editing.tsunamiproj"));
    QVERIFY2(project.saveProject(path, &error), qPrintable(error));
    Project reopened;
    QVERIFY2(reopened.loadProject(path, &error), qPrintable(error));
    QCOMPARE(reopened.runProfile().toJson(), profile.toJson());
    QVERIFY(reopened.gauges() == gauges);
    QVERIFY(reopened.annotations() == notes);
    QCOMPARE(reopened.view(QStringLiteral("view-1"))->profilePolyline, polyline);
    QVERIFY(!reopened.canUndo());
}

void WorkspaceEditingTests::removingGaugeLayerAndUndoRestoreItsPayload()
{
    Project project;
    const QList<GaugeDefinition> points{{QStringLiteral("station"), 1, 2}};
    QVERIFY(project.setGauges(points));
    QString layerId;
    for (const auto& layer : project.layers()) {
        if (layer.kind == WorkspaceLayerKind::VectorGauges) layerId = layer.id;
    }
    QVERIFY(!layerId.isEmpty());
    QVERIFY(project.removeLayer(layerId));
    QVERIFY(project.gauges().isEmpty());
    QVERIFY(project.undo());
    QVERIFY(project.gauges() == points);
    QVERIFY(project.document().layer(layerId));
    QVERIFY(project.redo());
    QVERIFY(project.gauges().isEmpty());
    QVERIFY(!project.document().layer(layerId));
}

void WorkspaceEditingTests::movingTheMapIsOneUndoStepAndKeepsEdits()
{
    Project project;
    const QString view = project.views().front().id;
    const double startX = project.view(view)->camera.centerX;
    project.setName(QStringLiteral("Edited"));
    const auto revision = project.authoringRevision();
    // Dragging the map: many small camera moves, more than the history holds.
    for (int step = 1; step <= 40; ++step) QVERIFY(project.setViewCamera(view, Camera({}, step)));
    QCOMPARE(project.view(view)->camera.centerX, 40.0);
    // Navigation is saved but is no authoring: a terrain load or a scenario
    // worker in flight keeps its revision (owner 15.12: a load was dropped).
    QCOMPARE(project.authoringRevision(), revision);
    QVERIFY(project.isDirty());
    // One Undo takes the whole drag back; the edit before it is still there.
    QVERIFY(project.undo());
    QCOMPARE(project.view(view)->camera.centerX, startX);
    QCOMPARE(project.name(), QStringLiteral("Edited"));
    QVERIFY(project.undo());
    QVERIFY(project.name() != QStringLiteral("Edited"));
    // A drag after an edit is its own step again.
    QVERIFY(project.redo());
    QVERIFY(project.redo());
    QCOMPARE(project.view(view)->camera.centerX, 40.0);
    project.setName(QStringLiteral("Edited again"));
    QVERIFY(project.setViewCamera(view, Camera({}, 50)));
    QVERIFY(project.setViewCamera(view, Camera({}, 51)));
    QVERIFY(project.undo());
    QCOMPARE(project.view(view)->camera.centerX, 40.0);
    QCOMPARE(project.name(), QStringLiteral("Edited again"));
}

void WorkspaceEditingTests::historyIsBoundedAndNewEditDropsRedo()
{
    Project project;
    QSignalSpy changed(&project, &Project::historyChanged);
    for (int index = 0; index < 40; ++index)
        project.setName(QStringLiteral("Edit %1").arg(index));
    int count = 0;
    while (project.undo()) ++count;
    QCOMPARE(count, 32);
    QCOMPARE(project.name(), QStringLiteral("Edit 7"));
    QVERIFY(project.canRedo());
    QVERIFY(!project.upsertLayer({}));
    QVERIFY(project.canRedo());
    project.setName(QStringLiteral("Branched history"));
    QVERIFY(!project.canRedo());
    QVERIFY(project.canUndo());
    QVERIFY(!changed.isEmpty());
    QVERIFY(project.undo());
    QCOMPARE(project.name(), QStringLiteral("Edit 7"));
}

void WorkspaceEditingTests::parameterUndoKeepsLiveModelAndGridIdentities()
{
    Project project;
    auto* parameters = project.parameterSet();
    auto* grid = project.gridDataset();
    GridDataset::ParsedGrid data;
    data.rows = 2;
    data.cols = 2;
    data.data = {{1, 2}, {3, 4}};
    grid->applyParsedData(std::move(data));
    const double originalDeltaT = parameters->deltaT();
    parameters->setDeltaT(0.123);
    SourceParams source;
    source.name = QStringLiteral("source");
    source.radius1 = 1;
    source.radius2 = 2;
    parameters->addSource(source);
    QVERIFY(project.undo());
    QVERIFY(parameters->sources().empty());
    QCOMPARE(parameters->deltaT(), 0.123);
    QVERIFY(project.undo());
    QCOMPARE(parameters->deltaT(), originalDeltaT);
    QCOMPARE(project.parameterSet(), parameters);
    QCOMPARE(project.gridDataset(), grid);
    QCOMPARE(grid->value(1, 1), 4.0);
    QVERIFY(project.redo());
    QCOMPARE(parameters->deltaT(), 0.123);
    QVERIFY(project.redo());
    QCOMPARE(parameters->sources().size(), std::size_t{1});
}

void WorkspaceEditingTests::inputPathsAreHistoryBoundariesAndMapWindowsAreUndoable()
{
    Project project;
    project.setName(QStringLiteral("Before input repair"));
    QVERIFY(project.canUndo());
    project.setBathymetryPath(QStringLiteral("replacement.z"));
    QVERIFY(!project.canUndo());
    project.setName(QStringLiteral("After input repair"));
    QVERIFY(project.undo());
    QCOMPARE(project.bathymetryPath(), QStringLiteral("replacement.z"));
    // A map window (view) is an ordinary edit: undoable, and earlier edits stay undoable.
    project.setName(QStringLiteral("Before the map"));
    const QString newView = project.addView({}, QStringLiteral("Comparison"));
    QVERIFY(!newView.isEmpty());
    QVERIFY(project.undo());
    QVERIFY(!project.view(newView));
    QCOMPARE(project.name(), QStringLiteral("Before the map"));
    QVERIFY(project.redo());
    QVERIFY(project.view(newView));
    project.setName(QStringLiteral("Later edit"));
    QVERIFY(project.removeView(newView));
    QVERIFY(!project.view(newView));
    QVERIFY(project.undo());
    QVERIFY(project.view(newView));
    QCOMPARE(project.name(), QStringLiteral("Later edit"));
    QVERIFY(project.undo());
    QCOMPARE(project.name(), QStringLiteral("Before the map"));
    project.setName(QStringLiteral("Reset"));
    project.createNew();
    QVERIFY(!project.canUndo() && !project.canRedo());
    QVERIFY(!project.isDirty());
}

void WorkspaceEditingTests::cameraSynchronizationPreservesWindowLayoutsAndOtherGroups()
{
    Project project;
    const QString first = QStringLiteral("view-1");
    const QString second = project.addView();
    const QString third = project.addView();
    QVERIFY(project.setViewLayout(first, "first-geometry", "first-state", Camera("comparison", 1)));
    QVERIFY(project.setViewLayout(second, "second-geometry", "second-state", Camera("comparison", 2)));
    QVERIFY(project.setViewLayout(third, "third-geometry", "third-state", Camera("other", 3)));
    QVERIFY(project.setViewCamera(first, Camera("comparison", 10)));
    QCOMPARE(project.view(second)->camera.centerX, 10.0);
    QCOMPARE(project.view(second)->camera.centerY, 11.0);
    QCOMPARE(project.view(second)->camera.zoom, 12.0);
    QCOMPARE(project.view(second)->geometry, QByteArray("second-geometry"));
    QCOMPARE(project.view(second)->windowState, QByteArray("second-state"));
    QCOMPARE(project.view(third)->camera.centerX, 3.0);
    QVERIFY(project.undo());
    QCOMPARE(project.view(first)->camera.centerX, 1.0);
    QCOMPARE(project.view(second)->camera.centerX, 2.0);
    QVERIFY(project.redo());
    QCOMPARE(project.view(second)->camera.centerX, 10.0);
    const QByteArray before = project.document().encode();
    auto invalid = Camera("comparison", 10);
    invalid.zoom = 0;
    QVERIFY(!project.setViewCamera(first, invalid));
    QCOMPARE(project.document().encode(), before);
}

void WorkspaceEditingTests::deferredBathymetryOpenKeepsTheDocumentClean()
{
    QTemporaryDir directory;
    const QDir root(directory.path());
    WorkspaceDocument document;
    document.execution().bathymetryFile = QStringLiteral("grid.z");
    RunProfile profile = document.runProfile();
    profile.inputMode = RunInputMode::CanonicalConfig;
    profile.canonicalConfigPath = QStringLiteral("inputs/run.json");
    profile.toolchain.configExecutable = QStringLiteral("tools/config.exe");
    profile.toolchain.runnerExecutable = QStringLiteral("tools/runner.exe");
    profile.toolchain.backendExecutable = QStringLiteral("tools/backend.exe");
    QVERIFY(document.setRunProfile(profile));
    const QString path = root.filePath(QStringLiteral("deferred.tsunamiproj"));
    QVERIFY(Write(path, document.encode()));
    QVERIFY(Write(root.filePath(QStringLiteral("grid.z")), "1 2\n3 4\n"));
    Project project;
    QString error;
    QVERIFY2(project.loadProject(path, &error, true), qPrintable(error));
    QVERIFY(!project.gridDataset()->isLoaded());
    QVERIFY(!project.loadWarnings().isEmpty());
    QVERIFY(!project.isDirty());
    QCOMPARE(project.runProfile().canonicalConfigPath, root.filePath(QStringLiteral("inputs/run.json")));
    QCOMPARE(project.runProfile().toolchain.runnerExecutable, root.filePath(QStringLiteral("tools/runner.exe")));
    QVERIFY2(project.gridDataset()->loadZ(project.bathymetryPath(), &error), qPrintable(error));
    project.setBathymetryPath(project.bathymetryPath());
    QVERIFY(project.loadWarnings().isEmpty());
    QVERIFY(!project.isDirty());
}

void WorkspaceEditingTests::timeAndLegendSynchronizationPreserveFieldUnitsAndAvoidFeedback()
{
    QTemporaryDir directory;
    const QString sourcePackage = SeriesPackage(directory.path(), QStringLiteral("source-time"), 10.0);
    const QString targetPackage = SeriesPackage(directory.path(), QStringLiteral("target-time"), 12.0);
    QVERIFY(!sourcePackage.isEmpty() && !targetPackage.isEmpty());
    Project project;
    QVERIFY(!project.addResultPackageLayers({}, sourcePackage).isEmpty());
    QVERIFY(!project.addResultPackageLayers({}, targetPackage).isEmpty());
    const QString first = QStringLiteral("view-1");
    const QString second = project.addView();
    const QString third = project.addView();
    const QString sourceLayer = RasterLayer(project, sourcePackage, QStringLiteral("eta0"));
    const QString targetLayer = RasterLayer(project, targetPackage, QStringLiteral("eta0"));
    const QString velocityLayer = RasterLayer(project, targetPackage, QStringLiteral("u10"));
    QVERIFY(!sourceLayer.isEmpty() && !targetLayer.isEmpty() && !velocityLayer.isEmpty());
    QVERIFY(project.setResultSelection(first, {sourceLayer, QStringLiteral("eta10")}));
    QVERIFY(project.setResultSelection(second, {targetLayer, QStringLiteral("eta0")}));
    QVERIFY(project.setResultSelection(third, {velocityLayer, QStringLiteral("u10")}));
    for (const auto& id : {first, second, third})
        QVERIFY(project.setViewLayout(id, {}, {}, Camera(QStringLiteral("compare"), 1)));
    // Simulate each view forwarding its changed signal back to synchronization.
    connect(&project, &Project::viewChanged, &project, [&project](const QString& viewId) {
        project.synchronizeResultTime(viewId);
        project.synchronizeLegend(viewId);
    });
    QVERIFY(project.synchronizeResultTime(first));
    QCOMPARE(project.view(first)->resultSelection.datasetId, QStringLiteral("eta10"));
    QCOMPARE(project.view(second)->resultSelection.datasetId, QStringLiteral("eta10"));
    QCOMPARE(project.view(third)->resultSelection.datasetId, QStringLiteral("u10"));
    const auto sourceView = *project.view(first);
    auto sourceState = std::find_if(sourceView.layers.cbegin(), sourceView.layers.cend(),
        [&sourceLayer](const auto& state) { return state.layerId == sourceLayer; });
    QVERIFY(sourceState != sourceView.layers.cend());
    auto changed = *sourceState;
    changed.palette = QStringLiteral("diverging");
    changed.rangeMinimum = -2;
    changed.rangeMaximum = 2;
    QVERIFY(project.setLayerState(first, changed));
    const auto stateFor = [&project](const QString& viewId, const QString& layerId) {
        for (const auto& state : project.view(viewId)->layers) {
            if (state.layerId == layerId) return state;
        }
        return WorkspaceLayerState{};
    };
    QCOMPARE(stateFor(second, targetLayer).palette, QStringLiteral("diverging"));
    QCOMPARE(stateFor(second, targetLayer).rangeMaximum.value_or(0), 2.0);
    QVERIFY(!stateFor(third, velocityLayer).rangeMaximum.has_value());
    // Equal units are required: a height range must never become an m/s range.
    QCOMPARE(project.cachedResultDatasetForPath(targetPackage)
        ->datasetMetadata(QStringLiteral("u10"))->units, QStringLiteral("m/s"));
}

void WorkspaceEditingTests::groupedLegendSourceEditIsOneUndoRedoOperation()
{
    QTemporaryDir directory;
    const QString package = SeriesPackage(directory.path(), QStringLiteral("legend-history"), 10);
    QVERIFY(!package.isEmpty());
    Project project;
    QVERIFY(!project.addResultPackageLayers({}, package).isEmpty());
    const QString first = QStringLiteral("view-1");
    const QString second = project.addView();
    const QString layerId = RasterLayer(project, package, QStringLiteral("eta0"));
    for (const auto& id : {first, second})
        QVERIFY(project.setResultSelection(id, {layerId, QStringLiteral("eta0")}));
    const auto stateFor = [&project, &layerId](const QString& viewId) {
        for (const auto& state : project.view(viewId)->layers) {
            if (state.layerId == layerId) return state;
        }
        return WorkspaceLayerState{};
    };
    auto distinctTarget = stateFor(second);
    distinctTarget.palette = QStringLiteral("hot");
    QVERIFY(project.setLayerState(second, distinctTarget));
    for (const auto& id : {first, second})
        QVERIFY(project.setViewLayout(id, {}, {}, Camera(QStringLiteral("history"), 1)));
    const QByteArray before = project.document().encode();
    // Even an external listener requesting synchronization during notifications
    // must not turn a restore into a fresh edit that clears the redo branch.
    connect(&project, &Project::viewChanged, &project, [&project](const QString& id) {
        project.synchronizeResultTime(id);
        project.synchronizeLegend(id);
    });
    QSignalSpy history(&project, &Project::historyChanged);
    auto changed = stateFor(first);
    changed.palette = QStringLiteral("diverging");
    changed.rangeMinimum = -3;
    changed.rangeMaximum = 3;
    QVERIFY(project.setLayerState(first, changed));
    QCOMPARE(history.size(), qsizetype{1});
    QCOMPARE(stateFor(second).palette, changed.palette);
    QCOMPARE(stateFor(second).rangeMaximum.value_or(0), 3.0);
    const QByteArray after = project.document().encode();
    QVERIFY(project.undo());
    QCOMPARE(history.size(), qsizetype{2});
    QCOMPARE(project.document().encode(), before);
    QCOMPARE(stateFor(second).palette, QStringLiteral("hot"));
    QVERIFY(project.canRedo());
    QVERIFY(project.redo());
    QCOMPARE(history.size(), qsizetype{3});
    QCOMPARE(project.document().encode(), after);
}

void WorkspaceEditingTests::groupedTimeSourceEditIsOneUndoRedoOperation()
{
    QTemporaryDir directory;
    const QString sourcePackage = SeriesPackage(directory.path(), QStringLiteral("time-history-a"), 10);
    const QString targetPackage = SeriesPackage(directory.path(), QStringLiteral("time-history-b"), 12);
    QVERIFY(!sourcePackage.isEmpty() && !targetPackage.isEmpty());
    Project project;
    QVERIFY(!project.addResultPackageLayers({}, sourcePackage).isEmpty());
    QVERIFY(!project.addResultPackageLayers({}, targetPackage).isEmpty());
    const QString first = QStringLiteral("view-1");
    const QString second = project.addView();
    const QString firstLayer = RasterLayer(project, sourcePackage, QStringLiteral("eta0"));
    const QString secondLayer = RasterLayer(project, targetPackage, QStringLiteral("eta0"));
    QVERIFY(project.setResultSelection(first, {firstLayer, QStringLiteral("eta0")}));
    QVERIFY(project.setResultSelection(second, {secondLayer, QStringLiteral("eta0")}));
    for (const auto& id : {first, second})
        QVERIFY(project.setViewLayout(id, {}, {}, Camera(QStringLiteral("history"), 1)));
    const QByteArray before = project.document().encode();
    connect(&project, &Project::viewChanged, &project, [&project](const QString& id) {
        project.synchronizeResultTime(id);
        project.synchronizeLegend(id);
    });
    QSignalSpy history(&project, &Project::historyChanged);
    QVERIFY(project.setResultSelection(first, {firstLayer, QStringLiteral("eta10")}));
    QCOMPARE(history.size(), qsizetype{1});
    QCOMPARE(project.view(first)->resultSelection.datasetId, QStringLiteral("eta10"));
    QCOMPARE(project.view(second)->resultSelection.datasetId, QStringLiteral("eta10"));
    const QByteArray after = project.document().encode();
    QVERIFY(project.undo());
    QCOMPARE(history.size(), qsizetype{2});
    QCOMPARE(project.document().encode(), before);
    QCOMPARE(project.view(first)->resultSelection.datasetId, QStringLiteral("eta0"));
    QCOMPARE(project.view(second)->resultSelection.datasetId, QStringLiteral("eta0"));
    QVERIFY(project.canRedo());
    QVERIFY(project.redo());
    QCOMPARE(history.size(), qsizetype{3});
    QCOMPARE(project.document().encode(), after);
}

void WorkspaceEditingTests::metadataChoosesPrimaryAndLabelsCoastalAndTemporalLayers()
{
    QTemporaryDir directory;
    for (const bool continued : {false, true}) {
        const QString type = continued
            ? QStringLiteral("segment_maximum_water_surface_elevation")
            : QStringLiteral("maximum_water_surface_elevation");
        const QString package = SeriesPackage(directory.path(),
            continued ? QStringLiteral("continued-coastal") : QStringLiteral("complete-coastal"),
            12.5, type, true);
        QVERIFY(!package.isEmpty());
        Project project;
        QString error;
        QVERIFY2(!project.addResultPackageLayers({}, package, &error).isEmpty(), qPrintable(error));
        const QString viewId = QStringLiteral("view-1");
        const auto stateFor = [&project, &viewId, &package](const QString& datasetId) {
            const QString id = RasterLayer(project, package, datasetId);
            for (const auto& state : project.view(viewId)->layers) {
                if (state.layerId == id) return state;
            }
            return WorkspaceLayerState{};
        };
        QStringList visible;
        for (const auto& state : project.view(viewId)->layers) {
            const auto* layer = project.document().layer(state.layerId);
            if (layer && !layer->datasetId.isEmpty() && state.visible)
                visible.append(layer->datasetId);
        }
        QCOMPARE(visible, QStringList{continued ? QStringLiteral("eta10")
                                                : QStringLiteral("coastal_eta_max")});
        const auto* maximum = project.document().layer(
            RasterLayer(project, package, QStringLiteral("coastal_eta_max")));
        QVERIFY(maximum);
        QCOMPARE(maximum->kind, WorkspaceLayerKind::ResultField);
        QVERIFY(maximum->name.contains(continued ? QStringLiteral("current segment")
                                                : QStringLiteral("full run")));
        if (continued) QVERIFY(!maximum->name.contains(QStringLiteral("full run")));
        for (const auto& id : {QStringLiteral("eta0"), QStringLiteral("eta10"),
                               QStringLiteral("u10"), QStringLiteral("coastal_water_depth"),
                               QStringLiteral("coastal_wet_mask")}) {
            const auto* layer = project.document().layer(RasterLayer(project, package, id));
            QVERIFY(layer);
            QCOMPARE(layer->kind, WorkspaceLayerKind::TimeFrame);
            QVERIFY(layer->name.contains(QStringLiteral("t = ")));
        }
        const auto* velocity = project.document().layer(RasterLayer(project, package, QStringLiteral("u10")));
        QVERIFY(velocity->name.contains(QStringLiteral("X velocity")));
        QVERIFY(velocity->name.contains(QStringLiteral("12.5 s")));
        QCOMPARE(stateFor(QStringLiteral("eta0")).palette, QStringLiteral("diverging"));
        QCOMPARE(stateFor(QStringLiteral("coastal_bathymetry")).palette, QStringLiteral("terrain"));
        QCOMPARE(stateFor(QStringLiteral("coastal_wet_mask")).rangeMinimum.value_or(-1), 0.0);
        QCOMPARE(stateFor(QStringLiteral("coastal_wet_mask")).rangeMaximum.value_or(-1), 1.0);

        auto customized = stateFor(QStringLiteral("eta0"));
        customized.palette = QStringLiteral("hot");
        customized.opacity = 0.4;
        customized.visible = true;
        QVERIFY(project.setLayerState(viewId, customized));
        QVERIFY(!project.addResultPackageLayers({}, package, &error).isEmpty());
        QCOMPARE(stateFor(QStringLiteral("eta0")).palette, QStringLiteral("hot"));
        QCOMPARE(stateFor(QStringLiteral("eta0")).opacity, 0.4);
        QVERIFY(stateFor(QStringLiteral("eta0")).visible);
    }
}

QTEST_GUILESS_MAIN(WorkspaceEditingTests)
#include "WorkspaceEditingTests.moc"
