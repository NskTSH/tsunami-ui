#include "ProjectStorage.h"
#include "WorkspaceScenarioStorage_p.h"
#include "NativeFilePath.h"
#include "ProjectAssetPromotion.h"
#include "Hdf5ProjectArchive.h"
#include "ScenarioDocument.h"
#include "TerminalRunManifest.h"

#include <QDir>
#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryDir>

#include <functional>
#include <utility>

bool HybridOverlayFormat::Decode(const QByteArray& bytes, const QString& path,
                                 QJsonObject& root, QString* error)
{
    QJsonParseError parse{};
    const auto document = QJsonDocument::fromJson(bytes, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) *error = QCoreApplication::translate("HybridOverlay", "%1 is not a JSON object.").arg(path);
        return false;
    }
    root = document.object();
    if (root.value(QStringLiteral("format")).toString() != QStringLiteral("nsktsh-hybrid-overlay") ||
        root.value(QStringLiteral("version")).toInt() != 1) {
        if (error) *error = QCoreApplication::translate("HybridOverlay",
            "%1 is not a version 1 computational mesh description.").arg(path);
        return false;
    }
    return true;
}

std::array<QString, 3> HybridOverlayFormat::TablePaths(const QJsonObject& mesh)
{
    std::array<QString, 3> names{
        mesh.value(QStringLiteral("nodes")).toString(),
        mesh.value(QStringLiteral("triangles")).toString(),
        mesh.value(QStringLiteral("element_values")).toString()};
    for (auto& name : names) name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return names;
}

namespace {

constexpr quint64 MaximumProjectFileBytes = 72ULL * 1024 * 1024 * 1024;
constexpr quint64 ProjectDiskReserve = 64ULL * 1024 * 1024;

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool DurableProjectDestination(const QString& absolutePath, QString* error)
{
    QString root;
    if (!ProjectAssetPromotion::validatePath(absolutePath, true, error) ||
        !ProjectMountStore::managedRoot(absolutePath, root, error)) return false;
    return root.isEmpty() || Fail(error, ProjectStorage::tr("Save the project outside its private workspace."));
}

QString PathKey(const QString& path)
{
#ifdef Q_OS_WIN
    return path.toCaseFolded();
#else
    return path;
#endif
}

QString Absolute(const QString& path, const QDir& base)
{
    return path.isEmpty() ? QString() : QDir::cleanPath(base.absoluteFilePath(path));
}

QString Identity(const QString& path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return PathKey(QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical));
}

bool SecretPath(const QString& path)
{
    const QString normalized = QDir::fromNativeSeparators(path).toLower();
    if (normalized.split('/').contains(QStringLiteral("secrets"))) return true;
    const QString name = QFileInfo(normalized).fileName();
    return name.startsWith(QStringLiteral(".env")) || name.endsWith(QStringLiteral(".pfx")) ||
        name.endsWith(QStringLiteral(".key")) || name.endsWith(QStringLiteral(".pem"));
}

bool NoSymlinkAncestors(const QString& path, QString* error)
{
    QString current = QFileInfo(path).absoluteFilePath();
    for (;;) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction())
            return Fail(error, ProjectStorage::tr("Project data must not traverse a symbolic link: %1").arg(path));
        const QString parent = info.absolutePath();
        if (parent == current) break;
        current = parent;
    }
    return true;
}

bool SafeSource(const QString& path, bool directory, QString* error)
{
    if (SecretPath(path)) return Fail(error, ProjectStorage::tr("Secret files cannot be included as project data."));
    if (!NoSymlinkAncestors(path, error)) return false;
    const QFileInfo info(path);
    if (!info.exists() || (directory ? !info.isDir() : !info.isFile()))
        return Fail(error, ProjectStorage::tr("Project data is unavailable: %1").arg(path));
    if (!directory && (info.size() < 0 || static_cast<quint64>(info.size()) > ProjectArchive::MaximumFileBytes))
        return Fail(error, ProjectStorage::tr("Project data exceeds the per-file size limit: %1").arg(path));
    return true;
}

bool ReadBounded(const QString& path, qint64 limit, QByteArray& bytes,
                 QString* error, const LoadControl& control)
{
    if (!SafeSource(path, false, error)) return false;
    QFile file(path);
    if (QFileInfo(path).size() > limit || !file.open(QIODevice::ReadOnly) ||
        !LoadIo::ReadDocument(file, limit, bytes, control, QStringLiteral("project_metadata_read")))
        return Fail(error, control.isCancelled() ? ProjectStorage::tr("Project storage cancelled.")
            : ProjectStorage::tr("Cannot read bounded project metadata: %1").arg(path));
    return true;
}

bool HashString(const QString& value)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-fA-F]{64}$"));
    return pattern.match(value).hasMatch();
}

bool PortableAbsolute(const QString& path)
{
    static const QRegularExpression drive(QStringLiteral("^[A-Za-z]:[/\\\\]"));
    return path.startsWith(QLatin1Char('/')) || path.startsWith(QStringLiteral("\\\\")) || drive.match(path).hasMatch();
}

QString HashBytes(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool HashExactFile(QFile& file, quint64 expectedBytes, QString& result,
                   QString* error, const LoadControl& control)
{
    if (expectedBytes > ProjectArchive::MaximumFileBytes || file.size() < 0 ||
        static_cast<quint64>(file.size()) != expectedBytes)
        return Fail(error, ProjectStorage::tr("Project dependency changed before hashing: %1").arg(file.fileName()));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    quint64 completed = 0;
    while (completed < expectedBytes) {
        if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
        const qint64 wanted = static_cast<qint64>(qMin<quint64>(
            static_cast<quint64>(LoadIo::ChunkBytes), expectedBytes - completed));
        const QByteArray bytes = file.read(wanted);
        if (bytes.isEmpty())
            return Fail(error, ProjectStorage::tr("Project dependency changed or could not be read: %1").arg(file.fileName()));
        hash.addData(bytes);
        completed += static_cast<quint64>(bytes.size());
        control.report({QStringLiteral("project_asset_hash"), file.fileName(), completed, expectedBytes, 0, 0});
        if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
    }
    // Probe only one extra byte. A file growing continuously must not keep the
    // collector hashing past the size admitted before the first read.
    if (!file.read(1).isEmpty() || file.error() != QFile::NoError || file.size() < 0 ||
        static_cast<quint64>(file.size()) != expectedBytes)
        return Fail(error, ProjectStorage::tr("Project dependency changed while hashing: %1").arg(file.fileName()));
    result = QString::fromLatin1(hash.result().toHex());
    return true;
}

QString ArchiveRelative(const QString& fromFile, const QString& target)
{
    // QDir::relativeFilePath expects an absolute target. Use a virtual root
    // so archive-relative paths never depend on the process working directory.
    const QDir root(QDir::rootPath());
    const QDir from(root.absoluteFilePath(QFileInfo(fromFile).path()));
    return from.relativeFilePath(root.absoluteFilePath(target));
}

bool SafeRelative(const QString& path)
{
    if (path.isEmpty() || !QDir::isRelativePath(path) || path.contains(':') || path.contains('\\')) return false;
    for (const auto& part : path.split('/'))
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String("..")) return false;
    return !SecretPath(path);
}

QString Confined(const QString& relative, const QDir& directory, QString* error)
{
    if (!SafeRelative(relative)) {
        Fail(error, ProjectStorage::tr("Project package contains an unsafe dependency path: %1").arg(relative));
        return {};
    }
    const QString absolute = QDir::cleanPath(directory.absoluteFilePath(relative));
    const QString prefix = directory.absolutePath() + QLatin1Char('/');
    if (!absolute.startsWith(prefix, Qt::CaseInsensitive) || !SafeSource(absolute, false, error)) return {};
    return absolute;
}

bool IsFileOverlay(const WorkspaceLayerData& layer)
{
    return layer.kind == WorkspaceLayerKind::MapOverlay && !layer.sourcePath.isEmpty() &&
        MapOverlayRole::IsHybrid(layer.datasetId);
}

struct OverlaySources
{
    QByteArray description;
    QStringList tables;
    qsizetype parentDirectories = 0;
};

