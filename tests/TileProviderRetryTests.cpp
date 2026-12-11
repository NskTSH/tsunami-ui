#include "geo/TileProvider.h"

#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cstring>

namespace {

using Headers = QList<QPair<QByteArray, QByteArray>>;

class TileReply final : public QNetworkReply
{
public:
    TileReply(const QNetworkRequest& request, QObject* parent) : QNetworkReply(parent)
    {
        setRequest(request);
        setUrl(request.url());
        open(ReadOnly | Unbuffered);
    }

    void finish(const QByteArray& png, int status, const Headers& headers)
    {
        bytes_ = png;
        if (status != 0) setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        for (const auto& [name, value] : headers) setRawHeader(name, value);
        if (bytes_.isEmpty() && status == 0) setError(TimeoutError, QStringLiteral("Test timeout"));
        setFinished(true);
        emit finished();
    }

    void abort() override { finish({}, 0, {}); }

    qint64 bytesAvailable() const override
    {
        return bytes_.size() + QNetworkReply::bytesAvailable();
    }

private:
    qint64 readData(char* buffer, qint64 maximum) override
    {
        if (bytes_.isEmpty()) return -1;
        const qint64 count = std::min(maximum, qint64(bytes_.size()));
        std::memcpy(buffer, bytes_.constData(), static_cast<std::size_t>(count));
        bytes_.remove(0, count);
        return count;
    }

    QByteArray bytes_;
};

class TileNetwork final : public QNetworkAccessManager
{
public:
    QList<QNetworkRequest> requests;
    QList<TileReply*> inFlight;

    void finishFirst(const QByteArray& png = {}, int status = 0, const Headers& headers = {})
    {
        inFlight.takeFirst()->finish(png, status, headers);
    }

private:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override
    {
        auto* reply = new TileReply(request, this);
        requests.append(request);
        inFlight.append(reply);
        return reply;
    }
};

QByteArray TilePng(Qt::GlobalColor color = Qt::blue)
{
    QImage tile(TileProvider::TileSize, TileProvider::TileSize, QImage::Format_RGB32);
    tile.fill(color);
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly) || !tile.save(&buffer, "PNG")) return {};
    return png;
}

constexpr TileProvider::TileKey Key{6, 55, 23};

QByteArray HttpDate(const QDateTime& utc)
{
    return QLocale::c().toString(utc, QStringLiteral("ddd, dd MMM yyyy HH:mm:ss 'GMT'")).toLatin1();
}

} // namespace

class TileProviderRetryTests : public QObject
{
    Q_OBJECT

private slots:
    void recoversWithoutChangingDemand();
    void delaysAndCapsRepeatedFailures();
    void cancelsRetryWhenConsumerCloses();
    void retryWaitsForSharedDownloadSlot();
    void staleTileIsShownAndRevalidated();
    void expiresAndMaxAge_data();
    void expiresAndMaxAge();
    void legacyPngUsesSevenDayFallback();
    void treatsMismatchedSidecarAsStale();
    void revalidationReplacesTileWhenModified();
    void refreshWaitsForSlotAndKeepsTileOnTimeout();
    void keepsNewerSharedTile_data();
    void keepsNewerSharedTile();
};

void TileProviderRetryTests::recoversWithoutChangingDemand()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    TileNetwork network;
    TileProvider provider(nullptr, &network);
    provider.setCacheDir(cache.path());
    QObject view;
    QSignalSpy ready(&provider, &TileProvider::tileReady);
    const QByteArray png = TilePng();
    QVERIFY(!png.isEmpty());

    provider.setWantedTiles(&view, {Key});
    QCOMPARE(network.requests.size(), qsizetype(1));
    network.finishFirst();
    QCOMPARE(ready.size(), qsizetype(0));
    QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), qsizetype(2), 2000);
    QCOMPARE(network.requests.first().url(), network.requests.last().url());
    network.finishFirst(png);
    QCOMPARE(ready.size(), qsizetype(1));
    QVERIFY(!provider.cachedTile(Key).isNull());
}

void TileProviderRetryTests::delaysAndCapsRepeatedFailures()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    TileNetwork network;
    TileProvider provider(nullptr, &network);
    provider.setCacheDir(cache.path());
    QObject view;
    provider.setWantedTiles(&view, {Key});
    QCOMPARE(network.requests.size(), qsizetype(1));

    QElapsedTimer elapsed;
    elapsed.start();
    network.finishFirst();
    QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), qsizetype(2), 2000);
    QVERIFY(elapsed.elapsed() >= 500);

    elapsed.restart();
    network.finishFirst();
    QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), qsizetype(3), 2500);
    QVERIFY(elapsed.elapsed() >= 1000);

    network.finishFirst();
    QTest::qWait(2100);
    QCOMPARE(network.requests.size(), qsizetype(3));
    QVERIFY(provider.cachedTile(Key).isNull());
}

