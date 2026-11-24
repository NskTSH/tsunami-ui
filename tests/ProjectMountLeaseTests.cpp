#include "model/ProjectMountLease.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QtTest>

#include <cstring>
#include <limits>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#endif

namespace {
QString Path(const QString& root, const QString& relative) { return QDir(root).filePath(relative); }
QString Wrapper(const QString& payload) { return QFileInfo(payload).absolutePath(); }
QString Store(const QString& payload) { return QFileInfo(QFileInfo(Wrapper(payload)).absolutePath()).absolutePath(); }
QString Registry() { return Path(QStandardPaths::writableLocation(QStandardPaths::CacheLocation), "private-mount-registry-v1/stores.json"); }
QByteArray Bytes(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(64 * 1024) : QByteArray();
}
bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}
QJsonObject Object(const QString& path) { return QJsonDocument::fromJson(Bytes(path)).object(); }
bool WriteObject(const QString& path, const QJsonObject& object) { return Write(path, QJsonDocument(object).toJson(QJsonDocument::Compact)); }
QString LeaseFile(const QString& root)
{
    const QDir leases(Path(Wrapper(root), "leases"));
    const auto files = leases.entryList({"*.json"}, QDir::Files);
    return files.isEmpty() ? QString() : leases.filePath(files.front());
}
bool Begin(const QString& cache, ProjectMountLease& lease, QString* error, quint64 bytes = 128)
{
    return ProjectMountStore::beginPrivate(cache, QString(64, 'a'), 123, bytes, "hdf5", lease, error);
}
bool Verified(const QString& cache, ProjectMountLease& lease, QString* error, quint64 bytes = 128)
{
    return Begin(cache, lease, error, bytes) && Write(Path(lease->rootDirectory(), "data.txt"), "original") &&
        ProjectMountStore::publishVerified(lease, error);
}
bool WaitForFile(const QString& path, QProcess& process)
{
    QElapsedTimer timer; timer.start();
    while (timer.elapsed() < 10000 && process.state() != QProcess::NotRunning) {
        if (QFileInfo::exists(path)) return true;
        process.waitForReadyRead(10);
    }
    return QFileInfo::exists(path);
}
void StopChild(QProcess& process)
{
    if (process.state() != QProcess::NotRunning) { process.kill(); process.waitForFinished(5000); }
}
int Child(const QStringList& arguments)
{
    if (arguments.size() != 6) return 21;
    const QString mode = arguments[1], source = arguments[2], ready = arguments[3], release = arguments[4], state = arguments[5];
    ProjectMountLease lease; ProjectMountLeaseSet held; QString error, root;
    if (mode == "--mount-create" || mode == "--mount-exit") {
        if (!Begin(source, lease, &error)) return 22;
        root = lease->rootDirectory();
        if (!Write(Path(root, "data.txt"), "child data")) return 23;
        if (state == "verified" && !ProjectMountStore::publishVerified(lease, &error)) return 24;
    } else if (mode == "--mount-retain") {
        if (!ProjectMountStore::retainPaths({source}, held, &error) || held.size() != 1) return 25;
        root = held.front()->rootDirectory();
    } else return 26;
    if (!Write(ready, root.toUtf8())) return 27;
    QElapsedTimer timer; timer.start();
    while (!QFileInfo::exists(release) && timer.elapsed() < 20000) QThread::msleep(10);
    lease.reset(); held.clear();
    if (mode == "--mount-exit") return timer.elapsed() < 20000 ? 0 : 29;
    if (!ProjectMountStore::waitForCleanup(5000)) return 28;
    return timer.elapsed() < 20000 ? 0 : 29;
}