bool ReadOverlaySources(const QString& path, OverlaySources& sources, QString* error,
                        const LoadControl& control)
{
    QJsonObject description;
    if (!ReadBounded(path, HybridOverlayFormat::MaximumDescriptionBytes, sources.description, error, control) ||
        !HybridOverlayFormat::Decode(sources.description, path, description, error)) return false;
    const auto mesh = description.value(QStringLiteral("mesh")).toObject();
    if (mesh.isEmpty()) return true;
    const auto names = HybridOverlayFormat::TablePaths(mesh);
    if (names[0].isEmpty() || names[1].isEmpty())
        return Fail(error, ProjectStorage::tr("The computational mesh has no node or triangle table: %1").arg(path));
    QSet<QString> usedPaths;
    for (const auto& name : names) {
        if (name.isEmpty()) continue;
        const QString relative = QDir::cleanPath(name);
        QStringView tail(relative);
        qsizetype parents = 0;
        while (tail.startsWith(QLatin1String("../"))) {
            tail = tail.sliced(3);
            ++parents;
        }
        if (!SafeRelative(tail.toString()))
            return Fail(error, ProjectStorage::tr("The computational mesh requires a portable relative table path: %1").arg(name));
        sources.parentDirectories = qMax(sources.parentDirectories, parents);
        if (sources.tables.contains(relative)) continue;
        const QString portableKey = relative.normalized(QString::NormalizationForm_C).toCaseFolded();
        if (usedPaths.contains(portableKey))
            return Fail(error, ProjectStorage::tr("The computational mesh has conflicting table paths: %1").arg(name));
        sources.tables.append(relative);
        usedPaths.insert(portableKey);
    }
    return true;
}

bool TransformPaths(WorkspaceDocument& document,
                    const std::function<QString(const QString&, bool)>& transform, QString* error)
{
    auto& execution = document.execution();
    execution.parameterFile = transform(execution.parameterFile, false);
    execution.bathymetryFile = transform(execution.bathymetryFile, false);
    execution.resultDirectory = transform(execution.resultDirectory, false);
    execution.simulatorExecutable = transform(execution.simulatorExecutable, true);
    auto models = document.models();
    for (auto& model : models) {
        model.bathymetryPath = model.id == document.currentModelId() ? execution.bathymetryFile : transform(model.bathymetryPath, false);
        auto& profile = model.runProfile;
        profile.solverLibraryPath = transform(profile.solverLibraryPath, true);
        if (!model.scenario) profile.canonicalConfigPath = transform(profile.canonicalConfigPath, false);
        profile.toolchain.configExecutable = transform(profile.toolchain.configExecutable, true);
        profile.toolchain.runnerExecutable = transform(profile.toolchain.runnerExecutable, true);
        profile.toolchain.backendExecutable = transform(profile.toolchain.backendExecutable, true);
        auto& draft = model.draft;
        for (const auto& key : {QStringLiteral("source_path"), QStringLiteral("prepared_manifest_path")}) {
            if (draft.domainPreparation.contains(key))
                draft.domainPreparation.insert(key, transform(draft.domainPreparation.value(key).toString(), false));
        }
        if (draft.engineering && !draft.engineering->visitAssetReferences(
                [&](QString& path, EngineeringAssetRole, const QString&, quint64) {
                    path = transform(path, false); return true;
                }, error)) return false;
        if (model.scenario) {
            auto& scenario = *model.scenario;
            if (!WorkspaceScenarioStorage::VisitNonRaster(scenario,
                    [&](const QString&, QString& path, const QString&) {
                        path = transform(path, false); return true;
                    }, error)) return false;
        }
    }
    const auto layers = document.layers();
    for (auto layer : layers) {
        layer.sourcePath = transform(layer.sourcePath, false);
        if (!document.upsertLayer(layer, error)) return false;
    }
    return document.replaceModels(std::move(models), error);
}

class Collector
{
public:
    Collector(const QString& sourceProject, const QString& destination, ProjectStorageMode mode,
              ProjectStoragePlan& plan, QString* error, const LoadControl& control)
        : sourceBase_(sourceProject.isEmpty() ? QDir::current() : QFileInfo(sourceProject).absoluteDir()),
          destinationBase_(QFileInfo(destination).absoluteDir()), destination_(QFileInfo(destination).absoluteFilePath()),
          mode_(mode), plan_(plan), error_(error), control_(control) {}

    QString absolute(const QString& path) const { return Absolute(path, sourceBase_); }

    bool collect(WorkspaceDocument& document)
    {
        if (!WorkspaceScenarioStorage::ValidateBoundAliases(document, sourceBase_, error_)) return false;
        for (const auto& model : document.models()) {
            if (model.scenario && !scenario(*model.scenario)) return false;
            const auto& profile = model.runProfile;
            if (!model.scenario && !profile.canonicalConfigPath.isEmpty()) {
                const QString path = absolute(profile.canonicalConfigPath);
                if (!canonical(path)) return false;
            }
        }
        // Typed original input bytes are admitted before untyped aliases. The
        // binding remains immutable; an ROI/prepared grid is a separate file.
        for (const auto& layer : document.layers()) if (layer.rasterSource) {
            const QString path = absolute(layer.sourcePath);
            if (!SafeSource(path, false, error_)) return false;
            const auto size = QFileInfo(path).size();
            if (size < 0 || static_cast<quint64>(size) != layer.rasterSource->encodedBytes)
                return Fail(error_, ProjectStorage::tr("Typed source encoded size differs from its captured project binding."));
            if (file(path, layer.rasterSource->sourceSha256).isEmpty()) return false;
        }
        const auto& execution = document.execution();
        for (const auto& model : document.models()) {
            if (model.draft.engineering) {
                auto inspected = *model.draft.engineering;
                if (!inspected.visitAssetReferences([&](QString& value, EngineeringAssetRole role,
                        const QString& hash, quint64 bytes) {
                        const QString path = absolute(value);
                        const QString key = Identity(path);
                        if (!paths_.contains(key) && bytes > ProjectArchive::MaximumTotalBytes - totalBytes_)
                            return Fail(error_, ProjectStorage::tr("Engineering dependencies exceed the existing64GiB archive total."));
                        if (!SafeSource(path, false, error_) ||
                            !WorkspaceScenarioStorage::VerifyEngineeringBytes(path, role, hash, bytes,
                                ProjectArchive::MaximumFileBytes, control_, error_,
                                [&] { return SafeSource(path, false, error_); })) return false;
                        return !file(path, hash, static_cast<qint64>(bytes)).isEmpty();
                    }, error_)) return false;
            }
            const auto& terrain = model.id == document.currentModelId() ? execution.bathymetryFile : model.bathymetryPath;
            if (!terrain.isEmpty() && file(absolute(terrain)).isEmpty()) return false;
            const auto& domain = model.draft.domainPreparation;
            const auto source = domain.value(QStringLiteral("source_path")).toString();
            const auto manifest = domain.value(QStringLiteral("prepared_manifest_path")).toString();
            if (!source.isEmpty() && file(absolute(source)).isEmpty()) return false;
            if (!manifest.isEmpty() && prepared(absolute(manifest), {}).isEmpty()) return false;
        }
        if ((mode_ == ProjectStorageMode::EmbeddedAll || mode_ == ProjectStorageMode::Hdf5EmbeddedAll) && !execution.resultDirectory.isEmpty() &&
            result(absolute(execution.resultDirectory)).isEmpty()) return false;
        for (const auto& layer : document.layers()) {
            if (control_.isCancelled()) return cancelled();
            if (layer.sourcePath.isEmpty() || layer.kind == WorkspaceLayerKind::Group ||
                layer.kind == WorkspaceLayerKind::Parameters || layer.kind == WorkspaceLayerKind::Annotation) continue;
            const QString path = absolute(layer.sourcePath);
            if (IsFileOverlay(layer)) {
                if (!overlay(path)) return false;
            } else if (layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame) {
                if ((mode_ == ProjectStorageMode::EmbeddedAll || mode_ == ProjectStorageMode::Hdf5EmbeddedAll) && result(path).isEmpty()) return false;
            } else if (file(path).isEmpty()) return false;
        }
        bool valid = true;
        if (!TransformPaths(document, [&](const QString& value, bool machine) {
                if (value.isEmpty()) return QString();
                const QString path = absolute(value);
                if (!notDestination(path)) { valid = false; return value; }
                if (machine) return path;
                const QString key = Identity(path);
                if (overlays_.contains(key)) return overlays_.value(key);
                if (paths_.contains(key)) return paths_.value(key);
                if (packages_.contains(key)) return packages_.value(key);
                return QStringLiteral("external:") + destinationBase_.relativeFilePath(path);
            }, error_)) return false;
        if (control_.isCancelled()) return cancelled();
        return valid;
    }

private:
    bool cancelled() { return Fail(error_, ProjectStorage::tr("Project storage cancelled.")); }

