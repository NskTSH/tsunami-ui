#include "model/PreparedDomain.h"
#include "model/PreparedResultGeometry.h"
#include "model/ResultDataset.h"
#include "model/RunLifecycleControl.h"
#include "model/RunRequest.h"
#include "model/ScenarioDocument.h"
#include "model/TerminalRunManifest.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <optional>

namespace {

QString simulator;
QString evidenceRoot;
constexpr qint64 MaximumEvidenceBytes = 16LL * 1024LL * 1024LL;

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readBytes(const QString& path, const qint64 limit = MaximumEvidenceBytes)
{
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink() || info.size() <= 0 || info.size() > limit) return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto bytes = file.read(limit + 1);
    return file.error() == QFile::NoError && bytes.size() == info.size() && file.atEnd() ? bytes : QByteArray{};
}

QJsonObject readObject(const QString& path)
{
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(readBytes(path, TerminalRunManifest::MaximumDocumentBytes), &error);
    return error.error == QJsonParseError::NoError && document.isObject() ? document.object() : QJsonObject{};
}

QString hash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QProcessEnvironment processEnvironment()
{
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto& key : environment.keys()) {
        if (key.startsWith(QLatin1String("TSUNAMI_")) || key.startsWith(QLatin1String("NSKTSH_")))
            environment.remove(key);
    }
    environment.insert("OMP_NUM_THREADS", "1");
    return environment;
}

struct CommandResult
{
    bool completed = false;
    int exitCode = -1;
    QString output;
    QString description;
    bool succeeded() const { return completed && exitCode == 0; }
};

CommandResult invoke(const QStringList& arguments, const QString& directory)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.setProcessEnvironment(processEnvironment());
    process.start(simulator, arguments);
    CommandResult result;
    if (!process.waitForStarted(5000)) result.output = process.errorString();
    else if (!process.waitForFinished(55000)) {
        process.kill();
        process.waitForFinished(5000);
        result.output = QStringLiteral("Command exceeded its 55-second test bound.\n") + QString::fromUtf8(process.readAll());
    } else {
        result.completed = process.exitStatus() == QProcess::NormalExit;
        result.exitCode = process.exitCode();
        result.output = QString::fromUtf8(process.readAll());
    }
    result.description = QStringLiteral("Exit %1, completed=%2.\nArguments: %3\n%4")
        .arg(result.exitCode).arg(result.completed).arg(arguments.join(QLatin1Char(' ')), result.output.left(16000));
    return result;
}

QByteArray grid(const bool hierarchy, const bool flatBasin = false)
{
    QByteArray bytes = hierarchy
        ? "ncols 10\nnrows 10\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n"
        : "ncols 8\nnrows 4\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n";
    for (int row = 0; row < (hierarchy ? 10 : 4); ++row) {
        if (hierarchy) bytes += "-2 -2 -2 -2 -2 -2 -2 -2 -2 -2\n";
        else bytes += flatBasin ? "-1 -1 -1 -1 -1 -1 -1 -1\n" : "-1 -1 -0.8 -0.4 -0.05 0.05 0.2 0.4\n";
    }
    return bytes;
}

QByteArray definition(const bool hierarchy)
{
    const auto level = [](const char* id, const char* parent, int row, int column, int rows, int columns) {
        return QJsonObject{{"id", QLatin1String(id)}, {"parent", QLatin1String(parent)}, {"row", row},
            {"column", column}, {"rows", rows}, {"columns", columns}, {"ratio", 2}};
    };
    const auto levels = hierarchy ? QJsonArray{
        level("child_a", "root", 1, 1, 3, 3), level("grandchild", "child_a", 1, 1, 2, 2),
        level("child_b", "root", 6, 6, 2, 2)} : QJsonArray{};
    return QJsonDocument(QJsonObject{{"schema_version", 1}, {"levels", levels}, {"adaptation", QJsonObject{
        {"enabled", false}, {"max_passes", 12}, {"max_triangles", 10000},
        {"coast_band_m", 0.0}, {"slope_threshold", 0.0}, {"target_size", 0.0}}}}).toJson();
}

struct Fixture
{
    QTemporaryDir temporary;
    QDir root;
    std::optional<PreparedDomain> prepared;
    QString error;

    bool prepare(const QString& name, const bool hierarchy, const bool flatBasin = false)
    {
        if (!temporary.isValid()) { error = "Cannot create test directory"; return false; }
        const QString retained = evidenceRoot.isEmpty() ? QString() : QDir(evidenceRoot).filePath(name);
        if (!retained.isEmpty() && QFileInfo::exists(retained)) {
            error = "Evidence destinations must be fresh: " + retained; return false;
        }
        root = QDir(QDir(retained.isEmpty() ? temporary.path() : retained).filePath(QString::fromUtf8("накат и меш")));
        if (!QDir().mkpath(root.path())) { error = "Cannot create fixture directory"; return false; }
        const auto input = root.filePath(QString::fromUtf8("батиметрия.asc"));
        const auto output = root.filePath("prepared");
        if (!writeBytes(input, grid(hierarchy, flatBasin))) { error = "Cannot write synthetic terrain"; return false; }
        QStringList arguments{"prepare-domain", "--input", input, "--output-dir", output,
            "--crs", "EPSG:32654", "--vertical-datum", "MSL", "--mesh"};
        // An explicit definition binds the native mesh through prepared-domain
        // V2 even when DG has no nested grids or preparation-time refinement.
        const auto path = root.filePath("hierarchy-definition.json");
        if (!writeBytes(path, definition(hierarchy))) { error = "Cannot write hierarchy definition"; return false; }
        arguments.append({"--definition", path});
        const auto command = invoke(arguments, root.path());
        if (!command.succeeded()) { error = command.description; return false; }
        prepared = PreparedDomain::load(QDir(output).filePath("prepared-domain.json"), &error);
        if (prepared && prepared->schemaVersion != 2) {
            error = "Explicit preparation must produce the verified V2 domain contract";
            return false;
        }
        return prepared.has_value();
    }

