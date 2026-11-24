#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "io/AsyncDomainPreparation.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace {
bool write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }
QByteArray read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }
QByteArray grid(int size = 8, bool flat = false)
{
    QByteArray result = "ncols " + QByteArray::number(size) + "\nnrows " + QByteArray::number(size) +
        "\nxllcorner 100\nyllcorner 200\ncellsize 10\nNODATA_value -9999\n";
    for (int row = 0; row < size; ++row)
        for (int column = 0; column < size; ++column)
            result += QByteArray::number(flat ? -10 : row * 10 + column) + (column + 1 == size ? '\n' : ' ');
    return result;
}
LocalDomainPreparationOptions options(const QTemporaryDir& root)
{
    LocalDomainPreparationOptions value;
    value.inputPath = root.filePath("source.asc"); value.outputDirectory = root.filePath("prepared");
    value.horizontalCrs = "LOCAL_METRES"; value.verticalDatum = "MSL";
    return value;
}
QJsonObject hierarchy()
{
    return {{"schema_version", 1}, {"levels", QJsonArray{
        QJsonObject{{"id", "bay"}, {"parent", "root"}, {"row", 1}, {"column", 1}, {"rows", 2}, {"columns", 2}, {"ratio", 2}},
        QJsonObject{{"id", "harbour"}, {"parent", "bay"}, {"row", 1}, {"column", 1}, {"rows", 1}, {"columns", 1}, {"ratio", 2}}}},
        {"adaptation", QJsonObject{{"enabled", true}, {"max_passes", 24}, {"max_triangles", 20000},
            {"coast_band_m", 0.0}, {"slope_threshold", 0.0}, {"target_size", 0.0}}}};
}
}

class LocalDomainPreparationTests : public QObject
{
    Q_OBJECT
private slots:
    void cropRefinementAndRegularMeshUsePublicReaders();
    void nestedAndAdaptiveGeometryIsActuallyConstructed();
    void invalidDefinitionsAndBudgetsDoNotPublish();
    void cancellationAndGrowingSourceAreBounded();
    void workerDoesNotRequireAnyInstalledSolver();
    void knownGeographicDeclarationsDoNotPublish_data();
    void knownGeographicDeclarationsDoNotPublish();
    void unknownCustomCartesianDeclarationRemainsSupported();
    void cropMaskDiagnosticsUseOriginalCellCoordinates();
    void cancellationAfterInspectionCannotPublish();
};

void LocalDomainPreparationTests::cropRefinementAndRegularMeshUsePublicReaders()
{
    QTemporaryDir root;
    auto value = options(root);
    value.inputPath = root.filePath(QString::fromUtf8("\xE6\xBC\xA2-\xD0\xB1.asc"));
    value.outputDirectory = root.filePath(QString::fromUtf8("\xD0\xB4\xD0\xB0\xD0\xBD\xD0\xBD\xD1\x8B\xD0\xB5"));
    const auto original = grid();
    QVERIFY(write(value.inputPath, original));
    value.cropEnabled = true; value.cropRow = 1; value.cropColumn = 2;
    value.cropRows = 3; value.cropColumns = 4; value.refinementRatio = 2; value.mesh = true;
    QString manifest, error;
    QVERIFY2(LocalDomainPreparation::prepare(value, &manifest, &error), qPrintable(error));
    auto loaded = PreparedDomain::load(manifest, &error);
    QVERIFY2(loaded.has_value(), qPrintable(error));
    QCOMPARE(loaded->rows, 6); QCOMPARE(loaded->columns, 8);
    QCOMPARE(loaded->xllCorner, 120.0); QCOMPARE(loaded->yllCorner, 240.0); QCOMPARE(loaded->cellSize, 5.0);
    QCOMPARE(loaded->elevations.front(), 12.0); QCOMPARE(loaded->elevations.at(9), 12.0);
    QCOMPARE(loaded->elevations.back(), 35.0);
    QCOMPARE(loaded->meshTriangles.size(), 96); QCOMPARE(loaded->meshNodes.size(), 63);
    QCOMPARE(read(value.inputPath), original);
    const QString retained = qEnvironmentVariable("TSUNAMI_UI_LOCAL_PREPARATION_EVIDENCE_DIR");
    if (!retained.isEmpty()) {
        QVERIFY(QDir(retained).exists());
        for (const QString& file : {QStringLiteral("prepared-domain.json"), QStringLiteral("grid.asc"), QStringLiteral("mesh.msh")})
            QVERIFY(QFile::copy(QDir(value.outputDirectory).filePath(file), QDir(retained).filePath(file)));
    }
}