    bool notDestination(const QString& path)
    {
        return Identity(path) != Identity(destination_) ||
            Fail(error_, ProjectStorage::tr("The project destination would overwrite a referenced data file: %1").arg(path));
    }

    QString folder(const QString& kind)
    {
        return QStringLiteral("data/%1-%2").arg(kind).arg(++nextId_, 5, 10, QLatin1Char('0'));
    }

    QString basename(const QString& path) const
    {
        QString name = QFileInfo(path).fileName().normalized(QString::NormalizationForm_C);
        name.replace(QRegularExpression(QStringLiteral("[\\\\/:\\x00-\\x1f\\x7f]")), QStringLiteral("_"));
        while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) name.chop(1);
        static const QRegularExpression device(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
            QRegularExpression::CaseInsensitiveOption);
        if (name.isEmpty()) name = QStringLiteral("data");
        if (device.match(name).hasMatch()) name.prepend(QStringLiteral("data-"));
        if (name.toUtf8().size() > 180)
            name = QFileInfo(name).completeBaseName().left(32) + QLatin1Char('-') +
                HashBytes(path.toUtf8()).left(12) + QLatin1Char('.') + QFileInfo(name).suffix();
        return name;
    }

    bool admit(const QString& source, const QString& archivePath, const QString& expected = {},
               const QByteArray* memory = nullptr, bool prefer = false, qint64 capturedSize = -1)
    {
        if (control_.isCancelled()) return cancelled();
        if (!SafeRelative(archivePath) || !SafeSource(source, false, error_) || !notDestination(source)) return false;
        if (!expected.isEmpty() && !HashString(expected))
            return Fail(error_, ProjectStorage::tr("Project dependency has an invalid SHA-256: %1").arg(source));
        const QString key = Identity(source);
        const QString archiveKey = archivePath.toCaseFolded();
        const quint64 size = static_cast<quint64>(memory ? memory->size()
            : capturedSize >= 0 ? capturedSize : QFileInfo(source).size());
        if (!archivePaths_.contains(archiveKey) &&
            (plan_.files.size() >= ProjectArchive::MaximumFiles - 2 || size > ProjectArchive::MaximumTotalBytes - totalBytes_))
            return Fail(error_, ProjectStorage::tr("Project dependencies exceed the archive resource limits."));
        QString hash;
        if (memory) hash = HashBytes(*memory);
        else {
            QFile input(source);
            if (!input.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return Fail(error_, input.errorString());
            if (!HashExactFile(input, size, hash, error_, control_)) return false;
        }
        if (!expected.isEmpty() && hash != expected.toLower())
            return Fail(error_, ProjectStorage::tr("Project dependency SHA-256 mismatch: %1").arg(source));
        if (hashes_.contains(key) && hashes_.value(key) != hash)
            return Fail(error_, ProjectStorage::tr("Project dependency changed while collecting: %1").arg(source));
        if (sizes_.contains(key) && sizes_.value(key) != size)
            return Fail(error_, ProjectStorage::tr("Project dependency changed encoded size while collecting."));
        hashes_.insert(key, hash); sizes_.insert(key, size);
        if (archivePaths_.contains(archiveKey)) {
            if (archivePaths_.value(archiveKey) != key)
                return Fail(error_, ProjectStorage::tr("Project archive dependency paths collide: %1").arg(archivePath));
            return true;
        }
        if (plan_.files.size() >= ProjectArchive::MaximumFiles - 2 || size > ProjectArchive::MaximumTotalBytes - totalBytes_)
            return Fail(error_, ProjectStorage::tr("Project dependencies exceed the archive resource limits."));
        totalBytes_ += size;
        ProjectArchiveFile entry;
        entry.archivePath = archivePath;
        entry.sourcePath = memory ? QString() : source;
        entry.bytes = memory ? *memory : QByteArray();
        entry.inMemory = memory != nullptr;
        entry.expectedSha256 = hash;
        plan_.files.append(std::move(entry));
        archivePaths_.insert(archiveKey, key);
        if (prefer || !paths_.contains(key)) paths_.insert(key, archivePath);
        return true;
    }

    QString file(const QString& source, const QString& expected = {}, qint64 capturedSize = -1)
    {
        const QString key = Identity(source);
        if (paths_.contains(key)) {
            if (capturedSize >= 0 && (!sizes_.contains(key) || sizes_.value(key) != static_cast<quint64>(capturedSize))) {
                Fail(error_, ProjectStorage::tr("Engineering dependency encoded size contradicts an already collected file.")); return {};
            }
            if (!expected.isEmpty() && (!HashString(expected) || hashes_.value(key) != expected.toLower())) {
                Fail(error_, ProjectStorage::tr("Project dependency SHA-256 mismatch: %1").arg(source));
                return {};
            }
            return paths_.value(key);
        }
        const QString name = folder(QStringLiteral("input")) + QLatin1Char('/') + basename(source);
        return admit(source, name, expected, nullptr, false, capturedSize) ? name : QString();
    }

    bool overlay(const QString& source)
    {
        const QString key = Identity(source);
        if (overlays_.contains(key)) return true;
        OverlaySources sources;
        if (!ReadOverlaySources(source, sources, error_, control_)) return false;
        const QDir original = QFileInfo(source).absoluteDir();
        // Keep real ancestor names when a table uses "..". Invented names
        // could collide with a sibling table or change how two paths alias.
        QDir ancestor = original;
        QStringList relativeDirectory;
        for (qsizetype i = 0; i < sources.parentDirectories; ++i) {
            const QString name = ancestor.dirName();
            if (!SafeRelative(name) || !ancestor.cdUp())
                return Fail(error_, ProjectStorage::tr("Cannot preserve the computational mesh directory layout: %1").arg(source));
            relativeDirectory.prepend(name);
        }
        relativeDirectory.prepend(folder(QStringLiteral("overlay")));
        const QString directory = relativeDirectory.join(QLatin1Char('/'));
        for (const auto& relative : sources.tables) {
            const QString table = Absolute(relative, original);
            const QString entry = QDir::cleanPath(directory + QLatin1Char('/') + relative);
            const qint64 size = QFileInfo(table).size();
            if (size > HybridOverlayFormat::MaximumTableBytes)
                return Fail(error_, ProjectStorage::tr("The computational mesh table exceeds the size limit: %1").arg(table));
            if (!admit(table, entry, {}, nullptr, false, size)) return false;
        }
        // Verify that the exact description whose references were collected
        // is the file subsequently streamed into the archive.
        const QString description = directory + QLatin1Char('/') + basename(source);
        if (!admit(source, description, HashBytes(sources.description))) return false;
        overlays_.insert(key, description);
        return true;
    }

    QString prepared(const QString& source, const QString& expected)
    {
        const QString key = Identity(source);
        if (prepared_.contains(key)) return file(source, expected);
        if (!expected.isEmpty() && !HashString(expected)) {
            Fail(error_, ProjectStorage::tr("Project dependency has an invalid SHA-256: %1").arg(source));
            return {};
        }
        QByteArray bytes;
        if (!ReadBounded(source, ProjectArchive::MaximumManifestBytes, bytes, error_, control_)) return {};
        const QString capturedHash = HashBytes(bytes);
        if (!expected.isEmpty() && capturedHash != expected.toLower()) {
            Fail(error_, ProjectStorage::tr("Project dependency SHA-256 mismatch: %1").arg(source));
            return {};
        }
        QJsonParseError parseError;
        const auto json = QJsonDocument::fromJson(bytes, &parseError);
        const auto manifest = json.object();
        const auto version = manifest.value(QStringLiteral("schema_version"));
        if (parseError.error != QJsonParseError::NoError || !json.isObject() ||
            (version != QJsonValue(1) && version != QJsonValue(2)) ||
            manifest.value(QStringLiteral("kind")).toString() != QLatin1String("nsktsh-prepared-domain")) {
            Fail(error_, ProjectStorage::tr("Cannot include an unsupported prepared-domain package."));
            return {};
        }
        const QString prefix = folder(QStringLiteral("prepared"));
        const QDir directory = QFileInfo(source).absoluteDir();
        QList<QJsonObject> records{manifest.value(QStringLiteral("grid")).toObject()};
        const auto hierarchy = manifest.value(QStringLiteral("hierarchy"));
        if (!hierarchy.isUndefined() && !hierarchy.isNull()) {
            const auto levels = hierarchy.toObject().value(QStringLiteral("levels"));
            if (!hierarchy.isObject() || !levels.isArray() || levels.toArray().size() > 31) {
                Fail(error_, ProjectStorage::tr("Prepared-domain hierarchy dependency list is invalid."));
                return {};
            }
            for (const auto& level : levels.toArray()) records.append(level.toObject().value(QStringLiteral("grid")).toObject());
        }
        const auto mesh = manifest.value(QStringLiteral("mesh"));
        if (!mesh.isUndefined() && !mesh.isNull()) records.append(mesh.toObject());
        for (const auto& record : records) {
            const QString relative = record.value(QStringLiteral("path")).toString();
            const QString hash = record.value(QStringLiteral("sha256")).toString();
            const QString path = Confined(relative, directory, error_);
            if (path.isEmpty() || !HashString(hash) || !admit(path, prefix + QLatin1Char('/') + relative, hash, nullptr, true)) {
                if (path.isEmpty() || !HashString(hash)) Fail(error_, ProjectStorage::tr("Prepared-domain dependency binding is invalid."));
                return {};
            }
        }
        const QString archivePath = prefix + QLatin1Char('/') + basename(source);
        // This manifest is unchanged by relocation. Retain its file reference,
        // not its potentially multi-MiB JSON. Admission re-hashes exactly the
        // parsed byte count, and the archive writer rechecks the captured SHA.
        if (!admit(source, archivePath, capturedHash, nullptr, true, bytes.size())) return {};
        prepared_.insert(key);
        return archivePath;
    }

    bool scenario(const WorkspaceScenarioDraft& authored)
    {
        auto inspected = authored;
        // Reserve prepared sibling layouts before generic aliases. The shared
        // scenario itself stays in Workspace; no synthetic config file exists.
        if (!WorkspaceScenarioStorage::VisitNonRaster(inspected,
                [&](const QString& role, QString& path, const QString& hash) {
                    return role != QStringLiteral("prepared_domain") ||
                        !prepared(absolute(path), hash).isEmpty();
                }, error_)) return false;
        return WorkspaceScenarioStorage::VisitNonRaster(inspected,
            [&](const QString&, QString& path, const QString& hash) {
                return !file(absolute(path), hash).isEmpty();
            }, error_);
    }

    bool canonical(const QString& source)
    {
        QByteArray bytes;
        if (!ReadBounded(source, WorkspaceDocument::MaximumDocumentBytes, bytes, error_, control_)) return false;
        QJsonParseError parseError;
        const auto json = QJsonDocument::fromJson(bytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !json.isObject())
            return Fail(error_, ProjectStorage::tr("Cannot include invalid RunConfig JSON."));
        const QString structure = ScenarioDocument::validateStructure(json.object());
        if (!structure.isEmpty()) return Fail(error_, structure);
        auto configuration = ScenarioDocument::resolveInputPaths(json.object(), QFileInfo(source).absolutePath());
        auto inputs = configuration.value(QStringLiteral("inputs")).toArray();
        // Packages reserve their relative sibling layout before generic inputs
        // are assigned, so mesh/grid aliases reuse the same archived files.
        for (const auto& value : inputs) {
            const auto input = value.toObject();
            if (input.value(QStringLiteral("role")).toString() == QLatin1String("prepared_domain") &&
                prepared(input.value(QStringLiteral("path")).toString(), input.value(QStringLiteral("sha256")).toString()).isEmpty()) return false;
        }
        const QString archivePath = folder(QStringLiteral("scenario")) + QLatin1Char('/') + basename(source);
        for (qsizetype i = 0; i < inputs.size(); ++i) {
            if (!inputs.at(i).isObject()) return Fail(error_, ProjectStorage::tr("RunConfig input must be an object."));
            auto input = inputs.at(i).toObject();
            const QString path = input.value(QStringLiteral("path")).toString();
            if (path.isEmpty() || Identity(path) == Identity(source))
                return Fail(error_, ProjectStorage::tr("RunConfig input is missing or refers to its own configuration."));
            const QString archived = file(path, input.value(QStringLiteral("sha256")).toString());
            if (archived.isEmpty()) return false;
            input.insert(QStringLiteral("path"), ArchiveRelative(archivePath, archived));
            inputs[i] = input;
        }
        configuration.insert(QStringLiteral("inputs"), inputs);
        auto coastal = configuration.value(QStringLiteral("coastal_data")).toObject();
        const auto alias = [&](QJsonObject& record) {
            const QString path = record.value(QStringLiteral("path")).toString();
            if (path.isEmpty()) return true;
            const QString key = Identity(path);
            const QString declared = record.value(QStringLiteral("sha256")).toString();
            if (!paths_.contains(key) || (!declared.isEmpty() && hashes_.value(key) != declared.toLower()))
                return Fail(error_, ProjectStorage::tr("RunConfig alias does not match a registered input: %1").arg(path));
            record.insert(QStringLiteral("path"), ArchiveRelative(archivePath, paths_.value(key)));
            return true;
        };
        for (const auto* role : {"topobathymetry", "roughness", "structures"}) {
            const QString key = QLatin1String(role);
            auto raster = coastal.value(key).toObject();
            if (!raster.value(QStringLiteral("asset")).isObject()) continue;
            auto asset = raster.value(QStringLiteral("asset")).toObject();
            if (!alias(asset)) return false;
            raster.insert(QStringLiteral("asset"), asset);
            coastal.insert(key, raster);
        }
        auto transformations = coastal.value(QStringLiteral("vertical_datum_transformations")).toArray();
        for (qsizetype i = 0; i < transformations.size(); ++i) {
            auto transformation = transformations.at(i).toObject();
            auto report = transformation.value(QStringLiteral("report")).toObject();
            const QString path = report.value(QStringLiteral("path")).toString();
            if (!path.isEmpty()) {
                // A datum report is its own InputAsset in the native contract;
                // unlike raster aliases it need not also appear in inputs[].
                const QString archived = file(path, report.value(QStringLiteral("sha256")).toString());
                if (archived.isEmpty()) return false;
                report.insert(QStringLiteral("path"), ArchiveRelative(archivePath, archived));
            }
            if (!report.isEmpty()) transformation.insert(QStringLiteral("report"), report);
            transformations[i] = transformation;
        }
        if (!coastal.isEmpty()) {
            if (coastal.contains(QStringLiteral("vertical_datum_transformations")))
                coastal.insert(QStringLiteral("vertical_datum_transformations"), transformations);
            configuration.insert(QStringLiteral("coastal_data"), coastal);
        }
        const auto relocated = QJsonDocument(configuration).toJson(QJsonDocument::Indented);
        // Do not use admit(): the stored bytes intentionally differ from the
        // original RunConfig, while all referenced immutable inputs retain SHA.
        if (!notDestination(source)) return false;
        if (plan_.files.size() >= ProjectArchive::MaximumFiles - 2 ||
            static_cast<quint64>(relocated.size()) > ProjectArchive::MaximumTotalBytes - totalBytes_)
            return Fail(error_, ProjectStorage::tr("Project dependencies exceed the archive resource limits."));
        ProjectArchiveFile entry;
        entry.archivePath = archivePath;
        entry.bytes = relocated;
        entry.inMemory = true;
        entry.expectedSha256 = HashBytes(relocated);
        plan_.files.append(std::move(entry));
        paths_.insert(Identity(source), archivePath);
        totalBytes_ += static_cast<quint64>(relocated.size());
        return true;
    }

    QString result(const QString& source)
    {
        const QString key = Identity(source);
        if (packages_.contains(key)) return packages_.value(key);
        if (!SafeSource(source, true, error_)) return {};
        const QString manifestPath = QDir(source).filePath(QStringLiteral("run_manifest.json"));
        QByteArray bytes;
        if (!ReadBounded(manifestPath, TerminalRunManifest::MaximumDocumentBytes, bytes, error_, control_)) return {};
        const QString capturedHash = HashBytes(bytes);
        // ContractOnly avoids opening an arbitrary artifact before our explicit
        // no-secret/no-symlink checks. Each admitted artifact is hashed below.
        const auto manifest = TerminalRunManifest::load(source, {}, ManifestVerification::ContractOnly, control_);
        if (!manifest.isValid() || !manifest.succeeded()) {
            Fail(error_, manifest.error().isEmpty() ? ProjectStorage::tr("Only completed result packages can be embedded.") : manifest.error());
            return {};
        }
        if (manifest.manifestSha256() != capturedHash) {
            Fail(error_, ProjectStorage::tr("Result manifest changed while collecting project data."));
            return {};
        }
        const auto raw = QJsonDocument::fromJson(bytes).object();
        const auto records = raw.value(QStringLiteral("artifacts")).toArray();
        if (records.size() != manifest.artifacts().size() || raw.value(QStringLiteral("run_id")).toString() != manifest.runId() ||
            raw.value(QStringLiteral("terminal_outcome")).toObject().value(QStringLiteral("status")).toString() != manifest.status()) {
            Fail(error_, ProjectStorage::tr("Result manifest changed while collecting project data."));
            return {};
        }
        const QString prefix = folder(QStringLiteral("result"));
        for (qsizetype i = 0; i < records.size(); ++i) {
            const auto record = records.at(i).toObject();
            const auto& artifact = manifest.artifacts().at(i);
            if (record.value(QStringLiteral("id")).toString() != artifact.id ||
                record.value(QStringLiteral("path")).toString() != artifact.relativePath ||
                record.value(QStringLiteral("sha256")).toString() != artifact.sha256 ||
                record.value(QStringLiteral("size_bytes")).toDouble(-1) != static_cast<double>(artifact.sizeBytes)) {
                Fail(error_, ProjectStorage::tr("Result manifest changed while collecting project data."));
                return {};
            }
            const QString path = Confined(artifact.relativePath, QDir(source), error_);
            if (path.isEmpty() || !admit(path, prefix + QLatin1Char('/') + artifact.relativePath, artifact.sha256)) return {};
        }
        if (!admit(manifestPath, prefix + QStringLiteral("/run_manifest.json"), capturedHash, nullptr, false, bytes.size())) return {};
        packages_.insert(key, prefix);
        return prefix;
    }

    QDir sourceBase_;
    QDir destinationBase_;
    QString destination_;
    ProjectStorageMode mode_;
    ProjectStoragePlan& plan_;
    QString* error_;
    LoadControl control_;
    QHash<QString, QString> paths_;
    QHash<QString, QString> packages_;
    QHash<QString, QString> hashes_;
    QHash<QString, quint64> sizes_;
    QHash<QString, QString> archivePaths_;
    QSet<QString> prepared_;
    QHash<QString, QString> overlays_;
    quint64 totalBytes_ = 0;
    int nextId_ = 0;
};

} // namespace