bool DirectoryLink(const QString& target, const QString& link)
{
#ifdef Q_OS_WIN
    if (!QDir().mkdir(link)) return false;
    const QString print = QDir::toNativeSeparators(QFileInfo(target).absoluteFilePath());
    const QString substitute = QStringLiteral("\\??\\") + print;
    const QByteArray substituteBytes(reinterpret_cast<const char*>(substitute.utf16()), substitute.size() * 2);
    const QByteArray printBytes(reinterpret_cast<const char*>(print.utf16()), print.size() * 2);
    const qsizetype pathBytes = substituteBytes.size() + 2 + printBytes.size() + 2;
    QByteArray buffer(16 + pathBytes, '\0');
    const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
    const WORD dataLength = static_cast<WORD>(8 + pathBytes), zero = 0;
    const WORD substituteLength = static_cast<WORD>(substituteBytes.size());
    const WORD printOffset = static_cast<WORD>(substituteBytes.size() + 2), printLength = static_cast<WORD>(printBytes.size());
    std::memcpy(buffer.data(), &tag, 4); std::memcpy(buffer.data() + 4, &dataLength, 2);
    std::memcpy(buffer.data() + 8, &zero, 2); std::memcpy(buffer.data() + 10, &substituteLength, 2);
    std::memcpy(buffer.data() + 12, &printOffset, 2); std::memcpy(buffer.data() + 14, &printLength, 2);
    std::memcpy(buffer.data() + 16, substituteBytes.constData(), static_cast<std::size_t>(substituteBytes.size()));
    std::memcpy(buffer.data() + 16 + printOffset, printBytes.constData(), static_cast<std::size_t>(printBytes.size()));
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(link.utf16()), GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) { QDir().rmdir(link); return false; }
    DWORD returned = 0;
    const bool ok = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, buffer.data(), static_cast<DWORD>(buffer.size()), nullptr, 0, &returned, nullptr) != FALSE;
    CloseHandle(handle);
    if (!ok) QDir().rmdir(link);
    return ok;
#else
    return QFile::link(target, link);
#endif
}
void RemoveDirectoryLink(const QString& link)
{
#ifdef Q_OS_WIN
    RemoveDirectoryW(reinterpret_cast<LPCWSTR>(link.utf16()));
#else
    QFile::remove(link);
#endif
}
} // namespace

class ProjectMountLeaseTests final : public QObject
{
    Q_OBJECT
private slots:
    void lastOwnerReclaimsWhileTheGuiProcessIsAlive();
    void extraTaskAndCrossProcessRetentionProtectTheWorkspace();
    void crashedPendingAndVerifiedOwnersAreReclaimed_data();
    void crashedPendingAndVerifiedOwnersAreReclaimed();
    void unknownOwnersAndLegacyDirectoriesArePreserved();
    void unsafeParentsAndCorruptMarkersArePreserved();
    void quotaAndCancellationDoNotReplaceTheCallerLease();
    void privateDirectoriesRemainIndependentAndPendingIsNotPublic();
    void nestedMarkersCannotRegisterAStore();
    void corruptRegistryFailsClosed_data();
    void corruptRegistryFailsClosed();
    void pathClassificationRejectsDeepPathsAndManagedAliases();
    void missingLeaseDirectoryDoesNotProveNoOwners();
    void shutdownPreservesLeaseWhenCleanupCannotTakeStoreLock();
    void cleanupDiagnosticsDistinguishRetainedLeaseFromBusyRegistry();
    void changedMetadataDestinationReportsUnsafePublication();
    void longUnicodeCacheReleasesItsLocksAndPayload();
};

void ProjectMountLeaseTests::lastOwnerReclaimsWhileTheGuiProcessIsAlive()
{
    QTemporaryDir directory; QString error; ProjectMountLease lease;
    QVERIFY2(Verified(directory.path(), lease, &error), qPrintable(error));
    const QString root = lease->rootDirectory();
    QString detected;
    QVERIFY(ProjectMountStore::managedRoot(Path(root, "data.txt"), detected, &error)); QCOMPARE(detected, root);
    QVERIFY(!QFileInfo::exists(Path(root, "mount.json")));
    QVERIFY(QFileInfo::exists(Path(Wrapper(root), "mount.json")));
    lease.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(root));
    detected = "keep";
    QVERIFY(!ProjectMountStore::managedRoot(root, detected, &error)); QCOMPARE(detected, QStringLiteral("keep"));
}

