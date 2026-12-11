#include "Hdf5ProjectArchive.h"
#include "WorkspaceDocument.h"
#include "io/Hdf5Support.h"
#include "io/Hdf5BoundedRead.h"

#include <QByteArrayView>
#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QTemporaryFile>

#include <cmath>
#include <exception>
#include <functional>

namespace {
using Hdf5Support::Id;
using Hdf5Support::Fail;
constexpr quint64 ChunkBytes = 64 * 1024;
constexpr quint64 ReserveBytes = 64ULL * 1024 * 1024;
constexpr quint64 MaximumPhysicalBytes = 72ULL * 1024 * 1024 * 1024;
const QString WorkspaceName = QStringLiteral("workspace.json");
const QString ManifestCopyName = QStringLiteral("project-manifest.json");

struct Fingerprint {
    QString path;
    qint64 size;
    QDateTime modified;
    QString canonical;
};

Fingerprint Stamp(const QString& path)
{
    const QFileInfo info(path);
    return {path, info.size(), info.lastModified(), info.canonicalFilePath()};
}

bool Unchanged(const Fingerprint& before)
{
    const QFileInfo after(before.path);
    return Hdf5Support::SafeFilePath(before.path) && after.size() == before.size &&
        after.lastModified() == before.modified && after.canonicalFilePath() == before.canonical;
}

QString Identity(const QString& path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical).toCaseFolded();
}

QString HashMemory(const QByteArray& bytes, const QString& item, const LoadControl& control)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 completed = 0;
    const quint64 size = static_cast<quint64>(bytes.size());
    while (completed < size) {
        if (control.isCancelled()) return {};
        const qsizetype wanted = static_cast<qsizetype>(std::min(ChunkBytes, size - completed));
        hash.addData(QByteArrayView(bytes.constData() + static_cast<qsizetype>(completed), wanted));
        completed += static_cast<quint64>(wanted);
        control.report({QStringLiteral("hdf5_project_memory_hash"), item, completed, size, 0, 0});
    }
    return control.isCancelled() ? QString() : QString::fromLatin1(hash.result().toHex());
}

QString HashExact(QFile& file, quint64 expected, const LoadControl& control, const QString& phase)
{
    if (file.size() < 0 || static_cast<quint64>(file.size()) != expected) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 completed = 0;
    while (completed < expected) {
        if (control.isCancelled()) return {};
        const qint64 wanted = static_cast<qint64>(std::min(ChunkBytes, expected - completed));
        const QByteArray bytes = file.read(wanted);
        if (bytes.size() != wanted) return {};
        hash.addData(bytes);
        completed += static_cast<quint64>(bytes.size());
        control.report({phase, file.fileName(), completed, expected, 0, 0});
    }
    if (control.isCancelled() || !file.read(1).isEmpty() || file.error() != QFile::NoError ||
        file.size() < 0 || static_cast<quint64>(file.size()) != expected) return {};
    return QString::fromLatin1(hash.result().toHex());
}

bool Mode(const QString& mode)
{ return mode == QStringLiteral("embedded_inputs") || mode == QStringLiteral("embedded_all"); }

bool Digest(const QString& digest)
{
    static const QRegularExpression expression(QStringLiteral("^[0-9a-f]{64}$"));
    return expression.match(digest).hasMatch();
}

bool Keys(const QJsonObject& value, const QStringList& keys)
{
    if (value.size() != keys.size()) return false;
    for (const auto& key : keys) if (!value.contains(key)) return false;
    return true;
}

bool Unsigned(const QJsonValue& value, quint64 maximum, quint64& result)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || number < 0 || number > static_cast<double>(maximum) ||
        std::floor(number) != number) return false;
    result = static_cast<quint64>(number);
    return true;
}

QByteArray DatasetName(qsizetype index)
{ return QStringLiteral("/files/%1").arg(index, 6, 10, QLatin1Char('0')).toLatin1(); }

