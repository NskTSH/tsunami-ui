#include "model/GaugeDefinition.h"
#include "model/GaugeSeries.h"
#include "model/TerminalRunManifest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <limits>
#include <bit>

namespace {
const QByteArray goodCsv(
    "completed_step,time_seconds,harbor_eta_m,coast_eta_m\n"
    "0,0,1,-2\n2,1.5,3.25,4\n5,3.75,-0.5,9\n");

QString Hash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QByteArray Read(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
QJsonObject Artifact(const QString& id, const QString& path, const QByteArray& bytes,
                     const QJsonArray& shape, const QString& dtype)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("path"), path},
            {QStringLiteral("media_type"), QStringLiteral("text/csv; charset=utf-8")},
            {QStringLiteral("required"), true}, {QStringLiteral("sha256"), Hash(bytes)},
            {QStringLiteral("shape"), shape}, {QStringLiteral("dtype"), dtype},
            {QStringLiteral("size_bytes"), static_cast<double>(bytes.size())}};
}
QString Package(const QString& root, const QString& runId, const QByteArray& csv = goodCsv,
                int rows = 3, int columns = 4,
                const QString& units = QStringLiteral("time_seconds_and_water_surface_elevation_m"),
                const QJsonObject& effective = {})
{
    const QString directory = QDir(root).filePath(runId);
    if (!QDir().mkpath(directory)) return {};
    const QString indexText = QStringLiteral(
        "NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=1\n"
        "dataset.0.id=gauge_timeseries\ndataset.0.artifact_id=gauge_timeseries\n"
        "dataset.0.dataset_type=point_gauge_timeseries\ndataset.0.timestep=5\n"
        "dataset.0.time_seconds=3.75\ndataset.0.rows=%2\ndataset.0.columns=%3\n"
        "dataset.0.orientation=observations_by_column_v1\ndataset.0.dtype=csv_float64\n"
        "dataset.0.units=%4\ndataset.0.horizontal_crs=EPSG:32654\n"
        "dataset.0.vertical_datum=MSL\ndataset.0.sha256=%5\n")
        .arg(runId).arg(rows).arg(columns).arg(units, Hash(csv));
    const QByteArray index = indexText.toUtf8();
    const QJsonArray artifacts{
        Artifact(QStringLiteral("gauge_timeseries"), QStringLiteral("gauges.csv"), csv,
                 {rows, columns}, QStringLiteral("point-gauge-timeseries-v1")),
        Artifact(QStringLiteral("result_index"), QStringLiteral("index.v1"), index,
                 {1}, QStringLiteral("result-index-v1"))};
    const QJsonObject manifest{
        {QStringLiteral("schema_version"), 1}, {QStringLiteral("run_id"), runId},
        {QStringLiteral("artifacts"), artifacts}, {QStringLiteral("build"), QJsonObject{}},
        {QStringLiteral("effective_config"), effective}, {QStringLiteral("runtime"), QJsonObject{}},
        {QStringLiteral("started_at_utc"), QStringLiteral("2026-09-22T00:00:00Z")},
        {QStringLiteral("finished_at_utc"), QStringLiteral("2026-09-22T00:00:01Z")},
        {QStringLiteral("terminal_outcome"), QJsonObject{
            {QStringLiteral("status"), QStringLiteral("completed")},
            {QStringLiteral("code"), QStringLiteral("completed")},
            {QStringLiteral("message"), QStringLiteral("Gauge test")},
            {QStringLiteral("exit_code"), 0}, {QStringLiteral("details"), QJsonArray{}}}}};
    if (!Write(QDir(directory).filePath(QStringLiteral("gauges.csv")), csv) ||
        !Write(QDir(directory).filePath(QStringLiteral("index.v1")), index) ||
        !Write(QDir(directory).filePath(QStringLiteral("run_manifest.json")),
               QJsonDocument(manifest).toJson(QJsonDocument::Compact))) return {};
    return directory;
}