void ProjectMountLeaseTests::extraTaskAndCrossProcessRetentionProtectTheWorkspace()
{
    QTemporaryDir directory; QString error; ProjectMountLease lease;
    QVERIFY2(Verified(directory.path(), lease, &error), qPrintable(error));
    const QString root = lease->rootDirectory();
    auto taskLease = lease; lease.reset();
    QVERIFY(ProjectMountStore::reclaim(directory.path(), &error)); QVERIFY(QFileInfo::exists(root));
    ProjectMountLeaseSet extra;
    QVERIFY(ProjectMountStore::retainPaths({root, Path(root, "data.txt")}, extra, &error)); QCOMPARE(extra.size(), std::size_t{1});
    taskLease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(5000)); QVERIFY(QFileInfo::exists(root));
    const QString ready = directory.filePath("ready.txt"), release = directory.filePath("release.txt");
    QProcess child;
    const auto stop = qScopeGuard([&] { StopChild(child); });
    child.start(QCoreApplication::applicationFilePath(), {"--mount-retain", root, ready, release, "verified"});
    QVERIFY(child.waitForStarted(5000)); QVERIFY2(WaitForFile(ready, child), child.readAllStandardError().constData());
    extra.clear(); QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(ProjectMountStore::reclaim(directory.path(), &error)); QVERIFY(QFileInfo::exists(root));
    QVERIFY(Write(release, "release")); QVERIFY(child.waitForFinished(10000)); QCOMPARE(child.exitCode(), 0);
    QVERIFY(ProjectMountStore::reclaim(directory.path(), &error)); QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(root));
}

void ProjectMountLeaseTests::crashedPendingAndVerifiedOwnersAreReclaimed_data()
{
    QTest::addColumn<QString>("state");
    QTest::newRow("pending") << QStringLiteral("pending");
    QTest::newRow("verified") << QStringLiteral("verified");
}
void ProjectMountLeaseTests::crashedPendingAndVerifiedOwnersAreReclaimed()
{
    QFETCH(QString, state);
    QTemporaryDir directory;
    const QString ready = directory.filePath("ready.txt"), release = directory.filePath("never-release.txt");
    QProcess child; const auto stop = qScopeGuard([&] { StopChild(child); });
    child.start(QCoreApplication::applicationFilePath(), {"--mount-create", directory.path(), ready, release, state});
    QVERIFY(child.waitForStarted(5000)); QVERIFY2(WaitForFile(ready, child), child.readAllStandardError().constData());
    const QString root = QString::fromUtf8(Bytes(ready)); QVERIFY(QFileInfo::exists(root));
    QString error;
    QVERIFY(ProjectMountStore::reclaim(directory.path(), &error)); QVERIFY(QFileInfo::exists(root));
    StopChild(child); QCOMPARE(child.state(), QProcess::NotRunning);
    QVERIFY2(ProjectMountStore::reclaim(directory.path(), &error), qPrintable(error));
    QVERIFY(ProjectMountStore::waitForCleanup(5000)); QVERIFY(!QFileInfo::exists(root));
}

