#include "ui/AnimationPlayer.h"
#include "ui/AnimationPlaybackSchedule.h"
#include "model/ResultDataset.h"
#include "model/Project.h"
#include "ui/MainWindow.h"
#include "UiRetirementTestOwner.h"
#include "ui/GridViewerWidget.h"
#include "ui/GridScene.h"

#include <QApplication>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>

#include <cmath>
#include <limits>
#include <memory>

namespace {
constexpr std::int64_t Second = 1000000000;

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

QString Sha(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QJsonObject Artifact(const QString& id, const QString& path, const QByteArray& bytes,
                     const QJsonArray& shape, const QString& dtype)
{
    return {{"id", id}, {"path", path}, {"dtype", dtype}, {"media_type", "text/plain; charset=utf-8"},
        {"required", true}, {"sha256", Sha(bytes)}, {"shape", shape}, {"size_bytes", static_cast<double>(bytes.size())}};
}

// Tiny manifest-owned fixture: independent nonuniform physical samples 0,1,4
// for ETA/U, plus a static maximum. No numerical solver or machine profile.
QString Package(const QString& root, const QString& runId)
{
    const QString path = QDir(root).filePath(runId);
    if (!QDir().mkpath(QDir(path).filePath("results"))) return {};
    QByteArray index = QString("NSKTSH-RESULT-INDEX-V1\nschema_version=1\nrun_id=%1\ndataset_count=7\n").arg(runId).toUtf8();
    QJsonArray artifacts;
    const double times[]{0.0, 1.0, 4.0};
    for (int item = 0; item < 7; ++item) {
        const int frame = item == 6 ? 2 : item % 3;
        const QString id = item == 6 ? QStringLiteral("maximum") : QString("%1_%2").arg(item < 3 ? "eta" : "u").arg(frame);
        const QString type = item == 6 ? QStringLiteral("maximum_water_surface_elevation")
            : item < 3 ? QStringLiteral("water_surface_elevation") : QStringLiteral("velocity_u");
        const QString units = item >= 3 && item < 6 ? QStringLiteral("m/s") : QStringLiteral("m");
        const QString file = QStringLiteral("results/%1.txt").arg(id);
        const QByteArray values = QString("%1 2\n3 4\n").arg(item + 1).toUtf8();
        if (!Write(QDir(path).filePath(file), values)) return {};
        artifacts.append(Artifact(id, file, values, QJsonArray{2, 2}, "float64-text-matrix"));
        const auto add = [&](const char* key, const QString& value) {
            index += QString("dataset.%1.%2=%3\n").arg(item).arg(QLatin1String(key), value).toUtf8();
        };
        add("id", id); add("artifact_id", id); add("dataset_type", type);
        add("timestep", QString::number(frame)); add("time_seconds", QString::number(times[frame], 'g', 17));
        add("rows", "2"); add("columns", "2"); add("orientation", "x_rows_y_columns");
        add("dtype", "float64"); add("units", units); add("horizontal_crs", "local_cartesian_unspecified");
        add("vertical_datum", "simulation_input_unspecified"); add("sha256", Sha(values));
    }
    artifacts.append(Artifact("result_index", "results/index.v1", index, QJsonArray{7}, "result-index-v1"));
    const QJsonObject manifest{{"artifacts", artifacts}, {"build", QJsonObject{}}, {"effective_config", QJsonObject{}},
        {"finished_at_utc", "2026-11-07T00:00:01Z"}, {"run_id", runId}, {"runtime", QJsonObject{}}, {"schema_version", 1},
        {"started_at_utc", "2026-11-07T00:00:00Z"}, {"terminal_outcome", QJsonObject{{"code", "completed"},
            {"details", QJsonArray{}}, {"exit_code", 0}, {"message", "playback fixture"}, {"status", "completed"}}}};
    if (!Write(QDir(path).filePath("results/index.v1"), index) ||
        !Write(QDir(path).filePath("run_manifest.json"), QJsonDocument(manifest).toJson(QJsonDocument::Compact))) return {};
    return path;
}
}

class AnimationPlaybackTests : public QObject
{
    Q_OBJECT
private:
    UiRetirementTestOwner retirement_;
private slots:
    void cleanup() { retirement_.finishOrFail(__FILE__, __LINE__); }
private slots:
    void nonuniformPhysicalScheduleAndLateTicks();
    void pauseResumeSpeedAndSeekKeepFractionalTime();
    void loopTailAndNonloopFinalSampleAreExplicit();
    void invalidPhysicalAxesNeverBecomeFrameTime();
    void playerModesUseAdmittedTimesAndKeepCompatibility();
    void delayedDeliverySkipsToDueFrameAndPauseCancelsTimer();
    void seekStopFieldAndSourceInvalidateStaleCompletions();
    void staticUnknownAndDestroyedSourcesCannotPlayPhysicalTime();
    void restoredSettingsDoNotStartPlayback();
    void workspacePlaybackCodecIsStrictOptionalAndTransactional();
    void workspaceSettingsShareUndoAndReopenWithoutAutoplay();
    void workspaceAsyncPublicationRejectsOldSelectionBeforeMapChanges();
};

void AnimationPlaybackTests::nonuniformPhysicalScheduleAndLateTicks()
{
    AnimationPlaybackSchedule schedule;
    QVERIFY(schedule.configure({0.0, 1.0, 4.0}));
    schedule.setLooping(false, 0);
    schedule.play(0);
    QCOMPARE(schedule.frameAt(Second - 1), 0);
    QCOMPARE(schedule.frameAt(Second), 1);
    QCOMPARE(schedule.frameAt(4 * Second - 1), 1);
    QCOMPARE(schedule.frameAt(4 * Second), 2);
    // No intermediate timer callback is needed to reach the correct sample.
    QCOMPARE(schedule.frameAt(3 * Second), 1);
    QCOMPARE(schedule.millisecondsUntilNext(3 * Second), 1000);
    QCOMPARE(schedule.frameAt(20 * Second), 2);
    QVERIFY(schedule.finished(20 * Second));
    // Absolute timestamps may start far from zero; their differences own timing.
    QVERIFY(schedule.configure({1000.0, 1001.0, 1004.0}));
    schedule.play(0);
    QCOMPARE(schedule.frameAt(Second), 1);
}

void AnimationPlaybackTests::pauseResumeSpeedAndSeekKeepFractionalTime()
{
    AnimationPlaybackSchedule schedule;
    QVERIFY(schedule.configure({0.0, 1.0, 4.0}));
    schedule.setLooping(false, 0);
    schedule.play(0);
    schedule.pause(400000000);
    QCOMPARE(schedule.position(99 * Second), 0.4);
    schedule.play(Second);
    QCOMPARE(schedule.frameAt(1600000000), 1);
    QVERIFY(schedule.setSpeed(2.0, 1600000000));
    QCOMPARE(schedule.position(2600000000), 3.0);
    QCOMPARE(schedule.millisecondsUntilNext(2600000000), 500);
    QCOMPARE(schedule.frameAt(3100000000), 2);
    QVERIFY(schedule.seek(0, 4 * Second));
    QCOMPARE(schedule.frameAt(4400000000), 0);
    QCOMPARE(schedule.frameAt(4500000000), 1);
    QVERIFY(!schedule.setSpeed(0.0, 4500000000));
    QVERIFY(!schedule.setSpeed(std::numeric_limits<double>::quiet_NaN(), 4500000000));
    QCOMPARE(schedule.speed(), 2.0);
    QVERIFY(!schedule.seek(100, 4500000000));
    QCOMPARE(schedule.frameAt(4500000000), 1);
}

void AnimationPlaybackTests::loopTailAndNonloopFinalSampleAreExplicit()
{
    AnimationPlaybackSchedule schedule;
    QVERIFY(schedule.configure({0.0, 1.0, 4.0}));
    schedule.play(0);
    QCOMPARE(schedule.frameAt(6999999999), 2);
    QCOMPARE(schedule.frameAt(7 * Second), 0);
    QCOMPARE(schedule.frameAt(8 * Second), 1);
    QCOMPARE(schedule.frameAt(70 * Second), 0);
    QVERIFY(!schedule.finished(70 * Second));
    schedule.setLooping(false, 8500000000);
    QCOMPARE(schedule.position(8500000000), 1.5);
    QCOMPARE(schedule.frameAt(11 * Second), 2);
    QVERIFY(schedule.finished(11 * Second));
    schedule.pause(11 * Second);
    QCOMPARE(schedule.frameAt(100 * Second), 2);
}

void AnimationPlaybackTests::invalidPhysicalAxesNeverBecomeFrameTime()
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    for (const auto& times : std::vector<std::vector<double>>{{}, {0.0}, {0.0, 0.0}, {0.0, 4.0, 1.0},
             {-1.0, 0.0}, {0.0, nan, 4.0}, {0.0, infinity}, {0.0, 1e308}}) {
        AnimationPlaybackSchedule schedule;
        QVERIFY(!schedule.configure(times));
        QVERIFY(!schedule.valid());
        schedule.play(0);
        QVERIFY(!schedule.running());
    }
}

