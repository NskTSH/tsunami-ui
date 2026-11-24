#include "io/Hdf5BoundedRead.h"
#include "io/Hdf5Support.h"

#include <zlib.h>

#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace {
using Hdf5Support::Id;

constexpr unsigned Shuffle = 1;
constexpr unsigned Deflate = 2;
constexpr unsigned Checksum = 4;

bool Pipeline(hid_t properties, unsigned filters)
{
    return ((filters & Shuffle) == 0 || H5Pset_shuffle(properties) >= 0) &&
        ((filters & Deflate) == 0 || H5Pset_deflate(properties, 4) >= 0) &&
        ((filters & Checksum) == 0 || H5Pset_fletcher32(properties) >= 0);
}

bool Write(const QString& path, int rank, hid_t fileType, hid_t nativeType,
           const hsize_t* dimensions, const hsize_t* chunks, unsigned filters,
           const void* values, H5D_layout_t layout = H5D_CONTIGUOUS)
{
    Id access = Hdf5Support::FileAccess();
    Id file(H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()), H5Fclose);
    Id space(H5Screate_simple(rank, dimensions, nullptr), H5Sclose);
    Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
    if (!file || !space || !properties ||
        (chunks ? H5Pset_chunk(properties.get(), rank, chunks) < 0 : H5Pset_layout(properties.get(), layout) < 0) ||
        !Pipeline(properties.get(), filters)) return false;
    Id dataset(H5Dcreate2(file.get(), "/values", fileType, space.get(), H5P_DEFAULT,
        properties.get(), H5P_DEFAULT), H5Dclose);
    if (!dataset || (values && H5Dwrite(dataset.get(), nativeType, H5S_ALL,
        H5S_ALL, H5P_DEFAULT, values) < 0)) return false;
    return dataset.close() && file.close();
}

Id Open(const QString& path, Id& file, bool writable = false)
{
    Id access = Hdf5Support::FileAccess();
    file = Id(H5Fopen(path.toUtf8().constData(), writable ? H5F_ACC_RDWR : H5F_ACC_RDONLY,
        access.get()), H5Fclose);
    return file ? Hdf5Support::OpenLocalDataset(file.get(), "/values") : Id();
}

QByteArray Compressed(const QByteArray& input)
{
    uLongf size = compressBound(static_cast<uLong>(input.size()));
    QByteArray bytes(static_cast<qsizetype>(size), Qt::Uninitialized);
    if (compress2(reinterpret_cast<Bytef*>(bytes.data()), &size,
        reinterpret_cast<const Bytef*>(input.constData()), static_cast<uLong>(input.size()), 4) != Z_OK) return {};
    bytes.resize(static_cast<qsizetype>(size));
    return bytes;
}

bool WriteRaw(const QString& path, const QByteArray& raw, uint32_t skipped,
              unsigned filters = Deflate, hsize_t chunk = 65536)
{
    const hsize_t shape[1]{chunk};
    if (!Write(path, 1, H5T_STD_U8LE, H5T_NATIVE_UCHAR, shape, shape, filters, nullptr)) return false;
    Id file;
    Id dataset = Open(path, file, true);
    const hsize_t offset[1]{0};
    if (!dataset || H5Dwrite_chunk(dataset.get(), H5P_DEFAULT, skipped, offset,
        static_cast<std::size_t>(raw.size()), raw.constData()) < 0) return false;
    return dataset.close() && file.close();
}

QByteArray Bytes(std::size_t size)
{
    QByteArray result(static_cast<qsizetype>(size), Qt::Uninitialized);
    for (qsizetype index = 0; index < result.size(); ++index)
        result[index] = static_cast<char>((static_cast<quint64>(index) * 37U) % 251U);
    return result;
}

