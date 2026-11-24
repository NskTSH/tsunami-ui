#include "model/ProjectArchive.h"
#include "model/WorkspaceDocument.h"

#include <miniz.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cstring>

namespace {
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString Hash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QByteArray Workspace()
{
    WorkspaceDocument workspace;
    workspace.setName(QString::fromUtf8("Portable \xD0\xBF\xD1\x80\xD0\xBE\xD0\xB5\xD0\xBA\xD1\x82"));
    return workspace.encode();
}

ProjectArchiveFile Memory(const QString& path, const QByteArray& bytes)
{
    ProjectArchiveFile result;
    result.archivePath = path;
    result.bytes = bytes;
    result.inMemory = true;
    return result;
}

struct RawEntry { QString name; QByteArray bytes; quint64 claimedSize = 0; bool forgeSize = false; };

size_t RawRead(void* opaque, mz_uint64 offset, void* buffer, size_t capacity)
{
    const auto& bytes = *static_cast<const QByteArray*>(opaque);
    if (offset > static_cast<quint64>(bytes.size())) return 0;
    const auto length = static_cast<size_t>(std::min<quint64>(capacity,
        static_cast<quint64>(bytes.size()) - offset));
    std::memcpy(buffer, bytes.constData() + static_cast<qsizetype>(offset), length);
    return length;
}

bool RawAdd(mz_zip_archive& zip, const char* name, const QByteArray& bytes)
{
    return mz_zip_writer_add_read_buf_callback(&zip, name, RawRead,
        const_cast<QByteArray*>(&bytes), static_cast<quint64>(bytes.size()), nullptr, nullptr, 0,
        MZ_ZIP_FLAG_WRITE_HEADER_SET_SIZE, nullptr, 0, nullptr, 0) != 0;
}

// Direct standard ZIP writer deliberately bypasses the product's admission so
// negative tests reach reader defenses against independently constructed files.
QByteArray RawZip(const QList<RawEntry>& assets, bool wrongHash = false,
                  bool aliasNulName = false, bool forceZip64 = false)
{
    mz_zip_archive zip{};
    if (!mz_zip_writer_init_heap_v2(&zip, 0, 0, forceZip64 ? MZ_ZIP_FLAG_WRITE_ZIP64 : 0)) return {};
    QList<RawEntry> entries{{QStringLiteral("workspace.json"), Workspace()}};
    entries += assets;
    QJsonArray records;
    bool okay = true;
    for (const auto& entry : entries) {
        const QByteArray name = entry.name.toUtf8();
        const mz_uint64 size = entry.forgeSize ? entry.claimedSize : static_cast<quint64>(entry.bytes.size());
        if (entry.forgeSize) {
            okay = mz_zip_writer_add_mem_ex(&zip, name.constData(), entry.bytes.constData(),
                static_cast<size_t>(entry.bytes.size()), nullptr, 0, MZ_ZIP_FLAG_COMPRESSED_DATA,
                size, 0) != 0;
        } else {
            okay = RawAdd(zip, name.constData(), entry.bytes);
        }
        if (!okay) break;
        const QString binding = aliasNulName && entry.name == QStringLiteral("data/fooXbar")
            ? QStringLiteral("data/foo") : entry.name;
        records.append(QJsonObject{{"path", binding}, {"size_bytes", static_cast<qint64>(size)},
            {"sha256", wrongHash && entry.name != "workspace.json" ? QString(64, '0') : Hash(entry.bytes)}});
    }
    const QByteArray manifest = QJsonDocument(QJsonObject{{"format", "nsktsh-project-archive"},
        {"schema_version", 1}, {"storage_mode", "embedded_all"}, {"files", records}}).toJson(QJsonDocument::Compact);
    if (okay) okay = RawAdd(zip, "project-manifest.json", manifest);
    void* data = nullptr;
    size_t size = 0;
    if (okay) okay = mz_zip_writer_finalize_heap_archive(&zip, &data, &size) != 0;
    QByteArray result;
    if (okay) result = QByteArray(static_cast<const char*>(data), static_cast<qsizetype>(size));
    mz_free(data);
    mz_zip_writer_end(&zip);
    return result;
}

void Put32(QByteArray& bytes, qsizetype offset, quint32 number)
{
    for (int i = 0; i < 4; ++i) bytes[offset + i] = static_cast<char>((number >> (i * 8)) & 255U);
}

void Put16(QByteArray& bytes, qsizetype offset, quint16 number)
{
    bytes[offset] = static_cast<char>(number & 255U);
    bytes[offset + 1] = static_cast<char>((number >> 8) & 255U);
}

void Put64(QByteArray& bytes, qsizetype offset, quint64 number)
{
    for (int i = 0; i < 8; ++i) bytes[offset + i] = static_cast<char>((number >> (i * 8)) & 255U);
}
}

