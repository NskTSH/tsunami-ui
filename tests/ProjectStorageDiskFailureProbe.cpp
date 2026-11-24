// Opt-in console probe for an independently created, disposable <=256 MiB
// volume. This changes real free space; it does not alter product accounting.
#include "model/Hdf5ProjectArchive.h"
#include "model/ProjectStorage.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QStorageInfo>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <exception>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
constexpr quint64 MiB = 1024ULL * 1024ULL;
constexpr quint64 PayloadBytes = 32 * MiB;
constexpr quint64 ReserveBytes = 64 * MiB;
constexpr quint64 InjectedFreeBytes = 48 * MiB;
constexpr quint64 MaximumVolumeBytes = 256 * MiB;
constexpr qint64 ChunkBytes = 64 * 1024;
const QString VolumeMarker = QStringLiteral("nsktsh-r4-volume-identity.json");
const QString PayloadName = QStringLiteral("assets/payload.bin");
std::atomic_bool Cancelled{false};

struct Failure { QString message; };
void Require(bool condition, const QString& error) { if (!condition) throw Failure{error}; }

#ifdef Q_OS_WIN
BOOL WINAPI ConsoleControl(DWORD event)
{
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    Cancelled.store(true);
    return TRUE;
}
#endif

QString Normal(const QString& value) { return QDir::cleanPath(QDir::fromNativeSeparators(value)); }
bool Below(const QString& path, const QString& parent)
{ return Normal(path).startsWith(Normal(parent) + '/', Qt::CaseInsensitive); }

void SafePath(const QString& path)
{
    const QString normalized = Normal(path);
    Require(QDir::isAbsolutePath(path) &&
            QRegularExpression(QStringLiteral("^[A-VX-Za-vx-z]:/")).match(normalized).hasMatch(),
            QStringLiteral("An explicit local absolute path outside W: is required."));
    QString ancestor = normalized.left(3);
    const auto components = normalized.mid(3).split('/', Qt::SkipEmptyParts);
    const QRegularExpression devices(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
                                     QRegularExpression::CaseInsensitiveOption);
    for (const auto& component : components) {
        const QString lower = component.toLower();
        Require(lower != QStringLiteral("secrets") && lower != QStringLiteral("secret") &&
                lower != QStringLiteral(".env") && !lower.startsWith(QStringLiteral(".env.")) &&
                !lower.endsWith(QStringLiteral(".pfx")) && !lower.endsWith(QStringLiteral(".pem")) &&
                !lower.endsWith(QStringLiteral(".key")) && !lower.contains(':') &&
                !lower.endsWith('.') && !lower.endsWith(' ') && !devices.match(component).hasMatch(),
                QStringLiteral("Secret, device or ambiguous path components are forbidden."));
        ancestor = QDir(ancestor).filePath(component);
#ifdef Q_OS_WIN
        const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(ancestor.utf16()));
        const DWORD attributeError = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
        Require(attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0,
                QStringLiteral("Reparse points, links and junctions are forbidden."));
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            Require(attributeError == ERROR_FILE_NOT_FOUND || attributeError == ERROR_PATH_NOT_FOUND,
                    QStringLiteral("Could not inspect path ancestry."));
        }
#else
        Require(!QFileInfo(ancestor).isSymLink(), QStringLiteral("Links are forbidden."));
#endif
    }
}

QByteArray ReadSmall(const QString& path)
{
    SafePath(path);
    QFile file(path);
    Require(file.open(QIODevice::ReadOnly) && file.size() >= 0 && file.size() <= 4096,
            QStringLiteral("Cannot read bounded identity metadata."));
    const QByteArray bytes = file.read(4097);
    Require(file.atEnd() && file.error() == QFile::NoError && bytes.size() <= 4096,
            QStringLiteral("Identity metadata is oversized or unreadable."));
    return bytes;
}

void WriteNew(const QString& path, const QByteArray& bytes)
{
    SafePath(path);
    QFile file(path);
    Require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly), QStringLiteral("Output must be a new file."));
    Require(file.write(bytes) == bytes.size() && file.flush(), QStringLiteral("Could not write bounded output."));
}

QString HashBytes(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }

QString HashFile(const QString& path)
{
    SafePath(path);
    QFile file(path);
    Require(file.open(QIODevice::ReadOnly | QIODevice::Unbuffered), QStringLiteral("Cannot hash a known file."));
    const QString hash = LoadIo::HashFile(file, {}, QStringLiteral("disk_probe_verify"));
    Require(!hash.isEmpty(), QStringLiteral("Bounded file hashing failed."));
    return hash;
}

