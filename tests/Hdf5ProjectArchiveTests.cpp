#include "model/Hdf5ProjectArchive.h"
#include "model/WorkspaceDocument.h"
#include "io/Hdf5Support.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {
using Hdf5Support::Id;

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

QString Hash(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }

QByteArray Workspace()
{
    WorkspaceDocument document;
    document.setName(QString::fromUtf8("HDF5 \xD0\xBF\xD1\x80\xD0\xBE\xD0\xB5\xD0\xBA\xD1\x82"));
    return document.encode();
}

ProjectArchiveFile Memory(const QString& name, const QByteArray& bytes)
{
    ProjectArchiveFile entry;
    entry.archivePath = name;
    entry.bytes = bytes;
    entry.inMemory = true;
    return entry;
}

enum class RawKind { Valid, WrongHash, RankTwo, Oversized, LargeChunk, ExternalLink,
    SoftLink, ExternalStorage, VirtualStorage, UnknownFilter, ExtraEntry, MissingManifest, NoncanonicalManifest };

bool RawBytes(hid_t file, const char* name, const QByteArray& bytes)
{
    const hsize_t dimensions[1]{static_cast<hsize_t>(bytes.size())};
    Id space(H5Screate_simple(1, dimensions, nullptr), H5Sclose);
    Id dataset(space ? H5Dcreate2(file, name, H5T_STD_U8LE, space.get(), H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1, H5Dclose);
    return dataset && (bytes.isEmpty() || H5Dwrite(dataset.get(), H5T_NATIVE_UCHAR, H5S_ALL,
        H5S_ALL, H5P_DEFAULT, bytes.constData()) >= 0);
}

bool ExternalTarget(const QString& path, const QByteArray& bytes)
{
    Id access = Hdf5Support::FileAccess();
    Id file(access ? H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()) : -1, H5Fclose);
    return file && RawBytes(file.get(), "/data", bytes) && file.close();
}

bool RawPayload(const QString& path, QByteArray& bytes)
{
    Hdf5Support::Guard guard;
    if (!guard.ready()) return false;
    Id access = Hdf5Support::FileAccess();
    Id file(access ? H5Fopen(path.toUtf8().constData(), H5F_ACC_RDONLY, access.get()) : -1, H5Fclose);
    // Deliberately bypass link/storage policy only for these controlled test
    // files. It proves their targets can supply the exact otherwise-valid abc.
    Id dataset(file ? H5Dopen2(file.get(), "/files/000001", H5P_DEFAULT) : -1, H5Dclose);
    Id space(dataset ? H5Dget_space(dataset.get()) : -1, H5Sclose);
    hsize_t dimensions[1]{};
    if (!dataset || !space || H5Sget_simple_extent_ndims(space.get()) != 1 ||
        H5Sget_simple_extent_dims(space.get(), dimensions, nullptr) != 1 || dimensions[0] != 3) return false;
    bytes.resize(3);
    return H5Dread(dataset.get(), H5T_NATIVE_UCHAR, H5S_ALL, H5S_ALL, H5P_DEFAULT, bytes.data()) >= 0;
}

