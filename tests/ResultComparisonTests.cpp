#include "model/ResultComparison.h"
#include "model/SolverGridProvenance.h"
#include "ui/AnalysisExport.h"

#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest>
#include <cmath>
#include <limits>
#include <array>

namespace {
ResultComparisonInput Input(const QString& run = QStringLiteral("run-A"))
{
    ResultComparisonInput input;
    input.runId = run;
    input.metadata.id = QStringLiteral("eta_t2");
    input.metadata.datasetType = QStringLiteral("water_surface_elevation");
    input.metadata.timestep = 2;
    input.metadata.timeSeconds = 8.5;
    input.metadata.rows = 2;
    input.metadata.columns = 2;
    input.metadata.orientation = QStringLiteral("x_rows_y_columns");
    input.metadata.dtype = QStringLiteral("float64");
    input.metadata.units = QStringLiteral("m");
    input.metadata.horizontalCrs = QStringLiteral("local_cartesian_unspecified");
    input.metadata.verticalDatum = QStringLiteral("simulation_input_unspecified");
    auto frame = std::make_shared<FrameData>();
    frame->rows = 2;
    frame->cols = 2;
    frame->values = {1.0, -2.0, 3.5, 4.0};
    input.frame = frame;
    input.gridIdentity = QStringLiteral("sha256:shared-input-grid");
    return input;
}

QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QVector<QStringList> ParseCsv(const QString& text)
{
    QVector<QStringList> rows;
    QStringList row;
    QString cell;
    bool quoted = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (ch == QLatin1Char('"')) {
            if (quoted && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('"')) {
                cell += ch;
                ++i;
            } else quoted = !quoted;
        } else if (!quoted && ch == QLatin1Char(',')) {
            row.append(cell);
            cell.clear();
        } else if (!quoted && ch == QLatin1Char('\n')) {
            if (cell.endsWith(QLatin1Char('\r'))) cell.chop(1);
            row.append(cell);
            rows.append(row);
            row.clear();
            cell.clear();
        } else cell += ch;
    }
    return rows;
}
}

class ResultComparisonTests : public QObject {
    Q_OBJECT
private slots:
    void selfDifferenceAndProvenance();
    void inundationDifferenceRequiresSupportForBothFields();
    void mismatchedScientificContextIsRejected_data();
    void mismatchedScientificContextIsRejected();
    void overflowAndUnknownGridAreRejected();
    void polylineSamplesPhysicalPlaneAndRejectsExtrapolation();
    void csvMatchesSamplesAndPreservesExistingFileOnFailure();
    void graphSvgEscapesMetadataAndRetainsVectorGeometry();
    void graphCsvRetainsEveryCurveAndPhysicalAbscissa();
    void moreThanTwelveDisjointComponentsAreNotDropped();
    void maskedAreaNormsMatchAnalyticValuesAndExports();
    void invalidMasksAndWeightsDoNotPublishNorms();
    void verifiedMetricProfileUsesPhysicalLengthAndMask();
};

void ResultComparisonTests::selfDifferenceAndProvenance()
{
    const auto a = Input();
    auto b = a;
    b.runId = QStringLiteral("run-B");
    QString error;
    const auto result = ResultComparison::subtract(a, b, &error);
    QVERIFY2(result.has_value(), qPrintable(error));
    QCOMPARE(result->frame.values.size(), size_t(4));
    for (double value : result->frame.values) QCOMPARE(value, 0.0);
    QCOMPARE(result->frame.minVal, 0.0);
    QCOMPARE(result->frame.maxVal, 0.0);
    QCOMPARE(result->context.runId, a.runId);
    QCOMPARE(result->context.referenceRunId, b.runId);
    QCOMPARE(result->context.timeSeconds, 8.5);
    QCOMPARE(result->context.units, QStringLiteral("m"));
    QCOMPARE(result->context.gridIdentity, a.gridIdentity);
}

