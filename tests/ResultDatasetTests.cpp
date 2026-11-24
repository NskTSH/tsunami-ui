#include "model/ResultDataset.h"
#include "model/SolverGridProvenance.h"
#include "model/TerminalRunManifest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QSemaphore>
#include <QThread>
#include <QtTest>

#include <cmath>
#include <array>
#include <limits>

namespace {

struct DatasetFixture {
    QString id;
    QString type = QStringLiteral("water_surface_elevation");
    quint64 timestep = 0;
    double timeSeconds = 0.0;
    QString units = QStringLiteral("m");
    QString crs = QStringLiteral("local_cartesian_unspecified");
    QString datum = QStringLiteral("simulation_input_unspecified");
    int rows = 2;
    int columns = 2;
    QByteArray matrix = QByteArray("1 2\n3 4\n");
};

bool WriteBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QString Sha256(const QByteArray& bytes)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QJsonObject Artifact(const QString& id, const QString& path,
                     const QByteArray& bytes, const QJsonArray& shape,
                     const QString& dtype)
{
    return {{QStringLiteral("id"), id},
            {QStringLiteral("path"), path},
            {QStringLiteral("media_type"), QStringLiteral("text/plain; charset=utf-8")},
            {QStringLiteral("required"), true},
            {QStringLiteral("sha256"), Sha256(bytes)},
            {QStringLiteral("shape"), shape},
            {QStringLiteral("dtype"), dtype},
            {QStringLiteral("size_bytes"), static_cast<double>(bytes.size())}};
}

QString WritePackage(const QString& root, const QString& name,
                     const QList<DatasetFixture>& datasets, const QByteArray& diagnostics = {})
{
    const QString package = QDir(root).filePath(name);
    if (!QDir().mkpath(QDir(package).filePath(QStringLiteral("results")))) return {};
    QStringList lines{QStringLiteral("NSKTSH-RESULT-INDEX-V1"),
                      QStringLiteral("schema_version=1"),
                      QStringLiteral("run_id=%1").arg(name),
                      QStringLiteral("dataset_count=%1").arg(datasets.size())};
    QJsonArray artifacts;
    for (qsizetype position = 0; position < datasets.size(); ++position) {
        const auto& dataset = datasets.at(position);
        const QString path = QStringLiteral("results/%1.txt").arg(dataset.id);
        if (!WriteBytes(QDir(package).filePath(path), dataset.matrix)) return {};
        artifacts.append(Artifact(dataset.id, path, dataset.matrix,
                                  {dataset.rows, dataset.columns},
                                  QStringLiteral("float64-text-matrix")));
        const QString prefix = QStringLiteral("dataset.%1.").arg(position);
        lines.append({prefix + QStringLiteral("id=") + dataset.id,
                      prefix + QStringLiteral("artifact_id=") + dataset.id,
                      prefix + QStringLiteral("dataset_type=") + dataset.type,
                      prefix + QStringLiteral("timestep=%1").arg(dataset.timestep),
                      prefix + QStringLiteral("time_seconds=%1").arg(dataset.timeSeconds, 0, 'g', 17),
                      prefix + QStringLiteral("rows=%1").arg(dataset.rows),
                      prefix + QStringLiteral("columns=%1").arg(dataset.columns),
                      prefix + QStringLiteral("orientation=x_rows_y_columns"),
                      prefix + QStringLiteral("dtype=float64"),
                      prefix + QStringLiteral("units=") + dataset.units,
                      prefix + QStringLiteral("horizontal_crs=") + dataset.crs,
                      prefix + QStringLiteral("vertical_datum=") + dataset.datum,
                      prefix + QStringLiteral("sha256=") + Sha256(dataset.matrix)});
    }
    const QByteArray index = (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    const QString indexPath = QStringLiteral("results/index.v1");
    if (!WriteBytes(QDir(package).filePath(indexPath), index)) return {};
    artifacts.append(Artifact(QStringLiteral("result_index"), indexPath, index,
                              QJsonArray{datasets.size()}, QStringLiteral("result-index-v1")));
    if (!diagnostics.isEmpty()) {
        const QString path = QStringLiteral("results/diagnostics.json");
        if (!WriteBytes(QDir(package).filePath(path), diagnostics)) return {};
        artifacts.append(Artifact(QStringLiteral("diagnostics_summary"), path, diagnostics,
            QJsonArray{diagnostics.size()}, QStringLiteral("json-v1")));
    }
    const QJsonObject manifest{
        {QStringLiteral("artifacts"), artifacts},
        {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("effective_config"), QJsonObject{}},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-09-22T00:00:01Z")},
        {QStringLiteral("run_id"), name},
        {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-09-22T00:00:00Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{
            {QStringLiteral("code"), QStringLiteral("completed")},
            {QStringLiteral("details"), QJsonArray{}},
            {QStringLiteral("exit_code"), 0},
            {QStringLiteral("message"), QStringLiteral("fixture completed")},
            {QStringLiteral("status"), QStringLiteral("completed")}}}};
    return WriteBytes(QDir(package).filePath(QStringLiteral("run_manifest.json")),
                      QJsonDocument(manifest).toJson(QJsonDocument::Compact))
        ? package : QString();
}

bool AddGridProvenance(const QString& package, const std::array<std::uint8_t, 4>& mask,
                       double xll = 100.25)
{
    const QString path = QDir(package).filePath(QStringLiteral("run_manifest.json"));
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly)) return false;
    auto manifest = QJsonDocument::fromJson(input.readAll()).object();
    input.close();
    auto artifacts = manifest.value(QStringLiteral("artifacts")).toArray();
    const std::array<double, 4> depth{2, 0, 3, 4};
    nsktsh_solver_grid_v1 grid{};
    grid.struct_size = sizeof(grid); grid.parent_index = -1; grid.id = {"root", 4};
    grid.rows = 2; grid.columns = 2; grid.value_count = depth.size();
    grid.xll_corner = xll; grid.yll_corner = 200.5; grid.spacing_x = .5; grid.spacing_y = 2;
    grid.depth = depth.data(); grid.valid = mask.data();
    SolverGridProvenance provenance;
    if (!SolverGridProvenance::write(package, grid, QStringLiteral("local_cartesian_unspecified"),
            QStringLiteral("simulation_input_unspecified"), artifacts, provenance)) return false;
    manifest.insert(QStringLiteral("artifacts"), artifacts);
    return WriteBytes(path, QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}

} // namespace