// This direct C-API fixture intentionally bypasses the product writer. A
// positive baseline must pass before these mutations test reader rejection.
bool RawFixture(const QString& path, RawKind kind = RawKind::Valid,
                const QString& payloadName = QStringLiteral("data/raw.bin"))
{
    Hdf5Support::Guard guard;
    if (!guard.ready()) return false;
    Id access = Hdf5Support::FileAccess();
    Id file(access ? H5Fcreate(path.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()) : -1, H5Fclose);
    Id files(file ? H5Gcreate2(file.get(), "/files", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1, H5Gclose);
    const QByteArray workspace = Workspace();
    const QByteArray payload("abc");
    if (!file || !files || !RawBytes(file.get(), "/files/000000", workspace)) return false;
    quint64 declaredSize = static_cast<quint64>(payload.size());
    const QString externalHdf5 = QFileInfo(path).absoluteDir().filePath("external-target.h5");
    const QString externalBinary = QFileInfo(path).absoluteDir().filePath("external-target.bin");
    if (kind == RawKind::ExternalLink) {
        if (!ExternalTarget(externalHdf5, payload) ||
            H5Lcreate_external(externalHdf5.toUtf8().constData(), "/data", file.get(), "/files/000001", H5P_DEFAULT, H5P_DEFAULT) < 0) return false;
    } else if (kind == RawKind::SoftLink) {
        if (!RawBytes(file.get(), "/files/000002", payload) ||
            H5Lcreate_soft("/files/000002", file.get(), "/files/000001", H5P_DEFAULT, H5P_DEFAULT) < 0) return false;
    } else if (kind == RawKind::RankTwo || kind == RawKind::Oversized || kind == RawKind::LargeChunk ||
               kind == RawKind::ExternalStorage || kind == RawKind::VirtualStorage || kind == RawKind::UnknownFilter) {
        if (kind == RawKind::Oversized) declaredSize = ProjectArchive::MaximumFileBytes + 1;
        if (kind == RawKind::LargeChunk) declaredSize = 1024 * 1024;
        const hsize_t dimensions[2]{kind == RawKind::RankTwo ? 1 : declaredSize,
            static_cast<hsize_t>(payload.size())};
        const int rank = kind == RawKind::RankTwo ? 2 : 1;
        Id space(H5Screate_simple(rank, dimensions, nullptr), H5Sclose);
        Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
        if (!space || !properties) return false;
        if (kind == RawKind::Oversized || kind == RawKind::LargeChunk || kind == RawKind::UnknownFilter) {
            const hsize_t chunk[1]{kind == RawKind::LargeChunk ? declaredSize : kind == RawKind::UnknownFilter ? declaredSize : 65536};
            if (H5Pset_chunk(properties.get(), 1, chunk) < 0 ||
                H5Pset_alloc_time(properties.get(), H5D_ALLOC_TIME_INCR) < 0 ||
                H5Pset_fill_time(properties.get(), H5D_FILL_TIME_NEVER) < 0) return false;
            if (kind == RawKind::UnknownFilter && H5Pset_filter(properties.get(), static_cast<H5Z_filter_t>(32001),
                    H5Z_FLAG_OPTIONAL, 0, nullptr) < 0) return false;
        } else if (kind == RawKind::ExternalStorage) {
            if (!Write(externalBinary, payload) ||
                H5Pset_external(properties.get(), externalBinary.toUtf8().constData(), 0, H5F_UNLIMITED) < 0) return false;
        } else if (kind == RawKind::VirtualStorage) {
            Id sourceSpace(H5Screate_simple(1, dimensions, nullptr), H5Sclose);
            if (!sourceSpace || !ExternalTarget(externalHdf5, payload) ||
                H5Pset_virtual(properties.get(), space.get(), externalHdf5.toUtf8().constData(), "/data", sourceSpace.get()) < 0) return false;
        }
        Id dataset(H5Dcreate2(file.get(), "/files/000001", H5T_STD_U8LE, space.get(), H5P_DEFAULT,
            properties.get(), H5P_DEFAULT), H5Dclose);
        if (!dataset) return false;
    } else if (!RawBytes(file.get(), "/files/000001", payload)) return false;
    if (kind == RawKind::ExtraEntry && !RawBytes(file.get(), "/files/000002", "unlisted")) return false;
    if (kind != RawKind::MissingManifest) {
        QJsonArray records{
            QJsonObject{{"path", "workspace.json"}, {"size_bytes", workspace.size()},
                {"sha256", Hash(workspace)}, {"dataset", "/files/000000"}},
            QJsonObject{{"path", payloadName}, {"size_bytes", static_cast<qint64>(declaredSize)},
                {"sha256", kind == RawKind::WrongHash ? QString(64, '0') : Hash(payload)}, {"dataset", "/files/000001"}}
        };
        if (kind == RawKind::SoftLink) records.append(QJsonObject{{"path", "data/link-target.bin"},
            {"size_bytes", payload.size()}, {"sha256", Hash(payload)}, {"dataset", "/files/000002"}});
        const QByteArray manifest = QJsonDocument(QJsonObject{{"format", "nsktsh-project-hdf5"},
            {"schema_version", 1}, {"storage_mode", "embedded_all"}, {"files", records}})
            .toJson(kind == RawKind::NoncanonicalManifest ? QJsonDocument::Indented : QJsonDocument::Compact);
        if (!RawBytes(file.get(), "/manifest", manifest)) return false;
    }
    return files.close() && file.close();
}
} // namespace

