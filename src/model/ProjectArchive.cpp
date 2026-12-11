#include "ProjectArchive.h"
#include "WorkspaceDocument.h"

#include <miniz.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <utility>

namespace {
constexpr qint64 ChunkBytes = 64 * 1024;
constexpr quint64 ReserveBytes = 64ULL * 1024 * 1024;
constexpr std::size_t AllocationLimit = 64U * 1024U * 1024U;
const QString ManifestName = QStringLiteral("project-manifest.json");
const QString WorkspaceName = QStringLiteral("workspace.json");

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool Sensitive(const QString& path)
{
    const auto parts = QDir::fromNativeSeparators(path).split('/', Qt::SkipEmptyParts);
    for (const auto& part : parts) {
        const QString lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower == QStringLiteral(".env") ||
            lower.startsWith(QStringLiteral(".env.")) || lower.endsWith(QStringLiteral(".pfx")) ||
            lower.endsWith(QStringLiteral(".key")) || lower.endsWith(QStringLiteral(".pem"))) return true;
    }
    return false;
}

bool SafeName(const QString& path)
{
    if (path.isEmpty() || path.toUtf8().size() >= MZ_ZIP_MAX_ARCHIVE_FILENAME_SIZE ||
        path.startsWith('/') || path.endsWith('/') || path.contains('\\') || path.contains(':') ||
        path != path.normalized(QString::NormalizationForm_C) || Sensitive(path)) return false;
    for (const QChar character : path)
        if (character.unicode() < 32 || character.unicode() == 127) return false;
    const auto parts = path.split('/');
    static const QRegularExpression reserved(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
        QRegularExpression::CaseInsensitiveOption);
    for (const auto& part : parts) {
        if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral("..") ||
            part.endsWith('.') || part.endsWith(' ') || reserved.match(part).hasMatch()) return false;
    }
    return true;
}

bool InsertName(QSet<QString>& names, QSet<QString>& directories, const QString& path)
{
    if (!SafeName(path)) return false;
    const QString folded = path.toCaseFolded();
    if (names.contains(folded) || directories.contains(folded)) return false;
    const auto parts = folded.split('/');
    if (parts.size() > 16) return false;
    QString prefix;
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        prefix += (prefix.isEmpty() ? QString() : QStringLiteral("/")) + parts.at(i);
        if (names.contains(prefix)) return false;
        directories.insert(prefix);
    }
    names.insert(folded);
    return true;
}

QString IdentityPath(const QString& path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical).toCaseFolded();
}

bool NoLinkAncestors(const QString& path)
{
    QString current = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return false;
        const QString parent = QDir::cleanPath(info.absolutePath());
        if (parent == current) return true;
        current = parent;
    }
    return false;
}

bool WritableLocation(const QString& path)
{
    const QString normalized = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
    return !normalized.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive) &&
        !Sensitive(normalized) && NoLinkAncestors(path);
}

bool HasDiskReserve(const QString& path, quint64 additional = 0)
{
    const QFileInfo target(path);
    QStorageInfo storage(target.isDir() ? target.absoluteFilePath() : target.absolutePath());
    return storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0 &&
        additional <= std::numeric_limits<quint64>::max() - ReserveBytes &&
        static_cast<quint64>(storage.bytesAvailable()) >= ReserveBytes + additional;
}

bool WriteExtracted(QFile& file, const char* data, qint64 count, bool& diskReserveFailed)
{
    if (!HasDiskReserve(file.fileName(), static_cast<quint64>(count))) {
        diskReserveFailed = true;
        return false;
    }
    if (file.write(data, count) == count) return true;
    diskReserveFailed = file.error() == QFileDevice::ResourceError ||
        !HasDiskReserve(file.fileName(), static_cast<quint64>(count));
    return false;
}

bool FlushExtracted(QFile& file, bool& diskReserveFailed)
{
    if (!HasDiskReserve(file.fileName())) { diskReserveFailed = true; return false; }
    if (!file.flush()) {
        diskReserveFailed = file.error() == QFileDevice::ResourceError || !HasDiskReserve(file.fileName());
        return false;
    }
    if (!HasDiskReserve(file.fileName())) { diskReserveFailed = true; return false; }
    return true;
}

QString HashExact(QFile& file, quint64 plannedSize, const LoadControl& control, const QString& phase)
{
    if (control.isCancelled()) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 completed = 0;
    while (completed < plannedSize) {
        if (control.isCancelled()) return {};
        const qint64 requested = static_cast<qint64>(std::min<quint64>(plannedSize - completed, ChunkBytes));
        const QByteArray bytes = file.read(requested);
        if (bytes.size() != requested) return {};
        hash.addData(bytes);
        completed += static_cast<quint64>(bytes.size());
        control.report({phase, file.fileName(), completed, plannedSize, 0, 0});
    }
    if (control.isCancelled() || file.error() != QFile::NoError ||
        file.size() < 0 || static_cast<quint64>(file.size()) != plannedSize || !file.atEnd()) return {};
    return QString::fromLatin1(hash.result().toHex());
}

