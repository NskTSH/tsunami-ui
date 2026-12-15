#include "ProjectAssetPromotion.h"
#include "WorkspaceScenarioStorage_p.h"
#include "ProjectMountLease.h"
#include "ProjectStorage.h"
#include "RunRequest.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirListing>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QStorageInfo>
#include <QThreadPool>
#include <QUuid>

#include <algorithm>
#include <functional>
#include <utility>

namespace {
constexpr quint64 MaximumPathBytes = 16ULL * 1024 * 1024;
constexpr quint64 DiskReserve = 64ULL * 1024 * 1024;
constexpr auto Marker = ".promotion.json";
bool Fail(QString* error, const QString& text) { if (error) *error = text; return false; }
QString Absolute(const QString& path, const QDir& base = QDir::current())
{ return path.isEmpty() ? QString() : QDir::fromNativeSeparators(QDir::cleanPath(base.absoluteFilePath(path))); }
QString Key(const QString& path)
{
#ifdef Q_OS_WIN
    return Absolute(path).toCaseFolded();
#else
    return Absolute(path);
#endif
}
bool Safe(const QString& path, bool writing, QString* error)
{
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) return Fail(error, ProjectAssetPromotion::tr("Promotion requires an absolute path."));
    QString current = Absolute(path);
    QString drivePath = current;
    if (drivePath.startsWith(QStringLiteral("//?/")) || drivePath.startsWith(QStringLiteral("//./")))
        drivePath.remove(0, 4);
    if (writing && drivePath.startsWith(QStringLiteral("W:/"), Qt::CaseInsensitive))
        return Fail(error, ProjectAssetPromotion::tr("The promotion destination is read-only."));
    for (const auto& part : current.split('/')) {
        const auto lower = part.toCaseFolded();
        if (lower == QStringLiteral("secrets") || lower.startsWith(QStringLiteral(".env")) ||
            lower.endsWith(QStringLiteral(".key")) || lower.endsWith(QStringLiteral(".pem")) || lower.endsWith(QStringLiteral(".pfx")))
            return Fail(error, ProjectAssetPromotion::tr("Promotion does not read or write secret paths."));
    }
    for (int depth = 0; depth < 1024; ++depth) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return Fail(error, ProjectAssetPromotion::tr("Promotion refuses linked paths."));
        const auto parent = info.absolutePath();
        if (Key(parent) == Key(current)) return true;
        current = parent;
    }
    return Fail(error, ProjectAssetPromotion::tr("Promotion path exceeds its ancestry limit."));
}
bool Cancel(const LoadControl& control, QString* error)
{ return !control.isCancelled() || Fail(error, ProjectAssetPromotion::tr("Asset promotion cancelled.")); }
bool Space(const QString& parent, quint64 bytes, QString* error)
{
    const QStorageInfo storage(parent);
    return (storage.isValid() && storage.isReady() && storage.bytesAvailable() >= 0 &&
        static_cast<quint64>(storage.bytesAvailable()) >= bytes + DiskReserve) ||
        Fail(error, ProjectAssetPromotion::tr("Insufficient free space for durable assets and the disk reserve."));
}

// Only the public input ports are traversed. Historical provenance and output
// locators are deliberately never interpreted as dependencies.
bool Paths(QJsonObject& config, const std::function<bool(QString&)>& visit)
{
    auto inputs = config.value(QStringLiteral("inputs")).toArray();
    for (qsizetype index = 0; index < inputs.size(); ++index) {
        if (!inputs.at(index).isObject()) continue;
        auto input = inputs.at(index).toObject();
        auto path = input.value(QStringLiteral("path")).toString();
        if (!path.isEmpty() && !visit(path)) return false;
        if (input.value(QStringLiteral("path")).isString()) input.insert(QStringLiteral("path"), path);
        inputs.replace(index, input);
    }
    if (config.value(QStringLiteral("inputs")).isArray()) config.insert(QStringLiteral("inputs"), inputs);
    auto coastal = config.value(QStringLiteral("coastal_data")).toObject();
    for (const auto* name : {"topobathymetry", "roughness", "structures"}) {
        auto raster = coastal.value(QLatin1String(name)).toObject();
        auto asset = raster.value(QStringLiteral("asset")).toObject();
        auto path = asset.value(QStringLiteral("path")).toString();
        if (!path.isEmpty() && !visit(path)) return false;
        if (asset.value(QStringLiteral("path")).isString()) {
            asset.insert(QStringLiteral("path"), path); raster.insert(QStringLiteral("asset"), asset);
            coastal.insert(QLatin1String(name), raster);
        }
    }
    auto transforms = coastal.value(QStringLiteral("vertical_datum_transformations")).toArray();
    for (qsizetype index = 0; index < transforms.size(); ++index) {
        if (!transforms.at(index).isObject()) continue;
        auto item = transforms.at(index).toObject(); auto report = item.value(QStringLiteral("report")).toObject();
        auto path = report.value(QStringLiteral("path")).toString();
        if (!path.isEmpty() && !visit(path)) return false;
        if (report.value(QStringLiteral("path")).isString()) { report.insert(QStringLiteral("path"), path); item.insert(QStringLiteral("report"), report); }
        transforms.replace(index, item);
    }
    if (coastal.value(QStringLiteral("vertical_datum_transformations")).isArray())
        coastal.insert(QStringLiteral("vertical_datum_transformations"), transforms);
    if (config.value(QStringLiteral("coastal_data")).isObject()) config.insert(QStringLiteral("coastal_data"), coastal);
    return true;
}