class Hdf5ProjectArchiveTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void unicodeCompressedRoundTripAndLeasedMount();
    void independentlyWrittenBaselineLoads();
    void readerRejectsInvalidStorage_data();
    void readerRejectsInvalidStorage();
    void writerRejectsUnsafeNames_data();
    void writerRejectsUnsafeNames();
    void readerRejectsUnsafeNames();
    void writerRejectsCollisionBindingAndDestinationAlias();
    void cancellationPreservesDestinationAndUnpublishedMount();
    void sourceChangesDuringCompressionAreAtomic();
    void growingSourceStopsAtInitialSize();
    void shortFinalChunks_data();
    void shortFinalChunks();
    void truncatedInputDoesNotReplaceOutput();
};

void Hdf5ProjectArchiveTests::unicodeCompressedRoundTripAndLeasedMount()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QByteArray payload = QByteArray("1 2 3 4\n").repeated(150000);
    const QString source = root.filePath(QString::fromUtf8("\xD1\x81\xD0\xB5\xD1\x82\xD0\xBA\xD0\xB0.asc"));
    const QString archive = root.filePath(QString::fromUtf8("\xE6\xBC\xA2-\xF0\x9F\x8C\x8A.tsunamiproj"));
    QVERIFY(Write(source, payload));
    ProjectArchiveFile entry;
    entry.archivePath = QString::fromUtf8("data/\xD1\x81\xD0\xB5\xD1\x82\xD0\xBA\xD0\xB0.asc");
    entry.sourcePath = source;
    entry.expectedSha256 = Hash(payload);
    QString error;
    QVERIFY2(Hdf5ProjectArchive::write(archive, Workspace(), "embedded_all",
        {entry, Memory("data/config.json", "{\"value\":3}"), Memory("data/empty.bin", {})}, &error), qPrintable(error));
    QVERIFY(Hdf5ProjectArchive::isArchive(archive));
    QVERIFY(QFileInfo(archive).size() < payload.size() / 10);
    QVERIFY(QFile::remove(source));
    ProjectArchiveContents contents;
    QVERIFY2(Hdf5ProjectArchive::read(archive, contents, &error, {}, root.filePath("cache")), qPrintable(error));
    QCOMPARE(contents.storageMode, QStringLiteral("embedded_all"));
    QCOMPARE(contents.workspaceBytes, Workspace());
    QCOMPARE(Read(QDir(contents.directory).filePath(entry.archivePath)), payload);
    QCOMPARE(Read(QDir(contents.directory).filePath("data/config.json")), QByteArray("{\"value\":3}"));
    QVERIFY(QFileInfo(QDir(contents.directory).filePath("data/empty.bin")).isFile());
    const QString mount = contents.directory;
    auto lease = contents.mountLease;
    QVERIFY(lease);
    contents = {};
    QVERIFY(QFileInfo(QDir(mount).filePath(entry.archivePath)).isFile());
    lease.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(mount));
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_HDF5_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QVERIFY(QDir(evidence).exists());
        const QString retained = QDir(evidence).filePath("codec-hdf5-project.tsunamiproj");
        QVERIFY(!QFileInfo::exists(retained));
        QVERIFY(QFile::copy(archive, retained));
    }
}