void AnimationPlaybackTests::playerModesUseAdmittedTimesAndKeepCompatibility()
{
    QTemporaryDir root;
    ResultDataset data;
    QString error;
    QVERIFY2(data.loadRunPackage(Package(root.path(), "modes"), "modes", &error), qPrintable(error));
    AnimationPlayer player;
    player.setSelectedDataset(&data, "eta_0");
    QCOMPARE(player.playbackMode(), AnimationPlayer::PlaybackMode::FrameIndex);
    QVERIFY(player.physicalPlaybackAvailable());
    auto* mode = player.findChild<QComboBox*>("timelinePlaybackMode");
    QVERIFY(mode && mode->count() == 2);
    player.setPlaybackMode(AnimationPlayer::PlaybackMode::PhysicalTime);
    QCOMPARE(mode->currentIndex(), 1);
    QVERIFY(player.findChild<QLabel*>("timelineFrameLabel")->text().contains("physical-time"));
    player.setPlaybackSpeed(10.0);
    player.play();
    QVERIFY(player.isPlaying());
    auto* timer = player.findChild<QTimer*>("timelineTimer");
    QVERIFY(timer && timer->isSingleShot() && timer->timerType() == Qt::PreciseTimer);
    // Timer periods are absolute deadlines, not a recurring 10/100 ms tick.
    QVERIFY(timer->interval() > 10);
    player.pause();
    player.setPlaybackMode(AnimationPlayer::PlaybackMode::FrameIndex);
    player.play();
    QVERIFY(timer->interval() <= 10);
    QCOMPARE(player.currentDatasetId(), QStringLiteral("eta_0"));
    QVERIFY(QMetaObject::invokeMethod(&player, "onTimerTick", Qt::DirectConnection));
    QCOMPARE(player.currentDatasetId(), QStringLiteral("eta_1"));
    player.pause();
}