class ResultDatasetTests : public QObject
{
    Q_OBJECT

private slots:
    void metadataAndCompatibleSeries();
    void aggregatesRemainStatic();
    void ambiguousSeriesDoNotReplaceCurrentPackage();
    void cacheIsSharedAndBounded();
    void everyRasterIsValidatedWithSmallCache();
    void standaloneMetadataDoesNotInventPhysicalTime();
    void cancellationPreservesAdmittedData_data();
    void cancellationPreservesAdmittedData();
    void byteBudgetControlsLruAndAdmissionMemory();
    void decodedShapeLimitRejectsBeforeAllocation();
    void streamingDecodeSupportsLongRowsAndTranspose();
    void adoptsWorkerDataWithoutMovingQObjects();
    void framePublicationRejectsStaleRequests();
    void indexedOrientationIsAuthoritative_data();
    void indexedOrientationIsAuthoritative();
    void coastalDiagnosticPackageDoesNotRequireEtaFrames();
    void staticClassificationDoesNotInferFromSubstrings();
    void runDiagnosticsFollowTransactionalAdmissionAndAdoption();
    void malformedRunDiagnosticsAreRejected_data();
    void malformedRunDiagnosticsAreRejected();
    void diagnosticsAreReverifiedAndCancellationPreservesResults();
    void decodedBytesMustMatchTheLedger_data();
    void decodedBytesMustMatchTheLedger();
    void growingFrameHashStopsAtTheAdmittedLength();
    void gridProvenanceOwnershipAndTransactionalAdoption();
};

void ResultDatasetTests::gridProvenanceOwnershipAndTransactionalAdoption()
{
    QTemporaryDir root;
    DatasetFixture field; field.id = QStringLiteral("state_eta");
    const QString package = WritePackage(root.path(), "owned-grid", {field});
    const QString alternative = WritePackage(root.path(), "alternative-grid", {field});
    const QString legacy = WritePackage(root.path(), "legacy-no-grid", {field});
    QVERIFY(AddGridProvenance(package, {1, 0, 1, 1}));
    QVERIFY(AddGridProvenance(alternative, {1, 1, 0, 1}, 300));
    ResultDataset source, target;
    QString error;
    QVERIFY(!source.gridProvenance());
    QVERIFY2(source.loadRunPackage(package, "owned-grid", &error), qPrintable(error));
    const auto geometry = source.gridProvenance();
    QVERIFY(geometry); QVERIFY(geometry->isValid());
    const auto mask = geometry->validMask();
    QVERIFY(mask);
    const std::vector<std::uint8_t> expectedMask{1, 0, 1, 1};
    QVERIFY(*mask == expectedMask);
    QCOMPARE(geometry->rows(), quint64{2}); QCOMPARE(geometry->columns(), quint64{2});
    QCOMPARE(geometry->xllCorner(), 100.25); QCOMPARE(geometry->yllCorner(), 200.5);
    QCOMPARE(geometry->spacingX(), .5); QCOMPARE(geometry->spacingY(), 2.0);

    const LoadControl cancelled{[] { return true; }, {}};
    QVERIFY(!source.loadRunPackage(alternative, "alternative-grid", &error, cancelled));
    QCOMPARE(source.gridProvenance(), geometry);
    QVERIFY(!source.loadRunPackage(alternative, "wrong-run-id", &error));
    QCOMPARE(source.gridProvenance(), geometry);
    QVERIFY(!source.loadSingleFile(root.filePath("missing.txt")));
    QCOMPARE(source.gridProvenance(), geometry);

    QVERIFY2(target.loadRunPackage(alternative, "alternative-grid", &error), qPrintable(error));
    const auto oldTarget = target.gridProvenance();
    QVERIFY(oldTarget); QCOMPARE(oldTarget->xllCorner(), 300.0);
    QVERIFY2(target.moveAdmittedDataFrom(source, &error), qPrintable(error));
    QCOMPARE(target.gridProvenance(), geometry);
    QVERIFY(!source.gridProvenance());
    QCOMPARE(target.gridProvenance()->validMask(), mask);
    QCOMPARE(oldTarget->xllCorner(), 300.0);

    for (const auto* relative : {"provenance/root-grid.json", "provenance/root.depth.f64le", "provenance/root.valid.u8"})
        QVERIFY(QFile::remove(QDir(package).filePath(QString::fromLatin1(relative))));
    QCOMPARE(target.gridProvenance(), geometry);
    QVERIFY(*mask == expectedMask);
    target.clear();
    QVERIFY(!target.gridProvenance());
    QCOMPARE(geometry->xllCorner(), 100.25); QVERIFY(*mask == expectedMask);

    QVERIFY2(target.loadRunPackage(alternative, "alternative-grid", &error), qPrintable(error));
    QVERIFY(target.gridProvenance());
    QVERIFY2(target.loadRunPackage(legacy, "legacy-no-grid", &error), qPrintable(error));
    QVERIFY(!target.gridProvenance());
    QVERIFY2(target.loadRunPackage(alternative, "alternative-grid", &error), qPrintable(error));
    const QString single = root.filePath("standalone.txt");
    QVERIFY(WriteBytes(single, "1 2\n3 4\n"));
    QVERIFY(target.loadSingleFile(single));
    QVERIFY(!target.gridProvenance());
    QVERIFY(*oldTarget->validMask() == std::vector<std::uint8_t>({1, 1, 0, 1}));
}

void ResultDatasetTests::decodedBytesMustMatchTheLedger_data()
{
    QTest::addColumn<bool>("restoreAfterDecode");
    QTest::newRow("rewrite-after-hash") << false;
    QTest::newRow("restore-original-after-decoding-replacement") << true;
}

