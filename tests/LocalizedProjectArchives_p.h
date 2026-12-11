#pragma once

#include "io/Hdf5Support.h"
#include "model/Hdf5ProjectArchive.h"
#include "model/WorkspaceDocument.h"

#include <miniz.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTranslator>
#include <QtTest>

#include <algorithm>
#include <cstring>

namespace LocalizedProjectArchives {

inline QByteArray ZipWithStoredManifest(const QByteArray& manifest, const QByteArray& workspace)
{
    mz_zip_archive zip{};
    if (!mz_zip_writer_init_heap_v2(&zip, 0, 0, MZ_ZIP_FLAG_WRITE_ZIP64))
        return {};
    const auto closeZip = qScopeGuard([&] { mz_zip_writer_end(&zip); });
    const auto writeEntry = [&zip](const char* path, QByteArray bytes) {
        const auto read = [](void* data, mz_uint64 offset, void* buffer, size_t capacity) -> size_t {
            const auto& input = *static_cast<const QByteArray*>(data);
            const auto size = static_cast<mz_uint64>(input.size());
            if (offset >= size) return 0;
            const auto count = static_cast<size_t>(std::min<mz_uint64>(capacity, size - offset));
            std::memcpy(buffer, input.constData() + static_cast<qsizetype>(offset), count);
            return count;
        };
        return mz_zip_writer_add_read_buf_callback(&zip, path, read, &bytes,
            static_cast<mz_uint64>(bytes.size()), nullptr, nullptr, 0,
            MZ_ZIP_FLAG_WRITE_HEADER_SET_SIZE, nullptr, 0, nullptr, 0);
    };
    if (!writeEntry("workspace.json", workspace) || !writeEntry("project-manifest.json", manifest))
        return {};

    void* bytes = nullptr;
    size_t size = 0;
    if (!mz_zip_writer_finalize_heap_archive(&zip, &bytes, &size))
        return {};
    const auto freeBytes = qScopeGuard([&] { mz_free(bytes); });
    return QByteArray(static_cast<const char*>(bytes), static_cast<qsizetype>(size));
}

inline bool WriteFixture(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size();
}

inline bool DamageHdf5Archives(const QString& missingManifestPath, const QString& checksumPath)
{
    const Hdf5Support::Guard guard;
    if (!guard.ready())
        return false;
    const auto access = Hdf5Support::FileAccess();
    if (!access)
        return false;

    Hdf5Support::Id missingManifest(H5Fopen(NativeFilePath(missingManifestPath).toUtf8().constData(),
        H5F_ACC_RDWR, access.get()), H5Fclose);
    if (!missingManifest ||
        H5Ldelete(missingManifest.get(), "/manifest", H5P_DEFAULT) < 0 || !missingManifest.close())
        return false;

    Hdf5Support::Id checksum(H5Fopen(NativeFilePath(checksumPath).toUtf8().constData(),
        H5F_ACC_RDWR, access.get()), H5Fclose);
    Hdf5Support::Id payload(checksum ? H5Dopen2(checksum.get(), "/files/000001", H5P_DEFAULT) : -1, H5Dclose);
    // Keep the dataset type and size valid while breaking the manifest's checksum.
    const unsigned char changedBytes[]{'d', 'e', 'f'};
    return payload && H5Dwrite(payload.get(), H5T_NATIVE_UCHAR, H5S_ALL, H5S_ALL,
        H5P_DEFAULT, changedBytes) >= 0 && payload.close() && checksum.close();
}

} // namespace LocalizedProjectArchives