void ProjectMountLeaseTests::unknownOwnersAndLegacyDirectoriesArePreserved()
{
    QTemporaryDir directory; QString error; ProjectMountLease lease;
    QVERIFY(Verified(directory.path(), lease, &error)); const QString root = lease->rootDirectory();
    const QString leasePath = LeaseFile(root); auto object = Object(leasePath);
    auto owner = object.value("owner").toObject(); owner.insert("pid", QString::number(std::numeric_limits<quint64>::max()));
    object.insert("owner", owner); QVERIFY(WriteObject(leasePath, object));
    const QString legacy = directory.filePath("project-old-legacy"), unknown = Path(Store(root), "workspaces/ws-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QString unknownTrash = Path(Store(root), "trash/unknown-user-folder");
    QVERIFY(QDir().mkpath(legacy)); QVERIFY(QDir().mkpath(unknown)); QVERIFY(QDir().mkpath(unknownTrash));
    for (const auto& path : {legacy, unknown, unknownTrash}) QVERIFY(Write(Path(path, "keep.txt"), "keep"));
    lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(ProjectMountStore::reclaim(directory.path(), &error)); QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QCOMPARE(Bytes(Path(root, "data.txt")), QByteArray("original"));
    for (const auto& path : {legacy, unknown, unknownTrash}) QCOMPARE(Bytes(Path(path, "keep.txt")), QByteArray("keep"));
    ProjectMountLeaseSet held; QVERIFY(ProjectMountStore::retainPaths({legacy}, held, &error)); QVERIFY(held.empty());
}

void ProjectMountLeaseTests::unsafeParentsAndCorruptMarkersArePreserved()
{
    QTemporaryDir directory; QString error; ProjectMountLease lease;
    const QString outside = directory.filePath("outside"), link = directory.filePath("linked-cache");
    QVERIFY(QDir().mkdir(outside)); QVERIFY(Write(Path(outside, "keep.txt"), "keep"));
    QVERIFY2(DirectoryLink(outside, link), "Cannot create the bounded owned junction/symlink fixture.");
    const auto unlink = qScopeGuard([&] { RemoveDirectoryLink(link); });
    QVERIFY(!Begin(link, lease, &error)); QVERIFY(!ProjectMountStore::reclaim(link, &error));
    QCOMPARE(Bytes(Path(outside, "keep.txt")), QByteArray("keep"));
    QCOMPARE(QDir(outside).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(), qsizetype{1});
    QVERIFY(!Begin(directory.filePath("forbidden.key"), lease, &error)); QVERIFY(!QFileInfo::exists(directory.filePath("forbidden.key")));
    QVERIFY(!Begin(QStringLiteral("W:/never-created-project-mount-test"), lease, &error));
    QVERIFY(Verified(directory.path(), lease, &error)); const QString root = lease->rootDirectory();
    QVERIFY(Write(Path(Wrapper(root), "mount.json"), "invalid marker"));
    ProjectMountLeaseSet held; QVERIFY(!ProjectMountStore::retainPaths({root}, held, &error));
    lease.reset(); QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(ProjectMountStore::reclaim(directory.path(), &error)); QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QCOMPARE(Bytes(Path(root, "data.txt")), QByteArray("original"));
}

void ProjectMountLeaseTests::quotaAndCancellationDoNotReplaceTheCallerLease()
{
    QTemporaryDir directory; QString error; ProjectMountLease lease;
    const quint64 quota = ProjectMountStore::WorkspaceOverheadBytes + 128;
    QVERIFY(ProjectMountStore::setQuotaBytes(directory.path(), quota, &error));
    QVERIFY(Verified(directory.path(), lease, &error)); auto retained = lease;
    QVERIFY(!Begin(directory.path(), lease, &error)); QVERIFY(error.contains("quota")); QCOMPARE(lease, retained);
    const LoadControl cancelled{[] { return true; }, {}};
    QVERIFY(!ProjectMountStore::beginPrivate(directory.path(), QString(64, 'a'), 123, 1, "zip", lease, &error, cancelled));
    QCOMPARE(lease, retained);
    ProjectMountLease absent;
    const QString cancelledCache = directory.filePath("cancelled-cache");
    QVERIFY(!ProjectMountStore::beginPrivate(cancelledCache, QString(64, 'a'), 123, 1, "zip", absent, &error, cancelled));
    QVERIFY(!QFileInfo::exists(cancelledCache));
    QVERIFY(!ProjectMountStore::beginPrivate(directory.path(), QString(64, 'a'), 123,
        ProjectMountStore::MaximumPayloadBytes + 1, "zip", absent, &error));
    QVERIFY(!absent);
    lease.reset(); retained.reset(); QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY2(Verified(directory.path(), absent, &error), qPrintable(error));
    absent.reset(); QVERIFY(ProjectMountStore::waitForCleanup(5000));
}

void ProjectMountLeaseTests::privateDirectoriesRemainIndependentAndPendingIsNotPublic()
{
    QTemporaryDir directory; QString error; ProjectMountLease first, second;
    QVERIFY(Begin(directory.path(), first, &error)); const QString a = first->rootDirectory();
    ProjectMountLeaseSet held; QString root = "keep";
    QVERIFY(!ProjectMountStore::retainPaths({a}, held, &error)); QVERIFY(held.empty());
    QVERIFY(!ProjectMountStore::managedRoot(a, root, &error)); QCOMPARE(root, QStringLiteral("keep"));
    QVERIFY(Write(Path(a, "scenario.json"), "A")); QVERIFY(ProjectMountStore::publishVerified(first, &error));
    QVERIFY(Verified(directory.path(), second, &error)); const QString b = second->rootDirectory();
    QVERIFY(a != b); QVERIFY(first->workspaceId() != second->workspaceId());
    QVERIFY(Write(Path(a, "scenario.json"), "changed only A"));
    QVERIFY(!QFileInfo::exists(Path(b, "scenario.json"))); QCOMPARE(Bytes(Path(b, "data.txt")), QByteArray("original"));
    QVERIFY(ProjectMountStore::retainPaths({a, b}, held, &error)); QCOMPARE(held.size(), std::size_t{2});
    first.reset(); second.reset(); QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(QFileInfo::exists(a)); QVERIFY(QFileInfo::exists(b));
    held.clear(); QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(a)); QVERIFY(!QFileInfo::exists(b));
}