void ResultComparisonTests::inundationDifferenceRequiresSupportForBothFields()
{
    auto a = Input();
    auto b = Input("run-B");
    a.metadata.datasetType = b.metadata.datasetType = QStringLiteral("first_inundation_arrival_time");
    a.metadata.units = b.metadata.units = QStringLiteral("s");
    a.validMask = b.validMask = std::make_shared<const std::vector<std::uint8_t>>(
        std::initializer_list<std::uint8_t>{1, 1, 1, 1});
    QString error;
    QVERIFY(!ResultComparison::subtract(a, b, &error));
    QVERIFY(error.contains("inundation support"));

    const auto mask = [&a](const std::vector<double>& values) {
        auto frame = std::make_shared<FrameData>(*a.frame);
        frame->values = values;
        return frame;
    };
    a.inundationSupport = {mask({1, 1, 1, 1}), mask({1, 1, 0, 1})};
    QVERIFY(!ResultComparison::subtract(a, b, &error));
    b.inundationSupport = {mask({1, 1, 1, 0}), mask({1, 0, 1, 1})};
    const auto result = ResultComparison::subtract(a, b, &error);
    QVERIFY2(result, qPrintable(error));
    QCOMPARE(result->validMask, std::vector<std::uint8_t>({1, 0, 0, 0}));
    QCOMPARE(result->norms.validSamples, quint64{1});
    QCOMPARE(result->frame.value(0, 0), 0.0);

    b.validMask = std::make_shared<const std::vector<std::uint8_t>>(
        std::initializer_list<std::uint8_t>{0, 1, 1, 1});
    QVERIFY(!ResultComparison::subtract(a, b, &error));
    QVERIFY(error.contains("no shared finite valid support"));
}

void ResultComparisonTests::mismatchedScientificContextIsRejected_data()
{
    QTest::addColumn<QString>("dimension");
    for (const QString& dimension : {QStringLiteral("type"), QStringLiteral("shape"),
         QStringLiteral("orientation"), QStringLiteral("dtype"), QStringLiteral("units"),
         QStringLiteral("crs"), QStringLiteral("datum"), QStringLiteral("time"),
         QStringLiteral("grid"), QStringLiteral("maximum-time")})
        QTest::newRow(qPrintable(dimension)) << dimension;
}

void ResultComparisonTests::mismatchedScientificContextIsRejected()
{
    QFETCH(QString, dimension);
    auto a = Input();
    auto b = Input(QStringLiteral("run-B"));
    if (dimension == QStringLiteral("type")) b.metadata.datasetType = QStringLiteral("velocity_x");
    if (dimension == QStringLiteral("shape")) ++b.metadata.rows;
    if (dimension == QStringLiteral("orientation")) b.metadata.orientation = QStringLiteral("transposed");
    if (dimension == QStringLiteral("dtype")) b.metadata.dtype = QStringLiteral("float32");
    if (dimension == QStringLiteral("units")) b.metadata.units = QStringLiteral("cm");
    if (dimension == QStringLiteral("crs")) b.metadata.horizontalCrs = QStringLiteral("EPSG:4326");
    if (dimension == QStringLiteral("datum")) b.metadata.verticalDatum = QStringLiteral("other");
    if (dimension == QStringLiteral("time")) b.metadata.timeSeconds = 8.500000001;
    if (dimension == QStringLiteral("grid")) b.gridIdentity = QStringLiteral("different-origin");
    if (dimension == QStringLiteral("maximum-time")) {
        a.metadata.datasetType = b.metadata.datasetType = QStringLiteral("maximum_water_surface_elevation");
        b.metadata.timeSeconds = 10.0;
    }
    QString error;
    QVERIFY(!ResultComparison::subtract(a, b, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(a.frame->values.at(1), -2.0);
}

void ResultComparisonTests::overflowAndUnknownGridAreRejected()
{
    auto a = Input();
    auto b = Input();
    b.gridIdentity.clear();
    QString error;
    QVERIFY(!ResultComparison::subtract(a, b, &error));
    b = Input();
    auto large = std::make_shared<FrameData>(*a.frame);
    large->values[0] = std::numeric_limits<double>::max();
    a.frame = large;
    auto negative = std::make_shared<FrameData>(*b.frame);
    negative->values[0] = -std::numeric_limits<double>::max();
    b.frame = negative;
    QVERIFY(!ResultComparison::subtract(a, b, &error));
    QVERIFY(error.contains(QStringLiteral("overflow")));
}

void ResultComparisonTests::polylineSamplesPhysicalPlaneAndRejectsExtrapolation()
{
    FrameData frame;
    frame.rows = frame.cols = 2;
    frame.values = {80.0, 84.0, 74.0, 78.0}; // f(x,y) = 2*x + 3*y
    ProfileGridGeometry geometry;
    geometry.origin = QPointF(10, 20);
    geometry.columnStep = 2.0;
    geometry.rowStep = -2.0;
    geometry.coordinateUnits = QStringLiteral("m");
    QString error;
    const auto samples = ResultComparison::samplePolyline(frame, geometry,
        {QPointF(10, 20), QPointF(12, 18)}, 3, ProfileInterpolation::Bilinear, &error);
    QVERIFY2(samples.has_value(), qPrintable(error));
    QCOMPARE(samples->size(), qsizetype(3));
    QCOMPARE(samples->at(0).value, 80.0);
    QCOMPARE(samples->at(1).value, 79.0);
    QCOMPARE(samples->at(2).value, 78.0);
    QCOMPARE(samples->at(1).x, 11.0);
    QCOMPARE(samples->at(1).y, 19.0);
    QVERIFY(std::abs(samples->last().distance - std::sqrt(8.0)) < 1e-12);
    const auto nearest = ResultComparison::samplePolyline(frame, geometry,
        {QPointF(10, 20), QPointF(12, 18)}, 3, ProfileInterpolation::Nearest, &error);
    QVERIFY(nearest.has_value());
    QCOMPARE(nearest->at(1).value, 78.0);
    QVERIFY(!ResultComparison::samplePolyline(frame, geometry,
        {QPointF(9, 20), QPointF(12, 18)}, 3, ProfileInterpolation::Bilinear, &error));
    QVERIFY(!ResultComparison::samplePolyline(frame, geometry,
        {QPointF(10, 20), QPointF(10, 20)}, 3, ProfileInterpolation::Bilinear, &error));
}

void ResultComparisonTests::csvMatchesSamplesAndPreservesExistingFileOnFailure()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("profile.csv"));
    const auto input = Input();
    auto context = AnalysisContext::fromDataset(QStringLiteral("run,\"quoted\"\nname"), input.metadata, input.gridIdentity);
    QVector<ProfileSample> samples{{0.0, 10.0, 20.0, 0.12345678901234566}, {2.5, 11.0, 18.0, -2.0}};
    QString error;
    QVERIFY2(ResultComparison::writeProfileCsv(path, samples, context, QStringLiteral("m"), &error), qPrintable(error));
    const QByteArray before = Read(path);
    const auto records = ParseCsv(QString::fromUtf8(before));
    QCOMPARE(records.size(), qsizetype(3));
    QCOMPARE(records.at(1).at(0), context.runId);
    QCOMPARE(records.at(1).at(4).toDouble(), 8.5);
    QCOMPARE(records.at(1).at(14).toDouble(), samples.first().value);
    QCOMPARE(records.at(2).at(10).toDouble(), 2.5);
    samples[1].value = std::numeric_limits<double>::quiet_NaN();
    QVERIFY(!ResultComparison::writeProfileCsv(path, samples, context, QStringLiteral("m"), &error));
    QCOMPARE(Read(path), before);
}