inline void VerifyLocalizedProjectArchives(QTranslator& russian)
{
    using namespace LocalizedProjectArchives;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QByteArray workspace = WorkspaceDocument().encode();

    const QString versionZipPath = directory.filePath(QStringLiteral("manifest-version.tsu"));
    const QString checksumZipPath = directory.filePath(QStringLiteral("manifest-crc.tsu"));
    const QByteArray manifest = QByteArrayLiteral(
        "{\"files\":[],\"format\":\"nsktsh-project-archive\",\"schema_version\":2,\"storage_mode\":\"embedded_all\"}");
    QByteArray zip = ZipWithStoredManifest(manifest, workspace);
    QVERIFY(!zip.isEmpty());
    QVERIFY(WriteFixture(versionZipPath, zip));
    const qsizetype manifestOffset = zip.indexOf(manifest);
    QVERIFY(manifestOffset >= 0);
    // Alter the stored payload and retain the original local and central ZIP headers.
    zip[manifestOffset] = '[';
    QVERIFY(WriteFixture(checksumZipPath, zip));

    const QString validHdf5Path = directory.filePath(QStringLiteral("valid.h5"));
    const QString missingManifestPath = directory.filePath(QStringLiteral("missing-manifest.h5"));
    const QString checksumHdf5Path = directory.filePath(QStringLiteral("payload-checksum.h5"));
    ProjectArchiveFile payload;
    payload.archivePath = QStringLiteral("data/sample.bin");
    payload.bytes = QByteArrayLiteral("abc");
    payload.inMemory = true;
    QString error;
    QVERIFY2(Hdf5ProjectArchive::write(validHdf5Path, workspace, QStringLiteral("embedded_all"), {payload}, &error),
             qPrintable(error));
    QVERIFY(QFile::copy(validHdf5Path, missingManifestPath));
    QVERIFY(QFile::copy(validHdf5Path, checksumHdf5Path));
    QVERIFY(DamageHdf5Archives(missingManifestPath, checksumHdf5Path));

    const QString cache = directory.filePath(QStringLiteral("mounts"));
    const QString unmarkedCache = directory.filePath(QStringLiteral("unmarked"));
    const QString unmarkedStore = QDir(unmarkedCache).filePath(QStringLiteral(".nsktsh-project-mounts-v1"));
    QVERIFY(QDir().mkpath(unmarkedStore));
    QVERIFY(WriteFixture(QDir(unmarkedStore).filePath(QStringLiteral("existing.txt")), QByteArrayLiteral("preserve")));
    const struct {
        bool (*read)(const QString&, ProjectArchiveContents&, QString*, const LoadControl&, const QString&);
        QString path;
        QString english;
        QString russian;
    } failures[] = {
        {ProjectArchive::read, checksumZipPath,
         QStringLiteral("Project manifest CRC or decompression verification failed."),
         QStringLiteral("\u041d\u0435 \u0443\u0434\u0430\u043b\u043e\u0441\u044c "
                 "\u043f\u0440\u043e\u0432\u0435\u0440\u0438\u0442\u044c CRC \u0438\u043b\u0438 "
                 "\u0440\u0430\u0441\u043f\u0430\u043a\u043e\u0432\u0430\u0442\u044c "
                 "\u043c\u0430\u043d\u0438\u0444\u0435\u0441\u0442 "
                 "\u043f\u0440\u043e\u0435\u043a\u0442\u0430.")},
        {ProjectArchive::read, versionZipPath,
         QStringLiteral("Project manifest format, version or storage mode is unsupported."),
         QStringLiteral("\u0424\u043e\u0440\u043c\u0430\u0442, \u0432\u0435\u0440\u0441\u0438\u044f "
                 "\u0438\u043b\u0438 \u0440\u0435\u0436\u0438\u043c "
                 "\u0445\u0440\u0430\u043d\u0435\u043d\u0438\u044f \u0432 "
                 "\u043c\u0430\u043d\u0438\u0444\u0435\u0441\u0442\u0435 "
                 "\u043f\u0440\u043e\u0435\u043a\u0442\u0430 \u043d\u0435 "
                 "\u043f\u043e\u0434\u0434\u0435\u0440\u0436\u0438\u0432\u0430\u0435\u0442\u0441\u044f.")},
        {Hdf5ProjectArchive::read, missingManifestPath,
         QStringLiteral("HDF5 project root, manifest or entry count is invalid."),
         QStringLiteral("\u041d\u0435\u0434\u043e\u043f\u0443\u0441\u0442\u0438\u043c\u0430\u044f "
                 "\u043a\u043e\u0440\u043d\u0435\u0432\u0430\u044f "
                 "\u0433\u0440\u0443\u043f\u043f\u0430, "
                 "\u043c\u0430\u043d\u0438\u0444\u0435\u0441\u0442 \u0438\u043b\u0438 "
                 "\u043a\u043e\u043b\u0438\u0447\u0435\u0441\u0442\u0432\u043e "
                 "\u0437\u0430\u043f\u0438\u0441\u0435\u0439 \u043f\u0440\u043e\u0435\u043a\u0442\u0430 "
                 "HDF5.")},
        {Hdf5ProjectArchive::read, checksumHdf5Path,
         QStringLiteral("HDF5 project payload checksum, size or decoding failed: %1").arg(payload.archivePath),
         QStringLiteral("\u041d\u0435 \u0443\u0434\u0430\u043b\u043e\u0441\u044c "
                 "\u043f\u0440\u043e\u0432\u0435\u0440\u0438\u0442\u044c "
                 "\u043a\u043e\u043d\u0442\u0440\u043e\u043b\u044c\u043d\u0443\u044e "
                 "\u0441\u0443\u043c\u043c\u0443, \u0440\u0430\u0437\u043c\u0435\u0440 "
                 "\u0438\u043b\u0438 "
                 "\u0434\u0435\u043a\u043e\u0434\u0438\u0440\u043e\u0432\u0430\u0442\u044c "
                 "\u0444\u0430\u0439\u043b \u043f\u0440\u043e\u0435\u043a\u0442\u0430 HDF5: %1").arg(payload.archivePath)},
    };

    bool installed = false;
    const auto restore = qScopeGuard([&] {
        if (installed)
            QCoreApplication::removeTranslator(&russian);
    });
    for (const bool useRussian : {false, true}) {
        if (useRussian) {
            installed = QCoreApplication::installTranslator(&russian);
            QVERIFY(installed);
        }
        for (const auto& failure : failures) {
            ProjectArchiveContents output;
            output.workspaceBytes = QByteArrayLiteral("existing workspace");
            QVERIFY(!failure.read(failure.path, output, &error, {}, cache));
            QCOMPARE(error, useRussian ? failure.russian : failure.english);
            QCOMPARE(output.workspaceBytes, QByteArrayLiteral("existing workspace"));
            QVERIFY(!output.mountLease);
        }
        ProjectArchiveContents output;
        output.workspaceBytes = QByteArrayLiteral("existing workspace");
        QVERIFY(!Hdf5ProjectArchive::read(validHdf5Path, output, &error, {}, unmarkedCache));
        QCOMPARE(error, useRussian
            ? QStringLiteral("Хранилище монтирования без маркера сохранено. Выберите другую папку кэша.")
            : QStringLiteral("Unmarked mount store is preserved; choose another cache base."));
        QCOMPARE(output.workspaceBytes, QByteArrayLiteral("existing workspace"));
        QVERIFY(!output.mountLease);
    }
}
