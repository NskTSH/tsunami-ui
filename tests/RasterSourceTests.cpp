#include "model/RasterSource.h"
#include "io/Hdf5Raster.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <limits>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray Bytes(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString Digest(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }

bool WriteHdf(const QString& path, const QString& quantity, const std::vector<double>& values,
              bool registered = true, const QString& units = QStringLiteral("m"))
{
    Hdf5RasterMetadata metadata;
    metadata.rows = 2;
    metadata.columns = 2;
    metadata.quantity = quantity;
    metadata.units = units;
    metadata.georeferenced = registered;
    if (registered) { metadata.xllCorner = 10; metadata.yllCorner = 20; metadata.cellSize = 2; }
    metadata.nodataValue = quantity == QStringLiteral("terrain_elevation") ? -9999 : 9999;
    return Hdf5Raster::write(path, metadata, [&](int row, int column, int count, double* output) {
        std::copy_n(values.data() + static_cast<std::size_t>(row * 2 + column), count, output);
        return true;
    });
}

NormalizedRaster Sentinel()
{
    NormalizedRaster raster;
    raster.rows = 17; raster.columns = 19;
    raster.elevations = {42}; raster.valid = {1};
    raster.format = QStringLiteral("kept"); raster.sourceSha256 = QStringLiteral("kept-hash");
    return raster;
}

bool SameOutput(const NormalizedRaster& a, const NormalizedRaster& b)
{
    return a.rows == b.rows && a.columns == b.columns && a.elevations == b.elevations &&
        a.valid == b.valid && a.normalizationRecord() == b.normalizationRecord() && a.sourceSha256 == b.sourceSha256;
}

RasterImportOptions RegisteredDepth()
{
    RasterImportOptions options;
    options.registrationEnabled = true;
    options.xllCorner = 10; options.yllCorner = 20; options.cellSize = 2;
    options.noDataEnabled = true; options.noDataValue = 9999;
    return options;
}

const QByteArray Asc = "ncols 2\nnrows 2\nxllcorner 10\nyllcorner 20\ncellsize 2\nNODATA_value -9999\n-1 -2\n3 -9999\n";
}

class RasterSourceTests : public QObject
{
    Q_OBJECT
private slots:
    void strictImportOptionsAreTransactional();
    void physicalSignEquivalenceAcrossFormats();
    void ascCornerCenterAndOptionalNoData();
    void noDataIsIndependentOfRegistration();
    void originalByteHashAndUnicodeFallback();
    void invalidTextIsTransactional_data();
    void invalidTextIsTransactional();
    void budgetsAreEnforcedBeforePublishing();
    void cancellationIsTransactional_data();
    void cancellationIsTransactional();
    void changedSourceIsRejected_data();
    void changedSourceIsRejected();
    void growingSourceStopsAtOriginalExtent();
    void authoritativeMetadataRejectsConflictingOverrides();
    void strictNormalizationRecord();
    void normalizationRecordRespectsSourceFormat();
    void forbiddenPathsAreRejectedWithoutReading();
    void exactWindowsPreserveOriginalIdentity_data();
    void exactWindowsPreserveOriginalIdentity();
    void sourceAndWindowBudgetsAreIndependentAndTransactional();
    void windowRejectsTimestampRestoredChangesOutsideSelection();
    void sourcePinsOrDetectsConcurrentMutation();
    void windowAndInspectionCancellationAreTransactional();
    void malformedUnselectedTextCannotBeAdmitted_data();
    void malformedUnselectedTextCannotBeAdmitted();
};

void RasterSourceTests::strictImportOptionsAreTransactional()
{
    RasterImportOptions options = RegisteredDepth();
    options.verticalConvention = QStringLiteral("positive_down");
    QString error = QStringLiteral("stale");
    QVERIFY2(options.validate(&error), qPrintable(error));
    QVERIFY(error.isEmpty());
    RasterImportOptions decoded;
    QVERIFY2(RasterImportOptions::fromJson(options.toJson(), decoded, &error), qPrintable(error));
    QVERIFY(decoded == options);
    const QJsonObject original = options.toJson();
    for (const auto& mutation : {QStringLiteral("version"), QStringLiteral("unknown"), QStringLiteral("missing"),
                               QStringLiteral("type"), QStringLiteral("enum"), QStringLiteral("zero"), QStringLiteral("null")}) {
        QJsonObject malformed = original;
        if (mutation == QStringLiteral("version")) malformed.insert("schema_version", 2);
        if (mutation == QStringLiteral("unknown")) malformed.insert("arbitrary", true);
        if (mutation == QStringLiteral("missing")) malformed.remove("nodata_value");
        if (mutation == QStringLiteral("type")) malformed.insert("registration_enabled", 1);
        if (mutation == QStringLiteral("enum")) malformed.insert("vertical_convention", "depth");
        if (mutation == QStringLiteral("zero")) malformed.insert("cell_size", 0);
        if (mutation == QStringLiteral("null")) malformed.insert("xll_corner", QJsonValue::Null);
        const RasterImportOptions kept = decoded;
        QVERIFY2(!RasterImportOptions::fromJson(malformed, decoded, &error), qPrintable(mutation));
        QVERIFY(!error.isEmpty());
        QVERIFY(decoded == kept);
    }
    options.cellSize = std::numeric_limits<double>::infinity();
    QVERIFY(!options.validate(&error));
    options = {};
    options.noDataValue = std::numeric_limits<double>::quiet_NaN();
    QVERIFY(!options.validate(&error));
}