bool Mode(const QString& value)
{
    return value == QStringLiteral("embedded_inputs") || value == QStringLiteral("embedded_all");
}

bool Digest(const QString& value)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{64}$"));
    return pattern.match(value).hasMatch();
}

bool Unsigned(const QJsonValue& value, quint64 maximum, quint64& output)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || number < 0 || number > static_cast<double>(maximum) ||
        std::floor(number) != number) return false;
    output = static_cast<quint64>(number);
    return true;
}

bool Keys(const QJsonObject& value, const QStringList& required)
{
    if (value.size() != required.size()) return false;
    for (const auto& key : required) if (!value.contains(key)) return false;
    return true;
}

// This budget is installed before miniz reads the central directory. A forged
// entry count/directory size cannot cause an unbounded allocation at init time.
struct AllocationBudget { std::size_t used = 0; };
struct alignas(std::max_align_t) AllocationHeader { std::size_t bytes; };

void* Allocate(void* opaque, size_t items, size_t size)
{
    auto& budget = *static_cast<AllocationBudget*>(opaque);
    if (size && items > std::numeric_limits<size_t>::max() / size) return nullptr;
    const size_t bytes = items * size;
    if (bytes > AllocationLimit - budget.used || bytes > std::numeric_limits<size_t>::max() - sizeof(AllocationHeader))
        return nullptr;
    auto* block = static_cast<AllocationHeader*>(std::malloc(sizeof(AllocationHeader) + bytes));
    if (!block) return nullptr;
    block->bytes = bytes;
    budget.used += bytes;
    return block + 1;
}

void Release(void* opaque, void* pointer)
{
    if (!pointer) return;
    auto& budget = *static_cast<AllocationBudget*>(opaque);
    auto* block = static_cast<AllocationHeader*>(pointer) - 1;
    budget.used -= block->bytes;
    std::free(block);
}

void* Reallocate(void* opaque, void* pointer, size_t items, size_t size)
{
    if (!pointer) return Allocate(opaque, items, size);
    if (size && items > std::numeric_limits<size_t>::max() / size) return nullptr;
    auto& budget = *static_cast<AllocationBudget*>(opaque);
    auto* old = static_cast<AllocationHeader*>(pointer) - 1;
    const size_t bytes = items * size;
    const size_t retained = budget.used - old->bytes;
    if (bytes > AllocationLimit - retained || bytes > std::numeric_limits<size_t>::max() - sizeof(AllocationHeader)) return nullptr;
    auto* block = static_cast<AllocationHeader*>(std::realloc(old, sizeof(AllocationHeader) + bytes));
    if (!block) return nullptr;
    block->bytes = bytes;
    budget.used = retained + bytes;
    return block + 1;
}

struct Zip
{
    AllocationBudget budget;
    mz_zip_archive value{};
    bool initialized = false;
    Zip()
    {
        value.m_pAlloc = Allocate;
        value.m_pFree = Release;
        value.m_pRealloc = Reallocate;
        value.m_pAlloc_opaque = &budget;
    }
    ~Zip() { if (initialized) mz_zip_end(&value); }
    void end() { if (initialized) { mz_zip_end(&value); initialized = false; } }
};

struct DeviceIo
{
    QIODevice* device = nullptr;
    const LoadControl* control = nullptr;
    QString phase = {};
    QString item = {};
    bool failed = false;
    bool diskReserveFailed = false;
    QString storagePath = {};
    quint64 readLimit = std::numeric_limits<quint64>::max();
};

size_t DeviceRead(void* opaque, mz_uint64 offset, void* buffer, size_t length)
{
    auto& io = *static_cast<DeviceIo*>(opaque);
    try {
        if (io.control->isCancelled() || offset > io.readLimit || length > io.readLimit - offset ||
            offset > static_cast<quint64>(std::numeric_limits<qint64>::max()) ||
            !io.device->seek(static_cast<qint64>(offset))) { io.failed = true; return 0; }
        size_t done = 0;
        while (done < length) {
            if (io.control->isCancelled()) { io.failed = true; return 0; }
            const qint64 count = static_cast<qint64>(std::min<size_t>(length - done, static_cast<size_t>(ChunkBytes)));
            const qint64 read = io.device->read(static_cast<char*>(buffer) + done, count);
            if (read != count) { io.failed = true; return 0; }
            done += static_cast<size_t>(read);
            io.control->report({io.phase, io.item, static_cast<quint64>(io.device->pos()),
                static_cast<quint64>(io.device->size()), 0, 0});
        }
        return io.control->isCancelled() ? 0 : done;
    } catch (...) { io.failed = true; return 0; }
}