bool Transfer(hid_t dataset, hid_t fileSpace, quint64 offset, const QByteArray& bytes)
{
    const hsize_t start[1]{offset};
    const hsize_t count[1]{static_cast<hsize_t>(bytes.size())};
    Id memory(H5Screate_simple(1, count, nullptr), H5Sclose);
    return memory && H5Sselect_hyperslab(fileSpace, H5S_SELECT_SET, start, nullptr, count, nullptr) >= 0 &&
        H5Dwrite(dataset, H5T_NATIVE_UCHAR, memory.get(), fileSpace, H5P_DEFAULT, bytes.constData()) >= 0;
}

bool ReadBlock(hid_t dataset, quint64 offset, QByteArray& bytes, const LoadControl& control)
{
    const hsize_t start[1]{offset};
    const hsize_t count[1]{static_cast<hsize_t>(bytes.size())};
    return Hdf5Support::ReadSlice(dataset, H5T_NATIVE_UCHAR, 1, start, count, bytes.data(), control);
}

Id CreateBytes(hid_t file, const QByteArray& name, quint64 size)
{
    const hsize_t dimensions[1]{size};
    Id space(H5Screate_simple(1, dimensions, nullptr), H5Sclose);
    Id properties(H5Pcreate(H5P_DATASET_CREATE), H5Pclose);
    if (!space || !properties) return {};
    if (size > 0) {
        const hsize_t chunk[1]{std::min(ChunkBytes, size)};
        if (H5Pset_chunk(properties.get(), 1, chunk) < 0 || H5Pset_deflate(properties.get(), 4) < 0 ||
            H5Pset_fletcher32(properties.get()) < 0) return {};
    }
    return Id(H5Dcreate2(file, name.constData(), H5T_STD_U8LE, space.get(), H5P_DEFAULT,
        properties.get(), H5P_DEFAULT), H5Dclose);
}

bool ByteShape(hid_t dataset, quint64 maximum, quint64& size)
{
    Id space(H5Dget_space(dataset), H5Sclose);
    Id type(H5Dget_type(dataset), H5Tclose);
    hsize_t dimensions[1]{};
    if (!space || !type || H5Tequal(type.get(), H5T_STD_U8LE) <= 0 ||
        H5Sget_simple_extent_type(space.get()) != H5S_SIMPLE ||
        H5Sget_simple_extent_ndims(space.get()) != 1 ||
        H5Sget_simple_extent_dims(space.get(), dimensions, nullptr) != 1 ||
        dimensions[0] > maximum || !Hdf5Support::LocalStorage(dataset, ChunkBytes)) return false;
    size = dimensions[0];
    return true;
}