struct Entry {
    QString relative;
    bool directory = false;
    qint64 size = 0;
    QDateTime modified;
    QString sha;
};
bool Same(const Entry& a, const Entry& b, bool times)
{ return a.relative == b.relative && a.directory == b.directory && a.size == b.size && a.sha == b.sha && (!times || a.modified == b.modified); }
bool Fingerprint(const QString& path, Entry& entry, const LoadControl& control, QString* error,
    qint64 expectedSize = -1, quint64 maximumBytes = ProjectAssetPromotion::MaximumBytes)
{
    if (!Cancel(control, error) || !Safe(path, false, error)) return false;
    const QFileInfo before(path);
    if (!before.isFile() || before.size() < 0 || static_cast<quint64>(before.size()) > maximumBytes ||
        (expectedSize >= 0 && before.size() != expectedSize))
        return Fail(error, ProjectAssetPromotion::tr("Asset is unavailable, grew beyond its admitted size, or exceeds its existing byte budget."));
    entry.size = before.size(); entry.modified = before.lastModified();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return Fail(error, file.errorString());
    // Fixed admitted EOF, not a chase after a continuously growing source.
    QCryptographicHash digest(QCryptographicHash::Sha256);
    qint64 completed = 0;
    while (completed < entry.size) {
        if (!Cancel(control, error)) return false;
        const qint64 amount = qMin(LoadIo::ChunkBytes, entry.size - completed);
        const auto bytes = file.read(amount);
        if (bytes.size() != amount) return Fail(error, ProjectAssetPromotion::tr("Asset was truncated while fingerprinting."));
        digest.addData(bytes); completed += bytes.size();
        control.report({QStringLiteral("asset-promotion-hash"), path,
            static_cast<quint64>(completed), static_cast<quint64>(entry.size), 0, 0});
    }
    if (!Cancel(control, error)) return false;
    if (!file.read(1).isEmpty() || file.error() != QFile::NoError)
        return Fail(error, ProjectAssetPromotion::tr("Asset grew while fingerprinting."));
    entry.sha = QString::fromLatin1(digest.result().toHex());
    const QFileInfo after(path);
    if (entry.sha.isEmpty() || file.pos() != entry.size || after.size() != entry.size || after.lastModified() != entry.modified ||
        !Safe(path, false, error)) return Fail(error, control.isCancelled() ? ProjectAssetPromotion::tr("Asset promotion cancelled.") : ProjectAssetPromotion::tr("Asset changed while it was fingerprinted."));
    return true;
}
struct TreeBudget {
    quint64 entries = 0;
    quint64 pathBytes = 0;
    quint64 bytes = 0;

    bool add(const QString& path, quint64 size, QString* error)
    {
        const auto nameBytes = static_cast<quint64>(path.size()) * sizeof(QChar);
        if (entries >= ProjectAssetPromotion::MaximumEntries || nameBytes > MaximumPathBytes - pathBytes)
            return Fail(error, ProjectAssetPromotion::tr("Combined durable assets exceed the 20000 entry or 16 MiB path limit."));
        if (size > ProjectAssetPromotion::MaximumBytes - bytes)
            return Fail(error, ProjectAssetPromotion::tr("Combined durable assets exceed 64 GiB."));
        ++entries;
        pathBytes += nameBytes;
        bytes += size;
        return true;
    }
};