void ProjectMountLeaseTests::nestedMarkersCannotRegisterAStore()
{
    QTemporaryDir directory;
    QString error;
    ProjectMountLease original;
    // Put a copy of the trusted-looking tree under the real payload, with
    // enough reservation for the forged marker and payload files.
    QVERIFY2(Verified(directory.path(), original, &error, 64 * 1024), qPrintable(error));
    const QString root = original->rootDirectory();
    const QString genuineStore = Store(root);
    const QString nestedCache = Path(root, "nested");
    const QString fakeStore = Path(nestedCache, QFileInfo(genuineStore).fileName());
    const QString fakeWrapper = Path(fakeStore, "workspaces/" + original->workspaceId());
    const QString fakePayload = Path(fakeWrapper, "payload");
    QVERIFY(QDir().mkpath(fakePayload));
    const auto configuration = Object(Path(genuineStore, "store.json"));
    QVERIFY(WriteObject(Path(fakeStore, "store.json"), configuration));
    QVERIFY(WriteObject(Path(fakeWrapper, "mount.json"), Object(Path(Wrapper(root), "mount.json"))));
    QVERIFY(Write(Path(fakePayload, "data.txt"), "nested witness"));
    const QString fakeRegistry = Path(nestedCache, "private-mount-registry-v1/stores.json");
    QVERIFY(QDir().mkpath(QFileInfo(fakeRegistry).absolutePath()));
    const auto entry = QJsonObject{{"root", fakeStore}, {"store_id", configuration.value("store_id")}};
    QVERIFY(WriteObject(fakeRegistry, {{"format", "nsktsh-private-mount-registry"}, {"version", 1}, {"stores", QJsonArray{entry}}}));

    QString detected;
    QVERIFY2(ProjectMountStore::managedRoot(Path(fakePayload, "data.txt"), detected, &error), qPrintable(error));
    QCOMPARE(detected, root);
    QVERIFY(!ProjectMountStore::managedRoot(Path(genuineStore, "trash/" + QFileInfo(fakeStore).fileName() +
        "/workspaces/" + original->workspaceId() + "/payload/data.txt"), detected, &error));
    QCOMPARE(detected, root);
    QVERIFY(error.contains("administration"));
    ProjectMountLease denied;
    QVERIFY(!Begin(nestedCache, denied, &error));
    QVERIFY(!ProjectMountStore::reclaim(nestedCache, &error));
    QVERIFY(!denied);
    QCOMPARE(Bytes(Path(fakePayload, "data.txt")), QByteArray("nested witness"));

    // The trusted registry must also reject a copied marker in a different
    // caller-supplied cache directory outside any existing managed payload.
    const QString copiedCache = directory.filePath("copy"), copiedStore = Path(copiedCache, QFileInfo(genuineStore).fileName());
    QVERIFY(QDir().mkpath(copiedStore));
    QVERIFY(WriteObject(Path(copiedStore, "store.json"), configuration));
    QVERIFY(!Begin(copiedCache, denied, &error));
    QVERIFY(!ProjectMountStore::setQuotaBytes(copiedCache, 64 * 1024, &error));
    QVERIFY(!ProjectMountStore::reclaim(copiedCache, &error));
    QCOMPARE(Object(Path(copiedStore, "store.json")), configuration);
    original.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(root));
    QCOMPARE(Object(Path(copiedStore, "store.json")), configuration);
}