void RasterSourceTests::physicalSignEquivalenceAcrossFormats()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString ascPath = directory.filePath(QStringLiteral("terrain.asc"));
    const QString zPath = directory.filePath(QStringLiteral("depth.z"));
    const QString depthPath = directory.filePath(QStringLiteral("depth.h5"));
    const QString terrainPath = directory.filePath(QStringLiteral("terrain.hdf5"));
    QVERIFY(Write(ascPath, Asc));
    QVERIFY(Write(zPath, "1 2\n-3 9999\n"));
    QVERIFY(WriteHdf(depthPath, QStringLiteral("bathymetry_depth"), {1, 2, -3, 9999}));
    QVERIFY(WriteHdf(terrainPath, QStringLiteral("terrain_elevation"), {-1, -2, 3, -9999}));
    QString error;
    NormalizedRaster reference;
    QVERIFY2(RasterSource::read(ascPath, reference, &error), qPrintable(error));
    const std::vector<double> expected{-1, -2, 3, -9999};
    const std::vector<std::uint8_t> expectedMask{1, 1, 1, 0};
    QVERIFY(reference.elevations == expected);
    QVERIFY(reference.valid == expectedMask);
    for (const auto& path : {zPath, depthPath, terrainPath}) {
        NormalizedRaster loaded;
        const RasterImportOptions options = path == zPath ? RegisteredDepth() : RasterImportOptions{};
        error = QStringLiteral("stale");
        QVERIFY2(RasterSource::read(path, loaded, &error, options), qPrintable(error));
        QVERIFY(error.isEmpty());
        QCOMPARE(loaded.rows, 2); QCOMPARE(loaded.columns, 2);
        QVERIFY(loaded.elevations == reference.elevations);
        QVERIFY(loaded.valid == reference.valid);
        QVERIFY(loaded.georeferenced);
        QCOMPARE(loaded.xllCorner, reference.xllCorner);
        QCOMPARE(loaded.yllCorner, reference.yllCorner);
        QCOMPARE(loaded.cellSize, reference.cellSize);
        QCOMPARE(loaded.noDataValue, -9999.0);
        QCOMPARE(loaded.sourceSha256, Digest(Bytes(path)));
        QVERIFY2(RasterSource::validateNormalizationRecord(loaded.normalizationRecord(), &error), qPrintable(error));
    }
}

void RasterSourceTests::ascCornerCenterAndOptionalNoData()
{
    QTemporaryDir directory;
    const QString cornerPath = directory.filePath(QStringLiteral("corner.asc"));
    const QString centerPath = directory.filePath(QStringLiteral("center.asc"));
    QVERIFY(Write(cornerPath, Asc));
    QVERIFY(Write(centerPath, "NCOLS +2\r\nNROWS +2\r\nXLLCENTER +11\r\nYLLCENTER +21\r\nCELLSIZE +2\r\nNODATA_VALUE -9999\r\n-1 -2\r\n+3 -9999"));
    NormalizedRaster corner, center;
    QString error;
    QVERIFY2(RasterSource::read(cornerPath, corner, &error), qPrintable(error));
    QVERIFY2(RasterSource::read(centerPath, center, &error), qPrintable(error));
    QCOMPARE(center.xllCorner, corner.xllCorner);
    QCOMPARE(center.yllCorner, corner.yllCorner);
    QVERIFY(center.elevations == corner.elevations);
    QVERIFY(center.valid == corner.valid);
    QVERIFY(center.sourceSha256 != corner.sourceSha256);
    QByteArray noSentinel = Asc;
    noSentinel.replace("NODATA_value -9999\n", "");
    QVERIFY(Write(cornerPath, noSentinel));
    QVERIFY2(RasterSource::read(cornerPath, corner, &error), qPrintable(error));
    QVERIFY(!corner.hasNoData);
    QVERIFY(std::all_of(corner.valid.begin(), corner.valid.end(), [](std::uint8_t valid) { return valid == 1; }));
    QCOMPARE(corner.elevations.back(), -9999.0);
}

void RasterSourceTests::noDataIsIndependentOfRegistration()
{
    QTemporaryDir directory;
    const QString zPath = directory.filePath(QStringLiteral("index.z"));
    const QString hdfPath = directory.filePath(QStringLiteral("index.h5"));
    QVERIFY(Write(zPath, "1 -9999\n2 3\n"));
    QVERIFY(WriteHdf(hdfPath, QStringLiteral("bathymetry_depth"), {1, 9999, 2, 3}, false));
    QString error;
    NormalizedRaster raster;
    QVERIFY2(RasterSource::read(zPath, raster, &error), qPrintable(error));
    QVERIFY(!raster.georeferenced); QVERIFY(!raster.hasNoData);
    QCOMPARE(raster.valid[1], std::uint8_t{1});
    QCOMPARE(raster.elevations[1], 9999.0);
    RasterImportOptions options;
    options.noDataEnabled = true;
    QVERIFY2(RasterSource::read(zPath, raster, &error, options), qPrintable(error));
    QVERIFY(!raster.georeferenced); QVERIFY(raster.hasNoData);
    QCOMPARE(raster.valid[1], std::uint8_t{0});
    QCOMPARE(raster.noDataValue, 9999.0);
    QVERIFY2(RasterSource::validateNormalizationRecord(raster.normalizationRecord(), &error), qPrintable(error));
    QVERIFY2(RasterSource::read(hdfPath, raster, &error), qPrintable(error));
    QVERIFY(!raster.georeferenced); QVERIFY(raster.hasNoData);
    QCOMPARE(raster.valid[1], std::uint8_t{0});
    QCOMPARE(raster.noDataValue, -9999.0);
    QCOMPARE(raster.xllCorner, 0.0); QCOMPARE(raster.yllCorner, 0.0); QCOMPARE(raster.cellSize, 0.0);
    QVERIFY2(RasterSource::read(hdfPath, raster, &error, RegisteredDepth()), qPrintable(error));
    QVERIFY(raster.georeferenced);
    QCOMPARE(raster.xllCorner, 10.0); QCOMPARE(raster.yllCorner, 20.0); QCOMPARE(raster.cellSize, 2.0);
    QCOMPARE(raster.valid[1], std::uint8_t{0});
}