bool Tree(const QString& root, QVector<Entry>& entries, TreeBudget& budget,
          const LoadControl& control, QString* error, const QString& prefix = {})
{
    if (!Safe(root, false, error) || !QFileInfo(root).isDir()) return Fail(error, ProjectAssetPromotion::tr("Managed asset root is unavailable."));
    QVector<Entry> candidate; QSet<QString> names;
    const auto flags = QDirListing::IteratorFlag::Recursive | QDirListing::IteratorFlag::IncludeHidden | QDirListing::IteratorFlag::IncludeBrokenSymlinks;
    for (const auto& item : QDirListing(root, flags)) {
        if (!Cancel(control, error)) return false;
        const auto info = item.fileInfo(); Entry entry;
        entry.relative = QDir(root).relativeFilePath(info.absoluteFilePath()); entry.directory = info.isDir();
        const auto identity = entry.relative.toCaseFolded();
        if (names.contains(identity) || !Safe(info.absoluteFilePath(), false, error) || (!info.isFile() && !info.isDir()))
            return Fail(error, ProjectAssetPromotion::tr("Asset tree contains an unsafe or duplicate path."));
        const auto size = entry.directory ? 0 : info.size();
        if (size < 0) return Fail(error, ProjectAssetPromotion::tr("Asset size is unavailable."));
        const auto path = prefix.isEmpty() ? entry.relative : prefix + '/' + entry.relative;
        if (!budget.add(path, static_cast<quint64>(size), error)) return false;
        names.insert(identity);
        if (!entry.directory) {
            if (!Fingerprint(info.absoluteFilePath(), entry, control, error, size)) return false;
            if (entry.size != size) return Fail(error, ProjectAssetPromotion::tr("Asset size changed during tree collection."));
        }
        candidate.append(std::move(entry));
    }
    std::sort(candidate.begin(), candidate.end(), [](const Entry& a, const Entry& b) { return a.relative < b.relative; });
    entries = std::move(candidate); return true;
}
bool SameTree(const QVector<Entry>& a, const QVector<Entry>& b, bool times)
{
    if (a.size() != b.size()) return false;
    for (qsizetype index = 0; index < a.size(); ++index) if (!Same(a.at(index), b.at(index), times)) return false;
    return true;
}
struct Root { QString source, relative; QVector<Entry> entries; };
struct Clone { QString source, relative, digest; QJsonObject configuration; };

struct Context {
    QString parent, finalPath, activePath, nonce;
    QVector<Root> roots;
    QVector<Clone> clones;
    QVector<Entry> owned;
    QSet<QString> createdDirectories;
    ProjectMountLeaseSet leases;
    QSet<QString> retained;
    bool hasManaged = false, publicationAttempted = false, committed = false;
    LoadControl control;
    QString* error = nullptr;