bool ProjectFileRevision::isValid() const
{
    return !path.isEmpty() && size >= 0 && static_cast<quint64>(size) <= MaximumProjectFileBytes &&
        HashString(sha256);
}

bool ProjectStorage::sameFilePath(const QString& first, const QString& second)
{
    return !first.isEmpty() && !second.isEmpty() && Identity(first) == Identity(second);
}

bool ProjectStorage::captureRevision(const QString& path, ProjectFileRevision& output,
                                     QString* error, const LoadControl& control)
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
    if (SecretPath(path) || !NoSymlinkAncestors(path, error))
        return Fail(error, ProjectStorage::tr("Project revision source is unavailable or unsafe."));
    const QFileInfo before(path);
    if (!before.isFile() || before.size() < 0 || static_cast<quint64>(before.size()) > MaximumProjectFileBytes)
        return Fail(error, ProjectStorage::tr("Project revision source is missing or exceeds 72 GiB."));
    const qint64 expected = before.size();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return Fail(error, file.errorString());
    QCryptographicHash digest(QCryptographicHash::Sha256);
    qint64 completed = 0;
    while (completed < expected) {
        if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
        const qint64 wanted = qMin(LoadIo::ChunkBytes, expected - completed);
        const QByteArray bytes = file.read(wanted);
        if (bytes.size() != wanted) return Fail(error, ProjectStorage::tr("Project changed while checking its revision."));
        digest.addData(bytes);
        completed += bytes.size();
        control.report({QStringLiteral("project_revision_hash"), path,
            static_cast<quint64>(completed), static_cast<quint64>(expected), 0, 0});
    }
    const QFileInfo after(path);
    if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
    if (!file.read(1).isEmpty() || file.error() != QFile::NoError || file.size() != expected ||
        after.size() != expected || after.lastModified() != before.lastModified() ||
        after.canonicalFilePath() != before.canonicalFilePath() || !NoSymlinkAncestors(path, error))
        return Fail(error, ProjectStorage::tr("Project changed while checking its revision."));
    output = {QFileInfo(path).absoluteFilePath(), expected, QString::fromLatin1(digest.result().toHex())};
    return true;
}