void ProjectMountLeaseTests::corruptRegistryFailsClosed_data()
{
    QTest::addColumn<QString>("defect");
    QTest::newRow("malformed") << QStringLiteral("malformed");
    QTest::newRow("wrong-record-type") << QStringLiteral("directory");
    QTest::newRow("missing-record") << QStringLiteral("missing");
}
void ProjectMountLeaseTests::corruptRegistryFailsClosed()
{
    QFETCH(QString, defect);
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    const QString applicationName = QCoreApplication::applicationName();
    const QString fixtureName = QStringLiteral("mount-registry-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QCoreApplication::setApplicationName(fixtureName);
    const auto restoreApplication = qScopeGuard([&] { QCoreApplication::setApplicationName(applicationName); });
    const QString registry = Registry();
    QVERIFY(registry.contains(fixtureName));
    QVERIFY(!QFileInfo::exists(registry));
    const auto cleanRegistry = qScopeGuard([&] {
        ProjectMountStore::waitForCleanup(5000);
        QFile::remove(registry);
        QDir().rmdir(registry);
        QDir().rmdir(QFileInfo(registry).absolutePath());
    });
    QTemporaryDir directory;
    QString error;
    ProjectMountLease lease;
    QVERIFY2(Verified(directory.path(), lease, &error), qPrintable(error));
    const QString root = lease->rootDirectory();
    const QByteArray trustedBytes = Bytes(registry);
    QVERIFY(!trustedBytes.isEmpty());
    if (defect == QStringLiteral("malformed")) {
        QVERIFY(Write(registry, "corrupt"));
    } else {
        QVERIFY(QFile::remove(registry));
        if (defect == QStringLiteral("directory")) QVERIFY(QDir().mkdir(registry));
    }
    QString detected = "unchanged";
    ProjectMountLeaseSet retained{lease};
    QVERIFY(!ProjectMountStore::managedRoot(Path(root, "data.txt"), detected, &error));
    QCOMPARE(detected, QStringLiteral("unchanged"));
    QVERIFY(error.contains("registry"));
    QVERIFY(!ProjectMountStore::retainPaths({root}, retained, &error));
    QCOMPARE(retained.size(), std::size_t{1});
    QCOMPARE(retained.front(), lease);
    QVERIFY(!ProjectMountStore::reclaim(directory.path(), &error));
    QCOMPARE(Bytes(Path(root, "data.txt")), QByteArray("original"));
    // An ordinary external file requires no managed registry.
    const QString external = directory.filePath("external.txt");
    QVERIFY(Write(external, "external"));
    QVERIFY(ProjectMountStore::managedRoot(external, detected, &error));
    QVERIFY(detected.isEmpty());

    if (defect == QStringLiteral("directory")) QVERIFY(QDir().rmdir(registry));
    QVERIFY(Write(registry, trustedBytes));
    lease.reset();
    retained.clear();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(root));
}

void ProjectMountLeaseTests::pathClassificationRejectsDeepPathsAndManagedAliases()
{
    QTemporaryDir directory;
    QString error;
    ProjectMountLease lease;
    QVERIFY2(Verified(directory.path(), lease, &error), qPrintable(error));
    const QString root = lease->rootDirectory();
    QString detected = "unchanged";
    QVERIFY(!ProjectMountStore::managedRoot(root + QStringLiteral("/a").repeated(1024), detected, &error));
    QCOMPARE(detected, QStringLiteral("unchanged"));
    QVERIFY(error.contains("ancestor limit"));
#ifdef Q_OS_WIN
    const QString uppercase = root.toUpper() + QStringLiteral("/DATA.TXT");
    QVERIFY2(ProjectMountStore::managedRoot(uppercase, detected, &error), qPrintable(error));
    QCOMPARE(detected, root);
#endif
    const QString alias = directory.filePath("payload-alias");
    QVERIFY2(DirectoryLink(root, alias), "Cannot create the bounded managed alias fixture.");
    {
        const auto unlink = qScopeGuard([&] { RemoveDirectoryLink(alias); });
        for (const QString& file : {QStringLiteral("data.txt"), QStringLiteral("new/subdirectory/config.json")}) {
            detected = "unchanged";
            QVERIFY(!ProjectMountStore::managedRoot(Path(alias, file), detected, &error));
            QCOMPARE(detected, QStringLiteral("unchanged"));
            QVERIFY(error.contains("alias"));
            ProjectMountLeaseSet held;
            QVERIFY(!ProjectMountStore::retainPaths({Path(alias, file)}, held, &error));
            QVERIFY(held.empty());
        }
    }
    QCOMPARE(Bytes(Path(root, "data.txt")), QByteArray("original"));
    lease.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(root));
}

void ProjectMountLeaseTests::missingLeaseDirectoryDoesNotProveNoOwners()
{
    QTemporaryDir directory;
    QString error;
    ProjectMountLease lease;
    QVERIFY2(Verified(directory.path(), lease, &error), qPrintable(error));
    const QString root = lease->rootDirectory();
    const QString leases = Path(Wrapper(root), "leases"), savedLeases = Path(Wrapper(root), "saved-leases");
    QVERIFY(QDir().rename(leases, savedLeases));
    QVERIFY2(ProjectMountStore::reclaim(directory.path(), &error), qPrintable(error));
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QCOMPARE(Bytes(Path(root, "data.txt")), QByteArray("original"));
    QVERIFY(QDir().rename(savedLeases, leases));
    lease.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(root));
}