    bool initialize(const QString& destination)
    {
        if (!Safe(destination, true, error)) return false;
        parent = QFileInfo(destination).absolutePath();
        if (!QFileInfo(parent).isDir()) return Fail(error, ProjectAssetPromotion::tr("Promotion destination parent must be an existing safe directory."));
        nonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
        finalPath = QDir(parent).filePath(QStringLiteral("tsunami-assets-") + nonce);
        return Cancel(control, error);
    }
    bool note(const QString& path, bool promote, QString* managedRoot = nullptr)
    {
        if (path.isEmpty()) { if (managedRoot) managedRoot->clear(); return true; }
        if (!Cancel(control, error) || !Safe(path, false, error)) return false;
        QString root;
        if (!ProjectMountStore::managedRoot(path, root, error)) return false;
        if (managedRoot) *managedRoot = root;
        if (root.isEmpty()) return true;
        hasManaged = true;
        if (!retained.contains(Key(root))) {
            ProjectMountLeaseSet extra;
            if (!ProjectMountStore::retainPaths({path}, extra, error, control)) return false;
            leases.insert(leases.end(), extra.begin(), extra.end()); retained.insert(Key(root));
        }
        if (promote && std::none_of(roots.begin(), roots.end(), [&](const Root& value) { return Key(value.source) == Key(root); }))
            roots.append({root, QStringLiteral("workspaces/%1").arg(roots.size() + 1, 6, 10, QLatin1Char('0')), {}});
        return true;
    }
    QString map(const QString& path) const
    {
        for (const auto& root : roots) {
            if (Key(path) == Key(root.source) || Key(path).startsWith(Key(root.source) + '/'))
                return Absolute(root.relative + '/' + QDir(root.source).relativeFilePath(path), QDir(finalPath));
        }
        return path;
    }
    bool dependencies(QJsonObject& configuration, const QDir& sourceBase, bool promote,
                      bool* hasManagedDependency = nullptr, const QString& privateTargetRoot = {})
    {
        return Paths(configuration, [&](QString& path) {
            path = Absolute(path, sourceBase);
            QString root;
            if (!note(path, promote, &root)) return false;
            if (!privateTargetRoot.isEmpty() && !root.isEmpty() && Key(root) != Key(privateTargetRoot))
                return Fail(error, ProjectAssetPromotion::tr("A private RunConfig cannot link to another private workspace. Save to an external location to preserve the linked assets."));
            if (hasManagedDependency && !root.isEmpty()) *hasManagedDependency = true;
            return true;
        });
    }
    bool config(const QString& path, bool promote, QString* replacement = nullptr,
                const QString& canonicalSourceDirectory = {})
    {
        QString managed;
        if (!note(path, promote, &managed)) return false;
        if (replacement) *replacement = path;
        if (path.isEmpty()) return true;
        const QFileInfo info(path);
        // An ordinary broken user link remains repairable; no private source is
        // adopted on the strength of an unreadable configuration.
        if (!info.isFile()) return managed.isEmpty() || Fail(error, ProjectAssetPromotion::tr("Managed RunConfig is unavailable."));
        QFile file(path); QByteArray bytes;
        if (info.size() > WorkspaceDocument::MaximumDocumentBytes || !file.open(QIODevice::ReadOnly) ||
            !LoadIo::ReadDocument(file, WorkspaceDocument::MaximumDocumentBytes, bytes, control, QStringLiteral("asset-promotion-config"))) {
            if (control.isCancelled()) return Cancel(control, error);
            return managed.isEmpty() || Fail(error, ProjectAssetPromotion::tr("Managed RunConfig is unreadable or exceeds 16 MiB."));
        }
        QJsonParseError parse; const auto json = QJsonDocument::fromJson(bytes, &parse);
        if (parse.error != QJsonParseError::NoError || !json.isObject())
            return managed.isEmpty() || Fail(error, ProjectAssetPromotion::tr("Managed RunConfig is not a JSON object."));
        const auto original = json.object();
        auto value = original;
        const QDir fileDirectory = info.absoluteDir();
        const QDir sourceBase = canonicalSourceDirectory.isEmpty() ? fileDirectory : QDir(canonicalSourceDirectory);
        bool hasManagedDependency = false;
        if (!dependencies(value, sourceBase, promote, &hasManagedDependency)) return false;
        // A raw snapshot in the request directory can still name inputs
        // relative to its original directory. Stage and validate a relocated
        // clone in this case so the backend and the durable request agree.
        const bool relocated = sourceBase != fileDirectory && original != value;
        const bool needsClone = promote && (!managed.isEmpty() || hasManagedDependency || relocated);
        if (needsClone) {
            Clone clone{path, QStringLiteral("configs/%1/%2").arg(clones.size() + 1, 6, 10, QLatin1Char('0')).arg(info.fileName()),
                QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()), value};
            if (replacement) *replacement = QDir(finalPath).filePath(clone.relative);
            clones.append(std::move(clone));
        }
        return true;
    }
    bool rememberDirectory(const QString& relative)
    {
        if (relative.isEmpty() || relative == QStringLiteral(".")) return true;
        if (createdDirectories.contains(relative)) return true;
        if (!rememberDirectory(QFileInfo(relative).path())) return false;
        const auto path = QDir(activePath).filePath(relative);
        if (!Safe(path, true, error) || !QDir().mkdir(path)) return Fail(error, ProjectAssetPromotion::tr("Cannot create owned asset directory."));
        owned.append({relative, true, 0, {}, {}});
        createdDirectories.insert(relative);
        return true;
    }
    bool write(const QString& relative, const QByteArray& bytes)
    {
        if (!rememberDirectory(QFileInfo(relative).path()) || !Cancel(control, error)) return false;
        const auto path = QDir(activePath).filePath(relative);
        if (!Safe(path, true, error) || !Space(parent, static_cast<quint64>(bytes.size()), error)) return false;
        QSaveFile file(path); file.setDirectWriteFallback(false);
        if (!file.open(QIODevice::WriteOnly)) return Fail(error, file.errorString());
        for (qsizetype offset = 0; offset < bytes.size();) {
            const auto amount = qMin<qsizetype>(LoadIo::ChunkBytes, bytes.size() - offset);
            if (!Cancel(control, error) || !Space(parent, static_cast<quint64>(amount), error)) return false;
            if (file.write(bytes.constData() + offset, amount) != amount) return Fail(error, file.errorString());
            offset += amount;
        }
        if (!Cancel(control, error) || !Space(parent, 0, error)) return false;
        if (!file.commit()) return Fail(error, ProjectAssetPromotion::tr("Cannot publish owned asset file."));
        owned.append({relative, false, bytes.size(), {}, QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())}); return true;
    }
    bool copy(const Root& root, const Entry& entry)
    {
        const auto relative = root.relative + '/' + entry.relative;
        if (entry.directory) return rememberDirectory(relative);
        if (!rememberDirectory(QFileInfo(relative).path()) || !Cancel(control, error)) return false;
        const auto source = QDir(root.source).filePath(entry.relative), destination = QDir(activePath).filePath(relative);
        if (!Safe(source, false, error) || !Safe(destination, true, error) || !Space(parent, static_cast<quint64>(entry.size), error)) return false;
        QFile input(source); QSaveFile output(destination); output.setDirectWriteFallback(false);
        if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) return Fail(error, ProjectAssetPromotion::tr("Cannot open durable asset copy."));
        QCryptographicHash hash(QCryptographicHash::Sha256); qint64 copied = 0;
        while (copied < entry.size) {
            const auto amount = qMin(LoadIo::ChunkBytes, entry.size - copied);
            if (!Cancel(control, error) || !Space(parent, static_cast<quint64>(amount), error)) return false;
            const auto block = input.read(amount);
            if (block.isEmpty() || output.write(block) != block.size()) return Fail(error, ProjectAssetPromotion::tr("Asset copy was truncated or failed."));
            hash.addData(block); copied += block.size();
            control.report({QStringLiteral("asset-promotion-copy"), source, static_cast<quint64>(copied), static_cast<quint64>(entry.size), 0, 0});
        }
        if (!Cancel(control, error) || !Space(parent, 0, error)) return false;
        if (!input.read(1).isEmpty() || input.error() != QFile::NoError ||
            QString::fromLatin1(hash.result().toHex()) != entry.sha || !Safe(source, false, error) || !output.commit())
            return Fail(error, ProjectAssetPromotion::tr("Asset changed during its durable copy."));
        owned.append({relative, false, entry.size, {}, entry.sha}); return true;
    }
    bool publish()
    {
        if (!Cancel(control, error)) return false;
        if (roots.isEmpty() && clones.isEmpty()) return true;
        const auto markerBytes = QJsonDocument(QJsonObject{{QStringLiteral("schema_version"), 1},
            {QStringLiteral("owner"), QStringLiteral("tsunami-ui-project-assets")},
            {QStringLiteral("nonce"), nonce}}).toJson(QJsonDocument::Compact);
        TreeBudget budget;
        if (!budget.add(QLatin1String(Marker), static_cast<quint64>(markerBytes.size()), error)) return false;
        if (!roots.isEmpty() && !budget.add(QStringLiteral("workspaces"), 0, error)) return false;
        if (!clones.isEmpty() && !budget.add(QStringLiteral("configs"), 0, error)) return false;
        QVector<QByteArray> cloneContents;
        for (const auto& clone : clones) {
            if (!Cancel(control, error)) return false;
            auto configuration = clone.configuration;
            Paths(configuration, [&](QString& path) { path = map(path); return true; });
            auto bytes = QJsonDocument(configuration).toJson(QJsonDocument::Indented);
            if (bytes.size() > WorkspaceDocument::MaximumDocumentBytes)
                return Fail(error, ProjectAssetPromotion::tr("Relocated RunConfig exceeds 16 MiB."));
            if (!budget.add(QFileInfo(clone.relative).path(), 0, error) ||
                !budget.add(clone.relative, static_cast<quint64>(bytes.size()), error)) return false;
            cloneContents.append(std::move(bytes));
        }
        for (auto& root : roots) {
            if (!budget.add(root.relative, 0, error) ||
                !Tree(root.source, root.entries, budget, control, error, root.relative)) return false;
        }
        if (!Space(parent, budget.bytes, error) || !Safe(finalPath, true, error)) return false;
        if (QFileInfo::exists(finalPath)) return Fail(error, ProjectAssetPromotion::tr("Unique durable asset destination already exists."));
        const auto pendingPath = finalPath + QStringLiteral(".pending");
        if (!Safe(pendingPath, true, error)) return false;
        if (!QDir().mkdir(pendingPath)) return Fail(error, ProjectAssetPromotion::tr("Cannot create unique durable asset staging directory."));
        activePath = pendingPath;
        if (!write(QLatin1String(Marker), markerBytes)) return false;
        for (const auto& root : roots) {
            if (!rememberDirectory(root.relative)) return false;
            for (const auto& entry : root.entries) if (!copy(root, entry)) return false;
        }
        for (qsizetype index = 0; index < clones.size(); ++index) {
            const auto& clone = clones.at(index);
            Entry current;
            if (!Fingerprint(clone.source, current, control, error, -1, WorkspaceDocument::MaximumDocumentBytes)) return false;
            if (current.sha != clone.digest)
                return Fail(error, ProjectAssetPromotion::tr("RunConfig changed before its durable clone was published."));
            if (!write(clone.relative, cloneContents.at(index))) return false;
        }
        for (const auto& root : roots) {
            QVector<Entry> current; TreeBudget currentBudget;
            if (!Tree(root.source, current, currentBudget, control, error)) return false;
            if (!SameTree(root.entries, current, true))
                return Fail(error, ProjectAssetPromotion::tr("Managed assets changed during promotion; no referring document was published."));
        }
        QVector<Entry> actual; TreeBudget actualBudget;
        std::sort(owned.begin(), owned.end(), [](const Entry& a, const Entry& b) { return a.relative < b.relative; });
        if (!Tree(activePath, actual, actualBudget, control, error) || !Cancel(control, error) ||
            !Space(parent, 0, error) || !Safe(finalPath, true, error)) return false;
        if (!SameTree(owned, actual, false) || QFileInfo::exists(finalPath) || !QDir().rename(activePath, finalPath))
            return Fail(error, ProjectAssetPromotion::tr("Cannot publish a complete verified durable asset generation."));
        activePath = finalPath;
        return true;
    }
    void rollback() noexcept
    {
        try {
            if (committed || publicationAttempted || activePath.isEmpty() || !Safe(activePath, true, nullptr) ||
                Key(QFileInfo(activePath).absolutePath()) != Key(parent)) return;
            // A changed/unknown entry is preserved. Cleanup only owns exactly
            // the bytes created by this transaction, never previous generations.
            QVector<Entry> actual; TreeBudget budget;
            auto expected = owned;
            std::sort(expected.begin(), expected.end(), [](const Entry& a, const Entry& b) { return a.relative < b.relative; });
            if (!Tree(activePath, actual, budget, {}, nullptr) || !SameTree(expected, actual, false)) return;
            if (actual.isEmpty()) { QDir().rmdir(activePath); return; }
            for (const auto& entry : actual) if (!entry.directory && entry.relative != QLatin1String(Marker)) {
                const auto path = QDir(activePath).filePath(entry.relative);
                if (!Safe(path, true, nullptr) || !QFile::remove(path)) return;
            }
            std::sort(actual.begin(), actual.end(), [](const Entry& a, const Entry& b) { return a.relative.size() > b.relative.size(); });
            for (const auto& entry : actual) if (entry.directory) {
                const auto path = QDir(activePath).filePath(entry.relative);
                if (!Safe(path, true, nullptr) || !QDir().rmdir(path)) return;
            }
            const auto marker = QDir(activePath).filePath(QLatin1String(Marker));
            if (Safe(marker, true, nullptr) && QFile::remove(marker) && Safe(activePath, true, nullptr)) QDir().rmdir(activePath);
        } catch (...) { /* Uncertain ownership always preserves the copy. */ }
    }
};