void LocalDomainPreparationTests::nestedAndAdaptiveGeometryIsActuallyConstructed()
{
    QTemporaryDir root;
    auto value = options(root);
    QVERIFY(write(value.inputPath, grid(8, true)));
    value.mesh = true; value.definition = hierarchy();
    QString manifest, error;
    QVERIFY2(LocalDomainPreparation::prepare(value, &manifest, &error), qPrintable(error));
    auto loaded = PreparedDomain::load(manifest, &error);
    QVERIFY2(loaded.has_value(), qPrintable(error));
    QCOMPARE(loaded->schemaVersion, 2); QCOMPARE(loaded->levels.size(), 2);
    QCOMPARE(loaded->levels.at(0).rows, 4); QCOMPARE(loaded->levels.at(1).rows, 2);
    QCOMPARE(loaded->levels.at(1).cellSize, 2.5);
    QVERIFY(loaded->meshTriangles.size() > 128);
    const auto statistics = loaded->adaptation.value("stats").toObject();
    QVERIFY(statistics.value("passes").toInt() > 0);
    QVERIFY(statistics.value("marked_elements").toInt() > 0);
    QVERIFY(statistics.value("split_edges").toInt() > 0);
    QVERIFY(statistics.value("target_satisfied").toBool());
    QCOMPARE(loaded->manifest.value("mesh").toObject().value("triangle_count").toInt(), loaded->meshTriangles.size());
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_LOCAL_PREPARATION_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        const QString retained = QDir(evidence).filePath("hierarchy");
        QVERIFY(!QFileInfo::exists(retained));
        QVERIFY(QDir().mkpath(retained));
        QStringList files{loaded->manifestPath, loaded->gridPath, loaded->meshPath};
        for (const auto& level : loaded->levels) files.push_back(level.gridPath);
        for (const auto& file : files) {
            QVERIFY(file.startsWith(value.outputDirectory + '/'));
            QVERIFY(QFile::copy(file, QDir(retained).filePath(QFileInfo(file).fileName())));
        }
    }
}

void LocalDomainPreparationTests::invalidDefinitionsAndBudgetsDoNotPublish()
{
    QTemporaryDir root;
    auto value = options(root);
    const auto original = grid(8, true);
    QVERIFY(write(value.inputPath, original));
    QString manifest = "unchanged", error;
    QVERIFY(QDir().mkpath(value.outputDirectory));
    const auto marker = QDir(value.outputDirectory).filePath("kept.txt");
    QVERIFY(write(marker, "keep"));
    QVERIFY(!LocalDomainPreparation::prepare(value, &manifest, &error));
    QCOMPARE(read(marker), QByteArray("keep")); QCOMPARE(manifest, QStringLiteral("unchanged"));
    value.outputDirectory = root.filePath("new");
    value.refinementRatio = 0;
    QVERIFY(!LocalDomainPreparation::prepare(value, &manifest, &error));
    QVERIFY(!QFileInfo::exists(value.outputDirectory));
    value.refinementRatio = 1; value.mesh = true; value.definition = hierarchy();
    auto adaptation = value.definition.value("adaptation").toObject();
    adaptation.insert("max_triangles", 128);
    value.definition.insert("adaptation", adaptation);
    QVERIFY(!LocalDomainPreparation::prepare(value, &manifest, &error));
    QVERIFY2(error.contains("budget"), qPrintable(error));
    QVERIFY(!QFileInfo::exists(value.outputDirectory));
    adaptation.insert("max_triangles", 20000); adaptation.insert("max_passes", 1);
    value.definition.insert("adaptation", adaptation);
    QVERIFY(!LocalDomainPreparation::prepare(value, &manifest, &error));
    QVERIFY2(error.contains("pass limit"), qPrintable(error));
    QVERIFY(!QFileInfo::exists(value.outputDirectory));
    QCOMPARE(read(value.inputPath), original);
    QCOMPARE(QDir(root.path()).entryList({".nsktsh-domain-*"}, QDir::Dirs | QDir::Hidden).size(), 0);
}