void RasterSourceTests::originalByteHashAndUnicodeFallback()
{
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("данные без расширения.txt"));
    const QByteArray bytes("+1 2\r\n\t-3 4\r\n");
    QVERIFY(Write(path, bytes));
    QString error;
    NormalizedRaster raster;
    QVERIFY2(RasterSource::read(path, raster, &error), qPrintable(error));
    QCOMPARE(raster.format, QStringLiteral("z"));
    QCOMPARE(raster.sourceSha256, Digest(bytes));
    QVERIFY(raster.elevations == std::vector<double>({-1, -2, 3, -4}));
    RasterImportOptions options;
    options.verticalConvention = QStringLiteral("positive_up");
    NormalizedRaster reinterpreted;
    QVERIFY2(RasterSource::read(path, reinterpreted, &error, options), qPrintable(error));
    QCOMPARE(reinterpreted.sourceSha256, raster.sourceSha256);
    QVERIFY(reinterpreted.elevations != raster.elevations);
    const QString hiddenHdf = directory.filePath(QStringLiteral("signature.dat"));
    QVERIFY(WriteHdf(hiddenHdf, QStringLiteral("bathymetry_depth"), {1, 2, 3, 4}));
    QVERIFY2(RasterSource::read(hiddenHdf, raster, &error), qPrintable(error));
    QCOMPARE(raster.format, QStringLiteral("hdf5"));
    QCOMPARE(raster.sourceSha256, Digest(Bytes(hiddenHdf)));
}

void RasterSourceTests::invalidTextIsTransactional_data()
{
    QTest::addColumn<QString>("suffix");
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("empty") << QStringLiteral("z") << QByteArray();
    QTest::newRow("whitespace") << QStringLiteral("z") << QByteArray(" \r\n\t");
    QTest::newRow("ragged") << QStringLiteral("z") << QByteArray("1 2\n3\n");
    QTest::newRow("nan") << QStringLiteral("z") << QByteArray("1 nan\n");
    QTest::newRow("infinite") << QStringLiteral("z") << QByteArray("1 1e999\n");
    QTest::newRow("plus-minus") << QStringLiteral("z") << QByteArray("+-1 2\n");
    QTest::newRow("long-token") << QStringLiteral("z") << QByteArray(4097, '1');
    QTest::newRow("missing-header") << QStringLiteral("asc") << QByteArray("ncols 2\nnrows 2\n");
    QTest::newRow("zero-dimension") << QStringLiteral("asc") << QByteArray("ncols 0\nnrows 2\n");
    QTest::newRow("fractional-dimension") << QStringLiteral("asc") << QByteArray("ncols 2.0\nnrows 2\n");
    QTest::newRow("truncated") << QStringLiteral("asc") << Asc.left(Asc.size() - 6);
    QTest::newRow("extra-payload") << QStringLiteral("asc") << Asc + QByteArray("5\n");
    QByteArray mixed = Asc; mixed.replace("xllcorner 10", "xllcenter 11");
    QTest::newRow("mixed-origin") << QStringLiteral("asc") << mixed;
    QByteArray badCell = Asc; badCell.replace("cellsize 2", "cellsize 0");
    QTest::newRow("zero-cell") << QStringLiteral("asc") << badCell;
    QByteArray extent = Asc; extent.replace("cellsize 2", "cellsize 1e308");
    QTest::newRow("nonfinite-extent") << QStringLiteral("asc") << extent;
    QTest::newRow("not-hdf") << QStringLiteral("h5") << QByteArray("1 2\n3 4\n");
}

void RasterSourceTests::invalidTextIsTransactional()
{
    QFETCH(QString, suffix);
    QFETCH(QByteArray, bytes);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("invalid.") + suffix);
    QVERIFY(Write(path, bytes));
    NormalizedRaster output = Sentinel();
    const NormalizedRaster kept = output;
    QString error;
    QVERIFY(!RasterSource::read(path, output, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(SameOutput(output, kept));
}

void RasterSourceTests::budgetsAreEnforcedBeforePublishing()
{
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("budget.asc"));
    QVERIFY(Write(path, Asc));
    NormalizedRaster output = Sentinel();
    const NormalizedRaster kept = output;
    QString error;
    int progressCalls = 0;
    const LoadControl control{{}, [&](const LoadProgress&) { ++progressCalls; }};
    RasterReadLimits limits;
    limits.maximumFileBytes = static_cast<quint64>(Asc.size() - 1);
    QVERIFY(!RasterSource::read(path, output, &error, {}, control, limits));
    QCOMPARE(progressCalls, 0);
    QVERIFY(SameOutput(output, kept));
    limits = {}; limits.maximumCells = 3;
    QVERIFY(!RasterSource::read(path, output, &error, {}, {}, limits));
    QVERIFY(SameOutput(output, kept));
    const QString zPath = directory.filePath(QStringLiteral("budget.z"));
    QVERIFY(Write(zPath, "1 2\n3 4\n"));
    QVERIFY(!RasterSource::read(zPath, output, &error, {}, {}, limits));
    QVERIFY(SameOutput(output, kept));
    const QString hdfPath = directory.filePath(QStringLiteral("budget.h5"));
    QVERIFY(WriteHdf(hdfPath, QStringLiteral("bathymetry_depth"), {1, 2, 3, 4}));
    QVERIFY(!RasterSource::read(hdfPath, output, &error, {}, {}, limits));
    QVERIFY(SameOutput(output, kept));
    limits.maximumCells = 0;
    QVERIFY(!RasterSource::read(path, output, &error, {}, {}, limits));
    QVERIFY(SameOutput(output, kept));
    QVERIFY(Write(path, "ncols 2147483647\nnrows 2147483647\nxllcorner 0\nyllcorner 0\ncellsize 1\n0\n"));
    QVERIFY(!RasterSource::read(path, output, &error));
    QVERIFY(SameOutput(output, kept));
}