quint64 NextRandom(quint64& state)
{
    state ^= state >> 12; state ^= state << 25; state ^= state >> 27;
    return state * 2685821657736338717ULL;
}

void RandomBlock(std::array<char, static_cast<std::size_t>(ChunkBytes)>& block, quint64& state)
{
    for (std::size_t offset = 0; offset < block.size(); offset += 8) {
        const quint64 word = NextRandom(state);
        for (unsigned byte = 0; byte < 8; ++byte)
            block[offset + byte] = static_cast<char>((word >> (byte * 8)) & 255U);
    }
}

QString GeneratePayload(const QString& path)
{
    SafePath(path);
    QFile file(path);
    Require(file.open(QIODevice::WriteOnly | QIODevice::Unbuffered | QIODevice::NewOnly),
            QStringLiteral("Payload must be a new file."));
    std::array<char, static_cast<std::size_t>(ChunkBytes)> block{};
    quint64 state = 0x4e534b5453485234ULL;
    QCryptographicHash digest(QCryptographicHash::Sha256);
    for (quint64 completed = 0; completed < PayloadBytes; completed += static_cast<quint64>(ChunkBytes)) {
        Require(!Cancelled.load(), QStringLiteral("Probe cancelled during deterministic generation."));
        RandomBlock(block, state);
        Require(file.write(block.data(), ChunkBytes) == ChunkBytes, QStringLiteral("Payload generation failed."));
        digest.addData(QByteArrayView(block.data(), ChunkBytes));
    }
    Require(file.flush(), QStringLiteral("Could not flush generated payload."));
    return QString::fromLatin1(digest.result().toHex());
}

struct Environment {
    QString volumeRoot, identity, workspace, output, payload, payloadSha;
    bool workspaceOwned = false;

    void checkIdentity() const
    {
        SafePath(volumeRoot);
        const auto marker = QJsonDocument::fromJson(ReadSmall(QDir(volumeRoot).filePath(VolumeMarker)));
        Require(marker.isObject() && marker.object().size() == 1 &&
                marker.object().value(QStringLiteral("identity")).isString() &&
                marker.object().value(QStringLiteral("identity")).toString() == identity,
                QStringLiteral("Disposable volume identity does not match the supplied nonce."));
        (void)storage();
    }

    QStorageInfo storage() const
    {
        QStorageInfo volume(volumeRoot); volume.refresh();
        const QString actualRoot = Normal(volume.rootPath());
        const QString drive = volumeRoot.left(1).toUpper();
        Require(!QStringLiteral("CDEW").contains(drive) &&
                actualRoot.compare(volumeRoot.left(3), Qt::CaseInsensitive) == 0 &&
                volume.isValid() && volume.isReady() && volume.bytesAvailable() >= 0 &&
                volume.bytesTotal() > 0 && static_cast<quint64>(volume.bytesTotal()) <= MaximumVolumeBytes,
                QStringLiteral("A ready dedicated <=256 MiB volume outside C:/D:/E:/W: is required."));
        return volume;
    }

    quint64 freeBytes() const { return static_cast<quint64>(storage().bytesAvailable()); }

    void checkHostOwnership() const
    {
        Require(workspaceOwned, QStringLiteral("Host workspace ownership was not acquired."));
        SafePath(workspace);
        const auto marker = QJsonDocument::fromJson(ReadSmall(QDir(workspace).filePath(QStringLiteral("probe-owner.json"))));
        Require(marker.isObject() && marker.object().value(QStringLiteral("identity")).toString() == identity,
                QStringLiteral("Host workspace owner marker changed."));
    }
};

QStringList Tree(const QString& path, const QString& excluded = {})
{
    SafePath(path);
    QStringList listing;
    QDirIterator iterator(path, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::System |
        QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        const QString entry = iterator.next(); SafePath(entry);
        const QString relative = QDir(path).relativeFilePath(entry);
        if (relative != excluded)
            listing.append((QFileInfo(entry).isDir() ? QStringLiteral("d:") : QStringLiteral("f:")) + relative);
    }
    listing.sort();
    return listing;
}

void RemoveKnownFile(const QString& path, const QString& owner)
{
    Require(Below(path, owner), QStringLiteral("File cleanup escaped its owner.")); SafePath(path);
    Require(!QFileInfo::exists(path) || (QFileInfo(path).isFile() && QFile::remove(path)),
            QStringLiteral("Could not remove a known generated file."));
}

