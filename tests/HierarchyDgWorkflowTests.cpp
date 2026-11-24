#include "model/PreparedDomain.h"
#include "model/PreparedResultGeometry.h"
#include "model/ResultDataset.h"
#include "model/ScenarioDocument.h"
#include "model/TerminalRunManifest.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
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

namespace {

QString simulator;
QString evidenceRoot;
constexpr int Rows = 10;
constexpr int Columns = 10;
constexpr int Steps = 10;
constexpr double StepSeconds = 0.0005;

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readBytes(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QString sha256(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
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
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto& key : environment.keys()) {
        if (key.startsWith(QLatin1String("TSUNAMI_")) || key.startsWith(QLatin1String("NSKTSH_")))
            environment.remove(key);
    }
    environment.insert("OMP_NUM_THREADS", "1");
    process.setProcessEnvironment(environment);
    process.start(simulator, arguments);
    CommandResult result;
    if (!process.waitForStarted(5000)) {
        result.output = process.errorString();
    } else if (!process.waitForFinished(45000)) {
        process.kill();
        process.waitForFinished(5000);
        result.output = QStringLiteral("Command exceeded its 45-second bound.\n") +
            QString::fromUtf8(process.readAll());
    } else {
        result.completed = process.exitStatus() == QProcess::NormalExit;
        result.exitCode = process.exitCode();
        result.output = QString::fromUtf8(process.readAll());
    }
    result.description = QStringLiteral("Exit %1, completed=%2.\nArguments: %3\n%4")
        .arg(result.exitCode).arg(result.completed).arg(arguments.join(QLatin1Char(' ')), result.output.left(16000));
    return result;
}

QByteArray flatGrid(const bool land = false)
{
    QByteArray bytes("ncols 10\nnrows 10\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n");
    for (int row = 0; row < Rows; ++row) {
        for (int column = 0; column < Columns; ++column) {
            if (column) bytes += ' ';
            bytes += land && column >= 8 ? "1" : "-2";
        }
        bytes += '\n';
    }
    return bytes;
}

QByteArray hierarchyDefinition()
{
    const auto level = [](const QString& id, const QString& parent,
                          const int row, const int column, const int rows, const int columns) {
        return QJsonObject{{"id", id}, {"parent", parent}, {"row", row}, {"column", column},
            {"rows", rows}, {"columns", columns}, {"ratio", 2}};
    };
    return QJsonDocument(QJsonObject{{"schema_version", 1},
        {"levels", QJsonArray{level("child_a", "root", 1, 1, 3, 3),
            level("grandchild", "child_a", 1, 1, 2, 2), level("child_b", "root", 6, 6, 2, 2)}},
        {"adaptation", QJsonObject{{"enabled", true}, {"max_passes", 32}, {"max_triangles", 10000},
            {"coast_band_m", 0.0}, {"slope_threshold", 0.0}, {"target_size", 1.0}}}}).toJson();
}

QString datasetOfType(const ResultDataset& result, const QString& type)
{
    QString selected;
    quint64 timestep = 0;
    for (const auto& id : result.datasetIds()) {
        const auto metadata = result.datasetMetadata(id);
        if (metadata && metadata->datasetType == type && (selected.isEmpty() || metadata->timestep >= timestep)) {
            selected = id;
            timestep = metadata->timestep;
        }
    }
    return selected;
}

QJsonObject readObject(const QString& path)
{
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink() || info.size() <= 0 ||
        info.size() > TerminalRunManifest::MaximumDocumentBytes) return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QByteArray bytes = file.read(TerminalRunManifest::MaximumDocumentBytes + 1);
    if (file.error() != QFile::NoError || bytes.size() != info.size() || !file.atEnd()) return {};
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    return error.error == QJsonParseError::NoError && document.isObject() ? document.object() : QJsonObject{};
}

RunupScenarioOptions optionsFor(const QString& solverId)
{
    RunupScenarioOptions options;
    options.solverId = solverId;
    options.stepSeconds = StepSeconds;
    options.steps = Steps;
    options.sourceLicense = QStringLiteral("synthetic-test-only");
    options.sourceVersion = QStringLiteral("1");
    options.waveEnabled = true;
    // The displacement crosses the root/child and child/grandchild interfaces.
    // Initial momenta are zero: nonzero final velocity proves time evolution.
    options.waveCenterX = 2.5;
    options.waveCenterY = 7.5;
    options.waveSemiAxisX = 2.0;
    options.waveSemiAxisY = 2.0;
    options.waveAmplitude = 0.05;
    return options;
}

} // namespace