bool MutateChecksum(const QString& path, bool legacy)
{
    Id file;
    Id dataset = Open(path, file, true);
    const hsize_t offset[1]{0};
    hsize_t stored = 0;
    if (!dataset || H5Dget_chunk_storage_size(dataset.get(), offset, &stored) < 0 || stored < 4 || stored > 66560) return false;
    QByteArray bytes(static_cast<qsizetype>(stored), Qt::Uninitialized);
    std::size_t size = static_cast<std::size_t>(stored);
    uint32_t skipped = 0;
    if (H5Dread_chunk2(dataset.get(), H5P_DEFAULT, offset, &skipped, bytes.data(), &size) < 0 || size != stored) return false;
    if (legacy) {
        std::swap(bytes[bytes.size() - 4], bytes[bytes.size() - 3]);
        std::swap(bytes[bytes.size() - 2], bytes[bytes.size() - 1]);
    } else bytes[bytes.size() - 1] = static_cast<char>(bytes.back() ^ 0x40);
    return H5Dwrite_chunk(dataset.get(), H5P_DEFAULT, skipped, offset, size, bytes.constData()) >= 0 &&
        dataset.close() && file.close();
}
} // namespace

class Hdf5BoundedReadTests : public QObject
{
    Q_OBJECT
private slots:
    void standardFilters_data();
    void standardFilters();
    void unfilteredLayouts_data();
    void unfilteredLayouts();
    void malformedRawChunkIsRejected_data();
    void malformedRawChunkIsRejected();
    void skippedFiltersAreHonoured();
    void checksumCorruptionIsRejectedAndLegacyChecksumWorks();
    void sparseChunksUseNativeFillValues();
    void cancellationDoesNotPublishPartialSlice();
    void dimensionsTypesAndChunkBudgetAreDefensive();
    void reversedAndUnknownFilterPipelinesAreRejected();
    void externalAndVirtualStorageAreRejected();
};

void Hdf5BoundedReadTests::standardFilters_data()
{
    QTest::addColumn<int>("type");
    QTest::addColumn<unsigned>("filters");
    for (int type = 0; type < 3; ++type)
        for (unsigned filters = 0; filters < 8; ++filters)
            QTest::newRow(qPrintable(QStringLiteral("type-%1-filters-%2").arg(type).arg(filters))) << type << filters;
}

void Hdf5BoundedReadTests::standardFilters()
{
    QFETCH(int, type);
    QFETCH(unsigned, filters);
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    const QString path = root.filePath("standard.h5");
    if (type == 0) {
        const QByteArray source = Bytes(65555);
        const hsize_t shape[1]{static_cast<hsize_t>(source.size())};
        const hsize_t chunks[1]{4095}; // Odd Fletcher payload plus final edge chunk.
        QVERIFY(Write(path, 1, H5T_STD_U8LE, H5T_NATIVE_UCHAR, shape, chunks, filters, source.constData()));
        Id file;
        Id dataset = Open(path, file);
        QVERIFY(dataset);
        for (const auto& request : std::array<std::array<hsize_t, 2>, 3>{{{4080, 8193}, {65540, 15}, {0, 65536}}}) {
            const hsize_t start[1]{request[0]};
            const hsize_t count[1]{request[1]};
            QByteArray output(static_cast<qsizetype>(count[0]), 'x');
            QVERIFY(Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, count, output.data()));
            QCOMPARE(output, source.mid(static_cast<qsizetype>(start[0]), static_cast<qsizetype>(count[0])));
        }
    } else {
        std::vector<double> source(35);
        for (std::size_t index = 0; index < source.size(); ++index)
            source[index] = static_cast<double>(index) * -3.125 + 0.75;
        const hsize_t shape[2]{5, 7};
        const hsize_t chunks[2]{2, 4};
        QVERIFY(Write(path, 2, type == 1 ? H5T_IEEE_F64LE : H5T_IEEE_F64BE,
            H5T_NATIVE_DOUBLE, shape, chunks, filters, source.data()));
        Id file;
        Id dataset = Open(path, file);
        QVERIFY(dataset);
        std::vector<double> output(source.size(), 999);
        const hsize_t all[2]{0, 0};
        QVERIFY(Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_DOUBLE, 2, all, shape, output.data()));
        QCOMPARE(output, source);
        const hsize_t start[2]{1, 2};
        const hsize_t count[2]{3, 5};
        output.assign(15, 999);
        QVERIFY(Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_DOUBLE, 2, start, count, output.data()));
        for (std::size_t row = 0; row < 3; ++row)
            for (std::size_t column = 0; column < 5; ++column)
                QCOMPARE(output[row * 5 + column], source[(row + 1) * 7 + column + 2]);
    }
}

