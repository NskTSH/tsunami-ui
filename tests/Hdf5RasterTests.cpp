#include "io/Hdf5Raster.h"
#include "io/Hdf5Support.h"
#include "model/RasterSource.h"
#include "model/LocalDomainPreparation.h"
#include "model/PreparedDomain.h"
#include "solver/PreparedSolverInput.h"

#include <QFile>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <algorithm>
#include <limits>

namespace {
using Hdf5Support::Id;

QJsonObject Meta(int rows = 2, int columns = 3)
{
    return {{"format", "nsktsh-raster-hdf5"}, {"schema_version", 1}, {"rows", rows}, {"columns", columns},
        {"quantity", "bathymetry_depth"}, {"units", "m"}, {"orientation", "row_major_north_first"},
        {"georeferenced", true}, {"xll_corner", 10}, {"yll_corner", 20}, {"cell_size", 2}, {"nodata_value", 9999}};
}

bool Raw(const QString& path, const QString& variation)
{
    Hdf5Support::Guard guard;
    if (!guard.ready()) return false;
    Id access = Hdf5Support::FileAccess();
    Id file(H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()), H5Fclose);
    if (!file) return false;
    QJsonObject metadata = variation == "large-chunk" ? Meta(1, 20000) : Meta();
    if (variation == "metadata") metadata.insert("format", "unrelated-format");
    if (variation == "version") metadata.insert("schema_version", 2);
    if (variation == "orientation") metadata.insert("orientation", "south_first");
    if (variation == "fractional-shape") metadata.insert("rows", 2.5);
    const QByteArray bytes = QJsonDocument(metadata).toJson(QJsonDocument::Compact);
    const hsize_t metadataShape[1]{static_cast<hsize_t>(bytes.size())};
    Id metadataSpace(H5Screate_simple(1, metadataShape, nullptr), H5Sclose);
    Id metadataProperties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
    if (variation == "metadata-compressed-bomb" &&
        (H5Pset_chunk(metadataProperties.get(), 1, metadataShape) < 0 || H5Pset_deflate(metadataProperties.get(), 4) < 0)) return false;
    Id metadataDataset(H5Dcreate2(file.get(), "/metadata", H5T_STD_U8LE, metadataSpace.get(),
        H5P_DEFAULT, metadataProperties.get(), H5P_DEFAULT), H5Dclose);
    if (!metadataDataset || H5Dwrite(metadataDataset.get(), H5T_NATIVE_UCHAR, H5S_ALL, H5S_ALL,
        H5P_DEFAULT, bytes.constData()) < 0) return false;
    if (variation == "metadata-compressed-bomb") {
        const QByteArray compressed = qCompress(QByteArray(4 * 1024 * 1024, 'X'), 9).mid(4);
        const hsize_t start[1]{0};
        if (H5Dflush(metadataDataset.get()) < 0 || H5Dwrite_chunk(metadataDataset.get(), H5P_DEFAULT, 0, start,
            static_cast<size_t>(compressed.size()), compressed.constData()) < 0) return false;
    }
    if (variation == "external-link")
        return H5Lcreate_external("must-not-open.h5", "/values", file.get(), "/values", H5P_DEFAULT, H5P_DEFAULT) >= 0;
    if (variation == "soft-link")
        return H5Lcreate_soft("/metadata", file.get(), "/values", H5P_DEFAULT, H5P_DEFAULT) >= 0;
    if (variation == "extra-link" && H5Lcreate_hard(file.get(), "/metadata", file.get(), "/extra", H5P_DEFAULT, H5P_DEFAULT) < 0) return false;
    hsize_t shape[2]{2, 3};
    if (variation == "shape") { shape[0] = 3; shape[1] = 2; }
    if (variation == "large-chunk") { shape[0] = 1; shape[1] = 20000; }
    const int rank = variation == "rank" ? 1 : 2;
    Id space(H5Screate_simple(rank, shape, nullptr), H5Sclose);
    Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
    if (variation == "large-chunk" && (H5Pset_chunk(properties.get(), 2, shape) < 0 || H5Pset_deflate(properties.get(), 4) < 0)) return false;
    if (variation == "values-compressed-bomb" && (H5Pset_chunk(properties.get(), 2, shape) < 0 || H5Pset_deflate(properties.get(), 4) < 0)) return false;
    if (variation == "external-storage" && H5Pset_external(properties.get(), "must-not-open.bin", 0, H5F_UNLIMITED) < 0) return false;
    if (variation == "virtual") {
        Id source(H5Screate_simple(2, shape, nullptr), H5Sclose);
        if (H5Pset_virtual(properties.get(), space.get(), "must-not-open.h5", "/values", source.get()) < 0) return false;
    }
    Id dataset(H5Dcreate2(file.get(), "/values", variation == "type" ? H5T_STD_U8LE : H5T_IEEE_F64LE,
        space.get(), H5P_DEFAULT, properties.get(), H5P_DEFAULT), H5Dclose);
    if (!dataset) return false;
    if (variation == "values-compressed-bomb") {
        const QByteArray compressed = qCompress(QByteArray(4 * 1024 * 1024, 'X'), 9).mid(4);
        const hsize_t start[2]{0, 0};
        if (H5Dwrite_chunk(dataset.get(), H5P_DEFAULT, 0, start,
            static_cast<size_t>(compressed.size()), compressed.constData()) < 0) return false;
    }
    if (variation == "valid" || variation == "non-finite") {
        double values[6]{1, 2, 3, 4, 5, 6};
        if (variation == "non-finite") values[2] = std::numeric_limits<double>::quiet_NaN();
        if (H5Dwrite(dataset.get(), H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, values) < 0) return false;
    }
    return true;
}

