#include "solver/SolverGaugeOutput.h"
#include "model/GaugeSeries.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <array>
#include <limits>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }

struct Fixture
{
    std::array<QByteArray, 2> ids{"harbor", "coast"};
    std::array<nsktsh_solver_gauge_point_v2, 2> points{};
    nsktsh_solver_input_v2 input{};
    std::array<double, 2> values{1.25, -2.5};
    Fixture()
    {
        input.abi_version = NSKTSH_SOLVER_ABI_V2; input.struct_size = sizeof(input);
        input.base.abi_version = NSKTSH_SOLVER_ABI_V1; input.base.struct_size = sizeof(input.base);
        input.base.steps = 5; input.base.step_seconds = 0.75; input.base.snapshot_interval_steps = 0;
        input.gauges.struct_size = sizeof(input.gauges); input.gauges.quantity = NSKTSH_SOLVER_QUANTITY_ETA;
        input.gauges.points = points.data(); input.gauges.point_count = points.size(); input.gauges.sample_interval_steps = 2;
        for (std::size_t index = 0; index < points.size(); ++index) {
            points[index].struct_size = sizeof(points[index]);
            points[index].id = {ids[index].constData(), static_cast<uint64_t>(ids[index].size())};
            points[index].x_m = static_cast<double>(index) + 0.125;
            points[index].y_m = static_cast<double>(index) + 0.75;
        }
    }
    nsktsh_solver_gauge_sample_v2 sample(quint64 step)
    {
        return {sizeof(nsktsh_solver_gauge_sample_v2), NSKTSH_SOLVER_QUANTITY_ETA,
            step, static_cast<double>(step) * input.base.step_seconds, values.data(), values.size()};
    }
};