class ProjectArchiveTests : public QObject
{
    Q_OBJECT
private slots:
    void unicodeStreamingRoundTripAndLeasedMount();
    void writerRejectsUnsafePaths_data();
    void writerRejectsUnsafePaths();
    void writerRejectsCollisionsAndResourceLimits();
    void readerRejectsUnsafePaths_data();
    void readerRejectsUnsafePaths();
    void readerRejectsHashCrcTruncationAndOversize();
    void readerRejectsSymlinksAndUnsupportedCompression();
    void writerCancellationAndSourceChangesAreAtomic();
    void readerCancellationDoesNotPublishOrRetainStaging();
    void immutableBindingAndDestinationAliasAreRejected();
    void embeddedNulNameCannotAliasManifestPath();
    void growingSourceStopsAtPlannedHashSize();
    void sourceCallbackAcceptsShortFinalChunks_data();
    void sourceCallbackAcceptsShortFinalChunks();
    void readerAcceptsIndependentZipBaseline_data();
    void readerAcceptsIndependentZipBaseline();
};

void ProjectArchiveTests::unicodeStreamingRoundTripAndLeasedMount()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString source = root.filePath(QString::fromUtf8("\xD1\x81\xD0\xB5\xD1\x82\xD0\xBA\xD0\xB0.asc"));
    const QByteArray raster = QByteArray("1 2 3 4\n").repeated(150000);
    QVERIFY(Write(source, raster));
    ProjectArchiveFile file;
    file.archivePath = QString::fromUtf8("data/\xD1\x81\xD0\xB5\xD1\x82\xD0\xBA\xD0\xB0.asc");
    file.sourcePath = source;
    file.expectedSha256 = Hash(raster);
    const QString archive = root.filePath(QString::fromUtf8("\xE6\xBC\xA2-\xF0\x9F\x8C\x8A.tsunamiproj"));
    QString error;
    QVERIFY2(ProjectArchive::write(archive, Workspace(), "embedded_all",
        {file, Memory("data/config.json", "{\"value\":3}"), Memory("data/empty.bin", {})}, &error), qPrintable(error));
    QVERIFY(ProjectArchive::isArchive(archive));
    QVERIFY(QFileInfo(archive).size() < raster.size() / 10);
    const QByteArray zipBytes = Read(archive);
    QVERIFY(zipBytes.contains(QByteArrayLiteral("PK\x06\x06"))); // ZIP64 end record
    QVERIFY(zipBytes.contains(QByteArrayLiteral("PK\x06\x07"))); // ZIP64 locator
    const QString evidence = qEnvironmentVariable("TSUNAMI_UI_PROJECT_ARCHIVE_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QVERIFY(QDir(evidence).exists());
        const QString retained = QDir(evidence).filePath("codec-portable-project.tsunamiproj");
        if (QFileInfo::exists(retained)) QCOMPARE(Read(retained), zipBytes);
        else QVERIFY(QFile::copy(archive, retained));
    }
    QVERIFY(QFile::remove(source));
    ProjectArchiveContents contents;
    const QString cache = root.filePath("cache");
    QVERIFY2(ProjectArchive::read(archive, contents, &error, {}, cache), qPrintable(error));
    QCOMPARE(contents.workspaceBytes, Workspace());
    QCOMPARE(contents.storageMode, QStringLiteral("embedded_all"));
    QCOMPARE(Read(QDir(contents.directory).filePath(file.archivePath)), raster);
    QCOMPARE(Read(QDir(contents.directory).filePath("data/config.json")), QByteArray("{\"value\":3}"));
    QVERIFY(QFileInfo(QDir(contents.directory).filePath("data/empty.bin")).isFile());
    const QString mount = contents.directory;
    auto lease = contents.mountLease;
    QVERIFY(lease);
    contents = {};
    QVERIFY(QFileInfo(mount).isDir());
    QVERIFY(QFileInfo(QDir(mount).filePath(file.archivePath)).isFile());
    lease.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(mount));
}