void TileProviderRetryTests::cancelsRetryWhenConsumerCloses()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    TileNetwork network;
    TileProvider provider(nullptr, &network);
    provider.setCacheDir(cache.path());
    {
        QObject view;
        provider.setWantedTiles(&view, {Key});
        QCOMPARE(network.requests.size(), qsizetype(1));
        network.finishFirst();
    }

    QTest::qWait(750);
    QCOMPARE(network.requests.size(), qsizetype(1));
}

void TileProviderRetryTests::retryWaitsForSharedDownloadSlot()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    TileNetwork first;
    TileNetwork second;
    TileProvider provider(nullptr, &first);
    TileProvider other(nullptr, &second);
    provider.setCacheDir(cache.path());
    other.setCacheDir(cache.path());
    QObject firstView;
    QObject secondView;
    const QByteArray png = TilePng();
    QVERIFY(!png.isEmpty());

    provider.setWantedTiles(&firstView, {Key});
    QCOMPARE(first.requests.size(), qsizetype(1));
    other.setWantedTiles(&secondView, {{6, 54, 23}, {6, 56, 23}});
    QCOMPARE(second.requests.size(), qsizetype(1));
    first.finishFirst();
    QCOMPARE(second.requests.size(), qsizetype(2));
    QTest::qWait(750);
    QCOMPARE(first.requests.size(), qsizetype(1));

    second.finishFirst(png);
    QTRY_COMPARE_WITH_TIMEOUT(first.requests.size(), qsizetype(2), 2000);
    first.finishFirst(png);
    second.finishFirst(png);
}

void TileProviderRetryTests::staleTileIsShownAndRevalidated()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    const QByteArray png = TilePng();
    const QByteArray etag = QByteArrayLiteral("W/\"osm-tile-a\"");
    const auto modified = HttpDate(QDateTime::currentDateTimeUtc().addDays(-2));
    {
        TileNetwork network;
        TileProvider provider(nullptr, &network);
        provider.setCacheDir(cache.path());
        QObject view;
        provider.setWantedTiles(&view, {Key});
        QCOMPARE(network.requests.size(), qsizetype(1));
        network.finishFirst(png, 200,
                            {{"ETag", etag}, {"Last-Modified", modified}, {"Cache-Control", "max-age=0"}});
    }

    QFile file(cache.filePath(QStringLiteral("6/55/23.png")));
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.setFileTime(QDateTime::currentDateTimeUtc().addDays(-14), QFileDevice::FileModificationTime));
    file.close();
    const auto pngTime = QFileInfo(file.fileName()).lastModified();
    {
        TileNetwork network;
        TileProvider provider(nullptr, &network);
        provider.setCacheDir(cache.path());
        const auto displayed = provider.cachedTile(Key);
        QVERIFY(!displayed.isNull());
        QCOMPARE(displayed.toImage().pixelColor(0, 0), QColor(Qt::blue));
        QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), qsizetype(1), 500);
        QVERIFY(!provider.cachedTile(Key).isNull());
        QCOMPARE(network.requests.first().rawHeader("If-None-Match"), etag);
        QCOMPARE(network.requests.first().rawHeader("If-Modified-Since"), modified);
        QVERIFY(network.requests.first().rawHeader("User-Agent").startsWith("TsunamiSimUI/"));
        QVERIFY(!network.requests.first().hasRawHeader("Cache-Control"));
        QVERIFY(!network.requests.first().hasRawHeader("Pragma"));
        network.finishFirst({}, 304, {{"Cache-Control", "max-age=3600"}});

        QVERIFY(!provider.cachedTile(Key).isNull());
        QTest::qWait(50);
        QCOMPARE(network.requests.size(), qsizetype(1));
        QCOMPARE(QFileInfo(file.fileName()).lastModified(), pngTime);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), png);
        file.close();
    }
    TileNetwork network;
    TileProvider provider(nullptr, &network);
    provider.setCacheDir(cache.path());
    QVERIFY(!provider.cachedTile(Key).isNull());
    QTest::qWait(50);
    QVERIFY(network.requests.isEmpty());
}