void ResultComparisonTests::graphSvgEscapesMetadataAndRetainsVectorGeometry()
{
    QTemporaryDir directory;
    const auto input = Input();
    auto context = AnalysisContext::fromDataset(QStringLiteral("run<&\""), input.metadata, input.gridIdentity);
    const QVector<AnalysisCurve> curves{{QStringLiteral("A < B"), {{1.25, 2.0}, {8.5, -3.0}}, Qt::blue}};
    QString error;
    const QString path = directory.filePath(QStringLiteral("profile.svg"));
    QVERIFY2(AnalysisExport::writeGraphSvg(path, curves, QStringLiteral("time"), QStringLiteral("s"), context, &error), qPrintable(error));
    QXmlStreamReader xml(Read(path));
    int polylines = 0;
    QString title;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == QStringLiteral("polyline")) ++polylines;
        if (xml.isStartElement() && xml.name() == QStringLiteral("title")) title = xml.readElementText();
    }
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    QCOMPARE(polylines, 1);
    QVERIFY(title.contains(context.runId));
    QVERIFY(!Read(path).contains("<image"));
}

void ResultComparisonTests::graphCsvRetainsEveryCurveAndPhysicalAbscissa()
{
    QTemporaryDir directory;
    const auto input = Input();
    const auto context = AnalysisContext::fromDataset(input.runId, input.metadata, input.gridIdentity);
    const QVector<AnalysisCurve> curves{{QStringLiteral("A"), {{1.25, 2.0}, {8.5, -3.0}}, Qt::blue},
                                       {QStringLiteral("B"), {{1.25, 5.0}, {8.5, 0.5}}, Qt::red}};
    QString error;
    const QString path = directory.filePath(QStringLiteral("overlay.csv"));
    QVERIFY2(AnalysisExport::writeGraphCsv(path, curves, QStringLiteral("time"), QStringLiteral("s"), context, &error), qPrintable(error));
    const auto records = ParseCsv(QString::fromUtf8(Read(path)));
    QCOMPARE(records.size(), qsizetype(5));
    QCOMPARE(records.at(1).at(10), QStringLiteral("A"));
    QCOMPARE(records.at(3).at(10), QStringLiteral("B"));
    QCOMPARE(records.at(2).at(14).toDouble(), 8.5);
    QCOMPARE(records.at(4).at(15).toDouble(), 0.5);
}