void RemoveKnownTree(const QString& path, const QString& owner)
{
    Require(Below(path, owner), QStringLiteral("Directory cleanup escaped its owner."));
    (void)Tree(path);
    Require(!QFileInfo::exists(path) || QDir(path).removeRecursively(),
            QStringLiteral("Could not remove a known generated directory."));
}

QJsonObject RevisionJson(const ProjectFileRevision& revision)
{
    return {{QStringLiteral("path"), revision.path}, {QStringLiteral("size"), revision.size},
            {QStringLiteral("sha256"), revision.sha256}};
}

QByteArray DocumentState(const ProjectStorageDocument& loaded)
{
    return QJsonDocument(QJsonObject{{QStringLiteral("workspace_sha256"), HashBytes(loaded.document.encode())},
        {QStringLiteral("mode"), static_cast<int>(loaded.mode)}, {QStringLiteral("migrated"), loaded.migratedLegacy},
        {QStringLiteral("asset_directory"), loaded.assetDirectory},
        {QStringLiteral("revision"), RevisionJson(loaded.revision)}}).toJson(QJsonDocument::Compact);
}

ProjectStoragePlan PayloadPlan(const Environment& environment, bool hdf5)
{
    WorkspaceDocument document;
    document.setName(QStringLiteral("R4 deterministic streamed disk fixture"));
    document.execution().bathymetryFile = PayloadName;
    QString error;
    Require(document.upsertLayer({QStringLiteral("payload"), {}, WorkspaceLayerKind::Bathymetry,
        QStringLiteral("Opaque storage payload"), PayloadName, {}}, &error), error);
    Require(document.validate(&error), error);
    ProjectStoragePlan plan;
    plan.mode = hdf5 ? ProjectStorageMode::Hdf5EmbeddedAll : ProjectStorageMode::EmbeddedAll;
    plan.workspaceBytes = document.encode(&error); Require(!plan.workspaceBytes.isEmpty(), error);
    ProjectArchiveFile entry; entry.archivePath = PayloadName; entry.sourcePath = environment.payload;
    entry.expectedSha256 = environment.payloadSha; plan.files.append(entry);
    return plan;
}

bool CodecWrite(bool hdf5, const QString& path, const ProjectStoragePlan& plan,
                QString* error, const LoadControl& control = {})
{
    return hdf5 ? Hdf5ProjectArchive::write(path, plan.workspaceBytes, ProjectStorage::modeId(plan.mode), plan.files, error, control)
                : ProjectArchive::write(path, plan.workspaceBytes, ProjectStorage::modeId(plan.mode), plan.files, error, control);
}

struct Injection {
    const Environment& environment;
    QString filler, phase;
    bool payloadItem = false, injected = false;
    QString error;
    quint64 callbacks = 0, afterCallbacks = 0, fillerBytes = 0, before = 0, after = 0;
    quint64 atCompleted = 0, atTotal = 0;
    QString atItem;
    QMap<QString, quint64> phaseCallbacks;

    void fill()
    {
        environment.checkIdentity(); SafePath(filler);
        Require(Below(filler, environment.volumeRoot), QStringLiteral("Filler escaped the marked volume directory."));
        before = environment.freeBytes();
        Require(before > ReserveBytes, QStringLiteral("Free space was already below reserve before injection."));
        QFile file(filler);
        Require(file.open(QIODevice::WriteOnly | QIODevice::Unbuffered | QIODevice::NewOnly),
                QStringLiteral("Filler must be a new file in this owned case."));
        std::array<char, static_cast<std::size_t>(ChunkBytes)> block{};
        quint64 state = 0x52344449534b4641ULL;
        quint64 available = before;
        while (available > InjectedFreeBytes) {
            Require(!Cancelled.load(), QStringLiteral("Probe cancelled while reducing actual free space."));
            const quint64 wanted = std::min(static_cast<quint64>(ChunkBytes), available - InjectedFreeBytes);
            Require(wanted <= MaximumVolumeBytes - fillerBytes,
                    QStringLiteral("Filler exceeded the absolute volume capacity bound."));
            RandomBlock(block, state);
            Require(file.write(block.data(), static_cast<qint64>(wanted)) == static_cast<qint64>(wanted) && file.flush(),
                    QStringLiteral("Filler write failed; physical ENOSPC is not accepted as the tested outcome."));
            fillerBytes += wanted;
            available = environment.freeBytes();
        }
        file.close(); after = environment.freeBytes();
        Require(after < ReserveBytes && after >= InjectedFreeBytes - MiB,
                QStringLiteral("Actual free space did not reach the controlled below-reserve range."));
        injected = true;
    }