void TileProviderRetryTests::expiresAndMaxAge_data()
{
    QTest::addColumn<Headers>("headers");
    QTest::addColumn<bool>("expired");
    const auto now = QDateTime::currentDateTimeUtc();
    const auto past = HttpDate(now.addSecs(-60));
    const auto future = HttpDate(now.addSecs(3600));
    QTest::newRow("expires-future") << Headers{{"Expires", future}} << false;
    QTest::newRow("expires-past") << Headers{{"Expires", past}} << true;
    QTest::newRow("max-age-overrides-past-expires")
        << Headers{{"Expires", past}, {"Cache-Control", "public, MAX-AGE = 3600"}} << false;
    QTest::newRow("expired-max-age-overrides-future-expires")
        << Headers{{"Expires", future}, {"Cache-Control", "max-age=0"}} << true;
    QTest::newRow("age-can-exhaust-max-age")
        << Headers{{"Cache-Control", "max-age=600"}, {"Age", "700"}} << true;
    QTest::newRow("fallback-when-headers-absent") << Headers{} << false;
}

void TileProviderRetryTests::expiresAndMaxAge()
{
    QFETCH(Headers, headers);
    QFETCH(bool, expired);
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    TileNetwork network;
    TileProvider provider(nullptr, &network);
    provider.setCacheDir(cache.path());
    QObject view;
    provider.setWantedTiles(&view, {Key});
    QCOMPARE(network.requests.size(), qsizetype(1));
    network.finishFirst(TilePng(), 200, headers);
    QVERIFY(!provider.cachedTile(Key).isNull());
    if (expired) {
        QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), qsizetype(2), 500);
    } else {
        QTest::qWait(50);
        QCOMPARE(network.requests.size(), qsizetype(1));
    }
}

void TileProviderRetryTests::legacyPngUsesSevenDayFallback()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    QVERIFY(QDir(cache.path()).mkpath(QStringLiteral("6/55")));
    const auto png = TilePng();
    const auto now = QDateTime::currentDateTimeUtc();
    for (const int days : {6, 8}) {
        QFile file(cache.filePath(QStringLiteral("6/55/%1.png").arg(days)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(png), png.size());
        file.close();
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(now.addDays(-days), QFileDevice::FileModificationTime));
    }

    TileNetwork network;
    TileProvider provider(nullptr, &network);
    provider.setCacheDir(cache.path());
    QVERIFY(!provider.cachedTile({6, 55, 6}).isNull());
    QVERIFY(!provider.cachedTile({6, 55, 8}).isNull());
    QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), qsizetype(1), 500);
    QCOMPARE(network.requests.first().url().path(), QStringLiteral("/6/55/8.png"));
    QVERIFY(!network.requests.first().hasRawHeader("If-None-Match"));
    QVERIFY(!network.requests.first().hasRawHeader("If-Modified-Since"));
}

void TileProviderRetryTests::revalidationReplacesTileWhenModified()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    TileNetwork network;
    TileProvider provider(nullptr, &network);
    provider.setCacheDir(cache.path());
    QObject view;
    QSignalSpy ready(&provider, &TileProvider::tileReady);
    provider.setWantedTiles(&view, {Key});
    QCOMPARE(network.requests.size(), qsizetype(1));
    network.finishFirst(TilePng(), 200, {{"Cache-Control", "max-age=0"}, {"ETag", "\"initial\""}});
    QCOMPARE(ready.size(), qsizetype(1));
    QCOMPARE(provider.cachedTile(Key).toImage().pixelColor(0, 0), QColor(Qt::blue));
    QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), qsizetype(2), 500);
    QCOMPARE(network.requests.last().rawHeader("If-None-Match"), QByteArray("\"initial\""));
    const auto revised = TilePng(Qt::red);
    network.finishFirst(revised, 200, {{"Cache-Control", "max-age=3600"}, {"ETag", "\"revised\""}});
    QCOMPARE(ready.size(), qsizetype(2));
    QCOMPARE(provider.cachedTile(Key).toImage().pixelColor(0, 0), QColor(Qt::red));
    QFile file(cache.filePath(QStringLiteral("6/55/23.png")));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), revised);
}