void AnimationPlaybackTests::delayedDeliverySkipsToDueFrameAndPauseCancelsTimer()
{
    QTemporaryDir root;
    ResultDataset data;
    QString error;
    QVERIFY2(data.loadRunPackage(Package(root.path(), "late"), "late", &error), qPrintable(error));
    AnimationPlayer player;
    player.setSelectedDataset(&data, "eta_0");
    player.setPlaybackMode(AnimationPlayer::PlaybackMode::PhysicalTime);
    player.setPlaybackSpeed(10.0);
    player.setLoopEnabled(false);
    QSignalSpy requests(&player, &AnimationPlayer::datasetSelectionRequested);
    player.play();
    // Hold the event loop while an imagined decoder is busy. One late callback
    // must select t=4, not advance only one frame and accumulate 350 ms drift.
    QTest::qSleep(450);
    QVERIFY(QMetaObject::invokeMethod(&player, "onTimerTick", Qt::DirectConnection));
    QCOMPARE(player.currentDatasetId(), QStringLiteral("eta_2"));
    QCOMPARE(requests.size(), 1);
    QVERIFY(!player.isPlaying());
    QVERIFY(player.acceptPresentedDataset(&data, "eta_2", requests.first().at(1).toULongLong()));
    QVERIFY(!player.findChild<QTimer*>("timelineTimer")->isActive());
    QVERIFY(QMetaObject::invokeMethod(&player, "onTimerTick", Qt::DirectConnection));
    QCOMPARE(requests.size(), 1);
    player.seekToFrame(0);
    player.play();
    player.pause();
    const qsizetype count = requests.size();
    QVERIFY(QMetaObject::invokeMethod(&player, "onTimerTick", Qt::DirectConnection));
    QCOMPARE(requests.size(), count);
    // Pause arriving before the delayed timer retains elapsed time. Resume
    // catches up immediately, rather than waiting for another boundary.
    player.play();
    QTest::qSleep(450);
    player.pause();
    QCOMPARE(player.currentDatasetId(), QStringLiteral("eta_0"));
    player.play();
    QCOMPARE(player.currentDatasetId(), QStringLiteral("eta_2"));
    QVERIFY(!player.isPlaying());
    QCOMPARE(requests.size(), count + 1);
}