void LocalDomainPreparationTests::cancellationAndGrowingSourceAreBounded()
{
    QTemporaryDir root;
    auto value = options(root);
    const auto original = grid(256, true);
    QVERIFY(write(value.inputPath, original));
    QString manifest = "unchanged", error;
    bool cancel = false;
    const LoadControl cancelled{[&] { return cancel; }, [&](const LoadProgress&) { cancel = true; }};
    QVERIFY(!LocalDomainPreparation::prepare(value, &manifest, &error, cancelled));
    QVERIFY2(error.contains("cancel", Qt::CaseInsensitive), qPrintable(error));
    QVERIFY(!QFileInfo::exists(value.outputDirectory));
    QCOMPARE(manifest, QStringLiteral("unchanged"));
    quint64 maximum = 0;
    int callbacks = 0;
    bool appended = true;
    const LoadControl growing{{}, [&](const LoadProgress& progress) {
        if (progress.phase != "Reading source grid" || progress.item != value.inputPath) return;
        maximum = std::max(maximum, progress.bytesCompleted); ++callbacks;
        QFile file(value.inputPath);
        appended = appended && file.open(QIODevice::WriteOnly | QIODevice::Append) && file.write(QByteArray(8192, 'x')) == 8192;
    }};
    const bool prepared = LocalDomainPreparation::prepare(value, &manifest, &error, growing);
#ifdef Q_OS_WIN
    // The source pin rejects the attempted concurrent append; preparation uses
    // the unchanged source and both inspect/window scans stay at original EOF.
    QVERIFY2(prepared, qPrintable(error)); QVERIFY(!appended);
    QCOMPARE(read(value.inputPath), original);
    QCOMPARE(maximum, static_cast<quint64>(original.size()));
    QCOMPARE(callbacks, 2 * static_cast<int>((original.size() + 65535) / 65536));
    QVERIFY(QFileInfo::exists(value.outputDirectory));
#else
    QVERIFY(!prepared);
    QVERIFY(appended); QVERIFY(error.contains("changed"));
    QCOMPARE(maximum, static_cast<quint64>(original.size()));
    QCOMPARE(callbacks, static_cast<int>((original.size() + 65535) / 65536));
    QVERIFY(!QFileInfo::exists(value.outputDirectory));
#endif
}

void LocalDomainPreparationTests::workerDoesNotRequireAnyInstalledSolver()
{
    QTemporaryDir root;
    auto value = options(root);
    QVERIFY(write(value.inputPath, grid()));
    AsyncDomainPreparation worker(value);
    QSignalSpy progress(&worker, &AsyncDomainPreparation::preparationProgress);
    worker.start();
    QTRY_VERIFY_WITH_TIMEOUT(worker.isFinished(), 30000);
    worker.wait();
    QVERIFY2(worker.succeeded(), qPrintable(worker.errorString()));
    QVERIFY(!worker.manifestPath().isEmpty()); QVERIFY(progress.count() > 0);
    value.outputDirectory = root.filePath("cancelled");
    AsyncDomainPreparation cancelled(value);
    cancelled.cancel(); cancelled.start();
    QTRY_VERIFY_WITH_TIMEOUT(cancelled.isFinished(), 10000);
    cancelled.wait();
    QVERIFY(!cancelled.succeeded()); QVERIFY(!QFileInfo::exists(value.outputDirectory));
}


void LocalDomainPreparationTests::knownGeographicDeclarationsDoNotPublish_data()
{
    QTest::addColumn<QString>("crs");
    const QStringList declarations{"EPSG:4326", "  epsg:4326  ", "EPSG:04326", "OGC:CRS84",
        "urn:ogc:def:crs:EPSG::4326", "urn:ogc:def:crs:EPSG:6.6:4326",
        "urn:ogc:def:crs:OGC:1.3:CRS84", "http://www.opengis.net/def/crs/EPSG/0/4326",
        "https://www.opengis.net/def/crs/OGC/1.3/CRS84", "http://www.opengis.net/gml/srs/epsg.xml#4326"};
    for (qsizetype index = 0; index < declarations.size(); ++index)
        QTest::newRow(qPrintable(QString::number(index))) << declarations.at(index);
}