QJsonObject TypedOutput()
{
    QByteArray bits(8, Qt::Uninitialized);
    qToLittleEndian<quint64>(std::bit_cast<quint64>(0.75), bits.data());
    const QJsonObject request{{"quantity", "water_surface_elevation"}, {"units", "m"},
        {"points", GaugeDefinitions::toJson({{"harbor", 0.125, 0.75}, {"coast", 1.125, 1.75}})},
        {"sample_interval_steps", "2"}, {"evaluation_method", 3}, {"steps", "5"},
        {"step_seconds_f64le", QString::fromLatin1(bits.toHex())}};
    return {{"schema_version", 1}, {"format", "nsktsh-solver-output-request"}, {"gauge_request", request},
        {"steps", "5"}, {"step_seconds_f64le", QString::fromLatin1(bits.toHex())}};
}
}

class GaugeTests : public QObject
{
    Q_OBJECT
private slots:
    void definitionsRoundTripAndRejectInvalid();
    void csvImportAndAtomicExport();
    void admittedSeriesRetainsIdentityAndSelectedValues();
    void malformedSeries_data();
    void malformedSeries();
    void retainedManifestRejectsChangedArtifacts();
    void cancellationPreservesPreviousSeries();
    void typedObservationsRequireTheCompleteDeclaredRequest_data();
    void typedObservationsRequireTheCompleteDeclaredRequest();
    void manifestBindingRejectsAValidSameRunReplacement();
    void disabledObservationContractIsValidAndRejectsUnsolicitedTables();
    void selfConsistentTruncatedGaugeHorizonCannotOverrideRasterPolicy();
};

void GaugeTests::selfConsistentTruncatedGaugeHorizonCannotOverrideRasterPolicy()
{
    QTemporaryDir root;
    const QByteArray csv("completed_step,time_seconds,harbor_eta_m,coast_eta_m\n"
        "0,0,1,-2\n2,1.5,3.25,4\n4,3,0.25,8\n5,3.75,-0.5,9\n");
    const QString directory = Package(root.path(), "cross-stream-horizon", csv, 4);
    const QString manifestPath = QDir(directory).filePath("run_manifest.json");
    const QString indexPath = QDir(directory).filePath("index.v1");
    const QByteArray raster("1 2\n3 4\n");
    QByteArray index = Read(indexPath);
    index.replace("dataset_count=1", "dataset_count=2");
    index += "dataset.1.id=eta\ndataset.1.artifact_id=eta\ndataset.1.dataset_type=water_surface_elevation\n"
        "dataset.1.timestep=10\ndataset.1.time_seconds=7.5\ndataset.1.rows=2\ndataset.1.columns=2\n"
        "dataset.1.orientation=x_rows_y_columns\ndataset.1.dtype=float64\ndataset.1.units=m\n"
        "dataset.1.horizontal_crs=EPSG:32654\ndataset.1.vertical_datum=MSL\ndataset.1.sha256=" + Hash(raster).toUtf8() + "\n";
    auto manifest = QJsonDocument::fromJson(Read(manifestPath)).object();
    auto artifacts = manifest.value("artifacts").toArray();
    artifacts[1] = Artifact("result_index", "index.v1", index, {2}, "result-index-v1");
    auto rasterArtifact = Artifact("eta", "eta.txt", raster, {2, 2}, "float64-text-matrix");
    rasterArtifact.insert("media_type", "text/plain; charset=utf-8");
    artifacts.append(rasterArtifact);
    manifest.insert("artifacts", artifacts);
    QVERIFY(Write(QDir(directory).filePath("eta.txt"), raster));
    QVERIFY(Write(indexPath, index));
    QVERIFY(Write(manifestPath, QJsonDocument(manifest).toJson(QJsonDocument::Compact)));
    GaugeSeries series;
    QString error;
    // Legacy admission proves the gauge table is complete for its own M=5
    // horizon, and its package also contains a valid final raster at N=10.
    QVERIFY2(series.loadRunPackage(directory, "cross-stream-horizon", &error), qPrintable(error));
    QCOMPARE(series.completedSteps(), QList<quint64>({0, 2, 4, 5}));
    const auto retainedSha = series.manifestSha256();
    auto output = TypedOutput();
    output.insert("steps", "10");
    manifest.insert("effective_config", QJsonObject{{"solver_output", output}});
    QVERIFY(Write(manifestPath, QJsonDocument(manifest).toJson(QJsonDocument::Compact)));
    QVERIFY(!series.loadRunPackage(directory, "cross-stream-horizon", &error));
    QVERIFY(error.contains("solver output horizon"));
    QCOMPARE(series.manifestSha256(), retainedSha);
    auto request = output.value("gauge_request").toObject();
    request.insert("points", QJsonArray{}); request.insert("sample_interval_steps", "0"); request.insert("evaluation_method", 0);
    output.insert("gauge_request", request);
    manifest.insert("effective_config", QJsonObject{{"solver_output", output}});
    QVERIFY(Write(manifestPath, QJsonDocument(manifest).toJson(QJsonDocument::Compact)));
    QVERIFY(!series.loadRunPackage(directory, "cross-stream-horizon", &error));
    QVERIFY(error.contains("solver output horizon"));
}

