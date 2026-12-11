#include "TileProvider.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include <QTimeZone>
#include <QTimer>
#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace {

constexpr std::array RetryDelaysMs{500, 1000};
constexpr int FallbackCacheDays = 7;
constexpr qint64 RefreshCooldownMs = 30000;

QString MetadataPath(const QString& pngPath)
{
    return pngPath + QStringLiteral(".http.json");
}

bool WriteCacheFile(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QByteArray PngHash(const QByteArray& data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

QDateTime HttpDate(const QByteArray& value)
{
    QString date = QString::fromLatin1(value).trimmed();
    if (date.endsWith(QLatin1StringView(" GMT"))) date.replace(date.size() - 3, 3, QLatin1StringView("+0000"));
    return QDateTime::fromString(date, Qt::RFC2822Date);
}

std::optional<qint64> DeltaSeconds(QByteArrayView value)
{
    if (value.isEmpty() || std::any_of(value.cbegin(), value.cend(), [](char c) { return c < '0' || c > '9'; }))
        return std::nullopt;
    constexpr qint64 MaxDeltaSeconds = 2147483648;
    bool ok = false;
    const auto seconds = value.toLongLong(&ok);
    return ok ? std::min(seconds, MaxDeltaSeconds) : MaxDeltaSeconds;
}

QByteArray ReadValidator(const QJsonObject& fields, QLatin1StringView name)
{
    const auto value = fields.value(name).toString().toLatin1();
    if (value.contains('\r') || value.contains('\n') || value.contains('\0')) return {};
    return value;
}

struct TileDownloadQueue {
    QList<QPointer<TileProvider>> waiting;
    QList<QPointer<QNetworkReply>> active;
    bool dispatching = false;
};

TileDownloadQueue& Downloads()
{
    // Separate main windows can create separate providers on the GUI thread.
    static TileDownloadQueue queue;
    return queue;
}

} // namespace

TileProvider::CacheMetadata TileProvider::CacheMetadata::load(const QString& path)
{
    QFile file(MetadataPath(path));
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto fields = QJsonDocument::fromJson(file.readAll()).object();
    const auto timestamp = fields.value(QLatin1StringView("expiresAt")).toInteger();
    if (timestamp <= 0) return {};

    CacheMetadata metadata;
    metadata.expiresAt = QDateTime::fromMSecsSinceEpoch(timestamp, QTimeZone::UTC);
    metadata.etag = ReadValidator(fields, QLatin1StringView("etag"));
    metadata.lastModified = ReadValidator(fields, QLatin1StringView("lastModified"));
    metadata.cacheControl = fields.value(QLatin1StringView("cacheControl")).toString().toLatin1();
    metadata.expires = fields.value(QLatin1StringView("expires")).toString().toLatin1();
    metadata.pngHash = fields.value(QLatin1StringView("pngSha256")).toString().toLatin1();
    return metadata;
}

void TileProvider::CacheMetadata::save(const QString& path) const
{
    const QJsonObject fields{
        {QStringLiteral("expiresAt"), expiresAt.toMSecsSinceEpoch()},
        {QStringLiteral("etag"), QString::fromLatin1(etag)},
        {QStringLiteral("lastModified"), QString::fromLatin1(lastModified)},
        {QStringLiteral("cacheControl"), QString::fromLatin1(cacheControl)},
        {QStringLiteral("expires"), QString::fromLatin1(expires)},
        {QStringLiteral("pngSha256"), QString::fromLatin1(pngHash)},
    };
    WriteCacheFile(MetadataPath(path), QJsonDocument(fields).toJson(QJsonDocument::Compact));
}

bool TileProvider::CacheMetadata::applyReply(const QNetworkReply& reply, bool notModified)
{
    if (!notModified) {
        etag = reply.header(QNetworkRequest::ETagHeader).toString().toLatin1();
        lastModified = reply.header(QNetworkRequest::LastModifiedHeader).toDateTime().isValid()
            ? reply.rawHeader("Last-Modified").trimmed() : QByteArray();
    }
    if (!notModified || reply.hasRawHeader("Cache-Control")) cacheControl = reply.rawHeader("Cache-Control");
    if (!notModified || reply.hasRawHeader("Expires")) expires = reply.rawHeader("Expires");

    bool revalidate = false;
    std::optional<qint64> maxAge;
    for (const auto& directive : cacheControl.split(',')) {
        const auto separator = directive.indexOf('=');
        const auto name = QByteArrayView(directive).left(separator < 0 ? directive.size() : separator).trimmed();
        if (name.compare("no-store", Qt::CaseInsensitive) == 0) return false;
        if (name.compare("no-cache", Qt::CaseInsensitive) == 0) revalidate = true;
        if (separator < 0 || name.compare("max-age", Qt::CaseInsensitive) != 0) continue;
        auto value = QByteArrayView(directive).sliced(separator + 1).trimmed();
        if (value.size() >= 2 && value.startsWith('"') && value.endsWith('"'))
            value = value.sliced(1, value.size() - 2);
        maxAge = maxAge ? std::optional<qint64>(0) : DeltaSeconds(value);
    }

    const auto now = QDateTime::currentDateTimeUtc();
    const auto date = HttpDate(reply.rawHeader("Date"));
    const auto age = std::max(DeltaSeconds(QByteArrayView(reply.rawHeader("Age")).trimmed()).value_or(0),
                              date.isValid() ? date.secsTo(now) : 0);
    const auto expiryHeader = HttpDate(expires);
    if (revalidate || (!maxAge && !expires.trimmed().isEmpty() && !expiryHeader.isValid())) {
        expiresAt = now;
    } else if (maxAge) {
        expiresAt = now.addSecs(std::max<qint64>(0, *maxAge - age));
    } else if (expiryHeader.isValid()) {
        const auto lifetime = (date.isValid() ? date : now).secsTo(expiryHeader);
        expiresAt = now.addSecs(std::max<qint64>(0, lifetime - age));
    } else {
        expiresAt = now.addDays(FallbackCacheDays);
    }
    return true;
}

bool TileProvider::CacheMetadata::isFresh() const
{
    return expiresAt.isValid() && QDateTime::currentDateTimeUtc() < expiresAt;
}

TileProvider::TileProvider(QObject* parent, QNetworkAccessManager* network)
    : QObject(parent),
      nam_(network ? network : new QNetworkAccessManager(this))
{
    cacheDir_ = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                + "/TsunamiSimUI/tiles";
}

QPixmap TileProvider::cachedTile(const TileKey& key)
{
    const auto* cached = loadTile(key);
    if (!cached) return {};
    if (!cached->metadata.isFresh() && !pending_.contains(key) && !queue_.contains(key) &&
        !refreshQueue_.contains(key)) {
        const auto* cooldown = refreshCooldowns_.object(key);
        if (!cooldown || cooldown->hasExpired()) {
            // These are tiles the scene just displayed. Limit waiting work
            // during rapid pans and give missing tiles priority.
            if (refreshQueue_.size() == MemoryTileLimit) refreshQueue_.removeFirst();
            refreshQueue_.append(key);
            if (refreshQueue_.size() == 1) QTimer::singleShot(0, this, &TileProvider::scheduleDownloads);
        }
    }
    return cached->pixmap;
}

const TileProvider::CacheTile* TileProvider::loadTile(const TileKey& key)
{
    if (const auto* tile = memCache_.object(key)) return tile;
    const auto path = tilePath(key);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return nullptr;
    const auto data = file.readAll();
    QPixmap pixmap;
    if (!pixmap.loadFromData(data, "PNG") || pixmap.size() != QSize(TileSize, TileSize)) return nullptr;

    auto metadata = CacheMetadata::load(path);
    // Legacy PNGs never had a sidecar. A present but mismatched sidecar can
    // indicate a write interrupted between committing the two files.
    if (metadata.pngHash.isEmpty() || metadata.pngHash != PngHash(data)) {
        metadata = {};
        if (!QFileInfo::exists(MetadataPath(path)))
            metadata.expiresAt = QFileInfo(file).lastModified().toUTC().addDays(FallbackCacheDays);
    }
    auto* cached = new CacheTile{std::move(pixmap), std::move(metadata)};
    memCache_.insert(key, cached);
    return cached;
}

bool TileProvider::hasTile(int zoom, int tx, int ty) const
{
    const TileKey key{zoom, tx, ty};
    return memCache_.contains(key) || QFileInfo::exists(tilePath(key));
}

void TileProvider::setCacheDir(const QString& dir)
{
    if (cacheDir_ == dir) return;
    cacheDir_ = dir;
    memCache_.clear();
    refreshQueue_.clear();
    refreshCooldowns_.clear();
}

QString TileProvider::tilePath(const TileKey& key) const
{
    return QStringLiteral("%1/%2/%3/%4.png").arg(cacheDir_).arg(key.zoom).arg(key.tx).arg(key.ty);
}

void TileProvider::setWantedTiles(QObject* consumer, const QList<TileKey>& tiles)
{
    const auto existing = consumers_.constFind(consumer);
    if (existing == consumers_.cend()) {
        if (tiles.isEmpty()) return;
        connect(consumer, &QObject::destroyed, this, [this](QObject* owner) {
            consumers_.remove(owner);
            updateQueue();
        });
    } else if (*existing == tiles) {
        return;
    }
    consumers_.insert(consumer, tiles);
    updateQueue();
}

void TileProvider::setDownloadsEnabled(bool enabled)
{
    downloadsEnabled_ = enabled;
    scheduleDownloads();
}

void TileProvider::updateQueue()
{
    QSet<TileKey> wanted;
    for (const auto& tiles : std::as_const(consumers_)) {
        for (const auto& key : tiles) {
            if (wanted.contains(key)) continue;
            wanted.insert(key);
            if (!wanted_.contains(key) && !pending_.contains(key)) {
                refreshQueue_.removeOne(key);
                queue_.append(key);
            }
        }
    }
    queue_.removeIf([&wanted](const TileKey& key) { return !wanted.contains(key); });
    retries_.removeIf([&wanted](auto entry) { return !wanted.contains(entry.key()); });
    wanted_ = std::move(wanted);
    scheduleDownloads();
}

bool TileProvider::hasQueuedDownloads() const
{
    return !queue_.isEmpty() || !refreshQueue_.isEmpty();
}

void TileProvider::scheduleDownloads()
{
    auto& waiting = Downloads().waiting;
    if (downloadsEnabled_ && hasQueuedDownloads() && !waiting.contains(this)) waiting.append(this);
    startDownloads();
}

void TileProvider::scheduleRetry(const TileKey& key)
{
    if (!wanted_.contains(key)) return;
    auto& retry = retries_[key];
    if (retry.attempts == RetryDelaysMs.size()) return;

    const int delay = RetryDelaysMs[retry.attempts++];
    retry.ticket = ++nextRetryTicket_;
    QTimer::singleShot(delay, Qt::PreciseTimer, this, [this, key, ticket = retry.ticket]() {
        const auto current = retries_.constFind(key);
        // Panning away and back can create a new demand before this timer fires.
        if (current == retries_.cend() || current->ticket != ticket) return;
        queue_.append(key);
        scheduleDownloads();
    });
}

void TileProvider::startDownloads()
{
    constexpr int ParallelDownloads = 2;
    auto& downloads = Downloads();
    if (downloads.dispatching || QCoreApplication::closingDown()) return;
    const QScopedValueRollback dispatchGuard(downloads.dispatching, true);
    downloads.active.removeIf([](const auto& reply) { return !reply || reply->isFinished(); });
    while (downloads.active.size() < ParallelDownloads && !downloads.waiting.isEmpty()) {
        const auto provider = downloads.waiting.takeFirst();
        if (!provider || !provider->downloadsEnabled_ || !provider->hasQueuedDownloads()) continue;
        const bool refreshOnly = provider->queue_.isEmpty();
        const auto key = refreshOnly ? provider->refreshQueue_.takeFirst() : provider->queue_.takeFirst();
        if (provider->hasQueuedDownloads()) downloads.waiting.append(provider);

        // Another provider may have filled the shared disk cache while we waited.
        const auto* cached = provider->loadTile(key);
        const auto* cooldown = provider->refreshCooldowns_.object(key);
        if (cached) provider->retries_.remove(key);
        if (cached && (cached->metadata.isFresh() || (cooldown && !cooldown->hasExpired()))) {
            if (!refreshOnly) {
                const auto pixmap = cached->pixmap;
                emit provider->tileReady(key.zoom, key.tx, key.ty, pixmap);
            }
            continue;
        }
        // A refresh is only useful for a tile still in the cache.
        if (refreshOnly && !cached) continue;
        const auto display = cached && !refreshOnly ? cached->pixmap : QPixmap{};
        auto* reply = provider->downloadTile(key, cached ? cached->metadata : CacheMetadata{}, cached != nullptr);
        downloads.active.append(reply);
        // Return the slot even when a window closes and destroys the reply.
        connect(reply, &QNetworkReply::finished, QCoreApplication::instance(), &TileProvider::startDownloads);
        connect(reply, &QObject::destroyed, QCoreApplication::instance(), &TileProvider::startDownloads);
        if (!display.isNull()) emit provider->tileReady(key.zoom, key.tx, key.ty, display);
    }
}

QNetworkReply* TileProvider::downloadTile(const TileKey& key, CacheMetadata metadata, bool refreshOnly)
{
    pending_.insert(key);
    const QUrl url(QStringLiteral("https://tile.openstreetmap.org/%1/%2/%3.png")
                       .arg(key.zoom).arg(key.tx).arg(key.ty));
    QNetworkRequest request(url);
    request.setTransferTimeout(15000);
    const auto version = QCoreApplication::applicationVersion();
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("TsunamiSimUI/%1").arg(version.isEmpty() ? QStringLiteral("1.0") : version));
    if (!metadata.etag.isEmpty()) request.setRawHeader("If-None-Match", metadata.etag);
    if (!metadata.lastModified.isEmpty()) request.setRawHeader("If-Modified-Since", metadata.lastModified);
    const auto path = tilePath(key);
    const auto diskHashAtRequest = CacheMetadata::load(path).pngHash;
    QNetworkReply* reply = nam_->get(request);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, key, path, refreshOnly, diskHashAtRequest, metadata = std::move(metadata)]() mutable {
        pending_.remove(key);
        if (path != tilePath(key)) {
            if (wanted_.contains(key) && !queue_.contains(key)) queue_.append(key);
            scheduleDownloads();
            return;
        }
        // A lookup provides no scene lifetime for retry demand. Let a later
        // lookup try again, after a cooldown even if a response stayed stale.
        if (refreshOnly) refreshCooldowns_.insert(key, new QDeadlineTimer(RefreshCooldownMs));

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool notModified = status == 304 && reply->error() == QNetworkReply::NoError &&
                                 (!metadata.etag.isEmpty() || !metadata.lastModified.isEmpty());
        const auto diskMetadata = CacheMetadata::load(path);
        // Keep a different generation committed by another provider while this
        // request was in flight. Likewise, a 304 can only validate its own image.
        if (!diskMetadata.pngHash.isEmpty() &&
            (diskMetadata.pngHash != diskHashAtRequest || (notModified && diskMetadata.pngHash != metadata.pngHash))) {
            memCache_.remove(key);
            if (const auto* replacement = loadTile(key);
                replacement && replacement->metadata.pngHash == diskMetadata.pngHash) {
                retries_.remove(key);
                if (!refreshOnly || diskMetadata.pngHash != metadata.pngHash) {
                    const auto pixmap = replacement->pixmap;
                    emit tileReady(key.zoom, key.tx, key.ty, pixmap);
                }
                return;
            }
        }

        if (notModified) {
            QFile png(path);
            const bool hasPng = png.exists();
            if (hasPng && (!png.open(QIODevice::ReadOnly) || PngHash(png.readAll()) != metadata.pngHash)) {
                memCache_.remove(key);
                return;
            }
            auto* tile = memCache_.object(key);
            const bool updateMemory = tile && tile->metadata == metadata;
            const bool updateDisk = hasPng && diskMetadata == metadata;
            if (!metadata.applyReply(*reply, true)) return;
            if (updateMemory) tile->metadata = metadata;
            if (updateDisk && diskMetadata == CacheMetadata::load(path)) metadata.save(path);
            return;
        }

        const auto data = reply->error() == QNetworkReply::NoError ? reply->readAll() : QByteArray();
        QPixmap pixmap;
        if ((status != 0 && status != 200) || data.isEmpty() ||
            !pixmap.loadFromData(data, "PNG") || pixmap.size() != QSize(TileSize, TileSize)) {
            if (!refreshOnly) scheduleRetry(key);
            return;
        }
        retries_.remove(key);
        if (metadata.applyReply(*reply, false)) {
            metadata.pngHash = PngHash(data);
            QDir().mkpath(QFileInfo(path).absolutePath());
            if (WriteCacheFile(path, data)) metadata.save(path);
            memCache_.insert(key, new CacheTile{pixmap, std::move(metadata)});
        } else {
            memCache_.remove(key);
            QFile::remove(path);
            QFile::remove(MetadataPath(path));
        }
        emit tileReady(key.zoom, key.tx, key.ty, pixmap);
    });
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    return reply;
}