void ResultDatasetTests::decodedBytesMustMatchTheLedger()
{
    QFETCH(bool, restoreAfterDecode);
    QTemporaryDir root;
    DatasetFixture original; original.id = QStringLiteral("state_eta");
    DatasetFixture changed = original; changed.matrix = "9 8\n7 6\n";
    QCOMPARE(original.matrix.size(), changed.matrix.size());
    const QString package = WritePackage(root.path(), "exact-frame", {original});
    const QString alternative = WritePackage(root.path(), "valid-alternative", {changed});
    QString error;
    ResultDataset positive, results;
    QVERIFY2(positive.loadRunPackage(alternative, "valid-alternative", &error), qPrintable(error));
    QCOMPARE(positive.frame("state_eta")->values.front(), 9.0);
    QVERIFY2(results.loadRunPackage(package, "exact-frame", &error), qPrintable(error));
    const auto retained = results.frame("state_eta");
    QVERIFY(retained); QCOMPARE(retained->values.front(), 1.0);
    const QString retainedSha = results.manifestSha256();
    const QString path = QDir(package).filePath("results/state_eta.txt");
    bool replaced = false, restored = false;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (!replaced && progress.phase == "frame_hash")
            replaced = WriteBytes(path, changed.matrix);
        else if (replaced && restoreAfterDecode && !restored && progress.phase == "frame_decode")
            restored = WriteBytes(path, original.matrix);
    }};
    QVERIFY(!results.loadRunPackage(package, "exact-frame", &error, control));
    QVERIFY(replaced); QCOMPARE(restored, restoreAfterDecode);
    QCOMPARE(results.runId(), QStringLiteral("exact-frame"));
    QCOMPARE(results.manifestSha256(), retainedSha);
    QCOMPARE(results.frame("state_eta"), retained);
    QCOMPARE(retained->values.front(), 1.0);
    QVERIFY(WriteBytes(path, original.matrix));
    QVERIFY2(results.loadRunPackage(package, "exact-frame", &error), qPrintable(error));
}

void ResultDatasetTests::growingFrameHashStopsAtTheAdmittedLength()
{
    QTemporaryDir root;
    DatasetFixture original; original.id = QStringLiteral("state_eta");
    original.matrix += QByteArray(200000 - original.matrix.size(), ' ');
    const QString package = WritePackage(root.path(), "growing-frame", {original});
    QString error;
    ResultDataset results;
    QVERIFY2(results.loadRunPackage(package, "growing-frame", &error), qPrintable(error));
    const auto request = results.frameReadRequest("state_eta");
    QVERIFY(request);
    const auto retained = results.frame("state_eta");
    int callbacks = 0;
    quint64 maximumReportedBytes = 0;
    bool appended = true;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase != "frame_hash") return;
        ++callbacks;
        maximumReportedBytes = qMax(maximumReportedBytes, progress.bytesCompleted);
        // Keep a regressed unbounded reader finite so this negative control
        // fails on its callback count instead of continuously growing a file.
        if (callbacks > 8) return;
        QFile file(request->path);
        appended = appended && file.open(QIODevice::WriteOnly | QIODevice::Append) &&
            file.write(QByteArray(LoadIo::ChunkBytes, ' ')) == LoadIo::ChunkBytes;
    }};
    QVERIFY(!ResultDataset::readFrame(*request, control));
    QVERIFY(appended); QCOMPARE(callbacks, 4);
    QCOMPARE(maximumReportedBytes, quint64{200000});
    QCOMPARE(results.frame("state_eta"), retained);
}

void ResultDatasetTests::runDiagnosticsFollowTransactionalAdmissionAndAdoption()
{
    QTemporaryDir root;
    DatasetFixture field;
    field.id = QStringLiteral("state_eta");
    const auto bytes = QByteArrayLiteral("{\"schema_version\":1,\"solver\":\"prepared-adaptive-dg-cpu\",\"initial_elements\":64,\"final_elements\":64,\"coarsened_parents\":0,\"max_cfl_observed\":null}");
    const QString package = WritePackage(root.path(), "with-diagnostics", {field}, bytes);
    ResultDataset source, target;
    QString error;
    QVERIFY2(source.loadRunPackage(package, {}, &error), qPrintable(error));
    QVERIFY(source.runDiagnostics().available());
    QCOMPARE(source.runDiagnostics().number("coarsened_parents"), std::optional<double>{0.0});
    QVERIFY(!source.runDiagnostics().number("max_cfl_observed"));
    QVERIFY(!source.runDiagnostics().number("maximum_elements"));
    QVERIFY2(target.moveAdmittedDataFrom(source, &error), qPrintable(error));
    QCOMPARE(target.runDiagnostics().number("initial_elements"), std::optional<double>{64.0});
    QVERIFY(!source.runDiagnostics().available());
    const auto saved = target.frame(0);
    const QString invalid = WritePackage(root.path(), "invalid-diagnostics", {field},
        QByteArrayLiteral("{\"schema_version\":1,\"final_elements\":-1}"));
    QVERIFY(!target.loadRunPackage(invalid, {}, &error));
    QCOMPARE(target.runId(), QStringLiteral("with-diagnostics"));
    QCOMPARE(target.frame(0), saved);
    QCOMPARE(target.runDiagnostics().number("initial_elements"), std::optional<double>{64.0});
    const QString future = WritePackage(root.path(), "future", {field},
        QByteArrayLiteral("{\"schema_version\":2,\"final_elements\":128}"));
    QVERIFY2(target.loadRunPackage(future, {}, &error), qPrintable(error));
    QVERIFY(!target.runDiagnostics().available());
    QVERIFY(target.runDiagnostics().unavailableReason.contains("not supported"));
    QVERIFY(target.loadRunPackage(package, {}, &error));
    const QString standalone = root.filePath("standalone.txt");
    QVERIFY(WriteBytes(standalone, "1 2\n3 4\n"));
    QVERIFY(target.loadSingleFile(standalone));
    QVERIFY(!target.runDiagnostics().available());
    QVERIFY(target.loadRunPackage(package, {}, &error));
    target.clear();
    QVERIFY(!target.runDiagnostics().available());
}

void ResultDatasetTests::malformedRunDiagnosticsAreRejected_data()
{
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("broken-json") << QByteArray("{");
    QTest::newRow("wrong-version-type") << QByteArray("{\"schema_version\":\"1\"}");
    QTest::newRow("fractional-count") << QByteArray("{\"schema_version\":1,\"mesh_epochs\":1.5}");
    QTest::newRow("string-measurement") << QByteArray("{\"schema_version\":1,\"max_cfl_observed\":\"0.2\"}");
    QTest::newRow("negative-cfl") << QByteArray("{\"schema_version\":1,\"max_cfl_observed\":-0.2}");
    QTest::newRow("duplicate-level") << QByteArray("{\"schema_version\":1,\"per_level_steps\":[{\"level_id\":\"root\",\"steps\":2},{\"level_id\":\"root\",\"steps\":4}]}");
    QTest::newRow("oversized") << QByteArray(RunDiagnostics::MaximumBytes + 1, ' ');
}