void ProjectArchiveTests::writerRejectsUnsafePaths_data()
{
    QTest::addColumn<QString>("path");
    for (const auto* path : {"../escape", "/absolute", "data/../escape", "C:/drive", "data\\escape",
             "data//empty", "data/end.", "data/end ", "data/CON.txt", "data/secrets/file.bin",
             "data/.env", "data/private.key", "workspace.json", "project-manifest.json"})
        QTest::newRow(path) << QString::fromLatin1(path);
}

void ProjectArchiveTests::writerRejectsUnsafePaths()
{
    QFETCH(QString, path);
    QTemporaryDir root;
    const QString archive = root.filePath("preserved.tsunamiproj");
    QVERIFY(Write(archive, "previous"));
    QString error;
    QVERIFY(!ProjectArchive::write(archive, Workspace(), "embedded_all", {Memory(path, "payload")}, &error));
    QCOMPARE(Read(archive), QByteArray("previous"));
}

void ProjectArchiveTests::writerRejectsCollisionsAndResourceLimits()
{
    QTemporaryDir root;
    const QString archive = root.filePath("preserved.tsunamiproj");
    QVERIFY(Write(archive, "previous"));
    QString error;
    for (const auto& files : {QList<ProjectArchiveFile>{Memory("data/A.bin", "a"), Memory("data/a.bin", "b")},
             QList<ProjectArchiveFile>{Memory("data/item", "a"), Memory("data/item/child", "b")},
             QList<ProjectArchiveFile>{Memory("data/item/child", "a"), Memory("data/item", "b")}}) {
        QVERIFY(!ProjectArchive::write(archive, Workspace(), "embedded_all", files, &error));
        QCOMPARE(Read(archive), QByteArray("previous"));
    }
    QList<ProjectArchiveFile> tooMany;
    tooMany.resize(ProjectArchive::MaximumFiles);
    QVERIFY(!ProjectArchive::write(archive, Workspace(), "embedded_all", tooMany, &error));
    const QByteArray oversized(WorkspaceDocument::MaximumDocumentBytes + 1, ' ');
    QVERIFY(!ProjectArchive::write(archive, oversized, "embedded_all", {}, &error));
    QCOMPARE(Read(archive), QByteArray("previous"));
}

void ProjectArchiveTests::readerRejectsUnsafePaths_data()
{
    QTest::addColumn<QString>("path");
    for (const auto* path : {"../escape", "data/../escape", "data\\escape", "data/secrets/payload",
             "data/file.pem", "data/NUL.bin", "data/end.", "workspace.json"})
        QTest::newRow(path) << QString::fromLatin1(path);
}

void ProjectArchiveTests::readerRejectsUnsafePaths()
{
    QFETCH(QString, path);
    QTemporaryDir root;
    const QByteArray bytes = RawZip({{path, "payload"}});
    QVERIFY(!bytes.isEmpty());
    const QString archive = root.filePath("unsafe.tsunamiproj");
    QVERIFY(Write(archive, bytes));
    ProjectArchiveContents output;
    output.workspaceBytes = "previous";
    output.directory = "unchanged";
    QString error;
    QVERIFY(!ProjectArchive::read(archive, output, &error, {}, root.filePath("cache")));
    QCOMPARE(output.workspaceBytes, QByteArray("previous"));
    QCOMPARE(output.directory, QStringLiteral("unchanged"));
    QVERIFY(!QFileInfo(root.filePath("escape")).exists());
}