    std::optional<RunRequest> request(const QString& name, const RunupScenarioOptions& options,
                                    const int snapshotInterval = 10)
    {
        auto configuration = prepared->buildRunupConfiguration(options, &error);
        if (!configuration) return {};
        RunRequest request;
        request.runId = name;
        request.requestDirectory = root.filePath(name + "-request");
        request.packageDirectory = root.filePath(name + "-output");
        request.inputMode = RunInputMode::CanonicalConfig;
        request.canonicalConfigPath = root.filePath(name + QString::fromUtf8("-сценарий.json"));
        request.toolchain = {simulator, simulator, simulator};
        // The dispatcher is not launched by this test: the public runner CLI
        // below is the actual native controller, using the UI request contract.
        request.dispatcherExecutable = simulator;
        request.minimumFreeBytes = 1;
        request.maximumStagingBytes = 64ULL * 1024ULL * 1024ULL;
        request.maximumMemoryBytes = 512ULL * 1024ULL * 1024ULL;
        request.hardTimeoutSeconds = 50;
        auto output = configuration->value("output").toObject();
        output.insert("directory", request.packageDirectory);
        output.insert("run_id", request.runId);
        output.insert("snapshot_interval_steps", snapshotInterval);
        configuration->insert("output", output);
        ScenarioDocument scenario;
        if (!QDir().mkpath(request.requestDirectory) ||
            !scenario.setConfiguration(*configuration, &error) ||
            !scenario.save(request.canonicalConfigPath, &error) ||
            !request.applyEffectiveConfiguration(*configuration, &error)) return {};
        error = request.validate();
        if (!error.isEmpty() || !request.persist(&error) || !request.stageCanonicalConfig(&error)) return {};
        error = request.validateForDispatch();
        if (!error.isEmpty()) return {};
        return request;
    }
};

RunupScenarioOptions hierarchyOptions()
{
    RunupScenarioOptions options;
    options.solverId = "prepared-hierarchy-fv-cpu";
    options.hierarchyTimeStepping = "local";
    options.steps = 10;
    options.stepSeconds = .0005;
    options.sourceLicense = "synthetic-test-only";
    options.waveEnabled = true;
    options.waveCenterX = 2.5;
    options.waveCenterY = 7.5;
    options.waveSemiAxisX = 2.0;
    options.waveSemiAxisY = 2.0;
    options.waveAmplitude = .05;
    return options;
}

RunupScenarioOptions dgOptions(const bool dynamic)
{
    RunupScenarioOptions options;
    options.solverId = "prepared-adaptive-dg-cpu";
    options.steps = 100;
    options.stepSeconds = .02;
    options.maxCfl = .2;
    options.sourceLicense = "synthetic-test-only";
    options.waveEnabled = true;
    options.waveCenterX = 3.0;
    options.waveCenterY = 1.5;
    options.waveSemiAxisX = 1.8;
    options.waveSemiAxisY = 3.0;
    options.waveAmplitude = .6;
    options.dynamicAdaptation = dynamic;
    options.adaptationIntervalSteps = 10;
    options.maximumRefinementLevels = 2;
    options.maximumElements = 1000;
    options.refineThreshold = .03;
    options.coarsenThreshold = .005;
    options.refineWetFront = true;
    return options;
}

const TerminalArtifact* artifact(const TerminalRunManifest& manifest, const QString& id)
{
    const auto found = std::find_if(manifest.artifacts().cbegin(), manifest.artifacts().cend(),
        [&](const auto& candidate) { return candidate.id == id; });
    return found == manifest.artifacts().cend() ? nullptr : &*found;
}

double frameDifference(const FrameData& left, const FrameData& right)
{
    if (left.rows != right.rows || left.cols != right.cols || left.values.size() != right.values.size()) return -1.0;
    double difference = 0.0;
    for (std::size_t n = 0; n < left.values.size(); ++n) {
        if (!std::isfinite(left.values[n]) || !std::isfinite(right.values[n])) return -1.0;
        difference = std::max(difference, std::abs(left.values[n] - right.values[n]));
    }
    return difference;
}

std::optional<QVector<QVector<double>>> numericCsv(const QString& path, const int columns)
{
    const auto bytes = readBytes(path);
    if (bytes.isEmpty()) return {};
    const auto lines = bytes.split('\n');
    if (lines.isEmpty() || lines.front().trimmed().split(',').size() != columns) return {};
    QVector<QVector<double>> result;
    for (qsizetype n = 1; n < lines.size(); ++n) {
        const auto line = lines.at(n).trimmed();
        if (line.isEmpty()) continue;
        const auto tokens = line.split(',');
        if (tokens.size() != columns) return {};
        QVector<double> values;
        values.reserve(columns);
        for (const auto& token : tokens) {
            bool valid = false;
            const double value = token.toDouble(&valid);
            if (!valid || !std::isfinite(value)) return {};
            values.push_back(value);
        }
        result.push_back(std::move(values));
    }
    return result.isEmpty() ? std::nullopt : std::optional{std::move(result)};
}

} // namespace