void RasterSourceTests::cancellationIsTransactional_data()
{
    QTest::addColumn<QString>("phase");
    QTest::addColumn<bool>("hdf");
    QTest::newRow("text-chunk") << QStringLiteral("Reading source grid") << false;
    QTest::newRow("text-verification") << QStringLiteral("raster_source_verify") << false;
    QTest::newRow("hdf-before") << QStringLiteral("raster_source_before_hash") << true;
    QTest::newRow("hdf-values") << QStringLiteral("hdf5_raster_read") << true;
    QTest::newRow("hdf-after") << QStringLiteral("raster_source_after_hash") << true;
}

void RasterSourceTests::cancellationIsTransactional()
{
    QFETCH(QString, phase);
    QFETCH(bool, hdf);
    QTemporaryDir directory;
    const QString path = directory.filePath(hdf ? QStringLiteral("cancel.h5") : QStringLiteral("cancel.z"));
    if (hdf) QVERIFY(WriteHdf(path, QStringLiteral("bathymetry_depth"), {1, 2, 3, 4}));
    else QVERIFY(Write(path, "1 2\n3 4\n"));
    bool cancelled = false, reached = false;
    const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (progress.phase == phase && progress.bytesCompleted > 0) { reached = true; cancelled = true; }
    }};
    NormalizedRaster output = Sentinel();
    const NormalizedRaster kept = output;
    QString error;
    QVERIFY(!RasterSource::read(path, output, &error, {}, control));
    QVERIFY(reached);
    QVERIFY2(error.contains(QStringLiteral("cancel"), Qt::CaseInsensitive), qPrintable(error));
    QVERIFY(SameOutput(output, kept));
    cancelled = true;
    QVERIFY(!RasterSource::read(directory.filePath(QStringLiteral("missing.z")), output, &error, {}, control));
    QVERIFY2(error.contains(QStringLiteral("cancel"), Qt::CaseInsensitive), qPrintable(error));
    QVERIFY(SameOutput(output, kept));
}

void RasterSourceTests::changedSourceIsRejected_data()
{
    QTest::addColumn<bool>("hdf");
    QTest::newRow("same-size-restored-time-text") << false;
    QTest::newRow("changed-hdf-source") << true;
}

void RasterSourceTests::changedSourceIsRejected()
{
    QFETCH(bool, hdf);
    QTemporaryDir directory;
    const QString path = directory.filePath(hdf ? QStringLiteral("changed.h5") : QStringLiteral("changed.z"));
    const QString replacementPath = directory.filePath(QStringLiteral("replacement.h5"));
    QByteArray replacement("5 6\n7 8\n");
    if (hdf) {
        QVERIFY(WriteHdf(path, QStringLiteral("bathymetry_depth"), {1, 2, 3, 4}));
        QVERIFY(WriteHdf(replacementPath, QStringLiteral("bathymetry_depth"), {5, 6, 7, 8}));
        replacement = Bytes(replacementPath);
    } else QVERIFY(Write(path, "1 2\n3 4\n"));
    const QDateTime modified = QFileInfo(path).lastModified();
    bool attempted = false, changed = false, restored = false;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        const QString trigger = hdf ? QStringLiteral("raster_source_before_hash") : QStringLiteral("Reading source grid");
        if (attempted || progress.phase != trigger || progress.bytesCompleted == 0) return;
        attempted = true;
        changed = Write(path, replacement);
        QFile file(path);
        restored = file.open(QIODevice::ReadWrite) && file.setFileTime(modified, QFileDevice::FileModificationTime);
    }};
    NormalizedRaster output = Sentinel();
    const NormalizedRaster kept = output;
    QString error;
    QVERIFY(!RasterSource::read(path, output, &error, {}, control));
    QVERIFY(attempted); QVERIFY(changed); QVERIFY(restored);
    QVERIFY2(error.contains(QStringLiteral("changed"), Qt::CaseInsensitive), qPrintable(error));
    QVERIFY(SameOutput(output, kept));
}

void RasterSourceTests::growingSourceStopsAtOriginalExtent()
{
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("growing.z"));
    QByteArray original;
    for (int row = 0; row < 40000; ++row) original += "1 2\n";
    QVERIFY(Write(path, original));
    int callbacks = 0;
    quint64 maximum = 0;
    bool appended = true;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase != QStringLiteral("Reading source grid")) return;
        ++callbacks;
        maximum = std::max(maximum, progress.bytesCompleted);
        QFile file(path);
        appended = appended && file.open(QIODevice::WriteOnly | QIODevice::Append) &&
            file.write(QByteArray(8192, 'x')) == 8192;
    }};
    NormalizedRaster output = Sentinel();
    const NormalizedRaster kept = output;
    QString error;
    QVERIFY(!RasterSource::read(path, output, &error, {}, control));
    QVERIFY(appended);
    QVERIFY2(error.contains(QStringLiteral("changed"), Qt::CaseInsensitive), qPrintable(error));
    QCOMPARE(maximum, static_cast<quint64>(original.size()));
    QCOMPARE(callbacks, static_cast<int>((original.size() + 65535) / 65536));
    QVERIFY(SameOutput(output, kept));
}