bool RequestPaths(Context& context, const RunRequest& request, bool promote, RunRequest* rewritten,
                  const QString& canonicalSourceDirectory = {})
{
    for (const auto& destination : {request.requestDirectory, request.packageDirectory, request.requestDocumentPath()}) {
        if (!Safe(destination, true, context.error)) return false;
    }
    for (const auto& machine : {request.dispatcherExecutable, request.toolchain.configExecutable,
             request.toolchain.runnerExecutable, request.toolchain.backendExecutable}) {
        if (machine.isEmpty()) continue;
        QString root;
        if (!context.note(Absolute(machine), false, &root)) return false;
        if (promote && !root.isEmpty()) return Fail(context.error, ProjectAssetPromotion::tr("CLI executables must be installed outside a private project workspace."));
    }
    for (const auto& destination : {request.requestDirectory, request.packageDirectory}) {
        QString root;
        if (!context.note(Absolute(destination), false, &root)) return false;
        if (promote && !root.isEmpty()) return Fail(context.error, ProjectAssetPromotion::tr("Durable run directories must be outside a private project workspace."));
    }
    const auto ordinary = [&](const QString& value, QString* output) {
        if (value.isEmpty()) return true;
        const auto path = Absolute(value);
        if (!context.note(path, promote)) return false;
        if (output) *output = context.map(path);
        return true;
    };
    if (request.inputMode == RunInputMode::CanonicalConfig) {
        if (!context.config(Absolute(request.canonicalConfigPath), promote,
                            rewritten ? &rewritten->canonicalConfigPath : nullptr, canonicalSourceDirectory)) return false;
    } else if (!ordinary(request.legacyParametersPath, rewritten ? &rewritten->legacyParametersPath : nullptr) ||
               !ordinary(request.bathymetryPath, rewritten ? &rewritten->bathymetryPath : nullptr)) return false;
    // Existing staged bytes have already passed preflight: persist may
    // inspect them, but must never silently change their dependencies.
    if (QFileInfo::exists(request.configPath()) && !context.config(Absolute(request.configPath()), false)) return false;
    return ordinary(request.restartFromPackage, rewritten ? &rewritten->restartFromPackage : nullptr);
}
} // namespace

