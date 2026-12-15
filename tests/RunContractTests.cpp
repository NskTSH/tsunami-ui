#include "model/ResultDataset.h"
#include "model/ApplicationStateRepository.h"
#include "model/DiagnosticBundle.h"
#include "model/InstalledToolchainDiscovery.h"
#include "model/RunCatalog.h"
#include "model/RunDispatchClaim.h"
#include "model/RunLifecycleControl.h"
#include "model/RunRequest.h"
#include "model/RunTelemetry.h"
#include "model/RunnerProcessControl.h"
#include "model/TerminalRunManifest.h"
#include "model/WorkspaceDocument.h"
#include "LegacyWorkspaceJson.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

namespace {

bool WriteBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) &&
        file.write(bytes) == bytes.size() && file.flush();
}

QString Sha256(const QByteArray& bytes)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QJsonObject Artifact(const QString& id, const QString& relativePath,
                     const QByteArray& bytes,
                     const QJsonArray& shape = QJsonArray{2, 2},
                     const QString& dtype = QStringLiteral("float64-text-matrix"))
{
    return {
        {QStringLiteral("dtype"), dtype},
        {QStringLiteral("id"), id},
        {QStringLiteral("media_type"), QStringLiteral("text/plain; charset=utf-8")},
        {QStringLiteral("path"), relativePath},
        {QStringLiteral("required"), true},
        {QStringLiteral("sha256"), Sha256(bytes)},
        {QStringLiteral("shape"), shape},
        {QStringLiteral("size_bytes"), static_cast<double>(bytes.size())},
    };
}

QJsonObject Manifest(const QString& runId, const QJsonArray& artifacts,
                     const QString& status = QStringLiteral("completed"),
                     const int exitCode = 0)
{
    const QString code = status == QStringLiteral("completed")
        ? QStringLiteral("completed") : QStringLiteral("test_failure");
    return {
        {QStringLiteral("artifacts"), artifacts},
        {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("effective_config"), QJsonObject{}},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-08-04T00:00:01Z")},
        {QStringLiteral("run_id"), runId},
        {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-08-04T00:00:00Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{
            {QStringLiteral("code"), code},
            {QStringLiteral("details"), QJsonArray{}},
            {QStringLiteral("exit_code"), exitCode},
            {QStringLiteral("message"), QStringLiteral("test outcome")},
            {QStringLiteral("status"), status},
        }},
    };
}

QByteArray ResultIndex(const QString& runId, const QByteArray& matrix,
                       const QJsonArray& shape)
{
    return QStringLiteral(
        "NSKTSH-RESULT-INDEX-V1\n"
        "schema_version=1\n"
        "run_id=%1\n"
        "dataset_count=1\n"
        "dataset.0.id=state_eta\n"
        "dataset.0.artifact_id=state_eta\n"
        "dataset.0.dataset_type=water_surface_elevation\n"
        "dataset.0.timestep=20\n"
        "dataset.0.time_seconds=10\n"
        "dataset.0.rows=%3\n"
        "dataset.0.columns=%4\n"
        "dataset.0.orientation=x_rows_y_columns\n"
        "dataset.0.dtype=float64\n"
        "dataset.0.units=m\n"
        "dataset.0.horizontal_crs=local_cartesian_unspecified\n"
        "dataset.0.vertical_datum=simulation_input_unspecified\n"
        "dataset.0.sha256=%2\n")
        .arg(runId, Sha256(matrix))
        .arg(shape.at(0).toInt())
        .arg(shape.at(1).toInt())
        .toUtf8();
}

