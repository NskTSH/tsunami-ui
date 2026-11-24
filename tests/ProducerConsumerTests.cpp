#include "model/GaugeSeries.h"
#include "model/ResultDataset.h"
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
constexpr int Rows = 3;
constexpr int Columns = 6;
constexpr double StepSeconds = 0.001;
constexpr double StillWater = 0.2;

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

double Depth(const int northFirstRow, const int column)
{
    // Neither symmetric nor square: a transpose or north/south inversion changes
    // the expected value at every corner. This is an IO fixture, not a benchmark.
    return 2.0 + 0.6 * northFirstRow + 0.1 * column;
}

bool Invoke(const QStringList& arguments, const QString& directory, QString* error)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.setProcessChannelMode(QProcess::MergedChannels);
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto& key : environment.keys()) {
        if (key.startsWith(QStringLiteral("TSUNAMI_")) ||
            key.startsWith(QStringLiteral("NSKTSH_"))) environment.remove(key);
    }
    environment.insert(QStringLiteral("OMP_NUM_THREADS"), QStringLiteral("1"));
    process.setProcessEnvironment(environment);
    process.start(simulator, arguments);
    if (!process.waitForStarted(5000)) {
        *error = process.errorString();
        return false;
    }
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(5000);
        *error = QStringLiteral("Producer exceeded its 30-second test bound: ") +
            QString::fromUtf8(process.readAll()).left(16000);
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        *error = QStringLiteral("Producer exit %1, arguments %2\n%3")
            .arg(process.exitCode()).arg(arguments.join(QLatin1Char(' ')),
                QString::fromUtf8(process.readAll()).left(16000));
        return false;
    }
    return true;
}

bool Prepare(const QString& root, const QString& runId, QJsonObject* config, QString* error)
{
    const QDir directory(root);
    const auto bathymetry = directory.filePath(QStringLiteral("input.asc"));
    const auto parameters = directory.filePath(QStringLiteral("input.par"));
    QByteArray asc("ncols 6\nnrows 3\nxllcorner 500000\nyllcorner 4000000\n"
                   "cellsize 30\nNODATA_value -9999\n");
    for (int row = 0; row < Rows; ++row) {
        for (int column = 0; column < Columns; ++column) {
            if (column > 0) asc += ' ';
            asc += QByteArray::number(-Depth(row, column), 'g', 17);
        }
        asc += '\n';
    }
    if (!Write(bathymetry, asc) || !Write(parameters,
        "1.2.0\n0.001 3 1 1 0 0\n0 30 0 30 0 0\n1 1 0.001\nCartesian\n")) {
        *error = QStringLiteral("Cannot write isolated producer inputs.");
        return false;
    }
    const QString configPath = directory.filePath(QStringLiteral("run-config.json"));
    if (!Invoke({QStringLiteral("config"), QStringLiteral("import-par"),
                 QStringLiteral("--par"), parameters,
                 QStringLiteral("--bathymetry"), bathymetry,
                 QStringLiteral("--output-dir"), directory.filePath(runId),
                 QStringLiteral("--run-id"), runId,
                 QStringLiteral("--solver-version"), QStringLiteral("1.0.0"),
                 QStringLiteral("--execution-mode"), QStringLiteral("developer"),
                 QStringLiteral("--snapshot-interval-steps"), QStringLiteral("2"),
                 QStringLiteral("--save-velocities"), QStringLiteral("true"),
                 QStringLiteral("--save-bathymetry"), QStringLiteral("true"),
                 QStringLiteral("--checkpoints-enabled"), QStringLiteral("false"),
                 QStringLiteral("--gauge"), QStringLiteral("southwest:500015:4000015"),
                 QStringLiteral("--gauge"), QStringLiteral("northeast:500165:4000075"),
                 QStringLiteral("--gauge-sample-interval-steps"), QStringLiteral("2"),
                 QStringLiteral("--output-config"), configPath}, root, error)) return false;
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(Read(configPath), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        *error = QStringLiteral("Producer did not emit a valid canonical RunConfig.");
        return false;
    }
    *config = document.object();
    return true;
}