class HierarchyDgWorkflowTests : public QObject
{
    Q_OBJECT
private slots:
    void preparedHierarchyToNativeResults_data();
    void preparedHierarchyToNativeResults();
    void dgRejectsPositiveTerrain();
};

void HierarchyDgWorkflowTests::preparedHierarchyToNativeResults_data()
{
    QTest::addColumn<QString>("solverId");
    QTest::newRow("hierarchy-fv") << QStringLiteral("prepared-hierarchy-fv-cpu");
    QTest::newRow("adaptive-mesh-dg") << QStringLiteral("prepared-mesh-dg-cpu");
}

void HierarchyDgWorkflowTests::preparedHierarchyToNativeResults()
{
    QFETCH(QString, solverId);
    const bool dg = solverId == QLatin1String("prepared-mesh-dg-cpu");
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString retainedPath = evidenceRoot.isEmpty() ? QString()
        : QDir(evidenceRoot).filePath(QString::fromLatin1(QTest::currentDataTag()));
    QVERIFY2(retainedPath.isEmpty() || !QFileInfo::exists(retainedPath),
        "Evidence destinations must be new directories.");
    const QString directory = retainedPath.isEmpty() ? temporary.path() : retainedPath;
    // Keep Unicode and spaces in every real CLI round trip.
    const QDir root(QDir(directory).filePath(QString::fromUtf8("сетки и меш")));
    QVERIFY(QDir().mkpath(root.path()));
    const QString inputPath = root.filePath(QString::fromUtf8("батиметрия.asc"));
    const QString definitionPath = root.filePath(QStringLiteral("hierarchy-definition.json"));
    const QString preparedPath = root.filePath(QStringLiteral("prepared"));
    QVERIFY(writeBytes(inputPath, flatGrid()));
    QVERIFY(writeBytes(definitionPath, hierarchyDefinition()));
    auto command = invoke({"prepare-domain", "--input", inputPath, "--output-dir", preparedPath,
        "--crs", "EPSG:32654", "--vertical-datum", "MSL", "--mesh", "--definition", definitionPath}, root.path());
    QVERIFY2(command.succeeded(), qPrintable(command.description));

    QString error;
    const auto prepared = PreparedDomain::load(QDir(preparedPath).filePath("prepared-domain.json"), &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    QCOMPARE(prepared->schemaVersion, 2);
    QCOMPARE(prepared->rows, Rows);
    QCOMPARE(prepared->columns, Columns);
    QCOMPARE(prepared->levels.size(), qsizetype{3});
    const auto& child = prepared->levels.at(0);
    const auto& grandchild = prepared->levels.at(1);
    const auto& sibling = prepared->levels.at(2);
    QCOMPARE(child.id, QStringLiteral("child_a"));
    QCOMPARE(child.parentIndex, -1);
    QCOMPARE(child.rows, 6);
    QCOMPARE(child.columns, 6);
    QCOMPARE(child.cellSize, 0.5);
    QCOMPARE(child.xllCorner, 1.0);
    QCOMPARE(child.yllCorner, 6.0);
    QCOMPARE(grandchild.parentIndex, 0);
    QCOMPARE(grandchild.depth, 2);
    QCOMPARE(grandchild.rows, 4);
    QCOMPARE(grandchild.columns, 4);
    QCOMPARE(grandchild.cellSize, 0.25);
    QCOMPARE(grandchild.xllCorner, 1.5);
    QCOMPARE(grandchild.yllCorner, 7.5);
    QCOMPARE(sibling.parentIndex, -1);
    QCOMPARE(sibling.cellSize, 0.5);
    QCOMPARE(sibling.xllCorner, 6.0);
    QCOMPARE(sibling.yllCorner, 2.0);
    QVERIFY(prepared->meshTriangles.size() > Rows * Columns * 2);
    QVERIFY(prepared->meshTriangles.size() < 10000);
    const QByteArray meshBytes = readBytes(prepared->meshPath);
    QVERIFY(!meshBytes.isEmpty());
    QCOMPARE(sha256(meshBytes), prepared->manifest.value("mesh").toObject().value("sha256").toString());

    const auto configuration = prepared->buildRunupConfiguration(optionsFor(solverId), &error);
    QVERIFY2(configuration.has_value(), qPrintable(error));
    const auto output = configuration->value("output").toObject();
    QVERIFY(output.value("save_velocities").toBool());
    const QString runDirectory = output.value("directory").toString();
    const QString runId = output.value("run_id").toString();
    QVERIFY(!runDirectory.isEmpty());
    QVERIFY(!runId.isEmpty());
    ScenarioDocument scenario;
    QVERIFY2(scenario.setConfiguration(*configuration, &error), qPrintable(error));
    const QString configPath = root.filePath(QString::fromUtf8("сценарий.json"));
    QVERIFY2(scenario.save(configPath, &error), qPrintable(error));
    command = invoke({"config", "validate", "--config", configPath}, root.path());
    QVERIFY2(command.succeeded(), qPrintable(command.description));
    command = invoke({"config", "--dry-run", "--config", configPath}, root.path());
    QVERIFY2(command.succeeded(), qPrintable(command.description));

    auto tamperedConfiguration = *configuration;
    auto tamperedOutput = output;
    tamperedOutput.insert("directory", root.filePath(QStringLiteral("tampered-input-rejected")));
    tamperedOutput.insert("run_id", "tampered-grandchild-rejected");
    tamperedConfiguration.insert("output", tamperedOutput);
    ScenarioDocument tamperedScenario;
    QVERIFY2(tamperedScenario.setConfiguration(tamperedConfiguration, &error), qPrintable(error));
    const QString tamperedConfigPath = root.filePath(QStringLiteral("tampered-input-scenario.json"));
    QVERIFY2(tamperedScenario.save(tamperedConfigPath, &error), qPrintable(error));
    // A whitespace-only edit remains valid ASC but must break the admitted
    // canonical input identity, including a grandchild not used by root FV.
    const QByteArray originalGrandchild = readBytes(grandchild.gridPath);
    QVERIFY(!originalGrandchild.isEmpty());
    QVERIFY(writeBytes(grandchild.gridPath, originalGrandchild + "\n"));
    const bool qtRejected = !PreparedDomain::load(prepared->manifestPath, &error).has_value();
    const auto tampered = invoke({"run", "--config", tamperedConfigPath, "--backend-exe", simulator,
        "--minimum-free-bytes", "1", "--maximum-staging-bytes", "67108864",
        "--maximum-memory-bytes", "536870912", "--timeout-seconds", "40"}, root.path());
    const bool restored = writeBytes(grandchild.gridPath, originalGrandchild);
    QVERIFY(restored);
    QVERIFY(qtRejected);
    QVERIFY2(tampered.completed && tampered.exitCode != 0, qPrintable(tampered.description));
    const QString rejectedDirectory = tamperedOutput.value("directory").toString();
    const auto rejectedManifest = TerminalRunManifest::load(rejectedDirectory,
        tamperedOutput.value("run_id").toString());
    QVERIFY2(rejectedManifest.isValid(), qPrintable(rejectedManifest.error()));
    QVERIFY(!rejectedManifest.succeeded());
    QCOMPARE(rejectedManifest.exitCode(), tampered.exitCode);
    const auto rejectedDocument = readObject(QDir(rejectedDirectory).filePath("run_manifest.json"));
    QVERIFY(!rejectedDocument.isEmpty());
    const auto rejectedOutcome = rejectedDocument.value("terminal_outcome").toObject();
    QVERIFY(!rejectedOutcome.isEmpty());
    // Native validation may report a generic console summary and preserve the
    // actual snapshot failure only in terminal_outcome.details. Inspect only
    // this outcome, never effective_config, whose inputs always contain hashes.
    const QString rejectionEvidence = tampered.output + QLatin1Char('\n') +
        QString::fromUtf8(QJsonDocument(rejectedOutcome).toJson(QJsonDocument::Indented));
    QVERIFY2(rejectionEvidence.contains("verified_input_snapshot_hash_mismatch"),
        qPrintable(tampered.description + QLatin1Char('\n') + rejectionEvidence));
    QVERIFY(writeBytes(root.filePath(QStringLiteral("tampered-input-rejection.txt")), rejectionEvidence.toUtf8()));

    command = invoke({"run", "--config", configPath, "--backend-exe", simulator,
        "--minimum-free-bytes", "1", "--maximum-staging-bytes", "67108864",
        "--maximum-memory-bytes", "536870912", "--timeout-seconds", "40"}, root.path());
    QVERIFY2(command.succeeded(), qPrintable(command.description));
    const auto manifest = TerminalRunManifest::load(runDirectory, runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QVERIFY(manifest.succeeded());
    QVERIFY(manifest.artifactsVerified());

    ResultDataset result;
    result.setExpectedGridDims(Rows, Columns);
    QVERIFY2(result.loadRunPackage(runDirectory, runId, &error), qPrintable(error));
    QCOMPARE(result.runId(), runId);
    const auto resultGeometry = result.preparedGeometry();
    QVERIFY(resultGeometry);
    QCOMPARE(resultGeometry->rows(), Rows);
    QCOMPARE(resultGeometry->columns(), Columns);
    QCOMPARE(resultGeometry->xllCorner(), 0.0);
    QCOMPARE(resultGeometry->yllCorner(), 0.0);
    QCOMPARE(resultGeometry->cellSize(), 1.0);
    QVERIFY(resultGeometry->rasterSouthToNorth());
    QVERIFY(!resultGeometry->edges().isEmpty());
    if (dg) QCOMPARE(resultGeometry->triangleCount(), prepared->meshTriangles.size());
    else QCOMPARE(resultGeometry->hierarchyLevelCount(), 4);
    for (const auto& type : {QStringLiteral("water_surface_elevation"),
             QStringLiteral("maximum_water_surface_elevation"), QStringLiteral("x_velocity"), QStringLiteral("y_velocity")}) {
        const QString id = datasetOfType(result, type);
        QVERIFY2(!id.isEmpty(), qPrintable(QStringLiteral("Missing %1: %2").arg(type, result.datasetIds().join(", "))));
        const auto metadata = result.datasetMetadata(id);
        QVERIFY(metadata);
        QCOMPARE(metadata->timestep, quint64{Steps});
        QCOMPARE(metadata->timeSeconds, Steps * StepSeconds);
        QCOMPARE(metadata->horizontalCrs, QStringLiteral("EPSG:32654"));
        QCOMPARE(metadata->verticalDatum, QStringLiteral("MSL"));
        QCOMPARE(metadata->orientation, QStringLiteral("x_rows_y_columns"));
        const auto frame = result.frame(id);
        QVERIFY(frame);
        QCOMPARE(frame->rows, Rows);
        QCOMPARE(frame->cols, Columns);
        QVERIFY(std::all_of(frame->values.cbegin(), frame->values.cend(), [](const double value) {
            return std::isfinite(value);
        }));
    }
    const auto eta = result.frame(datasetOfType(result, "water_surface_elevation"));
    QVERIFY(eta);
    QVERIFY(*std::max_element(eta->values.cbegin(), eta->values.cend()) > 0.001);
    const auto initialEta = result.frame(0);
    QVERIFY2(initialEta, "An admitted step-zero snapshot is required to compare actual evolution.");
    double maximumEtaChange = 0.0;
    double positiveEta = 0.0;
    double weightedX = 0.0;
    double weightedY = 0.0;
    for (int row = 0; row < Rows; ++row) {
        for (int column = 0; column < Columns; ++column) {
            maximumEtaChange = std::max(maximumEtaChange,
                std::abs(eta->value(row, column) - initialEta->value(row, column)));
            const double weight = std::max(0.0, initialEta->value(row, column));
            positiveEta += weight;
            weightedX += weight * (column + 0.5);
            weightedY += weight * (Rows - row - 0.5);
        }
    }
    QVERIFY2(maximumEtaChange > 1e-9, "Final eta must differ from the actual admitted initial snapshot.");
    QVERIFY(positiveEta > 0.0);
    // This asymmetric source is also an orientation test. The canonical
    // native raster is south-first; Qt must present the prepared northern row.
    QVERIFY(std::abs(weightedX / positiveEta - 2.5) < 0.5);
    QVERIFY(std::abs(weightedY / positiveEta - 7.5) < 0.5);
    const auto u = result.frame(datasetOfType(result, "x_velocity"));
    const auto v = result.frame(datasetOfType(result, "y_velocity"));
    QVERIFY(u);
    QVERIFY(v);
    double maximumVelocity = 0.0;
    for (std::size_t cell = 0; cell < u->values.size(); ++cell)
        maximumVelocity = std::max(maximumVelocity, std::hypot(u->values.at(cell), v->values.at(cell)));
    QVERIFY2(maximumVelocity > 1e-7, "The initial zero momenta must evolve under the source gradient.");

    const QString diagnosticId = dg ? QStringLiteral("diagnostics_summary") : QStringLiteral("hierarchy_diagnostics");
    const auto diagnostics = readObject(manifest.artifactPath(diagnosticId));
    QVERIFY2(!diagnostics.isEmpty(), qPrintable(QStringLiteral("Missing or invalid native %1").arg(diagnosticId)));
    QCOMPARE(diagnostics.value("schema_version").toInt(), 1);
    QCOMPARE(diagnostics.value("solver").toString(), solverId);
    QVERIFY(diagnostics.value("initial_volume_m3").isDouble());
    QVERIFY(diagnostics.value("final_volume_m3").isDouble());
    const double initialVolume = diagnostics.value("initial_volume_m3").toDouble();
    const double finalVolume = diagnostics.value("final_volume_m3").toDouble();
    QVERIFY(std::isfinite(initialVolume));
    QVERIFY(std::isfinite(finalVolume));
    QVERIFY(initialVolume > 200.0);
    const double relativeVolumeError = std::abs(finalVolume - initialVolume) / initialVolume;
    QVERIFY2(relativeVolumeError < 1e-8,
        qPrintable(QStringLiteral("Closed-domain native mass error: %1").arg(relativeVolumeError, 0, 'g', 17)));
    if (dg) {
        QCOMPARE(readBytes(manifest.artifactPath("computational_mesh")), meshBytes);
        QCOMPARE(diagnostics.value("mesh_sha256").toString(), sha256(meshBytes));
        QCOMPARE(diagnostics.value("prepared_domain_sha256").toString(), prepared->manifestSha256);
        QCOMPARE(diagnostics.value("elements").toInt(), prepared->meshTriangles.size());
        QCOMPARE(diagnostics.value("nodes").toInt(), prepared->meshNodes.size());
        QCOMPARE(diagnostics.value("degrees_of_freedom").toInt(), prepared->meshTriangles.size() * 18);
        QCOMPARE(diagnostics.value("accepted_steps").toInt(), Steps);
        QCOMPARE(diagnostics.value("scientific_validation").toString(), QStringLiteral("not_claimed"));
        QCOMPARE(diagnostics.value("projection_method").toString(), QStringLiteral("dg_p2_root_cell_center"));
        QVERIFY(diagnostics.value("maximum_state_change_from_initial").toDouble() > 1e-7);
        QVERIFY(diagnostics.value("minimum_depth_m").toDouble() > 0.0);
        const QByteArray state = readBytes(manifest.artifactPath("dg_state"));
        QVERIFY(state.startsWith("element_id,center_x_m,center_y_m,area_m2,mean_depth_m,mean_hu_m2_s,mean_hv_m2_s,mean_eta_m,"));
        QCOMPARE(state.count('\n'), prepared->meshTriangles.size() + 1);
        const auto stateLines = state.split('\n');
        double nativeVolume = 0.0;
        double nativeArea = 0.0;
        for (qsizetype index = 1; index + 1 < stateLines.size(); ++index) {
            const auto fields = stateLines.at(index).split(',');
            QCOMPARE(fields.size(), qsizetype{32});
            for (const auto& field : fields) {
                bool ok = false;
                const double value = field.toDouble(&ok);
                QVERIFY(ok && std::isfinite(value));
            }
            const double area = fields.at(3).toDouble();
            const double h = fields.at(4).toDouble();
            QVERIFY(area > 0.0);
            QVERIFY(h > 0.0);
            nativeArea += area;
            nativeVolume += area * h;
        }
        QVERIFY(std::abs(nativeArea - 100.0) < 1e-10);
        QVERIFY(std::abs(nativeVolume - finalVolume) < 1e-10);
    } else {
        QCOMPARE(diagnostics.value("level_count").toInt(), 4);
        // Root: 100-9-4, child A: 36-4, grandchild:16, sibling B:16.
        QCOMPARE(diagnostics.value("active_leaf_count").toInt(), 151);
        QCOMPARE(diagnostics.value("completed_steps").toInt(), Steps);
        QCOMPARE(diagnostics.value("time_seconds").toDouble(), Steps * StepSeconds);
        QCOMPARE(diagnostics.value("advancement_model").toString(), QStringLiteral("global_synchronized_ssprk2_shared_flux_v1"));
        QCOMPARE(diagnostics.value("projection_model").toString(), QStringLiteral("area_weighted_active_leaf_to_root_v1"));
        const QByteArray geometry = readBytes(manifest.artifactPath("hierarchy_geometry"));
        const QByteArray state = readBytes(manifest.artifactPath("hierarchy_state"));
        QVERIFY(!geometry.isEmpty());
        QVERIFY(!state.isEmpty());
        QVERIFY(geometry.contains("child_a"));
        QVERIFY(geometry.contains("grandchild"));
        QVERIFY(geometry.contains("child_b"));
        // Includes covered parents, so area restriction is observable.
        QCOMPARE(geometry.count('\n'), 100 + 36 + 16 + 16 + 1);
        QCOMPARE(state.count('\n'), 100 + 36 + 16 + 16 + 1);
        const auto geometryLines = geometry.split('\n');
        const auto stateLines = state.split('\n');
        QCOMPARE(geometryLines.front(), QByteArray("level_id,parent_id,column,north_row,x_m,y_m,cell_size_m,elevation_m,active,area_m2"));
        QCOMPARE(stateLines.front(), QByteArray("level_id,column,north_row,h_m,hu_m2_s,hv_m2_s,active"));
        struct Cell {
            QByteArray level;
            int row = 0;
            int column = 0;
            double x = 0.0;
            double y = 0.0;
            double size = 0.0;
            double area = 0.0;
            double h = 0.0;
            double hu = 0.0;
            double hv = 0.0;
            bool active = false;
        };
        QVector<Cell> cells;
        cells.reserve(168);
        QMap<QByteArray, double> levelDischarge;
        double leafVolume = 0.0;
        double leafArea = 0.0;
        int leafCount = 0;
        for (qsizetype index = 1; index + 1 < geometryLines.size(); ++index) {
            const auto geometryFields = geometryLines.at(index).split(',');
            const auto stateFields = stateLines.at(index).split(',');
            QCOMPARE(geometryFields.size(), qsizetype{10});
            QCOMPARE(stateFields.size(), qsizetype{7});
            QCOMPARE(geometryFields.at(0), stateFields.at(0));
            QCOMPARE(geometryFields.at(2), stateFields.at(1));
            QCOMPARE(geometryFields.at(3), stateFields.at(2));
            QCOMPARE(geometryFields.at(8), stateFields.at(6));
            for (const auto& fields : {geometryFields.mid(2), stateFields.mid(1)}) {
                for (const auto& field : fields) {
                    bool ok = false;
                    const double value = field.toDouble(&ok);
                    QVERIFY(ok && std::isfinite(value));
                }
            }
            Cell cell;
            cell.level = geometryFields.at(0);
            cell.column = geometryFields.at(2).toInt();
            cell.row = geometryFields.at(3).toInt();
            cell.x = geometryFields.at(4).toDouble();
            cell.y = geometryFields.at(5).toDouble();
            cell.size = geometryFields.at(6).toDouble();
            cell.area = geometryFields.at(9).toDouble();
            cell.h = stateFields.at(3).toDouble();
            cell.hu = stateFields.at(4).toDouble();
            cell.hv = stateFields.at(5).toDouble();
            QVERIFY(geometryFields.at(8) == "0" || geometryFields.at(8) == "1");
            cell.active = geometryFields.at(8) == "1";
            QVERIFY(cell.h > 0.0);
            QCOMPARE(cell.area, cell.size * cell.size);
            levelDischarge[cell.level] = std::max(levelDischarge.value(cell.level), std::hypot(cell.hu, cell.hv));
            if (cell.active) {
                ++leafCount;
                leafArea += cell.area;
                leafVolume += cell.area * cell.h;
            }
            if (cell.level == "root") {
                QVERIFY(std::abs(cell.h - 2.0 - eta->value(cell.row, cell.column)) < 1e-11);
            }
            cells.push_back(cell);
        }
        QCOMPARE(leafCount, 151);
        QCOMPARE(leafArea, 100.0);
        QVERIFY(std::abs(leafVolume - finalVolume) < 1e-10);
        QVERIFY(levelDischarge.value("root") > 1e-7);
        QVERIFY(levelDischarge.value("child_a") > 1e-7);
        QVERIFY(levelDischarge.value("grandchild") > 1e-7);
        for (const auto& parent : cells) {
            if (parent.active) continue;
            double coveredArea = 0.0;
            double coveredH = 0.0;
            double coveredHu = 0.0;
            double coveredHv = 0.0;
            for (const auto& leaf : cells) {
                if (!leaf.active || std::abs(leaf.x - parent.x) >= parent.size * 0.5 ||
                    std::abs(leaf.y - parent.y) >= parent.size * 0.5) continue;
                coveredArea += leaf.area;
                coveredH += leaf.area * leaf.h;
                coveredHu += leaf.area * leaf.hu;
                coveredHv += leaf.area * leaf.hv;
            }
            QCOMPARE(coveredArea, parent.area);
            QVERIFY(std::abs(coveredH / coveredArea - parent.h) < 1e-11);
            QVERIFY(std::abs(coveredHu / coveredArea - parent.hu) < 1e-11);
            QVERIFY(std::abs(coveredHv / coveredArea - parent.hv) < 1e-11);
        }
    }
    const QString geometryArtifactId = dg ? QStringLiteral("computational_mesh") : QStringLiteral("hierarchy_geometry");
    const QString nativeGeometryPath = manifest.artifactPath(geometryArtifactId);
    const QByteArray originalGeometry = readBytes(nativeGeometryPath);
    QVERIFY(!originalGeometry.isEmpty());
    QVERIFY(writeBytes(nativeGeometryPath, originalGeometry + "\n"));
    const bool rejectedGeometry = !result.loadRunPackage(runDirectory, runId, &error);
    const bool restoredGeometry = writeBytes(nativeGeometryPath, originalGeometry);
    QVERIFY(restoredGeometry);
    QVERIFY(rejectedGeometry);
    QCOMPARE(result.runId(), runId);
    QVERIFY(result.preparedGeometry() == resultGeometry);
    QVERIFY2(TerminalRunManifest::load(runDirectory, runId).isValid(), "Restored native evidence must verify.");
    qInfo().noquote() << "HIERARCHY_DG_WORKFLOW_PASS" << solverId
        << "levels=4 deepest_depth=2 active_leaf_cells=151 mesh_triangles=" << prepared->meshTriangles.size()
        << "maximum_velocity_m_s=" << maximumVelocity << "maximum_eta_change_m=" << maximumEtaChange
        << "relative_volume_error=" << relativeVolumeError
        << "evidence=" << retainedPath;
}

void HierarchyDgWorkflowTests::dgRejectsPositiveTerrain()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString retainedPath = evidenceRoot.isEmpty() ? QString()
        : QDir(evidenceRoot).filePath(QStringLiteral("dg-land-rejected"));
    QVERIFY2(retainedPath.isEmpty() || !QFileInfo::exists(retainedPath),
        "Evidence destinations must be new directories.");
    const QDir root(retainedPath.isEmpty() ? temporary.path() : retainedPath);
    QVERIFY(QDir().mkpath(root.path()));
    const QString inputPath = root.filePath(QStringLiteral("positive-terrain.asc"));
    const QString definitionPath = root.filePath(QStringLiteral("hierarchy-definition.json"));
    const QString preparedPath = root.filePath(QStringLiteral("prepared"));
    QVERIFY(writeBytes(inputPath, flatGrid(true)));
    QVERIFY(writeBytes(definitionPath, hierarchyDefinition()));
    auto command = invoke({"prepare-domain", "--input", inputPath, "--output-dir", preparedPath,
        "--crs", "EPSG:32654", "--vertical-datum", "MSL", "--mesh", "--definition", definitionPath}, root.path());
    QVERIFY2(command.succeeded(), qPrintable(command.description));
    QString error;
    const auto prepared = PreparedDomain::load(QDir(preparedPath).filePath("prepared-domain.json"), &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    QVERIFY(!prepared->buildRunupConfiguration(optionsFor("prepared-mesh-dg-cpu"), &error).has_value());
    QVERIFY2(error.contains("fully wet", Qt::CaseInsensitive), qPrintable(error));

    // Simulate an operator editing a valid, fully bound FV scenario to request
    // DG. Native admission must independently guard the existing DG kernel's
    // fully wet capability, even when the Qt factory was bypassed.
    auto configuration = prepared->buildRunupConfiguration(optionsFor("prepared-hierarchy-fv-cpu"), &error);
    QVERIFY2(configuration.has_value(), qPrintable(error));
    auto solver = configuration->value("solver").toObject();
    solver.insert("id", "prepared-mesh-dg-cpu");
    // Keep the requested P2 profile structurally valid so admission reaches
    // its independent fully-wet terrain check. FV time stepping is not a
    // P2 solver option.
    auto solverOptions = solver.value("options").toObject();
    solverOptions.remove("time_stepping");
    solver.insert("options", solverOptions);
    configuration->insert("solver", solver);
    auto domain = configuration->value("domain").toObject();
    domain.insert("shoreline_model", "fixed");
    domain.insert("wet_dry_model", "none");
    configuration->insert("domain", domain);
    auto output = configuration->value("output").toObject();
    const QString runDirectory = root.filePath(QStringLiteral("rejected-dg-output"));
    output.insert("directory", runDirectory);
    output.insert("run_id", "positive-terrain-dg-rejected");
    configuration->insert("output", output);
    ScenarioDocument scenario;
    QVERIFY2(scenario.setConfiguration(*configuration, &error), qPrintable(error));
    const QString configPath = root.filePath(QStringLiteral("unsupported-dg-scenario.json"));
    QVERIFY2(scenario.save(configPath, &error), qPrintable(error));
    const auto dryRun = invoke({"config", "--dry-run", "--config", configPath}, root.path());
    // Structural validation is allowed; wet admission requires loading the
    // bound files and is independently enforced by native run execution.
    QVERIFY2(dryRun.succeeded(), qPrintable(dryRun.description));
    command = invoke({"run", "--config", configPath, "--backend-exe", simulator,
        "--minimum-free-bytes", "1", "--maximum-staging-bytes", "67108864",
        "--maximum-memory-bytes", "536870912", "--timeout-seconds", "40"}, root.path());
    QVERIFY2(command.completed && command.exitCode != 0, qPrintable(command.description));
    QVERIFY2(command.output.contains("prepared_dg_dry_domain"), qPrintable(command.description));
    QVERIFY(writeBytes(root.filePath(QStringLiteral("native-rejection.txt")),
        dryRun.output.toUtf8() + "\n" + command.output.toUtf8()));
    qInfo().noquote() << "DG_POSITIVE_TERRAIN_REJECTED" << "evidence=" << retainedPath;
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QStringList arguments = application.arguments();
    const auto option = arguments.indexOf(QStringLiteral("--simulator"));
    if (option < 0 || option + 1 >= arguments.size()) {
        qCritical("--simulator <fresh tsunami-cpu executable> is required");
        return 2;
    }
    simulator = QFileInfo(arguments.at(option + 1)).absoluteFilePath();
    arguments.removeAt(option + 1);
    arguments.removeAt(option);
    const auto evidenceOption = arguments.indexOf(QStringLiteral("--evidence-root"));
    if (evidenceOption >= 0) {
        if (evidenceOption + 1 >= arguments.size()) return 2;
        evidenceRoot = QFileInfo(arguments.at(evidenceOption + 1)).absoluteFilePath();
        arguments.removeAt(evidenceOption + 1);
        arguments.removeAt(evidenceOption);
    }
    if (!QFileInfo(simulator).isFile()) {
        qCritical("The explicit simulator executable is missing");
        return 2;
    }
    HierarchyDgWorkflowTests tests;
    return QTest::qExec(&tests, arguments);
}

#include "HierarchyDgWorkflowTests.moc"
