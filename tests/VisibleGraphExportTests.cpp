#include "model/GridDataset.h"
#include "ui/AnalysisExport.h"
#include "ui/CoastHistogramTool.h"
#include "ui/MapLegend.h"
#include "ui/ProfileTool.h"

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QImage>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest>

#include <cmath>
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

bool ContainsColor(const QImage& image, const QRect& area, QRgb rgb)
{
    const QRect clipped = area.intersected(image.rect());
    for (int y = clipped.top(); y <= clipped.bottom(); ++y)
        for (int x = clipped.left(); x <= clipped.right(); ++x)
            if (image.pixel(x, y) == rgb) return true;
    return false;
}
} // namespace

class VisibleGraphExportTests : public QObject
{
    Q_OBJECT
private slots:
    void rowAndColumnCsvUseExactDisplayedSamples();
    void localBathymetryDoesNotInheritRunMetadata();
    void bathymetryProfileLeavesCellsWithoutDataOut();
    void standaloneUnknownMetadataRemainsUnknown();
    void coastCsvRetainsOrderCellsComponentsAndSignedValues();
    void coastGraphKeepsComponentGaps();
    void graphFormatsContainContext();
    void mapFormatsUseVisibleLegends_data();
    void mapFormatsUseVisibleLegends();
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

void VisibleGraphExportTests::bathymetryProfileLeavesCellsWithoutDataOut()
{
    QTemporaryDir root;
    const QString asc = root.filePath(QStringLiteral("gap.asc"));
    {
        QFile file(asc);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("ncols 3\nnrows 1\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-10 -9999 -20\n");
    }
    GridDataset grid;
    QString error;
    QVERIFY2(grid.loadASC(asc, &error), qPrintable(error));
    QVERIFY(!grid.isValidCell(0, 1));
    ProfileTool profile;
    profile.setGridDataset(&grid);
    profile.setAnalysisContext(Context());
    auto* variables = profile.findChild<QComboBox*>(QStringLiteral("profileVariableCombo"));
    QVERIFY(variables);
    variables->setCurrentIndex(0);
    profile.selectRow(0);
    const auto path = root.filePath(QStringLiteral("gap.csv"));
    QVERIFY2(profile.exportCsv(path, &error), qPrintable(error));
    // The header and the two measured cells, with their true columns: the
    // cell without data is a gap, not a depth of 9999 m.
    const auto lines = Read(path).split('\n');
    QCOMPARE(lines.size(), 4);
    QCOMPARE(CsvRow(lines.at(1)).at(14), QStringLiteral("0"));
    QCOMPARE(CsvRow(lines.at(2)).at(14), QStringLiteral("2"));
    QVERIFY(std::abs(CsvRow(lines.at(1)).at(15).toDouble()) < 100.0);
    QVERIFY(std::abs(CsvRow(lines.at(2)).at(15).toDouble()) < 100.0);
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
        QCOMPARE(row.size(), 18);
        QCOMPARE(row.at(0), QStringLiteral("run-a"));
        QCOMPARE(row.at(4), QStringLiteral("8.5"));
        QCOMPARE(row.at(10).toInt(), sample.displayIndex);
        QCOMPARE(row.at(11).toInt(), sample.componentId);
        QCOMPARE(row.at(12).toInt(), sample.row);
        QCOMPARE(row.at(13).toInt(), sample.column);
        QCOMPARE(row.at(14).toDouble(), -(sample.row * 100.0 + sample.column + 0.125));
        QCOMPARE(row.at(15).toDouble(), -sample.value);
        // Along the coast from the start mark of the stretch (owner 15.12).
        QCOMPARE(row.at(16).toDouble(), sample.distance);
        QCOMPARE(row.at(17), coast.distanceInKm() ? QStringLiteral("km") : QStringLiteral("cell"));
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

void VisibleGraphExportTests::mapFormatsUseVisibleLegends_data()
{
    QTest::addColumn<bool>("visible");
    QTest::newRow("visible-corners") << true;
    QTest::newRow("disabled") << false;
}

void VisibleGraphExportTests::mapFormatsUseVisibleLegends()
{
    QFETCH(bool, visible);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString captureDir = qEnvironmentVariable("TSUNAMI_MAP_EXPORT_CAPTURES");
    QVERIFY(captureDir.isEmpty() || QDir().mkpath(captureDir));
    const QDir output(captureDir.isEmpty() ? root.path() : captureDir);
    const QString prefix = visible ? QStringLiteral("map-legends") : QStringLiteral("map-no-legends");
    const QRectF source(0, 0, 760, 435);
    const QRgb waterColor = qRgb(30, 75, 120);
    const QRgb surfaceHigh = qRgb(250, 70, 180);
    const QRgb surfaceLow = qRgb(100, 25, 115);
    const QRgb depthColor = qRgb(240, 165, 20);
    const QRgb oldStripColor = qRgb(3, 244, 4);
    QGraphicsScene scene;
    scene.setSceneRect(source);
    scene.addRect(source, QPen(Qt::NoPen), QBrush(QColor::fromRgb(waterColor)));

    QGraphicsView view(&scene);
    view.resize(762, 437);
    MapLegend surface(view.viewport());
    surface.setCorner(MapLegend::Corner::TopLeft);
    surface.setTitle(QStringLiteral("Peak elevation"));
    surface.setUnit(QStringLiteral("metres"));
    surface.setRange(3.0, 17.0);
    surface.setScheme(ColorScheme::fromStops({}, {{0.0, surfaceLow}, {1.0, surfaceHigh}}));
    surface.setVisible(visible);
    MapLegend depth(view.viewport());
    depth.setCorner(MapLegend::Corner::BottomRight);
    depth.setTitle(QStringLiteral("Terrain depth"));
    depth.setUnit(QStringLiteral("depth units"));
    depth.setRange(0.0, 40.0);
    depth.setScheme(ColorScheme::fromStops({}, {{0.0, depthColor}, {1.0, depthColor}}));
    depth.setVisible(visible);
    MapLegend hidden(view.viewport());
    hidden.setCorner(MapLegend::Corner::TopRight);
    hidden.setTitle(QStringLiteral("Hidden legend"));
    view.show();
    QCoreApplication::processEvents();
    QCOMPARE(surface.isVisible(), visible);
    QCOMPARE(depth.isVisible(), visible);
    QVERIFY(hidden.isHidden());
    if (!captureDir.isEmpty())
        QVERIFY(view.viewport()->grab().save(output.filePath(prefix + QStringLiteral("-viewport.png"))));

    QImage oldStrip(20, 100, QImage::Format_RGB32);
    oldStrip.fill(oldStripColor);
    QString error;
    const auto context = Context();
    const auto png = output.filePath(prefix + QStringLiteral(".png"));
    const auto svg = output.filePath(prefix + QStringLiteral(".svg"));
    const auto pdf = output.filePath(prefix + QStringLiteral(".pdf"));
    QVERIFY2(AnalysisExport::writeMapPng(png, scene, source, QSize(800, 600), oldStrip, context, &error),
             qPrintable(error));
    QVERIFY2(AnalysisExport::writeMapSvg(svg, scene, source, oldStrip, context, &error), qPrintable(error));
    QVERIFY2(AnalysisExport::writeMapPdf(pdf, scene, source, oldStrip, context, &error), qPrintable(error));

    const QImage image(png);
    QVERIFY(!image.isNull());
    QCOMPARE(ContainsColor(image, QRect(20, 20, 190, 210), surfaceHigh), visible);
    QCOMPARE(ContainsColor(image, QRect(20, 20, 190, 210), surfaceLow), visible);
    QCOMPARE(ContainsColor(image, QRect(590, 240, 190, 215), depthColor), visible);
    QVERIFY(!ContainsColor(image, image.rect(), oldStripColor));
    QCOMPARE(image.pixel(400, 220), waterColor);

    const QByteArray svgBytes = Read(svg);
    QCOMPARE(svgBytes.contains("Peak elevation"), visible);
    QCOMPARE(svgBytes.contains("metres"), visible);
    QCOMPARE(svgBytes.contains("Terrain depth"), visible);
    QCOMPARE(svgBytes.contains("depth units"), visible);
    QVERIFY(!svgBytes.contains("Hidden legend"));
    QVERIFY(Read(pdf).startsWith("%PDF-"));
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