struct ProjectAssetPromotion::State : Context {};
ProjectAssetPromotion::ProjectAssetPromotion() : state_(std::make_unique<State>()) {}
ProjectAssetPromotion::~ProjectAssetPromotion()
{
    if (!state_->activePath.isEmpty() && !state_->committed && !state_->publicationAttempted) {
        auto state = std::shared_ptr<State>(state_.release());
        QThreadPool::globalInstance()->start([state] { state->rollback(); });
    }
}
QString ProjectAssetPromotion::directory() const { return state_->activePath; }
void ProjectAssetPromotion::beginPublication() noexcept { state_->publicationAttempted = true; }
void ProjectAssetPromotion::commit() noexcept { state_->committed = true; }

bool ProjectAssetPromotion::validatePath(const QString& path, bool writing, QString* error)
{
    if (error) error->clear();
    return Safe(path, writing, error);
}

bool ProjectAssetPromotion::prepareWorkspace(const WorkspaceDocument& source,
    const QString& sourceProjectPath, const QString& destinationProjectPath, ProjectStorageMode mode,
    WorkspaceDocument& rewritten, std::shared_ptr<ProjectAssetPromotion>& transaction,
    QString* error, const LoadControl& control)
try {
    if (error) error->clear();
    auto owner = std::shared_ptr<ProjectAssetPromotion>(new ProjectAssetPromotion);
    auto& context = *owner->state_; context.error = error; context.control = control;
    if (!context.initialize(destinationProjectPath)) return false;
    const QDir base = sourceProjectPath.isEmpty() ? QDir::current() : QFileInfo(sourceProjectPath).absoluteDir();
    const bool external = mode == ProjectStorageMode::ExternalLinks;
    const bool all = mode == ProjectStorageMode::EmbeddedAll || mode == ProjectStorageMode::Hdf5EmbeddedAll;
    if (!WorkspaceScenarioStorage::ValidateBoundAliases(source, base, error)) return false;
    WorkspaceDocument candidate = source;
    const auto path = [&](const QString& value, bool promote, QString& output) {
        if (value.isEmpty()) return true;
        const auto absolute = Absolute(value, base);
        if (!context.note(absolute, promote)) return false;
        output = promote ? context.map(absolute) : value; return true;
    };
    if (!path(source.execution().parameterFile, true, candidate.execution().parameterFile) ||
        !path(source.execution().bathymetryFile, external, candidate.execution().bathymetryFile) ||
        !path(source.execution().resultDirectory, !all, candidate.execution().resultDirectory)) return false;
    struct EngineeringReference { QString path, hash; quint64 bytes; EngineeringAssetRole role; };
    QVector<EngineeringReference> engineeringFiles;
    QVector<std::pair<QString, WorkspaceScenarioStorage::RegisteredFileIdentity>> registeredFiles;
    const quint64 registeredMaximum = external ? ProjectAssetPromotion::MaximumBytes : ProjectArchive::MaximumFileBytes;
    auto models = candidate.models();
    for (auto& model : models) {
        if (model.id == candidate.currentModelId()) model.bathymetryPath = candidate.execution().bathymetryFile;
        else if (!path(model.bathymetryPath, external, model.bathymetryPath)) return false;
        auto& profile = model.runProfile;
        if (!model.scenario && !profile.canonicalConfigPath.isEmpty() && !context.config(Absolute(profile.canonicalConfigPath, base), external,
                external ? &profile.canonicalConfigPath : nullptr)) return false;
        auto& draft = model.draft;
        if (draft.engineering && !draft.engineering->visitAssetReferences(
                [&](QString& value, EngineeringAssetRole role, const QString& hash, quint64 bytes) {
                    const QString original = Absolute(value, base);
                    QString managed;
                    if (!context.note(original, external, &managed)) return false;
                    if (!managed.isEmpty()) {
                        if (engineeringFiles.size() >= ProjectArchive::MaximumFiles || !Safe(original, false, error) ||
                            !WorkspaceScenarioStorage::VerifyEngineeringBytes(original, role, hash, bytes,
                                ProjectAssetPromotion::MaximumBytes, control, error,
                                [&] { return Safe(original, false, error); })) return false;
                    }
                    if (external) value = context.map(original);
                    if (!managed.isEmpty()) engineeringFiles.append({external ? value : original, hash, bytes, role});
                    return true;
                }, error)) return false;
        for (const auto& key : {QStringLiteral("source_path"), QStringLiteral("prepared_manifest_path")}) {
            if (!draft.domainPreparation.contains(key)) continue;
            QString rewrittenPath;
            if (!path(draft.domainPreparation.value(key).toString(), external, rewrittenPath)) return false;
            draft.domainPreparation.insert(key, rewrittenPath);
        }
        if (model.scenario) {
            auto& scenario = *model.scenario;
            if (!WorkspaceScenarioStorage::VisitNonRaster(scenario,
                    [&](const QString&, QString& value, const QString& declaredSha) {
                        const QString original = Absolute(value, base);
                        QString managed;
                        if (!context.note(original, external, &managed)) return false;
                        WorkspaceScenarioStorage::RegisteredFileIdentity captured;
                        if (!managed.isEmpty()) {
                            if (registeredFiles.size() >= ProjectArchive::MaximumFiles)
                                return Fail(error, ProjectAssetPromotion::tr("Registered managed references exceed the existing 20000-entry bound."));
                            if (!WorkspaceScenarioStorage::CaptureRegisteredBytes(original, declaredSha,
                                    registeredMaximum, captured, control, error,
                                    [&] { return Safe(original, false, error); })) return false;
                        }
                        // Retention of a live root is not proof that its referenced
                        // child exists. Only ordinary unmanaged links may be offline.
                        value = external ? context.map(original) : value;
                        if (!managed.isEmpty()) registeredFiles.append({external ? value : original, captured});
                        return true;
                    }, error)) return false;
        }
    }
    QVector<std::pair<QString, WorkspaceSourceBinding>> promotedTyped;
    for (auto layer : source.layers()) {
        const bool remainsExternal = external || layer.kind == WorkspaceLayerKind::Parameters ||
            ((!all) && (layer.kind == WorkspaceLayerKind::ResultField || layer.kind == WorkspaceLayerKind::TimeFrame)) ||
            layer.kind == WorkspaceLayerKind::Group || layer.kind == WorkspaceLayerKind::Annotation;
        // The live document continues using the original until reopened. A
        // relative locator must survive the base change on Save As.
        if (layer.kind == WorkspaceLayerKind::MapOverlay && !layer.sourcePath.isEmpty())
            layer.sourcePath = Absolute(layer.sourcePath, base);
        QString managed;
        if (layer.rasterSource && !context.note(Absolute(layer.sourcePath, base), remainsExternal, &managed)) return false;
        if (layer.rasterSource && remainsExternal && !managed.isEmpty()) {
            const QString original = Absolute(layer.sourcePath, base);
            if (!Safe(original, false, error) ||
                !WorkspaceScenarioStorage::VerifyBoundBytes(original, *layer.rasterSource,
                    ProjectAssetPromotion::MaximumBytes, control, error,
                    [&] { return Safe(original, false, error); })) return false;
        }
        if (!path(layer.sourcePath, remainsExternal, layer.sourcePath) || !candidate.upsertLayer(layer, error)) return false;
        if (layer.rasterSource && remainsExternal && !managed.isEmpty())
            promotedTyped.append({layer.sourcePath, *layer.rasterSource});
    }
    if (!candidate.replaceModels(std::move(models), error)) return false;
    if (!context.publish()) return false;
    for (const auto& reference : engineeringFiles)
        if (!Safe(reference.path, false, error) ||
            !WorkspaceScenarioStorage::VerifyEngineeringBytes(reference.path, reference.role,
                reference.hash, reference.bytes, ProjectAssetPromotion::MaximumBytes, control, error,
                [&] { return Safe(reference.path, false, error); })) return false;
    for (const auto& captured : registeredFiles)
        if (!Safe(captured.first, false, error) ||
            !WorkspaceScenarioStorage::VerifyRegisteredBytes(captured.first, captured.second,
                registeredMaximum, control, error,
                [&] { return Safe(captured.first, false, error); })) return false;
    for (const auto& captured : promotedTyped)
        if (!Safe(captured.first, false, error) ||
            !WorkspaceScenarioStorage::VerifyBoundBytes(captured.first, captured.second,
                ProjectAssetPromotion::MaximumBytes, control, error,
                [&] { return Safe(captured.first, false, error); })) return false;
    rewritten = std::move(candidate); transaction = std::move(owner); return true;
} catch (...) { return Fail(error, ProjectAssetPromotion::tr("Durable project asset preparation failed.")); }