bool WriteManifest(const QString& packageDirectory, const QJsonObject& manifest)
{
    return WriteBytes(
        QDir(packageDirectory).filePath(QStringLiteral("run_manifest.json")),
        QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}

QByteArray Telemetry(
    const QString& runId,
    const QString& phase = QStringLiteral("executing"),
    const QString& progress = QStringLiteral("2500"),
    const QString& terminalStatus = QStringLiteral("none"),
    const QString& terminalCode = QStringLiteral("none"),
    const QString& sequence = QStringLiteral("3"),
    const QString& elapsed = QStringLiteral("4000"),
    const QString& working = QStringLiteral("1024"),
    const QString& peak = QStringLiteral("2048"),
    const QString& staging = QStringLiteral("4096"),
    const QString& checkpoint = QStringLiteral("12"))
{
    return QStringLiteral(
        "NSKTSH-RUN-TELEMETRY-V1\n"
        "schema_version=1\n"
        "run_id=%1\n"
        "sequence=%6\n"
        "phase=%2\n"
        "progress_basis_points=%3\n"
        "eta_milliseconds=12000\n"
        "elapsed_milliseconds=%7\n"
        "working_set_bytes=%8\n"
        "peak_working_set_bytes=%9\n"
        "staging_bytes=%10\n"
        "last_checkpoint_step=%11\n"
        "max_cfl_observed=0.5\n"
        "health=nominal\n"
        "terminal_status=%4\n"
        "terminal_code=%5\n"
        "updated_at_utc=2026-08-04T00:00:00Z\n")
        .arg(runId)
        .arg(phase)
        .arg(progress)
        .arg(terminalStatus)
        .arg(terminalCode)
        .arg(sequence)
        .arg(elapsed)
        .arg(working)
        .arg(peak)
        .arg(staging)
        .arg(checkpoint)
        .toLatin1();
}

QString CreatePackage(QTemporaryDir& root, const QString& name,
                      const QByteArray& matrix, const QJsonArray& shape = {2, 2})
{
    const QString package = QDir(root.path()).filePath(name);
    if (!QDir().mkpath(QDir(package).filePath(QStringLiteral("results"))))
        return {};
    const QString resultPath =
        QDir(package).filePath(QStringLiteral("results/eta.txt"));
    const QByteArray resultIndex = ResultIndex(name, matrix, shape);
    const QString indexPath =
        QDir(package).filePath(QStringLiteral("results/index.v1"));
    QJsonArray artifacts{
        Artifact(QStringLiteral("state_eta"),
                 QStringLiteral("results/eta.txt"), matrix, shape),
        Artifact(QStringLiteral("result_index"),
                 QStringLiteral("results/index.v1"), resultIndex,
                 QJsonArray{1}, QStringLiteral("result-index-v1")),
    };
    if (!WriteBytes(resultPath, matrix) || !WriteBytes(indexPath, resultIndex) ||
        !WriteManifest(package, Manifest(name, artifacts))) {
        return {};
    }
    return package;
}

QString CreateMultiRasterPackage(QTemporaryDir& root, const QString& name)
{
    const QString package = QDir(root.path()).filePath(name);
    if (!QDir().mkpath(QDir(package).filePath(QStringLiteral("results"))))
        return {};
    struct DatasetFixture {
        QString id;
        QString type;
        QString units;
        QByteArray matrix;
        QString orientation = QStringLiteral("x_rows_y_columns");
        QString dtype = QStringLiteral("float64");
        QString artifactDtype = QStringLiteral("float64-text-matrix");
    };
    const QList<DatasetFixture> datasets{
        {QStringLiteral("state_eta"), QStringLiteral("water_surface_elevation"),
         QStringLiteral("m"), QByteArray("1 2\n3 4\n")},
        {QStringLiteral("state_eta_max"),
         QStringLiteral("maximum_water_surface_elevation"),
         QStringLiteral("m"), QByteArray("4 3\n2 1\n")},
        {QStringLiteral("state_u"), QStringLiteral("x_velocity"),
         QStringLiteral("m/s"), QByteArray("5 6\n7 8\n")},
        {QStringLiteral("gauge_timeseries"),
         QStringLiteral("point_gauge_timeseries"),
         QStringLiteral("time_seconds_and_water_surface_elevation_m"),
         QByteArray("completed_step,time_seconds,gauge_a_eta_m\n0,0,1\n20,10,2\n"),
         QStringLiteral("observations_by_column_v1"),
         QStringLiteral("csv_float64"),
         QStringLiteral("point-gauge-timeseries-v1")},
    };
    QStringList indexLines{
        QStringLiteral("NSKTSH-RESULT-INDEX-V1"),
        QStringLiteral("schema_version=1"),
        QStringLiteral("run_id=%1").arg(name),
        QStringLiteral("dataset_count=%1").arg(datasets.size()),
    };
    QJsonArray artifacts;
    for (qsizetype position = 0; position < datasets.size(); ++position) {
        const DatasetFixture& dataset = datasets.at(position);
        const bool gauge = dataset.type == QStringLiteral("point_gauge_timeseries");
        const QString relative = QStringLiteral("results/%1.txt").arg(dataset.id);
        if (!WriteBytes(QDir(package).filePath(relative), dataset.matrix)) return {};
        artifacts.append(Artifact(
            dataset.id, relative, dataset.matrix, QJsonArray{2, gauge ? 3 : 2},
            dataset.artifactDtype));
        const QString prefix = QStringLiteral("dataset.%1.").arg(position);
        indexLines.append({
            prefix + QStringLiteral("id=") + dataset.id,
            prefix + QStringLiteral("artifact_id=") + dataset.id,
            prefix + QStringLiteral("dataset_type=") + dataset.type,
            prefix + QStringLiteral("timestep=20"),
            prefix + QStringLiteral("time_seconds=10"),
            prefix + QStringLiteral("rows=2"),
            prefix + QStringLiteral("columns=") + QString::number(gauge ? 3 : 2),
            prefix + QStringLiteral("orientation=") + dataset.orientation,
            prefix + QStringLiteral("dtype=") + dataset.dtype,
            prefix + QStringLiteral("units=") + dataset.units,
            prefix + QStringLiteral("horizontal_crs=local_cartesian_unspecified"),
            prefix + QStringLiteral("vertical_datum=simulation_input_unspecified"),
            prefix + QStringLiteral("sha256=") + Sha256(dataset.matrix),
        });
    }
    const QByteArray resultIndex = (indexLines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    const QString indexPath = QStringLiteral("results/index.v1");
    if (!WriteBytes(QDir(package).filePath(indexPath), resultIndex)) return {};
    artifacts.append(Artifact(
        QStringLiteral("result_index"), indexPath, resultIndex,
        QJsonArray{datasets.size()}, QStringLiteral("result-index-v1")));
    if (!WriteManifest(package, Manifest(name, artifacts))) return {};
    return package;
}

std::optional<RunRequest> CreatePersistedRequest(
    QTemporaryDir& root, const QString& runId, QString* error)
{
    const QString requestDirectory = QDir(root.path()).filePath(
        QStringLiteral("requests/") + runId);
    if (!QDir().mkpath(requestDirectory)) {
        if (error) *error = QStringLiteral("request directory could not be created");
        return std::nullopt;
    }
    const auto createFile = [&](const QString& suffix) -> QString {
        const QString path = QDir(root.path()).filePath(runId + suffix);
        return WriteBytes(path, QByteArrayLiteral("fixture\n"))
            ? QFileInfo(path).absoluteFilePath() : QString();
    };

    RunRequest request;
    request.runId = runId;
    request.requestDirectory = QFileInfo(requestDirectory).absoluteFilePath();
    request.packageDirectory = QFileInfo(
        QDir(root.path()).filePath(QStringLiteral("runs/") + runId))
        .absoluteFilePath();
    request.legacyParametersPath = createFile(QStringLiteral(".par"));
    request.bathymetryPath = createFile(QStringLiteral(".asc"));
    request.toolchain.configExecutable = createFile(QStringLiteral("-config.exe"));
    request.toolchain.runnerExecutable =
        QFileInfo(QCoreApplication::applicationFilePath()).absoluteFilePath();
    request.toolchain.backendExecutable = createFile(QStringLiteral("-backend.exe"));
    request.dispatcherExecutable =
        QFileInfo(QCoreApplication::applicationFilePath()).absoluteFilePath();
    const QString validation = request.validate();
    if (!validation.isEmpty()) {
        if (error) *error = validation;
        return std::nullopt;
    }
    if (!request.persist(error)) return std::nullopt;
    return request;
}

} // namespace

class RunContractTests final : public QObject
{
    Q_OBJECT

private slots:
    void requestIsFreshTypedAndPersisted();
    void terminalManifestBindsOutcomeAndArtifacts();
    void terminalManifestRejectsMismatches();
    void resultIndexRejectsUnlistedAndCorruptMatrices();
    void telemetryIsStrictAndBoundToRunIdentity();
    void queuedRequestCanBeCancelledBeforeDispatch();
    void diagnosticBundleIsVersionedAndBounded();
    void installedToolchainDiscoveryIsAmbientIndependent();
    void applicationStateAliasesSupportUpgradeAndRollback();
    void newerDocumentVersionsAreUnsupportedNotCorrupt();
    void workspaceDocumentIsStrictVersionedAndMultiView();
    void resultSelectionIsPerViewAndValidated();
    void catalogMigratesRequestsAndPreservesRestartAndGauges();
    void catalogExcludesOnlyExplicitUnadmittedPreflight();
};

void RunContractTests::catalogExcludesOnlyExplicitUnadmittedPreflight()
{
    QTemporaryDir root;
    const auto path = root.filePath(QStringLiteral("requests/preflight"));
    QVERIFY(QDir().mkpath(path));
    QCOMPARE(RunCatalog::scan(root.path()).size(), 1);
    QCOMPARE(RunCatalog::scan(root.path()).front().state, RunCatalogState::Corrupt);
    const auto marker = QDir(path).filePath(QStringLiteral("ui-preflight.pending"));
    QVERIFY(WriteBytes(marker, "NSKTSH-UI-PREFLIGHT-V1\n"));
    QVERIFY(RunCatalog::scan(root.path()).isEmpty());
    QVERIFY(WriteBytes(marker, "NSKTSH-UI-PREFLIGHT-V2\n"));
    QCOMPARE(RunCatalog::scan(root.path()).size(), 1);
    QVERIFY(WriteBytes(marker, "NSKTSH-UI-PREFLIGHT-V1\n"));
    QVERIFY(WriteBytes(QDir(path).filePath(QStringLiteral("run-request.json")), "broken\n"));
    QCOMPARE(RunCatalog::scan(root.path()).size(), 1);
    QCOMPARE(RunCatalog::scan(root.path()).front().state, RunCatalogState::Corrupt);
}

void RunContractTests::catalogMigratesRequestsAndPreservesRestartAndGauges()
{
    QTemporaryDir root;
    QString error;
    auto request = CreatePersistedRequest(root, QStringLiteral("schema-request"), &error);
    QVERIFY2(request.has_value(), qPrintable(error));
    request->inputMode = RunInputMode::CanonicalConfig;
    request->canonicalConfigPath = QDir(request->requestDirectory).filePath(QStringLiteral("source-config.json"));
    request->restartFromPackage = root.filePath(QStringLiteral("old-parent"));
    request->gauges = {{QStringLiteral("gauge-a"), 1.25, 2.5}};
    request->gaugeSampleIntervalSteps = 7;
    QVERIFY(request->persist(&error));
    auto catalog = RunCatalog::scan(root.path());
    QCOMPARE(catalog.size(), 1);
    QVERIFY2(catalog.front().request.has_value(), qPrintable(catalog.front().error));
    QCOMPARE(catalog.front().request->toJson(), request->toJson());

    auto legacy = request->toJson();
    legacy.insert(QStringLiteral("schema_version"), 6);
    for (const auto& key : {"input_mode", "canonical_config", "restart_from_package", "gauges"})
        legacy.remove(QLatin1String(key));
    auto policy = legacy.value(QStringLiteral("policy")).toObject();
    policy.remove(QStringLiteral("gauge_sample_interval_steps"));
    legacy.insert(QStringLiteral("policy"), policy);
    QVERIFY(WriteBytes(request->requestDocumentPath(), QJsonDocument(legacy).toJson()));
    catalog = RunCatalog::scan(root.path());
    QCOMPARE(catalog.size(), 1);
    QVERIFY2(catalog.front().request.has_value(), qPrintable(catalog.front().error));
    QCOMPARE(catalog.front().request->inputMode, RunInputMode::LegacyParameters);
    QVERIFY(catalog.front().request->restartFromPackage.isEmpty());
    QVERIFY(catalog.front().request->gauges.isEmpty());
    QCOMPARE(catalog.front().request->gaugeSampleIntervalSteps, quint64{1});

    legacy.insert(QStringLiteral("unexpected"), 1);
    QVERIFY(WriteBytes(request->requestDocumentPath(), QJsonDocument(legacy).toJson()));
    catalog = RunCatalog::scan(root.path());
    QCOMPARE(catalog.front().state, RunCatalogState::Corrupt);
    QVERIFY(!catalog.front().request.has_value());
}

void RunContractTests::workspaceDocumentIsStrictVersionedAndMultiView()
{
    WorkspaceDocument document;
    document.setName(QStringLiteral("Japan hazard workspace"));
    document.execution().parameterFile = QStringLiteral("scenario.par");
    document.execution().bathymetryFile = QStringLiteral("bathymetry.asc");

    WorkspaceLayerData group;
    group.id = QStringLiteral("inputs");
    group.kind = WorkspaceLayerKind::Group;
    group.name = QStringLiteral("Inputs");
    QVERIFY(document.upsertLayer(group));

    WorkspaceLayerData bathymetry;
    bathymetry.id = QStringLiteral("bathymetry");
    bathymetry.parentId = group.id;
    bathymetry.kind = WorkspaceLayerKind::Bathymetry;
    bathymetry.name = QStringLiteral("Bathymetry");
    bathymetry.sourcePath = QStringLiteral("bathymetry.asc");
    QVERIFY(document.upsertLayer(bathymetry));

    WorkspaceLayerData result;
    result.id = QStringLiteral("eta-max");
    result.kind = WorkspaceLayerKind::ResultField;
    result.name = QStringLiteral("Maximum elevation");
    result.sourcePath = QStringLiteral("run-package");
    result.datasetId = QStringLiteral("state_eta_max");
    QVERIFY(document.upsertLayer(result));

    const QString secondView = document.addView({}, QStringLiteral("Detail"));
    QVERIFY(!secondView.isEmpty());
    QVERIFY(document.moveLayerInView(secondView, QStringLiteral("eta-max"), 0));

    WorkspaceLayerState firstViewBathymetry = document.views().front().layers.at(1);
    firstViewBathymetry.opacity = 0.35;
    firstViewBathymetry.palette = QStringLiteral("terrain");
    QVERIFY(document.setLayerState(
        document.views().front().id, firstViewBathymetry));

    WorkspaceCameraState camera;
    camera.centerX = 12.5;
    camera.centerY = -3.0;
    camera.zoom = 2.25;
    camera.synchronized = true;
    camera.synchronizationGroup = QStringLiteral("map-sync");
    QVERIFY(document.setViewLayout(
        secondView, QByteArrayLiteral("geometry"),
        QByteArrayLiteral("window-state"), camera));

    QString error;
    const QByteArray encoded = document.encode(&error);
    QVERIFY2(!encoded.isEmpty(), qPrintable(error));
    WorkspaceDocument decoded;
    bool migrated = true;
    QVERIFY2(WorkspaceDocument::decode(encoded, &decoded, &migrated, &error),
             qPrintable(error));
    QVERIFY(!migrated);
    QCOMPARE(decoded.encode(&error), encoded);
    // The three layers and the shoreline the document derives from the terrain.
    QCOMPARE(decoded.layers().size(), 4);
    QVERIFY(decoded.layer(WorkspaceDocument::ShorelineLayerId));
    QCOMPARE(decoded.layer(WorkspaceDocument::ShorelineLayerId)->kind, WorkspaceLayerKind::MapOverlay);
    QCOMPARE(decoded.views().size(), 2);
    QCOMPARE(decoded.views().front().layers.front().layerId,
             QStringLiteral("inputs"));
    QCOMPARE(decoded.view(secondView)->layers.front().layerId,
             QStringLiteral("eta-max"));
    QCOMPARE(decoded.view(secondView)->camera.zoom, 2.25);

    // The drawing style of a layer is per view, kept by the document and bounded.
    {
        WorkspaceDocument styled = decoded;
        WorkspaceLayerState shoreline;
        for (const auto& state : styled.views().front().layers)
            if (state.layerId == WorkspaceDocument::ShorelineLayerId) shoreline = state;
        shoreline.style = QJsonObject{{WorkspaceLayerStyle::LineColor, QStringLiteral("#ffffff")},
                                      {WorkspaceLayerStyle::LineWidth, 2.0}};
        QVERIFY(styled.setLayerState(styled.views().front().id, shoreline, &error));
        WorkspaceDocument reread;
        QVERIFY2(WorkspaceDocument::decode(styled.encode(&error), &reread, nullptr, &error), qPrintable(error));
        bool found = false;
        for (const auto& state : reread.views().front().layers)
            if (state.layerId == WorkspaceDocument::ShorelineLayerId) {
                found = true;
                QCOMPARE(state.style.value(WorkspaceLayerStyle::LineColor).toString(), QStringLiteral("#ffffff"));
            }
        QVERIFY(found);
        for (const QJsonObject& wrong : {QJsonObject{{QStringLiteral("unknown_key"), true}},
                                         QJsonObject{{WorkspaceLayerStyle::LineColor, QStringLiteral("white")}},
                                         QJsonObject{{WorkspaceLayerStyle::LineWidth, 40.0}},
                                         QJsonObject{{WorkspaceLayerStyle::Legend, 1}}}) {
            shoreline.style = wrong;
            QVERIFY(!styled.setLayerState(styled.views().front().id, shoreline, &error));
        }
        // A schema 6 document has no styles and no overlay layers: it still opens.
        QJsonObject older = QJsonDocument::fromJson(encoded).object();
        DropSchemaEightFields(older);
        older.insert(QStringLiteral("schema_version"), 6);
        QJsonArray olderLayers;
        for (const auto& value : older.value(QStringLiteral("layers")).toArray())
            if (value.toObject().value(QStringLiteral("kind")) != QJsonValue(QStringLiteral("map_overlay"))) olderLayers.append(value);
        older.insert(QStringLiteral("layers"), olderLayers);
        QJsonArray olderViews;
        for (const auto& viewValue : older.value(QStringLiteral("views")).toArray()) {
            QJsonObject view = viewValue.toObject();
            QJsonArray states;
            for (const auto& stateValue : view.value(QStringLiteral("layer_states")).toArray()) {
                QJsonObject state = stateValue.toObject();
                if (state.value(QStringLiteral("layer_id")) == QJsonValue(WorkspaceDocument::ShorelineLayerId)) continue;
                state.remove(QStringLiteral("style"));
                states.append(state);
            }
            view.insert(QStringLiteral("layer_states"), states);
            olderViews.append(view);
        }
        older.insert(QStringLiteral("views"), olderViews);
        WorkspaceDocument opened;
        QVERIFY2(WorkspaceDocument::decode(QJsonDocument(older).toJson(QJsonDocument::Compact), &opened, nullptr, &error),
                 qPrintable(error));
        QCOMPARE(opened.layers().size(), 4);
        QVERIFY(opened.layer(WorkspaceDocument::ShorelineLayerId));
    }

    QJsonObject unknown = QJsonDocument::fromJson(encoded).object();
    unknown.insert(QStringLiteral("unexpected"), true);
    QVERIFY(!WorkspaceDocument::decode(
        QJsonDocument(unknown).toJson(QJsonDocument::Compact),
        &decoded, nullptr, &error));

    QJsonObject future = QJsonDocument::fromJson(encoded).object();
    future.insert(QStringLiteral("schema_version"), WorkspaceDocument::CurrentSchemaVersion + 1);
    QVERIFY(!WorkspaceDocument::decode(
        QJsonDocument(future).toJson(QJsonDocument::Compact),
        &decoded, nullptr, &error));

    const QByteArray legacy = QByteArrayLiteral(
        "{\"parFile\":\"legacy.par\",\"bathymetry\":\"legacy.asc\","
        "\"resultDir\":\"legacy-run\",\"simulator\":\"solver.exe\"}");
    migrated = false;
    QVERIFY2(WorkspaceDocument::decode(legacy, &decoded, &migrated, &error),
             qPrintable(error));
    QVERIFY(migrated);
    QCOMPARE(decoded.execution().parameterFile, QStringLiteral("legacy.par"));
    // Parameters, terrain, result + shoreline, sources, computation mask, calculation grid.
    QCOMPARE(decoded.layers().size(), 7);
    QCOMPARE(decoded.views().front().layers.size(), 7);
    QVERIFY(!decoded.hasParameterSnapshot());
    QVERIFY(decoded.encode(&error).isEmpty()); // .par must be resolved by Project first.

    // Older schemas had neither overlay layers nor layer styles.
    QJsonObject versionOne = QJsonDocument::fromJson(encoded).object();
    {
        QJsonArray kept;
        QSet<QString> overlays;
        for (const auto& value : versionOne.value(QStringLiteral("layers")).toArray()) {
            if (value.toObject().value(QStringLiteral("kind")) == QJsonValue(QStringLiteral("map_overlay")))
                overlays.insert(value.toObject().value(QStringLiteral("id")).toString());
            else kept.append(value);
        }
        versionOne.insert(QStringLiteral("layers"), kept);
        QJsonArray views;
        for (const auto& viewValue : versionOne.value(QStringLiteral("views")).toArray()) {
            QJsonObject view = viewValue.toObject();
            QJsonArray states;
            for (const auto& stateValue : view.value(QStringLiteral("layer_states")).toArray()) {
                QJsonObject state = stateValue.toObject();
                if (overlays.contains(state.value(QStringLiteral("layer_id")).toString())) continue;
                state.remove(QStringLiteral("style"));
                states.append(state);
            }
            view.insert(QStringLiteral("layer_states"), states);
            views.append(view);
        }
        versionOne.insert(QStringLiteral("views"), views);
    }
    DropSchemaEightFields(versionOne);
    versionOne.insert(QStringLiteral("schema_version"), 1);
    versionOne.remove(QStringLiteral("scenario_draft"));
    versionOne.remove(QStringLiteral("model_draft"));
    versionOne.remove(QStringLiteral("parameter_snapshot"));
    versionOne.remove(QStringLiteral("run_profile"));
    versionOne.remove(QStringLiteral("gauges"));
    versionOne.remove(QStringLiteral("annotations_grid"));
    QJsonArray oldLayers = versionOne.value(QStringLiteral("layers")).toArray();
    for (qsizetype index = 0; index < oldLayers.size(); ++index) {
        QJsonObject oldLayer = oldLayers.at(index).toObject();
        oldLayer.remove(QStringLiteral("raster_source"));
        oldLayers[index] = oldLayer;
    }
    versionOne.insert(QStringLiteral("layers"), oldLayers);
    QJsonArray oldViews = versionOne.value(QStringLiteral("views")).toArray();
    for (qsizetype index = 0; index < oldViews.size(); ++index) {
        QJsonObject oldView = oldViews.at(index).toObject();
        oldView.remove(QStringLiteral("result_selection"));
        oldView.remove(QStringLiteral("profile_polyline_grid"));
        oldViews[index] = oldView;
    }
    versionOne.insert(QStringLiteral("views"), oldViews);
    QVERIFY2(WorkspaceDocument::decode(QJsonDocument(versionOne).toJson(), &decoded, &migrated, &error), qPrintable(error));
    QVERIFY(migrated);
    QVERIFY(!decoded.hasParameterSnapshot());
    QCOMPARE(decoded.views().size(), 2);
    QVERIFY(decoded.setParameterSnapshot(document.parameterSnapshot(), &error));
    QCOMPARE(QJsonDocument::fromJson(decoded.encode(&error)).object()
                 .value(QStringLiteral("schema_version")).toInt(),
             WorkspaceDocument::CurrentSchemaVersion);

    QJsonObject versionTwo = versionOne;
    versionTwo.insert(QStringLiteral("schema_version"), 2);
    versionTwo.insert(QStringLiteral("parameter_snapshot"), document.parameterSnapshot());
    QVERIFY(WorkspaceDocument::decode(QJsonDocument(versionTwo).toJson(), &decoded, &migrated, &error));
    QVERIFY(migrated);
    QCOMPARE(decoded.parameterSnapshot(), document.parameterSnapshot());
    for (const WorkspaceViewState& view : decoded.views()) {
        QVERIFY(view.resultSelection.layerId.isEmpty());
        QVERIFY(view.resultSelection.datasetId.isEmpty());
    }

    for (const QJsonValue badVersion : {QJsonValue(1.5), QJsonValue(2.5), QJsonValue(3.5), QJsonValue("3")}) {
        auto invalid = QJsonDocument::fromJson(encoded).object();
        invalid.insert(QStringLiteral("schema_version"), badVersion);
        QVERIFY(!WorkspaceDocument::decode(QJsonDocument(invalid).toJson(), &decoded, nullptr, &error));
    }
    auto invalid = QJsonDocument::fromJson(encoded).object();
    invalid.insert(QStringLiteral("parameter_snapshot"), QJsonObject{});
    QVERIFY(!WorkspaceDocument::decode(QJsonDocument(invalid).toJson(), &decoded, nullptr, &error));
    invalid.remove(QStringLiteral("parameter_snapshot"));
    QVERIFY(!WorkspaceDocument::decode(QJsonDocument(invalid).toJson(), &decoded, nullptr, &error));
}

void RunContractTests::resultSelectionIsPerViewAndValidated()
{
    WorkspaceDocument document;
    WorkspaceLayerData group{QStringLiteral("run"), {}, WorkspaceLayerKind::Group,
                             QStringLiteral("Run"), {}, {}};
    WorkspaceLayerData eta{QStringLiteral("eta"), group.id, WorkspaceLayerKind::TimeFrame,
                           QStringLiteral("Elevation"), QStringLiteral("run-package"),
                           QStringLiteral("eta-step-10")};
    WorkspaceLayerData maximum{QStringLiteral("maximum"), {}, WorkspaceLayerKind::ResultField,
                               QStringLiteral("Maximum"), QStringLiteral("run-package"),
                               QStringLiteral("eta-maximum")};
    QVERIFY(document.upsertLayer(group));
    QVERIFY(document.upsertLayer(eta));
    QVERIFY(document.upsertLayer(maximum));
    const QString firstView = document.views().front().id;
    const QString secondView = document.addView();
    QString error;
    // The active timeline frame may differ from the layer's representative dataset.
    QVERIFY2(document.setResultSelection(firstView, {eta.id, QStringLiteral("eta-step-20")}, &error),
             qPrintable(error));
    QVERIFY(document.setResultSelection(secondView, {maximum.id, maximum.datasetId}));
    QCOMPARE(document.view(firstView)->resultSelection.datasetId, QStringLiteral("eta-step-20"));
    QCOMPARE(document.view(secondView)->resultSelection.datasetId, maximum.datasetId);
    const QByteArray encoded = document.encode(&error);
    QVERIFY2(!encoded.isEmpty(), qPrintable(error));
    WorkspaceDocument decoded;
    QVERIFY(WorkspaceDocument::decode(encoded, &decoded, nullptr, &error));
    QCOMPARE(decoded.encode(), encoded);

    for (const WorkspaceResultSelection invalid : {
             WorkspaceResultSelection{eta.id, {}},
             WorkspaceResultSelection{{}, eta.datasetId},
             WorkspaceResultSelection{QStringLiteral("absent"), eta.datasetId},
             WorkspaceResultSelection{group.id, eta.datasetId}}) {
        QVERIFY(!document.setResultSelection(firstView, invalid, &error));
        QCOMPARE(document.encode(), encoded);
    }
    QVERIFY(!document.setResultSelection(QStringLiteral("absent-view"), {}, &error));
    QCOMPARE(document.encode(), encoded);

    const auto rejectsSelection = [&](const QJsonValue& selection) {
        QJsonObject root = QJsonDocument::fromJson(encoded).object();
        QJsonArray views = root.value(QStringLiteral("views")).toArray();
        QJsonObject view = views.first().toObject();
        if (selection.isUndefined()) view.remove(QStringLiteral("result_selection"));
        else view.insert(QStringLiteral("result_selection"), selection);
        views[0] = view;
        root.insert(QStringLiteral("views"), views);
        return !WorkspaceDocument::decode(QJsonDocument(root).toJson(), &decoded, nullptr, &error) &&
               decoded.encode() == encoded;
    };
    QVERIFY(rejectsSelection(QJsonValue(QJsonValue::Undefined)));
    QVERIFY(rejectsSelection(QJsonValue(QJsonValue::Null)));
    QVERIFY(rejectsSelection(QJsonObject{}));
    QVERIFY(rejectsSelection(QJsonObject{{QStringLiteral("layer_id"), eta.id},
                                        {QStringLiteral("dataset_id"), 20}}));
    QVERIFY(rejectsSelection(QJsonObject{{QStringLiteral("layer_id"), eta.id},
                                        {QStringLiteral("dataset_id"), eta.datasetId},
                                        {QStringLiteral("unknown"), true}}));
    QVERIFY(rejectsSelection(QJsonObject{{QStringLiteral("layer_id"), group.id},
                                        {QStringLiteral("dataset_id"), eta.datasetId}}));

    QVERIFY(document.removeLayer(group.id));
    QVERIFY(document.view(firstView)->resultSelection.layerId.isEmpty());
    QVERIFY(document.view(firstView)->resultSelection.datasetId.isEmpty());
    QCOMPARE(document.view(secondView)->resultSelection.datasetId, maximum.datasetId);
    QVERIFY(document.setResultSelection(secondView, {}));
    QVERIFY(document.view(secondView)->resultSelection.layerId.isEmpty());
}

void RunContractTests::applicationStateAliasesSupportUpgradeAndRollback()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString iniPath = QDir(root.path()).filePath(QStringLiteral("state.ini"));
    {
        QSettings legacy(iniPath, QSettings::IniFormat);
        legacy.setValue(QStringLiteral("simulatorPath"), QStringLiteral("legacy-sim"));
        legacy.setValue(QStringLiteral("lastProjectPath"), QStringLiteral("legacy-project"));
        legacy.setValue(QStringLiteral("lastParDir"), QStringLiteral("legacy-parameters"));
        legacy.sync();
        QCOMPARE(legacy.status(), QSettings::NoError);
    }

    {
        ApplicationStateRepository state(iniPath);
        QCOMPARE(state.simulatorPath(), QStringLiteral("legacy-sim"));
        QCOMPARE(state.lastProjectPath(), QStringLiteral("legacy-project"));
        QCOMPARE(state.lastDirectory(PersistentDialogDirectory::Parameters),
                 QStringLiteral("legacy-parameters"));
        QVERIFY(state.setSimulatorPath(QStringLiteral("current-sim")));
        QVERIFY(state.recordRecentProjectPath(QStringLiteral("project-a")));
        QVERIFY(state.recordRecentProjectPath(QStringLiteral("project-b")));
        QVERIFY(state.recordRecentProjectPath(QStringLiteral("project-a")));
        QCOMPARE(state.recentProjectPaths().size(), 2);
        QVERIFY(state.recentProjectPaths().front().endsWith(QStringLiteral("project-a")));
        QVERIFY(state.setLastProjectPath(QStringLiteral("current-project")));
        QVERIFY(state.setLastDirectory(
            PersistentDialogDirectory::Parameters,
            QStringLiteral("current-parameters")));
    }
    {
        QSettings rollback(iniPath, QSettings::IniFormat);
        QCOMPARE(rollback.value(QStringLiteral("simulator/path")).toString(),
                 QStringLiteral("current-sim"));
        QCOMPARE(rollback.value(QStringLiteral("simulatorPath")).toString(),
                 QStringLiteral("current-sim"));
        QCOMPARE(rollback.value(QStringLiteral("project/lastPath")).toString(),
                 QStringLiteral("current-project"));
        QCOMPARE(rollback.value(QStringLiteral("lastProjectPath")).toString(),
                 QStringLiteral("current-project"));
        QCOMPARE(rollback.value(QStringLiteral("dialogs/parameters")).toString(),
                 QStringLiteral("current-parameters"));
        QCOMPARE(rollback.value(QStringLiteral("lastParDir")).toString(),
                 QStringLiteral("current-parameters"));
        rollback.setValue(QStringLiteral("simulator/path"),
                          QStringLiteral("canonical-preferred"));
        rollback.sync();
        QCOMPARE(rollback.status(), QSettings::NoError);
    }
    ApplicationStateRepository upgraded(iniPath);
    QCOMPARE(upgraded.simulatorPath(), QStringLiteral("canonical-preferred"));
}

