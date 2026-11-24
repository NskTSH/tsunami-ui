#include "model/GridDataset.h"
#include "ui/CoastHistogramTool.h"
#include "ui/ProfileTool.h"

#include <QComboBox>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest>

#include <limits>

namespace {
QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QStringList CsvRow(const QByteArray& input)
{
    const auto text = QString::fromUtf8(input.trimmed());
    QStringList columns;
    QString value;
    bool quoted = false;
    for (qsizetype index = 0; index < text.size(); ++index) {
        const auto character = text.at(index);
        if (character == QLatin1Char('"')) {
            if (quoted && index + 1 < text.size() && text.at(index + 1) == QLatin1Char('"')) {
                value += character;
                ++index;
            } else quoted = !quoted;
        } else if (character == QLatin1Char(',') && !quoted) {
            columns.append(value);
            value.clear();
        } else value += character;
    }
    columns.append(value);
    return columns;
}

AnalysisContext Context()
{
    AnalysisContext context;
    context.runId = QStringLiteral("run-a");
    context.datasetId = QStringLiteral("eta-step-17");
    context.field = QStringLiteral("water_surface_elevation");
    context.units = QStringLiteral("m");
    context.timeSeconds = 8.5;
    context.horizontalCrs = QStringLiteral("local_cartesian_unspecified");
    context.verticalDatum = QStringLiteral("simulation_input_unspecified");
    context.gridIdentity = QStringLiteral("known-grid-hash");
    return context;
}

void CoastFixture(GridDataset& grid, CoastHistogramTool& coast)
{
    GridDataset::ParsedGrid parsed;
    parsed.rows = 7;
    parsed.cols = 15;
    parsed.data.assign(7, std::vector<double>(15, 0.0));
    for (int row = 2; row <= 4; ++row) {
        for (int column = 1; column <= 3; ++column) parsed.data[row][column] = 10.0;
        for (int column = 9; column <= 11; ++column) parsed.data[row][column] = 10.0;
    }
    grid.applyParsedData(std::move(parsed));
    std::vector<double> values(7 * 15);
    for (int row = 0; row < 7; ++row) {
        for (int column = 0; column < 15; ++column)
            values[static_cast<size_t>(row * 15 + column)] = -(row * 100.0 + column + 0.125);
    }
    coast.setGridDataset(&grid);
    coast.setMinDepth(1.0);
    coast.setEtaMaxData(values, 7, 15);
    coast.setAnalysisContext(Context());
    coast.setRegion(0, 6, 0, 14);
}
} // namespace

class VisibleGraphExportTests : public QObject
{
    Q_OBJECT
private slots:
    void rowAndColumnCsvUseExactDisplayedSamples();
    void localBathymetryDoesNotInheritRunMetadata();
    void standaloneUnknownMetadataRemainsUnknown();
    void coastCsvRetainsOrderCellsComponentsAndSignedValues();
    void coastGraphKeepsComponentGaps();
    void graphFormatsContainContext();
    void emptyOrNonFiniteExportsPreserveExistingFiles();
};

void VisibleGraphExportTests::rowAndColumnCsvUseExactDisplayedSamples()
{
    QTemporaryDir root;
    ProfileTool profile;
    profile.setFrameData({1.125, 2.25, 3.5, 4.75, 5.875, 6.0}, 2, 3);
    auto context = Context();
    context.field = QStringLiteral("velocity_x");
    context.units = QStringLiteral("m/s");
    context.datasetId = QStringLiteral("vx-step-17");
    profile.setAnalysisContext(context);
    profile.selectRow(1);
    QString error;
    const auto path = root.filePath(QStringLiteral("row.csv"));
    QVERIFY2(profile.exportCsv(path, &error), qPrintable(error));
    auto lines = Read(path).split('\n');
    QCOMPARE(lines.size(), 5); // Header, three data records and trailing line.
    auto row = CsvRow(lines.at(1));
    QCOMPARE(row.size(), 16);
    QCOMPARE(row.at(0), context.runId);
    QCOMPARE(row.at(2), context.datasetId);
    QCOMPARE(row.at(3), context.field);
    QCOMPARE(row.at(4), QStringLiteral("8.5"));
    QCOMPARE(row.at(5), QStringLiteral("m/s"));
    QCOMPARE(row.at(10), QStringLiteral("row"));
    QCOMPARE(row.at(13), QStringLiteral("1"));
    QCOMPARE(row.at(14), QStringLiteral("0"));
    QCOMPARE(row.at(15).toDouble(), 4.75);
    row = CsvRow(lines.at(3));
    QCOMPARE(row.at(14), QStringLiteral("2"));
    QCOMPARE(row.at(15).toDouble(), 6.0);
    profile.selectColumn(1);
    QVERIFY(profile.exportCsv(path, &error));
    lines = Read(path).split('\n');
    QCOMPARE(lines.size(), 4);
    row = CsvRow(lines.at(1));
    QCOMPARE(row.at(10), QStringLiteral("column"));
    QCOMPARE(row.at(13), QStringLiteral("0"));
    QCOMPARE(row.at(14), QStringLiteral("1"));
    QCOMPARE(row.at(15).toDouble(), 2.25);
    QCOMPARE(CsvRow(lines.at(2)).at(15).toDouble(), 5.875);
}