void RasterSourceTests::authoritativeMetadataRejectsConflictingOverrides()
{
    QTemporaryDir directory;
    const QString ascPath = directory.filePath(QStringLiteral("registered.asc"));
    const QString hdfPath = directory.filePath(QStringLiteral("registered.h5"));
    QVERIFY(Write(ascPath, Asc));
    QVERIFY(WriteHdf(hdfPath, QStringLiteral("bathymetry_depth"), {1, 2, 3, 9999}));
    NormalizedRaster output = Sentinel();
    const NormalizedRaster kept = output;
    QString error;
    RasterImportOptions options = RegisteredDepth();
    options.noDataEnabled = false;
    options.xllCorner = 11;
    for (const auto& path : {ascPath, hdfPath}) {
        QVERIFY(!RasterSource::read(path, output, &error, options));
        QVERIFY(SameOutput(output, kept));
    }
    options = {}; options.noDataEnabled = true; options.noDataValue = 0;
    for (const auto& path : {ascPath, hdfPath}) {
        QVERIFY(!RasterSource::read(path, output, &error, options));
        QVERIFY(SameOutput(output, kept));
    }
    options = {}; options.verticalConvention = QStringLiteral("positive_up");
    QVERIFY(!RasterSource::read(hdfPath, output, &error, options));
    QVERIFY(SameOutput(output, kept));
    QVERIFY2(RasterSource::read(ascPath, output, &error, options), qPrintable(error));
    options = {}; options.verticalConvention = QStringLiteral("positive_down");
    QVERIFY2(RasterSource::read(ascPath, output, &error, options), qPrintable(error));
    QCOMPARE(output.elevations.front(), 1.0);
    QCOMPARE(output.noDataValue, 9999.0);
    for (const auto& quantity : {QStringLiteral("water_surface_elevation"), QStringLiteral("unrelated")}) {
        QVERIFY(WriteHdf(hdfPath, quantity, {1, 2, 3, 4}));
        output = kept;
        QVERIFY(!RasterSource::read(hdfPath, output, &error));
        QVERIFY(SameOutput(output, kept));
    }
    QVERIFY(WriteHdf(hdfPath, QStringLiteral("terrain_elevation"), {1, 2, 3, 4}, true, QStringLiteral("cm")));
    QVERIFY(!RasterSource::read(hdfPath, output, &error));
    QVERIFY(SameOutput(output, kept));
    options = {}; options.registrationEnabled = true;
    options.xllCorner = std::numeric_limits<double>::max(); options.cellSize = std::numeric_limits<double>::max();
    const QString zPath = directory.filePath(QStringLiteral("extent.z"));
    QVERIFY(Write(zPath, "1 2\n3 4\n"));
    QVERIFY(!RasterSource::read(zPath, output, &error, options));
    QVERIFY(SameOutput(output, kept));
}

void RasterSourceTests::strictNormalizationRecord()
{
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("record.asc"));
    QVERIFY(Write(path, Asc));
    NormalizedRaster raster;
    QString error;
    QVERIFY2(RasterSource::read(path, raster, &error), qPrintable(error));
    const QJsonObject record = raster.normalizationRecord();
    QVERIFY2(RasterSource::validateNormalizationRecord(record, &error), qPrintable(error));
    QVERIFY(!record.contains("source_path"));
    QVERIFY(!record.contains("source_sha256"));
    for (const auto& mutation : {QStringLiteral("version"), QStringLiteral("unknown"), QStringLiteral("missing"),
            QStringLiteral("format"), QStringLiteral("target"), QStringLiteral("source"), QStringLiteral("units"),
            QStringLiteral("orientation"), QStringLiteral("type"), QStringLiteral("negative-cell"),
            QStringLiteral("index-coordinates"), QStringLiteral("option-type"), QStringLiteral("option-conflict"),
            QStringLiteral("option-extra")}) {
        QJsonObject changed = record;
        if (mutation == QStringLiteral("version")) changed.insert("schema_version", 2);
        if (mutation == QStringLiteral("unknown")) changed.insert("source_path", "unwanted.asc");
        if (mutation == QStringLiteral("missing")) changed.remove("has_nodata");
        if (mutation == QStringLiteral("format")) changed.insert("format", "custom");
        if (mutation == QStringLiteral("target")) changed.insert("target_convention", "positive_down");
        if (mutation == QStringLiteral("source")) changed.insert("source_convention", "auto");
        if (mutation == QStringLiteral("units")) changed.insert("units", "cm");
        if (mutation == QStringLiteral("orientation")) changed.insert("orientation", "south_first");
        if (mutation == QStringLiteral("type")) changed.insert("has_nodata", 1);
        if (mutation == QStringLiteral("negative-cell")) changed.insert("cell_size", -1);
        if (mutation == QStringLiteral("index-coordinates")) changed.insert("georeferenced", false);
        if (mutation == QStringLiteral("option-type")) changed.insert("import_options", "wrong");
        if (mutation == QStringLiteral("option-conflict")) {
            auto options = changed.value("import_options").toObject(); options.insert("vertical_convention", "positive_down");
            changed.insert("import_options", options);
        }
        if (mutation == QStringLiteral("option-extra")) {
            auto options = changed.value("import_options").toObject(); options.insert("unrecognized", true);
            changed.insert("import_options", options);
        }
        QVERIFY2(!RasterSource::validateNormalizationRecord(changed, &error), qPrintable(mutation));
        QVERIFY(!error.isEmpty());
    }
    error = QStringLiteral("stale");
    QVERIFY(RasterSource::validateNormalizationRecord(record, &error));
    QVERIFY(error.isEmpty());
}