bool AddBytes(hid_t file, const QByteArray& name, const ProjectArchiveFile& entry,
              quint64 size, const QString& stagingPath, QString& sha, QList<Fingerprint>& fingerprints,
              const LoadControl& control, QString* error)
{
    if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 project save cancelled."));
    QFile source(entry.sourcePath);
    Fingerprint original{};
    if (entry.inMemory) {
        sha = HashMemory(entry.bytes, entry.archivePath, control);
        if (sha.isEmpty()) return Fail(error, QStringLiteral("HDF5 project save cancelled."));
    } else {
        original = Stamp(entry.sourcePath);
        if (original.size < 0 || static_cast<quint64>(original.size) != size ||
            !source.open(QIODevice::ReadOnly | QIODevice::Unbuffered))
            return Fail(error, QStringLiteral("HDF5 project source changed or cannot be opened: %1").arg(entry.sourcePath));
        sha = HashExact(source, size, control, QStringLiteral("hdf5_project_asset_hash"));
        if (sha.isEmpty() || !Unchanged(original) || !source.seek(0))
            return Fail(error, control.isCancelled() ? QStringLiteral("HDF5 project save cancelled.")
                : QStringLiteral("HDF5 project source changed while hashing: %1").arg(entry.sourcePath));
    }
    if (!entry.expectedSha256.isEmpty() && sha != entry.expectedSha256.toLower())
        return Fail(error, QStringLiteral("HDF5 project source SHA-256 does not match its binding: %1").arg(entry.archivePath));
    // Leave room for a raw chunk and HDF5 metadata before an allocation or
    // flush. The next check observes the preceding chunk already on disk.
    if (!Hdf5Support::HasDiskReserve(stagingPath, 2 * ChunkBytes))
        return Fail(error, QStringLiteral("HDF5 project save would consume its disk reserve."));
    Id dataset = CreateBytes(file, name, size);
    Id space(dataset ? H5Dget_space(dataset.get()) : -1, H5Sclose);
    if (!dataset || !space) return Fail(error, QStringLiteral("Cannot create a compressed HDF5 project dataset."));
    quint64 completed = 0;
    QCryptographicHash copied(QCryptographicHash::Sha256);
    while (completed < size) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 project save cancelled."));
        const qint64 wanted = static_cast<qint64>(std::min(ChunkBytes, size - completed));
        if (!Hdf5Support::HasDiskReserve(stagingPath, static_cast<quint64>(wanted) + ChunkBytes))
            return Fail(error, QStringLiteral("HDF5 project save would consume its disk reserve."));
        const QByteArray bytes = entry.inMemory
            ? entry.bytes.mid(static_cast<qsizetype>(completed), wanted) : source.read(wanted);
        if (bytes.size() != wanted || !Transfer(dataset.get(), space.get(), completed, bytes) ||
            H5Dflush(dataset.get()) < 0)
            return Fail(error, !Hdf5Support::HasDiskReserve(stagingPath)
                ? QStringLiteral("Insufficient free space to write the HDF5 project and preserve its 64 MiB reserve.")
                : QStringLiteral("Cannot write HDF5 project data: %1").arg(entry.archivePath));
        if (!Hdf5Support::HasDiskReserve(stagingPath))
            return Fail(error, QStringLiteral("HDF5 project save would consume its disk reserve."));
        copied.addData(bytes);
        completed += static_cast<quint64>(bytes.size());
        control.report({QStringLiteral("hdf5_project_asset_write"), entry.archivePath, completed, size, 0, 0});
    }
    if (QString::fromLatin1(copied.result().toHex()) != sha ||
        (!entry.inMemory && (!source.read(1).isEmpty() || source.error() != QFile::NoError || !Unchanged(original))))
        return Fail(error, QStringLiteral("HDF5 project source changed during compression: %1").arg(entry.archivePath));
    if (!entry.inMemory) fingerprints.push_back(original);
    if (!space.close() || !dataset.close()) return Fail(error, QStringLiteral("Cannot close an HDF5 project dataset."));
    return !control.isCancelled() || Fail(error, QStringLiteral("HDF5 project save cancelled."));
}

bool WriteMemory(hid_t file, const QByteArray& name, const QByteArray& bytes, const QString& stagingPath,
                 const LoadControl& control, QString* error)
{
    ProjectArchiveFile entry;
    entry.archivePath = QString::fromLatin1(name);
    entry.inMemory = true;
    entry.bytes = bytes;
    QString sha;
    QList<Fingerprint> ignored;
    return AddBytes(file, name, entry, static_cast<quint64>(bytes.size()), stagingPath, sha, ignored, control, error);
}

bool WriteExtracted(QFile& file, const char* bytes, qint64 count, bool& diskReserveFailed)
{
    if (!Hdf5Support::HasDiskReserve(file.fileName(), static_cast<quint64>(count))) {
        diskReserveFailed = true;
        return false;
    }
    if (file.write(bytes, count) == count) return true;
    diskReserveFailed = file.error() == QFileDevice::ResourceError ||
        !Hdf5Support::HasDiskReserve(file.fileName(), static_cast<quint64>(count));
    return false;
}

bool FlushExtracted(QFile& file, bool& diskReserveFailed)
{
    if (!Hdf5Support::HasDiskReserve(file.fileName())) { diskReserveFailed = true; return false; }
    if (!file.flush()) {
        diskReserveFailed = file.error() == QFileDevice::ResourceError ||
            !Hdf5Support::HasDiskReserve(file.fileName());
        return false;
    }
    if (!Hdf5Support::HasDiskReserve(file.fileName())) { diskReserveFailed = true; return false; }
    return true;
}