size_t DeviceWrite(void* opaque, mz_uint64 offset, const void* buffer, size_t length)
{
    auto& io = *static_cast<DeviceIo*>(opaque);
    try {
        if (io.control->isCancelled() || offset > static_cast<quint64>(std::numeric_limits<qint64>::max()) ||
            !io.device->seek(static_cast<qint64>(offset))) { io.failed = true; return 0; }
        size_t done = 0;
        while (done < length) {
            if (io.control->isCancelled()) { io.failed = true; return 0; }
            const qint64 count = static_cast<qint64>(std::min<size_t>(length - done, static_cast<size_t>(ChunkBytes)));
            if (!io.storagePath.isEmpty() && !HasDiskReserve(io.storagePath, static_cast<quint64>(count))) {
                io.diskReserveFailed = true;
                io.failed = true;
                return 0;
            }
            if (io.device->write(static_cast<const char*>(buffer) + done, count) != count) {
                const auto* file = qobject_cast<QFileDevice*>(io.device);
                io.diskReserveFailed = (file && file->error() == QFileDevice::ResourceError) ||
                    (!io.storagePath.isEmpty() && !HasDiskReserve(io.storagePath, static_cast<quint64>(count)));
                io.failed = true; return 0;
            }
            done += static_cast<size_t>(count);
            io.control->report({io.phase, io.item, static_cast<quint64>(io.device->pos()), 0, 0, 0});
        }
        return io.control->isCancelled() ? 0 : done;
    } catch (...) { io.failed = true; return 0; }
}

struct SourceIo
{
    QFile* file = nullptr;
    const QByteArray* memory = nullptr;
    const LoadControl* control = nullptr;
    QString name;
    quint64 size = 0;
    quint64 consumed = 0;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    bool failed = false;
};

size_t SourceRead(void* opaque, mz_uint64 offset, void* buffer, size_t length)
{
    auto& io = *static_cast<SourceIo*>(opaque);
    try {
        if (io.control->isCancelled() || offset != io.consumed || offset > io.size) {
            io.failed = true; return 0;
        }
        // miniz's writer asks for a buffer capacity, including on the final
        // short read. Unlike the archive reader's exact-range callback, this
        // callback must return the available prefix, then zero at valid EOF.
        length = static_cast<size_t>(std::min<quint64>(static_cast<quint64>(length), io.size - offset));
        size_t done = 0;
        while (done < length) {
            if (io.control->isCancelled()) { io.failed = true; return 0; }
            const qint64 count = static_cast<qint64>(std::min<size_t>(length - done, static_cast<size_t>(ChunkBytes)));
            auto* target = static_cast<char*>(buffer) + done;
            if (io.file) {
                if (io.file->read(target, count) != count) { io.failed = true; return 0; }
            } else {
                std::memcpy(target, io.memory->constData() + static_cast<qsizetype>(offset + done), static_cast<size_t>(count));
            }
            io.hash.addData(QByteArrayView(target, count));
            done += static_cast<size_t>(count);
            io.consumed += static_cast<quint64>(count);
            io.control->report({QStringLiteral("project_archive_pack"), io.name, io.consumed, io.size, 0, 0});
        }
        return io.control->isCancelled() ? 0 : done;
    } catch (...) { io.failed = true; return 0; }
}

struct Fingerprint { QString path; qint64 size = 0; QDateTime modified; QString canonical; };

bool Unchanged(const Fingerprint& original)
{
    const QFileInfo now(original.path);
    return now.isFile() && NoLinkAncestors(original.path) && now.size() == original.size &&
        now.lastModified() == original.modified && now.canonicalFilePath() == original.canonical;
}