void Hdf5ProjectArchiveTests::independentlyWrittenBaselineLoads()
{
    QTemporaryDir root;
    const QString path = root.filePath("raw.h5");
    QVERIFY(RawFixture(path));
    ProjectArchiveContents contents;
    QString error;
    QVERIFY2(Hdf5ProjectArchive::read(path, contents, &error, {}, root.filePath("cache")), qPrintable(error));
    QCOMPARE(contents.workspaceBytes, Workspace());
    QCOMPARE(Read(QDir(contents.directory).filePath("data/raw.bin")), QByteArray("abc"));
}

void Hdf5ProjectArchiveTests::readerRejectsInvalidStorage_data()
{
    QTest::addColumn<int>("kind");
    const QList<QPair<const char*, RawKind>> cases{{"sha-mismatch", RawKind::WrongHash},
        {"rank-two", RawKind::RankTwo}, {"oversized-payload", RawKind::Oversized},
        {"oversized-chunk", RawKind::LargeChunk}, {"external-link", RawKind::ExternalLink},
        {"soft-link", RawKind::SoftLink}, {"external-storage", RawKind::ExternalStorage},
        {"virtual-storage", RawKind::VirtualStorage}, {"unknown-filter", RawKind::UnknownFilter},
        {"unlisted-entry", RawKind::ExtraEntry}, {"missing-manifest", RawKind::MissingManifest},
        {"noncanonical-manifest", RawKind::NoncanonicalManifest}};
    for (const auto& item : cases) QTest::newRow(item.first) << static_cast<int>(item.second);
}