void RunContractTests::newerDocumentVersionsAreUnsupportedNotCorrupt()
{
    QString error;
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto request = CreatePersistedRequest(
            root, QStringLiteral("future-request"), &error);
        QVERIFY2(request.has_value(), qPrintable(error));
        QFile file(request->requestDocumentPath());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        file.close();
        QVERIFY(document.isObject());
        QJsonObject object = document.object();
        object.insert(QStringLiteral("schema_version"),
                      RunRequest::SchemaVersion + 1);
        object.insert(QStringLiteral("future_field"), true);
        QVERIFY(WriteBytes(request->requestDocumentPath(),
                           QJsonDocument(object).toJson(QJsonDocument::Compact)));
        const QList<RunCatalogEntry> catalog = RunCatalog::scan(root.path());
        QCOMPARE(catalog.size(), 1);
        QCOMPARE(catalog.front().state, RunCatalogState::UnsupportedVersion);
        QCOMPARE(RunCatalog::stateText(catalog.front().state),
                 QStringLiteral("unsupported_version"));
        QVERIFY(catalog.front().error.contains(QStringLiteral("newer")));
        QVERIFY(!catalog.front().request.has_value());
    }
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto request = CreatePersistedRequest(
            root, QStringLiteral("future-manifest"), &error);
        QVERIFY2(request.has_value(), qPrintable(error));
        QVERIFY(QDir().mkpath(request->packageDirectory));
        QJsonObject manifest = Manifest(request->runId, QJsonArray{});
        manifest.insert(QStringLiteral("schema_version"),
                        TerminalRunManifest::SchemaVersion + 1);
        manifest.insert(QStringLiteral("future_field"), true);
        QVERIFY(WriteManifest(request->packageDirectory, manifest));
        const QList<RunCatalogEntry> catalog = RunCatalog::scan(root.path());
        QCOMPARE(catalog.size(), 1);
        QCOMPARE(catalog.front().state, RunCatalogState::UnsupportedVersion);
        QVERIFY(catalog.front().error.contains(QStringLiteral("newer")));
    }
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto request = CreatePersistedRequest(
            root, QStringLiteral("future-telemetry"), &error);
        QVERIFY2(request.has_value(), qPrintable(error));
        QByteArray telemetry = Telemetry(request->runId);
        telemetry.replace("NSKTSH-RUN-TELEMETRY-V1",
                          "NSKTSH-RUN-TELEMETRY-V2");
        telemetry.replace("schema_version=1", "schema_version=2");
        telemetry.append("future_field=true\n");
        QVERIFY(WriteBytes(request->telemetryPath(), telemetry));
        const RunTelemetry loaded = RunTelemetry::load(
            request->telemetryPath(), request->runId);
        QVERIFY(!loaded.isValid());
        QCOMPARE(loaded.admission(),
                 VersionedDocumentAdmission::UnsupportedNewer);
        const QList<RunCatalogEntry> catalog = RunCatalog::scan(root.path());
        QCOMPARE(catalog.size(), 1);
        QCOMPARE(catalog.front().state, RunCatalogState::UnsupportedVersion);
        QVERIFY(catalog.front().telemetryError.contains(QStringLiteral("newer")));
    }
}