void VisibleGraphExportTests::localBathymetryDoesNotInheritRunMetadata()
{
    QTemporaryDir root;
    GridDataset grid;
    GridDataset::ParsedGrid parsed;
    parsed.rows = 2; parsed.cols = 2;
    parsed.data = {{10, 20}, {30, 40}};
    grid.applyParsedData(std::move(parsed));
    ProfileTool profile;
    profile.setGridDataset(&grid);
    profile.setFrameData({1, 2, 3, 4}, 2, 2);
    profile.setAnalysisContext(Context());
    auto* variables = profile.findChild<QComboBox*>(QStringLiteral("profileVariableCombo"));
    QVERIFY(variables);
    variables->setCurrentIndex(0);
    const auto path = root.filePath(QStringLiteral("bathymetry.csv"));
    QVERIFY(profile.exportCsv(path));
    const auto row = CsvRow(Read(path).split('\n').at(1));
    QCOMPARE(row.at(0), QStringLiteral("unknown"));
    QCOMPARE(row.at(3), QStringLiteral("bathymetry"));
    QCOMPARE(row.at(4), QStringLiteral("unknown"));
    QCOMPARE(row.at(5), QStringLiteral("m"));
    QCOMPARE(row.at(6), QStringLiteral("unknown"));
    QCOMPARE(row.at(15).toDouble(), 10.0);
}

void VisibleGraphExportTests::standaloneUnknownMetadataRemainsUnknown()
{
    QTemporaryDir root;
    ProfileTool profile;
    profile.setFrameData({7.0, 8.0}, 1, 2);
    AnalysisContext context;
    context.field = QStringLiteral("standalone text field");
    profile.setAnalysisContext(context);
    const auto path = root.filePath(QStringLiteral("standalone.csv"));
    QVERIFY(profile.exportCsv(path));
    const auto row = CsvRow(Read(path).split('\n').at(1));
    QCOMPARE(row.at(0), QStringLiteral("unknown"));
    QCOMPARE(row.at(4), QStringLiteral("unknown"));
    QCOMPARE(row.at(5), QStringLiteral("unknown"));
    QCOMPARE(row.at(6), QStringLiteral("unknown"));
    QCOMPARE(row.at(7), QStringLiteral("unknown"));
    QCOMPARE(row.at(15).toDouble(), 7.0);
}

void VisibleGraphExportTests::coastCsvRetainsOrderCellsComponentsAndSignedValues()
{
    QTemporaryDir root;
    GridDataset grid;
    CoastHistogramTool coast;
    CoastFixture(grid, coast);
    const auto samples = coast.displayedSamples();
    QCOMPARE(samples.size(), 16);
    const auto path = root.filePath(QStringLiteral("coast.csv"));
    QString error;
    QVERIFY2(coast.exportCsv(path, &error), qPrintable(error));
    const auto lines = Read(path).split('\n');
    QCOMPARE(lines.size(), samples.size() + 2);
    for (qsizetype index = 0; index < samples.size(); ++index) {
        const auto row = CsvRow(lines.at(index + 1));
        const auto& sample = samples.at(index);
        QCOMPARE(row.size(), 16);
        QCOMPARE(row.at(0), QStringLiteral("run-a"));
        QCOMPARE(row.at(4), QStringLiteral("8.5"));
        QCOMPARE(row.at(10).toInt(), sample.displayIndex);
        QCOMPARE(row.at(11).toInt(), sample.componentId);
        QCOMPARE(row.at(12).toInt(), sample.row);
        QCOMPARE(row.at(13).toInt(), sample.column);
        QCOMPARE(row.at(14).toDouble(), -(sample.row * 100.0 + sample.column + 0.125));
        QCOMPARE(row.at(15).toDouble(), -sample.value);
    }
    QCOMPARE(samples.at(8).displayIndex, samples.at(7).displayIndex + 2);
    QCOMPARE(samples.at(7).componentId, 1);
    QCOMPARE(samples.at(8).componentId, 2);
}