void Hdf5ProjectArchiveTests::readerRejectsInvalidStorage()
{
    QFETCH(int, kind);
    QTemporaryDir root;
    const QString path = root.filePath("raw.h5");
    QVERIFY2(RawFixture(path, static_cast<RawKind>(kind)), "Raw C-API negative fixture was not constructed");
    const RawKind variant = static_cast<RawKind>(kind);
    if (variant == RawKind::ExternalLink || variant == RawKind::SoftLink ||
        variant == RawKind::ExternalStorage || variant == RawKind::VirtualStorage) {
        QByteArray resolved;
        QVERIFY2(RawPayload(path, resolved), "Policy fixture did not resolve its valid target through the raw C API");
        QCOMPARE(resolved, QByteArray("abc"));
    }
    const QByteArray externalHdf5 = Read(root.filePath("external-target.h5"));
    const QByteArray externalBinary = Read(root.filePath("external-target.bin"));
    ProjectArchiveContents contents;
    contents.workspaceBytes = "live workspace";
    contents.directory = "live mount";
    const QString cache = root.filePath("cache");
    QString error;
    QVERIFY(!Hdf5ProjectArchive::read(path, contents, &error, {}, cache));
    QVERIFY(!error.isEmpty());
    QCOMPARE(contents.workspaceBytes, QByteArray("live workspace"));
    QCOMPARE(contents.directory, QStringLiteral("live mount"));
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    const QDir store(QDir(cache).filePath(QStringLiteral(".nsktsh-project-mounts-v1")));
    for (const auto& name : {QStringLiteral("workspaces"), QStringLiteral("trash")})
        QVERIFY(QDir(store.filePath(name)).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
    QCOMPARE(Read(root.filePath("external-target.h5")), externalHdf5);
    QCOMPARE(Read(root.filePath("external-target.bin")), externalBinary);
}

void Hdf5ProjectArchiveTests::writerRejectsUnsafeNames_data()
{
    QTest::addColumn<QString>("name");
    for (const auto* name : {"../escape", "/absolute", "data/../escape", "C:/drive", "data\\escape",
             "data//empty", "data/end.", "data/end ", "data/CON.txt", "data/secrets/file.bin",
             "data/.env", "data/private.key", "workspace.json", "project-manifest.json"})
        QTest::newRow(name) << QString::fromLatin1(name);
}

void Hdf5ProjectArchiveTests::writerRejectsUnsafeNames()
{
    QFETCH(QString, name);
    QTemporaryDir root;
    const QString path = root.filePath("kept.h5");
    QVERIFY(Write(path, "kept"));
    QString error;
    QVERIFY(!Hdf5ProjectArchive::write(path, Workspace(), "embedded_inputs", {Memory(name, "payload")}, &error));
    QCOMPARE(Read(path), QByteArray("kept"));
}

void Hdf5ProjectArchiveTests::readerRejectsUnsafeNames()
{
    QTemporaryDir root;
    const QString path = root.filePath("unsafe.h5");
    QVERIFY(RawFixture(path, RawKind::Valid, "../escape.bin"));
    ProjectArchiveContents contents;
    QString error;
    QVERIFY(!Hdf5ProjectArchive::read(path, contents, &error, {}, root.filePath("cache")));
    QVERIFY(!QFileInfo(root.filePath("escape.bin")).exists());
}

void Hdf5ProjectArchiveTests::writerRejectsCollisionBindingAndDestinationAlias()
{
    QTemporaryDir root;
    const QString path = root.filePath("kept.h5");
    QVERIFY(Write(path, "original"));
    QString error;
    QVERIFY(!Hdf5ProjectArchive::write(path, Workspace(), "embedded_all",
        {Memory("data/A.bin", "a"), Memory("data/a.bin", "b")}, &error));
    QVERIFY(!Hdf5ProjectArchive::write(path, Workspace(), "embedded_all",
        {Memory("data/dir", "a"), Memory("data/dir/file", "b")}, &error));
    auto bound = Memory("data/bound.bin", "a");
    bound.expectedSha256 = QString(64, '0');
    QVERIFY(!Hdf5ProjectArchive::write(path, Workspace(), "embedded_all", {bound}, &error));
    ProjectArchiveFile alias;
    alias.archivePath = "data/source";
    alias.sourcePath = path;
    QVERIFY(!Hdf5ProjectArchive::write(path, Workspace(), "embedded_all", {alias}, &error));
    QCOMPARE(Read(path), QByteArray("original"));
}

void Hdf5ProjectArchiveTests::cancellationPreservesDestinationAndUnpublishedMount()
{
    QTemporaryDir root;
    const QString path = root.filePath("project.h5");
    const QByteArray payload(300000, 'x');
    QVERIFY(Write(path, "old destination"));
    bool cancelled = false;
    const LoadControl writing{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (progress.phase == "hdf5_project_asset_write" && progress.item == "data/large.bin") cancelled = true;
    }};
    QString error;
    QVERIFY(!Hdf5ProjectArchive::write(path, Workspace(), "embedded_all", {Memory("data/large.bin", payload)}, &error, writing));
    QCOMPARE(Read(path), QByteArray("old destination"));
    QVERIFY(Hdf5ProjectArchive::write(path, Workspace(), "embedded_all", {Memory("data/large.bin", payload)}, &error));
    cancelled = false;
    const LoadControl reading{[&] { return cancelled; }, [&](const LoadProgress& progress) {
        if (progress.phase == "hdf5_project_asset_read" && progress.item == "data/large.bin") cancelled = true;
    }};
    ProjectArchiveContents contents;
    contents.workspaceBytes = "live";
    const QString cache = root.filePath("cache");
    QVERIFY(!Hdf5ProjectArchive::read(path, contents, &error, reading, cache));
    QCOMPARE(contents.workspaceBytes, QByteArray("live"));
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    const QDir store(QDir(cache).filePath(QStringLiteral(".nsktsh-project-mounts-v1")));
    for (const auto& name : {QStringLiteral("workspaces"), QStringLiteral("trash")})
        QVERIFY(QDir(store.filePath(name)).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
}

void Hdf5ProjectArchiveTests::sourceChangesDuringCompressionAreAtomic()
{
    QTemporaryDir root;
    const QString source = root.filePath("source.bin");
    const QString path = root.filePath("kept.h5");
    const QByteArray bytes(300000, 'x');
    QVERIFY(Write(source, bytes));
    QVERIFY(Write(path, "kept"));
    ProjectArchiveFile entry;
    entry.archivePath = "data/source.bin";
    entry.sourcePath = source;
    entry.expectedSha256 = Hash(bytes);
    bool changed = false;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (!changed && progress.phase == "hdf5_project_asset_write" && progress.item == entry.archivePath) {
            changed = true;
            QFile mutation(source);
            if (mutation.open(QIODevice::WriteOnly)) mutation.write("changed");
        }
    }};
    QString error;
    QVERIFY(!Hdf5ProjectArchive::write(path, Workspace(), "embedded_all", {entry}, &error, control));
    QVERIFY(changed);
    QCOMPARE(Read(path), QByteArray("kept"));
}