void LocalDomainPreparationTests::knownGeographicDeclarationsDoNotPublish()
{
    QFETCH(QString, crs);
    QTemporaryDir root;
    auto value = options(root);
    const auto original = grid(8, true);
    QVERIFY(write(value.inputPath, original));
    value.horizontalCrs = crs;
    QString manifest = "unchanged", error;
    QVERIFY(!LocalDomainPreparation::prepare(value, &manifest, &error));
    QVERIFY2(error.contains("Geographic CRS"), qPrintable(error));
    QCOMPARE(manifest, QStringLiteral("unchanged"));
    QVERIFY(!QFileInfo::exists(value.outputDirectory));
    QCOMPARE(read(value.inputPath), original);
}

void LocalDomainPreparationTests::unknownCustomCartesianDeclarationRemainsSupported()
{
    QTemporaryDir root;
    auto value = options(root);
    QVERIFY(write(value.inputPath, grid(8, true)));
    value.horizontalCrs = "ORG:Survey Cartesian metres v1";
    QString manifest, error;
    QVERIFY2(LocalDomainPreparation::prepare(value, &manifest, &error), qPrintable(error));
    const auto admitted = PreparedDomain::load(manifest, &error);
    QVERIFY2(admitted, qPrintable(error));
    QCOMPARE(admitted->horizontalCrs, value.horizontalCrs);
}

void LocalDomainPreparationTests::cropMaskDiagnosticsUseOriginalCellCoordinates()
{
    QTemporaryDir root;
    auto value = options(root);
    QByteArray source = grid(4);
    source.replace("\n0 1 2 3\n", "\n-9999 1 2 3\n");
    source.replace("20 21 22 23", "20 -9999 22 23");
    QVERIFY(write(value.inputPath, source));
    value.cropEnabled = true; value.cropRow = 1; value.cropColumn = 2;
    value.cropRows = 1; value.cropColumns = 2;
    QString manifest, error;
    QVERIFY2(LocalDomainPreparation::prepare(value, &manifest, &error), qPrintable(error));
    const auto prepared = PreparedDomain::load(manifest, &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    QCOMPARE(prepared->elevations.front(), 12.0); QCOMPARE(prepared->elevations.back(), 13.0);
    value.outputDirectory = root.filePath("invalid-crop");
    value.cropRow = 2; value.cropColumn = 1;
    manifest = "unchanged";
    QVERIFY(!LocalDomainPreparation::prepare(value, &manifest, &error));
    QVERIFY2(error.contains("row 3, column 2"), qPrintable(error));
    QCOMPARE(manifest, QStringLiteral("unchanged")); QVERIFY(!QFileInfo::exists(value.outputDirectory));
}

void LocalDomainPreparationTests::cancellationAfterInspectionCannotPublish()
{
    QTemporaryDir root;
    auto value = options(root);
    QVERIFY(write(value.inputPath, grid(8, true)));
    value.cropEnabled = true; value.cropRow = 1; value.cropColumn = 1; value.cropRows = 2; value.cropColumns = 2;
    QString manifest = "unchanged", error;
    bool cancelled = false, reached = false;
    const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        // Final inspect verification is still inside the source pin. This
        // cancellation must prevent the second stage and all output staging.
        if (progress.phase == "raster_inspect_verify" && progress.bytesCompleted > 0) { reached = true; cancelled = true; }
    }};
    QVERIFY(!LocalDomainPreparation::prepare(value, &manifest, &error, control));
    QVERIFY(reached); QVERIFY(error.contains("cancel", Qt::CaseInsensitive));
    QCOMPARE(manifest, QStringLiteral("unchanged")); QVERIFY(!QFileInfo::exists(value.outputDirectory));
}

QTEST_GUILESS_MAIN(LocalDomainPreparationTests)
#include "LocalDomainPreparationTests.moc"