void RunContractTests::installedToolchainDiscoveryIsAmbientIndependent()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString bin = QDir(root.path()).filePath(QStringLiteral("bin"));
    QVERIFY(QDir().mkpath(QDir(bin).filePath(QStringLiteral("tools"))));
    QVERIFY(QDir().mkpath(QDir(bin).filePath(QStringLiteral("simulator"))));
    const QString extension =
#ifdef Q_OS_WIN
        QStringLiteral(".exe");
#else
        QString();
#endif
    const QString config = QDir(bin).filePath(
        QStringLiteral("tools/tsunami-config") + extension);
    const QString runner = QDir(bin).filePath(
        QStringLiteral("tools/tsunami-run") + extension);
    const QString backend = QDir(bin).filePath(
        QStringLiteral("simulator/MacCormackProduction") + extension);
    QVERIFY(WriteBytes(config, QByteArrayLiteral("config")));
    QVERIFY(WriteBytes(runner, QByteArrayLiteral("runner")));
    QVERIFY(WriteBytes(backend, QByteArrayLiteral("backend")));

    const QString rogue = QDir(root.path()).filePath(QStringLiteral("rogue"));
    QVERIFY(QDir().mkpath(rogue));
    QVERIFY(WriteBytes(
        QDir(rogue).filePath(QStringLiteral("MacCormackProduction") + extension),
        QByteArrayLiteral("rogue")));
    QProcessEnvironment hostileEnvironment;
    hostileEnvironment.insert(QStringLiteral("PATH"), rogue);
    hostileEnvironment.insert(
        QStringLiteral("TSUNAMI_SIMULATOR_HOME"), rogue);
    hostileEnvironment.insert(
        QStringLiteral("TSUNAMI_TOOLCHAIN_HOME"), rogue);

    const RunToolchain discovered = InstalledToolchainDiscovery::discover(
        {}, bin, hostileEnvironment);
    QCOMPARE(discovered.configExecutable, QFileInfo(config).absoluteFilePath());
    QCOMPARE(discovered.runnerExecutable, QFileInfo(runner).absoluteFilePath());
    QCOMPARE(discovered.backendExecutable, QFileInfo(backend).absoluteFilePath());

    const RunToolchain appLocal =
        InstalledToolchainDiscovery::discoverAppLocal(bin);
    QCOMPARE(appLocal.configExecutable, QFileInfo(config).absoluteFilePath());
    QCOMPARE(appLocal.runnerExecutable, QFileInfo(runner).absoluteFilePath());
    QCOMPARE(appLocal.backendExecutable, QFileInfo(backend).absoluteFilePath());
    const QString emptyApp = QDir(root.path()).filePath(QStringLiteral("empty"));
    QVERIFY(QDir().mkpath(emptyApp));
    const RunToolchain absentAppLocal =
        InstalledToolchainDiscovery::discoverAppLocal(emptyApp);
    QVERIFY(absentAppLocal.configExecutable.isEmpty());
    QVERIFY(absentAppLocal.runnerExecutable.isEmpty());
    QVERIFY(absentAppLocal.backendExecutable.isEmpty());

    const QString selected = QDir(root.path()).filePath(
        QStringLiteral("selected/MacCormackProduction") + extension);
    QVERIFY(QDir().mkpath(QFileInfo(selected).absolutePath()));
    QVERIFY(WriteBytes(selected, QByteArrayLiteral("selected")));
    QCOMPARE(
        InstalledToolchainDiscovery::discoverBackend(
            selected, bin, hostileEnvironment),
        QFileInfo(selected).absoluteFilePath());
}