    LoadControl control()
    {
        return {[this] { return Cancelled.load() || !error.isEmpty(); }, [this](const LoadProgress& progress) {
            ++callbacks; ++phaseCallbacks[progress.phase];
            if (injected) ++afterCallbacks;
            if (injected || !error.isEmpty() || progress.phase != phase ||
                (payloadItem && progress.item != PayloadName) || progress.bytesCompleted < static_cast<quint64>(ChunkBytes) ||
                (progress.bytesTotal != 0 && progress.bytesCompleted >= progress.bytesTotal)) return;
            atCompleted = progress.bytesCompleted; atTotal = progress.bytesTotal; atItem = progress.item;
            try { fill(); }
            catch (const Failure& failure) { error = failure.message; }
            catch (const std::exception& failure) { error = QString::fromUtf8(failure.what()); }
        }};
    }

    QJsonObject json() const
    {
        QJsonObject phases;
        for (auto position = phaseCallbacks.constBegin(); position != phaseCallbacks.constEnd(); ++position)
            phases.insert(position.key(), static_cast<qint64>(position.value()));
        return {{QStringLiteral("performed"), injected}, {QStringLiteral("phase"), phase},
            {QStringLiteral("item"), atItem}, {QStringLiteral("bytes_completed_at_injection"), static_cast<qint64>(atCompleted)},
            {QStringLiteral("bytes_total_at_injection"), static_cast<qint64>(atTotal)},
            {QStringLiteral("free_bytes_before_injection"), static_cast<qint64>(before)},
            {QStringLiteral("free_bytes_after_injection"), static_cast<qint64>(after)},
            {QStringLiteral("filler_bytes"), static_cast<qint64>(fillerBytes)},
            {QStringLiteral("callbacks"), static_cast<qint64>(callbacks)},
            {QStringLiteral("callbacks_after_injection"), static_cast<qint64>(afterCallbacks)},
            {QStringLiteral("callback_phases"), phases}, {QStringLiteral("error"), error}};
    }
};

bool ReserveError(const QString& error)
{
    const QString lower = error.toLower();
    return lower.contains(QStringLiteral("reserve")) &&
        (lower.contains(QStringLiteral("disk")) || lower.contains(QStringLiteral("space")));
}