QByteArray Read(const QString& path)
{ QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }

bool Write(const QString& path, const QByteArray& bytes)
{ QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(); }

// Synthetic logical-size proof, not the physical 12 GiB resource acceptance.
// 32 GiB logical values, explicit NODATA fill, one real nonzero ROI chunk.
bool SparseTerrain(const QString& path)
{
    Hdf5Support::Guard guard;
    if (!guard.ready()) return false;
    Id access = Hdf5Support::FileAccess();
    Id file(H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()), H5Fclose);
    if (!file) return false;
    const QByteArray bytes = QJsonDocument(Meta(65536, 65536)).toJson(QJsonDocument::Compact);
    const hsize_t metaShape[1]{static_cast<hsize_t>(bytes.size())};
    Id metaSpace(H5Screate_simple(1, metaShape, nullptr), H5Sclose);
    Id meta(H5Dcreate2(file.get(), "/metadata", H5T_STD_U8LE, metaSpace.get(), H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT), H5Dclose);
    if (!meta || H5Dwrite(meta.get(), H5T_NATIVE_UCHAR, H5S_ALL, H5S_ALL, H5P_DEFAULT, bytes.constData()) < 0) return false;
    const hsize_t shape[2]{65536, 65536}, chunks[2]{16, 16};
    Id space(H5Screate_simple(2, shape, nullptr), H5Sclose);
    Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
    const double fill = 9999;
    if (!space || !properties || H5Pset_chunk(properties.get(), 2, chunks) < 0 ||
        H5Pset_fill_value(properties.get(), H5T_NATIVE_DOUBLE, &fill) < 0 ||
        H5Pset_shuffle(properties.get()) < 0 || H5Pset_deflate(properties.get(), 4) < 0 ||
        H5Pset_fletcher32(properties.get()) < 0) return false;
    Id values(H5Dcreate2(file.get(), "/values", H5T_IEEE_F64LE, space.get(), H5P_DEFAULT, properties.get(), H5P_DEFAULT), H5Dclose);
    const hsize_t start[2]{60000, 61000}, count[2]{2, 3};
    Id memory(H5Screate_simple(2, count, nullptr), H5Sclose);
    const double roi[6]{11, 12, 13, 21, 22, 23};
    return values && memory && H5Sselect_hyperslab(space.get(), H5S_SELECT_SET, start, nullptr, count, nullptr) >= 0 &&
        H5Dwrite(values.get(), H5T_NATIVE_DOUBLE, memory.get(), space.get(), H5P_DEFAULT, roi) >= 0;
}
}

class Hdf5RasterTests : public QObject
{
    Q_OBJECT
private slots:
    void compressedUnicodeRoundTrip();
    void longUnicodePathRoundTrip();
    void windowReadsOnlyRequestedRowsAndMovesRegistration();
    void independentUncompressedBaseline();
    void invalidFileIsTransactional_data();
    void invalidFileIsTransactional();
    void readCancellationPreservesOutput();
    void cancellationInsideSliceHasACancellationDiagnostic_data();
    void cancellationInsideSliceHasACancellationDiagnostic();
    void writeCancellationAndProviderFailureAreAtomic();
    void invalidWriterMetadataAndValuesAreRejected();
    void signatureAndDecodedBudgetAreRequired();
    void metadataAdmissionDoesNotDecodeValues();
    void largeLogicalSourceUsesOnlyExactSelectedArray();
    void largeLogicalCropBuildsAndColdReopensWithOriginalProvenance();
    void hdfSourcePinAndExpectedShaAreRequired();
};