void RunContractTests::requestIsFreshTypedAndPersisted()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString requestDirectory =
        QDir(root.path()).filePath(QStringLiteral("requests/ui-test-1"));
    QVERIFY(QDir().mkpath(requestDirectory));

    const auto createFile = [&](const QString& name) -> QString {
        const QString path = QDir(root.path()).filePath(name);
        if (!WriteBytes(path, QByteArray("fixture\n")))
            return {};
        return QFileInfo(path).absoluteFilePath();
    };
    RunRequest request;
    request.runId = QStringLiteral("ui-test-1");
    request.requestDirectory = QFileInfo(requestDirectory).absoluteFilePath();
    request.packageDirectory = QFileInfo(
        QDir(root.path()).filePath(QStringLiteral("runs/ui-test-1"))).absoluteFilePath();
    request.legacyParametersPath = createFile(QStringLiteral("scenario.par"));
    request.bathymetryPath = createFile(QStringLiteral("bathymetry.asc"));
    request.toolchain.configExecutable = createFile(QStringLiteral("tsunami-config.exe"));
    request.toolchain.runnerExecutable =
        QFileInfo(QCoreApplication::applicationFilePath()).absoluteFilePath();
    request.dispatcherExecutable =
        QFileInfo(QCoreApplication::applicationFilePath()).absoluteFilePath();
    request.toolchain.backendExecutable = createFile(QStringLiteral("backend.exe"));
    QVERIFY(!request.toolchain.backendExecutable.isEmpty());

    QCOMPARE(request.validate(), QString());
    QVERIFY(request.configArguments().contains(QStringLiteral("--snapshot-interval-steps")));
    QVERIFY(request.configArguments().contains(QStringLiteral("--checkpoints-enabled")));
    QVERIFY(request.runnerArguments().contains(QStringLiteral("--cancel-file")));
    QVERIFY(request.runnerArguments().contains(QStringLiteral("--host-lock-file")));
    QVERIFY(request.runnerArguments().contains(QStringLiteral("--runner-control-file")));
    QVERIFY(request.runnerArguments().contains(QStringLiteral("--telemetry-file")));
    QVERIFY(request.runnerArguments().contains(QStringLiteral("--maximum-memory-bytes")));
    QString error;
    QVERIFY2(request.persist(&error), qPrintable(error));
    QVERIFY(QFileInfo(request.requestDocumentPath()).isFile());
    QVERIFY(!request.validate().isEmpty());

    QList<RunCatalogEntry> catalog = RunCatalog::scan(root.path());
    QCOMPARE(catalog.size(), 1);
    QCOMPARE(catalog.front().runId, request.runId);
    QVERIFY(catalog.front().state == RunCatalogState::Queued);

    RunDispatchClaimResult claim = AcquireRunDispatchClaim(
        request.dispatchLeasePath(), request.dispatcherControlPath(),
        request.runId, request.dispatcherExecutable);
    QVERIFY2(claim.succeeded(), qPrintable(claim.error));
    catalog = RunCatalog::scan(root.path());
    QVERIFY(catalog.front().state == RunCatalogState::Preparing);
    QVERIFY(catalog.front().dispatcherProcess.has_value());
    RunDispatchClaimResult competingClaim = AcquireRunDispatchClaim(
        request.dispatchLeasePath(), request.dispatcherControlPath(),
        request.runId, request.dispatcherExecutable);
    QVERIFY(!competingClaim.succeeded());
    QCOMPARE(competingClaim.code, QStringLiteral("dispatch_lease_unavailable"));
    claim.claim.reset();
    catalog = RunCatalog::scan(root.path());
    QVERIFY(catalog.front().state == RunCatalogState::Queued);

    QVERIFY(WriteBytes(request.hostLockPath(), QByteArray("held\n")));
    catalog = RunCatalog::scan(root.path());
    QVERIFY(catalog.front().state == RunCatalogState::Queued);
    QVERIFY(QDir().mkpath(request.packageDirectory));
    catalog = RunCatalog::scan(root.path());
    QVERIFY(catalog.front().state == RunCatalogState::Interrupted);

    QProcess child;
    child.start(
        QCoreApplication::applicationFilePath(),
        QStringList{QStringLiteral("--runner-control-child")});
    QVERIFY(child.waitForStarted(5000));
    const auto identity = RunnerProcessControl::inspectProcess(
        child.processId(), request.toolchain.runnerExecutable, &error);
    QVERIFY2(identity.has_value(), qPrintable(error));
    const QByteArray control = QStringLiteral(
        "NSKTSH-PROCESS-CONTROL-V1\n"
        "schema_version=1\n"
        "role=runner\n"
        "run_id=%1\n"
        "process_id=%2\n"
        "process_start_token=%3\n")
        .arg(request.runId)
        .arg(identity->processId)
        .arg(identity->processStartToken)
        .toLatin1();
    RunDispatchClaimResult activeDispatchClaim = AcquireRunDispatchClaim(
        request.dispatchLeasePath(), request.dispatcherControlPath(),
        request.runId, request.dispatcherExecutable);
    QVERIFY2(activeDispatchClaim.succeeded(), qPrintable(activeDispatchClaim.error));
    QVERIFY(WriteBytes(request.runnerControlPath(), control));
    QVERIFY(WriteBytes(request.telemetryPath(), Telemetry(request.runId)));
    catalog = RunCatalog::scan(root.path());
    QVERIFY(catalog.front().state == RunCatalogState::Active);
    QVERIFY(catalog.front().runnerProcess.has_value());
    QVERIFY(catalog.front().dispatcherProcess.has_value());
    QVERIFY(catalog.front().telemetry.has_value());
    QVERIFY(catalog.front().telemetry->progressBasisPoints().has_value());
    QCOMPARE(*catalog.front().telemetry->progressBasisPoints(), quint32{2500U});

    QVERIFY(WriteBytes(request.cancellationPath(), QByteArray("cancel\n")));
    catalog = RunCatalog::scan(root.path());
    QVERIFY(catalog.front().state == RunCatalogState::Cancelling);

    QVERIFY2(RunnerProcessControl::terminate(*identity, 70U, &error), qPrintable(error));
    QVERIFY(RunnerProcessControl::waitForFinished(*identity, 5000));
    QVERIFY(child.waitForFinished(5000));
    catalog = RunCatalog::scan(root.path());
    QVERIFY(catalog.front().state == RunCatalogState::Interrupted);
    QVERIFY(catalog.front().error.contains(QStringLiteral("stale or invalid")));

    activeDispatchClaim.claim.reset();
    QVERIFY(QFile::remove(request.runnerControlPath()));
    const QByteArray dispatchOutcome = QStringLiteral(
        "NSKTSH-DISPATCH-OUTCOME-V1\n"
        "schema_version=1\n"
        "run_id=%1\n"
        "status=failed\n"
        "code=runner_manifest_missing\n")
        .arg(request.runId)
        .toLatin1();
    QVERIFY(WriteBytes(request.dispatchOutcomePath(), dispatchOutcome));
    catalog = RunCatalog::scan(root.path());
    QVERIFY(catalog.front().state == RunCatalogState::Failed);
    QCOMPARE(catalog.front().terminalCode,
             QStringLiteral("runner_manifest_missing"));
}