QJsonObject RunCase(const Environment& environment, bool hdf5, const QString& operation,
                    const QString& sourceArchive)
{
    const QString name = (hdf5 ? QStringLiteral("hdf5-") : QStringLiteral("zip64-")) + operation;
    QJsonObject report{{QStringLiteral("name"), name}, {QStringLiteral("passed"), false}};
    const QString casePath = QDir(environment.volumeRoot).filePath(name);
    bool owned = false;
    try {
        environment.checkIdentity(); SafePath(casePath);
        Require(Below(casePath, environment.volumeRoot) && !QFileInfo::exists(casePath) &&
                QDir(environment.volumeRoot).mkdir(name), QStringLiteral("Case directory must be new and confined."));
        owned = true;
        WriteNew(QDir(casePath).filePath(QStringLiteral("case-owner.json")), QJsonDocument(QJsonObject{
            {QStringLiteral("identity"), environment.identity}, {QStringLiteral("case"), name}}).toJson(QJsonDocument::Compact));
        const QString destination = QDir(casePath).filePath(QStringLiteral("existing.tsunamiproj"));
        WorkspaceDocument previous; previous.setName(QStringLiteral("Existing project must survive R4 failure"));
        ProjectStoragePlan previousPlan; previousPlan.workspaceBytes = previous.encode();
        previousPlan.mode = hdf5 ? ProjectStorageMode::Hdf5EmbeddedAll : ProjectStorageMode::EmbeddedAll;
        QString error;
        Require(CodecWrite(hdf5, destination, previousPlan, &error), error);
        ProjectFileRevision oldRevision;
        Require(ProjectStorage::captureRevision(destination, oldRevision, &error), error);
        const QString oldHash = HashFile(destination);
        const auto plan = PayloadPlan(environment, hdf5);
        const QString inputDocumentHash = HashBytes(plan.workspaceBytes);
        const QString cache = QDir(casePath).filePath(QStringLiteral("cache"));
        Require(QDir(casePath).mkdir(QStringLiteral("cache")), QStringLiteral("Cannot create owned extraction cache."));
        ProjectStorageDocument loaded;
        Require(ProjectStorage::read(destination, loaded, &error, {}, cache), error);
        const QByteArray oldDocument = DocumentState(loaded);
        ProjectFileRevision written = oldRevision;
        const quint64 beforeFree = environment.freeBytes();
        Require(beforeFree > PayloadBytes + ReserveBytes,
                QStringLiteral("Case starts without payload plus 64 MiB reserve; workload was not reduced."));
        report.insert(QStringLiteral("free_bytes_before_operation"), static_cast<qint64>(beforeFree));
        report.insert(QStringLiteral("destination_before"), RevisionJson(oldRevision));
        report.insert(QStringLiteral("document_before_sha256"), HashBytes(oldDocument));
        report.insert(QStringLiteral("source_archive_sha256"), HashFile(sourceArchive));
        const QStringList beforeTree = Tree(casePath);
        Injection injection{environment, QDir(casePath).filePath(QStringLiteral("filler.bin")), {}, false, false, {}};
        if (operation == QStringLiteral("extract")) {
            injection.phase = hdf5 ? QStringLiteral("hdf5_project_asset_read") : QStringLiteral("project_archive_extract");
            injection.payloadItem = true;
        } else if (operation == QStringLiteral("guarded-publish")) injection.phase = QStringLiteral("project_save_publish");
        else {
            injection.phase = hdf5 ? QStringLiteral("hdf5_project_asset_write") : QStringLiteral("project_archive_write");
            injection.payloadItem = hdf5;
        }
        const auto control = injection.control();
        bool succeeded = false;
        if (operation == QStringLiteral("extract"))
            succeeded = ProjectStorage::read(sourceArchive, loaded, &error, control, cache);
        else if (operation == QStringLiteral("guarded-publish"))
            succeeded = ProjectStorage::write(plan, destination, &error, control, oldRevision, &written);
        else succeeded = CodecWrite(hdf5, destination, plan, &error, control);
        report.insert(QStringLiteral("product_error"), error);
        report.insert(QStringLiteral("product_succeeded"), succeeded);
        report.insert(QStringLiteral("injection"), injection.json());
        const quint64 afterFailure = environment.freeBytes();
        report.insert(QStringLiteral("free_bytes_after_failure"), static_cast<qint64>(afterFailure));
        ProjectFileRevision afterRevision;
        QString verifyError;
        Require(ProjectStorage::captureRevision(destination, afterRevision, &verifyError), verifyError);
        const bool filePreserved = HashFile(destination) == oldHash;
        const bool revisionPreserved = RevisionJson(afterRevision) == RevisionJson(oldRevision);
        const bool documentPreserved = DocumentState(loaded) == oldDocument && HashBytes(plan.workspaceBytes) == inputDocumentHash;
        const bool writtenPreserved = RevisionJson(written) == RevisionJson(oldRevision);
        Require(ProjectMountStore::waitForCleanup(10000), QStringLiteral("Failed extraction cleanup did not finish."));
        const bool stagingRemoved = Tree(casePath, QStringLiteral("filler.bin")) == beforeTree;
        report.insert(QStringLiteral("destination_after"), RevisionJson(afterRevision));
        report.insert(QStringLiteral("destination_sha256_preserved"), filePreserved);
        report.insert(QStringLiteral("revision_preserved"), revisionPreserved);
        report.insert(QStringLiteral("document_preserved"), documentPreserved);
        report.insert(QStringLiteral("written_revision_preserved"), writtenPreserved);
        report.insert(QStringLiteral("document_after_sha256"), HashBytes(DocumentState(loaded)));
        report.insert(QStringLiteral("partial_staging_removed"), stagingRemoved);
        report.insert(QStringLiteral("reserve_specific_error"), ReserveError(error));
        environment.checkIdentity();
        RemoveKnownFile(injection.filler, casePath);
        report.insert(QStringLiteral("free_bytes_after_filler_removed"), static_cast<qint64>(environment.freeBytes()));
        Require(!Cancelled.load() && injection.error.isEmpty(), injection.error.isEmpty() ? QStringLiteral("Probe cancelled.") : injection.error);
        Require(injection.injected && injection.atCompleted >= static_cast<quint64>(ChunkBytes),
                QStringLiteral("No actual bounded product write/extraction preceded the injection."));
        Require(!succeeded && ReserveError(error), QStringLiteral("Expected an explicit disk-reserve refusal; generic I/O/corruption/ENOSPC is not accepted."));
        Require(afterFailure >= 16 * MiB, QStringLiteral("The failure approached physical ENOSPC instead of preserving a safety margin."));
        Require(filePreserved && revisionPreserved && documentPreserved && writtenPreserved && stagingRemoved,
                QStringLiteral("The failed operation changed the old project/document/revision or retained partial staging."));
        report.insert(QStringLiteral("passed"), true);
    } catch (const Failure& failure) { report.insert(QStringLiteral("error"), failure.message); }
    catch (const std::exception& failure) { report.insert(QStringLiteral("error"), QString::fromUtf8(failure.what())); }
    if (owned) {
        try {
            Require(ProjectMountStore::waitForCleanup(10000), QStringLiteral("Case mount cleanup did not finish."));
            environment.checkIdentity();
            const auto marker = QJsonDocument::fromJson(ReadSmall(QDir(casePath).filePath(QStringLiteral("case-owner.json")))).object();
            Require(marker.value(QStringLiteral("identity")).toString() == environment.identity &&
                    marker.value(QStringLiteral("case")).toString() == name, QStringLiteral("Case ownership marker changed; cleanup refused."));
            RemoveKnownTree(casePath, environment.volumeRoot);
            report.insert(QStringLiteral("case_directory_removed"), true);
            report.insert(QStringLiteral("free_bytes_after_case_cleanup"), static_cast<qint64>(environment.freeBytes()));
        } catch (const Failure& failure) {
            report.insert(QStringLiteral("cleanup_error"), failure.message);
            report.insert(QStringLiteral("case_directory_removed"), false); report.insert(QStringLiteral("passed"), false);
        }
    }
    return report;
}