bool AddFile(Zip& zip, const ProjectArchiveFile& entry, quint64 plannedSize, QJsonArray& records,
             QList<Fingerprint>& fingerprints, const LoadControl& control, QString* error)
{
    QFile source(entry.sourcePath);
    const QByteArray* memory = entry.inMemory ? &entry.bytes : nullptr;
    Fingerprint fingerprint;
    QString before;
    quint64 size = 0;
    if (memory) {
        size = static_cast<quint64>(memory->size());
        if (size != plannedSize || size > ProjectArchive::MaximumFileBytes)
            return Fail(error, QStringLiteral("Project in-memory asset exceeds its planned size."));
        before = QString::fromLatin1(QCryptographicHash::hash(*memory, QCryptographicHash::Sha256).toHex());
    } else {
        const QFileInfo info(entry.sourcePath);
        if (Sensitive(entry.sourcePath) || Sensitive(info.canonicalFilePath()) ||
            !info.isFile() || !NoLinkAncestors(entry.sourcePath) || !source.open(QIODevice::ReadOnly))
            return Fail(error, QStringLiteral("Project input is unavailable or unsafe: %1").arg(entry.sourcePath));
        fingerprint = {entry.sourcePath, info.size(), info.lastModified(), info.canonicalFilePath()};
        if (info.size() < 0 || static_cast<quint64>(info.size()) != plannedSize ||
            plannedSize > ProjectArchive::MaximumFileBytes)
            return Fail(error, QStringLiteral("Project input size changed before compression: %1").arg(entry.sourcePath));
        size = static_cast<quint64>(info.size());
        before = HashExact(source, size, control, QStringLiteral("project_archive_hash"));
        if (before.isEmpty() || !source.seek(0) || !Unchanged(fingerprint))
            return Fail(error, control.isCancelled() ? QStringLiteral("Project save cancelled.")
                : QStringLiteral("Project input changed while being read: %1").arg(entry.sourcePath));
    }
    if (size > ProjectArchive::MaximumFileBytes ||
        (!entry.expectedSha256.isEmpty() && before != entry.expectedSha256.toLower()))
        return Fail(error, QStringLiteral("Project input size or SHA-256 differs from its admitted reference: %1").arg(entry.archivePath));
    SourceIo input;
    input.file = memory ? nullptr : &source;
    input.memory = memory;
    input.control = &control;
    input.name = entry.archivePath;
    input.size = size;
    const QByteArray name = entry.archivePath.toUtf8();
    // Patch sizes into seekable local headers instead of mixed 32/64-bit data
    // descriptors. This keeps forced-ZIP64 small entries fully verifiable by
    // miniz 3.1.2's strict local-header validator.
    if (!mz_zip_writer_add_read_buf_callback(&zip.value, name.constData(), SourceRead, &input, size,
            nullptr, nullptr, 0, static_cast<mz_uint>(MZ_DEFAULT_LEVEL) |
                static_cast<mz_uint>(MZ_ZIP_FLAG_WRITE_HEADER_SET_SIZE), nullptr, 0, nullptr, 0) ||
        input.failed || input.consumed != size ||
        QString::fromLatin1(input.hash.result().toHex()) != before ||
        (!memory && (!Unchanged(fingerprint) || source.error() != QFile::NoError)))
        return Fail(error, control.isCancelled() ? QStringLiteral("Project save cancelled.")
            : static_cast<const DeviceIo*>(zip.value.m_pIO_opaque)->diskReserveFailed
                ? QStringLiteral("Insufficient free space to save the project and preserve its 64 MiB reserve.")
                : QStringLiteral("Project input changed or could not be compressed: %1").arg(entry.archivePath));
    if (!memory) fingerprints.append(fingerprint);
    records.append(QJsonObject{{QStringLiteral("path"), entry.archivePath},
        {QStringLiteral("size_bytes"), static_cast<qint64>(size)}, {QStringLiteral("sha256"), before}});
    return true;
}

struct ExtractIo
{
    QFile* file = nullptr;
    QByteArray bytes;
    quint64 expected = 0;
    quint64 consumed = 0;
    const LoadControl* control = nullptr;
    QString name;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    bool retain = false;
    bool failed = false;
    bool diskReserveFailed = false;
};

size_t ExtractWrite(void* opaque, mz_uint64 offset, const void* buffer, size_t length)
{
    auto& io = *static_cast<ExtractIo*>(opaque);
    try {
        if (io.control->isCancelled() || offset != io.consumed || offset > io.expected || length > io.expected - offset) {
            io.failed = true; return 0;
        }
        size_t done = 0;
        while (done < length) {
            if (io.control->isCancelled()) { io.failed = true; return 0; }
            const qint64 count = static_cast<qint64>(std::min<size_t>(length - done, static_cast<size_t>(ChunkBytes)));
            const auto* data = static_cast<const char*>(buffer) + done;
            if (io.file && !WriteExtracted(*io.file, data, count, io.diskReserveFailed)) { io.failed = true; return 0; }
            if (io.retain) io.bytes.append(data, static_cast<qsizetype>(count));
            io.hash.addData(QByteArrayView(data, count));
            io.consumed += static_cast<quint64>(count);
            done += static_cast<size_t>(count);
            io.control->report({QStringLiteral("project_archive_extract"), io.name, io.consumed, io.expected, 0, 0});
        }
        return io.control->isCancelled() ? 0 : done;
    } catch (...) { io.failed = true; return 0; }
}

bool ParentDirectories(const QString& root, const QString& relative)
{
    if (!NoLinkAncestors(root)) return false;
    const auto components = relative.split('/');
    QString current = root;
    const QString prefix = QFileInfo(root).canonicalFilePath() + '/';
    for (qsizetype i = 0; i + 1 < components.size(); ++i) {
        current = QDir(current).filePath(components.at(i));
        const QFileInfo before(current);
        if (!before.exists() && !QDir().mkdir(current)) return false;
        const QFileInfo after(current);
        if (!after.isDir() || after.isSymLink() || after.isJunction() ||
            !(after.canonicalFilePath() + '/').startsWith(prefix, Qt::CaseInsensitive)) return false;
    }
    return true;
}
}