bool ProjectAssetPromotion::prepareRequest(RunRequest& request,
    std::shared_ptr<ProjectAssetPromotion>& transaction, QString* error, const LoadControl& control,
    const QString& canonicalSourceDirectory)
try {
    if (error) error->clear();
    auto owner = std::shared_ptr<ProjectAssetPromotion>(new ProjectAssetPromotion);
    auto& context = *owner->state_; context.error = error; context.control = control;
    if (!context.initialize(request.requestDocumentPath())) return false;
    if (!canonicalSourceDirectory.isEmpty() && !Safe(canonicalSourceDirectory, false, error)) return false;
    if (QFileInfo::exists(request.configPath()))
        return Fail(error, ProjectAssetPromotion::tr("Prepare durable inputs before staging and validating the RunConfig."));
    RunRequest candidate = request;
    if (!RequestPaths(context, request, true, &candidate, canonicalSourceDirectory)) return false;
    if (!context.publish()) return false;
    request = std::move(candidate); transaction = std::move(owner); return true;
} catch (...) { return Fail(error, ProjectAssetPromotion::tr("Durable run input preparation failed.")); }

bool ProjectAssetPromotion::prepareScenario(const QJsonObject& configuration,
    const QString& sourceConfigPath, const QString& destinationConfigPath, QJsonObject& rewritten,
    std::shared_ptr<ProjectAssetPromotion>& transaction, QString* error, const LoadControl& control)