void RasterSourceTests::normalizationRecordRespectsSourceFormat()
{
    QTemporaryDir directory;
    const QString ascPath = directory.filePath(QStringLiteral("source.asc"));
    const QString zPath = directory.filePath(QStringLiteral("source.z"));
    const QString hdfPath = directory.filePath(QStringLiteral("source.h5"));
    QVERIFY(Write(ascPath, Asc));
    QVERIFY(Write(zPath, "1 2\n3 4\n"));
    QString error;
    NormalizedRaster raster;
    QVERIFY2(RasterSource::read(ascPath, raster, &error), qPrintable(error));
    QJsonObject changed = raster.normalizationRecord();
    changed.insert("source_convention", "positive_down");
    QVERIFY(!RasterSource::validateNormalizationRecord(changed, &error));
    QVERIFY(!error.isEmpty());
    changed = raster.normalizationRecord();
    changed.insert("georeferenced", false);
    changed.insert("xll_corner", 0); changed.insert("yll_corner", 0); changed.insert("cell_size", 0);
    QVERIFY(!RasterSource::validateNormalizationRecord(changed, &error));
    QVERIFY(!error.isEmpty());
    RasterImportOptions explicitDepth;
    explicitDepth.verticalConvention = QStringLiteral("positive_down");
    QVERIFY2(RasterSource::read(ascPath, raster, &error, explicitDepth), qPrintable(error));
    QVERIFY2(RasterSource::validateNormalizationRecord(raster.normalizationRecord(), &error), qPrintable(error));

    QVERIFY2(RasterSource::read(zPath, raster, &error), qPrintable(error));
    changed = raster.normalizationRecord();
    changed.insert("source_convention", "positive_up");
    QVERIFY(!RasterSource::validateNormalizationRecord(changed, &error));
    QVERIFY(!error.isEmpty());
    changed = raster.normalizationRecord();
    changed.insert("georeferenced", true);
    changed.insert("xll_corner", 10); changed.insert("yll_corner", 20); changed.insert("cell_size", 2);
    QVERIFY(!RasterSource::validateNormalizationRecord(changed, &error));
    QVERIFY(!error.isEmpty());
    changed = raster.normalizationRecord();
    RasterImportOptions enabledRegistration;
    enabledRegistration.registrationEnabled = true;
    changed.insert("import_options", enabledRegistration.toJson());
    QVERIFY(!RasterSource::validateNormalizationRecord(changed, &error));
    QVERIFY(!error.isEmpty());
    RasterImportOptions explicitElevation;
    explicitElevation.verticalConvention = QStringLiteral("positive_up");
    QVERIFY2(RasterSource::read(zPath, raster, &error, explicitElevation), qPrintable(error));
    QVERIFY2(RasterSource::validateNormalizationRecord(raster.normalizationRecord(), &error), qPrintable(error));

    // Auto is resolved by authoritative HDF quantity, so both signs remain valid.
    for (const auto& quantity : {QStringLiteral("bathymetry_depth"), QStringLiteral("terrain_elevation")}) {
        QVERIFY(WriteHdf(hdfPath, quantity, {1, 2, 3, 4}));
        QVERIFY2(RasterSource::read(hdfPath, raster, &error), qPrintable(error));
        QVERIFY2(RasterSource::validateNormalizationRecord(raster.normalizationRecord(), &error), qPrintable(error));
        changed = raster.normalizationRecord();
        changed.insert("has_nodata", false);
        QVERIFY(!RasterSource::validateNormalizationRecord(changed, &error));
        QVERIFY(!error.isEmpty());
    }
}

void RasterSourceTests::forbiddenPathsAreRejectedWithoutReading()
{
    NormalizedRaster output = Sentinel();
    const NormalizedRaster kept = output;
    QString error;
    int callbacks = 0;
    const LoadControl control{{}, [&](const LoadProgress&) { ++callbacks; }};
    // These names are deliberately never created or opened by the test.
    for (const auto& path : {QStringLiteral("secrets/raster.z"), QStringLiteral(".env"), QStringLiteral("terrain.pem")}) {
        QVERIFY(!RasterSource::read(path, output, &error, {}, control));
        QVERIFY(SameOutput(output, kept));
    }
    QCOMPARE(callbacks, 0);
}

void RasterSourceTests::exactWindowsPreserveOriginalIdentity_data()
{
    QTest::addColumn<QString>("format");
    QTest::newRow("asc-arbitrary-whitespace-center-origin") << QStringLiteral("asc");
    QTest::newRow("z-registered-depth") << QStringLiteral("z");
    QTest::newRow("z-index-mask") << QStringLiteral("z-index");
    QTest::newRow("hdf5-depth") << QStringLiteral("hdf5-depth");
    QTest::newRow("hdf5-elevation") << QStringLiteral("hdf5-elevation");
}