namespace {
bool CheckRevision(const QString& destination, const ProjectFileRevision& expected,
                   QString* error, const LoadControl& control)
{
    ProjectFileRevision current;
    if (!ProjectStorage::captureRevision(destination, current, error, control)) {
        if (!control.isCancelled()) return Fail(error, ProjectStorage::tr(
            "Project changed on disk or is no longer available. Reopen it or save edits under another filename."));
        return false;
    }
    if (!ProjectStorage::sameFilePath(expected.path, destination) || current.size != expected.size ||
        current.sha256.compare(expected.sha256, Qt::CaseInsensitive) != 0)
        return Fail(error, ProjectStorage::tr("Project changed on disk. Reopen it or save edits under another filename."));
    return true;
}

bool CheckPublication(const QString& destination, const ProjectFileRevision& expected,
                      QString* error, const LoadControl& control)
{
    if (expected.isValid()) return CheckRevision(destination, expected, error, control);
    if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
    if (QFileInfo::exists(destination) || QFileInfo(destination).isSymLink())
        return Fail(error, ProjectStorage::tr("Project destination appeared during saving. Choose another filename or retry Save As."));
    return true;
}

bool WriteContainer(const ProjectStoragePlan& plan, const QString& destination,
                    QString* error, const LoadControl& control)
{
    if (plan.mode == ProjectStorageMode::Hdf5EmbeddedInputs || plan.mode == ProjectStorageMode::Hdf5EmbeddedAll)
        return Hdf5ProjectArchive::write(destination, plan.workspaceBytes, ProjectStorage::modeId(plan.mode), plan.files, error, control);
    return ProjectArchive::write(destination, plan.workspaceBytes, ProjectStorage::modeId(plan.mode), plan.files, error, control);
}

bool PublishContainer(const QString& staged, const QString& destination,
                      const ProjectFileRevision& expected, ProjectFileRevision* written,
                      QString* error, const LoadControl& control,
                      const std::shared_ptr<ProjectAssetPromotion>& promotion)
{
    QFile input(staged);
    QSaveFile output(destination);
    output.setDirectWriteFallback(false);
    if (!input.open(QIODevice::ReadOnly | QIODevice::Unbuffered) || !output.open(QIODevice::WriteOnly))
        return Fail(error, ProjectStorage::tr("Cannot publish the staged project atomically."));
    const qint64 expectedBytes = input.size();
    if (expectedBytes < 0 || static_cast<quint64>(expectedBytes) > MaximumProjectFileBytes)
        return Fail(error, ProjectStorage::tr("Staged project exceeds 72 GiB."));
    QCryptographicHash digest(QCryptographicHash::Sha256);
    qint64 completed = 0;
    while (completed < expectedBytes) {
        if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
        const qint64 wanted = qMin(LoadIo::ChunkBytes, expectedBytes - completed);
        QStorageInfo volume(QFileInfo(destination).absolutePath());
        volume.refresh();
        if (!volume.isValid() || !volume.isReady() || volume.bytesAvailable() < 0 ||
            static_cast<quint64>(volume.bytesAvailable()) < ProjectDiskReserve + static_cast<quint64>(wanted))
            return Fail(error, ProjectStorage::tr("Insufficient space to publish the project and preserve its disk reserve."));
        const QByteArray bytes = input.read(wanted);
        if (bytes.size() != wanted || output.write(bytes) != bytes.size())
            return Fail(error, ProjectStorage::tr("Cannot copy the staged project."));
        digest.addData(bytes);
        completed += bytes.size();
        control.report({QStringLiteral("project_save_publish"), destination,
            static_cast<quint64>(completed), static_cast<quint64>(expectedBytes), 0, 0});
    }
    if (!input.read(1).isEmpty() || input.error() != QFile::NoError || input.size() != expectedBytes)
        return Fail(error, ProjectStorage::tr("Staged project changed while being published."));
    if (!CheckPublication(destination, expected, error, control)) return false;
    QStorageInfo finalVolume(QFileInfo(destination).absolutePath());
    finalVolume.refresh();
    if (!finalVolume.isValid() || !finalVolume.isReady() || finalVolume.bytesAvailable() < 0 ||
        static_cast<quint64>(finalVolume.bytesAvailable()) < ProjectDiskReserve)
        return Fail(error, ProjectStorage::tr("Insufficient space to commit the project and preserve its disk reserve."));
    if (promotion) promotion->beginPublication();
    if (!output.commit()) return Fail(error, output.errorString());
    if (promotion) promotion->commit();
    if (written) *written = {QFileInfo(destination).absoluteFilePath(), expectedBytes,
        QString::fromLatin1(digest.result().toHex())};
    return true;
}
} // namespace