bool ReadBytes(hid_t dataset, quint64 size, QFile* output, QByteArray* retained,
               QString* digest, const QString& item, const LoadControl& control,
               bool* diskReserveFailed = nullptr)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 completed = 0;
    while (completed < size) {
        if (control.isCancelled()) return false;
        QByteArray bytes(static_cast<qsizetype>(std::min(ChunkBytes, size - completed)), Qt::Uninitialized);
        if (!ReadBlock(dataset, completed, bytes, control)) return false;
        bool diskFailure = false;
        if (output && !WriteExtracted(*output, bytes.constData(), bytes.size(), diskFailure)) {
            if (diskReserveFailed) *diskReserveFailed = diskFailure;
            return false;
        }
        hash.addData(bytes);
        if (retained) retained->append(bytes);
        completed += static_cast<quint64>(bytes.size());
        control.report({QStringLiteral("hdf5_project_asset_read"), item, completed, size, 0, 0});
    }
    if (digest) *digest = QString::fromLatin1(hash.result().toHex());
    return !control.isCancelled();
}

bool HardGroup(hid_t file, const char* path, Id& result, hsize_t& links)
{
    H5L_info2_t link{};
    if (H5Lget_info2(file, path, &link, H5P_DEFAULT) < 0 || link.type != H5L_TYPE_HARD) return false;
    Id group(H5Gopen2(file, path, H5P_DEFAULT), H5Gclose);
    H5G_info_t info{};
    if (!group || H5Gget_info(group.get(), &info) < 0) return false;
    links = info.nlinks;
    result = std::move(group);
    return true;
}

bool CacheDirectory(QString& base)
{
    if (base.isEmpty()) base = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("project-mounts"));
    base = QFileInfo(base).absoluteFilePath();
    return !Hdf5Support::Sensitive(base) && !QDir::fromNativeSeparators(base).startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive) &&
        Hdf5Support::NoLinks(base) && QDir().mkpath(base) && Hdf5Support::NoLinks(base);
}

bool Parents(const QString& root, const QString& relative)
{
    const QString prefix = QFileInfo(root).canonicalFilePath() + QLatin1Char('/');
    QString current = root;
    const auto parts = relative.split('/');
    for (qsizetype index = 0; index + 1 < parts.size(); ++index) {
        current = QDir(current).filePath(parts[index]);
        const QFileInfo before(current);
        if (!before.exists() && !QDir().mkdir(current)) return false;
        const QFileInfo after(current);
        if (!after.isDir() || !Hdf5Support::NoLinks(current) ||
            !(after.canonicalFilePath() + '/').startsWith(prefix, Qt::CaseInsensitive)) return false;
    }
    return true;
}

struct Record { QString path; QByteArray dataset; quint64 size; QString sha; };
} // namespace

bool Hdf5ProjectArchive::isArchive(const QString& path)
{ return Hdf5Support::IsHdf5(path); }

bool Hdf5ProjectArchive::write(const QString& destination, const QByteArray& workspaceBytes,
                              const QString& storageMode, const QList<ProjectArchiveFile>& files,
                              QString* error, const LoadControl& control)