bool Manifest(const QString& directory, const QJsonArray& gaugeArtifacts, const QStringList& gaugeLines,
              const QJsonObject& observations, const QString& id)
{
    const QByteArray index = (QStringLiteral("NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=") + id +
        QStringLiteral("\ndataset_count=1\n") + gaugeLines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    auto artifacts = gaugeArtifacts;
    artifacts.append(QJsonObject{{"id", "result_index"}, {"path", "results/index.v1"}, {"sha256", Hash(index)},
        {"size_bytes", index.size()}, {"shape", QJsonArray{1}}, {"dtype", "result-index-v1"},
        {"required", true}, {"media_type", "text/plain; charset=utf-8"}});
    auto completeOutput = observations;
    completeOutput.insert("format", "nsktsh-solver-output-request");
    const auto request = observations.value("gauge_request").toObject();
    completeOutput.insert("steps", request.value("steps"));
    completeOutput.insert("step_seconds_f64le", request.value("step_seconds_f64le"));
    const QJsonObject manifest{{"schema_version", 1}, {"run_id", id}, {"build", QJsonObject{}}, {"runtime", QJsonObject{}},
        {"started_at_utc", "2026-10-29T00:00:00Z"}, {"finished_at_utc", "2026-10-29T00:00:01Z"},
        {"effective_config", QJsonObject{{"solver_output", completeOutput}}}, {"artifacts", artifacts},
        {"terminal_outcome", QJsonObject{{"status", "completed"}, {"code", "completed"}, {"message", "Gauge fixture"},
            {"exit_code", 0}, {"details", QJsonArray{}}}}};
    return Write(QDir(directory).filePath("results/index.v1"), index) &&
        Write(QDir(directory).filePath("run_manifest.json"), QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}
} // namespace

class SolverGaugeOutputTests : public QObject
{
    Q_OBJECT
private slots:
    void exactNativeScheduleRoundTripsWithoutRasterSamples();
    void rejectedSamplesLatchFailure_data();
    void rejectedSamplesLatchFailure();
    void incompleteScheduleCannotFinish();
    void invalidRequestsDoNotWrite_data();
    void invalidRequestsDoNotWrite();
    void byteLimitRejectsBeforeWritingMoreData();
    void cancellationDoesNotPublishMetadata();
    void existingGaugeFileIsPreserved();
    void disabledRequestProducesNoArtifact();
};

void SolverGaugeOutputTests::exactNativeScheduleRoundTripsWithoutRasterSamples()
{
    QTemporaryDir root;
    Fixture source;
    SolverGaugeOutput writer(source.input, NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE, "EPSG:32654", "MSL");
    // Input IDs and callback buffers are borrowed only during their calls.
    source.ids[0] = "changed-after-construction";
    QString error;
    QVERIFY2(writer.begin(root.path(), &error), qPrintable(error));
    for (quint64 step : {0U, 2U, 4U, 5U}) {
        source.values = {static_cast<double>(step) + 0.125, static_cast<double>(step) - 2.5};
        QVERIFY2(writer.append(source.sample(step), &error), qPrintable(error));
        source.values.fill(std::numeric_limits<double>::quiet_NaN());
    }
    QJsonArray artifacts;
    QStringList lines;
    QJsonObject observations;
    QVERIFY2(writer.finish(artifacts, lines, 0, observations, &error), qPrintable(error));
    QCOMPARE(artifacts.size(), qsizetype{1});
    QCOMPARE(observations.value("gauge_request").toObject().value("evaluation_method").toInt(), 3);
    const QByteArray csv = Read(root.filePath("results/gauges.csv"));
    QCOMPARE(static_cast<quint64>(csv.size()), writer.bytesWritten());
    QCOMPARE(csv, QByteArray("completed_step,time_seconds,harbor_eta_m,coast_eta_m\n"
        "0,0,0.125,-2.5\n2,1.5,2.125,-0.5\n4,3,4.125,1.5\n5,3.75,5.125,2.5\n"));
    QVERIFY(Manifest(root.path(), artifacts, lines, observations, "native-gauges"));
    GaugeSeries restored;
    QVERIFY2(restored.loadRunPackage(root.path(), "native-gauges", &error), qPrintable(error));
    QCOMPARE(restored.completedSteps(), QList<quint64>({0, 2, 4, 5}));
    QCOMPARE(restored.etaValues("harbor"), QList<double>({0.125, 2.125, 4.125, 5.125}));
    QCOMPARE(restored.gaugeIds(), QStringList({"harbor", "coast"}));
}

void SolverGaugeOutputTests::rejectedSamplesLatchFailure_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"abi", "quantity", "count", "null", "missing-initial", "duplicate", "off-cadence", "skipped", "time", "negative-time", "nonfinite"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void SolverGaugeOutputTests::rejectedSamplesLatchFailure()
{
    QFETCH(QString, fault);
    QTemporaryDir root;
    Fixture source;
    SolverGaugeOutput writer(source.input, NSKTSH_SOLVER_GAUGE_REGULAR_STATE, "local_cartesian_unspecified", "MSL");
    QString error;
    QVERIFY(writer.begin(root.path(), &error));
    auto sample = source.sample(0);
    if (fault == "abi") sample.struct_size = 0;
    else if (fault == "quantity") sample.quantity = NSKTSH_SOLVER_QUANTITY_DEPTH;
    else if (fault == "count") --sample.value_count;
    else if (fault == "null") sample.values = nullptr;
    else if (fault == "missing-initial") sample = source.sample(2);
    else if (fault == "duplicate" || fault == "off-cadence" || fault == "skipped") {
        QVERIFY(writer.append(sample, &error));
        sample = source.sample(fault == "duplicate" ? 0 : fault == "off-cadence" ? 1 : 4);
    } else if (fault == "time") sample.time_seconds = 0.1;
    else if (fault == "negative-time") sample.time_seconds = -1e-17;
    else source.values[0] = std::numeric_limits<double>::infinity();
    QVERIFY(!writer.append(sample, &error));
    QVERIFY(!error.isEmpty());
    source.values = {0, 0};
    QVERIFY(!writer.append(source.sample(2), &error));
    QJsonArray artifacts{QJsonObject{{"keep", true}}};
    QStringList lines{"keep"};
    QJsonObject metadata{{"keep", true}};
    QVERIFY(!writer.finish(artifacts, lines, 0, metadata, &error));
    QCOMPARE(artifacts.size(), qsizetype{1}); QCOMPARE(lines, QStringList{"keep"}); QVERIFY(metadata.contains("keep"));
}

void SolverGaugeOutputTests::incompleteScheduleCannotFinish()
{
    QTemporaryDir root;
    Fixture source;
    SolverGaugeOutput writer(source.input, NSKTSH_SOLVER_GAUGE_FINEST_GRID_STATE, "EPSG:32654", "MSL");
    QString error;
    QVERIFY(writer.begin(root.path(), &error));
    for (quint64 step : {0U, 2U, 4U}) QVERIFY(writer.append(source.sample(step), &error));
    QJsonArray artifacts; QStringList lines; QJsonObject metadata;
    QVERIFY(!writer.finish(artifacts, lines, 0, metadata, &error));
    QVERIFY(error.contains("full requested")); QVERIFY(artifacts.isEmpty());
    QVERIFY(!writer.append(source.sample(5), &error));
}

void SolverGaugeOutputTests::invalidRequestsDoNotWrite_data()
{
    QTest::addColumn<QString>("fault");
    for (const auto* fault : {"input-abi", "request-abi", "quantity", "zero-cadence", "duplicate-id", "bad-id", "nonfinite-point", "point-count", "method", "huge-schedule", "time"})
        QTest::newRow(fault) << QString::fromLatin1(fault);
}

void SolverGaugeOutputTests::invalidRequestsDoNotWrite()
{
    QFETCH(QString, fault);
    QTemporaryDir root;
    Fixture source;
    quint32 method = NSKTSH_SOLVER_GAUGE_REGULAR_STATE;
    if (fault == "input-abi") source.input.abi_version = 1;
    else if (fault == "request-abi") source.input.gauges.struct_size = 0;
    else if (fault == "quantity") source.input.gauges.quantity = NSKTSH_SOLVER_QUANTITY_DEPTH;
    else if (fault == "zero-cadence") source.input.gauges.sample_interval_steps = 0;
    else if (fault == "duplicate-id") source.points[1].id = source.points[0].id;
    else if (fault == "bad-id") source.points[1].id = {"comma,id", 8};
    else if (fault == "nonfinite-point") source.points[0].x_m = std::numeric_limits<double>::quiet_NaN();
    else if (fault == "point-count") source.input.gauges.point_count = 1025;
    else if (fault == "method") method = 0;
    else if (fault == "huge-schedule") { source.input.base.steps = std::numeric_limits<quint64>::max(); source.input.gauges.sample_interval_steps = 1; }
    else source.input.base.step_seconds = 0;
    SolverGaugeOutput writer(source.input, method, "EPSG:32654", "MSL");
    QString error;
    QVERIFY(!writer.begin(root.path(), &error)); QVERIFY(!error.isEmpty()); QCOMPARE(writer.bytesWritten(), quint64{0});
    QVERIFY(!QFileInfo::exists(root.filePath("results/gauges.csv")));
}

void SolverGaugeOutputTests::byteLimitRejectsBeforeWritingMoreData()
{
    QTemporaryDir root;
    Fixture source;
    quint64 headerBytes = 0;
    {
        SolverGaugeOutput writer(source.input, NSKTSH_SOLVER_GAUGE_REGULAR_STATE, "EPSG:32654", "MSL");
        QString error;
        QVERIFY(writer.begin(root.path(), &error)); headerBytes = writer.bytesWritten();
        writer.setByteLimit(headerBytes + 1);
        QVERIFY(!writer.append(source.sample(0), &error));
        QVERIFY(error.contains("staging byte")); QCOMPARE(writer.bytesWritten(), headerBytes);
    }
    QCOMPARE(static_cast<quint64>(Read(root.filePath("results/gauges.csv")).size()), headerBytes);
    QTemporaryDir tiny;
    SolverGaugeOutput writer(source.input, NSKTSH_SOLVER_GAUGE_REGULAR_STATE, "EPSG:32654", "MSL", 1);
    QString error;
    QVERIFY(!writer.begin(tiny.path(), &error)); QCOMPARE(writer.bytesWritten(), quint64{0});
}

void SolverGaugeOutputTests::cancellationDoesNotPublishMetadata()
{
    QTemporaryDir root;
    Fixture source;
    SolverGaugeOutput writer(source.input, NSKTSH_SOLVER_GAUGE_REGULAR_STATE, "EPSG:32654", "MSL");
    QString error;
    QVERIFY(writer.begin(root.path(), &error));
    bool cancel = false;
    const LoadControl control{[&] { return cancel; }, [&](const LoadProgress&) { cancel = true; }};
    QVERIFY(!writer.append(source.sample(0), &error, control)); QVERIFY(cancel);
    QJsonArray artifacts; QStringList lines; QJsonObject metadata;
    QVERIFY(!writer.finish(artifacts, lines, 0, metadata, &error));
    QVERIFY(artifacts.isEmpty()); QVERIFY(metadata.isEmpty());
}

void SolverGaugeOutputTests::existingGaugeFileIsPreserved()
{
    QTemporaryDir root;
    QVERIFY(QDir(root.path()).mkdir("results"));
    const QString path = root.filePath("results/gauges.csv");
    QVERIFY(Write(path, "keep operator data"));
    Fixture source;
    SolverGaugeOutput writer(source.input, NSKTSH_SOLVER_GAUGE_REGULAR_STATE, "EPSG:32654", "MSL");
    QString error;
    QVERIFY(!writer.begin(root.path(), &error)); QCOMPARE(Read(path), QByteArray("keep operator data"));
}

void SolverGaugeOutputTests::disabledRequestProducesNoArtifact()
{
    QTemporaryDir root;
    Fixture source;
    source.input.gauges.points = nullptr; source.input.gauges.point_count = 0; source.input.gauges.sample_interval_steps = 0;
    SolverGaugeOutput writer(source.input, NSKTSH_SOLVER_GAUGE_NATIVE_DG_STATE, "EPSG:32654", "MSL");
    QString error;
    QVERIFY(!writer.enabled()); QVERIFY(writer.begin(root.path(), &error));
    QJsonArray artifacts; QStringList lines; QJsonObject metadata;
    QVERIFY(writer.finish(artifacts, lines, 0, metadata, &error));
    QCOMPARE(writer.bytesWritten(), quint64{0}); QVERIFY(artifacts.isEmpty()); QVERIFY(lines.isEmpty());
    QVERIFY(metadata.value("gauge_request").toObject().value("points").toArray().isEmpty());
    QCOMPARE(metadata.value("gauge_request").toObject().value("evaluation_method").toInt(-1), 0);
}

QTEST_GUILESS_MAIN(SolverGaugeOutputTests)
#include "SolverGaugeOutputTests.moc"