void AnimationPlaybackTests::seekStopFieldAndSourceInvalidateStaleCompletions()
{
    QTemporaryDir root;
    ResultDataset first, second;
    QString error;
    QVERIFY2(first.loadRunPackage(Package(root.path(), "first"), "first", &error), qPrintable(error));
    QVERIFY2(second.loadRunPackage(Package(root.path(), "second"), "second", &error), qPrintable(error));
    AnimationPlayer player;
    player.setSelectedDataset(&first, "eta_0");
    player.seekToFrame(1);
    const quint64 old = player.selectionGeneration();
    player.seekToFrame(2);
    const quint64 latest = player.selectionGeneration();
    QVERIFY(latest > old);
    QVERIFY(!player.acceptPresentedDataset(&first, "eta_1", old));
    // Legacy feedback also cannot rewind an outstanding newer request.
    player.setSelectedDataset(&first, "eta_1");
    QCOMPARE(player.currentDatasetId(), QStringLiteral("eta_2"));
    QVERIFY(player.acceptPresentedDataset(&first, "eta_2", latest));
    player.stop();
    QCOMPARE(player.currentDatasetId(), QStringLiteral("eta_0"));
    QVERIFY(!player.acceptPresentedDataset(&first, "eta_2", latest));
    const quint64 beforeField = player.selectionGeneration();
    player.setSelectedDataset(&first, "u_0");
    QVERIFY(player.selectionGeneration() > beforeField);
    QVERIFY(!player.acceptPresentedDataset(&first, "eta_0", beforeField));
    player.play();
    player.setSelectedDataset(&second, "eta_0");
    QVERIFY(!player.isPlaying());
    QVERIFY(!player.acceptPresentedDataset(&first, "u_0", player.selectionGeneration()));
    const quint64 source = player.selectionGeneration();
    QVERIFY(!player.acceptPresentedDataset(&second, "eta_0", source - 1));
    QVERIFY(player.acceptPresentedDataset(&second, "eta_0", source));
}

void AnimationPlaybackTests::staticUnknownAndDestroyedSourcesCannotPlayPhysicalTime()
{
    QTemporaryDir root;
    auto data = std::make_unique<ResultDataset>();
    QString error;
    QVERIFY2(data->loadRunPackage(Package(root.path(), "unavailable"), "unavailable", &error), qPrintable(error));
    AnimationPlayer player;
    player.setPlaybackMode(AnimationPlayer::PlaybackMode::PhysicalTime);
    player.setSelectedDataset(data.get(), "maximum");
    QVERIFY(!player.physicalPlaybackAvailable());
    QVERIFY(!player.physicalPlaybackUnavailableReason().isEmpty());
    player.play();
    QVERIFY(!player.isPlaying());
    const QString standalone = root.filePath("unknown.txt");
    QVERIFY(Write(standalone, "1 2\n3 4\n"));
    ResultDataset unknown;
    QVERIFY(unknown.loadSingleFile(standalone));
    player.setResultDataset(&unknown);
    QVERIFY(!player.physicalPlaybackAvailable());
    player.play();
    QVERIFY(!player.isPlaying());
    player.setSelectedDataset(data.get(), "eta_0");
    player.play();
    QVERIFY(player.isPlaying());
    data.reset();
    QVERIFY(!player.isPlaying());
    QVERIFY(player.currentDatasetId().isEmpty());
    QVERIFY(!player.findChild<QTimer*>("timelineTimer")->isActive());
}

void AnimationPlaybackTests::restoredSettingsDoNotStartPlayback()
{
    AnimationPlayer player;
    QSignalSpy changed(&player, &AnimationPlayer::playbackSettingsChanged);
    player.setPlaybackMode(AnimationPlayer::PlaybackMode::PhysicalTime);
    player.setPlaybackSpeed(2.5);
    player.setLoopEnabled(false);
    QCOMPARE(changed.size(), 3);
    QCOMPARE(player.playbackMode(), AnimationPlayer::PlaybackMode::PhysicalTime);
    QCOMPARE(player.playbackSpeed(), 2.5);
    QVERIFY(!player.loopEnabled());
    QVERIFY(!player.isPlaying());
    player.setPlaybackSpeed(std::numeric_limits<double>::quiet_NaN());
    player.setPlaybackSpeed(1000.0);
    QCOMPARE(player.playbackSpeed(), 2.5);
    QCOMPARE(changed.size(), 3);
}