void Hdf5ProjectArchiveTests::growingSourceStopsAtInitialSize()
{
    QTemporaryDir root;
    const QString source = root.filePath("growing.bin");
    const QString path = root.filePath("kept.h5");
    QVERIFY(Write(source, QByteArray(200000, 'x')));
    QVERIFY(Write(path, "kept"));
    ProjectArchiveFile entry;
    entry.archivePath = "data/growing.bin";
    entry.sourcePath = source;
    int callbacks = 0;
    quint64 maximumRead = 0;
    const LoadControl control{{}, [&](const LoadProgress& progress) {
        if (progress.phase != "hdf5_project_asset_hash") return;
        ++callbacks;
        maximumRead = qMax(maximumRead, progress.bytesCompleted);
        QFile growth(source);
        if (growth.open(QIODevice::WriteOnly | QIODevice::Append)) growth.write(QByteArray(8192, 'g'));
    }};
    QString error;
    QVERIFY(!Hdf5ProjectArchive::write(path, Workspace(), "embedded_all", {entry}, &error, control));
    QCOMPARE(callbacks, 4);
    QCOMPARE(maximumRead, quint64{200000});
    QCOMPARE(Read(path), QByteArray("kept"));
}

void Hdf5ProjectArchiveTests::shortFinalChunks_data()
{
    QTest::addColumn<int>("size");
    for (int size : {1, 65535, 65536, 65537, 262151}) QTest::newRow(qPrintable(QString::number(size))) << size;
}

void Hdf5ProjectArchiveTests::shortFinalChunks()
{
    QFETCH(int, size);
    QTemporaryDir root;
    QByteArray bytes(size, Qt::Uninitialized);
    for (int index = 0; index < size; ++index) bytes[index] = static_cast<char>((index * 17) % 251);
    const QString source = root.filePath("source.bin");
    const QString path = root.filePath("short.h5");
    QVERIFY(Write(source, bytes));
    ProjectArchiveFile file;
    file.archivePath = "data/file.bin";
    file.sourcePath = source;
    QString error;
    QVERIFY2(Hdf5ProjectArchive::write(path, Workspace(), "embedded_inputs", {file, Memory("data/memory.bin", bytes)}, &error), qPrintable(error));
    ProjectArchiveContents contents;
    QVERIFY2(Hdf5ProjectArchive::read(path, contents, &error, {}, root.filePath("cache")), qPrintable(error));
    QCOMPARE(Read(QDir(contents.directory).filePath("data/file.bin")), bytes);
    QCOMPARE(Read(QDir(contents.directory).filePath("data/memory.bin")), bytes);
}

void Hdf5ProjectArchiveTests::truncatedInputDoesNotReplaceOutput()
{
    QTemporaryDir root;
    const QString path = root.filePath("truncated.h5");
    QVERIFY(RawFixture(path));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.resize(file.size() / 2));
    file.close();
    ProjectArchiveContents contents;
    contents.directory = "live mount";
    QString error;
    QVERIFY(!Hdf5ProjectArchive::read(path, contents, &error, {}, root.filePath("cache")));
    QCOMPARE(contents.directory, QStringLiteral("live mount"));
}

QTEST_GUILESS_MAIN(Hdf5ProjectArchiveTests)
#include "Hdf5ProjectArchiveTests.moc"