void Hdf5RasterTests::compressedUnicodeRoundTrip()
{
    QTemporaryDir root;
    const QString path = root.filePath(QString::fromUtf8("\xD1\x80\xD0\xB5\xD0\xBB\xD1\x8C\xD0\xB5\xD1\x84-\xE6\xBC\xA2.h5"));
    Hdf5RasterMetadata metadata;
    metadata.rows = 256; metadata.columns = 1024; metadata.georeferenced = true;
    metadata.xllCorner = 12.5; metadata.yllCorner = -30; metadata.cellSize = 2.5; metadata.nodataValue = 9999;
    QString error;
    QVERIFY2(Hdf5Raster::write(path, metadata, [](int row, int column, int count, double* values) {
        for (int index = 0; index < count; ++index) values[index] = row == 1 && column + index == 2 ? 9999.0 : row * 0.5 + column + index;
        return true;
    }, &error), qPrintable(error));
    QVERIFY(Hdf5Support::IsHdf5(path));
    QVERIFY(QFileInfo(path).size() < static_cast<qint64>(metadata.rows) * metadata.columns * 8);
    Hdf5RasterData loaded;
    QVERIFY2(Hdf5Raster::read(path, loaded, &error), qPrintable(error));
    QCOMPARE(loaded.metadata.rows, metadata.rows);
    QCOMPARE(loaded.metadata.columns, metadata.columns);
    QCOMPARE(loaded.metadata.quantity, QStringLiteral("bathymetry_depth"));
    QCOMPARE(loaded.metadata.nodataValue, 9999.0);
    QCOMPARE(loaded.metadata.cellSize, 2.5);
    QCOMPARE(loaded.values.size(), std::size_t{256 * 1024});
    QCOMPARE(loaded.values[1026], 9999.0);
    QCOMPARE(loaded.values.back(), 255 * 0.5 + 1023);
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_HDF5_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        const QString retained = QDir(evidence).filePath("example-typed-terrain.h5");
        QVERIFY(!QFileInfo::exists(retained));
        QVERIFY(QFile::copy(path, retained));
    }
}

void Hdf5RasterTests::longUnicodePathRoundTrip()
{
    QTemporaryDir root;
    const QString relative = QString(60, QChar(0x6d77)) + '/' + QString(60, QChar(0x043c)) + '/' +
        QString(60, QLatin1Char('x')) + '/' + QString(60, QLatin1Char('y'));
    const QString parent = root.filePath(relative);
    QVERIFY(QDir().mkpath(parent));
    const QString path = QDir(parent).filePath(QStringLiteral("terrain.h5"));
    QVERIFY(path.size() > 260);
    Hdf5RasterMetadata metadata;
    metadata.rows = 2;
    metadata.columns = 3;
    QString error;
    QVERIFY2(Hdf5Raster::write(path, metadata, [](int row, int column, int count, double* values) {
        for (int index = 0; index < count; ++index) values[index] = row * 3 + column + index;
        return true;
    }, &error), qPrintable(error));
    Hdf5RasterData loaded;
    QVERIFY2(Hdf5Raster::read(path, loaded, &error), qPrintable(error));
    QCOMPARE(loaded.values.size(), std::size_t{6});
    QCOMPARE(loaded.values.front(), 0.0);
    QCOMPARE(loaded.values.back(), 5.0);
}

void Hdf5RasterTests::windowReadsOnlyRequestedRowsAndMovesRegistration()
{
    QTemporaryDir root;
    const QString path = root.filePath("window.h5");
    Hdf5RasterMetadata metadata;
    metadata.rows = 4; metadata.columns = 20000; metadata.georeferenced = true;
    metadata.xllCorner = 10; metadata.yllCorner = 20; metadata.cellSize = 2;
    QString error;
    QVERIFY(Hdf5Raster::write(path, metadata, [](int row, int column, int count, double* values) {
        for (int index = 0; index < count; ++index) values[index] = row * 100000.0 + column + index;
        return true;
    }, &error));
    quint64 reportedBytes = 0;
    const LoadControl control{{}, [&](const LoadProgress& progress) { reportedBytes = progress.bytesCompleted; }};
    Hdf5RasterData window;
    QVERIFY2(Hdf5Raster::readWindow(path, 1, 8191, 2, 3, window, &error, control, 6 * sizeof(double)), qPrintable(error));
    QCOMPARE(window.values, (std::vector<double>{108191, 108192, 108193, 208191, 208192, 208193}));
    QCOMPARE(window.metadata.rows, 2);
    QCOMPARE(window.metadata.columns, 3);
    QCOMPARE(window.metadata.xllCorner, 16392.0);
    QCOMPARE(window.metadata.yllCorner, 22.0);
    QCOMPARE(reportedBytes, quint64{48});
    QVERIFY(!Hdf5Raster::read(path, window, &error, {}, 6 * sizeof(double)));
    QCOMPARE(window.values.size(), std::size_t{6});
    QVERIFY(!Hdf5Raster::readWindow(path, -1, 0, 1, 1, window, &error));
    QVERIFY(!Hdf5Raster::readWindow(path, 3, 0, 2, 1, window, &error));
}