try
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("HDF5 project save cancelled."));
    if (!Hdf5Support::SafeFilePath(destination, true) || !Mode(storageMode) || workspaceBytes.isEmpty() ||
        workspaceBytes.size() > WorkspaceDocument::MaximumDocumentBytes || files.size() > ProjectArchive::MaximumFiles - 2)
        return Fail(error, QStringLiteral("HDF5 project destination, mode or resource limit is invalid."));
    QSet<QString> names{WorkspaceName.toCaseFolded(), ManifestCopyName.toCaseFolded()};
    QSet<QString> directories;
    QList<quint64> sizes;
    quint64 total = static_cast<quint64>(workspaceBytes.size());
    for (const auto& entry : files) {
        if (!Hdf5Support::SafeEntry(entry.archivePath, names, directories) ||
            (!entry.expectedSha256.isEmpty() && !Digest(entry.expectedSha256.toLower())))
            return Fail(error, QStringLiteral("HDF5 project has an unsafe or duplicate entry name."));
        quint64 size = static_cast<quint64>(entry.bytes.size());
        if (!entry.inMemory) {
            const QFileInfo info(entry.sourcePath);
            if (!Hdf5Support::SafeFilePath(entry.sourcePath) || info.size() < 0 || Identity(entry.sourcePath) == Identity(destination))
                return Fail(error, QStringLiteral("HDF5 project input is unsafe, missing or aliases its destination."));
            size = static_cast<quint64>(info.size());
        }
        if (size > ProjectArchive::MaximumFileBytes || size > ProjectArchive::MaximumTotalBytes -
            static_cast<quint64>(ProjectArchive::MaximumManifestBytes) - total)
            return Fail(error, QStringLiteral("HDF5 project exceeds its payload byte limits."));
        total += size;
        sizes.push_back(size);
    }
    QStorageInfo storage(QFileInfo(destination).absolutePath());
    storage.refresh();
    if (!storage.isValid() || !storage.isReady() || storage.bytesAvailable() < 0 ||
        static_cast<quint64>(storage.bytesAvailable()) < ReserveBytes)
        return Fail(error, QStringLiteral("HDF5 project save needs a 64 MiB free-space reserve."));
    Hdf5Support::Guard guard(control);
    if (!guard.ready()) return Fail(error, control.isCancelled()
        ? QStringLiteral("HDF5 project save cancelled.") : QStringLiteral("HDF5 initialization failed."));
    QTemporaryFile temporary(QFileInfo(destination).absoluteDir().filePath(QStringLiteral(".nsktsh-hdf5-XXXXXX")));
    if (!temporary.open()) return Fail(error, QStringLiteral("Cannot create a private HDF5 project staging file."));
    const QString temporaryPath = temporary.fileName();
    temporary.close();
    if (!Hdf5Support::HasDiskReserve(temporaryPath, 2 * ChunkBytes))
        return Fail(error, QStringLiteral("HDF5 project save would consume its disk reserve."));
    Id access = Hdf5Support::FileAccess();
    Id file(access ? H5Fcreate(NativeFilePath(temporaryPath).toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT, access.get()) : -1, H5Fclose);
    Id group(file ? H5Gcreate2(file.get(), "/files", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1, H5Gclose);
    if (!file || !group) return Fail(error, QStringLiteral("Cannot create an HDF5 project container."));
    QJsonArray records;
    QList<Fingerprint> fingerprints;
    ProjectArchiveFile workspace;
    workspace.archivePath = WorkspaceName;
    workspace.inMemory = true;
    workspace.bytes = workspaceBytes;
    QList<ProjectArchiveFile> entries{workspace};
    entries += files;
    for (qsizetype index = 0; index < entries.size(); ++index) {
        QString sha;
        const quint64 size = index == 0 ? static_cast<quint64>(workspaceBytes.size()) : sizes[index - 1];
        const QByteArray name = DatasetName(index);
        if (!AddBytes(file.get(), name, entries[index], size, temporaryPath, sha, fingerprints, control, error)) return false;
        records.append(QJsonObject{{QStringLiteral("path"), entries[index].archivePath},
            {QStringLiteral("size_bytes"), static_cast<qint64>(size)}, {QStringLiteral("sha256"), sha},
            {QStringLiteral("dataset"), QString::fromLatin1(name)}});
    }
    const QByteArray manifest = QJsonDocument(QJsonObject{{QStringLiteral("format"), QStringLiteral("nsktsh-project-hdf5")},
        {QStringLiteral("schema_version"), 1}, {QStringLiteral("storage_mode"), storageMode},
        {QStringLiteral("files"), records}}).toJson(QJsonDocument::Compact);
    if (manifest.size() > ProjectArchive::MaximumManifestBytes)
        return Fail(error, QStringLiteral("HDF5 project manifest is oversized."));
    if (!WriteMemory(file.get(), QByteArrayLiteral("/manifest"), manifest, temporaryPath, control, error)) return false;
    if (!Hdf5Support::HasDiskReserve(temporaryPath, 2 * ChunkBytes))
        return Fail(error, QStringLiteral("HDF5 project finalization would consume its disk reserve."));
    if (!group.close() || H5Fflush(file.get(), H5F_SCOPE_GLOBAL) < 0 || !file.close())
        return Fail(error, !Hdf5Support::HasDiskReserve(temporaryPath)
            ? QStringLiteral("Insufficient free space to finalize the HDF5 project and preserve its 64 MiB reserve.")
            : QStringLiteral("Cannot finalize the HDF5 project container."));
    const qint64 physicalBytes = QFileInfo(temporaryPath).size();
    storage.refresh();
    if (physicalBytes <= 0 || static_cast<quint64>(physicalBytes) > MaximumPhysicalBytes || storage.bytesAvailable() < 0 ||
        static_cast<quint64>(storage.bytesAvailable()) < static_cast<quint64>(physicalBytes) + ReserveBytes)
        return Fail(error, QStringLiteral("Insufficient space to atomically publish the HDF5 project and preserve its reserve."));
    bool changed = false;
    const auto checkSources = [&] {
        for (const auto& fingerprint : std::as_const(fingerprints))
            if (!Unchanged(fingerprint)) { changed = true; break; }
    };
    checkSources();
    if (changed) return Fail(error, QStringLiteral("HDF5 project source changed before publication."));
    const LoadControl publication{[&] { return changed || control.isCancelled(); }, [&](const LoadProgress& progress) {
        control.report(progress);
        if (progress.bytesCompleted == progress.bytesTotal) checkSources();
    }};
    const bool committed = Hdf5Support::CommitTemporary(temporaryPath, destination, error, publication);
    if (changed) return Fail(error, QStringLiteral("HDF5 project source changed before publication."));
    return committed;
}
catch (const std::exception& exception)
{ return Fail(error, QStringLiteral("HDF5 project save failed: %1").arg(QString::fromUtf8(exception.what()))); }
catch (...)
{ return Fail(error, QStringLiteral("HDF5 project save failed while processing metadata or resource limits.")); }