void GaugeTests::disabledObservationContractIsValidAndRejectsUnsolicitedTables()
{
    QTemporaryDir root;
    auto output = TypedOutput();
    auto request = output.value("gauge_request").toObject();
    request.insert("points", QJsonArray{});
    request.insert("sample_interval_steps", "0");
    request.insert("evaluation_method", 0);
    output.insert("gauge_request", request);
    const QJsonObject effective{{"solver_output", output}};
    const QString unsolicited = Package(root.path(), "disabled-with-table", goodCsv, 3, 4,
        "time_seconds_and_water_surface_elevation_m", effective);
    const auto admitted = TerminalRunManifest::load(unsolicited, "disabled-with-table");
    QVERIFY2(admitted.isValid() && admitted.artifactsVerified(), qPrintable(admitted.error()));
    GaugeSeries series;
    QString error;
    QVERIFY(!series.load(admitted, &error));
    QVERIFY(error.contains("unsolicited gauge table"));

    const QString empty = root.filePath("disabled-with-raster");
    QVERIFY(QDir().mkdir(empty));
    const QByteArray raster("1 2\n3 4\n");
    const QByteArray index("NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=disabled-with-raster\ndataset_count=1\n"
        "dataset.0.id=eta\ndataset.0.artifact_id=eta\ndataset.0.dataset_type=water_surface_elevation\n"
        "dataset.0.timestep=5\ndataset.0.time_seconds=3.75\ndataset.0.rows=2\ndataset.0.columns=2\n"
        "dataset.0.orientation=x_rows_y_columns\ndataset.0.dtype=float64\ndataset.0.units=m\n"
        "dataset.0.horizontal_crs=EPSG:32654\ndataset.0.vertical_datum=MSL\ndataset.0.sha256=" + Hash(raster).toUtf8() + "\n");
    auto manifest = QJsonDocument::fromJson(Read(QDir(unsolicited).filePath("run_manifest.json"))).object();
    manifest.insert("run_id", "disabled-with-raster");
    auto rasterArtifact = Artifact("eta", "eta.txt", raster, {2, 2}, "float64-text-matrix");
    rasterArtifact.insert("media_type", "text/plain; charset=utf-8");
    auto indexArtifact = Artifact("result_index", "index.v1", index, {1}, "result-index-v1");
    indexArtifact.insert("media_type", "text/plain; charset=utf-8");
    manifest.insert("artifacts", QJsonArray{rasterArtifact, indexArtifact});
    QVERIFY(Write(QDir(empty).filePath("eta.txt"), raster));
    QVERIFY(Write(QDir(empty).filePath("index.v1"), index));
    QVERIFY(Write(QDir(empty).filePath("run_manifest.json"), QJsonDocument(manifest).toJson(QJsonDocument::Compact)));
    const auto disabled = TerminalRunManifest::load(empty, "disabled-with-raster");
    QVERIFY2(disabled.isValid() && disabled.artifactsVerified(), qPrintable(disabled.error()));
    QVERIFY(!series.load(disabled, &error));
    QCOMPARE(error, QStringLiteral("This run requested no gauge observations."));
}

