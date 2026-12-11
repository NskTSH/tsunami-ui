#pragma once

#include <QObject>
#include <QCache>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QHash>
#include <QList>
#include <QPixmap>
#include <QMap>
#include <QSet>
#include <QString>
#include <compare>
#include <cstddef>

class QNetworkAccessManager;
class QNetworkReply;

// Fetches and caches OSM map tiles shared by the open map scenes.
class TileProvider : public QObject
{
    Q_OBJECT

public:
    static constexpr int MinZoom = 0;
    static constexpr int MaxZoom = 19;
    static constexpr int TileSize = 256;
    static constexpr int MemoryTileLimit = 128;

    struct TileKey {
        int zoom, tx, ty;
        auto operator<=>(const TileKey&) const = default;
        friend size_t qHash(const TileKey& key, size_t seed = 0) noexcept
        {
            return qHashMulti(seed, key.zoom, key.tx, key.ty);
        }
    };

    // An injected manager must outlive the provider. A null manager uses HTTPS.
    explicit TileProvider(QObject* parent = nullptr, QNetworkAccessManager* network = nullptr);

    // Return a cached tile immediately and queue an expired entry for revalidation.
    QPixmap cachedTile(const TileKey& key);
    bool hasTile(int zoom, int tx, int ty) const;

    // Replace one scene's outstanding cache misses, in priority order. Demand
    // expires when the scene is destroyed. Already-started downloads may finish.
    void setWantedTiles(QObject* consumer, const QList<TileKey>& tiles);
    // Pause new network starts while retaining demand and both caches.
    void setDownloadsEnabled(bool enabled);

    QString cacheDir() const { return cacheDir_; }
    void setCacheDir(const QString& dir);

signals:
    void tileReady(int zoom, int tx, int ty, const QPixmap& pixmap);

private:
    struct CacheMetadata {
        QDateTime expiresAt;
        QByteArray etag;
        QByteArray lastModified;
        QByteArray cacheControl;
        QByteArray expires;
        QByteArray pngHash;

        static CacheMetadata load(const QString& path);
        void save(const QString& path) const;
        bool applyReply(const QNetworkReply& reply, bool notModified);
        bool isFresh() const;
        bool operator==(const CacheMetadata&) const = default;
    };

    struct CacheTile {
        QPixmap pixmap;
        CacheMetadata metadata;
    };

    struct RetryState {
        std::size_t attempts = 0;
        quint64 ticket = 0;
    };

    QString tilePath(const TileKey& key) const;
    const CacheTile* loadTile(const TileKey& key);
    bool hasQueuedDownloads() const;
    void updateQueue();
    void scheduleDownloads();
    void scheduleRetry(const TileKey& key);
    static void startDownloads();
    QNetworkReply* downloadTile(const TileKey& key, CacheMetadata metadata, bool refreshOnly);

    QNetworkAccessManager* nam_;
    QCache<TileKey, CacheTile> memCache_{MemoryTileLimit};
    QCache<TileKey, QDeadlineTimer> refreshCooldowns_{MemoryTileLimit};
    QMap<QObject*, QList<TileKey>> consumers_;
    QSet<TileKey> wanted_;
    QList<TileKey> queue_;
    QList<TileKey> refreshQueue_;
    QSet<TileKey> pending_;
    QHash<TileKey, RetryState> retries_;
    quint64 nextRetryTicket_ = 0;
    bool downloadsEnabled_ = true;
    QString cacheDir_;
};