bool Hdf5ProjectArchive::read(const QString& path, ProjectArchiveContents& output,
                             QString* error, const LoadControl& control, const QString& cacheBaseDirectory)
try
{
    if (error) error->clear();
    if (control.isCancelled())
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled."));
    const QFileInfo source(path);
    if (!Hdf5Support::SafeFilePath(path) || source.size() <= 0 || static_cast<quint64>(source.size()) > MaximumPhysicalBytes)
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project is missing, unsafe or oversized."));
    const Fingerprint original = Stamp(path);
    QFile archive(path);
    if (!archive.open(QIODevice::ReadOnly | QIODevice::Unbuffered))
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "Cannot open HDF5 project archive %1: %2")
            .arg(path, archive.errorString()));
    const QString archiveHash = HashExact(archive, static_cast<quint64>(original.size), control, QStringLiteral("hdf5_project_archive_hash"));
    if (archiveHash.isEmpty() || !Unchanged(original))
        return Fail(error, control.isCancelled()
            ? QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled.")
            : QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project changed while hashing."));
    archive.close();
    Hdf5Support::Guard guard(control);
    if (!guard.ready())
        return Fail(error, control.isCancelled()
            ? QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled.")
            : QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 initialization failed."));
    Id access = Hdf5Support::FileAccess();
    Id file(access ? H5Fopen(NativeFilePath(path).toUtf8().constData(), H5F_ACC_RDONLY, access.get()) : -1, H5Fclose);
    Id root(file ? H5Gopen2(file.get(), "/", H5P_DEFAULT) : -1, H5Gclose);
    H5G_info_t rootInfo{};
    Id filesGroup;
    hsize_t fileLinks = 0;
    Id manifestDataset(file ? Hdf5Support::OpenLocalDataset(file.get(), QByteArrayLiteral("/manifest")) : Id{});
    quint64 manifestSize = 0;
    if (!file || !root || H5Gget_info(root.get(), &rootInfo) < 0 || rootInfo.nlinks != 2 ||
        !HardGroup(file.get(), "/files", filesGroup, fileLinks) || fileLinks == 0 ||
        fileLinks > static_cast<hsize_t>(ProjectArchive::MaximumFiles - 1) || !manifestDataset ||
        !ByteShape(manifestDataset.get(), static_cast<quint64>(ProjectArchive::MaximumManifestBytes), manifestSize) || manifestSize == 0)
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive",
            "HDF5 project root, manifest or entry count is invalid."));
    QByteArray manifestBytes;
    if (!ReadBytes(manifestDataset.get(), manifestSize, nullptr, &manifestBytes, nullptr, QStringLiteral("manifest"), control))
        return Fail(error, control.isCancelled()
            ? QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled.")
            : QCoreApplication::translate("Hdf5ProjectArchive", "Cannot decode the bounded HDF5 project manifest."));
    manifestDataset.close();
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(manifestBytes, &parseError);
    const QJsonObject manifest = document.object();
    quint64 version = 0;
    if (parseError.error != QJsonParseError::NoError || !document.isObject() ||
        document.toJson(QJsonDocument::Compact) != manifestBytes ||
        !Keys(manifest, {QStringLiteral("format"), QStringLiteral("schema_version"), QStringLiteral("storage_mode"), QStringLiteral("files")}) ||
        manifest.value(QStringLiteral("format")).toString() != QStringLiteral("nsktsh-project-hdf5") ||
        !Unsigned(manifest.value(QStringLiteral("schema_version")), 1, version) || version != 1 ||
        !Mode(manifest.value(QStringLiteral("storage_mode")).toString()) || !manifest.value(QStringLiteral("files")).isArray())
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive",
            "HDF5 project manifest format, version or mode is unsupported."));
    const QJsonArray bindings = manifest.value(QStringLiteral("files")).toArray();
    if (bindings.size() != static_cast<qsizetype>(fileLinks))
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive",
            "HDF5 project manifest must bind every file dataset exactly once."));
    QSet<QString> names{ManifestCopyName.toCaseFolded()};
    QSet<QString> directories;
    QList<Record> records;
    quint64 total = manifestSize;
    bool hasWorkspace = false;
    for (qsizetype index = 0; index < bindings.size(); ++index) {
        if (control.isCancelled())
            return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled."));
        const QJsonObject binding = bindings[index].toObject();
        const QString name = binding.value(QStringLiteral("path")).toString();
        const QString sha = binding.value(QStringLiteral("sha256")).toString();
        const QByteArray datasetName = binding.value(QStringLiteral("dataset")).toString().toLatin1();
        quint64 size = 0;
        if (!bindings[index].isObject() ||
            !Keys(binding, {QStringLiteral("path"), QStringLiteral("size_bytes"), QStringLiteral("sha256"), QStringLiteral("dataset")}) ||
            !Hdf5Support::SafeEntry(name, names, directories) || !Digest(sha) || datasetName != DatasetName(index) ||
            binding.value(QStringLiteral("dataset")).toString() != QString::fromLatin1(datasetName) ||
            !Unsigned(binding.value(QStringLiteral("size_bytes")), ProjectArchive::MaximumFileBytes, size) ||
            size > ProjectArchive::MaximumTotalBytes - total ||
            (name == WorkspaceName && (size == 0 || size > static_cast<quint64>(WorkspaceDocument::MaximumDocumentBytes))))
            return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive",
                "HDF5 project contains an unsafe, ambiguous or oversized file binding."));
        Id dataset = Hdf5Support::OpenLocalDataset(file.get(), datasetName);
        quint64 actualSize = 0;
        if (!dataset || !ByteShape(dataset.get(), ProjectArchive::MaximumFileBytes, actualSize) || actualSize != size)
            return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive",
                "HDF5 project dataset storage, type or declared size is invalid."));
        total += size;
        hasWorkspace = hasWorkspace || name == WorkspaceName;
        records.push_back({name, datasetName, size, sha});
    }
    if (!hasWorkspace)
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project is missing workspace.json."));
    QString cacheBase = cacheBaseDirectory;
    if (!CacheDirectory(cacheBase))
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project cache is unavailable or unsafe."));
    ProjectMountLease mountLease;
    if (!ProjectMountStore::beginPrivate(cacheBase, archiveHash, original.size,
            total + static_cast<quint64>(manifestBytes.size()), QStringLiteral("hdf5"),
            mountLease, error, control)) return false;
    const QDir staging(mountLease->rootDirectory());
    QByteArray workspace;
    for (const auto& record : std::as_const(records)) {
        if (control.isCancelled())
            return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled."));
        if (!Parents(staging.path(), record.path))
            return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive",
                "Cannot create a confined HDF5 project payload directory."));
        QFile extracted(QDir(staging.path()).filePath(record.path));
        if (!extracted.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "Cannot extract HDF5 project payload %1: %2")
                .arg(record.path, extracted.errorString()));
        Id dataset = Hdf5Support::OpenLocalDataset(file.get(), record.dataset);
        QString sha;
        bool diskReserveFailed = false;
        if (!dataset || !ReadBytes(dataset.get(), record.size, &extracted,
                record.path == WorkspaceName ? &workspace : nullptr, &sha, record.path, control, &diskReserveFailed) ||
            sha != record.sha || !FlushExtracted(extracted, diskReserveFailed))
            return Fail(error, control.isCancelled()
                ? QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled.")
                : diskReserveFailed
                    ? QCoreApplication::translate("Hdf5ProjectArchive",
                        "Insufficient free space to extract the HDF5 project and preserve its 64 MiB reserve.")
                    : QCoreApplication::translate("Hdf5ProjectArchive",
                        "HDF5 project payload checksum, size or decoding failed: %1").arg(record.path));
        extracted.close();
    }
    if (!filesGroup.close() || !root.close() || !file.close())
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "Cannot finish HDF5 project admission."));
    if (!archive.open(QIODevice::ReadOnly | QIODevice::Unbuffered) ||
        HashExact(archive, static_cast<quint64>(original.size), control, QStringLiteral("hdf5_project_archive_verify")) != archiveHash ||
        !Unchanged(original) || workspace.isEmpty())
        return Fail(error, control.isCancelled()
            ? QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled.")
            : QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project changed during loading."));
    QFile retainedManifest(QDir(staging.path()).filePath(ManifestCopyName));
    if (!retainedManifest.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "Cannot retain the verified HDF5 project manifest."));
    bool diskReserveFailed = false;
    for (qsizetype offset = 0; offset < manifestBytes.size();) {
        if (control.isCancelled())
            return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled."));
        const qint64 wanted = std::min<qint64>(static_cast<qint64>(ChunkBytes), manifestBytes.size() - offset);
        if (!WriteExtracted(retainedManifest, manifestBytes.constData() + offset, wanted, diskReserveFailed))
            return Fail(error, diskReserveFailed
                ? QCoreApplication::translate("Hdf5ProjectArchive",
                    "Insufficient free space to retain the HDF5 project manifest and preserve its 64 MiB reserve.")
                : QCoreApplication::translate("Hdf5ProjectArchive", "Cannot retain the verified HDF5 project manifest."));
        offset += static_cast<qsizetype>(wanted);
    }
    if (!FlushExtracted(retainedManifest, diskReserveFailed))
        return Fail(error, diskReserveFailed
            ? QCoreApplication::translate("Hdf5ProjectArchive",
                "Insufficient free space to retain the HDF5 project manifest and preserve its 64 MiB reserve.")
            : QCoreApplication::translate("Hdf5ProjectArchive", "Cannot retain the verified HDF5 project manifest."));
    retainedManifest.close();
    if (control.isCancelled())
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive", "HDF5 project open cancelled."));
    if (!Hdf5Support::HasDiskReserve(staging.path()))
        return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive",
            "Insufficient free space to publish the HDF5 project mount and preserve its 64 MiB reserve."));
    ProjectArchiveContents candidate;
    candidate.workspaceBytes = std::move(workspace);
    candidate.storageMode = manifest.value(QStringLiteral("storage_mode")).toString();
    candidate.directory = staging.path();
    candidate.sourceSha256 = archiveHash;
    candidate.sourceSize = original.size;
    if (!ProjectMountStore::publishVerified(mountLease, error, control)) return false;
    candidate.mountLease = std::move(mountLease);
    output = std::move(candidate);
    return true;
}
catch (const std::exception& exception)
{
    return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive",
        "HDF5 project open failed: %1").arg(QString::fromUtf8(exception.what())));
}
catch (...)
{
    return Fail(error, QCoreApplication::translate("Hdf5ProjectArchive",
        "HDF5 project open failed while processing metadata or resource limits."));
}