void RunContractTests::terminalManifestBindsOutcomeAndArtifacts()
{
    QTemporaryDir root;
    const QByteArray matrix("1 2\n3 4\n");
    const QString package = CreatePackage(root, QStringLiteral("ui-test-2"), matrix);
    QVERIFY(!package.isEmpty());

    const TerminalRunManifest manifest =
        TerminalRunManifest::load(package, QStringLiteral("ui-test-2"));
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QVERIFY(manifest.succeeded());
    QCOMPARE(manifest.artifacts().size(), 2);
    QCOMPARE(manifest.artifacts().front().shape, QList<quint64>({2, 2}));

    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(package, QStringLiteral("ui-test-2"), &error),
             qPrintable(error));
    QCOMPARE(results.datasetCount(), 1);
    QCOMPARE(results.datasetIds(), QStringList{QStringLiteral("state_eta")});
    QCOMPARE(results.defaultDatasetId(), QStringLiteral("state_eta"));
    const auto frame = results.frame(20);
    QVERIFY(frame != nullptr);
    QCOMPARE(results.frame(QStringLiteral("state_eta")).get(), frame.get());
    QCOMPARE(frame->rows, 2);
    QCOMPARE(frame->cols, 2);
    QCOMPARE(frame->values.at(3), 4.0);

    const QString multiPackage = CreateMultiRasterPackage(
        root, QStringLiteral("ui-test-multi-raster"));
    QVERIFY(!multiPackage.isEmpty());
    ResultDataset multiResults;
    QVERIFY2(multiResults.loadRunPackage(
        multiPackage, QStringLiteral("ui-test-multi-raster"), &error),
        qPrintable(error));
    QCOMPARE(multiResults.datasetCount(), 3);
    QCOMPARE(multiResults.datasetIds(), QStringList({
        QStringLiteral("state_eta"), QStringLiteral("state_eta_max"),
        QStringLiteral("state_u")}));
    const auto etaMaximum = multiResults.frame(QStringLiteral("state_eta_max"));
    const auto xVelocity = multiResults.frame(QStringLiteral("state_u"));
    QVERIFY(etaMaximum != nullptr);
    QVERIFY(xVelocity != nullptr);
    QCOMPARE(etaMaximum->values.front(), 4.0);
    QCOMPARE(xVelocity->values.back(), 8.0);
}

