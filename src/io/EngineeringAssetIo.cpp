#include "EngineeringAssetIo.h"
#include "model/BuildingLoadSeries.h"
#include "model/ProjectAssetPromotion.h"
#include "model/TerminalRunManifest.h"
#include "model/StrictEngineeringJson.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QThread>
#include <QRegularExpression>
#include <algorithm>
#include <vector>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
bool fail(QString* error, const QString& reason) { if (error) *error = reason; return false; }
QString sha(const QByteArray& bytes)
{ return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()); }
bool worker(QString* error)
{ return (!QCoreApplication::instance() || QThread::currentThread() != QCoreApplication::instance()->thread()) || fail(error, QStringLiteral("Engineering data IO requires a worker thread.")); }
#ifdef Q_OS_WIN
struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE item = INVALID_HANDLE_VALUE) : value(item) {}
    ~Handle() { if (valid()) CloseHandle(value); }
    Handle(const Handle&) = delete; Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(other.value) { other.value = INVALID_HANDLE_VALUE; }
    bool valid() const { return value != INVALID_HANDLE_VALUE && value != nullptr; }
};
QString native(const QString& path) { return QStringLiteral("\\\\?\\") + QDir::toNativeSeparators(path); }
LPCWSTR wide(const QString& value) { return reinterpret_cast<LPCWSTR>(value.utf16()); }
bool fixedDrive(const QString& path, QString* error)
{
    if (path.size() > 4096 || !StrictEngineeringJson::wellFormedUtf16(path)) return fail(error, QStringLiteral("Engineering path text is invalid or too long."));
    for (const auto c : path) if (c.unicode() < 32 || c.unicode() == 127) return fail(error, QStringLiteral("Engineering paths cannot contain control characters."));
    const auto absolute = QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath()));
    if (absolute.size() < 3 || absolute[1] != ':' || absolute[2] != '/' ||
        GetDriveTypeW(wide(QDir::toNativeSeparators(absolute.first(3)))) != DRIVE_FIXED)
        return fail(error, QStringLiteral("Engineering IO currently requires Windows DRIVE_FIXED storage."));
    static const QRegularExpression device(QStringLiteral("\\A(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])\\z"));
    for (const auto& component : absolute.mid(3).split('/', Qt::SkipEmptyParts)) {
        if (component.contains(':') || component.endsWith('.') || component.endsWith(' ') || device.match(component.section('.', 0, 0).toUpper()).hasMatch())
            return fail(error, QStringLiteral("Engineering path contains an ambiguous/device component."));
        for (const auto c : component) if (QStringLiteral("<>\"|?*").contains(c)) return fail(error, QStringLiteral("Engineering path contains a reserved character."));
    }
    return true;
}
bool pins(const QString& input, bool directory, QString& absolute, std::vector<Handle>& held, QString* error)
{
    absolute = QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(input).absoluteFilePath()));
    if (!fixedDrive(absolute, error) || absolute.contains("//") || !ProjectAssetPromotion::validatePath(absolute, false, error))
        return fail(error, QStringLiteral("Engineering asset IO currently requires a safe Windows DRIVE_FIXED path."));
    const QString parent = directory ? absolute : QFileInfo(absolute).absolutePath();
    QString at = parent.first(3);
    const auto pin = [&](const QString& name) {
        const auto path = native(name);
        Handle handle(CreateFileW(wide(path), FILE_READ_ATTRIBUTES | FILE_TRAVERSE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!handle.valid() || !GetFileInformationByHandle(handle.value, &info) ||
            !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        held.emplace_back(std::move(handle)); return true;
    };
    if (!pin(at)) return fail(error, QStringLiteral("Cannot pin engineering source ancestry."));
    for (const auto& part : parent.mid(3).split('/', Qt::SkipEmptyParts)) {
        if (!at.endsWith('/')) at += '/'; at += part;
        if (!pin(at)) return fail(error, QStringLiteral("Engineering source ancestry changed or contains a reparse point."));
    }
    return true;
}
bool read(const QString& path, quint64 maximum, QByteArray& output, QString* error, const LoadControl& control)
{
    QString absolute; std::vector<Handle> held;
    if (!pins(path, false, absolute, held, error)) return false;
    const auto name = native(absolute);
    Handle file(CreateFileW(wide(name), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    BY_HANDLE_FILE_INFORMATION info{}; LARGE_INTEGER size{};
    if (!file.valid() || GetFileType(file.value) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(file.value, &info) || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        !GetFileSizeEx(file.value, &size) || size.QuadPart <= 0 || static_cast<quint64>(size.QuadPart) > maximum)
        return fail(error, QStringLiteral("Engineering input is missing, busy, unsafe or exceeds its byte bound."));
    QByteArray bytes(static_cast<qsizetype>(size.QuadPart), char(0)); qsizetype offset = 0;
    while (offset < bytes.size()) {
        if (control.isCancelled()) return fail(error, QStringLiteral("Engineering input read cancelled."));
        DWORD got = 0; const auto length = static_cast<DWORD>(std::min<qsizetype>(65536, bytes.size() - offset));
        if (!ReadFile(file.value, bytes.data() + offset, length, &got, nullptr) || got != length)
            return fail(error, QStringLiteral("Engineering input changed during its bounded read."));
        offset += got; control.report({"engineering-read", absolute, static_cast<quint64>(offset), static_cast<quint64>(bytes.size()), 0, 0});
    }
    char extra = 0; DWORD got = 0;
    if (!ReadFile(file.value, &extra, 1, &got, nullptr) || got || control.isCancelled()) return fail(error, QStringLiteral("Engineering input changed or was cancelled."));
    output = std::move(bytes); return true;
}
#endif
}

bool EngineeringAssetIo::readExact(const EngineeringAssetLocator& locator, quint64 maximum,
    QByteArray& output, QString* error, const LoadControl& control)
{
    if (!worker(error) || !locator.validate(maximum, error)) return false;
#ifdef Q_OS_WIN
    if (!fixedDrive(locator.path, error)) return false;
#endif
    ProjectMountLeaseSet lifetime;
    if (!ProjectMountStore::retainPaths({locator.path}, lifetime, error, control)) return false;
#ifdef Q_OS_WIN
    QByteArray bytes;
    if (!read(locator.path, locator.sizeBytes, bytes, error, control)) return false;
    if (static_cast<quint64>(bytes.size()) != locator.sizeBytes || sha(bytes) != locator.expectedSha256)
        return fail(error, QStringLiteral("Engineering input no longer matches its captured exact SHA/size. Repair or rebind it explicitly."));
    output = std::move(bytes); return true;
#else
    Q_UNUSED(output); return fail(error, QStringLiteral("Engineering asset IO is currently qualified for Windows fixed drives only."));
#endif
}
bool EngineeringAssetIo::readSelectedModel(const QString& path, QByteArray& output, QString* error, const LoadControl& control)
{
    if (!worker(error)) return false;
#ifdef Q_OS_WIN
    if (!fixedDrive(path, error)) return false;
#endif
    ProjectMountLeaseSet lifetime;
    if (!ProjectMountStore::retainPaths({path}, lifetime, error, control)) return false;
#ifdef Q_OS_WIN
    return read(path, StructuralModelAsset::MaximumBytes, output, error, control);
#else
    Q_UNUSED(output); return fail(error, QStringLiteral("Engineering asset IO is currently qualified for Windows fixed drives only."));
#endif
}
bool EngineeringAssetIo::storeInput(const QByteArray& bytes, const QString& leaf, const QString& cacheBase,
    EngineeringAssetLocator& output, ProjectMountLease& lifetime, QString* error, const LoadControl& control)
{
    const quint64 maximum = leaf == "structural-model.json" ? StructuralModelAsset::MaximumBytes : EngineeringDraft::MaximumSnapshotBytes;
    if (!worker(error) || bytes.isEmpty() || static_cast<quint64>(bytes.size()) > maximum ||
        (leaf != "structural-model.json" && leaf != "selected-loads.bin")) return fail(error, QStringLiteral("Owned engineering input has an invalid size or role."));
#ifdef Q_OS_WIN
    const QString cache = cacheBase.isEmpty() ? QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath("project-mounts") : cacheBase;
    if (!fixedDrive(cache, error)) return false;
    ProjectMountLease owned;
    if (!ProjectMountStore::beginPrivate(cache, sha(bytes), bytes.size(), static_cast<quint64>(bytes.size()), "engineering-input-v1", owned, error, control)) return false;
    QString root; std::vector<Handle> held;
    if (!pins(owned->rootDirectory(), true, root, held, error)) return false;
    const auto destination = QDir(root).filePath(leaf), name = native(destination);
    {
        Handle file(CreateFileW(wide(name), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file.valid()) return fail(error, QStringLiteral("Cannot create the new owned engineering input."));
        qsizetype offset = 0;
        while (offset < bytes.size()) {
            if (control.isCancelled()) return fail(error, QStringLiteral("Engineering input creation cancelled."));
            DWORD written = 0; const auto length = static_cast<DWORD>(std::min<qsizetype>(65536, bytes.size() - offset));
            if (!WriteFile(file.value, bytes.constData() + offset, length, &written, nullptr) || written != length)
                return fail(error, QStringLiteral("Cannot write the complete owned engineering input."));
            offset += written; control.report({"engineering-write", destination, static_cast<quint64>(offset), static_cast<quint64>(bytes.size()), 0, 0});
        }
        if (!FlushFileBuffers(file.value)) return fail(error, QStringLiteral("Cannot flush the owned engineering input."));
    }
    if (control.isCancelled() || !ProjectMountStore::publishVerified(owned, error, control)) return false;
    output = {destination, sha(bytes), static_cast<quint64>(bytes.size())}; lifetime = std::move(owned); return true;
#else
    Q_UNUSED(cacheBase); Q_UNUSED(output); Q_UNUSED(lifetime); Q_UNUSED(control);
    return fail(error, QStringLiteral("Engineering asset creation is currently qualified for Windows fixed drives only."));
#endif
}
std::shared_ptr<const EngineeringRecordedPackage> EngineeringAssetIo::openRecorded(const QString& directory,
    const QString& expectedRunId, const QString& expectedManifest, ProjectMountLeaseSet lifetime,
    QString* error, const LoadControl& control)
{
    if (!worker(error)) return {};
#ifdef Q_OS_WIN
    QString absolute; std::vector<Handle> held;
    if (!pins(directory, true, absolute, held, error)) return {};
    ProjectMountLeaseSet acquired;
    if (!ProjectMountStore::retainPaths({absolute}, acquired, error, control)) return {};
    lifetime.insert(lifetime.end(), acquired.begin(), acquired.end());
    const auto manifest = TerminalRunManifest::load(absolute, expectedRunId, ManifestVerification::VerifyArtifacts, control);
    if (!manifest.isValid() || !manifest.artifactsVerified() || (!expectedManifest.isEmpty() && expectedManifest != manifest.manifestSha256())) {
        fail(error, manifest.isValid() ? QStringLiteral("Recorded run manifest changed after selection.") : manifest.error()); return {};
    }
    auto series = std::make_shared<BuildingLoadSeries>();
    if (!series->load(manifest, error, {}, control) || !series->isLoaded()) return {};
    auto result = std::make_shared<EngineeringRecordedPackage>();
    for (const auto& artifact : manifest.artifacts()) {
        if (artifact.id == "building_geometry") result->geometryArtifactSha256 = artifact.sha256;
        if (artifact.id == "building_load_timeseries") result->loadsArtifactSha256 = artifact.sha256;
    }
    if (result->geometryArtifactSha256.isEmpty() || result->loadsArtifactSha256.isEmpty()) { fail(error, QStringLiteral("Recorded package has no admitted geometry/load artifacts.")); return {}; }
    result->directory = absolute; result->runId = manifest.runId(); result->manifestSha256 = manifest.manifestSha256();
    result->series = std::move(series); result->lifetime = std::move(lifetime); return result;
#else
    Q_UNUSED(directory); Q_UNUSED(expectedRunId); Q_UNUSED(expectedManifest); Q_UNUSED(lifetime); Q_UNUSED(control);
    fail(error, QStringLiteral("Engineering recorded-package IO is currently qualified for Windows fixed drives only.")); return {};
#endif
}