void ResultDatasetTests::malformedRunDiagnosticsAreRejected()
{
    QFETCH(QByteArray, bytes);
    QTemporaryDir root;
    DatasetFixture field;
    field.id = QStringLiteral("state_eta");
    const QString package = WritePackage(root.path(), "bad", {field}, bytes);
    ResultDataset result;
    QString error;
    QVERIFY(!result.loadRunPackage(package, {}, &error));
    QVERIFY2(error.contains("diagnostics", Qt::CaseInsensitive), qPrintable(error));
    QVERIFY(!result.isLoaded());
}

void ResultDatasetTests::diagnosticsAreReverifiedAndCancellationPreservesResults()
{
    QTemporaryDir root;
    DatasetFixture field;
    field.id = QStringLiteral("state_eta");
    const QByteArray original("{\"schema_version\":1,\"final_elements\":64}");
    const QString package = WritePackage(root.path(), "bound", {field}, original);
    const auto manifest = TerminalRunManifest::load(package, {});
    QVERIFY(manifest.isValid() && manifest.artifactsVerified());
    const QString path = manifest.artifactPath("diagnostics_summary");
    QByteArray changed = original;
    changed.replace("64", "65");
    QVERIFY(WriteBytes(path, changed));
    RunDiagnostics output;
    QString error;
    QVERIFY(!RunDiagnostics::load(manifest, output, &error));
    QVERIFY(error.contains("checksum"));
    QVERIFY(!output.available());
    QVERIFY(WriteBytes(path, original));
    ResultDataset result;
    QVERIFY(result.loadRunPackage(package, {}, &error));
    const auto saved = result.frame(0);
    bool cancelled = false;
    LoadControl control;
    control.cancelled = [&] { return cancelled; };
    control.progress = [&](const LoadProgress& progress) {
        if (progress.phase == QStringLiteral("run_diagnostics_read")) cancelled = true;
    };
    QVERIFY(!result.loadRunPackage(package, {}, &error, control));
    QVERIFY(cancelled);
    QCOMPARE(result.frame(0), saved);
    QCOMPARE(result.runDiagnostics().number("final_elements"), std::optional<double>{64.0});
}

void ResultDatasetTests::coastalDiagnosticPackageDoesNotRequireEtaFrames()
{
    QTemporaryDir root;
    QList<DatasetFixture> fields;
    const QStringList types{QStringLiteral("land_mask"), QStringLiteral("inundation_extent_mask"),
        QStringLiteral("maximum_inundation_depth"), QStringLiteral("time_of_maximum_inundation_depth"),
        QStringLiteral("maximum_inundation_speed"), QStringLiteral("first_inundation_arrival_time"),
        QStringLiteral("inundation_duration"), QStringLiteral("scientific_unreliable_region_mask")};
    for (const QString& type : types) {
        DatasetFixture field;
        field.id = type;
        field.type = type;
        field.timestep = 500;
        field.timeSeconds = 25.0;
        field.crs = QStringLiteral("EPSG:32654");
        field.datum = QStringLiteral("MSL");
        field.units = type.endsWith(QStringLiteral("mask")) ? QStringLiteral("1")
            : type == QStringLiteral("maximum_inundation_depth") ? QStringLiteral("m")
            : type == QStringLiteral("maximum_inundation_speed") ? QStringLiteral("m/s") : QStringLiteral("s");
        field.matrix = QByteArrayLiteral("0 1\n0 0\n");
        fields.append(field);
    }
    DatasetFixture secondArrival = fields.at(5);
    secondArrival.id = QStringLiteral("arrival-other-evidence");
    fields.append(secondArrival);
    const QString package = WritePackage(root.path(), QStringLiteral("reference-diagnostics"), fields);
    QVERIFY(!package.isEmpty());
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(package, {}, &error), qPrintable(error));
    QVERIFY(results.isLoaded());
    QCOMPARE(results.datasetCount(), 9);
    QCOMPARE(results.frameCount(), 0);
    QCOMPARE(results.defaultDatasetId(), QStringLiteral("maximum_inundation_depth"));
    QCOMPARE(results.frameReadRequest({})->datasetId, results.defaultDatasetId());
    QCOMPARE(results.cachedFrame({}), results.cachedFrame(results.defaultDatasetId()));
    QCOMPARE(results.frame(QString()), results.frame(results.defaultDatasetId()));
    QVERIFY(!results.frame(500));
    for (const auto& field : fields) {
        const auto metadata = results.datasetMetadata(field.id);
        QVERIFY(metadata.has_value());
        QVERIFY(metadata->isStatic());
        QCOMPARE(results.seriesDatasetIds(field.id), QStringList{field.id});
        const auto frame = results.frame(field.id);
        QVERIFY(frame);
        QCOMPARE(frame->value(0, 1), 0.0);
        QCOMPARE(frame->value(1, 0), 1.0);
    }
}

void ResultDatasetTests::staticClassificationDoesNotInferFromSubstrings()
{
    TerminalResultDataset metadata;
    metadata.datasetType = QStringLiteral("time_of_maximum_inundation_depth");
    QVERIFY(metadata.isStatic());
    QVERIFY(metadata.isAccumulated());
    QVERIFY(metadata.requiresInundationMask());
    QVERIFY(!metadata.isMask());
    QCOMPARE(metadata.displayName(), QStringLiteral("Time of maximum inundation depth"));
    metadata.datasetType = QStringLiteral("future_maximum_velocity_series");
    QVERIFY(!metadata.isStatic());
    QVERIFY(!metadata.isAccumulated());
    metadata.datasetType = QStringLiteral("wet_dry_mask");
    QVERIFY(metadata.isMask());
    QVERIFY(!metadata.isStatic());
    metadata.datasetType = QStringLiteral("scientific_unreliable_region_mask");
    QVERIFY(metadata.isMask());
    QVERIFY(metadata.isStatic());
    QVERIFY(!metadata.isAccumulated());
}