void Hdf5BoundedReadTests::unfilteredLayouts_data()
{
    QTest::addColumn<int>("layout");
    QTest::newRow("contiguous") << static_cast<int>(H5D_CONTIGUOUS);
    QTest::newRow("compact") << static_cast<int>(H5D_COMPACT);
}

void Hdf5BoundedReadTests::unfilteredLayouts()
{
    QFETCH(int, layout);
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    const QString path = root.filePath("plain.h5");
    const hsize_t shape[2]{2, 3};
    const std::array<double, 6> source{1.25, -2.5, 3, 4, 5, 6};
    QVERIFY(Write(path, 2, H5T_IEEE_F64BE, H5T_NATIVE_DOUBLE, shape, nullptr, 0,
        source.data(), static_cast<H5D_layout_t>(layout)));
    Id file;
    Id dataset = Open(path, file);
    QVERIFY(dataset);
    const hsize_t start[2]{0, 1};
    const hsize_t count[2]{2, 2};
    std::array<double, 4> output{};
    QVERIFY(Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_DOUBLE, 2, start, count, output.data()));
    QCOMPARE(output, (std::array<double, 4>{-2.5, 3, 5, 6}));
}

void Hdf5BoundedReadTests::malformedRawChunkIsRejected_data()
{
    QTest::addColumn<QString>("variation");
    for (const auto* variation : {"expands-two-mib", "trailing-bytes", "truncated-stream",
        "invalid-stream", "decoded-too-short", "decoded-one-byte-too-long", "oversized-stored-chunk", "unknown-mask-bit"})
        QTest::newRow(variation) << QString::fromLatin1(variation);
}

void Hdf5BoundedReadTests::malformedRawChunkIsRejected()
{
    QFETCH(QString, variation);
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    const QString path = root.filePath("malformed.h5");
    QByteArray raw = Compressed(QByteArray(65536, 'A'));
    QVERIFY(!raw.isEmpty());
    unsigned filters = Deflate;
    uint32_t skipped = 0;
    if (variation == "expands-two-mib") raw = Compressed(QByteArray(2 * 1024 * 1024, 'A'));
    if (variation == "trailing-bytes") raw += "not-part-of-zlib";
    if (variation == "truncated-stream") raw.chop(2);
    if (variation == "invalid-stream") raw = "not-a-zlib-stream";
    if (variation == "decoded-too-short") raw = Compressed(QByteArray(65535, 'A'));
    if (variation == "decoded-one-byte-too-long") raw = Compressed(QByteArray(65537, 'A'));
    if (variation == "oversized-stored-chunk") { raw = QByteArray(66561, 'A'); filters = 0; }
    if (variation == "unknown-mask-bit") skipped = 0x80;
    QVERIFY(WriteRaw(path, raw, skipped, filters));
    Id file;
    Id dataset = Open(path, file);
    QVERIFY(dataset);
    const hsize_t start[1]{0};
    const hsize_t count[1]{16};
    QByteArray output(16, 'x');
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, count, output.data()));
    QCOMPARE(output, QByteArray(16, 'x'));
}

void Hdf5BoundedReadTests::skippedFiltersAreHonoured()
{
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    const QByteArray source = Bytes(65536);
    for (const auto& pipeline : std::array<std::array<unsigned, 2>, 3>{{{Deflate, 1}, {Shuffle | Deflate, 3}, {Shuffle | Deflate | Checksum, 7}}}) {
        const QString path = root.filePath(QString::number(pipeline[0]) + ".h5");
        QVERIFY(WriteRaw(path, source, pipeline[1], pipeline[0]));
        Id file;
        Id dataset = Open(path, file);
        QVERIFY(dataset);
        const hsize_t start[1]{19};
        const hsize_t count[1]{100};
        QByteArray output(100, 'x');
        QVERIFY(Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, count, output.data()));
        QCOMPARE(output, source.mid(19, 100));
    }
}