QString ProjectStorage::modeId(ProjectStorageMode mode)
{
    switch (mode) {
    case ProjectStorageMode::ExternalLinks: return QStringLiteral("external_links");
    case ProjectStorageMode::EmbeddedInputs:
    case ProjectStorageMode::Hdf5EmbeddedInputs: return QStringLiteral("embedded_inputs");
    case ProjectStorageMode::EmbeddedAll:
    case ProjectStorageMode::Hdf5EmbeddedAll: return QStringLiteral("embedded_all");
    }
    return {};
}

QStringList ProjectStorage::externalHybridOverlayLinks(const WorkspaceDocument& document,
    const QString& sourceProjectPath, const ProjectStorageMode mode)
{
    if (mode != ProjectStorageMode::ExternalLinks) return {};
    const QDir base = sourceProjectPath.isEmpty() ? QDir::current() : QFileInfo(sourceProjectPath).absoluteDir();
    QStringList links;
    QSet<QString> seen;
    for (const auto& layer : document.layers()) if (IsFileOverlay(layer)) {
        const QString path = Absolute(layer.sourcePath, base);
        const QString key = Identity(path);
        if (!seen.contains(key)) {
            links.append(path);
            seen.insert(key);
        }
    }
    return links;
}

bool ProjectStorage::retainDocumentSources(const WorkspaceDocument& document,
                                           const QString& sourceProjectPath,
                                           ProjectMountLeaseSet& output,
                                           QString* error, const LoadControl& control)
{
    if (error) error->clear();
    const QDir base = sourceProjectPath.isEmpty() ? QDir::current()
        : QFileInfo(sourceProjectPath).absoluteDir();
    QStringList paths;
    WorkspaceDocument inspected = document;
    if (!TransformPaths(inspected, [&](const QString& value, bool machine) {
            if (!machine && !value.isEmpty()) paths.append(Absolute(value, base));
            return value;
        }, error)) return false;
    if (paths.size() > ProjectArchive::MaximumFiles)
        return Fail(error, ProjectStorage::tr("Registered project source paths exceed the existing 20000-entry ownership bound."));
    ProjectMountLeaseSet candidate;
    // Protect the configuration file itself before reading its dependency list.
    if (!ProjectMountStore::retainPaths(paths, candidate, error, control)) return false;
    QSet<QString> checked;
    quint64 managedBytes = 0;
    for (const auto& model : document.models()) {
        const QString configured = model.runProfile.canonicalConfigPath;
        const QString configPath = configured.isEmpty() ? QString() : Absolute(configured, base);
        if (!model.scenario && !configPath.isEmpty() && QFileInfo(configPath).isFile()) {
            if (SecretPath(configPath) || !NoSymlinkAncestors(configPath, error))
                return Fail(error, ProjectStorage::tr("Project configuration reference is unsafe."));
            QByteArray bytes;
            QString readError;
            if (ReadBounded(configPath, WorkspaceDocument::MaximumDocumentBytes, bytes, &readError, control)) {
                QJsonParseError parseError;
                const auto json = QJsonDocument::fromJson(bytes, &parseError);
                // Broken ordinary external inputs remain repairable on Open. Valid
                // registered dependencies still need lifetime before async work.
                if (parseError.error == QJsonParseError::NoError && json.isObject()) {
                    const auto config = ScenarioDocument::resolveInputPaths(json.object(),
                        QFileInfo(configPath).absolutePath());
                    QStringList dependencies;
                    for (const auto& value : config.value(QStringLiteral("inputs")).toArray()) {
                        const QString path = value.toObject().value(QStringLiteral("path")).toString();
                        if (!path.isEmpty()) dependencies.append(path);
                    }
                    const auto coastal = config.value(QStringLiteral("coastal_data")).toObject();
                    for (const auto* name : {"topobathymetry", "roughness", "structures"}) {
                        const QString path = coastal.value(QLatin1String(name)).toObject()
                            .value(QStringLiteral("asset")).toObject().value(QStringLiteral("path")).toString();
                        if (!path.isEmpty()) dependencies.append(path);
                    }
                    for (const auto& value : coastal.value(QStringLiteral("vertical_datum_transformations")).toArray()) {
                        const QString path = value.toObject().value(QStringLiteral("report")).toObject()
                            .value(QStringLiteral("path")).toString();
                        if (!path.isEmpty()) dependencies.append(path);
                    }
                    if (dependencies.size() > ProjectArchive::MaximumFiles - paths.size())
                        return Fail(error, ProjectStorage::tr("Registered canonical source paths exceed the existing 20000-entry ownership bound."));
                    paths.append(dependencies);
                    ProjectMountLeaseSet additional;
                    if (!ProjectMountStore::retainPaths(dependencies, additional, error, control)) return false;
                    candidate.insert(candidate.end(), additional.begin(), additional.end());
                }
            } else if (control.isCancelled()) {
                return Fail(error, ProjectStorage::tr("Project source retention cancelled."));
            }
        }
        if (model.draft.engineering) {
            auto engineeringSources = *model.draft.engineering;
            if (!engineeringSources.visitAssetReferences([&](QString& value, EngineeringAssetRole role,
                    const QString& hash, quint64 bytes) {
                    const QString path = Absolute(value, base);
                    QString managed;
                    if (!ProjectMountStore::managedRoot(path, managed, error)) return false;
                    // Ordinary external locators can remain offline. A retained
                    // managed root cannot excuse a missing/changed concrete child.
                    if (managed.isEmpty()) return true;
                    const auto key = WorkspaceScenarioStorage::LocatorKey(path, base);
                    if (!checked.contains(key)) {
                        if (bytes > ProjectAssetPromotion::MaximumBytes - managedBytes)
                            return Fail(error, ProjectStorage::tr("Managed engineering references exceed the existing64GiB bound."));
                        managedBytes += bytes; checked.insert(key);
                    }
                    return SafeSource(path, false, error) &&
                        WorkspaceScenarioStorage::VerifyEngineeringBytes(path, role, hash, bytes,
                            ProjectAssetPromotion::MaximumBytes, control, error,
                            [&] { return SafeSource(path, false, error); });
                }, error)) return false;
        }
    }
    if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project source retention cancelled."));
    output = std::move(candidate);
    return true;
}