void RunContractTests::queuedRequestCanBeCancelledBeforeDispatch()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString runId = QStringLiteral("ui-queued-cancel");
    const QString requestDirectory =
        QDir(root.path()).filePath(QStringLiteral("requests/") + runId);
    QVERIFY(QDir().mkpath(requestDirectory));
    const auto createFile = [&](const QString& name) -> QString {
        const QString path = QDir(root.path()).filePath(name);
        return WriteBytes(path, QByteArray("fixture\n"))
            ? QFileInfo(path).absoluteFilePath() : QString();
    };

    RunRequest request;
    request.runId = runId;
    request.requestDirectory = QFileInfo(requestDirectory).absoluteFilePath();
    request.packageDirectory = QFileInfo(
        QDir(root.path()).filePath(QStringLiteral("runs/") + runId))
        .absoluteFilePath();
    request.legacyParametersPath = createFile(QStringLiteral("cancel.par"));
    request.bathymetryPath = createFile(QStringLiteral("cancel.asc"));
    request.toolchain.configExecutable = createFile(QStringLiteral("cancel-config.exe"));
    request.toolchain.runnerExecutable =
        QFileInfo(QCoreApplication::applicationFilePath()).absoluteFilePath();
    request.toolchain.backendExecutable = createFile(QStringLiteral("cancel-backend.exe"));
    request.dispatcherExecutable =
        QFileInfo(QCoreApplication::applicationFilePath()).absoluteFilePath();
    QCOMPARE(request.validate(), QString());
    QString error;
    QVERIFY2(request.persist(&error), qPrintable(error));

    const RunLifecycleWriteResult cancelled =
        RunLifecycleControl::cancelQueued(request);
    QVERIFY2(cancelled.succeeded, qPrintable(cancelled.error));
    QVERIFY(RunLifecycleControl::cancelQueued(request).succeeded);
    QCOMPARE(QFileInfo(request.cancellationPath()).size(), qint64{7});
    const QList<RunCatalogEntry> catalog = RunCatalog::scan(root.path());
    QCOMPARE(catalog.size(), 1);
    QVERIFY(catalog.front().state == RunCatalogState::Cancelled);
    QCOMPARE(catalog.front().terminalCode, QStringLiteral("queued_cancelled"));
}