void RasterSourceTests::exactWindowsPreserveOriginalIdentity()
{
    QFETCH(QString, format);
    QTemporaryDir directory;
    const bool hdf = format.startsWith("hdf5");
    const QString path = directory.filePath(hdf ? "source.h5" : format == "asc" ? "source.asc" : "source.z");
    const std::vector<double> elevations{-1, -2, -3, -4, 5, -9999, 7, 8, 9, 10, 11, 12};
    RasterImportOptions options;
    if (hdf) {
        Hdf5RasterMetadata metadata;
        metadata.rows = 3; metadata.columns = 4; metadata.georeferenced = true;
        metadata.xllCorner = 10; metadata.yllCorner = 20; metadata.cellSize = 2;
        const bool depth = format == "hdf5-depth";
        metadata.quantity = depth ? "bathymetry_depth" : "terrain_elevation";
        metadata.nodataValue = depth ? 9999 : -9999;
        QVERIFY(Hdf5Raster::write(path, metadata, [&](int row, int column, int count, double* values) {
            for (int index = 0; index < count; ++index) {
                const double elevation = elevations[static_cast<std::size_t>(row * 4 + column + index)];
                values[index] = depth ? -elevation : elevation;
            }
            return true;
        }));
    } else if (format == "asc") {
        // ASC rows are counts of samples, independent of physical newlines.
        QVERIFY(Write(path, "ncols 4\nnrows 3\nxllcenter 11\nyllcenter 21\ncellsize 2\nNODATA_value -9999\n"
            "-1\t-2\n-3 -4 5 -9999\r\n7 8\n9 10 11 12\n"));
    } else {
        options = RegisteredDepth();
        if (format == "z-index") options.registrationEnabled = false;
        QVERIFY(Write(path, "\r\n1 2 3 4\r\n\r\n-5 9999 -7 -8\r\n-9 -10 -11 -12\r\n"));
    }
    QString error;
    NormalizedRaster full;
    QVERIFY2(RasterSource::read(path, full, &error, options), qPrintable(error));
    RasterSourceMetadata source;
    QVERIFY2(RasterSource::inspect(path, source, &error, options), qPrintable(error));
    QCOMPARE(source.rows, 3); QCOMPARE(source.columns, 4);
    QCOMPARE(source.sourceSha256, Digest(Bytes(path)));
    QCOMPARE(source.normalizationRecord(), full.normalizationRecord());
    const int windows[][4]{{0, 0, 1, 1}, {1, 1, 2, 3}, {2, 3, 1, 1}, {0, 0, 3, 4}};
    for (const auto& cells : windows) {
        NormalizedRasterWindow window;
        QVERIFY2(RasterSource::readWindow(path, source, cells[0], cells[1], cells[2], cells[3], window, &error), qPrintable(error));
        QCOMPARE(window.source.rows, 3); QCOMPARE(window.source.columns, 4);
        QCOMPARE(window.source.normalizationRecord(), source.normalizationRecord());
        QCOMPARE(window.elevations.size(), static_cast<std::size_t>(cells[2] * cells[3]));
        QCOMPARE(window.valid.size(), window.elevations.size());
        QCOMPARE(window.xllCorner(), source.xllCorner + cells[1] * source.cellSize);
        QCOMPARE(window.yllCorner(), source.yllCorner + (source.rows - cells[0] - cells[2]) * source.cellSize);
        for (int row = 0; row < window.rows; ++row) for (int column = 0; column < window.columns; ++column) {
            const auto local = static_cast<std::size_t>(row * window.columns + column);
            const auto original = static_cast<std::size_t>((window.startRow + row) * full.columns + window.startColumn + column);
            QCOMPARE(window.elevations[local], full.elevations[original]);
            QCOMPARE(window.valid[local], full.valid[original]);
        }
    }
}

void RasterSourceTests::sourceAndWindowBudgetsAreIndependentAndTransactional()
{
    QTemporaryDir directory;
    const QString path = directory.filePath("budget.asc");
    QVERIFY(Write(path, Asc));
    QString error;
    RasterSourceMetadata source;
    source.rows = 17; source.sourceSha256 = "kept";
    const auto kept = source.normalizationRecord();
    QVERIFY(!RasterSource::inspect(path, source, &error, {}, {}, {static_cast<quint64>(Asc.size() - 1), 4}));
    QVERIFY(error.contains("encoded")); QCOMPARE(source.rows, 17); QCOMPARE(source.normalizationRecord(), kept);
    QVERIFY(!RasterSource::inspect(path, source, &error, {}, {}, {static_cast<quint64>(Asc.size()), 3}));
    QCOMPARE(source.normalizationRecord(), kept);
    QVERIFY2(RasterSource::inspect(path, source, &error, {}, {}, {static_cast<quint64>(Asc.size()), 4}), qPrintable(error));
    NormalizedRasterWindow window;
    window.rows = 19; window.elevations = {42}; window.valid = {1};
    QVERIFY(!RasterSource::readWindow(path, source, 0, 0, 1, 1, window, &error, {}, {}, {1, 8}));
    QVERIFY(error.contains("values-and-mask")); QCOMPARE(window.rows, 19); QCOMPARE(window.elevations.front(), 42.0);
    QVERIFY(!RasterSource::readWindow(path, source, 0, 0, 1, 2, window, &error, {}, {}, {1, 1024}));
    QVERIFY(!RasterSource::readWindow(path, source, 1, 1, std::numeric_limits<int>::max(), 1, window, &error));
    QCOMPARE(window.rows, 19); QCOMPARE(window.elevations.front(), 42.0);
    QVERIFY2(RasterSource::readWindow(path, source, 0, 0, 1, 1, window, &error, {}, {}, {1, 9}), qPrintable(error));
    QCOMPARE(window.elevations.front(), -1.0);
    auto incorrect = source; incorrect.xllCorner += 1;
    QVERIFY(!RasterSource::readWindow(path, incorrect, 0, 0, 1, 1, window, &error));
    QCOMPARE(window.source.normalizationRecord(), source.normalizationRecord());
}

void RasterSourceTests::windowRejectsTimestampRestoredChangesOutsideSelection()
{
    QTemporaryDir directory;
    const QString path = directory.filePath("changed.asc");
    QVERIFY(Write(path, Asc));
    RasterSourceMetadata source;
    QString error;
    QVERIFY2(RasterSource::inspect(path, source, &error), qPrintable(error));
    const auto modified = QFileInfo(path).lastModified();
    QByteArray changed = Asc; changed.replace("-1 -2", "-7 -2");
    QCOMPARE(changed.size(), Asc.size());
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QCOMPARE(file.write(changed), static_cast<qint64>(changed.size())); QVERIFY(file.flush());
    QVERIFY(file.setFileTime(modified, QFileDevice::FileModificationTime)); file.close();
    QCOMPARE(QFileInfo(path).lastModified(), modified);
    NormalizedRasterWindow output; output.rows = 17; output.elevations = {42};
    // The changed cell is outside this window. Identity covers the WHOLE file.
    QVERIFY(!RasterSource::readWindow(path, source, 1, 1, 1, 1, output, &error));
    QVERIFY2(error.contains("SHA-256"), qPrintable(error));
    QCOMPARE(output.rows, 17); QCOMPARE(output.elevations.front(), 42.0);
}

