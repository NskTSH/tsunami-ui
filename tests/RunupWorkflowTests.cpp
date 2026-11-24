#include "model/PreparedDomain.h"
#include "model/ResultDataset.h"
#include "model/ScenarioDocument.h"
#include "model/TerminalRunManifest.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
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
constexpr int Columns = 20;
constexpr int Steps = 200;
constexpr double StepSeconds = 0.01;
constexpr double WetThreshold = 0.0001;

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

bool invoke(const QStringList& arguments, const QString& directory, QString* error)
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
    if (!process.waitForStarted(5000)) {
        *error = QStringLiteral("Cannot start explicit simulator: %1\nArguments: %2")
            .arg(process.errorString(), arguments.join(QLatin1Char(' ')));
        return false;
    }
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(5000);
        *error = QStringLiteral("Runup workflow command exceeded its 30-second bound.\nArguments: %1\n%2")
            .arg(arguments.join(QLatin1Char(' ')), QString::fromUtf8(process.readAll()).left(16000));
        return false;
    }
    const QString output = QString::fromUtf8(process.readAll());
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        *error = QStringLiteral("Runup workflow exit %1.\nArguments: %2\n%3")
            .arg(process.exitCode()).arg(arguments.join(QLatin1Char(' ')), output.left(16000));
        return false;
    }
    return true;
}

double bedElevation(const int column)
{
    return column < 13 ? -1.0 : (column - 13) * 0.1;
}

QByteArray slopeGrid()
{
    QByteArray bytes("ncols 20\nnrows 10\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n");
    for (int row = 0; row < Rows; ++row) {
        for (int column = 0; column < Columns; ++column) {
            if (column) bytes += ' ';
            bytes += QByteArray::number(bedElevation(column), 'g', 17);
        }
        bytes += '\n';
    }
    return bytes;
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

} // namespace

class RunupWorkflowTests : public QObject
{
    Q_OBJECT
private slots:
    void preparedSlopeToInundation_data();
    void preparedSlopeToInundation();
};

void RunupWorkflowTests::preparedSlopeToInundation_data()
{
    QTest::addColumn<QString>("solverId");
    QTest::addColumn<bool>("patch");
    QTest::newRow("legacy-coastal-fv") << QStringLiteral("coastal-legacy-fv-cpu") << false;
    QTest::newRow("reference-coastal-fv") << QStringLiteral("coastal-fv-reference-cpu") << false;
    QTest::newRow("coupled-offshore-coastal-patch") << QStringLiteral("coastal-legacy-fv-cpu") << true;
}