void AnimationPlaybackTests::workspacePlaybackCodecIsStrictOptionalAndTransactional()
{
    WorkspaceDocument document;
    QString error;
    const QString view = document.views().front().id;
    const WorkspacePlaybackSettings settings{QStringLiteral("physical_time"), 2.5, false};
    QVERIFY2(document.setPlaybackSettings(view, settings, &error), qPrintable(error));
    const QByteArray bytes = document.encode(&error);
    QVERIFY2(!bytes.isEmpty(), qPrintable(error));
    WorkspaceDocument decoded;
    QVERIFY2(WorkspaceDocument::decode(bytes, &decoded, nullptr, &error), qPrintable(error));
    QVERIFY(decoded.view(view)->playback == settings);
    const QString duplicate = decoded.addView();
    QVERIFY(decoded.view(duplicate)->playback == settings);
    for (const auto& invalid : QList<QJsonObject>{{{"mode", "seconds"}, {"speed", 2.0}, {"loop", false}},
             {{"mode", "physical_time"}, {"speed", "2"}, {"loop", false}},
             {{"mode", "physical_time"}, {"speed", 0.0}, {"loop", false}},
             {{"mode", "physical_time"}, {"speed", 11.0}, {"loop", false}},
             {{"mode", "physical_time"}, {"speed", 2.0}, {"loop", 1}},
             {{"mode", "physical_time"}, {"speed", 2.0}, {"loop", false}, {"playing", true}}}) {
        auto root = QJsonDocument::fromJson(bytes).object();
        auto views = root.value("views").toArray();
        auto first = views[0].toObject(); first.insert("playback", invalid); views[0] = first; root.insert("views", views);
        const QByteArray previous = decoded.encode();
        QVERIFY(!WorkspaceDocument::decode(QJsonDocument(root).toJson(), &decoded, nullptr, &error));
        QCOMPARE(decoded.encode(), previous);
    }
    auto root = QJsonDocument::fromJson(bytes).object();
    auto views = root.value("views").toArray();
    auto first = views[0].toObject(); first.remove("playback"); views[0] = first; root.insert("views", views);
    QVERIFY2(WorkspaceDocument::decode(QJsonDocument(root).toJson(), &decoded, nullptr, &error), qPrintable(error));
    QVERIFY(decoded.view(view)->playback == WorkspacePlaybackSettings{});
}

void AnimationPlaybackTests::workspaceSettingsShareUndoAndReopenWithoutAutoplay()
{
    QTemporaryDir root;
    auto project = QSharedPointer<Project>::create();
    const QString view = project->views().front().id;
    MainWindow first(project, view, nullptr, retirement_.coordinator()), second(project, view, nullptr, retirement_.coordinator());
    auto* a = first.findChild<AnimationPlayer*>();
    auto* b = second.findChild<AnimationPlayer*>();
    QVERIFY(a && b);
    a->setPlaybackMode(AnimationPlayer::PlaybackMode::PhysicalTime);
    a->setPlaybackSpeed(2.5);
    a->setLoopEnabled(false);
    QCOMPARE(project->view(view)->playback.mode, QStringLiteral("physical_time"));
    QCOMPARE(b->playbackMode(), AnimationPlayer::PlaybackMode::PhysicalTime);
    QCOMPARE(b->playbackSpeed(), 2.5);
    QVERIFY(!b->loopEnabled());
    QVERIFY(project->undo());
    QVERIFY(a->loopEnabled() && b->loopEnabled());
    QVERIFY(project->redo());
    QVERIFY(!a->loopEnabled() && !b->loopEnabled());
    const QString path = root.filePath("playback.tsunamiproj");
    QString error;
    QVERIFY2(project->saveProject(path, &error), qPrintable(error));
    auto reopened = QSharedPointer<Project>::create();
    QVERIFY2(reopened->loadProject(path, &error), qPrintable(error));
    MainWindow restored(reopened, view, nullptr, retirement_.coordinator());
    auto* player = restored.findChild<AnimationPlayer*>();
    QVERIFY(player);
    QCOMPARE(player->playbackMode(), AnimationPlayer::PlaybackMode::PhysicalTime);
    QCOMPARE(player->playbackSpeed(), 2.5);
    QVERIFY(!player->loopEnabled());
    QVERIFY(!player->isPlaying());
}