void Hdf5BoundedReadTests::checksumCorruptionIsRejectedAndLegacyChecksumWorks()
{
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    const QByteArray source = Bytes(17);
    const hsize_t shape[1]{17};
    for (bool legacy : {false, true}) {
        const QString path = root.filePath(legacy ? "legacy.h5" : "corrupt.h5");
        QVERIFY(Write(path, 1, H5T_STD_U8LE, H5T_NATIVE_UCHAR, shape, shape, Checksum, source.constData()));
        QVERIFY(MutateChecksum(path, legacy));
        Id file;
        Id dataset = Open(path, file);
        QVERIFY(dataset);
        const hsize_t start[1]{0};
        QByteArray output(17, 'x');
        QCOMPARE(Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, shape, output.data()), legacy);
        QCOMPARE(output, legacy ? source : QByteArray(17, 'x'));
    }
}

void Hdf5BoundedReadTests::sparseChunksUseNativeFillValues()
{
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    const QString path = root.filePath("sparse.h5");
    {
        Id access = Hdf5Support::FileAccess();
        Id file(H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()), H5Fclose);
        const hsize_t shape[2]{6, 6};
        const hsize_t chunks[2]{3, 3};
        Id space(H5Screate_simple(2, shape, nullptr), H5Sclose);
        Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
        const double fill = 7.5;
        QVERIFY(file && space && properties);
        QVERIFY(H5Pset_chunk(properties.get(), 2, chunks) >= 0);
        QVERIFY(H5Pset_fill_value(properties.get(), H5T_NATIVE_DOUBLE, &fill) >= 0);
        QVERIFY(Pipeline(properties.get(), Shuffle | Deflate | Checksum));
        Id dataset(H5Dcreate2(file.get(), "/values", H5T_IEEE_F64BE, space.get(), H5P_DEFAULT,
            properties.get(), H5P_DEFAULT), H5Dclose);
        QVERIFY(dataset);
        const hsize_t start[2]{0, 0};
        const hsize_t count[2]{1, 1};
        Id memory(H5Screate_simple(2, count, nullptr), H5Sclose);
        QVERIFY(H5Sselect_hyperslab(space.get(), H5S_SELECT_SET, start, nullptr, count, nullptr) >= 0);
        const double value = 42.25;
        QVERIFY(H5Dwrite(dataset.get(), H5T_NATIVE_DOUBLE, memory.get(), space.get(), H5P_DEFAULT, &value) >= 0);
    }
    Id file;
    Id dataset = Open(path, file);
    QVERIFY(dataset);
    const hsize_t start[2]{0, 0};
    const hsize_t count[2]{6, 6};
    std::array<double, 36> output{};
    QVERIFY(Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_DOUBLE, 2, start, count, output.data()));
    QCOMPARE(output[0], 42.25);
    for (std::size_t index = 1; index < output.size(); ++index) QCOMPARE(output[index], 7.5);
}

void Hdf5BoundedReadTests::cancellationDoesNotPublishPartialSlice()
{
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    const QString path = root.filePath("cancel.h5");
    const QByteArray source = Bytes(65536);
    const hsize_t shape[1]{65536};
    const hsize_t chunks[1]{1024};
    QVERIFY(Write(path, 1, H5T_STD_U8LE, H5T_NATIVE_UCHAR, shape, chunks,
        Shuffle | Deflate | Checksum, source.constData()));
    Id file;
    Id dataset = Open(path, file);
    QVERIFY(dataset);
    int checks = 0;
    const LoadControl control{[&] { return ++checks > 12; }, {}};
    QByteArray output(65536, 'x');
    const hsize_t start[1]{0};
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, shape, output.data(), control));
    QVERIFY(checks > 12 && checks < 100);
    QCOMPARE(output, QByteArray(65536, 'x'));
}