bool ProjectArchive::isArchive(const QString& path)
{
    const QFileInfo info(path);
    if (Sensitive(path) || Sensitive(info.canonicalFilePath()) || !info.isFile() || !NoLinkAncestors(path)) return false;
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.read(4) == QByteArrayLiteral("PK\x03\x04");
}

bool ProjectArchive::write(const QString& destination, const QByteArray& workspaceBytes,
                           const QString& storageMode, const QList<ProjectArchiveFile>& files,
                           QString* error, const LoadControl& control)
try
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("Project save cancelled."));
    const QFileInfo destinationInfo(destination);
    if (!WritableLocation(destination) || !Mode(storageMode) || workspaceBytes.isEmpty() ||
        workspaceBytes.size() > WorkspaceDocument::MaximumDocumentBytes ||
        files.size() > MaximumFiles - 2 || !destinationInfo.absoluteDir().exists() || destinationInfo.isSymLink())
        return Fail(error, QStringLiteral("Project archive destination, mode or resource limit is invalid."));
    QSet<QString> names;
    QSet<QString> directories;
    names.insert(WorkspaceName.toCaseFolded());
    names.insert(ManifestName.toCaseFolded());
    quint64 total = static_cast<quint64>(workspaceBytes.size());
    QMap<QString, quint64> plannedSizes;
    for (const auto& entry : files) {
        if (!InsertName(names, directories, entry.archivePath) ||
            (!entry.expectedSha256.isEmpty() && !Digest(entry.expectedSha256.toLower())))
            return Fail(error, QStringLiteral("Project archive contains an unsafe or duplicate path: %1").arg(entry.archivePath));
        quint64 size = static_cast<quint64>(entry.bytes.size());
        if (!entry.inMemory) {
            const QFileInfo source(entry.sourcePath);
            if (Sensitive(entry.sourcePath) || Sensitive(source.canonicalFilePath()) ||
                !source.isFile() || !NoLinkAncestors(entry.sourcePath) || source.size() < 0 ||
                IdentityPath(entry.sourcePath) == IdentityPath(destination))
                return Fail(error, QStringLiteral("Project input is unavailable, unsafe or aliases the destination: %1").arg(entry.sourcePath));
            size = static_cast<quint64>(source.size());
        }
        if (size > MaximumFileBytes || size > MaximumTotalBytes - static_cast<quint64>(MaximumManifestBytes) - total)
            return Fail(error, QStringLiteral("Project archive exceeds the file or total byte limit."));
        total += size;
        plannedSizes.insert(entry.archivePath, size);
    }
    QSaveFile archive(destination);
    QStorageInfo destinationStorage(destinationInfo.absolutePath());
    destinationStorage.refresh();
    if (!destinationStorage.isValid() || destinationStorage.bytesAvailable() < 0 ||
        static_cast<quint64>(destinationStorage.bytesAvailable()) < ReserveBytes)
        return Fail(error, QStringLiteral("Insufficient free space to preserve the 64 MiB project-save reserve."));
    archive.setDirectWriteFallback(false);
    if (!archive.open(QIODevice::WriteOnly)) return Fail(error, archive.errorString());
    DeviceIo io{&archive, &control, QStringLiteral("project_archive_write"), destination};
    io.storagePath = destinationInfo.absolutePath();
    Zip zip;
    zip.value.m_pIO_opaque = &io;
    zip.value.m_pWrite = DeviceWrite;
    if (!mz_zip_writer_init_v2(&zip.value, 0, MZ_ZIP_FLAG_WRITE_ZIP64))
        return Fail(error, QStringLiteral("Cannot initialize bounded project ZIP64 writer."));
    zip.initialized = true;
    QJsonArray records;
    QList<Fingerprint> fingerprints;
    ProjectArchiveFile workspace;
    workspace.archivePath = WorkspaceName;
    workspace.bytes = workspaceBytes;
    workspace.inMemory = true;
    if (!AddFile(zip, workspace, static_cast<quint64>(workspaceBytes.size()), records, fingerprints, control, error)) return false;
    for (const auto& entry : files)
        if (!AddFile(zip, entry, plannedSizes.value(entry.archivePath), records, fingerprints, control, error)) return false;
    const QByteArray manifest = QJsonDocument(QJsonObject{
        {QStringLiteral("format"), QStringLiteral("nsktsh-project-archive")},
        {QStringLiteral("schema_version"), 1}, {QStringLiteral("storage_mode"), storageMode},
        {QStringLiteral("files"), records}}).toJson(QJsonDocument::Compact);
    if (manifest.size() > MaximumManifestBytes)
        return Fail(error, QStringLiteral("Project manifest exceeds its byte limit."));
    ProjectArchiveFile manifestEntry;
    manifestEntry.archivePath = ManifestName;
    manifestEntry.bytes = manifest;
    manifestEntry.inMemory = true;
    QJsonArray manifestRecordNotSelfBound;
    if (!AddFile(zip, manifestEntry, static_cast<quint64>(manifest.size()), manifestRecordNotSelfBound,
            fingerprints, control, error)) return false;
    if (!mz_zip_writer_finalize_archive(&zip.value) || io.failed)
        return Fail(error, control.isCancelled() ? QStringLiteral("Project save cancelled.")
            : io.diskReserveFailed
                ? QStringLiteral("Insufficient free space to save the project and preserve its 64 MiB reserve.")
                : QStringLiteral("Cannot finalize project archive within its resource limits."));
    zip.end();
    for (const auto& source : std::as_const(fingerprints))
        if (!Unchanged(source)) return Fail(error, QStringLiteral("Project input changed before archive publication: %1").arg(source.path));
    if (control.isCancelled()) return Fail(error, QStringLiteral("Project save cancelled."));
    destinationStorage.refresh();
    if (destinationStorage.bytesAvailable() < 0 || static_cast<quint64>(destinationStorage.bytesAvailable()) < ReserveBytes)
        return Fail(error, QStringLiteral("Project save would consume the required 64 MiB free-space reserve."));
    if (!archive.commit()) return Fail(error, archive.errorString());
    return true;
}
catch (const std::exception& exception)
{
    return Fail(error, QStringLiteral("Project save failed: %1").arg(QString::fromUtf8(exception.what())));
}
catch (...)
{
    return Fail(error, QStringLiteral("Project save failed while processing an input or resource limit."));
}