void AnimationPlaybackTests::workspaceAsyncPublicationRejectsOldSelectionBeforeMapChanges()
{
    QTemporaryDir root;
    const QString package = Package(root.path(), "async-map");
    auto project = QSharedPointer<Project>::create();
    QString error;
    QVERIFY2(!project->addResultPackageLayers({}, package, &error).isEmpty(), qPrintable(error));
    const QString view = project->views().front().id;
    QString etaLayer, uLayer;
    for (const auto& layer : project->layers()) {
        if (layer.datasetId == "eta_0") etaLayer = layer.id;
        if (layer.datasetId == "u_0") uLayer = layer.id;
    }
    QVERIFY(!etaLayer.isEmpty() && !uLayer.isEmpty());
    const auto states = project->view(view)->layers;
    for (auto state : states) { state.visible = state.layerId == etaLayer; QVERIFY(project->setLayerState(view, state, &error)); }
    MainWindow window(project, view, nullptr, retirement_.coordinator());
    auto* viewer = window.findChild<GridViewerWidget*>();
    QVERIFY(viewer);
    QVERIFY2(viewer->selectWorkspaceResult(etaLayer, "eta_0", &error), qPrintable(error));
    QTRY_COMPARE_WITH_TIMEOUT(viewer->activeDatasetId(), QStringLiteral("eta_0"), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(viewer->activeFrame() != nullptr, 10000);
    auto* dataset = viewer->activeResultDataset();
    QVERIFY(dataset);
    dataset->setCacheCapacity(1);
    QVERIFY(dataset->frame("eta_0"));
    QVERIFY(!project->cachedResultFrame(package, "eta_1"));
    auto* player = viewer->animationPlayer();
    player->setPlaybackMode(AnimationPlayer::PlaybackMode::PhysicalTime);
    player->setLoopEnabled(false);
    qint64 publicationTime = 0;
    double positionBeforeFeedback = -1.0;
    const auto timingConnection = connect(player, &AnimationPlayer::frameChanged, &window, [&] {
        publicationTime = player->now();
        positionBeforeFeedback = player->schedule_.position(publicationTime);
    });
    player->play();
    QTest::qSleep(1100);
    // A speed edit may synchronously publish a due frame. The resulting
    // viewChanged must not restore the previous document speed over this edit.
    player->setPlaybackSpeed(2.5);
    QCOMPARE(project->view(view)->playback.speed, 2.5);
    QCOMPARE(player->playbackSpeed(), 2.5);
    QVERIFY(positionBeforeFeedback > 1.0);
    QCOMPARE(player->schedule_.position(publicationTime), positionBeforeFeedback);
    disconnect(timingConnection);
    player->setLoopEnabled(true);
    player->play();
    QVERIFY(player->isPlaying());
    const qint64 beforeCamera = player->now();
    const double positionBeforeCamera = player->schedule_.position(beforeCamera);
    const auto viewBeforeCamera = *project->view(view);
    auto camera = viewBeforeCamera.camera; camera.zoom *= 1.01;
    QVERIFY(project->setViewLayout(view, viewBeforeCamera.geometry, viewBeforeCamera.windowState, camera, &error));
    QVERIFY(player->isPlaying());
    QCOMPARE(player->schedule_.position(beforeCamera), positionBeforeCamera);
    player->stop();
    dataset->setCacheCapacity(1);
    const auto oldFrame = dataset->frame("eta_1");
    QVERIFY(oldFrame);
    QSignalSpy requests(player, &AnimationPlayer::datasetSelectionRequested);
    player->seekToFrame(1);
    const quint64 old = player->selectionGeneration();
    player->seekToFrame(2);
    QCOMPARE(requests.size(), 2);
    QCOMPARE(project->view(view)->resultSelection.datasetId, QStringLiteral("eta_2"));
    QTRY_COMPARE_WITH_TIMEOUT(viewer->activeDatasetId(), QStringLiteral("eta_2"), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(viewer->activeFrame() != nullptr, 10000);
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 3.0);
    WorkspaceLayerState state;
    for (const auto& current : project->view(view)->layers) if (current.layerId == etaLayer) state = current;
    QVERIFY(!viewer->presentWorkspaceResult(etaLayer, dataset, "eta_1", oldFrame, state, old));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 3.0);
    // A completed older shared-cache request triggers rebuilding only the
    // current document selection; its bytes cannot become the selected map.
    project->resultFrameFinished(package, "eta_1", true, {});
    QCOMPARE(viewer->activeDatasetId(), QStringLiteral("eta_2"));
    QCOMPARE(viewer->scene()->overlayValueAt(0, 0), 3.0);
    player->play();
    QVERIFY(viewer->selectWorkspaceResult(uLayer, "u_0", &error));
    QVERIFY(!player->isPlaying());
    QVERIFY(!viewer->presentWorkspaceResult(etaLayer, dataset, "eta_1", oldFrame, state, old));
}

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("TsunamiUiPlaybackTest-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    AnimationPlaybackTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "AnimationPlaybackTests.moc"