class DynamicRunupWorkflowTests : public QObject
{
    Q_OBJECT
private slots:
    void localHierarchyAdvancesEveryLevel();
    void adaptiveAndFixedDgWetInitiallyDryTerrain();
    void adaptiveDgCoarsensAfterPulsePropagation();
    void boundInputTamperingIsRejected_data();
    void boundInputTamperingIsRejected();
    void runningNativeDgCanBeCancelled();
};

void DynamicRunupWorkflowTests::localHierarchyAdvancesEveryLevel()
{
    Fixture fixture;
    QVERIFY2(fixture.prepare("local-hierarchy", true), qPrintable(fixture.error));
    QCOMPARE(fixture.prepared->levels.size(), qsizetype{3});
    QCOMPARE(fixture.prepared->levels.at(1).parentId, QStringLiteral("child_a"));
    QCOMPARE(fixture.prepared->levels.at(1).cellSize, .25);
    const auto options = hierarchyOptions();
    const auto request = fixture.request("local-hierarchy", options, 1);
    QVERIFY2(request.has_value(), qPrintable(fixture.error));
    for (const auto& arguments : {request->configValidationArguments(), request->configDryRunArguments()}) {
        const auto command = invoke(QStringList{"config"} + arguments, fixture.root.path());
        QVERIFY2(command.succeeded(), qPrintable(command.description));
    }
    const auto command = invoke(request->runnerArguments(), fixture.root.path());
    QVERIFY2(command.succeeded(), qPrintable(command.description));
    const auto manifest = TerminalRunManifest::load(request->packageDirectory, request->runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QVERIFY(manifest.succeeded() && manifest.artifactsVerified());
    const auto diagnostics = readObject(manifest.artifactPath("hierarchy_diagnostics"));
    QCOMPARE(diagnostics.value("time_stepping").toString(), QStringLiteral("local"));
    QCOMPARE(diagnostics.value("temporal_order").toInt(), 1);
    QCOMPARE(diagnostics.value("advancement_model").toString(),
        QStringLiteral("shared_face_flux_register_multirate_euler_v1"));
    QCOMPARE(diagnostics.value("level_count").toInt(), 4);
    QCOMPARE(diagnostics.value("active_leaf_count").toInt(), 151);
    QCOMPARE(diagnostics.value("completed_steps").toInt(), options.steps);
    const auto intervals = diagnostics.value("internal_steps").toInteger();
    QVERIFY(intervals >= options.steps);
    QMap<QString, qint64> updates;
    for (const auto& entry : diagnostics.value("per_level_steps").toArray()) {
        const auto object = entry.toObject();
        const auto id = object.value("level_id").toString();
        QVERIFY(!id.isEmpty() && !updates.contains(id));
        updates.insert(id, object.value("steps").toInteger());
    }
    const QMap<QString, qint64> expected{{"root", intervals}, {"child_a", intervals * 2},
        {"grandchild", intervals * 4}, {"child_b", intervals * 2}};
    QCOMPARE(updates, expected);
    QCOMPARE(diagnostics.value("local_grid_updates_per_root_interval").toInteger(), qint64{9});
    QCOMPARE(diagnostics.value("total_grid_updates").toInteger(), intervals * 9);
    QVERIFY(diagnostics.value("local_flux_evaluations").toDouble() > 0.0);
    QVERIFY(diagnostics.value("interface_flux_synchronizations").toDouble() > 0.0);
    QCOMPARE(diagnostics.value("cfl_observation_model").toString(),
        QStringLiteral("accepted_local_cell_face_integral_over_area_v1"));
    QVERIFY(diagnostics.value("max_cfl_observed").isDouble());
    QVERIFY(diagnostics.value("max_cfl_observed").toDouble() > 0.0);
    QVERIFY(diagnostics.value("max_cfl_observed").toDouble() <= options.maxCfl * (1.0 + 1e-10));
    for (const auto& name : {"maximum_mass_balance_error_m3", "maximum_interface_flux_residual_m3"}) {
        QVERIFY(diagnostics.value(QLatin1String(name)).isDouble());
        QVERIFY(std::abs(diagnostics.value(QLatin1String(name)).toDouble()) < 1e-8);
    }
    QVERIFY(std::abs(diagnostics.value("volume_delta_m3").toDouble()) < 1e-8);
    QVERIFY(diagnostics.value("maximum_leaf_depth_change_from_initial").toDouble() > 1e-9);
    QVERIFY(diagnostics.value("maximum_leaf_discharge_change_from_initial").toDouble() > 1e-7);
    ResultDataset result;
    QString error;
    QVERIFY2(result.loadRunPackage(request->packageDirectory, request->runId, &error), qPrintable(error));
    const auto first = result.frame(0);
    const auto last = result.frame(options.steps);
    QVERIFY(first && last);
    QCOMPARE(first->rows, 10);
    QCOMPARE(first->cols, 10);
    QVERIFY(frameDifference(*first, *last) > 1e-9);
    const auto geometry = result.preparedGeometryForTimestep(0);
    QVERIFY(geometry);
    QCOMPARE(geometry->hierarchyLevelCount(), 4);
    QCOMPARE(geometry, result.preparedGeometryForTimestep(static_cast<quint64>(options.steps)));
    QVERIFY(!geometry->edges().isEmpty());
    qInfo().noquote() << "LOCAL_HIERARCHY_WORKFLOW_PASS" << "root_intervals=" << intervals
        << "grid_updates=" << intervals * 9 << "package=" << request->packageDirectory;
}

void DynamicRunupWorkflowTests::adaptiveAndFixedDgWetInitiallyDryTerrain()
{
    Fixture fixture;
    QVERIFY2(fixture.prepare("wet-dry-dg", false), qPrintable(fixture.error));
    QCOMPARE(fixture.prepared->rows, 4);
    QCOMPARE(fixture.prepared->columns, 8);
    QCOMPARE(fixture.prepared->meshTriangles.size(), qsizetype{64});
    double commonInitialVolume = -1.0;
    std::shared_ptr<FrameData> fixedFinal;
    for (const bool dynamic : {false, true}) {
        const auto options = dgOptions(dynamic);
        const auto request = fixture.request(dynamic ? "dynamic-dg" : "fixed-dg", options);
        QVERIFY2(request.has_value(), qPrintable(fixture.error));
        for (const auto& arguments : {request->configValidationArguments(), request->configDryRunArguments()}) {
            const auto command = invoke(QStringList{"config"} + arguments, fixture.root.path());
            QVERIFY2(command.succeeded(), qPrintable(command.description));
        }
        const auto command = invoke(request->runnerArguments(), fixture.root.path());
        QVERIFY2(command.succeeded(), qPrintable(command.description));
        const auto manifest = TerminalRunManifest::load(request->packageDirectory, request->runId);
        QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
        QVERIFY(manifest.succeeded() && manifest.artifactsVerified());
        const auto diagnostics = readObject(manifest.artifactPath("diagnostics_summary"));
        QCOMPARE(diagnostics.value("solver").toString(), QStringLiteral("prepared-adaptive-dg-cpu"));
        QCOMPARE(diagnostics.value("basis").toString(), QStringLiteral("physical_gradient_p1"));
        QCOMPARE(diagnostics.value("scientific_validation").toString(), QStringLiteral("not_claimed"));
        QCOMPARE(diagnostics.value("accepted_steps").toInt(), options.steps);
        QVERIFY(diagnostics.value("accepted_internal_steps").toInt() >= options.steps);
        QVERIFY(diagnostics.value("initially_dry_elements").toInt() > 0);
        QVERIFY(diagnostics.value("initially_wet_elements").toInt() > 0);
        QVERIFY(diagnostics.value("minimum_depth_m").toDouble(-1.0) >= 0.0);
        QVERIFY(diagnostics.value("maximum_relative_volume_error").toDouble(1.0) < 1e-8);
        QVERIFY(diagnostics.value("maximum_regrid_volume_delta_m3").toDouble(1.0) < 1e-8);
        QVERIFY(diagnostics.value("max_cfl_observed").toDouble(1.0) <= options.maxCfl * (1.0 + 1e-10));
        QVERIFY(diagnostics.value("maximum_depth_change_from_initial").toDouble() > 1e-6);
        QVERIFY(diagnostics.value("maximum_modal_gradient").toDouble() > 1e-8);
        QVERIFY(diagnostics.value("maximum_speed_m_per_s").toDouble() > 1e-6);
        QCOMPARE(diagnostics.value("initial_elements").toInt(), 64);
        const double initialVolume = diagnostics.value("initial_volume_m3").toDouble();
        const double finalVolume = diagnostics.value("final_volume_m3").toDouble();
        QVERIFY(initialVolume > 0.0 && std::abs(initialVolume - finalVolume) / initialVolume < 1e-8);
        if (dynamic) QVERIFY(std::abs(initialVolume - commonInitialVolume) < 1e-12);
        else commonInitialVolume = initialVolume;

        const auto native = numericCsv(manifest.artifactPath("dg_state"), 18);
        QVERIFY(native);
        QCOMPARE(native->size(), static_cast<qsizetype>(diagnostics.value("final_elements").toInt()));
        QCOMPARE(diagnostics.value("degrees_of_freedom").toInteger(), static_cast<qint64>(native->size()) * 9);
        double nativeVolume = 0.0;
        bool nativePositiveLand = false;
        for (const auto& row : *native) {
            QVERIFY(row.at(6) > 0.0 && row.at(9) >= 0.0);
            QVERIFY(std::abs(row.at(8) - row.at(7) - row.at(9)) < 1e-10);
            nativeVolume += row.at(6) * row.at(9);
            nativePositiveLand = nativePositiveLand || row.at(7) > 0.0;
        }
        QVERIFY(nativePositiveLand);
        QVERIFY(std::abs(nativeVolume - finalVolume) < 1e-8);

        ResultDataset result;
        QString error;
        QVERIFY2(result.loadRunPackage(request->packageDirectory, request->runId, &error), qPrintable(error));
        const auto timeline = result.preparedGeometryTimeline();
        QVERIFY(timeline);
        QCOMPARE(timeline->epochs().size(), static_cast<qsizetype>(diagnostics.value("mesh_epochs").toInt()));
        QVERIFY(dynamic ? timeline->epochs().size() > 1 : timeline->epochs().size() == 1);
        const auto first = result.frame(0);
        const auto last = result.frame(options.steps);
        QVERIFY(first && last);
        QCOMPARE(first->rows, 4);
        QCOMPARE(first->cols, 8);
        QVERIFY(frameDifference(*first, *last) > 1e-6);
        if (dynamic) {
            QVERIFY(fixedFinal);
            QVERIFY(frameDifference(*fixedFinal, *last) > 1e-8);
            QVERIFY(diagnostics.value("refined_parents").toInt() > 0);
        } else fixedFinal = last;
        for (qsizetype n = 0; n < timeline->epochs().size(); ++n) {
            const auto& epoch = timeline->epochs().at(n);
            QVERIFY(epoch.geometry);
            QCOMPARE(epoch.timeSeconds, static_cast<double>(epoch.firstStep) * options.stepSeconds);
            QCOMPARE(epoch.geometry->projectionMethod(), QStringLiteral("dg_p1_root_cell_center"));
            QCOMPARE(epoch.geometry, result.preparedGeometryForTimestep(epoch.firstStep));
            QCOMPARE(epoch.geometry->rows(), 4);
            QCOMPARE(epoch.geometry->columns(), 8);
            QVERIFY(epoch.geometry->rasterSouthToNorth());
            QVERIFY(!epoch.geometry->edges().isEmpty());
            const auto* mesh = artifact(manifest, epoch.geometry->sourceArtifactId());
            QVERIFY(mesh && mesh->shape.size() == 2);
            QCOMPARE(epoch.geometry->sourceSha256(), mesh->sha256);
            QCOMPARE(hash(readBytes(manifest.artifactPath(mesh->id))), mesh->sha256);
            QCOMPARE(epoch.geometry->triangleCount(), static_cast<qsizetype>(mesh->shape.at(1)));
            const auto state = numericCsv(manifest.artifactPath(QStringLiteral("dg_state_epoch_%1").arg(n)), 18);
            QVERIFY(state);
            QCOMPARE(state->size(), epoch.geometry->triangleCount());
            if (n == 0) {
                QCOMPARE(epoch.firstStep, quint64{0});
                QCOMPARE(epoch.geometry->triangleCount(), qsizetype{64});
            } else {
                const auto& previous = timeline->epochs().at(n - 1);
                QVERIFY(epoch.firstStep > previous.firstStep);
                QVERIFY(epoch.geometry->sourceSha256() != previous.geometry->sourceSha256());
                QCOMPARE(result.preparedGeometryForTimestep(epoch.firstStep - 1), previous.geometry);
                QVERIFY(epoch.geometry->sameRegistration(*previous.geometry));
            }
        }
        QCOMPARE(result.preparedGeometry(), timeline->finalGeometry());
        for (const auto step : result.timesteps()) {
            const auto frame = result.frame(step);
            const auto geometry = result.preparedGeometryForTimestep(static_cast<quint64>(step));
            QVERIFY(frame && geometry);
            QCOMPARE(frame->rows, geometry->rows());
            QCOMPARE(frame->cols, geometry->columns());
        }
        const auto ledger = numericCsv(manifest.artifactPath("regrid_conservation_ledger"), 13);
        QVERIFY(ledger);
        QCOMPARE(ledger->size(), timeline->epochs().size());
        for (const auto& row : *ledger) {
            QVERIFY(std::abs(row.at(6) - row.at(7)) < 1e-8);
            QVERIFY(std::abs(row.at(9) - row.at(10)) < 1e-8);
            QVERIFY(std::abs(row.at(11) - row.at(12)) < 1e-8);
        }
        const QMap<QString, QString> required{{"initial_depth", "m"}, {"land_mask", "1"},
            {"inundation_max_depth", "m"}, {"inundation_max_speed", "m/s"},
            {"inundation_arrival_time", "s"}, {"inundation_duration", "s"}, {"inundation_extent", "1"}};
        QMap<QString, std::shared_ptr<FrameData>> fields;
        for (auto iterator = required.cbegin(); iterator != required.cend(); ++iterator) {
            const auto metadata = result.datasetMetadata(iterator.key());
            QVERIFY(metadata);
            QCOMPARE(metadata->units, iterator.value());
            QCOMPARE(metadata->horizontalCrs, QStringLiteral("EPSG:32654"));
            QCOMPARE(metadata->verticalDatum, QStringLiteral("MSL"));
            const auto frame = result.frame(iterator.key());
            QVERIFY(frame && frame->rows == 4 && frame->cols == 8);
            QVERIFY(std::all_of(frame->values.begin(), frame->values.end(), [](double value) { return std::isfinite(value); }));
            fields.insert(iterator.key(), frame);
        }
        bool wettedPositiveTerrain = false;
        for (int row = 0; row < 4; ++row) for (int column = 0; column < 8; ++column) {
            const auto value = [&](const char* id) { return fields.value(QLatin1String(id))->value(row, column); };
            QVERIFY(value("inundation_max_depth") >= 0.0);
            QVERIFY(value("inundation_duration") >= 0.0 && value("inundation_duration") <= 2.0 + 1e-10);
            if (column >= 5 && value("initial_depth") == 0.0 && value("inundation_max_depth") > 1e-7) {
                wettedPositiveTerrain = true;
                QCOMPARE(value("land_mask"), 1.0);
                QCOMPARE(value("inundation_extent"), 1.0);
                QVERIFY(value("inundation_arrival_time") > 0.0 && value("inundation_arrival_time") <= 2.0);
                QVERIFY(value("inundation_duration") > 0.0);
            }
        }
        QVERIFY2(wettedPositiveTerrain, "A positive-elevation cell must change from dry to inundated during integration.");
        const auto runup = readObject(manifest.artifactPath("maximum_runup"));
        QVERIFY(runup.value("has_runup").toBool());
        QVERIFY(runup.value("maximum_runup_elevation_m").toDouble() > 0.0);
        QCOMPARE(runup.value("scientific_validation").toString(), QStringLiteral("not_claimed"));
        QVERIFY(!manifest.artifactPath("shoreline_history").isEmpty());
        // Admission must reject altered geometry while preserving the old live
        // timeline; restore our own fixture before any assertion can return.
        if (dynamic) {
            const auto path = manifest.artifactPath(timeline->epochs().at(1).geometry->sourceArtifactId());
            const auto original = readBytes(path);
            QVERIFY(!original.isEmpty());
            QVERIFY(writeBytes(path, original + '\n'));
            const bool admitted = result.loadRunPackage(request->packageDirectory, request->runId, &error);
            const bool restored = writeBytes(path, original);
            QVERIFY(restored);
            QVERIFY(!admitted);
            QCOMPARE(result.preparedGeometryTimeline(), timeline);
        }
        qInfo().noquote() << (dynamic ? "DYNAMIC_DG_WORKFLOW_PASS" : "FIXED_P1_DG_WORKFLOW_PASS")
            << "epochs=" << timeline->epochs().size() << "final_elements=" << native->size()
            << "volume_error=" << finalVolume - initialVolume << "package=" << request->packageDirectory;
    }
}

void DynamicRunupWorkflowTests::adaptiveDgCoarsensAfterPulsePropagation()
{
    Fixture fixture;
    QVERIFY2(fixture.prepare("coarsening-dg", false, true), qPrintable(fixture.error));
    QVERIFY(std::all_of(fixture.prepared->elevations.begin(), fixture.prepared->elevations.end(),
        [](const double elevation) { return elevation == -1.0; }));
    auto options = dgOptions(true);
    // A separate fully wet pulse exercises the actual runtime indicator and
    // hysteresis. No test command requests a mesh edit or marks a cell directly.
    options.steps = 250;
    options.stepSeconds = .02;
    options.refineThreshold = .03;
    options.coarsenThreshold = .025;
    options.refineWetFront = false;
    const auto request = fixture.request("coarsening-dg", options);
    QVERIFY2(request.has_value(), qPrintable(fixture.error));
    for (const auto& arguments : {request->configValidationArguments(), request->configDryRunArguments()}) {
        const auto command = invoke(QStringList{"config"} + arguments, fixture.root.path());
        QVERIFY2(command.succeeded(), qPrintable(command.description));
    }
    const auto command = invoke(request->runnerArguments(), fixture.root.path());
    QVERIFY2(command.succeeded(), qPrintable(command.description));
    const auto manifest = TerminalRunManifest::load(request->packageDirectory, request->runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QVERIFY(manifest.succeeded() && manifest.artifactsVerified());
    const auto diagnostics = readObject(manifest.artifactPath("diagnostics_summary"));
    QCOMPARE(diagnostics.value("accepted_steps").toInt(), options.steps);
    QCOMPARE(diagnostics.value("time_seconds").toDouble(), 5.0);
    QCOMPARE(diagnostics.value("initially_dry_elements").toInt(-1), 0);
    QCOMPARE(diagnostics.value("initially_wet_elements").toInt(), 64);
    QVERIFY(diagnostics.value("refined_parents").toInteger() > 0);
    QVERIFY2(diagnostics.value("coarsened_parents").toInteger() > 0,
        qPrintable(QStringLiteral("The runtime indicator did not coarsen any parent: %1")
            .arg(QString::fromUtf8(QJsonDocument(diagnostics).toJson(QJsonDocument::Compact)))));
    QVERIFY(diagnostics.value("maximum_relative_volume_error").toDouble(1.0) < 1e-8);
    QVERIFY(diagnostics.value("maximum_regrid_volume_delta_m3").toDouble(1.0) < 1e-8);
    QVERIFY(diagnostics.value("max_cfl_observed").toDouble(1.0) <= options.maxCfl * (1.0 + 1e-10));
    QVERIFY(diagnostics.value("minimum_depth_m").toDouble(-1.0) > 0.0);
    const double initialVolume = diagnostics.value("initial_volume_m3").toDouble();
    const double finalVolume = diagnostics.value("final_volume_m3").toDouble();
    QVERIFY(initialVolume > 32.0);
    QVERIFY(std::abs(initialVolume - finalVolume) / initialVolume < 1e-8);

    ResultDataset result;
    QString error;
    QVERIFY2(result.loadRunPackage(request->packageDirectory, request->runId, &error), qPrintable(error));
    const auto timeline = result.preparedGeometryTimeline();
    QVERIFY(timeline && timeline->epochs().size() > 1);
    QCOMPARE(timeline->epochs().size(), static_cast<qsizetype>(diagnostics.value("mesh_epochs").toInt()));
    const auto ledger = numericCsv(manifest.artifactPath("regrid_conservation_ledger"), 13);
    QVERIFY(ledger);
    QCOMPARE(ledger->size(), timeline->epochs().size());
    double recordedRefinements = 0.0;
    double recordedCoarsenings = 0.0;
    for (qsizetype n = 0; n < timeline->epochs().size(); ++n) {
        const auto& epoch = timeline->epochs().at(n);
        const auto& row = ledger->at(n);
        QVERIFY(epoch.geometry);
        QCOMPARE(row.at(0), static_cast<double>(epoch.firstStep));
        QCOMPARE(row.at(1), epoch.timeSeconds);
        QCOMPARE(epoch.timeSeconds, static_cast<double>(epoch.firstStep) * options.stepSeconds);
        QCOMPARE(row.at(3), static_cast<double>(epoch.geometry->triangleCount()));
        QCOMPARE(result.preparedGeometryForTimestep(epoch.firstStep), epoch.geometry);
        QCOMPARE(epoch.geometry->projectionMethod(), QStringLiteral("dg_p1_root_cell_center"));
        QVERIFY(!epoch.geometry->edges().isEmpty());
        const auto* mesh = artifact(manifest, epoch.geometry->sourceArtifactId());
        QVERIFY(mesh && mesh->shape.size() == 2);
        QCOMPARE(epoch.geometry->sourceSha256(), mesh->sha256);
        QCOMPARE(hash(readBytes(manifest.artifactPath(mesh->id))), mesh->sha256);
        QCOMPARE(epoch.geometry->triangleCount(), static_cast<qsizetype>(mesh->shape.at(1)));
        if (n > 0) {
            const auto& previous = timeline->epochs().at(n - 1);
            QVERIFY(epoch.firstStep > previous.firstStep);
            QCOMPARE(row.at(2), static_cast<double>(previous.geometry->triangleCount()));
            QCOMPARE(result.preparedGeometryForTimestep(epoch.firstStep - 1), previous.geometry);
            QVERIFY(epoch.geometry->sameRegistration(*previous.geometry));
        }
        QVERIFY(std::abs(row.at(6) - row.at(7)) < 1e-8);
        QVERIFY(std::abs(row.at(9) - row.at(10)) < 1e-8);
        QVERIFY(std::abs(row.at(11) - row.at(12)) < 1e-8);
        recordedRefinements += row.at(4);
        recordedCoarsenings += row.at(5);
        const auto native = numericCsv(manifest.artifactPath(QStringLiteral("dg_state_epoch_%1").arg(n)), 18);
        QVERIFY(native);
        QCOMPARE(native->size(), epoch.geometry->triangleCount());
        double volume = 0.0;
        for (const auto& state : *native) {
            QCOMPARE(state.at(7), -1.0);
            QVERIFY(state.at(6) > 0.0 && state.at(9) > 0.0);
            volume += state.at(6) * state.at(9);
        }
        QVERIFY(std::abs(volume - initialVolume) < 1e-8);
    }
    QCOMPARE(recordedRefinements, diagnostics.value("refined_parents").toDouble());
    QCOMPARE(recordedCoarsenings, diagnostics.value("coarsened_parents").toDouble());
    QVERIFY(recordedCoarsenings > 0.0);
    const auto nativeFinal = numericCsv(manifest.artifactPath("dg_state"), 18);
    QVERIFY(nativeFinal);
    double nativeFinalVolume = 0.0;
    for (const auto& state : *nativeFinal) nativeFinalVolume += state.at(6) * state.at(9);
    QVERIFY(std::abs(nativeFinalVolume - finalVolume) < 1e-8);
    const auto initial = result.frame(0);
    const auto final = result.frame(options.steps);
    QVERIFY(initial && final);
    QVERIFY(frameDifference(*initial, *final) > 1e-6);
    QCOMPARE(result.preparedGeometryForTimestep(static_cast<quint64>(options.steps)), timeline->finalGeometry());
    qInfo().noquote() << "DG_RUNTIME_COARSENING_PASS" << "refined=" << recordedRefinements
        << "coarsened=" << recordedCoarsenings << "epochs=" << timeline->epochs().size()
        << "package=" << request->packageDirectory;
}

void DynamicRunupWorkflowTests::boundInputTamperingIsRejected_data()
{
    QTest::addColumn<bool>("hierarchy");
    QTest::newRow("local-hierarchy-grid") << true;
    QTest::newRow("adaptive-dg-mesh") << false;
}

void DynamicRunupWorkflowTests::boundInputTamperingIsRejected()
{
    QFETCH(bool, hierarchy);
    Fixture fixture;
    QVERIFY2(fixture.prepare(QStringLiteral("tampered-") + QString::fromLatin1(QTest::currentDataTag()), hierarchy),
        qPrintable(fixture.error));
    const auto request = fixture.request("hash-rejected", hierarchy ? hierarchyOptions() : dgOptions(true));
    QVERIFY2(request.has_value(), qPrintable(fixture.error));
    const QString path = hierarchy ? fixture.prepared->levels.at(1).gridPath : fixture.prepared->meshPath;
    const auto original = readBytes(path);
    QVERIFY(!original.isEmpty());
    QVERIFY(writeBytes(path, original + '\n'));
    QString error;
    const bool qtRejected = !PreparedDomain::load(fixture.prepared->manifestPath, &error);
    const auto command = invoke(request->runnerArguments(), fixture.root.path());
    const bool restored = writeBytes(path, original);
    QVERIFY(restored);
    QVERIFY(qtRejected);
    QVERIFY2(command.completed && command.exitCode != 0, qPrintable(command.description));
    const auto manifest = TerminalRunManifest::load(request->packageDirectory, request->runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QVERIFY(!manifest.succeeded());
    QCOMPARE(manifest.exitCode(), command.exitCode);
    const auto raw = readObject(request->terminalManifestPath());
    QVERIFY(raw.value("terminal_outcome").isObject());
    // Search only the terminal diagnostic, never effective_config: that always
    // contains hashes even if an unrelated validation error caused rejection.
    const auto diagnostic = command.output + QString::fromUtf8(QJsonDocument(
        raw.value("terminal_outcome").toObject()).toJson(QJsonDocument::Compact));
    QVERIFY2(diagnostic.contains("verified_input_snapshot_hash_mismatch"), qPrintable(diagnostic));
    QVERIFY(manifest.artifactPath("state_eta").isEmpty());
    QVERIFY(manifest.artifactPath("result_index").isEmpty());
    QVERIFY(writeBytes(fixture.root.filePath("hash-rejection.txt"), diagnostic.toUtf8()));
}

void DynamicRunupWorkflowTests::runningNativeDgCanBeCancelled()
{
    Fixture fixture;
    QVERIFY2(fixture.prepare("cancel-native-dg", false), qPrintable(fixture.error));
    auto options = dgOptions(false);
    options.steps = 100000;
    options.waveEnabled = false;
    const auto request = fixture.request("cancel-native-dg", options, options.steps);
    QVERIFY2(request.has_value(), qPrintable(fixture.error));
    QProcess process;
    process.setWorkingDirectory(fixture.root.path());
    process.setProcessEnvironment(processEnvironment());
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(simulator, request->runnerArguments());
    QVERIFY2(process.waitForStarted(5000), qPrintable(process.errorString()));
    // This artifact is published only after signed terrain, native P1 state
    // and the initial epoch have been admitted, immediately before integration.
    const auto initialPath = QDir(request->packageDirectory).filePath("results/state_eta_initial.txt");
    QElapsedTimer elapsed;
    elapsed.start();
    QByteArray console;
    while (!QFileInfo::exists(initialPath) && process.state() != QProcess::NotRunning && elapsed.elapsed() < 15000) {
        process.waitForReadyRead(20);
        console += process.readAll();
    }
    const bool reachedNativeState = QFileInfo::exists(initialPath);
    const bool wasRunning = process.state() == QProcess::Running;
    const auto cancellation = RunLifecycleControl::requestCancellation(*request);
    bool finished = process.waitForFinished(15000);
    console += process.readAll();
    if (!finished) { process.kill(); process.waitForFinished(5000); }
    QVERIFY2(reachedNativeState && wasRunning, console.constData());
    QVERIFY2(cancellation.succeeded, qPrintable(cancellation.error));
    QVERIFY2(finished, "Native DG did not acknowledge cancellation within 15 seconds.");
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QVERIFY(process.exitCode() != 0);
    QCOMPARE(readBytes(request->cancellationPath()), QByteArray("cancel\n"));
    const auto manifest = TerminalRunManifest::load(request->packageDirectory, request->runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QCOMPARE(manifest.status(), QStringLiteral("cancelled"));
    QVERIFY(!manifest.succeeded());
    QCOMPARE(manifest.code(), QStringLiteral("adaptive_dg_cancelled"));
    QVERIFY(!manifest.artifactPath("state_eta_initial").isEmpty());
    QVERIFY(manifest.artifactPath("state_eta").isEmpty());
    QVERIFY(manifest.artifactPath("dg_state").isEmpty());
    QVERIFY(manifest.artifactPath("result_index").isEmpty());
    QVERIFY(writeBytes(fixture.root.filePath("cancel-console.txt"), console));
    qInfo().noquote() << "NATIVE_DG_CANCELLATION_PASS" << "package=" << request->packageDirectory;
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QStringList arguments = application.arguments();
    const auto simulatorOption = arguments.indexOf(QStringLiteral("--simulator"));
    if (simulatorOption < 0 || simulatorOption + 1 >= arguments.size()) {
        qCritical("--simulator <fresh tsunami-cpu executable> is required");
        return 2;
    }
    simulator = QFileInfo(arguments.at(simulatorOption + 1)).absoluteFilePath();
    arguments.removeAt(simulatorOption + 1);
    arguments.removeAt(simulatorOption);
    evidenceRoot = qEnvironmentVariable("TSUNAMI_DYNAMIC_WORKFLOW_EVIDENCE_ROOT");
    const auto evidenceOption = arguments.indexOf(QStringLiteral("--evidence-root"));
    if (evidenceOption >= 0) {
        if (evidenceOption + 1 >= arguments.size()) return 2;
        evidenceRoot = arguments.at(evidenceOption + 1);
        arguments.removeAt(evidenceOption + 1);
        arguments.removeAt(evidenceOption);
    }
    if (!evidenceRoot.isEmpty()) evidenceRoot = QFileInfo(evidenceRoot).absoluteFilePath();
    if (!QFileInfo(simulator).isFile()) { qCritical("The explicit simulator executable is missing"); return 2; }
    DynamicRunupWorkflowTests tests;
    return QTest::qExec(&tests, arguments);
}

#include "DynamicRunupWorkflowTests.moc"