void ResultDatasetTests::metadataAndCompatibleSeries()
{
    QTemporaryDir root;
    DatasetFixture eta{QStringLiteral("state_eta")};
    DatasetFixture late{QStringLiteral("velocity-a"), QStringLiteral("x_velocity"), 20, 7.5,
                        QStringLiteral("m/s")};
    DatasetFixture early = late;
    early.id = QStringLiteral("velocity-z");
    early.timestep = 5;
    early.timeSeconds = 1.75;
    DatasetFixture differentUnits = early;
    differentUnits.id = QStringLiteral("velocity-other-units");
    differentUnits.units = QStringLiteral("cm/s");
    DatasetFixture differentCrs = early;
    differentCrs.id = QStringLiteral("velocity-other-crs");
    differentCrs.crs = QStringLiteral("EPSG:4326");
    DatasetFixture differentDatum = early;
    differentDatum.id = QStringLiteral("velocity-other-datum");
    differentDatum.datum = QStringLiteral("MSL");
    DatasetFixture differentShape = early;
    differentShape.id = QStringLiteral("velocity-other-shape");
    differentShape.rows = 1;
    differentShape.matrix = QByteArray("9 10\n");
    const QString package = WritePackage(root.path(), QStringLiteral("metadata"),
        {late, eta, differentUnits, differentCrs, differentDatum, differentShape, early});
    QVERIFY(!package.isEmpty());
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(package, QStringLiteral("metadata"), &error), qPrintable(error));
    const auto metadata = results.datasetMetadata(late.id);
    QVERIFY(metadata.has_value());
    QCOMPARE(metadata->id, late.id);
    QCOMPARE(metadata->artifactId, late.id);
    QCOMPARE(metadata->datasetType, late.type);
    QCOMPARE(metadata->timestep, late.timestep);
    QCOMPARE(metadata->timeSeconds, late.timeSeconds);
    QCOMPARE(metadata->units, late.units);
    QCOMPARE(metadata->horizontalCrs, late.crs);
    QCOMPARE(metadata->verticalDatum, late.datum);
    QCOMPARE(metadata->rows, quint64{2});
    QCOMPARE(metadata->columns, quint64{2});
    QCOMPARE(metadata->sha256, Sha256(late.matrix));
    QCOMPARE(results.seriesDatasetIds(late.id), QStringList({early.id, late.id}));
    QCOMPARE(results.seriesDatasetIds(early.id), QStringList({early.id, late.id}));
    QCOMPARE(results.seriesDatasetIds(differentUnits.id), QStringList({differentUnits.id}));
    QVERIFY(!results.datasetMetadata(QStringLiteral("missing")).has_value());
    QVERIFY(results.seriesDatasetIds(QStringLiteral("missing")).isEmpty());
    results.clear();
    QVERIFY(!results.datasetMetadata(late.id).has_value());
    QVERIFY(results.seriesDatasetIds(late.id).isEmpty());
}

void ResultDatasetTests::aggregatesRemainStatic()
{
    QTemporaryDir root;
    DatasetFixture eta{QStringLiteral("state_eta")};
    DatasetFixture maximum1{QStringLiteral("maximum-1"),
                            QStringLiteral("maximum_water_surface_elevation"), 10, 5.0};
    DatasetFixture maximum2 = maximum1;
    maximum2.id = QStringLiteral("maximum-2");
    maximum2.timestep = 20;
    maximum2.timeSeconds = 10.0;
    DatasetFixture bathy1{QStringLiteral("bathy-1"), QStringLiteral("bathymetry_depth")};
    DatasetFixture bathy2 = bathy1;
    bathy2.id = QStringLiteral("bathy-2");
    DatasetFixture segment1 = maximum1;
    segment1.id = QStringLiteral("segment-1");
    segment1.type = QStringLiteral("segment_maximum_water_surface_elevation");
    DatasetFixture segment2 = segment1;
    segment2.id = QStringLiteral("segment-2");
    segment2.timestep = 20;
    segment2.timeSeconds = 10.0;
    const QString package = WritePackage(root.path(), QStringLiteral("static"),
                                         {eta, maximum1, maximum2, bathy1, bathy2, segment1, segment2});
    QVERIFY(!package.isEmpty());
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(package, QStringLiteral("static"), &error), qPrintable(error));
    QCOMPARE(results.seriesDatasetIds(maximum1.id), QStringList({maximum1.id}));
    QCOMPARE(results.seriesDatasetIds(maximum2.id), QStringList({maximum2.id}));
    QCOMPARE(results.seriesDatasetIds(bathy1.id), QStringList({bathy1.id}));
    QCOMPARE(results.seriesDatasetIds(bathy2.id), QStringList({bathy2.id}));
    QCOMPARE(results.seriesDatasetIds(segment1.id), QStringList({segment1.id}));
    QCOMPARE(results.seriesDatasetIds(segment2.id), QStringList({segment2.id}));
}

void ResultDatasetTests::ambiguousSeriesDoNotReplaceCurrentPackage()
{
    QTemporaryDir root;
    DatasetFixture eta{QStringLiteral("state_eta")};
    const QString initial = WritePackage(root.path(), QStringLiteral("initial"), {eta});
    QVERIFY(!initial.isEmpty());
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(initial, QStringLiteral("initial"), &error), qPrintable(error));
    const auto retained = results.frame(0);
    DatasetFixture first{QStringLiteral("u-first"), QStringLiteral("x_velocity"), 10, 5.0,
                         QStringLiteral("m/s")};
    DatasetFixture duplicate = first;
    duplicate.id = QStringLiteral("u-duplicate");
    const QString duplicated = WritePackage(root.path(), QStringLiteral("duplicate"),
                                             {eta, first, duplicate});
    QVERIFY(!duplicated.isEmpty());
    QVERIFY(!results.loadRunPackage(duplicated, QStringLiteral("duplicate"), &error));
    QVERIFY(error.contains(QStringLiteral("duplicate timesteps")));
    QCOMPARE(results.runId(), QStringLiteral("initial"));
    QCOMPARE(results.frame(0), retained);

    duplicate.timestep = 20;
    duplicate.timeSeconds = 4.0;
    const QString backwards = WritePackage(root.path(), QStringLiteral("backwards"),
                                            {eta, first, duplicate});
    QVERIFY(!backwards.isEmpty());
    QVERIFY(!results.loadRunPackage(backwards, QStringLiteral("backwards"), &error));
    QVERIFY(error.contains(QStringLiteral("non-increasing physical time")));
    QCOMPARE(results.runId(), QStringLiteral("initial"));
    QCOMPARE(results.frame(0), retained);
}