bool ProjectArchive::read(const QString& path, ProjectArchiveContents& output,
                          QString* error, const LoadControl& control, const QString& cacheBaseDirectory)
try
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectArchive", "Project open cancelled."));
    const QFileInfo sourceInfo(path);
    constexpr quint64 MaximumArchiveBytes = MaximumTotalBytes + static_cast<quint64>(MaximumManifestBytes) +
        static_cast<quint64>(MaximumFiles) * 2048U;
    if (Sensitive(path) || Sensitive(sourceInfo.canonicalFilePath()) || !sourceInfo.isFile() ||
        !NoLinkAncestors(path) || sourceInfo.size() <= 0 || static_cast<quint64>(sourceInfo.size()) > MaximumArchiveBytes)
        return Fail(error, QCoreApplication::translate("ProjectArchive", "Project archive is unavailable, unsafe or oversized."));
    QFile archive(path);
    if (!archive.open(QIODevice::ReadOnly))
        return Fail(error, QCoreApplication::translate("ProjectArchive", "Cannot open project archive %1: %2")
            .arg(path, archive.errorString()));
    const Fingerprint original{path, sourceInfo.size(), sourceInfo.lastModified(), sourceInfo.canonicalFilePath()};
    const QString archiveHash = HashExact(archive, static_cast<quint64>(original.size), control, QStringLiteral("project_archive_hash"));
    if (archiveHash.isEmpty() || !archive.seek(0))
        return Fail(error, control.isCancelled()
            ? QCoreApplication::translate("ProjectArchive", "Project open cancelled.")
            : QCoreApplication::translate("ProjectArchive", "Cannot read project archive."));
    DeviceIo io{&archive, &control, QStringLiteral("project_archive_read"), path};
    io.readLimit = static_cast<quint64>(original.size);
    Zip zip;
    zip.value.m_pIO_opaque = &io;
    zip.value.m_pRead = DeviceRead;
    if (!mz_zip_reader_init(&zip.value, static_cast<mz_uint64>(original.size), 0))
        return Fail(error, control.isCancelled() ? QCoreApplication::translate("ProjectArchive", "Project open cancelled.")
            : QCoreApplication::translate("ProjectArchive",
                "Project ZIP headers are corrupt or exceed the bounded allocation budget."));
    zip.initialized = true;
    const mz_uint count = mz_zip_reader_get_num_files(&zip.value);
    if (count < 2U || count > static_cast<mz_uint>(MaximumFiles))
        return Fail(error, QCoreApplication::translate("ProjectArchive", "Project archive file count exceeds supported limits."));
    struct Entry { mz_uint index; quint64 size; };
    QMap<QString, Entry> entries;
    QSet<QString> names;
    QSet<QString> directories;
    quint64 total = 0;
    for (mz_uint i = 0; i < count; ++i) {
        if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectArchive", "Project open cancelled."));
        mz_zip_archive_file_stat stat{};
        const mz_uint nameBytes = mz_zip_reader_get_filename(&zip.value, i, nullptr, 0);
        if (!mz_zip_reader_file_stat(&zip.value, i, &stat) || nameBytes < 2 ||
            nameBytes > MZ_ZIP_MAX_ARCHIVE_FILENAME_SIZE || stat.m_is_directory || stat.m_is_encrypted ||
            !stat.m_is_supported || ((stat.m_external_attr >> 16U) & 0170000U) == 0120000U ||
            (stat.m_external_attr & (0x10U | 0x400U)) != 0)
            return Fail(error, QCoreApplication::translate("ProjectArchive",
                "Project archive contains unsupported file metadata."));
        const QByteArray raw(stat.m_filename);
        const QString name = QString::fromUtf8(raw);
        if (nameBytes != static_cast<mz_uint>(raw.size() + 1) || name.toUtf8() != raw ||
            !InsertName(names, directories, name) ||
            !mz_zip_validate_file(&zip.value, i, MZ_ZIP_FLAG_VALIDATE_HEADERS_ONLY))
            return Fail(error, QCoreApplication::translate("ProjectArchive",
                "Project archive contains an unsafe, ambiguous or inconsistent path."));
        const quint64 limit = name == ManifestName ? static_cast<quint64>(MaximumManifestBytes)
            : name == WorkspaceName ? static_cast<quint64>(WorkspaceDocument::MaximumDocumentBytes) : MaximumFileBytes;
        if (stat.m_uncomp_size > limit || stat.m_uncomp_size > MaximumTotalBytes - total)
            return Fail(error, QCoreApplication::translate("ProjectArchive",
                "Project archive exceeds the declared uncompressed byte limits."));
        total += stat.m_uncomp_size;
        entries.insert(name, {i, stat.m_uncomp_size});
    }
    if (!entries.contains(ManifestName) || !entries.contains(WorkspaceName))
        return Fail(error, QCoreApplication::translate("ProjectArchive", "Project archive is missing its manifest or workspace."));
    ExtractIo manifestIo;
    manifestIo.expected = entries.value(ManifestName).size;
    manifestIo.control = &control;
    manifestIo.name = ManifestName;
    manifestIo.retain = true;
    if (!mz_zip_reader_extract_to_callback(&zip.value, entries.value(ManifestName).index, ExtractWrite, &manifestIo, 0) ||
        manifestIo.failed || manifestIo.consumed != manifestIo.expected)
        return Fail(error, control.isCancelled()
            ? QCoreApplication::translate("ProjectArchive", "Project open cancelled.")
            : QCoreApplication::translate("ProjectArchive", "Project manifest CRC or decompression verification failed."));
    QJsonParseError parseError;
    const QJsonDocument manifestDocument = QJsonDocument::fromJson(manifestIo.bytes, &parseError);
    const QJsonObject manifest = manifestDocument.object();
    quint64 version = 0;
    if (parseError.error != QJsonParseError::NoError || !manifestDocument.isObject() ||
        manifestDocument.toJson(QJsonDocument::Compact) != manifestIo.bytes ||
        !Keys(manifest, {QStringLiteral("format"), QStringLiteral("schema_version"), QStringLiteral("storage_mode"), QStringLiteral("files")}) ||
        manifest.value(QStringLiteral("format")).toString() != QStringLiteral("nsktsh-project-archive") ||
        !Unsigned(manifest.value(QStringLiteral("schema_version")), 1, version) || version != 1 ||
        !Mode(manifest.value(QStringLiteral("storage_mode")).toString()) || !manifest.value(QStringLiteral("files")).isArray())
        return Fail(error, QCoreApplication::translate("ProjectArchive",
            "Project manifest format, version or storage mode is unsupported."));
    const QJsonArray records = manifest.value(QStringLiteral("files")).toArray();
    if (records.size() != static_cast<qsizetype>(count - 1U))
        return Fail(error, QCoreApplication::translate("ProjectArchive",
            "Project manifest does not bind every archive file exactly once."));
    QMap<QString, QString> hashes;
    for (const auto& value : records) {
        const QJsonObject record = value.toObject();
        const QString name = record.value(QStringLiteral("path")).toString();
        const QString sha = record.value(QStringLiteral("sha256")).toString();
        quint64 size = 0;
        if (!value.isObject() || !Keys(record, {QStringLiteral("path"), QStringLiteral("size_bytes"), QStringLiteral("sha256")}) ||
            name == ManifestName || !entries.contains(name) || hashes.contains(name) || !Digest(sha) ||
            !Unsigned(record.value(QStringLiteral("size_bytes")), MaximumFileBytes, size) || size != entries.value(name).size)
            return Fail(error, QCoreApplication::translate("ProjectArchive",
                "Project manifest contains an invalid or ambiguous file binding."));
        hashes.insert(name, sha);
    }
    QString cacheBase = cacheBaseDirectory;
    if (cacheBase.isEmpty()) cacheBase = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(QStringLiteral("project-mounts"));
    cacheBase = QFileInfo(cacheBase).absoluteFilePath();
    if (!WritableLocation(cacheBase) || !QDir().mkpath(cacheBase) || !NoLinkAncestors(cacheBase))
        return Fail(error, QCoreApplication::translate("ProjectArchive",
            "Persistent project cache directory is unavailable or unsafe."));
    ProjectMountLease mountLease;
    if (!ProjectMountStore::beginPrivate(cacheBase, archiveHash, original.size,
            total + static_cast<quint64>(manifestIo.bytes.size()), QStringLiteral("zip64"),
            mountLease, error, control)) return false;
    const QDir staging(mountLease->rootDirectory());
    QByteArray workspace;
    for (auto entry = entries.cbegin(); entry != entries.cend(); ++entry) {
        if (entry.key() == ManifestName) continue;
        if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectArchive", "Project open cancelled."));
        if (!ParentDirectories(staging.path(), entry.key()))
            return Fail(error, QCoreApplication::translate("ProjectArchive", "Cannot create a confined project asset directory."));
        QFile file(QDir(staging.path()).filePath(entry.key()));
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return Fail(error, QCoreApplication::translate("ProjectArchive", "Cannot extract project asset %1: %2")
                .arg(entry.key(), file.errorString()));
        ExtractIo extract;
        extract.file = &file;
        extract.expected = entry->size;
        extract.control = &control;
        extract.name = entry.key();
        extract.retain = entry.key() == WorkspaceName;
        if (!mz_zip_reader_extract_to_callback(&zip.value, entry->index, ExtractWrite, &extract, 0) ||
            extract.failed || extract.consumed != entry->size || !FlushExtracted(file, extract.diskReserveFailed) ||
            QString::fromLatin1(extract.hash.result().toHex()) != hashes.value(entry.key()))
            return Fail(error, control.isCancelled() ? QCoreApplication::translate("ProjectArchive", "Project open cancelled.")
                : extract.diskReserveFailed
                    ? QCoreApplication::translate("ProjectArchive",
                        "Insufficient free space to extract the project and preserve its 64 MiB reserve.")
                    : QCoreApplication::translate("ProjectArchive",
                        "Project asset CRC, size or SHA-256 verification failed: %1").arg(entry.key()));
        file.close();
        if (extract.retain) workspace = std::move(extract.bytes);
    }
    zip.end();
    if (!archive.seek(0) || HashExact(archive, static_cast<quint64>(original.size), control,
            QStringLiteral("project_archive_verify_source")) != archiveHash ||
        !Unchanged(original) || io.failed || workspace.isEmpty())
        return Fail(error, control.isCancelled() ? QCoreApplication::translate("ProjectArchive", "Project open cancelled.")
            : QCoreApplication::translate("ProjectArchive", "Project archive changed during loading."));
    QFile manifestCopy(QDir(staging.path()).filePath(ManifestName));
    if (!manifestCopy.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return Fail(error, QCoreApplication::translate("ProjectArchive", "Cannot retain the verified project manifest."));
    ExtractIo retained;
    retained.file = &manifestCopy;
    retained.expected = static_cast<quint64>(manifestIo.bytes.size());
    retained.control = &control;
    retained.name = ManifestName;
    if (ExtractWrite(&retained, 0, manifestIo.bytes.constData(), static_cast<size_t>(manifestIo.bytes.size())) !=
            static_cast<size_t>(manifestIo.bytes.size()) ||
        !FlushExtracted(manifestCopy, retained.diskReserveFailed))
        return Fail(error, control.isCancelled() ? QCoreApplication::translate("ProjectArchive", "Project open cancelled.")
            : retained.diskReserveFailed
                ? QCoreApplication::translate("ProjectArchive",
                    "Insufficient free space to retain the project manifest and preserve its 64 MiB reserve.")
                : QCoreApplication::translate("ProjectArchive", "Cannot retain the verified project manifest."));
    manifestCopy.close();
    if (control.isCancelled()) return Fail(error, QCoreApplication::translate("ProjectArchive", "Project open cancelled."));
    if (!HasDiskReserve(staging.path()))
        return Fail(error, QCoreApplication::translate("ProjectArchive",
            "Insufficient free space to publish the project mount and preserve its 64 MiB reserve."));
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
    return Fail(error, QCoreApplication::translate("ProjectArchive",
        "Project open failed: %1").arg(QString::fromUtf8(exception.what())));
}
catch (...)
{
    return Fail(error, QCoreApplication::translate("ProjectArchive",
        "Project open failed while processing archive metadata or resource limits."));
}