void Hdf5BoundedReadTests::dimensionsTypesAndChunkBudgetAreDefensive()
{
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    const QString path = root.filePath("bounds.h5");
    const hsize_t shape[1]{65537};
    QVERIFY(Write(path, 1, H5T_STD_U8LE, H5T_NATIVE_UCHAR, shape, shape, 0, nullptr));
    Id file;
    Id dataset = Open(path, file);
    QVERIFY(dataset);
    const hsize_t start[2]{0, 0};
    const hsize_t count[2]{1, 1};
    std::array<unsigned char, 8> output{};
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, count, output.data()));
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_DOUBLE, 1, start, count, output.data()));
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 2, start, count, output.data()));
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 0, start, count, output.data()));
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, nullptr, count, output.data()));
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, count, nullptr));
    dataset.close(); file.close();
    const hsize_t chunks[1]{4096};
    QVERIFY(Write(path, 1, H5T_STD_U8LE, H5T_NATIVE_UCHAR, shape, chunks, 0, nullptr));
    dataset = Open(path, file);
    QVERIFY(dataset);
    const hsize_t empty[1]{0};
    const hsize_t outside[1]{65537};
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, empty, output.data()));
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, outside, count, output.data()));
    QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, shape, output.data()));
}

void Hdf5BoundedReadTests::reversedAndUnknownFilterPipelinesAreRejected()
{
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    for (bool unknown : {false, true}) {
        const QString path = root.filePath(unknown ? "unknown.h5" : "reversed.h5");
        {
            Id access = Hdf5Support::FileAccess();
            Id file(H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()), H5Fclose);
            const hsize_t shape[1]{32};
            Id space(H5Screate_simple(1, shape, nullptr), H5Sclose);
            Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
            QVERIFY(file && space && properties);
            QVERIFY(H5Pset_chunk(properties.get(), 1, shape) >= 0);
            if (unknown) QVERIFY(H5Pset_filter(properties.get(), 32000, H5Z_FLAG_OPTIONAL, 0, nullptr) >= 0);
            else {
                QVERIFY(H5Pset_fletcher32(properties.get()) >= 0);
                QVERIFY(H5Pset_deflate(properties.get(), 4) >= 0);
            }
            Id dataset(H5Dcreate2(file.get(), "/values", H5T_STD_U8LE, space.get(), H5P_DEFAULT,
                properties.get(), H5P_DEFAULT), H5Dclose);
            QVERIFY(dataset);
        }
        Id file;
        Id dataset = Open(path, file);
        QVERIFY(dataset);
        const hsize_t start[1]{0};
        const hsize_t count[1]{1};
        unsigned char output = 99;
        QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, count, &output));
        QCOMPARE(output, static_cast<unsigned char>(99));
    }
}

void Hdf5BoundedReadTests::externalAndVirtualStorageAreRejected()
{
    Hdf5Support::Guard guard;
    QVERIFY(guard.ready());
    QTemporaryDir root;
    for (bool virtualStorage : {false, true}) {
        const QString path = root.filePath(virtualStorage ? "virtual.h5" : "external.h5");
        {
            Id access = Hdf5Support::FileAccess();
            Id file(H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()), H5Fclose);
            const hsize_t shape[1]{32};
            Id space(H5Screate_simple(1, shape, nullptr), H5Sclose);
            Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
            QVERIFY(file && space && properties);
            if (virtualStorage)
                QVERIFY(H5Pset_virtual(properties.get(), space.get(), "must-not-open.h5", "/values", space.get()) >= 0);
            else QVERIFY(H5Pset_external(properties.get(), "must-not-open.bin", 0, H5F_UNLIMITED) >= 0);
            Id dataset(H5Dcreate2(file.get(), "/values", H5T_STD_U8LE, space.get(), H5P_DEFAULT,
                properties.get(), H5P_DEFAULT), H5Dclose);
            QVERIFY(dataset);
        }
        Id file;
        Id dataset = Open(path, file);
        QVERIFY(dataset);
        const hsize_t start[1]{0};
        const hsize_t count[1]{1};
        unsigned char output = 99;
        QVERIFY(!Hdf5Support::ReadSlice(dataset.get(), H5T_NATIVE_UCHAR, 1, start, count, &output));
        QCOMPARE(output, static_cast<unsigned char>(99));
    }
}

QTEST_GUILESS_MAIN(Hdf5BoundedReadTests)
#include "Hdf5BoundedReadTests.moc"