QJsonObject CoastalConfig(QJsonObject config, const QString& root)
{
    const auto path = QDir(root).filePath(QStringLiteral("input.asc"));
    const auto hash = QString::fromLatin1(QCryptographicHash::hash(Read(path), QCryptographicHash::Sha256).toHex());
    const QJsonObject asset{{"path", path}, {"role", "topobathymetry"}, {"sha256", hash}};
    const QJsonObject provenance{
        {"resampling_pipeline", "identity_test_v1"}, {"resampling_pipeline_sha256", hash},
        {"sources", QJsonArray{QJsonObject{
            {"axis_order", "easting,northing"}, {"horizontal_crs", "EPSG:32654"},
            {"id", "ui_producer_consumer_fixture"}, {"license", "test-only"},
            {"role", "seamless_topobathymetry"}, {"uri", "urn:nsktsh:test:ui-producer-consumer"},
            {"version", "1"}, {"vertical_datum", "MSL"}, {"vertical_units", "m"},
            {"vertical_value_convention", "elevation_positive_up"}}}}};
    const QJsonObject raster{{"asset", asset}, {"format", "esri_ascii_grid"},
        {"gap_fill_rule", "reject"}, {"nodata_policy", "reject"}, {"provenance", provenance},
        {"resolution_x", 30}, {"resolution_y", 30}, {"value_uncertainty", 0.0},
        {"value_semantics", QJsonObject{{"quantity", "bed_elevation"}, {"units", "m"}}}};
    config.insert("bathymetry", QJsonObject{{"asset_role", "topobathymetry"},
        {"format", "esri_ascii_grid"}, {"generation_model", "input"},
        {"minimum_calculation_depth", 0.001}});
    config.insert("coastal_data", QJsonObject{
        {"schema_version", 1}, {"axis_order", "easting,northing"}, {"extensions", QJsonObject{}},
        {"h_min", 0.001}, {"horizontal_crs", "EPSG:32654"}, {"minimum_display_channel_width", 30},
        {"minimum_display_island_area", 900}, {"roughness_representation", "excluded"},
        {"structures_representation", "excluded"}, {"shoreline_rule", "elevation_le_still_water"},
        {"still_water_level", StillWater}, {"topobathymetry", raster}, {"vertical_datum", "MSL"},
        {"vertical_datum_transformations", QJsonArray{}}, {"vertical_units", "m"},
        {"vertical_value_convention", "elevation_positive_up"},
        {"water_level_assumption", "still_water_only"}, {"wet_min", 0.0001}});
    config.insert("domain", QJsonObject{{"boundary_model", "reflective"},
        {"coordinate_system", "cartesian"}, {"friction_model", "none"},
        {"intermediate_boundary_model", "reflective"}, {"shoreline_model", "moving_hydrostatic_reconstruction"},
        {"structures_model", "none"}, {"wet_dry_model", "positivity_depth_threshold"}});
    config.insert("grid", QJsonObject{{"columns", Columns}, {"rows", Rows},
        {"generation_model", "input"}, {"registration", QJsonObject{
            {"first_cell_center_x", 500015}, {"first_cell_center_y", 4000015},
            {"model", "axis_aligned_cell_center_v1"}}},
        {"x", QJsonObject{{"spacing_model", "constant"}, {"step", 30}}},
        {"y", QJsonObject{{"spacing_model", "constant"}, {"step", 30}}}});
    config.insert("inputs", QJsonArray{asset});
    config.insert("sources", QJsonArray{});
    config.insert("product_scope", "moving_shoreline_runup");
    config.insert("solver", QJsonObject{{"id", "coastal-legacy-fv-cpu"}, {"version", "0.1.0-gated"},
        {"options", QJsonObject{
            {"cfl_step_policy", "fixed_reject_v1"}, {"flux_admissibility_policy", "positivity_clip_v1"},
            {"gravity_m_per_s2", "9.81"}, {"numerical_flux_policy", "hll_v1"},
            {"spatial_discretization", "hr_hll_first_order"}, {"stage_state_policy", "positivity_clip_v1"},
            {"time_integrator", "ssp_rk2"}, {"topographic_source_policy", "audusse_hydrostatic_face_v1"},
            {"velocity_desingularization_depth_m", "0.001"},
            {"wet_dry_deficit_policy", "signed_ssp_rk2_clip_budget_v1"}}}});
    auto output = config.value("output").toObject();
    output.insert("checkpoints_enabled", false);
    output.insert("checkpoint_interval_seconds", 0.0);
    output.remove("checkpoint_storage");
    output.insert("coastal_output_format", "portable_binary_text_v1");
    output.insert("run_package_storage", QJsonObject{{"schema_version", 1},
        {"maximum_total_bytes", 33554432}, {"minimum_free_bytes_after_write", 1},
        {"reservation_mode", "physical_preallocation_v1"}});
    config.insert("output", output);
    auto safety = config.value("safety").toObject();
    safety.insert("max_cfl", 0.45);
    config.insert("safety", safety);
    return config;
}