try {
    if (error) error->clear();
    auto owner = std::shared_ptr<ProjectAssetPromotion>(new ProjectAssetPromotion);
    auto& context = *owner->state_; context.error = error; context.control = control;
    if (!context.initialize(destinationConfigPath)) return false;
    QString targetRoot;
    if (!ProjectMountStore::managedRoot(Absolute(destinationConfigPath), targetRoot, error) ||
        !context.note(Absolute(sourceConfigPath), false) || !context.note(Absolute(destinationConfigPath), false)) return false;
    auto candidate = configuration;
    if (!context.dependencies(candidate, QFileInfo(sourceConfigPath).absoluteDir(),
                              targetRoot.isEmpty(), nullptr, targetRoot)) return false;
    if (!targetRoot.isEmpty()) candidate = configuration;
    else if (!Paths(candidate, [&](QString& path) { path = context.map(path); return true; })) return false;
    if (!context.publish()) return false;
    rewritten = std::move(candidate); transaction = std::move(owner); return true;
} catch (...) { return Fail(error, ProjectAssetPromotion::tr("Durable scenario input preparation failed.")); }

bool ProjectAssetPromotion::requestContainsManagedReferences(const RunRequest& request,
    bool& managed, QString* error, const LoadControl& control)
try {
    if (error) error->clear();
    Context context; context.error = error; context.control = control;
    if (!RequestPaths(context, request, false, nullptr)) return false;
    managed = context.hasManaged; return true;
} catch (...) { return Fail(error, ProjectAssetPromotion::tr("Run input lifetime validation failed.")); }
