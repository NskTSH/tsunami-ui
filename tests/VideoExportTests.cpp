#include "ui/AnalysisPanel.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>

namespace {
QString Encoder()
{
    const QString configured = qEnvironmentVariable("TSUNAMI_TEST_FFMPEG");
    if (!configured.isEmpty() && QFileInfo(configured).isFile()) return configured;
    const QString path = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (!path.isEmpty()) return path;
    const QString winget = QDir::home().filePath(QStringLiteral("AppData/Local/Microsoft/WinGet/Links/ffmpeg.exe"));
    return QFileInfo(winget).isFile() ? winget : QString();
}

QString Probe(const QString& encoder)
{
    const QString path = QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
    if (!path.isEmpty()) return path;
    QFileInfo executable(encoder);
    if (executable.isSymLink()) executable.setFile(executable.symLinkTarget());
    const QString sibling = executable.dir().filePath(QStringLiteral("ffprobe.exe"));
    return QFileInfo(sibling).isFile() ? sibling : QString();
}

QString Sequence(const QString& parent, QString* error)
{
    const QString directory = QDir(parent).filePath(QStringLiteral("sequence"));
    const QVector<AnimationExportFrame> frames{{QStringLiteral("first"), 1.25},
        {QStringLiteral("middle"), 1.65}, {QStringLiteral("last"), 2.85}};
    AnalysisContext context;
    context.runId = QStringLiteral("video-regression");
    context.field = QStringLiteral("eta");
    context.units = QStringLiteral("m");
    return AnalysisExport::writeAnimationSequence(directory, frames, context,
        [](const AnimationExportFrame& frame, QImage* image, QString*) {
            *image = QImage(640, 360, QImage::Format_RGB32);
            image->fill(frame.datasetId == QStringLiteral("first") ? Qt::blue : Qt::red);
            return true;
        }, {}, error) ? directory : QString();
}
}

class VideoExportTests : public QObject {
    Q_OBJECT
private slots:
    void realEncoderRetainsNonuniformTiming();
    void cancellationDoesNotPublishAndExistingVideoIsPreserved();
};

void VideoExportTests::realEncoderRetainsNonuniformTiming()
{
    const QString encoder = Encoder();
    if (encoder.isEmpty()) QSKIP("Optional FFmpeg runtime unavailable; set TSUNAMI_TEST_FFMPEG for this integration gate.");
    QTemporaryDir root;
    QString error;
    const QString sequence = Sequence(root.path(), &error);
    QVERIFY2(!sequence.isEmpty(), qPrintable(error));
    const QString destination = root.filePath(QStringLiteral("result.mp4"));
    AnalysisPanel panel(nullptr, QStringLiteral("video-test"));
    QSignalSpy finished(&panel, &AnalysisPanel::videoExportFinished);
    QVERIFY2(panel.exportVideoSequence(sequence, destination, encoder, &error), qPrintable(error));
    QVERIFY(panel.isBusy());
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QVERIFY2(finished.first().at(0).toBool(), qPrintable(panel.statusText()));
    QVERIFY(!panel.isBusy());
    QVERIFY(QFileInfo(destination).size() > 0);
    QVERIFY(QFileInfo::exists(QDir(sequence).filePath(QStringLiteral("manifest.json"))));
    QCOMPARE(QDir(sequence).entryList({QStringLiteral(".tsunami-timing-*")}, QDir::Files | QDir::Hidden).size(), qsizetype(0));
    const QString probe = Probe(encoder);
    if (probe.isEmpty()) {
        // Decode the produced movie even when only the encoder is installed.
        QProcess decode;
        decode.start(encoder, {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-i"), destination,
            QStringLiteral("-f"), QStringLiteral("null"), QStringLiteral("-")});
        QVERIFY(decode.waitForFinished(15000));
        QCOMPARE(decode.exitCode(), 0);
        qWarning("MP4 decode passed; ffprobe unavailable so timestamp inspection was not executed.");
        return;
    }
    QProcess inspect;
    inspect.start(probe, {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-select_streams"), QStringLiteral("v:0"),
        QStringLiteral("-show_entries"), QStringLiteral("format=duration:frame=best_effort_timestamp_time"),
        QStringLiteral("-of"), QStringLiteral("json"), destination});
    QVERIFY(inspect.waitForFinished(15000));
    QCOMPARE(inspect.exitCode(), 0);
    const auto document = QJsonDocument::fromJson(inspect.readAllStandardOutput()).object();
    const auto frames = document.value(QStringLiteral("frames")).toArray();
    QVERIFY(frames.size() >= 4);
    const double first = frames.at(0).toObject().value(QStringLiteral("best_effort_timestamp_time")).toString().toDouble();
    const double second = frames.at(1).toObject().value(QStringLiteral("best_effort_timestamp_time")).toString().toDouble();
    const double third = frames.at(2).toObject().value(QStringLiteral("best_effort_timestamp_time")).toString().toDouble();
    const double final = frames.last().toObject().value(QStringLiteral("best_effort_timestamp_time")).toString().toDouble();
    QVERIFY(std::abs(first) < 0.06);
    QVERIFY2(std::abs(second - 0.4) < 0.06, qPrintable(QString::number(second, 'g', 17)));
    QVERIFY2(std::abs(third - 1.6) < 0.06, qPrintable(QString::number(third, 'g', 17)));
    QVERIFY2(std::abs(final - 2.8) < 0.06, qPrintable(QString::number(final, 'g', 17)));
    const double duration = document.value(QStringLiteral("format")).toObject().value(QStringLiteral("duration")).toString().toDouble();
    QVERIFY2(duration >= 2.75 && duration <= 2.95, qPrintable(QString::number(duration, 'g', 17)));
}

void VideoExportTests::cancellationDoesNotPublishAndExistingVideoIsPreserved()
{
    const QString encoder = Encoder();
    if (encoder.isEmpty()) QSKIP("Optional FFmpeg runtime unavailable.");
    QTemporaryDir root;
    QString error;
    const QString sequence = Sequence(root.path(), &error);
    QVERIFY2(!sequence.isEmpty(), qPrintable(error));
    AnalysisPanel panel(nullptr, QStringLiteral("cancel-test"));
    QSignalSpy finished(&panel, &AnalysisPanel::videoExportFinished);
    const QString destination = root.filePath(QStringLiteral("canceled.mp4"));
    QVERIFY2(panel.exportVideoSequence(sequence, destination, encoder, &error), qPrintable(error));
    panel.cancelWork();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
    QVERIFY(!finished.first().at(0).toBool());
    QVERIFY(!QFileInfo::exists(destination));
    QVERIFY(!panel.isBusy());
    QFile sentinel(destination);
    QVERIFY(sentinel.open(QIODevice::WriteOnly));
    QCOMPARE(sentinel.write("existing-video"), qint64(14));
    sentinel.close();
    QVERIFY(!panel.exportVideoSequence(sequence, destination, encoder, &error));
    QVERIFY(sentinel.open(QIODevice::ReadOnly));
    QCOMPARE(sentinel.readAll(), QByteArray("existing-video"));
    QCOMPARE(finished.count(), 1);
}

QTEST_MAIN(VideoExportTests)
#include "VideoExportTests.moc"