void Hdf5RasterTests::independentUncompressedBaseline()
{
    QTemporaryDir root;
    const QString path = root.filePath("raw.h5");
    QVERIFY(Raw(path, "valid"));
    Hdf5RasterData loaded;
    QString error;
    QVERIFY2(Hdf5Raster::read(path, loaded, &error), qPrintable(error));
    QCOMPARE(loaded.values, (std::vector<double>{1, 2, 3, 4, 5, 6}));
}

void Hdf5RasterTests::invalidFileIsTransactional_data()
{
    QTest::addColumn<QString>("variation");
    for (const auto* variation : {"metadata", "version", "orientation", "fractional-shape", "rank", "type", "shape", "large-chunk",
             "external-link", "soft-link", "external-storage", "virtual", "extra-link", "non-finite",
             "metadata-compressed-bomb", "values-compressed-bomb"})
        QTest::newRow(variation) << QString::fromLatin1(variation);
}

void Hdf5RasterTests::invalidFileIsTransactional()
{
    QFETCH(QString, variation);
    QTemporaryDir root;
    const QString path = root.filePath("invalid.h5");
    QVERIFY2(Raw(path, variation), qPrintable(variation));
    Hdf5RasterData kept;
    kept.metadata.rows = 9;
    kept.values = {42};
    QString error;
    QVERIFY(!Hdf5Raster::read(path, kept, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(kept.metadata.rows, 9);
    QCOMPARE(kept.values, std::vector<double>{42});
    QVERIFY(!QFileInfo::exists(root.filePath("must-not-open.bin")));
}

void Hdf5RasterTests::readCancellationPreservesOutput()
{
    QTemporaryDir root;
    const QString path = root.filePath("cancel.h5");
    Hdf5RasterMetadata metadata;
    metadata.rows = 4; metadata.columns = 20000;
    QVERIFY(Hdf5Raster::write(path, metadata, [](int, int, int count, double* values) { std::fill_n(values, count, 3.0); return true; }));
    bool cancelled = false;
    const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) { if (progress.bytesCompleted > 0) cancelled = true; }};
    Hdf5RasterData kept;
    kept.values = {7};
    QString error;
    QVERIFY(!Hdf5Raster::read(path, kept, &error, control));
    QVERIFY(error.contains("cancel"));
    QCOMPARE(kept.values, std::vector<double>{7});
}

void Hdf5RasterTests::cancellationInsideSliceHasACancellationDiagnostic_data()
{
    QTest::addColumn<bool>("valuesSlice");
    QTest::newRow("metadata-slice") << false;
    QTest::newRow("compressed-values-slice") << true;
}

void Hdf5RasterTests::cancellationInsideSliceHasACancellationDiagnostic()
{
    QFETCH(bool, valuesSlice);
    QTemporaryDir root;
    const QString path = root.filePath("cancel-inside-slice.h5");
    Hdf5RasterMetadata metadata;
    metadata.rows = 2;
    metadata.columns = 10000;
    QString error;
    QVERIFY2(Hdf5Raster::write(path, metadata, [](int, int, int count, double* values) {
        std::fill_n(values, count, 3.0);
        return true;
    }, &error), qPrintable(error));
    Hdf5RasterData baseline;
    QVERIFY2(Hdf5Raster::read(path, baseline, &error), qPrintable(error));
    QCOMPARE(baseline.values.size(), std::size_t{20000});
    const QByteArray original = Read(path);
    int checks = 0;
    bool valuesPhase = false;
    bool cancelled = false;
    const LoadControl control{[&] {
        if (!valuesSlice || valuesPhase) {
            ++checks;
            // Metadata: pass the entry check and Guard's before/after-lock
            // checks, then cancel at ReadSlice's post-read check. Values:
            // after the 0-byte progress report, pass the outer-loop and
            // ReadSlice entry checks, then cancel inside DecodeChunk.
            if (checks == (valuesSlice ? 3 : 5)) cancelled = true;
        }
        return cancelled;
    }, [&](const LoadProgress& progress) {
        if (progress.phase == "hdf5_raster_read" && progress.bytesCompleted == 0) valuesPhase = true;
    }};
    Hdf5RasterData kept;
    kept.metadata.rows = 91;
    kept.values = {7};
    QVERIFY(!Hdf5Raster::read(path, kept, &error, control));
    QVERIFY(cancelled);
    QCOMPARE(valuesPhase, valuesSlice);
    QVERIFY2(error.contains("cancel", Qt::CaseInsensitive), qPrintable(error));
    QVERIFY(!error.contains("corrupt", Qt::CaseInsensitive));
    QVERIFY(!error.contains("invalid", Qt::CaseInsensitive));
    QCOMPARE(kept.metadata.rows, 91);
    QCOMPARE(kept.values, std::vector<double>{7});
    QCOMPARE(Read(path), original);
}