QJsonObject PositiveArchive(const Environment& environment, bool hdf5, const QString& path)
{
    const auto plan = PayloadPlan(environment, hdf5);
    QString error;
    Require(CodecWrite(hdf5, path, plan, &error), error);
    Require(QFileInfo(path).size() >= static_cast<qint64>(PayloadBytes * 95 / 100),
            QStringLiteral("High-entropy archive was unexpectedly small; the physical workload is not representative."));
    const QString cache = QDir(environment.workspace).filePath(hdf5 ? QStringLiteral("positive-hdf5-cache") : QStringLiteral("positive-zip64-cache"));
    Require(QDir().mkdir(cache), QStringLiteral("Positive cache must be a new directory."));
    ProjectStorageDocument loaded;
    Require(ProjectStorage::read(path, loaded, &error, {}, cache), error);
    Require(loaded.document.name() == QStringLiteral("R4 deterministic streamed disk fixture") &&
            Below(loaded.document.execution().bathymetryFile, loaded.assetDirectory) &&
            QFileInfo(loaded.document.execution().bathymetryFile).size() == static_cast<qint64>(PayloadBytes) &&
            HashFile(loaded.document.execution().bathymetryFile) == environment.payloadSha,
            QStringLiteral("The independently reopened positive archive did not preserve its streamed payload."));
    const QJsonObject result{{QStringLiteral("format"), hdf5 ? QStringLiteral("hdf5") : QStringLiteral("zip64")},
        {QStringLiteral("archive_sha256"), HashFile(path)}, {QStringLiteral("archive_size_bytes"), QFileInfo(path).size()},
        {QStringLiteral("payload_sha256"), environment.payloadSha}, {QStringLiteral("round_trip_passed"), true}};
    const QString mount = loaded.assetDirectory;
    loaded = {};
    Require(ProjectMountStore::waitForCleanup(10000) && !QFileInfo::exists(mount),
            QStringLiteral("Positive archive mount was not reclaimed after release."));
    environment.checkHostOwnership(); RemoveKnownTree(cache, environment.workspace);
    return result;
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiProjectStorageDiskFailureProbe"));
#ifdef Q_OS_WIN
    SetConsoleCtrlHandler(ConsoleControl, TRUE);
#endif
    Environment environment;
    bool outputAdmitted = false;
    QJsonObject report{{QStringLiteral("schema_version"), 1},
        {QStringLiteral("probe"), QStringLiteral("real-volume-project-disk-reserve")}, {QStringLiteral("passed"), false},
        {QStringLiteral("payload_bytes"), static_cast<qint64>(PayloadBytes)},
        {QStringLiteral("io_buffer_bytes"), ChunkBytes}, {QStringLiteral("reserve_bytes"), static_cast<qint64>(ReserveBytes)}};
    try {
#ifndef Q_OS_WIN
        throw Failure{QStringLiteral("The disposable real-volume probe requires Windows.")};
#endif
        QMap<QString, QString> arguments;
        const auto commandLine = application.arguments();
        Require(commandLine.size() == 9, QStringLiteral("Expected --volume-root PATH --identity NONCE --workspace NEWPATH --output NEWJSON."));
        const QSet<QString> allowed{QStringLiteral("--volume-root"), QStringLiteral("--identity"), QStringLiteral("--workspace"), QStringLiteral("--output")};
        for (qsizetype position = 1; position < commandLine.size(); position += 2) {
            const QString option = commandLine.at(position);
            Require(allowed.contains(option) && !arguments.contains(option) && !commandLine.at(position + 1).isEmpty(),
                    QStringLiteral("Unknown, duplicate or empty command-line option."));
            arguments.insert(option, commandLine.at(position + 1));
        }
        environment.volumeRoot = Normal(arguments.value(QStringLiteral("--volume-root")));
        environment.identity = arguments.value(QStringLiteral("--identity"));
        environment.workspace = Normal(arguments.value(QStringLiteral("--workspace")));
        environment.output = Normal(arguments.value(QStringLiteral("--output")));
        Require(QRegularExpression(QStringLiteral("^[A-Za-z0-9_-]{8,96}$")).match(environment.identity).hasMatch(),
                QStringLiteral("Identity must be a bounded alphanumeric nonce."));
        for (const auto& path : {environment.volumeRoot, environment.workspace, environment.output}) SafePath(path);
        Require(environment.volumeRoot == environment.volumeRoot.left(3) + QStringLiteral("nsktsh-r4-") + environment.identity,
                QStringLiteral("Volume root must be the dedicated drive-root nsktsh-r4-NONCE directory."));
        environment.checkIdentity();
        Require(!QFileInfo::exists(environment.workspace) && !QFileInfo::exists(environment.output) &&
                !Below(environment.workspace, environment.volumeRoot) && !Below(environment.output, environment.volumeRoot) &&
                environment.workspace.left(2).compare(environment.volumeRoot.left(2), Qt::CaseInsensitive) != 0 &&
                environment.output.left(2).compare(environment.volumeRoot.left(2), Qt::CaseInsensitive) != 0 &&
                QFileInfo(QFileInfo(environment.workspace).absolutePath()).isDir() &&
                (QFileInfo(QFileInfo(environment.output).absolutePath()).isDir() || Below(environment.output, environment.workspace)) &&
                environment.output != environment.workspace,
                QStringLiteral("Host workspace/report must be new safe paths outside the disposable volume, with an existing workspace parent."));
        Require(QFileInfo(environment.output).suffix().compare(QStringLiteral("json"), Qt::CaseInsensitive) == 0 &&
                (!Below(environment.output, environment.workspace) ||
                 (QFileInfo(environment.output).absolutePath().compare(environment.workspace, Qt::CaseInsensitive) == 0 &&
                  QFileInfo(environment.output).fileName().compare(QStringLiteral("probe-owner.json"), Qt::CaseInsensitive) != 0)),
                QStringLiteral("Report must be a new JSON file directly in the workspace or outside it, separate from fixture paths."));
        Require(QDir(QFileInfo(environment.workspace).absolutePath()).mkdir(QFileInfo(environment.workspace).fileName()),
                QStringLiteral("Could not atomically reserve a new host workspace."));
        WriteNew(QDir(environment.workspace).filePath(QStringLiteral("probe-owner.json")),
            QJsonDocument(QJsonObject{{QStringLiteral("identity"), environment.identity}}).toJson(QJsonDocument::Compact));
        environment.workspaceOwned = true;
        if (!QFileInfo(QFileInfo(environment.output).absolutePath()).isDir()) {
            Require(Below(QFileInfo(environment.output).absolutePath(), environment.workspace) &&
                    QDir().mkpath(QFileInfo(environment.output).absolutePath()), QStringLiteral("Cannot create report directory under owned workspace."));
        }
        outputAdmitted = true;
        const auto volume = environment.storage();
        report.insert(QStringLiteral("volume"), QJsonObject{{QStringLiteral("root"), environment.volumeRoot},
            {QStringLiteral("storage_root"), volume.rootPath()}, {QStringLiteral("capacity_bytes"), volume.bytesTotal()},
            {QStringLiteral("initial_free_bytes"), volume.bytesAvailable()}, {QStringLiteral("identity"), environment.identity}});
        Require(environment.freeBytes() > PayloadBytes + ReserveBytes,
                QStringLiteral("Disposable volume starts without payload plus 64 MiB reserve."));
        environment.payload = QDir(environment.workspace).filePath(QStringLiteral("deterministic-payload.bin"));
        environment.payloadSha = GeneratePayload(environment.payload);
        Require(QFileInfo(environment.payload).size() == static_cast<qint64>(PayloadBytes) &&
                HashFile(environment.payload) == environment.payloadSha, QStringLiteral("Generated payload verification failed."));
        report.insert(QStringLiteral("payload_sha256"), environment.payloadSha);
        const QString zip = QDir(environment.workspace).filePath(QStringLiteral("positive-zip64.tsunamiproj"));
        const QString hdf5 = QDir(environment.workspace).filePath(QStringLiteral("positive-hdf5.tsunamiproj"));
        report.insert(QStringLiteral("positive_controls"), QJsonArray{PositiveArchive(environment, false, zip), PositiveArchive(environment, true, hdf5)});
        QJsonArray cases;
        bool allPassed = true;
        for (const auto& operation : {QStringLiteral("save"), QStringLiteral("extract"), QStringLiteral("guarded-publish")}) {
            for (const bool isHdf5 : {false, true}) {
                const auto result = RunCase(environment, isHdf5, operation, isHdf5 ? hdf5 : zip);
                cases.append(result); report.insert(QStringLiteral("cases"), cases);
                allPassed = allPassed && result.value(QStringLiteral("passed")).toBool();
                std::fprintf(stderr, "%s: %s\n", result.value(QStringLiteral("passed")).toBool() ? "PASS" : "FAIL",
                    qPrintable(result.value(QStringLiteral("name")).toString())); std::fflush(stderr);
                if (!result.value(QStringLiteral("case_directory_removed")).toBool() || Cancelled.load()) break;
            }
            if (Cancelled.load() || (!cases.isEmpty() && !cases.last().toObject().value(QStringLiteral("case_directory_removed")).toBool())) break;
        }
        report.insert(QStringLiteral("case_count"), cases.size());
        Require(HashFile(environment.payload) == environment.payloadSha, QStringLiteral("Source payload changed during the probe."));
        Require(allPassed && cases.size() == 6, QStringLiteral("The six real disk-reserve failure cases did not all pass."));
        report.insert(QStringLiteral("passed"), true);
    } catch (const Failure& failure) { report.insert(QStringLiteral("error"), failure.message); }
    catch (const std::exception& failure) { report.insert(QStringLiteral("error"), QString::fromUtf8(failure.what())); }
    if (environment.workspaceOwned) {
        try {
            environment.checkHostOwnership();
            for (const auto& file : {QStringLiteral("deterministic-payload.bin"), QStringLiteral("positive-zip64.tsunamiproj"), QStringLiteral("positive-hdf5.tsunamiproj")})
                RemoveKnownFile(QDir(environment.workspace).filePath(file), environment.workspace);
            for (const auto& directory : {QStringLiteral("positive-hdf5-cache"), QStringLiteral("positive-zip64-cache")})
                RemoveKnownTree(QDir(environment.workspace).filePath(directory), environment.workspace);
            report.insert(QStringLiteral("host_payloads_removed"), true);
        } catch (const Failure& failure) {
            report.insert(QStringLiteral("cleanup_error"), failure.message); report.insert(QStringLiteral("passed"), false);
        }
    }
    if (!outputAdmitted) {
        std::fprintf(stderr, "FAIL: %s\n", qPrintable(report.value(QStringLiteral("error")).toString())); return 2;
    }
    try {
        WriteNew(environment.output, QJsonDocument(report).toJson(QJsonDocument::Indented));
        std::fprintf(stdout, "%s: %s\n", report.value(QStringLiteral("passed")).toBool() ? "PASS" : "FAIL", qPrintable(environment.output));
    } catch (const Failure& failure) { std::fprintf(stderr, "%s\n", qPrintable(failure.message)); return 2; }
    return report.value(QStringLiteral("passed")).toBool() ? 0 : 1;
}