void ProjectMountLeaseTests::shutdownPreservesLeaseWhenCleanupCannotTakeStoreLock()
{
    QTemporaryDir directory;
    const QString ready = directory.filePath("ready.txt"), release = directory.filePath("release.txt");
    QProcess child;
    const auto stop = qScopeGuard([&] { StopChild(child); });
    child.start(QCoreApplication::applicationFilePath(), {"--mount-exit", directory.path(), ready, release, "verified"});
    QVERIFY(child.waitForStarted(5000));
    QVERIFY2(WaitForFile(ready, child), child.readAllStandardError().constData());
    const QString root = QString::fromUtf8(Bytes(ready));
    QVERIFY(QFileInfo(root).isDir());
    QLockFile lock(Path(Store(root), "registry.lock"));
    QVERIFY(lock.tryLock(0));
    QVERIFY(Write(release, "release"));
    QVERIFY2(child.waitForFinished(4000), "Application shutdown did not cancel waiting cleanup.");
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), 0);
    QCOMPARE(Bytes(Path(root, "data.txt")), QByteArray("child data"));
    lock.unlock();
    QString error;
    QVERIFY2(ProjectMountStore::reclaim(directory.path(), &error), qPrintable(error));
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(root));
}

void ProjectMountLeaseTests::cleanupDiagnosticsDistinguishRetainedLeaseFromBusyRegistry()
{
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QTemporaryDir directory;
    QString error;
    ProjectMountLease lease;
    QVERIFY2(Verified(directory.path(), lease, &error), qPrintable(error));
    const QString root = lease->rootDirectory();
    auto retained = lease;
    lease.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(20));
    const auto idle = ProjectMountStore::cleanupDiagnostics();
    QCOMPARE(idle.value("active").toInt(), 0);
    QCOMPARE(idle.value("pending").toInt(), 0);
    QCOMPARE(idle.value("stage").toString(), QStringLiteral("idle"));
    QVERIFY(QFileInfo::exists(root));

    QLockFile lock(Path(Store(root), "registry.lock"));
    QVERIFY(lock.tryLock(0));
    const auto unlock = qScopeGuard([&] { lock.unlock(); });
    retained.reset();
    // The same task that would retire this workspace is deliberately blocked
    // at the real registry lock; no artificial worker callback is installed.
    QVERIFY(!ProjectMountStore::waitForCleanup(50));
    QTRY_COMPARE_WITH_TIMEOUT(ProjectMountStore::cleanupDiagnostics().value("stage").toString(),
                             QStringLiteral("release_registry_lock_wait"), 2000);
    const auto busy = ProjectMountStore::cleanupDiagnostics();
    QCOMPARE(busy.value("active").toInt(), 1);
    QCOMPARE(busy.value("operation").toString(), QStringLiteral("release"));
    QVERIFY(busy.value("task_elapsed_ms").toInteger() >= busy.value("stage_elapsed_ms").toInteger());
    QVERIFY(busy.value("waits_timed_out").toInteger() > idle.value("waits_timed_out").toInteger());
    QVERIFY(busy.value("progress_count").toInteger() > idle.value("progress_count").toInteger());
    QCOMPARE(busy.value("failed_tasks").toInteger(), idle.value("failed_tasks").toInteger());
    QVERIFY(!QJsonDocument(busy).toJson(QJsonDocument::Compact).contains(root.toUtf8()));
    lock.unlock();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    const auto drained = ProjectMountStore::cleanupDiagnostics();
    QCOMPARE(drained.value("active").toInt(), 0);
    QCOMPARE(drained.value("pending").toInt(), 0);
    QCOMPARE(drained.value("stage").toString(), QStringLiteral("idle"));
    QVERIFY(drained.value("completed_tasks").toInteger() >= idle.value("completed_tasks").toInteger() + 2);
    QCOMPARE(drained.value("failed_tasks").toInteger(), idle.value("failed_tasks").toInteger());
    QCOMPARE(drained.value("last_completed_operation").toString(), QStringLiteral("delete_trash"));
    QCOMPARE(drained.value("last_completed_stage").toString(), QStringLiteral("trash_complete"));
    QVERIFY(!QFileInfo::exists(root));
}