void Hdf5RasterTests::writeCancellationAndProviderFailureAreAtomic()
{
    QTemporaryDir root;
    const QString path = root.filePath("kept.h5");
    QVERIFY(Write(path, "previous destination"));
    Hdf5RasterMetadata metadata;
    metadata.rows = 2; metadata.columns = 20000;
    bool cancelled = false;
    const LoadControl control{[&] { return cancelled; }, [&](const LoadProgress& progress) { if (progress.bytesCompleted > 0) cancelled = true; }};
    QString error;
    QVERIFY(!Hdf5Raster::write(path, metadata, [](int, int, int count, double* values) { std::fill_n(values, count, 3.0); return true; }, &error, control));
    QVERIFY(error.contains("cancel"));
    QCOMPARE(Read(path), QByteArray("previous destination"));
    QVERIFY(!Hdf5Raster::write(path, metadata, [](int, int, int, double*) { return false; }, &error));
    QCOMPARE(Read(path), QByteArray("previous destination"));
}

void Hdf5RasterTests::invalidWriterMetadataAndValuesAreRejected()
{
    QTemporaryDir root;
    const QString path = root.filePath("invalid.h5");
    Hdf5RasterMetadata metadata;
    metadata.rows = 1; metadata.columns = 1;
    auto provider = [](int, int, int, double* output) { *output = 3; return true; };
    metadata.georeferenced = true;
    QVERIFY(!Hdf5Raster::write(path, metadata, provider));
    metadata.cellSize = 1;
    QVERIFY(!Hdf5Raster::write(path, metadata, [](int, int, int, double* output) { *output = std::numeric_limits<double>::infinity(); return true; }));
    QVERIFY(!QFileInfo::exists(path));
}

void Hdf5RasterTests::signatureAndDecodedBudgetAreRequired()
{
    QTemporaryDir root;
    const QString path = root.filePath("text.h5");
    QVERIFY(Write(path, "1 2\n3 4\n"));
    Hdf5RasterData output;
    QVERIFY(!Hdf5Raster::read(path, output));
    QVERIFY(Raw(path, "valid"));
    QVERIFY(!Hdf5Raster::read(path, output, nullptr, {}, 5 * sizeof(double)));
    QByteArray truncated = Read(path);
    truncated.truncate(truncated.size() / 2);
    QVERIFY(Write(path, truncated));
    QVERIFY(!Hdf5Raster::read(path, output));
}

void Hdf5RasterTests::metadataAdmissionDoesNotDecodeValues()
{
    QTemporaryDir root;
    const QString path = root.filePath("metadata-only.h5");
    // A deliberately invalid values payload is not decoded by metadata admission.
    QVERIFY(Raw(path, "values-compressed-bomb"));
    Hdf5RasterMetadata metadata;
    QString error;
    int valuesProgress = 0;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase == "hdf5_raster_read") ++valuesProgress;
    }};
    QVERIFY2(Hdf5Raster::readMetadata(path, metadata, &error, control), qPrintable(error));
    QCOMPARE(metadata.rows, 2); QCOMPARE(metadata.columns, 3); QCOMPARE(valuesProgress, 0);
    Hdf5RasterData output;
    QVERIFY(!Hdf5Raster::read(path, output, &error));
    for (const auto& variation : {QStringLiteral("shape"), QStringLiteral("external-link"),
                                 QStringLiteral("large-chunk"), QStringLiteral("metadata-compressed-bomb")}) {
        QVERIFY(Raw(path, variation));
        metadata.rows = 17;
        QVERIFY(!Hdf5Raster::readMetadata(path, metadata, &error));
        QCOMPARE(metadata.rows, 17);
    }
    QVERIFY(Raw(path, "valid"));
    const LoadControl cancelled{[] { return true; }, {}};
    metadata.rows = 17;
    QVERIFY(!Hdf5Raster::readMetadata(path, metadata, &error, cancelled));
    QCOMPARE(metadata.rows, 17); QVERIFY(error.contains("cancel"));
}