void ProjectArchiveTests::readerRejectsHashCrcTruncationAndOversize()
{
    QTemporaryDir root;
    const QString archive = root.filePath("bad.tsunamiproj");
    const QByteArray good = RawZip({{"data/payload.bin", "ORIGINAL_PAYLOAD_ABCDEFG"}});
    QVERIFY(!good.isEmpty());
    QByteArray badCrc = good;
    const qsizetype payload = badCrc.indexOf("ORIGINAL_PAYLOAD_ABCDEFG");
    QVERIFY(payload >= 0);
    badCrc[payload] = 'X';
    QByteArray truncated = good;
    truncated.chop(20);
    QByteArray forgedCount = RawZip({{"data/payload.bin", "ORIGINAL_PAYLOAD_ABCDEFG"}}, false, false, true);
    const qsizetype zip64 = forgedCount.indexOf(QByteArrayLiteral("PK\x06\x06"));
    QVERIFY(zip64 >= 0);
    Put64(forgedCount, zip64 + 24, 10000000U);
    Put64(forgedCount, zip64 + 32, 10000000U);
    const QByteArray tooLarge = RawZip({{"data/payload.bin", QByteArray("\x03\x00", 2), ProjectArchive::MaximumFileBytes + 1, true}});
    QVERIFY(!tooLarge.isEmpty());
    const auto cases = QList<QByteArray>{RawZip({{"data/payload.bin", "payload"}}, true), badCrc,
        truncated, forgedCount, tooLarge, RawZip({{"data/A.bin", "a"}, {"data/a.bin", "b"}}),
        RawZip({{"data/item", "a"}, {"data/item/child", "b"}})};
    for (const auto& bytes : cases) {
        QVERIFY(!bytes.isEmpty());
        QVERIFY(Write(archive, bytes));
        ProjectArchiveContents output;
        output.directory = "unchanged";
        QString error;
        QVERIFY(!ProjectArchive::read(archive, output, &error, {}, root.filePath("cache")));
        QVERIFY(!error.isEmpty());
        QCOMPARE(output.directory, QStringLiteral("unchanged"));
    }
}

void ProjectArchiveTests::readerRejectsSymlinksAndUnsupportedCompression()
{
    QTemporaryDir root;
    const QByteArray good = RawZip({{"data/payload.bin", "payload"}});
    QVERIFY(!good.isEmpty());
    const qsizetype central = good.indexOf(QByteArrayLiteral("PK\x01\x02"));
    QVERIFY(central >= 0);
    QByteArray symlink = good;
    Put32(symlink, central + 38, 0120777U << 16U);
    QByteArray unsupported = good;
    unsupported[central + 10] = 99;
    unsupported[central + 11] = 0;
    for (const auto& bytes : {symlink, unsupported}) {
        const QString archive = root.filePath("unsupported.tsunamiproj");
        QVERIFY(Write(archive, bytes));
        ProjectArchiveContents output;
        QString error;
        QVERIFY(!ProjectArchive::read(archive, output, &error, {}, root.filePath("cache")));
        QVERIFY(output.directory.isEmpty());
    }
}

void ProjectArchiveTests::writerCancellationAndSourceChangesAreAtomic()
{
    QTemporaryDir root;
    const QString archive = root.filePath("preserved.tsunamiproj");
    const QString source = root.filePath("payload.bin");
    const QByteArray payload(2 * 1024 * 1024, 'A');
    QVERIFY(Write(source, payload));
    QVERIFY(Write(archive, "previous"));
    ProjectArchiveFile asset;
    asset.archivePath = "data/payload.bin";
    asset.sourcePath = source;
    bool cancelled = false;
    LoadControl control;
    control.cancelled = [&] { return cancelled; };
    control.progress = [&](const LoadProgress& progress) {
        if (progress.phase == "project_archive_pack" && progress.item == asset.archivePath) cancelled = true;
    };
    QString error;
    QVERIFY(!ProjectArchive::write(archive, Workspace(), "embedded_all", {asset}, &error, control));
    QVERIFY(cancelled);
    QVERIFY(error.contains("cancel", Qt::CaseInsensitive));
    QCOMPARE(Read(archive), QByteArray("previous"));
    bool changed = false;
    control.cancelled = {};
    control.progress = [&](const LoadProgress& progress) {
        // Mutate the already packed (closed) source while a second entry is
        // streamed. This is deterministic even on filesystems denying writes
        // to an open read handle, and must fail before atomic publication.
        if (!changed && progress.phase == "project_archive_pack" && progress.item == "data/trigger.bin") {
            changed = Write(source, QByteArray(payload.size() + 1, 'B'));
        }
    };
    QVERIFY(!ProjectArchive::write(archive, Workspace(), "embedded_all",
        {asset, Memory("data/trigger.bin", payload)}, &error, control));
    QVERIFY(changed);
    QCOMPARE(Read(archive), QByteArray("previous"));
}