void TileProviderRetryTests::treatsMismatchedSidecarAsStale()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    {
        TileNetwork network;
        TileProvider provider(nullptr, &network);
        provider.setCacheDir(cache.path());
        QObject view;
        provider.setWantedTiles(&view, {Key});
        QCOMPARE(network.requests.size(), qsizetype(1));
        network.finishFirst(TilePng(), 200, {{"Cache-Control", "max-age=3600"}, {"ETag", "\"old\""}});
    }

    // Simulate interruption between writing the new PNG and its HTTP metadata.
    QFile file(cache.filePath(QStringLiteral("6/55/23.png")));
    const auto newPng = TilePng(Qt::red);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(newPng), newPng.size());
    file.close();

    TileNetwork network;
    TileProvider provider(nullptr, &network);
    provider.setCacheDir(cache.path());
    const auto cached = provider.cachedTile(Key);
    QVERIFY(!cached.isNull());
    QCOMPARE(cached.toImage().pixelColor(0, 0), QColor(Qt::red));
    QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), qsizetype(1), 500);
    QVERIFY(!network.requests.first().hasRawHeader("If-None-Match"));
    QVERIFY(!network.requests.first().hasRawHeader("If-Modified-Since"));
}

void TileProviderRetryTests::refreshWaitsForSlotAndKeepsTileOnTimeout()
{
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    TileNetwork network;
    TileNetwork otherNetwork;
    TileProvider provider(nullptr, &network);
    TileProvider other(nullptr, &otherNetwork);
    provider.setCacheDir(cache.path());
    other.setCacheDir(cache.path());
    QObject view;
    QObject otherView;
    provider.setWantedTiles(&view, {Key});
    QCOMPARE(network.requests.size(), qsizetype(1));
    const auto png = TilePng();
    network.finishFirst(png, 200, {{"Cache-Control", "max-age=0"}, {"ETag", "\"stale\""}});
    provider.setWantedTiles(&view, {});

    other.setWantedTiles(&otherView, {{6, 54, 23}, {6, 56, 23}});
    QCOMPARE(otherNetwork.requests.size(), qsizetype(2));
    QVERIFY(!provider.cachedTile(Key).isNull());
    QTest::qWait(50);
    QCOMPARE(network.requests.size(), qsizetype(1));

    otherNetwork.finishFirst(png);
    QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), qsizetype(2), 500);
    QCOMPARE(network.requests.last().rawHeader("If-None-Match"), QByteArray("\"stale\""));
    network.finishFirst();
    for (int lookup = 0; lookup < 3; ++lookup) {
        QCOMPARE(provider.cachedTile(Key).toImage().pixelColor(0, 0), QColor(Qt::blue));
        QTest::qWait(200);
        QCOMPARE(network.requests.size(), qsizetype(2));
    }
    otherNetwork.finishFirst(png);
}

void TileProviderRetryTests::keepsNewerSharedTile_data()
{
    QTest::addColumn<int>("lateStatus");
    QTest::newRow("late-304") << 304;
    QTest::newRow("late-200") << 200;
}

void TileProviderRetryTests::keepsNewerSharedTile()
{
    QFETCH(int, lateStatus);
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    TileNetwork firstNetwork;
    TileNetwork secondNetwork;
    TileProvider first(nullptr, &firstNetwork);
    TileProvider second(nullptr, &secondNetwork);
    first.setCacheDir(cache.path());
    second.setCacheDir(cache.path());
    QObject view;
    first.setWantedTiles(&view, {Key});
    QCOMPARE(firstNetwork.requests.size(), qsizetype(1));
    firstNetwork.finishFirst(TilePng(), 200, {{"Cache-Control", "max-age=0"}, {"ETag", "\"initial\""}});

    QCOMPARE(first.cachedTile(Key).toImage().pixelColor(0, 0), QColor(Qt::blue));
    QCOMPARE(second.cachedTile(Key).toImage().pixelColor(0, 0), QColor(Qt::blue));
    QTRY_COMPARE_WITH_TIMEOUT(firstNetwork.requests.size(), qsizetype(2), 500);
    QTRY_COMPARE_WITH_TIMEOUT(secondNetwork.requests.size(), qsizetype(1), 500);
    const auto newPng = TilePng(Qt::red);
    secondNetwork.finishFirst(newPng, 200, {{"Cache-Control", "max-age=3600"}, {"ETag", "\"new\""}});
    const bool notModified = lateStatus == 304;
    firstNetwork.finishFirst(notModified ? QByteArray{} : TilePng(Qt::green), lateStatus,
                            {{"Cache-Control", "max-age=3600"}, {"ETag", notModified ? "\"initial\"" : "\"late\""}});

    const auto cached = first.cachedTile(Key);
    QVERIFY(!cached.isNull());
    QCOMPARE(cached.toImage().pixelColor(0, 0), QColor(Qt::red));
    QFile file(cache.filePath(QStringLiteral("6/55/23.png")));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), newPng);
}

QTEST_MAIN(TileProviderRetryTests)
#include "TileProviderRetryTests.moc"