void ResultComparisonTests::moreThanTwelveDisjointComponentsAreNotDropped()
{
    QTemporaryDir directory;
    QVector<AnalysisCurve> curves;
    for (int i = 0; i < 13; ++i)
        curves.append({QStringLiteral("coast-%1").arg(i), {{i * 3.0, 1.0}, {i * 3.0 + 1.0, 2.0}}, Qt::blue});
    AnalysisContext context;
    context.field = QStringLiteral("eta");
    context.units = QStringLiteral("m");
    QString error;
    const QString csv = directory.filePath(QStringLiteral("coast.csv"));
    const QString svg = directory.filePath(QStringLiteral("coast.svg"));
    QVERIFY2(AnalysisExport::writeGraphCsv(csv, curves, QStringLiteral("distance"), QStringLiteral("cell"), context, &error), qPrintable(error));
    const auto rows = ParseCsv(QString::fromUtf8(Read(csv)));
    QCOMPARE(rows.size(), qsizetype(27));
    QCOMPARE(rows.last().at(10), QStringLiteral("coast-12"));
    QVERIFY2(AnalysisExport::writeGraphSvg(svg, curves, QStringLiteral("distance"), QStringLiteral("cell"), context, &error), qPrintable(error));
    QXmlStreamReader xml(Read(svg));
    int count = 0;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == QStringLiteral("polyline")) ++count;
    }
    QVERIFY(!xml.hasError());
    QCOMPARE(count, 13);
    QVERIFY(Read(svg).contains("1 additional components"));
}

void ResultComparisonTests::maskedAreaNormsMatchAnalyticValuesAndExports()
{
    auto a = Input(), b = Input("reference");
    auto af = std::make_shared<FrameData>(*a.frame), bf = std::make_shared<FrameData>(*b.frame);
    af->values = {3, 4, std::numeric_limits<double>::infinity(), 100};
    bf->values = {0, 0, std::numeric_limits<double>::quiet_NaN(), 200}; a.frame = af; b.frame = bf;
    a.validMask = std::make_shared<const std::vector<std::uint8_t>>(std::vector<std::uint8_t>{1, 1, 1, 0});
    b.validMask = std::make_shared<const std::vector<std::uint8_t>>(std::vector<std::uint8_t>{1, 1, 1, 1});
    a.cellArea = b.cellArea = 2; a.areaUnits = b.areaUnits = "m2";
    a.manifestSha256 = QString(64, 'a'); b.manifestSha256 = QString(64, 'b');
    QString error;
    const auto result = ResultComparison::subtract(a, b, &error); QVERIFY2(result, qPrintable(error));
    QCOMPARE(result->norms.validSamples, quint64{2}); QCOMPARE(result->norms.excludedSamples, quint64{2});
    QCOMPARE(result->norms.l1, 14.0); QVERIFY(std::abs(result->norms.l2 - std::sqrt(50.0)) < 1e-12);
    QVERIFY(std::abs(result->norms.rms - std::sqrt(12.5)) < 1e-12); QCOMPARE(result->norms.supportArea, 4.0);
    QCOMPARE(result->frame.minVal, 3.0); QCOMPARE(result->frame.maxVal, 4.0);
    QCOMPARE(result->validMask, std::vector<std::uint8_t>({1, 1, 0, 0}));
    QCOMPARE(result->context.comparisonNorms.value("l1_units").toString(), QStringLiteral("m*m2"));
    QCOMPARE(result->context.sourceManifestSha256, a.manifestSha256);
    QTemporaryDir directory;
    const auto csv = directory.filePath("norms.csv");
    QVERIFY(AnalysisExport::writeGraphCsv(csv, {{"difference", {{0, 3}, {1, 4}}, Qt::blue}}, "distance", "m", result->context, &error));
    const auto rows = ParseCsv(QString::fromUtf8(Read(csv))); QCOMPARE(rows.size(), 3);
    const auto provenance = QJsonDocument::fromJson(rows.at(1).at(17).toUtf8()).object();
    QCOMPARE(provenance.value("comparison_norms").toObject().value("rms").toDouble(), result->norms.rms);
    QCOMPARE(provenance.value("reference_manifest_sha256").toString(), b.manifestSha256);
    QCOMPARE(rows.at(1).at(16), rows.at(2).at(16)); QVERIFY(rows.at(2).at(17).isEmpty());
    const auto report = directory.filePath("report.json");
    QVERIFY(AnalysisExport::writeComparisonReport(report, result->context, &error));
    const auto saved = QJsonDocument::fromJson(Read(report)).object();
    QCOMPARE(saved.value("context").toObject().value("comparison_norms").toObject(), result->context.comparisonNorms);
    const auto before = Read(report); AnalysisContext empty;
    QVERIFY(!AnalysisExport::writeComparisonReport(report, empty, &error)); QCOMPARE(Read(report), before);
}