void Hdf5RasterTests::largeLogicalSourceUsesOnlyExactSelectedArray()
{
    QTemporaryDir root;
    const QString path = root.filePath("large-logical.h5");
    QVERIFY(SparseTerrain(path));
    QVERIFY(QFileInfo(path).size() < 1024 * 1024);
    QString error;
    Hdf5RasterMetadata metadata;
    QVERIFY2(Hdf5Raster::readMetadata(path, metadata, &error), qPrintable(error));
    QCOMPARE(metadata.rows, 65536); QCOMPARE(metadata.columns, 65536);
    Hdf5RasterData forbidden;
    QVERIFY(!Hdf5Raster::read(path, forbidden, &error)); // 32 GiB exceeds legacy decoded cap.
    QVERIFY(forbidden.values.empty());
    RasterSourceMetadata source;
    QVERIFY2(RasterSource::inspect(path, source, &error), qPrintable(error));
    QCOMPARE(source.rows, 65536); QCOMPARE(source.columns, 65536);
    quint64 maximumDecoded = 0;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase == "hdf5_raster_read") maximumDecoded = std::max(maximumDecoded, progress.bytesTotal);
    }};
    NormalizedRasterWindow window;
    QVERIFY2(RasterSource::readWindow(path, source, 60000, 61000, 2, 3, window, &error, control,
        {}, {6, 54}), qPrintable(error));
    QCOMPARE(window.elevations.size(), std::size_t{6}); QCOMPARE(window.valid.size(), std::size_t{6});
    QCOMPARE(maximumDecoded, quint64{48});
    QCOMPARE(window.elevations.front(), -11.0); QCOMPARE(window.elevations.back(), -23.0);
    QVERIFY(std::all_of(window.valid.cbegin(), window.valid.cend(), [](auto value) { return value == 1; }));
    QCOMPARE(window.source.xllCorner, 10.0); QCOMPARE(window.source.yllCorner, 20.0);
    QCOMPARE(window.xllCorner(), 122010.0); QCOMPARE(window.yllCorner(), 11088.0);
    QCOMPARE(window.source.sourceSha256, source.sourceSha256);
    QVERIFY2(RasterSource::readWindow(path, source, 60000, 60999, 1, 2, window, &error), qPrintable(error));
    QCOMPARE(window.valid[0], std::uint8_t{0}); QCOMPARE(window.elevations[0], -9999.0);
    QCOMPARE(window.valid[1], std::uint8_t{1}); QCOMPARE(window.elevations[1], -11.0);
    bool cancelled = false;
    const LoadControl cancelInPayload{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (progress.phase == "hdf5_raster_read" && progress.bytesCompleted > 0) cancelled = true;
    }};
    QVERIFY(!RasterSource::readWindow(path, source, 60000, 61000, 2, 3, window, &error, cancelInPayload));
    QVERIFY(cancelled); QVERIFY(error.contains("cancel", Qt::CaseInsensitive));
    QCOMPARE(window.rows, 1); QCOMPARE(window.columns, 2); QCOMPARE(window.elevations.front(), -9999.0);
    auto retained = source;
    QVERIFY(!RasterSource::inspect(path, retained, &error, {}, {},
        {72ULL * 1024 * 1024 * 1024, 4ULL * 1024 * 1024 * 1024 - 1}));
    QCOMPARE(retained.sourceSha256, source.sourceSha256); QCOMPARE(retained.rows, source.rows);
    NormalizedRaster legacy;
    QVERIFY(!RasterSource::read(path, legacy, &error)); QVERIFY(legacy.elevations.empty());
}