bool ProjectStorage::prepare(const WorkspaceDocument& document, const QString& sourceProjectPath,
                             const QString& destination, ProjectStorageMode mode,
                             ProjectStoragePlan& output, QString* error, const LoadControl& control)
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
    if (destination.trimmed().isEmpty() || modeId(mode).isEmpty()) return Fail(error, ProjectStorage::tr("Choose a project destination and storage mode."));
    const QString destinationAbsolute = QFileInfo(destination).absoluteFilePath();
    if (!DurableProjectDestination(destinationAbsolute, error)) return false;
    const QDir sourceBase = sourceProjectPath.isEmpty() ? QDir::current() : QFileInfo(sourceProjectPath).absoluteDir();
    if (!WorkspaceScenarioStorage::ValidateBoundAliases(document, sourceBase, error)) return false;
    WorkspaceDocument candidate = document;
    ProjectStoragePlan plan;
    plan.mode = mode;
    if (!retainDocumentSources(document, sourceProjectPath, plan.sourceLifetime, error, control)) return false;
    if (!ProjectAssetPromotion::prepareWorkspace(document, sourceProjectPath, destination,
            mode, candidate, plan.promotion, error, control)) return false;
    plan.publishedDocument = candidate;
    if (mode == ProjectStorageMode::ExternalLinks) {
        const QDir from = sourceProjectPath.isEmpty() ? QDir::current() : QFileInfo(sourceProjectPath).absoluteDir();
        const QDir to = QFileInfo(destination).absoluteDir();
        bool alias = false;
        if (!TransformPaths(candidate, [&](const QString& value, bool machine) {
                const QString absolute = Absolute(value, from);
                if (!absolute.isEmpty() && Identity(absolute) == Identity(destinationAbsolute)) alias = true;
                return absolute.isEmpty() ? QString() : machine ? absolute : to.relativeFilePath(absolute);
            }, error)) return false;
        if (alias) return Fail(error, ProjectStorage::tr("The project destination would overwrite a referenced data file."));
    } else {
        Collector collector(sourceProjectPath, destination, mode, plan, error, control);
        if (!collector.collect(candidate)) return false;
    }
    plan.workspaceBytes = candidate.encode(error);
    if (plan.workspaceBytes.isEmpty()) return false;
    if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
    output = std::move(plan);
    return true;
}

bool ProjectStorage::write(const ProjectStoragePlan& plan, const QString& destination,
                           QString* error, const LoadControl& control,
                           const ProjectFileRevision& expectedRevision,
                           ProjectFileRevision* writtenRevision)
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
    if (!DurableProjectDestination(QFileInfo(destination).absoluteFilePath(), error)) return false;
    if (plan.workspaceBytes.isEmpty() || plan.workspaceBytes.size() > WorkspaceDocument::MaximumDocumentBytes)
        return Fail(error, ProjectStorage::tr("Project workspace metadata is empty or oversized."));
    WorkspaceDocument checked;
    bool migrated = false;
    if (!WorkspaceDocument::decode(plan.workspaceBytes, &checked, &migrated, error)) return false;
    const QFileInfo target(destination);
    if (destination.isEmpty() || SecretPath(destination) || !NoSymlinkAncestors(destination, error) ||
        !target.absoluteDir().exists() || (target.exists() && !target.isFile()) || modeId(plan.mode).isEmpty())
        return Fail(error, ProjectStorage::tr("Project destination is unavailable or unsafe."));
    const bool supplied = !expectedRevision.path.isEmpty() || expectedRevision.size != -1 || !expectedRevision.sha256.isEmpty();
    if (supplied && (!expectedRevision.isValid() || !sameFilePath(expectedRevision.path, destination)))
        return Fail(error, ProjectStorage::tr("Project revision does not match its save destination."));
    // All callers, including explicit unguarded exports, cooperate on the same
    // destination. No waiting on the GUI thread, and no age-based lock stealing.
    const QString lockPath = target.absoluteDir().filePath(QStringLiteral(".nsktsh-project-save-%1.lock")
        .arg(HashBytes(Identity(destination).toUtf8())));
    if (!NoSymlinkAncestors(lockPath, error)) return false;
    QLockFile lock(NativeFilePath(lockPath));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) return Fail(error, ProjectStorage::tr("Another project save is active for this destination. Retry after it finishes."));
    ProjectFileRevision expected = expectedRevision;
    const bool guarded = supplied || writtenRevision || plan.promotion;
    if (supplied && !CheckRevision(destination, expected, error, control)) return false;
    // Save As intentionally replaces its explicitly selected destination, but
    // it still must not discard changes made after this save acquired the lock.
    if (guarded && !supplied && target.exists() && !captureRevision(destination, expected, error, control)) return false;
    if (plan.mode != ProjectStorageMode::ExternalLinks) {
        if (!guarded) return WriteContainer(plan, destination, error, control);
        for (const auto& entry : plan.files)
            if (!entry.inMemory && sameFilePath(entry.sourcePath, destination))
                return Fail(error, ProjectStorage::tr("Project input aliases its save destination."));
        // QTemporaryFile retains its native handle across close() on Windows;
        // a codec's QSaveFile cannot replace that reserved filename. Reserve a
        // private directory instead, then give the codec a fresh child path.
        QTemporaryDir staging(target.absoluteDir().filePath(QStringLiteral(".nsktsh-project-save-XXXXXX")));
        if (!staging.isValid()) return Fail(error, ProjectStorage::tr("Cannot create private project save staging."));
        const QString staged = staging.filePath(QStringLiteral("project.tsunamiproj"));
        if (!WriteContainer(plan, staged, error, control)) return false;
        return PublishContainer(staged, destination, expected, writtenRevision, error, control, plan.promotion);
    }
    if (!plan.files.isEmpty()) return Fail(error, ProjectStorage::tr("External-link projects cannot contain embedded archive entries."));
    QStorageInfo initialVolume(target.absolutePath());
    initialVolume.refresh();
    if (!initialVolume.isValid() || !initialVolume.isReady() || initialVolume.bytesAvailable() < 0 ||
        static_cast<quint64>(initialVolume.bytesAvailable()) < ProjectDiskReserve + static_cast<quint64>(plan.workspaceBytes.size()))
        return Fail(error, ProjectStorage::tr("Insufficient space to write the project and preserve its disk reserve."));
    QSaveFile file(destination);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
    if (file.write(plan.workspaceBytes) != plan.workspaceBytes.size() || control.isCancelled()) {
        file.cancelWriting();
        return Fail(error, control.isCancelled() ? ProjectStorage::tr("Project storage cancelled.") : file.errorString());
    }
    control.report({QStringLiteral("project_save_publish"), destination,
        static_cast<quint64>(plan.workspaceBytes.size()), static_cast<quint64>(plan.workspaceBytes.size()), 0, 0});
    if ((guarded && !CheckPublication(destination, expected, error, control)) || control.isCancelled()) {
        if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project storage cancelled."));
        return false;
    }
    QStorageInfo commitVolume(target.absolutePath());
    commitVolume.refresh();
    if (!commitVolume.isValid() || !commitVolume.isReady() || commitVolume.bytesAvailable() < 0 ||
        static_cast<quint64>(commitVolume.bytesAvailable()) < ProjectDiskReserve)
        return Fail(error, ProjectStorage::tr("Insufficient space to commit the project and preserve its disk reserve."));
    if (plan.promotion) plan.promotion->beginPublication();
    if (!file.commit()) return Fail(error, file.errorString());
    if (plan.promotion) plan.promotion->commit();
    if (writtenRevision) *writtenRevision = {target.absoluteFilePath(), plan.workspaceBytes.size(), HashBytes(plan.workspaceBytes)};
    return true;
}