void GaugeTests::typedObservationsRequireTheCompleteDeclaredRequest_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"none", "missing-initial", "missing-interval", "off-cadence", "wrong-order", "wrong-id",
            "wrong-time", "unknown-method", "unbound-method", "noncanonical-interval", "zero-interval", "numeric-interval",
            "schema", "quantity", "units", "duplicate-points", "time-bits", "wrong-horizon", "empty-request", "missing-key",
            "extra-key", "overflow-samples", "nonobject-output"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void GaugeTests::typedObservationsRequireTheCompleteDeclaredRequest()
{
    QFETCH(QString, fault);
    QTemporaryDir root;
    QByteArray csv("completed_step,time_seconds,harbor_eta_m,coast_eta_m\n"
        "0,0,1,-2\n2,1.5,3.25,4\n4,3,0.25,8\n5,3.75,-0.5,9\n");
    int rows = 4;
    auto output = TypedOutput();
    auto request = output.value("gauge_request").toObject();
    if (fault == "missing-initial") { csv.replace("0,0,1,-2\n", ""); --rows; }
    else if (fault == "missing-interval") { csv.replace("4,3,0.25,8\n", ""); --rows; }
    else if (fault == "off-cadence") csv.replace("2,1.5", "1,0.75");
    else if (fault == "wrong-order") csv.replace("harbor_eta_m,coast_eta_m", "coast_eta_m,harbor_eta_m");
    else if (fault == "wrong-id") csv.replace("harbor_eta_m", "foreign_eta_m");
    else if (fault == "wrong-time") request.insert("step_seconds_f64le", "000000000000e03f");
    else if (fault == "unknown-method") request.insert("evaluation_method", 99);
    else if (fault == "unbound-method") request.insert("evaluation_method", 0);
    else if (fault == "noncanonical-interval") request.insert("sample_interval_steps", "02");
    else if (fault == "zero-interval") request.insert("sample_interval_steps", "0");
    else if (fault == "numeric-interval") request.insert("sample_interval_steps", 2);
    else if (fault == "schema") output.insert("schema_version", 2);
    else if (fault == "quantity") request.insert("quantity", "bed_elevation");
    else if (fault == "units") request.insert("units", "cm");
    else if (fault == "duplicate-points") {
        auto points = request.value("points").toArray(); points[1] = points[0]; request.insert("points", points);
    } else if (fault == "time-bits") request.insert("step_seconds_f64le", "not-a-double");
    else if (fault == "wrong-horizon") request.insert("steps", "6");
    else if (fault == "empty-request") request.insert("points", QJsonArray{});
    else if (fault == "missing-key") request.remove("sample_interval_steps");
    else if (fault == "extra-key") request.insert("ignore_missing_samples", true);
    else if (fault == "overflow-samples") { request.insert("steps", "18446744073709551615"); request.insert("sample_interval_steps", "1"); }
    output.insert("gauge_request", request);
    QJsonObject effective{{"solver_output", output}};
    if (fault == "nonobject-output") effective.insert("solver_output", "untyped");
    const QString plain = Package(root.path(), "legacy-control", csv, rows);
    GaugeSeries series;
    QString error;
    // The alternative tables are structurally and physically valid legacy
    // observations, proving that rejection below exercises the typed request.
    QVERIFY2(series.loadRunPackage(plain, "legacy-control", &error), qPrintable(error));
    const auto originalIds = series.gaugeIds();
    const auto originalSteps = series.completedSteps();
    const auto originalSha = series.manifestSha256();
    const QString typed = Package(root.path(), "typed", csv, rows, 4,
        "time_seconds_and_water_surface_elevation_m", effective);
    QVERIFY(!typed.isEmpty());
    if (fault == "none") {
        QVERIFY2(series.loadRunPackage(typed, "typed", &error), qPrintable(error));
        QCOMPARE(series.completedSteps(), QList<quint64>({0, 2, 4, 5}));
        QCOMPARE(series.gaugeIds(), QStringList({"harbor", "coast"}));
    } else {
        QVERIFY(!series.loadRunPackage(typed, "typed", &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(series.runId(), QStringLiteral("legacy-control"));
        QCOMPARE(series.gaugeIds(), originalIds);
        QCOMPARE(series.completedSteps(), originalSteps);
        QCOMPARE(series.manifestSha256(), originalSha);
    }
}

void GaugeTests::manifestBindingRejectsAValidSameRunReplacement()
{
    QTemporaryDir root;
    const QString path = Package(root.path(), "bound-gauges");
    const QString manifestPath = QDir(path).filePath("run_manifest.json");
    const QByteArray original = Read(manifestPath);
    const QString expected = Hash(original);
    GaugeSeries series;
    QString error;
    QVERIFY2(series.loadRunPackage(path, "bound-gauges", &error, {}, {}, expected), qPrintable(error));
    QCOMPARE(series.manifestSha256(), expected);
    auto changed = QJsonDocument::fromJson(original).object();
    changed.insert("runtime", QJsonObject{{"replacement", true}});
    const QByteArray replacement = QJsonDocument(changed).toJson(QJsonDocument::Compact);
    QVERIFY(Hash(replacement) != expected);
    QVERIFY(Write(manifestPath, replacement));
    GaugeSeries positive;
    QVERIFY2(positive.loadRunPackage(path, "bound-gauges", &error), qPrintable(error));
    QCOMPARE(positive.manifestSha256(), Hash(replacement));
    QVERIFY(!series.loadRunPackage(path, "bound-gauges", &error, {}, {}, expected));
    QVERIFY(error.contains("selected result package"));
    QCOMPARE(series.manifestSha256(), expected);
    QCOMPARE(series.completedSteps(), QList<quint64>({0, 2, 5}));
    QVERIFY(!series.loadRunPackage(path, "bound-gauges", &error, {}, {}, QStringLiteral("invalid")));
    QCOMPARE(series.manifestSha256(), expected);
}

void GaugeTests::definitionsRoundTripAndRejectInvalid()
{
    const QList<GaugeDefinition> original{{QStringLiteral("harbor-1"), 1.2345678901234567, -42.5},
                                         {QStringLiteral("coast_2"), 3.0, 4.0}};
    QList<GaugeDefinition> decoded;
    QString error;
    QVERIFY(GaugeDefinitions::fromJson(GaugeDefinitions::toJson(original), decoded, &error));
    QVERIFY(decoded == original);
    auto invalid = GaugeDefinitions::toJson(original);
    auto object = invalid.at(0).toObject();
    object.insert(QStringLiteral("unknown"), true);
    invalid[0] = object;
    QVERIFY(!GaugeDefinitions::fromJson(invalid, decoded, &error));
    QVERIFY(decoded == original);
    object.remove(QStringLiteral("unknown"));
    object.insert(QStringLiteral("x"), QStringLiteral("1.0"));
    invalid[0] = object;
    QVERIFY(!GaugeDefinitions::fromJson(invalid, decoded, &error));
    auto duplicate = original;
    duplicate[1].id = duplicate[0].id;
    QVERIFY(!GaugeDefinitions::validate(duplicate).isEmpty());
    duplicate = original;
    duplicate[0].x = std::numeric_limits<double>::infinity();
    QVERIFY(!GaugeDefinitions::validate(duplicate).isEmpty());
    duplicate = original;
    duplicate[0].id = QStringLiteral("with,comma");
    QVERIFY(!GaugeDefinitions::validate(duplicate).isEmpty());
    QVERIFY(!GaugeDefinitions::fromJson(QJsonObject{}, decoded, &error));
    QVERIFY(decoded == original);
}

void GaugeTests::csvImportAndAtomicExport()
{
    QTemporaryDir root;
    const QString path = QDir(root.path()).filePath(QStringLiteral("points.csv"));
    const QList<GaugeDefinition> points{{QStringLiteral("port"), 1.2345678901234567, -2.5}};
    QString error;
    QVERIFY2(GaugeDefinitions::exportCsv(path, points, &error), qPrintable(error));
    const QByteArray original = Read(path);
    QList<GaugeDefinition> loaded;
    QVERIFY2(GaugeDefinitions::importCsv(path, loaded, &error), qPrintable(error));
    QVERIFY(loaded == points);
    auto bad = points;
    bad.append(points.front());
    QVERIFY(!GaugeDefinitions::exportCsv(path, bad, &error));
    QCOMPARE(Read(path), original);
    QVERIFY(Write(path, QByteArray("id,x,y\r\nport,1,2\r\nport,3,4\r\n")));
    QVERIFY(!GaugeDefinitions::importCsv(path, loaded, &error));
    QVERIFY(loaded == points);
    QVERIFY(Write(path, QByteArray("id,x,y\nport,nan,2\n")));
    QVERIFY(!GaugeDefinitions::importCsv(path, loaded, &error));
    QVERIFY(loaded == points);
    QVERIFY(Write(path, QByteArray("id,x,y\r\nport,3.5,-4\r\n")));
    QVERIFY(GaugeDefinitions::importCsv(path, loaded, &error));
    QCOMPARE(loaded.front().x, 3.5);
}

void GaugeTests::admittedSeriesRetainsIdentityAndSelectedValues()
{
    QTemporaryDir root;
    const QString directory = Package(root.path(), QStringLiteral("run-a"));
    QVERIFY(!directory.isEmpty());
    GaugeSeries series;
    QString error;
    QVERIFY2(series.loadRunPackage(directory, QStringLiteral("run-a"), &error), qPrintable(error));
    QCOMPARE(series.runId(), QStringLiteral("run-a"));
    QCOMPARE(series.gaugeIds(), QStringList({QStringLiteral("harbor"), QStringLiteral("coast")}));
    QCOMPARE(series.completedSteps(), QList<quint64>({0, 2, 5}));
    QCOMPARE(series.timeSeconds(), QList<double>({0.0, 1.5, 3.75}));
    QCOMPARE(series.etaValues(QStringLiteral("coast")), QList<double>({-2.0, 4.0, 9.0}));
    QCOMPARE(series.units(), QStringLiteral("m"));
    QCOMPARE(series.timeUnits(), QStringLiteral("s"));
    QCOMPARE(series.horizontalCrs(), QStringLiteral("EPSG:32654"));
    const QString exported = QDir(root.path()).filePath(QStringLiteral("selected.csv"));
    QVERIFY2(series.exportCsv(exported, {QStringLiteral("coast")}, &error), qPrintable(error));
    QCOMPARE(Read(exported), QByteArray("run_id,completed_step,time_seconds,coast_eta_m\n"
                                       "run-a,0,0,-2\nrun-a,2,1.5,4\nrun-a,5,3.75,9\n"));
    const QByteArray retained = Read(exported);
    QVERIFY(!series.exportCsv(exported, {QStringLiteral("unknown")}, &error));
    QCOMPARE(Read(exported), retained);
    QVERIFY(!series.loadRunPackage(directory, QStringLiteral("other-run"), &error));
    QCOMPARE(series.runId(), QStringLiteral("run-a"));
    QVERIFY(!series.loadRunPackage(directory, QStringLiteral("run-a"), &error, QStringLiteral("missing")));
    QCOMPARE(series.runId(), QStringLiteral("run-a"));
}

void GaugeTests::malformedSeries_data()
{
    QTest::addColumn<QByteArray>("csv");
    QTest::addColumn<int>("rows");
    QTest::addColumn<int>("columns");
    QTest::addColumn<QString>("units");
    const QString units = QStringLiteral("time_seconds_and_water_surface_elevation_m");
    QTest::newRow("wrong-units") << goodCsv << 3 << 4 << QStringLiteral("cm");
    QTest::newRow("wrong-shape") << goodCsv << 2 << 4 << units;
    auto duplicate = goodCsv;
    duplicate.replace("coast_eta_m", "harbor_eta_m");
    QTest::newRow("duplicate-column") << duplicate << 3 << 4 << units;
    auto nonfinite = goodCsv;
    nonfinite.replace("3.25", "nan");
    QTest::newRow("nonfinite") << nonfinite << 3 << 4 << units;
    auto wrongTime = goodCsv;
    wrongTime.replace("2,1.5", "2,1.4");
    QTest::newRow("wrong-physical-time") << wrongTime << 3 << 4 << units;
    auto backward = goodCsv;
    backward.replace("2,1.5", "0,0");
    QTest::newRow("duplicate-step") << backward << 3 << 4 << units;
    auto shortRow = goodCsv;
    shortRow.replace("3.25,4", "3.25");
    QTest::newRow("short-row") << shortRow << 3 << 4 << units;
    auto truncated = goodCsv;
    truncated.chop(1);
    QTest::newRow("truncated") << truncated << 3 << 4 << units;
    auto missingTerminal = goodCsv;
    missingTerminal.replace("5,3.75", "4,3");
    QTest::newRow("missing-terminal") << missingTerminal << 3 << 4 << units;
}

void GaugeTests::malformedSeries()
{
    QFETCH(QByteArray, csv);
    QFETCH(int, rows);
    QFETCH(int, columns);
    QFETCH(QString, units);
    QTemporaryDir root;
    GaugeSeries series;
    QString error;
    QVERIFY(series.loadRunPackage(Package(root.path(), QStringLiteral("good")), QStringLiteral("good"), &error));
    const QString broken = Package(root.path(), QStringLiteral("broken"), csv, rows, columns, units);
    QVERIFY(!broken.isEmpty());
    QVERIFY(!series.loadRunPackage(broken, QStringLiteral("broken"), &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(series.runId(), QStringLiteral("good"));
    QCOMPARE(series.etaValues(QStringLiteral("harbor")), QList<double>({1.0, 3.25, -0.5}));
}

void GaugeTests::retainedManifestRejectsChangedArtifacts()
{
    QTemporaryDir root;
    const QString directory = Package(root.path(), QStringLiteral("retained"));
    const auto manifest = TerminalRunManifest::load(directory, QStringLiteral("retained"));
    QVERIFY(manifest.isValid());
    GaugeSeries series;
    QString error;
    QVERIFY(series.load(manifest, &error));
    auto changed = goodCsv;
    changed.replace("3.25", "9.25");
    QVERIFY(Write(QDir(directory).filePath(QStringLiteral("gauges.csv")), changed));
    QVERIFY(!series.load(manifest, &error));
    QVERIFY(error.contains(QStringLiteral("hash")));
    QCOMPARE(series.etaValues(QStringLiteral("harbor")).at(1), 3.25);
    QVERIFY(Write(QDir(directory).filePath(QStringLiteral("gauges.csv")), goodCsv));
    const QString indexPath = QDir(directory).filePath(QStringLiteral("index.v1"));
    auto index = Read(indexPath);
    index.replace("MSL", "XYZ");
    QVERIFY(Write(indexPath, index));
    QVERIFY(!series.load(manifest, &error));
    QVERIFY(error.contains(QStringLiteral("checksum")));
}

void GaugeTests::cancellationPreservesPreviousSeries()
{
    QTemporaryDir root;
    const QString directory = Package(root.path(), QStringLiteral("cancelled"));
    GaugeSeries series;
    QString error;
    QVERIFY(series.loadRunPackage(directory, QStringLiteral("cancelled"), &error));
    LoadControl control;
    bool cancel = false;
    control.cancelled = [&cancel] { return cancel; };
    control.progress = [&cancel](const LoadProgress& progress) {
        if (progress.phase == QStringLiteral("gauge-series")) cancel = true;
    };
    QVERIFY(!series.loadRunPackage(directory, QStringLiteral("cancelled"), &error, {}, control));
    QVERIFY(cancel);
    QVERIFY(error.contains(QStringLiteral("cancelled")));
    QCOMPARE(series.etaValues(QStringLiteral("harbor")).at(1), 3.25);
}

QTEST_GUILESS_MAIN(GaugeTests)
#include "GaugeTests.moc"