void Hdf5RasterTests::largeLogicalCropBuildsAndColdReopensWithOriginalProvenance()
{
    QTemporaryDir root;
    const QString path = root.filePath("large-logical.h5");
    QVERIFY(SparseTerrain(path));
    QString error;
    RasterSourceMetadata source;
    QVERIFY2(RasterSource::inspect(path, source, &error), qPrintable(error));
    LocalDomainPreparationOptions options;
    options.inputPath = path; options.outputDirectory = root.filePath("prepared");
    options.horizontalCrs = "LOCAL_METRES"; options.verticalDatum = "MSL";
    options.cropEnabled = true; options.cropRow = 60000; options.cropColumn = 61000;
    options.cropRows = 2; options.cropColumns = 3; options.refinementRatio = 2;
    QString manifest;
    QVERIFY2(LocalDomainPreparation::prepare(options, &manifest, &error), qPrintable(error));
    const auto prepared = PreparedDomain::load(manifest, &error);
    QVERIFY2(prepared.has_value(), qPrintable(error));
    QCOMPARE(prepared->rows, 4); QCOMPARE(prepared->columns, 6);
    QCOMPARE(prepared->xllCorner, 122010.0); QCOMPARE(prepared->yllCorner, 11088.0); QCOMPARE(prepared->cellSize, 1.0);
    QCOMPARE(prepared->elevations.front(), -11.0); QCOMPARE(prepared->elevations.back(), -23.0);
    const auto document = QJsonDocument::fromJson(Read(manifest)).object();
    const auto original = document.value("source").toObject();
    QCOMPARE(original.value("rows").toInt(), 65536); QCOMPARE(original.value("columns").toInt(), 65536);
    QCOMPARE(original.value("sha256").toString(), source.sourceSha256);
    QCOMPARE(document.value("normalization").toObject(), source.normalizationRecord());
    const auto provenance = document.value("provenance").toObject();
    QCOMPARE(provenance.value("crop_row").toInt(), 60000); QCOMPARE(provenance.value("crop_column").toInt(), 61000);
    const QByteArray savedManifest = Read(manifest);
    for (const double invalidRows : {65537.0, 2147483648.0}) {
        auto invalid = document;
        auto identity = original; identity.insert("rows", invalidRows); invalid.insert("source", identity);
        QVERIFY(Write(manifest, QJsonDocument(invalid).toJson(QJsonDocument::Compact)));
        QVERIFY(!PreparedDomain::load(manifest, &error));
        QVERIFY2(error.contains("source identity"), qPrintable(error));
    }
    auto oversizedRoot = document;
    auto invalidGrid = oversizedRoot.value("grid").toObject(); invalidGrid.insert("rows", 1000001);
    oversizedRoot.insert("grid", invalidGrid);
    QVERIFY(Write(manifest, QJsonDocument(oversizedRoot).toJson(QJsonDocument::Compact)));
    QVERIFY(!PreparedDomain::load(manifest, &error));
    QVERIFY(Write(manifest, savedManifest));
    auto noCrop = options; noCrop.outputDirectory = root.filePath("oversized-root"); noCrop.cropEnabled = false;
    QString unchanged = "unchanged";
    QVERIFY(!LocalDomainPreparation::prepare(noCrop, &unchanged, &error));
    QVERIFY2(error.contains("one-million-cell"), qPrintable(error));
    QCOMPARE(unchanged, QStringLiteral("unchanged")); QVERIFY(!QFileInfo::exists(noCrop.outputDirectory));
    // Cold admission uses the saved canonical root, not any source array/cache.
    QVERIFY(QFile::remove(path));
    const auto cold = PreparedDomain::load(manifest, &error);
    QVERIFY2(cold.has_value(), qPrintable(error));
    QCOMPARE(cold->elevations, prepared->elevations);
    QCOMPARE(cold->xllCorner, prepared->xllCorner); QCOMPARE(cold->yllCorner, prepared->yllCorner);
    QCOMPARE(cold->sourceSha256, source.sourceSha256);

    // Complete application-side request admission, without a solver DLL or a
    // physical calculation. Only the bounded prepared root is an input asset;
    // the missing 32 GiB logical HDF5 is historical source provenance.
    RunupScenarioOptions run;
    run.solverId = "coastal-fv-reference-cpu";
    run.applicationOwnedOutput = true;
    run.steps = 2; run.stepSeconds = 0.01;
    const auto configuration = cold->buildRunupConfiguration(run, &error);
    QVERIFY2(configuration.has_value(), qPrintable(error));
    QCOMPARE(configuration->value("metadata").toObject().value("source_sha256").toString(), source.sourceSha256);
    const auto inputs = configuration->value("inputs").toArray();
    QCOMPARE(inputs.size(), qsizetype{1});
    QCOMPARE(inputs.first().toObject().value("path").toString(), cold->gridPath);
    QCOMPARE(inputs.first().toObject().value("sha256").toString(), cold->gridSha256);
    const QString canonicalPath = root.filePath("bounded-runup.json");
    QVERIFY(Write(canonicalPath, QJsonDocument(*configuration).toJson(QJsonDocument::Compact)));
    const auto input = PreparedSolverInput::prepare({}, {}, canonicalPath, &error, {}, 64 * 1024);
    QVERIFY2(input, qPrintable(error));
    QVERIFY(input->isCanonical()); QVERIFY(input->isGeoreferenced());
    QCOMPARE(input->horizontalCrs(), QStringLiteral("LOCAL_METRES"));
    QCOMPARE(input->verticalDatum(), QStringLiteral("MSL"));
    const auto& abi = input->abi();
    QCOMPARE(abi.grid_count, uint64_t{1}); QCOMPARE(abi.mesh_count, uint64_t{0});
    QCOMPARE(abi.steps, uint64_t{2}); QCOMPARE(abi.step_seconds, 0.01);
    const auto& grid = abi.grids[0];
    QCOMPARE(grid.parent_index, int32_t{-1});
    QCOMPARE(grid.rows, uint64_t{4}); QCOMPARE(grid.columns, uint64_t{6}); QCOMPARE(grid.value_count, uint64_t{24});
    QCOMPARE(grid.xll_corner, 122010.0); QCOMPARE(grid.yll_corner, 11088.0);
    QCOMPARE(grid.spacing_x, 1.0); QCOMPARE(grid.spacing_y, 1.0);
    QVERIFY(grid.depth); QVERIFY(grid.valid);
    const QByteArray settings(abi.settings_json.data, static_cast<qsizetype>(abi.settings_json.size));
    QVERIFY(!settings.contains(root.path().toUtf8())); QVERIFY(!settings.contains("large-logical.h5"));
    // After admission the ABI arrays are application-owned and independent of
    // every source/manifest/config file, as required by the plugin boundary.
    QVERIFY(QFile::remove(canonicalPath)); QVERIFY(QFile::remove(manifest)); QVERIFY(QFile::remove(cold->gridPath));
    const double expectedDepths[6]{11, 12, 13, 21, 22, 23};
    for (uint64_t row = 0; row < grid.rows; ++row) for (uint64_t column = 0; column < grid.columns; ++column) {
        const auto index = row * grid.columns + column;
        QCOMPARE(grid.depth[index], expectedDepths[(row / 2) * 3 + column / 2]);
        QCOMPARE(grid.valid[index], uint8_t{1});
    }
}