void ProjectArchiveTests::readerCancellationDoesNotPublishOrRetainStaging()
{
    QTemporaryDir root;
    const QString archive = root.filePath("cancel.tsunamiproj");
    QString error;
    QVERIFY(ProjectArchive::write(archive, Workspace(), "embedded_inputs",
        {Memory("data/payload.bin", QByteArray(2 * 1024 * 1024, 'A'))}, &error));
    bool cancelled = false;
    LoadControl control;
    control.cancelled = [&] { return cancelled; };
    control.progress = [&](const LoadProgress& progress) {
        if (progress.phase == "project_archive_extract" && progress.item == "data/payload.bin") cancelled = true;
    };
    ProjectArchiveContents output;
    output.directory = "unchanged";
    const QString cache = root.filePath("cache");
    QVERIFY(!ProjectArchive::read(archive, output, &error, control, cache));
    QVERIFY(cancelled);
    QCOMPARE(output.directory, QStringLiteral("unchanged"));
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    const QDir store(QDir(cache).filePath(QStringLiteral(".nsktsh-project-mounts-v1")));
    for (const auto& name : {QStringLiteral("workspaces"), QStringLiteral("trash")})
        QVERIFY(QDir(store.filePath(name)).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
}

void ProjectArchiveTests::immutableBindingAndDestinationAliasAreRejected()
{
    QTemporaryDir root;
    const QString archive = root.filePath("preserved.tsunamiproj");
    const QString source = root.filePath("payload.bin");
    QVERIFY(Write(archive, "previous"));
    QVERIFY(Write(source, "payload"));
    ProjectArchiveFile asset;
    asset.archivePath = "data/payload.bin";
    asset.sourcePath = source;
    asset.expectedSha256 = QString(64, '0');
    QString error;
    QVERIFY(!ProjectArchive::write(archive, Workspace(), "embedded_inputs", {asset}, &error));
    QCOMPARE(Read(archive), QByteArray("previous"));
    asset.expectedSha256.clear();
    asset.sourcePath = archive;
    QVERIFY(!ProjectArchive::write(archive, Workspace(), "embedded_inputs", {asset}, &error));
    QVERIFY(error.contains("aliases"));
    QCOMPARE(Read(archive), QByteArray("previous"));
}

void ProjectArchiveTests::embeddedNulNameCannotAliasManifestPath()
{
    QTemporaryDir root;
    QByteArray bytes = RawZip({{"data/fooXbar", "payload"}}, false, true);
    QVERIFY(!bytes.isEmpty());
    const QByteArray originalName("data/fooXbar");
    const qsizetype localName = bytes.indexOf(originalName);
    const qsizetype centralName = bytes.indexOf(originalName, localName + originalName.size());
    QVERIFY(localName >= 30 && centralName > localName);
    // Keep payload offsets intact while the local name is a valid short alias
    // plus four extra bytes; the central name still declares all twelve bytes.
    bytes[localName + 8] = '\0';
    bytes[centralName + 8] = '\0';
    Put16(bytes, localName - 30 + 26, 8);
    Put16(bytes, localName - 30 + 28, 4);
    const QString archive = root.filePath("nul-alias.tsunamiproj");
    QVERIFY(Write(archive, bytes));
    ProjectArchiveContents output;
    output.directory = "unchanged";
    QString error;
    QVERIFY(!ProjectArchive::read(archive, output, &error, {}, root.filePath("cache")));
    QCOMPARE(output.directory, QStringLiteral("unchanged"));
}

void ProjectArchiveTests::growingSourceStopsAtPlannedHashSize()
{
    QTemporaryDir root;
    const QString source = root.filePath("growing.bin");
    const QString archive = root.filePath("preserved.tsunamiproj");
    const QByteArray original(128 * 1024, 'A');
    QVERIFY(Write(source, original));
    QVERIFY(Write(archive, "previous"));
    ProjectArchiveFile asset;
    asset.archivePath = "data/growing.bin";
    asset.sourcePath = source;
    bool grew = false;
    quint64 maximumRead = 0;
    LoadControl control;
    control.progress = [&](const LoadProgress& progress) {
        if (progress.phase != "project_archive_hash" || progress.item != source) return;
        maximumRead = qMax(maximumRead, progress.bytesCompleted);
        if (!grew) {
            QFile append(source);
            if (append.open(QIODevice::WriteOnly | QIODevice::Append))
                grew = append.write(QByteArray(64 * 1024, 'B')) == 64 * 1024;
        }
    };
    QString error;
    QVERIFY(!ProjectArchive::write(archive, Workspace(), "embedded_inputs", {asset}, &error, control));
    QVERIFY(grew);
    QVERIFY(maximumRead > 0 && maximumRead <= static_cast<quint64>(original.size()));
    QCOMPARE(Read(archive), QByteArray("previous"));
}

void ProjectArchiveTests::sourceCallbackAcceptsShortFinalChunks_data()
{
    QTest::addColumn<int>("size");
    QTest::newRow("one-byte") << 1;
    QTest::newRow("before-64-kib") << 65535;
    QTest::newRow("exact-64-kib") << 65536;
    QTest::newRow("after-64-kib") << 65537;
    QTest::newRow("several-chunks-plus-tail") << 262151;
}

void ProjectArchiveTests::sourceCallbackAcceptsShortFinalChunks()
{
    QFETCH(int, size);
    QTemporaryDir root;
    const QString source = root.filePath("payload.bin");
    const QString archive = root.filePath("short-reads.tsunamiproj");
    QByteArray bytes(size, 'A');
    for (int i = 0; i < size; ++i) bytes[i] = static_cast<char>(i % 251);
    QVERIFY(Write(source, bytes));
    ProjectArchiveFile file;
    file.archivePath = "data/from-file.bin";
    file.sourcePath = source;
    file.expectedSha256 = Hash(bytes);
    const auto workspace = Workspace();
    QString error;
    QVERIFY2(ProjectArchive::write(archive, workspace, "embedded_inputs",
        {file, Memory("data/from-memory.bin", bytes)}, &error), qPrintable(error));
    ProjectArchiveContents contents;
    QVERIFY2(ProjectArchive::read(archive, contents, &error, {}, root.filePath("cache")), qPrintable(error));
    QCOMPARE(contents.workspaceBytes, workspace);
    QCOMPARE(Read(QDir(contents.directory).filePath("data/from-file.bin")), bytes);
    QCOMPARE(Read(QDir(contents.directory).filePath("data/from-memory.bin")), bytes);
}

void ProjectArchiveTests::readerAcceptsIndependentZipBaseline_data()
{
    QTest::addColumn<bool>("zip64");
    QTest::newRow("standard-zip32") << false;
    QTest::newRow("standard-zip64") << true;
}

void ProjectArchiveTests::readerAcceptsIndependentZipBaseline()
{
    QFETCH(bool, zip64);
    QTemporaryDir root;
    const auto bytes = RawZip({{"data/payload.bin", "baseline payload"}}, false, false, zip64);
    QVERIFY(!bytes.isEmpty());
    const QString archive = root.filePath("baseline.tsunamiproj");
    QVERIFY(Write(archive, bytes));
    ProjectArchiveContents contents;
    QString error;
    QVERIFY2(ProjectArchive::read(archive, contents, &error, {}, root.filePath("cache")), qPrintable(error));
    QCOMPARE(contents.workspaceBytes, Workspace());
    QCOMPARE(Read(QDir(contents.directory).filePath("data/payload.bin")), QByteArray("baseline payload"));
}

QTEST_GUILESS_MAIN(ProjectArchiveTests)
#include "ProjectArchiveTests.moc"