void ResultDatasetTests::cacheIsSharedAndBounded()
{
    QTemporaryDir root;
    const QList<DatasetFixture> fixtures{
        {QStringLiteral("state_eta")},
        {QStringLiteral("eta-10"), QStringLiteral("water_surface_elevation"), 10, 2.5},
        {QStringLiteral("eta-20"), QStringLiteral("water_surface_elevation"), 20, 5.0}};
    const QString package = WritePackage(root.path(), QStringLiteral("cache"), fixtures);
    QVERIFY(!package.isEmpty());
    ResultDataset results;
    results.setCacheCapacity(1);
    QString error;
    QVERIFY2(results.loadRunPackage(package, QStringLiteral("cache"), &error), qPrintable(error));
    auto first = results.frame(0);
    QVERIFY(first != nullptr);
    QCOMPARE(results.frame(QStringLiteral("state_eta")), first);
    std::weak_ptr<FrameData> evicted = first;
    first.reset();
    auto second = results.frame(QStringLiteral("eta-10"));
    QVERIFY(second != nullptr);
    QVERIFY(evicted.expired());
    QCOMPARE(results.frame(10), second);
    evicted = second;
    second.reset();
    QVERIFY(results.frame(20) != nullptr);
    QVERIFY(evicted.expired());
    QCOMPARE(results.cacheCapacity(), 1);
    QCOMPARE(results.frameCount(), 3);
    QCOMPARE(results.timesteps(), QList<int>({0, 10, 20}));
}

void ResultDatasetTests::everyRasterIsValidatedWithSmallCache()
{
    QTemporaryDir root;
    DatasetFixture eta{QStringLiteral("state_eta")};
    DatasetFixture malformed{QStringLiteral("a-corrupt"), QStringLiteral("x_velocity"), 0, 0.0,
                             QStringLiteral("m/s")};
    malformed.matrix = QByteArray("1 invalid\n3 4\n");
    const QString package = WritePackage(root.path(), QStringLiteral("invalid"), {eta, malformed});
    QVERIFY(!package.isEmpty());
    ResultDataset results;
    results.setCacheCapacity(1);
    QString error;
    QVERIFY(!results.loadRunPackage(package, QStringLiteral("invalid"), &error));
    QVERIFY(error.contains(QStringLiteral("numeric or shape validation")));
    QVERIFY(!results.isLoaded());
}

void ResultDatasetTests::standaloneMetadataDoesNotInventPhysicalTime()
{
    QTemporaryDir root;
    const QString valid = QDir(root.path()).filePath(QStringLiteral("field.txt"));
    const QString invalid = QDir(root.path()).filePath(QStringLiteral("invalid.txt"));
    QVERIFY(WriteBytes(valid, QByteArray("1 2\n3 4\n")));
    QVERIFY(WriteBytes(invalid, QByteArray("1 NaN\n3 4\n")));
    ResultDataset results;
    QVERIFY(results.loadSingleFile(valid));
    const auto metadata = results.datasetMetadata(QStringLiteral("single-file"));
    QVERIFY(metadata.has_value());
    QVERIFY(std::isnan(metadata->timeSeconds));
    QCOMPARE(metadata->units, QStringLiteral("unknown"));
    QCOMPARE(metadata->rows, quint64{2});
    QCOMPARE(metadata->columns, quint64{2});
    QCOMPARE(results.seriesDatasetIds(metadata->id), QStringList({metadata->id}));
    const auto retained = results.frame(0);
    QVERIFY(!results.loadSingleFile(invalid));
    QCOMPARE(results.frame(0), retained);
    QCOMPARE(results.datasetCount(), 1);
}

void ResultDatasetTests::cancellationPreservesAdmittedData_data()
{
    QTest::addColumn<QString>("phase");
    for (const QString& phase : {QStringLiteral("manifest_read"), QStringLiteral("artifact_hash"),
                                 QStringLiteral("index_read"), QStringLiteral("frame_hash"),
                                 QStringLiteral("frame_decode")}) {
        QTest::newRow(qPrintable(phase)) << phase;
    }
}

void ResultDatasetTests::cancellationPreservesAdmittedData()
{
    QFETCH(QString, phase);
    QTemporaryDir root;
    DatasetFixture eta{QStringLiteral("state_eta")};
    const QString initial = WritePackage(root.path(), QStringLiteral("before-cancel"), {eta});
    QVERIFY(!initial.isEmpty());
    eta.rows = 40000;
    eta.matrix = QByteArray("1 2\n").repeated(eta.rows);
    const QString large = WritePackage(root.path(), QStringLiteral("cancel-load"), {eta});
    QVERIFY(!large.isEmpty());
    ResultDataset results;
    QString error;
    QVERIFY2(results.loadRunPackage(initial, QStringLiteral("before-cancel"), &error), qPrintable(error));
    const auto retained = results.frame(0);
    bool cancelled = false;
    bool callbackReached = false;
    quint64 previousBytes = 0;
    bool monotonicBytes = true;
    const LoadControl control{
        [&] { return cancelled; },
        [&](const LoadProgress& progress) {
            monotonicBytes = monotonicBytes && progress.bytesCompleted >= previousBytes;
            previousBytes = progress.bytesCompleted;
            if (progress.phase == phase) {
                callbackReached = true;
                cancelled = true;
            }
        }};
    QVERIFY(!results.loadRunPackage(large, QStringLiteral("cancel-load"), &error, control));
    QVERIFY(callbackReached);
    QVERIFY(monotonicBytes);
    QVERIFY(error.contains(QStringLiteral("cancelled")));
    QCOMPARE(results.runId(), QStringLiteral("before-cancel"));
    QCOMPARE(results.frame(0), retained);
    QCOMPARE(results.datasetMetadata(QStringLiteral("state_eta"))->rows, quint64{2});
    QCOMPARE(results.loadStatistics().decodedDatasets, quint64{1});
}