void ProjectMountLeaseTests::changedMetadataDestinationReportsUnsafePublication()
{
    QTemporaryDir directory;
    QString error;
    ProjectMountLease lease;
    QVERIFY2(Begin(directory.path(), lease, &error), qPrintable(error));
    const QString root = lease->rootDirectory();
    QVERIFY(Write(Path(root, "data.txt"), "original"));
    const QString marker = Path(Wrapper(root), "mount.json"), saved = Path(Wrapper(root), "saved-marker.json");
    const QString outside = directory.filePath("outside");
    QVERIFY(QDir().mkdir(outside));
    QVERIFY(Write(Path(outside, "keep.txt"), "outside witness"));
    bool attempted = false, moved = false, linked = false;
    const auto restore = qScopeGuard([&] {
        if (linked) RemoveDirectoryLink(marker);
        if (moved) QDir().rename(saved, marker);
    });
    // Inject only once publication owns its real registry lock, after the
    // marker/owner was admitted. The payload traversal cancellation check is
    // a deterministic checkpoint before the atomic metadata write.
    const LoadControl control{[&] {
        if (!attempted && QFileInfo::exists(Path(Store(root), "registry.lock"))) {
            attempted = true;
            moved = QDir().rename(marker, saved);
            if (moved) linked = DirectoryLink(outside, marker);
        }
        return false;
    }, {}};
    QVERIFY(!ProjectMountStore::publishVerified(lease, &error, control));
    QVERIFY(attempted && moved && linked);
    QVERIFY2(error.contains("reason=unsafe_path"), qPrintable(error));
    QVERIFY(error.contains("kind=workspace"));
    QVERIFY(error.contains("state=verified"));
    QVERIFY(error.contains("new_only=0"));
    QVERIFY(error.contains("metadata_limit_bytes=16384"));
    QVERIFY(!error.contains(directory.path()));
    QCOMPARE(Bytes(Path(outside, "keep.txt")), QByteArray("outside witness"));
    QCOMPARE(Bytes(Path(root, "data.txt")), QByteArray("original"));
    RemoveDirectoryLink(marker); linked = false;
    QVERIFY(QDir().rename(saved, marker)); moved = false;
    QVERIFY2(ProjectMountStore::publishVerified(lease, &error), qPrintable(error));
    lease.reset();
    QVERIFY(ProjectMountStore::waitForCleanup(5000));
    QVERIFY(!QFileInfo::exists(root));
}

void ProjectMountLeaseTests::longUnicodeCacheReleasesItsLocksAndPayload()
{
    QTemporaryDir directory;
    const QString relative = QString(60, QChar(0x6d77)) + '/' + QString(60, QChar(0x043c)) + '/' +
        QString(60, QLatin1Char('x')) + '/' + QString(60, QLatin1Char('y'));
    const QString cache = directory.filePath(relative);
    QVERIFY(cache.size() > 260);
    QString error;
    for (int cycle = 0; cycle < 2; ++cycle) {
        ProjectMountLease lease;
        QVERIFY2(Verified(cache, lease, &error), qPrintable(error));
        const QString root = lease->rootDirectory();
        ProjectMountLeaseSet reader;
        QVERIFY2(ProjectMountStore::retainPaths({Path(root, "data.txt")}, reader, &error), qPrintable(error));
        lease.reset();
        QVERIFY(ProjectMountStore::waitForCleanup(5000));
        QCOMPARE(Bytes(Path(root, "data.txt")), QByteArray("original"));
        reader.clear();
        QVERIFY(ProjectMountStore::waitForCleanup(5000));
        QVERIFY(!QFileInfo::exists(root));
        QVERIFY(!QFileInfo::exists(Path(Store(root), "registry.lock")));
    }
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const auto arguments = QCoreApplication::arguments();
    if (arguments.size() > 1 && arguments[1].startsWith("--mount-")) return Child(arguments);
    ProjectMountLeaseTests tests;
    const int result = QTest::qExec(&tests, argc, argv);
    return ProjectMountStore::waitForCleanup(5000) ? result : result ? result : 30;
}

#include "ProjectMountLeaseTests.moc"