void RunContractTests::diagnosticBundleIsVersionedAndBounded()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString destination =
        QDir(root.path()).filePath(QStringLiteral("diagnostic.json"));
    QString error;
    const auto request = CreatePersistedRequest(
        root, QStringLiteral("diagnostic-exact"), &error);
    QVERIFY2(request.has_value(), qPrintable(error));
    QVERIFY(WriteBytes(
        request->telemetryPath(),
        Telemetry(request->runId,
                  QStringLiteral("executing"), QStringLiteral("2500"),
                  QStringLiteral("none"), QStringLiteral("none"),
                  QStringLiteral("9007199254740993"),
                  QStringLiteral("9007199254740997"),
                  QStringLiteral("9007199254740993"),
                  QStringLiteral("9007199254740995"),
                  QStringLiteral("9007199254740999"),
                  QStringLiteral("9007199254741001"))));
    QVERIFY2(DiagnosticBundle::write(
        root.path(), QFileInfo(destination).absoluteFilePath(),
        QStringLiteral("test-version"), &error), qPrintable(error));
    QFile file(destination);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        file.readAll(), &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    QVERIFY(document.isObject());
    const QJsonObject object = document.object();
    QCOMPARE(object.value(QStringLiteral("format")).toString(),
             QStringLiteral("NSKTSH-UI-DIAGNOSTIC-BUNDLE-V2"));
    QCOMPARE(object.value(QStringLiteral("schema_version")).toInt(),
             DiagnosticBundle::SchemaVersion);
    QCOMPARE(object.value(QStringLiteral("catalog_entry_count")).toInt(), 1);
    QCOMPARE(object.value(QStringLiteral("included_entry_count")).toInt(), 1);
    QCOMPARE(object.value(QStringLiteral("application")).toObject()
                 .value(QStringLiteral("version")).toString(),
             QStringLiteral("test-version"));
    const QJsonArray runs = object.value(QStringLiteral("runs")).toArray();
    QCOMPARE(runs.size(), 1);
    const QJsonObject telemetry = runs.first().toObject()
        .value(QStringLiteral("telemetry")).toObject();
    QCOMPARE(telemetry.value(QStringLiteral("sequence")).toString(),
             QStringLiteral("9007199254740993"));
    QCOMPARE(telemetry.value(QStringLiteral("elapsed_milliseconds")).toString(),
             QStringLiteral("9007199254740997"));
    QCOMPARE(telemetry.value(QStringLiteral("working_set_bytes")).toString(),
             QStringLiteral("9007199254740993"));
    QCOMPARE(telemetry.value(QStringLiteral("peak_working_set_bytes")).toString(),
             QStringLiteral("9007199254740995"));
    QCOMPARE(telemetry.value(QStringLiteral("staging_bytes")).toString(),
             QStringLiteral("9007199254740999"));
    QCOMPARE(telemetry.value(QStringLiteral("last_checkpoint_step")).toString(),
             QStringLiteral("9007199254741001"));
}

void RunContractTests::terminalManifestRejectsMismatches()
{
    QTemporaryDir root;
    const QByteArray matrix("1 2\n3 4\n");
    const QString package = CreatePackage(root, QStringLiteral("ui-test-3"), matrix);
    QVERIFY(!package.isEmpty());

    QVERIFY(!TerminalRunManifest::load(
        package, QStringLiteral("different-run")).isValid());

    QVERIFY(WriteManifest(package, Manifest(
        QStringLiteral("ui-test-3"),
        QJsonArray{Artifact(QStringLiteral("state_eta"),
                            QStringLiteral("results/eta.txt"), matrix)},
        QStringLiteral("completed"), 30)));
    QVERIFY(!TerminalRunManifest::load(
        package, QStringLiteral("ui-test-3")).isValid());

    QVERIFY(WriteManifest(package, Manifest(
        QStringLiteral("ui-test-3"),
        QJsonArray{Artifact(QStringLiteral("state_eta"),
                            QStringLiteral("../eta.txt"), matrix)})));
    QVERIFY(!TerminalRunManifest::load(
        package, QStringLiteral("ui-test-3")).isValid());
}

void RunContractTests::resultIndexRejectsUnlistedAndCorruptMatrices()
{
    QTemporaryDir root;
    const QByteArray validMatrix("1 2\n3 4\n");
    const QString initialPackage = CreatePackage(
        root, QStringLiteral("ui-test-initial"), validMatrix);
    QVERIFY(!initialPackage.isEmpty());
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(
        initialPackage, QStringLiteral("ui-test-initial"), &error),
        qPrintable(error));

    const QByteArray invalidNumeric("1 x\n3 4\n");
    const QString package = CreatePackage(
        root, QStringLiteral("ui-test-4"), invalidNumeric);
    QVERIFY(!package.isEmpty());

    QVERIFY(WriteBytes(
        QDir(package).filePath(QStringLiteral("results/unlisted.txt")),
        QByteArray("9 9\n9 9\n")));
    QVERIFY(!results.loadRunPackage(package, QStringLiteral("ui-test-4"), &error));
    QVERIFY(error.contains(QStringLiteral("numeric or shape validation")));
    QCOMPARE(results.frameCount(), 1);
    QVERIFY(results.frame(20) != nullptr);
    QCOMPARE(results.frame(20)->values.at(3), 4.0);

    const QString shapedPackage = CreatePackage(
        root, QStringLiteral("ui-test-5"), validMatrix, QJsonArray{3, 2});
    QVERIFY(!shapedPackage.isEmpty());
    ResultDataset shapedResults;
    QVERIFY(!shapedResults.loadRunPackage(
        shapedPackage, QStringLiteral("ui-test-5"), &error));
    QVERIFY(error.contains(QStringLiteral("numeric or shape validation")));
    QCOMPARE(shapedResults.frameCount(), 0);
}

void RunContractTests::telemetryIsStrictAndBoundToRunIdentity()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString path = QDir(root.path()).filePath(QStringLiteral("telemetry.v1"));
    QVERIFY(WriteBytes(path, Telemetry(QStringLiteral("ui-telemetry"))));
    RunTelemetry telemetry = RunTelemetry::load(
        QFileInfo(path).absoluteFilePath(), QStringLiteral("ui-telemetry"));
    QVERIFY2(telemetry.isValid(), qPrintable(telemetry.error()));
    QCOMPARE(telemetry.sequence(), quint64{3U});
    QCOMPARE(telemetry.phase(), QStringLiteral("executing"));
    QVERIFY(telemetry.progressBasisPoints().has_value());
    QCOMPARE(*telemetry.progressBasisPoints(), quint32{2500U});
    QVERIFY(telemetry.etaMilliseconds().has_value());
    QCOMPARE(*telemetry.etaMilliseconds(), quint64{12000U});
    QCOMPARE(telemetry.workingSetBytes(), quint64{1024U});
    QCOMPARE(telemetry.peakWorkingSetBytes(), quint64{2048U});
    QCOMPARE(telemetry.stagingBytes(), quint64{4096U});
    QCOMPARE(telemetry.lastCheckpointStep(), quint64{12U});
    QVERIFY(telemetry.maxCflObserved().has_value());
    QCOMPARE(*telemetry.maxCflObserved(), 0.5);
    QCOMPARE(telemetry.health(), QStringLiteral("nominal"));
    QCOMPARE(telemetry.updatedAtUtc(),
             QDateTime::fromString(QStringLiteral("2026-08-04T00:00:00Z"),
                                   Qt::ISODate));

    QVERIFY(!RunTelemetry::load(
        path, QStringLiteral("another-run")).isValid());
    QVERIFY(WriteBytes(
        path, Telemetry(QStringLiteral("ui-telemetry"),
                        QStringLiteral("executing"), QStringLiteral("10001"))));
    QVERIFY(!RunTelemetry::load(path, QStringLiteral("ui-telemetry")).isValid());
    QVERIFY(WriteBytes(
        path, Telemetry(QStringLiteral("ui-telemetry"),
                        QStringLiteral("executing"), QStringLiteral("10000"),
                        QStringLiteral("completed"), QStringLiteral("completed"))));
    QVERIFY(!RunTelemetry::load(path, QStringLiteral("ui-telemetry")).isValid());
    QVERIFY(WriteBytes(
        path, Telemetry(QStringLiteral("ui-telemetry"),
                        QStringLiteral("terminal"), QStringLiteral("10000"),
                        QStringLiteral("completed"), QStringLiteral("completed"))));
    QVERIFY(!RunTelemetry::load(path, QStringLiteral("ui-telemetry")).isValid());
}

int main(int argc, char** argv)
{
    if (argc > 1 && QByteArray(argv[1]) == "--runner-control-child") {
        QThread::sleep(60);
        return 0;
    }
    QCoreApplication application(argc, argv);
    RunContractTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "RunContractTests.moc"