void ResultDatasetTests::byteBudgetControlsLruAndAdmissionMemory()
{
    QTemporaryDir root;
    QList<DatasetFixture> fixtures;
    constexpr quint64 frameBytes = 128ULL * 256ULL * sizeof(double);
    const QByteArray row = QByteArray("1 ").repeated(255) + QByteArray("1\n");
    for (int position = 0; position < 16; ++position) {
        DatasetFixture fixture{position == 0 ? QStringLiteral("state_eta")
                                             : QStringLiteral("eta-%1").arg(position),
                               QStringLiteral("water_surface_elevation"),
                               static_cast<quint64>(position), static_cast<double>(position) * 0.25};
        fixture.rows = 128;
        fixture.columns = 256;
        fixture.matrix = row.repeated(fixture.rows);
        fixtures.append(fixture);
    }
    const QString package = WritePackage(root.path(), QStringLiteral("bounded-bytes"), fixtures);
    QVERIFY(!package.isEmpty());
    ResultDataset results;
    results.setCacheCapacity(50);
    results.setCacheByteBudget(2 * frameBytes);
    QString error;
    quint64 finalBytes = 0;
    quint64 finalTotal = 0;
    quint64 finalDatasets = 0;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        finalBytes = progress.bytesCompleted;
        finalTotal = progress.bytesTotal;
        finalDatasets = progress.datasetsCompleted;
    }};
    QVERIFY2(results.loadRunPackage(package, QStringLiteral("bounded-bytes"), &error, control), qPrintable(error));
    const auto statistics = results.loadStatistics();
    QCOMPARE(statistics.decodedDatasets, quint64{16});
    QCOMPARE(statistics.peakFrameBytes, frameBytes);
    QCOMPARE(statistics.peakDecodedBytes, 2 * frameBytes);
    QCOMPARE(statistics.retainedCacheBytes, 2 * frameBytes);
    QCOMPARE(results.cachedBytes(), 2 * frameBytes);
    QCOMPARE(statistics.bytesRead, finalBytes);
    QCOMPARE(finalBytes, finalTotal);
    QCOMPARE(finalDatasets, quint64{16});
    auto initial = results.frame(0);
    std::weak_ptr<FrameData> initialWeak = initial;
    initial.reset();
    QVERIFY(results.frame(1) != nullptr);
    QVERIFY(results.frame(2) != nullptr);
    QVERIFY(initialWeak.expired());
    QVERIFY(results.cachedBytes() <= results.cacheByteBudget());
    results.setCacheByteBudget(frameBytes - 1);
    QCOMPARE(results.cachedBytes(), quint64{0});
    auto uncached = results.frame(0);
    QVERIFY(uncached != nullptr);
    QCOMPARE(results.cachedBytes(), quint64{0});
    std::weak_ptr<FrameData> uncachedWeak = uncached;
    uncached.reset();
    QVERIFY(uncachedWeak.expired());

    ResultDataset smallBudget;
    smallBudget.setCacheByteBudget(frameBytes - 1);
    QVERIFY2(smallBudget.loadRunPackage(package, QStringLiteral("bounded-bytes"), &error), qPrintable(error));
    QCOMPARE(smallBudget.loadStatistics().decodedDatasets, quint64{16});
    QCOMPARE(smallBudget.loadStatistics().peakDecodedBytes, frameBytes);
    QCOMPARE(smallBudget.loadStatistics().retainedCacheBytes, quint64{0});
}

void ResultDatasetTests::decodedShapeLimitRejectsBeforeAllocation()
{
    QTemporaryDir root;
    DatasetFixture eta{QStringLiteral("state_eta")};
    const QString initial = WritePackage(root.path(), QStringLiteral("before-limit"), {eta});
    QVERIFY(!initial.isEmpty());
    eta.rows = std::numeric_limits<int>::max();
    eta.columns = std::numeric_limits<int>::max();
    const QString huge = WritePackage(root.path(), QStringLiteral("huge-shape"), {eta});
    QVERIFY(!huge.isEmpty());
    ResultDataset results;
    results.setMaximumFrameBytes(64);
    QString error;
    QVERIFY2(results.loadRunPackage(initial, QStringLiteral("before-limit"), &error), qPrintable(error));
    const auto retained = results.frame(0);
    bool decodeStarted = false;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase == QStringLiteral("frame_decode")) decodeStarted = true;
    }};
    QVERIFY(!results.loadRunPackage(huge, QStringLiteral("huge-shape"), &error, control));
    QVERIFY(error.contains(QStringLiteral("decoded frame byte limit")));
    QVERIFY(!decodeStarted);
    QCOMPARE(results.frame(0), retained);
    QCOMPARE(results.runId(), QStringLiteral("before-limit"));
}

void ResultDatasetTests::streamingDecodeSupportsLongRowsAndTranspose()
{
    QTemporaryDir root;
    DatasetFixture wide{QStringLiteral("state_eta")};
    wide.rows = 2;
    wide.columns = 40000;
    const QByteArray row = QByteArray("1 ").repeated(wide.columns - 1) + QByteArray("2\r\n");
    wide.matrix = row.repeated(wide.rows);
    const QString package = WritePackage(root.path(), QStringLiteral("wide"), {wide});
    QVERIFY(!package.isEmpty());
    ResultDataset results;
    results.setExpectedGridDims(wide.columns, wide.rows);
    QString error;
    QVERIFY2(results.loadRunPackage(package, QStringLiteral("wide"), &error), qPrintable(error));
    const auto frame = results.frame(0);
    QVERIFY(frame != nullptr);
    QCOMPARE(frame->rows, 40000);
    QCOMPARE(frame->cols, 2);
    QCOMPARE(frame->values.size(), std::size_t{80000});
    QCOMPARE(frame->value(39999, 0), 2.0);
    QCOMPARE(frame->value(39999, 1), 2.0);
    QCOMPARE(frame->minVal, 1.0);
    QCOMPARE(frame->maxVal, 2.0);
    QCOMPARE(results.loadStatistics().peakFrameBytes, quint64{80000} * sizeof(double));
}