void Hdf5RasterTests::hdfSourcePinAndExpectedShaAreRequired()
{
    QTemporaryDir root;
    QVERIFY(QDir(root.path()).mkdir("parent"));
    const QString path = root.filePath("parent/stable.h5");
    QVERIFY(Raw(path, "valid"));
    const QByteArray original = Read(path);
    QString error;
    RasterSourceMetadata source;
    QVERIFY2(RasterSource::inspect(path, source, &error), qPrintable(error));
    bool attempted = false, overwritten = false;
#ifdef Q_OS_WIN
    bool parentRenamed = false;
#endif
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (attempted || progress.phase != "hdf5_raster_read" || progress.bytesCompleted == 0) return;
        attempted = true;
#ifdef Q_OS_WIN
        parentRenamed = QDir(root.path()).rename("parent", "renamed-parent");
#endif
        overwritten = Write(path, QByteArray(original.size(), 'x'));
    }};
    NormalizedRasterWindow output; output.rows = 17; output.elevations = {42};
    const bool succeeded = RasterSource::readWindow(path, source, 0, 0, 1, 1, output, &error, control);
    QVERIFY(attempted);
#ifdef Q_OS_WIN
    QVERIFY(!overwritten); QVERIFY(!parentRenamed); QVERIFY2(succeeded, qPrintable(error)); QCOMPARE(output.elevations.front(), -1.0);
#else
    QVERIFY(overwritten); QVERIFY(!succeeded); QCOMPARE(output.rows, 17); QCOMPARE(output.elevations.front(), 42.0);
    QVERIFY(Write(path, original));
#endif
    const auto modified = QFileInfo(path).lastModified();
    QVERIFY(Raw(path, "non-finite")); // Same-sized container, changed outside selected cell.
    QFile restore(path); QVERIFY(restore.open(QIODevice::ReadWrite));
    QVERIFY(restore.setFileTime(modified, QFileDevice::FileModificationTime)); restore.close();
    QCOMPARE(QFileInfo(path).size(), static_cast<qint64>(original.size()));
    QCOMPARE(QFileInfo(path).lastModified(), modified);
    QVERIFY(!RasterSource::readWindow(path, source, 0, 0, 1, 1, output, &error));
    QVERIFY2(error.contains("SHA-256"), qPrintable(error));
}

QTEST_GUILESS_MAIN(Hdf5RasterTests)
#include "Hdf5RasterTests.moc"