void RunupWorkflowTests::preparedSlopeToInundation()
{
    QFETCH(QString, solverId);
    QFETCH(bool, patch);
    const bool reference = solverId == QLatin1String("coastal-fv-reference-cpu");
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString retainedPath = evidenceRoot.isEmpty() ? QString()
        : QDir(evidenceRoot).filePath(QString::fromLatin1(QTest::currentDataTag()));
    QVERIFY2(retainedPath.isEmpty() || !QFileInfo::exists(retainedPath),
        "Evidence destinations must be new directories.");
    if (!retainedPath.isEmpty()) QVERIFY(QDir().mkpath(retainedPath));
    const QDir root(retainedPath.isEmpty() ? temporary.path() : retainedPath);
    const QString inputPath = root.filePath(QStringLiteral("slope.asc"));
    const QString preparedPath = root.filePath(QStringLiteral("prepared"));
    QVERIFY(writeBytes(inputPath, slopeGrid()));
    QString error;
    QVERIFY2(invoke({"prepare-domain", "--input", inputPath, "--output-dir", preparedPath,
        "--crs", "EPSG:32654", "--vertical-datum", "MSL", "--mesh"}, root.path(), &error), qPrintable(error));
    const auto prepared = PreparedDomain::load(QDir(preparedPath).filePath("prepared-domain.json"), &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    QCOMPARE(prepared->rows, Rows);
    QCOMPARE(prepared->columns, Columns);
    QVERIFY(QFileInfo::exists(prepared->meshPath));
    QCOMPARE(prepared->manifest.value("mesh").toObject().value("node_count").toInt(), (Rows + 1) * (Columns + 1));
    QCOMPARE(prepared->manifest.value("mesh").toObject().value("triangle_count").toInt(), Rows * Columns * 2);
    for (int row = 0; row < Rows; ++row) {
        for (int column = 0; column < Columns; ++column)
            QCOMPARE(prepared->elevations.at(row * Columns + column), bedElevation(column));
    }

    RunupScenarioOptions options;
    options.solverId = solverId;
    options.stepSeconds = StepSeconds;
    options.steps = Steps;
    options.patchEnabled = patch;
    options.interfaceColumn = 8;
    options.patchRatio = 2;
    options.sourceLicense = "synthetic-test-only";
    options.sourceVersion = "1";
    options.waveEnabled = true;
    options.waveCenterX = 11.0;
    options.waveCenterY = 5.0;
    options.waveSemiAxisX = 3.0;
    options.waveSemiAxisY = 4.0;
    // A finite-amplitude integration fixture overtops the first positive
    // terrain cell despite coarse-grid diffusion. It is not a benchmark.
    options.waveAmplitude = 1.0;
    const auto configuration = prepared->buildRunupConfiguration(options, &error);
    QVERIFY2(configuration.has_value(), qPrintable(error));
    const auto output = configuration->value("output").toObject();
    const QString runDirectory = output.value("directory").toString();
    const QString runId = output.value("run_id").toString();
    QVERIFY(!runDirectory.isEmpty());
    QVERIFY(!runId.isEmpty());
    ScenarioDocument scenario;
    QVERIFY2(scenario.setConfiguration(*configuration, &error), qPrintable(error));
    const QString configPath = root.filePath(QStringLiteral("runup-scenario.json"));
    QVERIFY2(scenario.save(configPath, &error), qPrintable(error));
    QVERIFY2(invoke({"config", "validate", "--config", configPath}, root.path(), &error), qPrintable(error));
    QVERIFY2(invoke({"config", "--dry-run", "--config", configPath}, root.path(), &error), qPrintable(error));
    QVERIFY2(invoke({"run", "--config", configPath, "--backend-exe", simulator,
        "--minimum-free-bytes", "1", "--maximum-staging-bytes", "67108864",
        "--maximum-memory-bytes", "536870912", "--timeout-seconds", "25"}, root.path(), &error), qPrintable(error));

    const auto manifest = TerminalRunManifest::load(runDirectory, runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QVERIFY(manifest.succeeded());
    QVERIFY(manifest.artifactsVerified());
    ResultDataset result;
    result.setExpectedGridDims(Rows, Columns);
    QVERIFY2(result.loadRunPackage(runDirectory, runId, &error), qPrintable(error));
    QCOMPARE(result.runId(), runId);
    const QMap<QString, QString> expectedFields = reference ? QMap<QString, QString>{
        {"land_mask", "1"}, {"inundation_extent_mask", "1"}, {"maximum_inundation_depth", "m"},
        {"time_of_maximum_inundation_depth", "s"}, {"maximum_inundation_speed", "m/s"},
        {"first_inundation_arrival_time", "s"}, {"inundation_duration", "s"},
        {"scientific_unreliable_region_mask", "1"}} : QMap<QString, QString>{
        {"water_surface_elevation", "m"}, {"maximum_water_surface_elevation", "m"},
        {"x_velocity", "m/s"}, {"y_velocity", "m/s"}, {"water_depth", "m"},
        {"wet_dry_mask", "1"}, {"bathymetry_depth", "m"}};
    if (reference) QCOMPARE(result.datasetCount(), 8);
    for (auto iterator = expectedFields.cbegin(); iterator != expectedFields.cend(); ++iterator) {
        const QString id = datasetOfType(result, iterator.key());
        QVERIFY2(!id.isEmpty(), qPrintable(QStringLiteral("Missing field %1; available ids: %2")
            .arg(iterator.key(), result.datasetIds().join(", "))));
        const auto metadata = result.datasetMetadata(id);
        QVERIFY(metadata);
        QCOMPARE(metadata->units, iterator.value());
        QCOMPARE(metadata->horizontalCrs, QStringLiteral("EPSG:32654"));
        QCOMPARE(metadata->verticalDatum, QStringLiteral("MSL"));
        QCOMPARE(metadata->orientation, QStringLiteral("x_rows_y_columns"));
        QCOMPARE(metadata->rows, quint64{Columns});
        QCOMPARE(metadata->columns, quint64{Rows});
        const auto frame = result.frame(id);
        QVERIFY2(frame != nullptr, qPrintable(QStringLiteral("Cannot decode %1").arg(id)));
        QCOMPARE(frame->rows, Rows);
        QCOMPARE(frame->cols, Columns);
        QVERIFY(std::all_of(frame->values.cbegin(), frame->values.cend(), [](const double value) {
            return std::isfinite(value);
        }));
    }

    const QString depthId = datasetOfType(result, reference ? QStringLiteral("maximum_inundation_depth")
        : QStringLiteral("water_depth"));
    const auto depthMetadata = result.datasetMetadata(depthId);
    QVERIFY(depthMetadata);
    QCOMPARE(depthMetadata->timestep, quint64{Steps});
    QCOMPARE(depthMetadata->timeSeconds, Steps * StepSeconds);
    const auto depth = result.frame(depthId);
    QVERIFY(depth);
    const auto wet = result.frame(datasetOfType(result, reference ? QStringLiteral("inundation_extent_mask")
        : QStringLiteral("wet_dry_mask")));
    QVERIFY(wet);
    const auto land = reference ? result.frame(datasetOfType(result, "land_mask")) : nullptr;
    if (reference) QVERIFY(land);
    int wetLandCells = 0;
    double maximumLandDepth = 0.0;
    for (int row = 0; row < Rows; ++row) {
        for (int column = 0; column < Columns; ++column) {
            const double elevation = prepared->elevations.at(row * Columns + column);
            const double waterDepth = depth->value(row, column);
            QVERIFY(waterDepth >= 0.0);
            QVERIFY(wet->value(row, column) == 0.0 || wet->value(row, column) == 1.0);
            if (reference) QCOMPARE(land->value(row, column), elevation > 0.0 ? 1.0 : 0.0);
            if (elevation <= 0.0) continue;
            // Positive-terrain cells start dry: x >= 14.5 m is outside the
            // source's furthest x extent of 14 m. This proves actual inland
            // wetting, not merely an offshore wave or initial flooded cell.
            QVERIFY(column + 0.5 > options.waveCenterX + options.waveSemiAxisX);
            if (waterDepth > WetThreshold) {
                ++wetLandCells;
                maximumLandDepth = std::max(maximumLandDepth, waterDepth);
                QCOMPARE(wet->value(row, column), 1.0);
            }
        }
    }
    QVERIFY2(wetLandCells > 0, qPrintable(QStringLiteral("No initially dry positive-terrain cell inundated: solver=%1 patch=%2 steps=%3")
        .arg(solverId).arg(patch).arg(Steps)));
    QVERIFY(maximumLandDepth > WetThreshold);
    if (!reference) {
        const auto etaMaximum = result.frame(datasetOfType(result, "maximum_water_surface_elevation"));
        QVERIFY(etaMaximum);
        for (int row = 0; row < Rows; ++row) {
            for (int column = 14; column < Columns; ++column) {
                const double elevation = prepared->elevations.at(row * Columns + column);
                QVERIFY(etaMaximum->value(row, column) - elevation + 1e-10 >= depth->value(row, column));
            }
        }
    }

    // Real emitted raster integrity must remain fail-closed after tampering.
    const auto admittedDepth = result.cachedFrame(depthId);
    QFile originalDepthFile(manifest.artifactPath(depthMetadata->artifactId));
    QVERIFY(originalDepthFile.open(QIODevice::ReadOnly));
    const QByteArray originalDepth = originalDepthFile.readAll();
    originalDepthFile.close();
    QVERIFY(writeBytes(manifest.artifactPath(depthMetadata->artifactId), "0\n"));
    QVERIFY(!result.loadRunPackage(runDirectory, runId, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(result.runId(), runId);
    QVERIFY(result.cachedFrame(depthId) == admittedDepth);
    QVERIFY(writeBytes(manifest.artifactPath(depthMetadata->artifactId), originalDepth));
    QVERIFY2(TerminalRunManifest::load(runDirectory, runId).isValid(), "Restored evidence package must verify.");
    qInfo().noquote() << "RUNUP_WORKFLOW_PASS" << solverId << "patch=" << patch
        << "wet_land_cells=" << wetLandCells << "maximum_land_depth_m=" << maximumLandDepth
        << "mesh_triangles=" << Rows * Columns * 2 << "evidence=" << retainedPath;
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
    RunupWorkflowTests tests;
    return QTest::qExec(&tests, arguments);
}

#include "RunupWorkflowTests.moc"