void ResultDatasetTests::adoptsWorkerDataWithoutMovingQObjects()
{
    QTemporaryDir root;
    DatasetFixture eta{QStringLiteral("state_eta")};
    const QString initial = WritePackage(root.path(), QStringLiteral("old-target"), {eta});
    eta.matrix = QByteArray("5 6\n7 8\n");
    const QString package = WritePackage(root.path(), QStringLiteral("worker-target"), {eta});
    QVERIFY(!initial.isEmpty());
    QVERIFY(!package.isEmpty());
    ResultDataset destination;
    QString error;
    QVERIFY2(destination.loadRunPackage(initial, QStringLiteral("old-target"), &error), qPrintable(error));
    QThread* const destinationThread = destination.thread();
    QSemaphore ready;
    QSemaphore consumed;
    ResultDataset* source = nullptr;
    bool loaded = false;
    QString workerError;
    const std::unique_ptr<QThread> worker(QThread::create([&] {
        ResultDataset candidate;
        loaded = candidate.loadRunPackage(package, QStringLiteral("worker-target"), &workerError);
        source = &candidate;
        ready.release();
        consumed.acquire();
    }));
    worker->start();
    ready.acquire();
    const bool correctSourceOwner = source->thread() == worker.get();
    const auto admittedFrame = source->frame(0);
    const bool adopted = loaded && destination.moveAdmittedDataFrom(*source, &error);
    const bool emptied = !source->isLoaded() && source->cachedBytes() == 0;
    const bool sourceOwnerPreserved = source->thread() == worker.get();
    consumed.release();
    QVERIFY(worker->wait(10000));
    QVERIFY2(loaded, qPrintable(workerError));
    QVERIFY(correctSourceOwner);
    QVERIFY2(adopted, qPrintable(error));
    QVERIFY(emptied);
    QVERIFY(sourceOwnerPreserved);
    QCOMPARE(destination.thread(), destinationThread);
    QCOMPARE(destination.runId(), QStringLiteral("worker-target"));
    QCOMPARE(destination.frame(0), admittedFrame);
    QCOMPARE(destination.frame(0)->values.front(), 5.0);
}

void ResultDatasetTests::framePublicationRejectsStaleRequests()
{
    QTemporaryDir root;
    DatasetFixture eta{QStringLiteral("state_eta")};
    const QString package = WritePackage(root.path(), QStringLiteral("frame-publish"), {eta});
    QVERIFY(!package.isEmpty());
    ResultDataset results;
    results.setCacheByteBudget(0);
    QString error;
    QVERIFY2(results.loadRunPackage(package, QStringLiteral("frame-publish"), &error), qPrintable(error));
    QVERIFY(results.cachedFrame(eta.id) == nullptr);
    const auto request = results.frameReadRequest(eta.id);
    QVERIFY(request.has_value());
    const auto decoded = ResultDataset::readFrame(*request);
    QVERIFY(decoded != nullptr);
    QVERIFY(results.cachedFrame(eta.id) == nullptr);
    QVERIFY2(results.publishFrame(*request, decoded, &error), qPrintable(error));
    QCOMPARE(results.cachedBytes(), quint64{0});
    results.setCacheByteBudget(32);
    QVERIFY2(results.publishFrame(*request, decoded, &error), qPrintable(error));
    QCOMPARE(results.cachedFrame(eta.id), decoded);
    results.clear();
    QVERIFY(!results.publishFrame(*request, decoded, &error));
    QVERIFY(error.contains(QStringLiteral("stale")));
    QVERIFY(results.cachedFrame(eta.id) == nullptr);
    QVERIFY(!results.frameReadRequest(eta.id).has_value());
}

void ResultDatasetTests::indexedOrientationIsAuthoritative_data()
{
    QTest::addColumn<bool>("withGrid");
    QTest::addColumn<int>("yCount");
    QTest::newRow("square-with-grid") << true << 2;
    QTest::newRow("square-without-grid") << false << 2;
    QTest::newRow("rectangular-with-grid") << true << 3;
    QTest::newRow("rectangular-without-grid") << false << 3;
}

void ResultDatasetTests::indexedOrientationIsAuthoritative()
{
    QFETCH(bool, withGrid);
    QFETCH(int, yCount);
    QTemporaryDir root;
    // Each file row is x; values within it are northern-to-southern y indices.
    // Distinct off-diagonal values catch the ambiguous square-grid case.
    DatasetFixture eta{QStringLiteral("state_eta")};
    eta.rows = 2;
    eta.columns = yCount;
    eta.matrix = yCount == 2 ? QByteArray("1 2\n11 12\n")
                            : QByteArray("1 2 3\n11 12 13\n");
    const QString package = WritePackage(root.path(), QStringLiteral("orientation"), {eta});
    QVERIFY(!package.isEmpty());
    ResultDataset results;
    if (withGrid) results.setExpectedGridDims(yCount, 2);
    QString error;
    QVERIFY2(results.loadRunPackage(package, QStringLiteral("orientation"), &error), qPrintable(error));
    const auto frame = results.frame(0);
    QVERIFY(frame);
    QCOMPARE(frame->rows, yCount);
    QCOMPARE(frame->cols, 2);
    for (int y = 0; y < yCount; ++y) {
        QCOMPARE(frame->value(y, 0), static_cast<double>(y + 1));
        QCOMPARE(frame->value(y, 1), static_cast<double>(y + 11));
    }
    const auto request = results.frameReadRequest(eta.id);
    QVERIFY(request && request->transposeToRowMajor);
    const auto reread = ResultDataset::readFrame(*request);
    QVERIFY(reread);
    QCOMPARE(reread->values, frame->values);
    QCOMPARE(results.datasetMetadata(eta.id)->rows, quint64{2});
    QCOMPARE(results.datasetMetadata(eta.id)->columns, static_cast<quint64>(yCount));

    // An unindexed matrix keeps its literal row-major layout when no grid is
    // available; it must not silently acquire the package orientation.
    const QString single = QDir(root.path()).filePath(QStringLiteral("unindexed.txt"));
    QVERIFY(WriteBytes(single, eta.matrix));
    ResultDataset standalone;
    QVERIFY(standalone.loadSingleFile(single));
    const auto raw = standalone.frame(0);
    QCOMPARE(raw->rows, 2);
    QCOMPARE(raw->cols, yCount);
    QCOMPARE(raw->value(0, 1), 2.0);
}

QTEST_GUILESS_MAIN(ResultDatasetTests)
#include "ResultDatasetTests.moc"