void VisibleGraphExportTests::coastGraphKeepsComponentGaps()
{
    QTemporaryDir root;
    GridDataset grid;
    CoastHistogramTool coast;
    CoastFixture(grid, coast);
    const auto curves = coast.exportCurves();
    QCOMPARE(curves.size(), 2);
    QCOMPARE(curves.at(0).points.size(), 8);
    QCOMPARE(curves.at(1).points.size(), 8);
    QCOMPARE(curves.at(1).points.first().x(), curves.at(0).points.last().x() + 2.0);
    QVERIFY(curves.first().points.first().y() > 0);
    const auto path = root.filePath(QStringLiteral("coast.svg"));
    QString error;
    QVERIFY2(coast.exportGraph(path, &error), qPrintable(error));
    QXmlStreamReader xml(Read(path));
    int polylines = 0;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == QStringLiteral("polyline")) ++polylines;
    }
    QVERIFY(!xml.hasError());
    QCOMPARE(polylines, 2);
}

void VisibleGraphExportTests::graphFormatsContainContext()
{
    QTemporaryDir root;
    ProfileTool profile;
    profile.setFrameData({1.0, 2.0, 3.0}, 1, 3);
    profile.setAnalysisContext(Context());
    QString error;
    for (const QString& extension : {QStringLiteral("png"), QStringLiteral("svg"), QStringLiteral("pdf")}) {
        const auto path = root.filePath(QStringLiteral("graph.") + extension);
        QVERIFY2(profile.exportGraph(path, &error), qPrintable(error));
        QVERIFY(Read(path).size() > 100);
    }
    QImage image(root.filePath(QStringLiteral("graph.png")));
    QVERIFY(!image.isNull());
    const auto context = QJsonDocument::fromJson(image.text(QStringLiteral("AnalysisContext")).toUtf8()).object();
    QCOMPARE(context.value(QStringLiteral("run_id")).toString(), QStringLiteral("run-a"));
    QCOMPARE(context.value(QStringLiteral("time_seconds")).toDouble(), 8.5);
    QVERIFY(Read(root.filePath(QStringLiteral("graph.svg"))).contains("eta-step-17"));
    QVERIFY(Read(root.filePath(QStringLiteral("graph.pdf"))).startsWith("%PDF-"));
}

void VisibleGraphExportTests::emptyOrNonFiniteExportsPreserveExistingFiles()
{
    QTemporaryDir root;
    const auto path = root.filePath(QStringLiteral("existing.csv"));
    QVERIFY(Write(path, "previous"));
    ProfileTool profile;
    QString error;
    QVERIFY(!profile.exportCsv(path, &error));
    QCOMPARE(Read(path), QByteArray("previous"));
    profile.setFrameData({std::numeric_limits<double>::quiet_NaN(), 2.0}, 1, 2);
    profile.setAnalysisContext(Context());
    QVERIFY(!profile.exportCsv(path, &error));
    QCOMPARE(Read(path), QByteArray("previous"));
    CoastHistogramTool coast;
    QVERIFY(!coast.exportCsv(path, &error));
    QCOMPARE(Read(path), QByteArray("previous"));
    GridDataset grid;
    CoastFixture(grid, coast);
    coast.setResultContext(QStringLiteral("velocity"), QStringLiteral("m/s"), false);
    QVERIFY(coast.displayedSamples().isEmpty());
    QVERIFY(!coast.exportCsv(path, &error));
    QCOMPARE(Read(path), QByteArray("previous"));
}

QTEST_MAIN(VisibleGraphExportTests)
#include "VisibleGraphExportTests.moc"