QString DatasetOfType(const ResultDataset& result, const QString& type)
{
    QString selected;
    quint64 latest = 0;
    for (const QString& id : result.datasetIds()) {
        const auto metadata = result.datasetMetadata(id);
        if (metadata && metadata->datasetType == type &&
            (selected.isEmpty() || metadata->timestep >= latest)) {
            latest = metadata->timestep;
            selected = id;
        }
    }
    return selected;
}
} // namespace

class ProducerConsumerTests : public QObject
{
    Q_OBJECT
private slots:
    void actualProducerPackages_data();
    void actualProducerPackages();
};

void ProducerConsumerTests::actualProducerPackages_data()
{
    QTest::addColumn<bool>("coastal");
    QTest::newRow("maccormack-frames-and-gauges") << false;
    QTest::newRow("coastal-fields-and-gauges") << true;
}

void ProducerConsumerTests::actualProducerPackages()
{
    QFETCH(bool, coastal);
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString runId = coastal ? QStringLiteral("ui-coastal") : QStringLiteral("ui-maccormack");
    const QString directory = QDir(temporary.path()).filePath(runId);
    QJsonObject config;
    QString error;
    QVERIFY2(Prepare(temporary.path(), runId, &config, &error), qPrintable(error));
    if (coastal) config = CoastalConfig(config, temporary.path());
    const QString configPath = QDir(temporary.path()).filePath(QStringLiteral("effective.json"));
    QVERIFY(Write(configPath, QJsonDocument(config).toJson(QJsonDocument::Compact)));
    QVERIFY2(Invoke({"config", "validate", "--config", configPath}, temporary.path(), &error), qPrintable(error));
    QVERIFY2(Invoke({"run", "--config", configPath, "--backend-exe", simulator,
                    "--minimum-free-bytes", "1", "--maximum-staging-bytes", "67108864",
                    "--maximum-memory-bytes", "536870912", "--timeout-seconds", "15"},
                   temporary.path(), &error), qPrintable(error));

    const auto manifest = TerminalRunManifest::load(directory, runId);
    QVERIFY2(manifest.isValid(), qPrintable(manifest.error()));
    QVERIFY(manifest.succeeded());
    QVERIFY(manifest.artifactsVerified());
    ResultDataset result;
    result.setExpectedGridDims(Rows, Columns);
    QVERIFY2(result.loadRunPackage(directory, runId, &error), qPrintable(error));
    QCOMPARE(result.runId(), runId);
    const QString etaId = DatasetOfType(result, QStringLiteral("water_surface_elevation"));
    QVERIFY(!etaId.isEmpty());
    const auto etaMetadata = result.datasetMetadata(etaId);
    QVERIFY(etaMetadata.has_value());
    QCOMPARE(etaMetadata->orientation, QStringLiteral("x_rows_y_columns"));
    QCOMPARE(etaMetadata->units, QStringLiteral("m"));
    QCOMPARE(etaMetadata->rows, quint64{Columns});
    QCOMPARE(etaMetadata->columns, quint64{Rows});
    QCOMPARE(etaMetadata->timestep, quint64{3});
    QCOMPARE(etaMetadata->timeSeconds, 3.0 * StepSeconds);
    const auto eta = result.frame(etaId);
    QVERIFY(eta);
    QCOMPARE(eta->rows, Rows);
    QCOMPARE(eta->cols, Columns);
    if (!coastal) {
        QCOMPARE(result.timesteps(), QList<int>({2, 3}));
        const auto first = result.datasetMetadata(result.seriesDatasetIds(etaId).first());
        QVERIFY(first.has_value());
        QCOMPARE(first->timeSeconds, 2.0 * StepSeconds);
    } else {
        QCOMPARE(etaMetadata->horizontalCrs, QStringLiteral("EPSG:32654"));
        QCOMPARE(etaMetadata->verticalDatum, QStringLiteral("MSL"));
    }
    const auto bathymetryId = DatasetOfType(result, QStringLiteral("bathymetry_depth"));
    QVERIFY(!bathymetryId.isEmpty());
    const auto bathymetry = result.frame(bathymetryId);
    QVERIFY(bathymetry);
    for (const auto& type : {QStringLiteral("x_velocity"), QStringLiteral("y_velocity")}) {
        const auto velocityId = DatasetOfType(result, type);
        QVERIFY(!velocityId.isEmpty());
        const auto metadata = result.datasetMetadata(velocityId);
        QVERIFY(metadata.has_value());
        QCOMPARE(metadata->units, QStringLiteral("m/s"));
        const auto velocity = result.frame(velocityId);
        QVERIFY(velocity);
        QCOMPARE(velocity->rows, Rows);
        QCOMPARE(velocity->cols, Columns);
        QVERIFY(std::all_of(velocity->values.cbegin(), velocity->values.cend(),
            [](const double value) { return std::isfinite(value); }));
    }
    for (int row = 0; row < Rows; ++row) {
        for (int column = 0; column < Columns; ++column) {
            const double expected = Depth(row, column) + (coastal ? StillWater : 0.0);
            QVERIFY2(std::abs(bathymetry->value(row, column) - expected) < 1e-12,
                qPrintable(QStringLiteral("Wrong north-first cell (%1,%2): got %3, expected %4")
                    .arg(row).arg(column).arg(bathymetry->value(row, column), 0, 'g', 17).arg(expected, 0, 'g', 17)));
            QVERIFY(std::isfinite(eta->value(row, column)));
            QVERIFY(std::abs(eta->value(row, column) - (coastal ? StillWater : 0.0)) < 1e-10);
        }
    }
    if (coastal) {
        const auto depth = result.frame(DatasetOfType(result, QStringLiteral("water_depth")));
        const auto wet = result.frame(DatasetOfType(result, QStringLiteral("wet_dry_mask")));
        QVERIFY(depth);
        QVERIFY(wet);
        for (int row = 0; row < Rows; ++row) {
            for (int column = 0; column < Columns; ++column) {
                QVERIFY(std::abs(depth->value(row, column) - (Depth(row, column) + StillWater)) < 1e-10);
                QCOMPARE(wet->value(row, column), 1.0);
            }
        }
    }
    GaugeSeries series;
    QVERIFY2(series.loadRunPackage(directory, runId, &error), qPrintable(error));
    QCOMPARE(series.runId(), runId);
    QCOMPARE(series.gaugeIds(), QStringList({QStringLiteral("southwest"), QStringLiteral("northeast")}));
    QCOMPARE(series.completedSteps(), QList<quint64>({0, 2, 3}));
    QCOMPARE(series.timeSeconds(), QList<double>({0.0, 2.0 * StepSeconds, 3.0 * StepSeconds}));
    QVERIFY(std::abs(series.etaValues(QStringLiteral("southwest")).last() - eta->value(2, 0)) < 1e-12);
    QVERIFY(std::abs(series.etaValues(QStringLiteral("northeast")).last() - eta->value(0, 5)) < 1e-12);
    const auto manifestJson = QJsonDocument::fromJson(Read(QDir(directory).filePath(QStringLiteral("run_manifest.json")))).object();
    const auto gauges = manifestJson.value("effective_config").toObject().value("output").toObject().value("gauges").toArray();
    QCOMPARE(gauges.size(), qsizetype{2});
    QCOMPARE(gauges.at(0).toObject().value("x").toDouble(), 500015.0);
    QCOMPARE(gauges.at(0).toObject().value("y").toDouble(), 4000015.0);
    QCOMPARE(gauges.at(1).toObject().value("x").toDouble(), 500165.0);
    QCOMPARE(gauges.at(1).toObject().value("y").toDouble(), 4000075.0);

    // Both runs are at rest, so equal eta values alone cannot prove that a
    // gauge sampled the correct corner. Check the producer's resolved native
    // indices as well: MacCormack rows run north to south, coastal rows south
    // to north, and both consumers display north-first raster rows.
    const auto gaugeMetadataPath = manifest.artifactPath(coastal
        ? QStringLiteral("legacy_coastal_fv_gauge_metadata_v1")
        : QStringLiteral("gauge_metadata"));
    QVERIFY(!gaugeMetadataPath.isEmpty());
    const auto gaugeMetadataLines = Read(gaugeMetadataPath).trimmed().split('\n');
    const qsizetype headerIndex = coastal ? 3 : 0;
    QCOMPARE(gaugeMetadataLines.size(), headerIndex + 3);
    QCOMPARE(gaugeMetadataLines.at(headerIndex).trimmed(), coastal
        ? QByteArray("fields=id,requested_x,requested_y,row,column,sampled_x,sampled_y,snap_distance_grid_units")
        : QByteArray("id,requested_x,requested_y,column,row,sampled_x,sampled_y,snap_distance_grid_units,horizontal_crs"));
    for (qsizetype index = 0; index < 2; ++index) {
        const auto values = gaugeMetadataLines.at(headerIndex + 1 + index).trimmed().split(',');
        QCOMPARE(values.size(), coastal ? qsizetype{8} : qsizetype{9});
        QCOMPARE(values.at(0), index == 0 ? QByteArray("southwest") : QByteArray("northeast"));
        const double expectedX = index == 0 ? 500015.0 : 500165.0;
        const double expectedY = index == 0 ? 4000015.0 : 4000075.0;
        QCOMPARE(values.at(1).toDouble(), expectedX);
        QCOMPARE(values.at(2).toDouble(), expectedY);
        QCOMPARE(values.at(5).toDouble(), expectedX);
        QCOMPARE(values.at(6).toDouble(), expectedY);
        bool columnOk = false;
        bool rowOk = false;
        const int nativeColumn = values.at(coastal ? 4 : 3).toInt(&columnOk);
        const int nativeRow = values.at(coastal ? 3 : 4).toInt(&rowOk);
        QVERIFY(columnOk && rowOk);
        QCOMPARE(nativeColumn, index == 0 ? 0 : Columns - 1);
        const int northFirstRow = index == 0 ? Rows - 1 : 0;
        QCOMPARE(nativeRow, coastal ? Rows - 1 - northFirstRow : northFirstRow);
    }

    // Consumer integrity is exercised on a real producer artifact, not a
    // handcrafted manifest: mutation must fail without replacing admitted data.
    const auto originalRunId = result.runId();
    QVERIFY(Write(manifest.artifactPath(etaMetadata->artifactId), "0\n"));
    QVERIFY(!result.loadRunPackage(directory, runId, &error));
    QCOMPARE(result.runId(), originalRunId);
    QVERIFY(result.cachedFrame(etaId) == eta);
    qInfo().noquote() << "PRODUCER_CONSUMER_PASS" << runId << "raster_shape=3x6 gauge_samples=3";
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
    if (!QFileInfo::exists(simulator)) {
        qCritical("The explicit simulator executable is missing");
        return 2;
    }
    ProducerConsumerTests tests;
    return QTest::qExec(&tests, arguments);
}

#include "ProducerConsumerTests.moc"