void ResultComparisonTests::invalidMasksAndWeightsDoNotPublishNorms()
{
    auto a = Input(), b = Input(); QString error;
    a.validMask = std::make_shared<const std::vector<std::uint8_t>>(std::vector<std::uint8_t>{0, 0, 0, 0});
    QVERIFY(!ResultComparison::subtract(a, b, &error)); QVERIFY(error.contains("support"));
    a.validMask = std::make_shared<const std::vector<std::uint8_t>>(std::vector<std::uint8_t>{1, 2, 1, 1});
    QVERIFY(!ResultComparison::subtract(a, b, &error)); QVERIFY(error.contains("zero or one"));
    a.validMask = std::make_shared<const std::vector<std::uint8_t>>(std::vector<std::uint8_t>{1});
    QVERIFY(!ResultComparison::subtract(a, b, &error));
    a.validMask.reset(); a.cellArea = 2; QVERIFY(!ResultComparison::subtract(a, b, &error));
    a.cellArea = 0; QVERIFY(!ResultComparison::subtract(a, b, &error));
    a = Input(); const auto unit = ResultComparison::subtract(a, b, &error); QVERIFY(unit);
    QCOMPARE(unit->norms.areaUnits, QStringLiteral("cell2")); QCOMPARE(unit->norms.supportArea, 4.0);
}

void ResultComparisonTests::verifiedMetricProfileUsesPhysicalLengthAndMask()
{
    QTemporaryDir directory; auto input = Input();
    std::array<double, 4> depth{10, 10, 10, 10}; std::array<std::uint8_t, 4> valid{1, 1, 1, 1};
    nsktsh_solver_grid_v1 root{}; root.struct_size = static_cast<uint32_t>(sizeof(root)); root.parent_index = -1;
    root.rows = root.columns = 2; root.xll_corner = 100; root.yll_corner = 200; root.spacing_x = 3; root.spacing_y = 4;
    root.depth = depth.data(); root.valid = valid.data(); root.value_count = 4;
    QJsonArray artifacts; SolverGridProvenance provenance; QString error;
    QVERIFY2(SolverGridProvenance::write(directory.path(), root, "LOCAL_METRES", "MSL", artifacts, provenance, &error), qPrintable(error));
    const auto geometry = ResultComparison::metricProfileGeometry(*input.frame, provenance, &error); QVERIFY2(geometry, qPrintable(error));
    QCOMPARE(geometry->origin, QPointF(101.5, 206)); QCOMPARE(geometry->rowStep, -4.0);
    const QVector<QPointF> line{geometry->origin, geometry->origin + QPointF(3, -4)};
    const auto profile = ResultComparison::samplePolyline(*input.frame, *geometry, line, 3, ProfileInterpolation::Bilinear, &error);
    QVERIFY2(profile, qPrintable(error)); QCOMPARE(profile->last().distance, 5.0);
    auto masked = *geometry;
    masked.validMask = std::make_shared<const std::vector<std::uint8_t>>(std::vector<std::uint8_t>{1, 1, 1, 0});
    QVERIFY(!ResultComparison::samplePolyline(*input.frame, masked, line, 3, ProfileInterpolation::Bilinear, &error));
    QVERIFY(error.contains("support"));
    FrameData mismatched = *input.frame; mismatched.rows = 1; mismatched.cols = 4;
    QVERIFY(!ResultComparison::metricProfileGeometry(mismatched, provenance, &error));
    ProfileGridGeometry fractional; fractional.origin = {100.1, 200.1}; fractional.columnStep = .2;
    fractional.rowStep = -.2; fractional.coordinateUnits = "m";
    QVERIFY(ResultComparison::samplePolyline(*input.frame, fractional,
        {fractional.origin, fractional.origin + QPointF(.2, -.2)}, 3, ProfileInterpolation::Bilinear, &error));
    QVERIFY(!ResultComparison::samplePolyline(*input.frame, fractional,
        {fractional.origin, fractional.origin + QPointF(.2001, -.2)}, 3, ProfileInterpolation::Bilinear, &error));
}

QTEST_GUILESS_MAIN(ResultComparisonTests)
#include "ResultComparisonTests.moc"