bool ProjectStorage::read(const QString& path, ProjectStorageDocument& output,
                          QString* error, const LoadControl& control, const QString& cacheBaseDirectory)
{
    if (error) error->clear();
    ProjectStorageDocument candidate;
    QByteArray bytes;
    if (SecretPath(path) || !NoSymlinkAncestors(path, error))
        return Fail(error, ProjectStorage::tr("Project file is not a permitted regular input."));
    const bool hdf5 = Hdf5ProjectArchive::isArchive(path);
    const bool archive = hdf5 || ProjectArchive::isArchive(path);
    QString baseDirectory = QFileInfo(path).absolutePath();
    if (archive) {
        ProjectArchiveContents contents;
        if (hdf5 ? !Hdf5ProjectArchive::read(path, contents, error, control, cacheBaseDirectory)
                 : !ProjectArchive::read(path, contents, error, control, cacheBaseDirectory)) return false;
        bytes = contents.workspaceBytes;
        if (contents.mountLease) candidate.sourceLifetime.push_back(contents.mountLease);
        candidate.revision = {QFileInfo(path).absoluteFilePath(), contents.sourceSize, contents.sourceSha256};
        if (!candidate.revision.isValid()) return Fail(error, ProjectStorage::tr("Project container source revision is invalid."));
        candidate.assetDirectory = contents.directory;
        baseDirectory = contents.directory;
        if (contents.storageMode == modeId(ProjectStorageMode::EmbeddedInputs))
            candidate.mode = hdf5 ? ProjectStorageMode::Hdf5EmbeddedInputs : ProjectStorageMode::EmbeddedInputs;
        else if (contents.storageMode == modeId(ProjectStorageMode::EmbeddedAll))
            candidate.mode = hdf5 ? ProjectStorageMode::Hdf5EmbeddedAll : ProjectStorageMode::EmbeddedAll;
        else return Fail(error, ProjectStorage::tr("Unsupported project archive storage mode."));
    } else {
        if (!ReadBounded(path, WorkspaceDocument::MaximumDocumentBytes, bytes, error, control) ||
            !captureRevision(path, candidate.revision, error, control)) return false;
        if (candidate.revision.size != bytes.size() || candidate.revision.sha256 != HashBytes(bytes))
            return Fail(error, ProjectStorage::tr("Project changed while loading its workspace."));
    }
    if (!WorkspaceDocument::decode(bytes, &candidate.document, &candidate.migratedLegacy, error)) return false;
    bool valid = true;
    const QDir embeddedBase(baseDirectory);
    const QDir externalBase = QFileInfo(path).absoluteDir();
    QSet<QString> embeddedOverlays;
    QSet<QString> embeddedTypedLayers;
    if (archive) for (const auto& layer : candidate.document.layers()) {
        if (layer.sourcePath.startsWith(QStringLiteral("external:")) || !QDir::isRelativePath(layer.sourcePath)) continue;
        if (layer.rasterSource) embeddedTypedLayers.insert(layer.id);
        if (IsFileOverlay(layer)) embeddedOverlays.insert(layer.sourcePath);
    }
    struct EngineeringReference { QString path, hash; quint64 bytes; EngineeringAssetRole role; };
    QVector<EngineeringReference> embeddedEngineering;
    QVector<std::pair<QString, QString>> embeddedRegisteredFiles;
    if (archive) for (const auto& model : candidate.document.models()) {
        if (model.draft.engineering) {
            auto inspected = *model.draft.engineering;
            if (!inspected.visitAssetReferences([&](QString& value, EngineeringAssetRole role,
                    const QString& hash, quint64 bytes) {
                    if (!value.startsWith(QStringLiteral("external:")) && QDir::isRelativePath(value)) {
                        if (embeddedEngineering.size() >= ProjectArchive::MaximumFiles)
                            return Fail(error, ProjectStorage::tr("Embedded engineering references exceed the existing20000-entry bound."));
                        embeddedEngineering.append({value, hash, bytes, role});
                    }
                    return true;
                }, error)) return false;
        }
        if (model.scenario) {
            auto inspected = *model.scenario;
            if (!WorkspaceScenarioStorage::VisitNonRaster(inspected,
                    [&](const QString&, QString& value, const QString& hash) {
                        if (!value.startsWith(QStringLiteral("external:")) && QDir::isRelativePath(value)) {
                            if (embeddedRegisteredFiles.size() >= ProjectArchive::MaximumFiles)
                                return Fail(error, ProjectStorage::tr("Registered embedded references exceed the existing 20000-entry bound."));
                            embeddedRegisteredFiles.append({value, hash});
                        }
                        return true;
                    }, error)) return false;
        }
    }
    if (!TransformPaths(candidate.document, [&](const QString& value, bool machine) {
            if (value.isEmpty()) return QString();
            if (archive && machine) {
                // Executable settings belong to the workstation. A container
                // cannot make its own payload executable through a relative
                // toolchain reference. Keep foreign absolute syntax literal so
                // the user can reconfigure a missing tool after relocation.
                if (!PortableAbsolute(value)) valid = false;
                return QDir::cleanPath(value);
            }
            QString resolved;
            if (archive && value.startsWith(QStringLiteral("external:"))) {
                const QString linked = value.mid(9);
                if (linked.isEmpty()) valid = false;
                resolved = Absolute(linked, externalBase);
            } else if (archive && !machine && QDir::isRelativePath(value)) {
                if (!SafeRelative(value)) valid = false;
                resolved = Absolute(value, embeddedBase);
            } else {
                // Only machine configuration may carry absolute paths inside
                // the archive. Data outside it must have the explicit tag.
                if (archive && !machine) valid = false;
                if (!archive && value.startsWith(QStringLiteral("external:"))) valid = false;
                resolved = Absolute(value, embeddedBase);
            }
            if (!machine && SecretPath(resolved)) valid = false;
            return resolved;
        }, error)) return false;
    if (!valid) return Fail(error, ProjectStorage::tr("Project contains an invalid embedded or external data reference."));
    if (!WorkspaceScenarioStorage::ValidateBoundAliases(candidate.document, QDir::current(), error)) return false;
    // The codec verifies each file it extracts. Also require every table named
    // by an embedded description to be present inside the verified payload.
    for (const auto& relative : embeddedOverlays) {
        const QString description = Confined(relative, embeddedBase, error);
        if (description.isEmpty()) return false;
        OverlaySources sources;
        if (!ReadOverlaySources(description, sources, error, control)) return false;
        const qsizetype bundleEnd = relative.indexOf(QLatin1Char('/'), 5);
        if (!relative.startsWith(QLatin1String("data/")) || bundleEnd < 0)
            return Fail(error, tr("The embedded computational mesh description is outside its data directory: %1").arg(relative));
        const QString prefix = relative.left(bundleEnd + 1);
        const QDir base(QFileInfo(relative).path());
        for (const auto& table : sources.tables) {
            const QString entry = QDir::cleanPath(base.filePath(table));
            if (!entry.startsWith(prefix))
                return Fail(error, tr("The embedded computational mesh table is outside its data directory: %1").arg(table));
            const QString source = Confined(entry, embeddedBase, error);
            if (source.isEmpty()) return false;
            if (QFileInfo(source).size() > HybridOverlayFormat::MaximumTableBytes)
                return Fail(error, tr("The computational mesh table exceeds the size limit: %1").arg(source));
        }
    }
    // Codec entry hashes bind its own manifest. Cross-check typed source
    // declarations too; an archive cannot substitute another expected SHA.
    // Ordinary external links remain repairable and are not freshly admitted.
    for (const auto& layer : candidate.document.layers()) if (embeddedTypedLayers.contains(layer.id)) {
        if (!SafeSource(layer.sourcePath, false, error) ||
            !WorkspaceScenarioStorage::VerifyBoundBytes(layer.sourcePath, *layer.rasterSource,
                ProjectArchive::MaximumFileBytes, control, error,
                [&] { return SafeSource(layer.sourcePath, false, error); })) return false;
    }
    // A codec manifest proves only the files it lists. An internal registered
    // report/support locator must name a real child and match its own declared
    // SHA too. Explicit external tags retain ordinary repairable-link policy.
    for (const auto& reference : embeddedRegisteredFiles) {
        const QString resolved = Absolute(reference.first, embeddedBase);
        WorkspaceScenarioStorage::RegisteredFileIdentity captured;
        if (!SafeRelative(reference.first) || !SafeSource(resolved, false, error) ||
            !WorkspaceScenarioStorage::CaptureRegisteredBytes(resolved, reference.second,
                ProjectArchive::MaximumFileBytes, captured, control, error,
                [&] { return SafeSource(resolved, false, error); })) return false;
    }
    for (const auto& reference : embeddedEngineering) {
        const QString resolved = Absolute(reference.path, embeddedBase);
        if (!SafeRelative(reference.path) || !SafeSource(resolved, false, error) ||
            !WorkspaceScenarioStorage::VerifyEngineeringBytes(resolved, reference.role,
                reference.hash, reference.bytes, ProjectArchive::MaximumFileBytes, control, error,
                [&] { return SafeSource(resolved, false, error); })) return false;
    }
    ProjectMountLeaseSet retained;
    if (!retainDocumentSources(candidate.document, path, retained, error, control)) return false;
    candidate.sourceLifetime.insert(candidate.sourceLifetime.end(), retained.begin(), retained.end());
    if (control.isCancelled()) return Fail(error, ProjectStorage::tr("Project loading cancelled."));
    output = std::move(candidate);
    return true;
}