void RasterSourceTests::sourcePinsOrDetectsConcurrentMutation()
{
    QTemporaryDir directory;
    QVERIFY(QDir(directory.path()).mkpath("parent/leaf"));
    const QString path = directory.filePath("parent/leaf/pinned.asc");
    QVERIFY(Write(path, Asc));
    RasterSourceMetadata source;
    QString error;
    QVERIFY2(RasterSource::inspect(path, source, &error), qPrintable(error));
#ifdef Q_OS_WIN
    {
        QFile writer(path); QVERIFY(writer.open(QIODevice::ReadWrite));
        RasterSourceMetadata retained = source;
        QVERIFY(!RasterSource::inspect(path, retained, &error));
        QVERIFY2(error.contains("busy"), qPrintable(error));
        QCOMPARE(retained.normalizationRecord(), source.normalizationRecord());
    }
#endif
    bool attempted = false, changed = false;
#ifdef Q_OS_WIN
    bool parentRenamed = false, fileRemoved = false;
#endif
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (attempted || progress.phase != "raster_window_before_hash" || progress.bytesCompleted == 0) return;
        attempted = true;
#ifdef Q_OS_WIN
        parentRenamed = QDir(directory.path()).rename("parent", "renamed-parent");
        fileRemoved = QFile::remove(path);
#endif
        QByteArray replacement = Asc; replacement.replace("-1 -2", "-7 -2");
        changed = Write(path, replacement);
    }};
    NormalizedRasterWindow output; output.rows = 17; output.elevations = {42};
    const bool read = RasterSource::readWindow(path, source, 0, 0, 1, 1, output, &error, control);
    QVERIFY(attempted);
#ifdef Q_OS_WIN
    QVERIFY(!changed); QVERIFY2(read, qPrintable(error)); QCOMPARE(output.elevations.front(), -1.0);
    QVERIFY(!parentRenamed); QVERIFY(!fileRemoved); QVERIFY(QDir(directory.filePath("parent/leaf")).exists());
    QCOMPARE(Bytes(path), Asc);
#else
    QVERIFY(changed); QVERIFY(!read); QVERIFY(error.contains("changed"));
    QCOMPARE(output.rows, 17); QCOMPARE(output.elevations.front(), 42.0);
#endif
}

void RasterSourceTests::windowAndInspectionCancellationAreTransactional()
{
    QTemporaryDir directory;
    const QString path = directory.filePath("cancel.asc");
    QVERIFY(Write(path, Asc));
    RasterSourceMetadata source;
    QString error;
    QVERIFY2(RasterSource::inspect(path, source, &error), qPrintable(error));
    for (const auto& phase : {QStringLiteral("raster_inspect_before_hash"), QStringLiteral("Reading source grid"),
                             QStringLiteral("raster_inspect_verify")}) {
        bool cancelled = false;
        const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) {
            if (progress.phase == phase && progress.bytesCompleted > 0) cancelled = true;
        }};
        RasterSourceMetadata output = source; output.rows = 17;
        QVERIFY(!RasterSource::inspect(path, output, &error, {}, control));
        QVERIFY(cancelled); QVERIFY(error.contains("cancel", Qt::CaseInsensitive)); QCOMPARE(output.rows, 17);
    }
    for (const auto& phase : {QStringLiteral("raster_window_before_hash"), QStringLiteral("Reading source grid"),
                             QStringLiteral("raster_window_verify")}) {
        bool cancelled = false;
        const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) {
            if (progress.phase == phase && progress.bytesCompleted > 0) cancelled = true;
        }};
        NormalizedRasterWindow output; output.rows = 17; output.elevations = {42};
        QVERIFY(!RasterSource::readWindow(path, source, 0, 0, 1, 1, output, &error, control));
        QVERIFY(cancelled); QVERIFY(error.contains("cancel", Qt::CaseInsensitive));
        QCOMPARE(output.rows, 17); QCOMPARE(output.elevations.front(), 42.0);
    }
}

void RasterSourceTests::malformedUnselectedTextCannotBeAdmitted_data()
{
    QTest::addColumn<QString>("suffix"); QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("asc-extra") << QStringLiteral("asc") << Asc + " 7";
    QTest::newRow("asc-unselected-nonfinite") << QStringLiteral("asc") << QByteArray(Asc).replace("3 -9999", "nan -9999");
    QTest::newRow("z-ragged") << QStringLiteral("z") << QByteArray("1 2\n3\n");
    QTest::newRow("z-unselected-nonfinite") << QStringLiteral("z") << QByteArray("1 2\n3 inf\n");
}

void RasterSourceTests::malformedUnselectedTextCannotBeAdmitted()
{
    QFETCH(QString, suffix); QFETCH(QByteArray, bytes);
    QTemporaryDir directory;
    const QString path = directory.filePath("bad." + suffix);
    QVERIFY(Write(path, bytes));
    RasterSourceMetadata output; output.rows = 17; output.sourceSha256 = "kept";
    QString error;
    QVERIFY(!RasterSource::inspect(path, output, &error));
    QVERIFY(!error.isEmpty()); QCOMPARE(output.rows, 17); QCOMPARE(output.sourceSha256, QStringLiteral("kept"));
}

QTEST_GUILESS_MAIN(RasterSourceTests)
#include "RasterSourceTests.moc"
