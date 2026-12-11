#include "AnimationPlayer.h"
#include "model/ResultDataset.h"

#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QPushButton>
#include <QSlider>
#include <QLabel>
#include <QTimer>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QCheckBox>
#include <QSignalBlocker>
#include <QStyle>
#include <cmath>
#include <limits>

AnimationPlayer::AnimationPlayer(QWidget* parent)
    : QWidget(parent)
{
    clock_.start();
    setupUI();
}

void AnimationPlayer::setupUI()
{
    // One slim row under the map: transport, the time slider, the frame/time,
    // speed, how frames are paced and Loop.
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(4, 2, 4, 2);
    row->setSpacing(4);

    const auto transportButton = [this, row](QStyle::StandardPixmap icon, const QString& tip, const QString& name) {
        auto* button = new QPushButton(this);
        button->setObjectName(name);
        button->setIcon(style()->standardIcon(icon));
        button->setToolTip(tip);
        button->setFlat(true);
        button->setFixedSize(26, 24);
        row->addWidget(button);
        return button;
    };
    stepBackBtn_ = transportButton(QStyle::SP_MediaSkipBackward, tr("Previous frame"), QStringLiteral("timelineStepBackButton"));
    connect(stepBackBtn_, &QPushButton::clicked, this, &AnimationPlayer::stepBack);
    playBtn_ = transportButton(QStyle::SP_MediaPlay, tr("Play"), QStringLiteral("timelinePlayButton"));
    connect(playBtn_, &QPushButton::clicked, this, &AnimationPlayer::play);
    pauseBtn_ = transportButton(QStyle::SP_MediaPause, tr("Pause"), QStringLiteral("timelinePauseButton"));
    connect(pauseBtn_, &QPushButton::clicked, this, &AnimationPlayer::pause);
    stopBtn_ = transportButton(QStyle::SP_MediaStop, tr("Stop and return to the first frame"), QStringLiteral("timelineStopButton"));
    connect(stopBtn_, &QPushButton::clicked, this, &AnimationPlayer::stop);
    stepFwdBtn_ = transportButton(QStyle::SP_MediaSkipForward, tr("Next frame"), QStringLiteral("timelineStepForwardButton"));
    connect(stepFwdBtn_, &QPushButton::clicked, this, &AnimationPlayer::stepForward);

    // Scrub bar
    scrubBar_ = new QSlider(Qt::Horizontal);
    scrubBar_->setObjectName(QStringLiteral("timelineSlider"));
    scrubBar_->setMinimum(0);
    connect(scrubBar_, &QSlider::valueChanged, this, &AnimationPlayer::seekToFrame);
    row->addWidget(scrubBar_, 1);

    frameLabel_ = new QLabel(tr("Frame: 0/0"));
    frameLabel_->setObjectName(QStringLiteral("timelineFrameLabel"));
    frameLabel_->setMinimumWidth(120);
    frameLabel_->setMaximumWidth(360);
    frameLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    row->addWidget(frameLabel_);

    speedSpin_ = new QDoubleSpinBox;
    speedSpin_->setObjectName(QStringLiteral("timelineSpeed"));
    speedSpin_->setRange(0.5, 10.0);
    speedSpin_->setValue(1.0);
    speedSpin_->setSingleStep(0.5);
    speedSpin_->setSuffix("x");
    speedSpin_->setToolTip(tr("Playback speed"));
    connect(speedSpin_, &QDoubleSpinBox::valueChanged, this, [this](double speed) {
        schedule_.setSpeed(speed, now());
        if (playing_) { if (mode_ == PlaybackMode::PhysicalTime) onTimerTick(); else armTimer(); }
        updateLabels();
        emit playbackSettingsChanged();
    });
    row->addWidget(speedSpin_);

    modeCombo_ = new QComboBox;
    modeCombo_->setObjectName(QStringLiteral("timelinePlaybackMode"));
    modeCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    modeCombo_->addItem(tr("By frame"));
    modeCombo_->setItemData(0, tr("Frame index: 10 frames per second at 1x"), Qt::ToolTipRole);
    modeCombo_->addItem(tr("By time"));
    modeCombo_->setItemData(1, tr("Physical time: simulation seconds"), Qt::ToolTipRole);
    connect(modeCombo_, &QComboBox::currentIndexChanged, this, [this](int index) {
        const auto mode = index == 1 ? PlaybackMode::PhysicalTime : PlaybackMode::FrameIndex;
        if (mode_ == mode) return;
        const bool resume = playing_;
        pause();
        mode_ = mode;
        configureSchedule();
        if (resume && canPlay()) play();
        updateLabels();
        emit playbackSettingsChanged();
    });
    row->addWidget(modeCombo_);
    loopCheck_ = new QCheckBox(tr("Loop"));
    loopCheck_->setObjectName(QStringLiteral("timelineLoop"));
    loopCheck_->setChecked(true);
    connect(loopCheck_, &QCheckBox::toggled, this, [this](bool enabled) {
        schedule_.setLooping(enabled, now());
        if (playing_) { if (mode_ == PlaybackMode::PhysicalTime) onTimerTick(); else armTimer(); }
        updateLabels();
        emit playbackSettingsChanged();
    });
    row->addWidget(loopCheck_);

    // Timer
    timer_ = new QTimer(this);
    timer_->setObjectName(QStringLiteral("timelineTimer"));
    timer_->setSingleShot(true);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, &AnimationPlayer::onTimerTick);
    updateLabels();
}

int AnimationPlayer::currentTimestep() const
{
    if (currentIndex_ >= 0 && currentIndex_ < timesteps_.size())
        return timesteps_[currentIndex_];
    return 0;
}

void AnimationPlayer::setResultDataset(ResultDataset* results)
{
    setSelectedDataset(results, results ? results->defaultDatasetId() : QString());
}

QString AnimationPlayer::currentDatasetId() const
{
    return currentIndex_ >= 0 && currentIndex_ < datasetIds_.size()
        ? datasetIds_[currentIndex_] : QString();
}

void AnimationPlayer::setSelectedDataset(ResultDataset* results, const QString& datasetId)
{
    const QString identity = results ? results->directory() + QChar('\n') + results->runId() +
        QChar('\n') + results->manifestSha256() : QString();
    const QStringList series = results ? results->seriesDatasetIds(datasetId) : QStringList();
    // Selection feedback from the workspace follows every animation tick. Only
    // a different source or field should interrupt playback.
    const bool changed = results_ != results || sourceIdentity_ != identity || datasetIds_ != series;
    // Untokened presentation feedback is retained for existing callers. While
    // a newer selected frame is awaiting presentation it cannot rewind the
    // transport. Async integrations should use acceptPresentedDataset instead.
    if (!changed && pendingSelection_ && datasetId != currentDatasetId()) return;
    const int previousIndex = currentIndex_;
    if (changed) {
        pause();
        invalidateSelection();
        disconnect(sourceDestroyed_);
        if (results) sourceDestroyed_ = connect(results, &QObject::destroyed, this, [this] {
            setSelectedDataset(nullptr, {});
        });
    }
    results_ = results;
    sourceIdentity_ = identity;
    datasetIds_ = series;
    timesteps_.clear();
    physicalTimes_.clear();
    bool instantaneous = true;
    for (const QString& id : datasetIds_) {
        const auto metadata = results_->datasetMetadata(id);
        timesteps_.append(metadata && metadata->timestep <= static_cast<quint64>(std::numeric_limits<int>::max())
                              ? static_cast<int>(metadata->timestep) : 0);
        physicalTimes_.push_back(metadata ? metadata->timeSeconds : std::numeric_limits<double>::quiet_NaN());
        instantaneous = instantaneous && metadata && !metadata->isStatic();
    }
    currentIndex_ = static_cast<int>(datasetIds_.indexOf(datasetId));
    if (currentIndex_ < 0) currentIndex_ = 0;
    const auto metadata = results_ ? results_->datasetMetadata(currentDatasetId()) : std::nullopt;
    const bool staticField = metadata && metadata->isStatic();
    const bool wasAnimatable = seriesAnimatable_;
    seriesAnimatable_ = datasetIds_.size() > 1 && !staticField;
    if (wasAnimatable != seriesAnimatable_)
        QMetaObject::invokeMethod(this, [this] { emit animatableChanged(seriesAnimatable_); }, Qt::QueuedConnection);
    AnimationPlaybackSchedule physical;
    physicalAvailable_ = seriesAnimatable_ && instantaneous && physical.configure(physicalTimes_);
    physicalUnavailableReason_ = physicalAvailable_ ? QString()
        : !seriesAnimatable_ || !instantaneous ? tr("Physical playback requires at least two instantaneous frames; static and accumulated results cannot be animated.")
        : tr("Physical playback requires finite, nonnegative, strictly increasing physical timestamps. Frame indices are not seconds.");
    pendingSelection_ = false;
    if (!canPlay()) pause();
    // An acknowledgement of our own timer request must not reset its monotonic
    // clock. An explicit different selection establishes a new seek anchor.
    if (changed || previousIndex != currentIndex_) configureSchedule();
    const QSignalBlocker blocker(scrubBar_);
    scrubBar_->setMaximum(datasetIds_.isEmpty() ? 0 : static_cast<int>(datasetIds_.size()) - 1);
    scrubBar_->setValue(currentIndex_);
    updateLabels();
}

void AnimationPlayer::setSelectionIntent(ResultDataset* results, const QString& datasetId)
{
    pause();
    invalidateSelection();
    setSelectedDataset(results, datasetId);
}

void AnimationPlayer::play()
{
    if (!canPlay() || playing_) return;
    playing_ = true;
    schedule_.play(now());
    // Pause may have been processed after a delayed timer callback. Publish
    // the sample due at the retained fractional position before waiting again.
    if (mode_ == PlaybackMode::PhysicalTime) onTimerTick();
    else armTimer();
    updateLabels();
}

void AnimationPlayer::pause()
{
    schedule_.pause(now());
    playing_ = false;
    timer_->stop();
    updateLabels();
}

void AnimationPlayer::stop()
{
    pause();
    selectFrame(0, true);
}

void AnimationPlayer::stepForward()
{
    selectFrame(currentIndex_ + 1, true);
}

void AnimationPlayer::stepBack()
{
    selectFrame(currentIndex_ - 1, true);
}

void AnimationPlayer::seekToFrame(int index)
{
    selectFrame(index, true);
}

void AnimationPlayer::selectFrame(int index, bool notify)
{
    if (index < 0 || index >= static_cast<int>(datasetIds_.size())) return;
    schedule_.seek(index, now());
    currentIndex_ = index;
    const QSignalBlocker blocker(scrubBar_);
    scrubBar_->setValue(index);
    updateLabels();
    if (playing_) armTimer();
    if (notify) requestCurrentFrame();
}

void AnimationPlayer::onTimerTick()
{
    if (!playing_) return;
    if (!canPlay()) { pause(); return; }
    if (mode_ == PlaybackMode::FrameIndex) {
        // Compatibility mode advances one indexed sample per callback, even
        // when a decoder is slow. It makes no physical-time timing claim.
        int next = currentIndex_ + 1;
        if (next >= datasetIds_.size()) {
            if (!loopEnabled()) { pause(); return; }
            next = 0;
        }
        selectFrame(next, true);
        if (!loopEnabled() && currentIndex_ == datasetIds_.size() - 1) pause();
        return;
    }
    const qint64 timestamp = now();
    const int index = schedule_.frameAt(timestamp);
    const bool finished = schedule_.finished(timestamp);
    // selectFrame is a user seek and would re-anchor time. Timer delivery uses
    // the absolute schedule, including when a slow decoder/UI skips frames.
    if (index != currentIndex_) {
        currentIndex_ = index;
        const QSignalBlocker blocker(scrubBar_);
        scrubBar_->setValue(index);
        updateLabels();
        const quint64 generation = selectionGeneration_ + 1;
        requestCurrentFrame();
        if (generation != selectionGeneration_) return;
    }
    if (finished) pause();
    else armTimer();
}

qint64 AnimationPlayer::now() const { return clock_.nsecsElapsed(); }

bool AnimationPlayer::canPlay() const
{
    return seriesAnimatable_ && (mode_ == PlaybackMode::FrameIndex || physicalAvailable_);
}

void AnimationPlayer::configureSchedule()
{
    std::vector<double> starts;
    if (mode_ == PlaybackMode::PhysicalTime && physicalAvailable_) starts = physicalTimes_;
    else if (mode_ == PlaybackMode::FrameIndex && seriesAnimatable_) {
        starts.reserve(static_cast<std::size_t>(datasetIds_.size()));
        for (qsizetype i = 0; i < datasetIds_.size(); ++i) starts.push_back(static_cast<double>(i) / 10.0);
    }
    schedule_.configure(starts);
    schedule_.setSpeed(speedSpin_->value(), now());
    schedule_.setLooping(loopCheck_->isChecked(), now());
    schedule_.seek(currentIndex_, now());
    if (playing_) { schedule_.play(now()); armTimer(); }
}

void AnimationPlayer::armTimer()
{
    timer_->stop();
    if (!playing_ || !canPlay()) return;
    const int delay = schedule_.millisecondsUntilNext(now());
    // A non-looping final frame still passes through onTimerTick to pause.
    timer_->start(std::max(1, delay));
}

void AnimationPlayer::invalidateSelection()
{
    ++selectionGeneration_;
    pendingSelection_ = false;
    emit selectionInvalidated(selectionGeneration_);
}

void AnimationPlayer::requestCurrentFrame()
{
    const QString id = currentDatasetId();
    const int timestep = currentTimestep();
    const quint64 generation = ++selectionGeneration_;
    pendingSelection_ = true;
    emit selectionInvalidated(generation);
    if (generation != selectionGeneration_) return;
    emit frameChanged(timestep);
    if (generation != selectionGeneration_) return;
    emit datasetChanged(id);
    if (generation != selectionGeneration_) return;
    emit datasetSelectionRequested(id, generation);
}

bool AnimationPlayer::acceptPresentedDataset(ResultDataset* results, const QString& id, quint64 generation)
{
    if (generation != selectionGeneration_ || results_ != results || currentDatasetId() != id ||
        !results || sourceIdentity_ != results->directory() + QChar('\n') + results->runId() +
            QChar('\n') + results->manifestSha256()) return false;
    pendingSelection_ = false;
    updateLabels();
    return true;
}

void AnimationPlayer::setPlaybackMode(PlaybackMode mode)
{
    if (mode != PlaybackMode::FrameIndex && mode != PlaybackMode::PhysicalTime) return;
    modeCombo_->setCurrentIndex(mode == PlaybackMode::PhysicalTime ? 1 : 0);
}

double AnimationPlayer::playbackSpeed() const { return speedSpin_->value(); }

void AnimationPlayer::setPlaybackSpeed(double speed)
{
    if (std::isfinite(speed) && speed >= speedSpin_->minimum() && speed <= speedSpin_->maximum()) speedSpin_->setValue(speed);
}

bool AnimationPlayer::loopEnabled() const { return loopCheck_->isChecked(); }
void AnimationPlayer::setLoopEnabled(bool enabled) { loopCheck_->setChecked(enabled); }

void AnimationPlayer::updateLabels()
{
    playBtn_->setEnabled(canPlay() && !playing_);
    pauseBtn_->setEnabled(playing_);
    stopBtn_->setEnabled(seriesAnimatable_);
    stepBackBtn_->setEnabled(seriesAnimatable_ && currentIndex_ > 0);
    stepFwdBtn_->setEnabled(seriesAnimatable_ && currentIndex_ + 1 < datasetIds_.size());
    scrubBar_->setEnabled(seriesAnimatable_);
    speedSpin_->setEnabled(seriesAnimatable_);
    modeCombo_->setToolTip(physicalAvailable_ ? tr("Physical mode uses indexed simulation timestamps. Late frame delivery skips to the currently due sample without slowing simulation time.")
                                            : physicalUnavailableReason_);
    loopCheck_->setToolTip(tr("Loop holds the final physical sample for the preceding time interval, then returns to the first sample. Without Loop, playback stops at the final timestamp."));
    if (datasetIds_.isEmpty() || !results_) {
        frameLabel_->setText(tr("No result selected"));
        return;
    }
    const auto metadata = results_->datasetMetadata(currentDatasetId());
    if (!metadata) {
        frameLabel_->setText(tr("Selected result is unavailable"));
        return;
    }
    const QString time = std::isfinite(metadata->timeSeconds)
        ? (metadata->isAccumulated() ? tr("Accumulated through %1 s")
            : metadata->isStatic() ? tr("Evidence through %1 s") : tr("t = %1 s"))
                .arg(metadata->timeSeconds, 0, 'g', 12)
        : tr("Time unavailable");
    QString qualifier;
    if (metadata->datasetType == QStringLiteral("segment_maximum_water_surface_elevation")) {
        qualifier = tr("Current-segment maximum; static result");
    } else if (metadata->isAccumulated()) {
        qualifier = tr("Accumulated static result");
    } else if (metadata->datasetType == QStringLiteral("bathymetry_depth")) {
        qualifier = tr("Static bathymetry");
    } else if (metadata->isStatic()) {
        qualifier = tr("Static result");
    } else if (datasetIds_.size() == 1) {
        qualifier = tr("Only one available frame");
    } else {
        qualifier = tr("Frame %1/%2").arg(currentIndex_ + 1).arg(datasetIds_.size());
    }
    if (mode_ == PlaybackMode::PhysicalTime)
        qualifier += physicalAvailable_ ? tr("; physical-time playback") : tr("; physical playback unavailable: %1").arg(physicalUnavailableReason_);
    else qualifier += tr("; frame-index playback");
    // The row shows the time and the frame; the field, unit and run are in the tooltip.
    frameLabel_->setText(tr("%1 | %2").arg(time, qualifier));
    QString tip = tr("%1 | %2 | Run: %3")
        .arg(metadata->displayName(), metadata->units.isEmpty() ? tr("Units unknown") : metadata->units,
             results_->runId().isEmpty() ? tr("unavailable") : results_->runId());
    if (metadata->requiresInundationMask())
        tip += QStringLiteral("\n") + tr("Values apply to observed inundated land. Use the land and inundation-extent masks; zero outside the extent is not an observed value.");
    frameLabel_->setToolTip(tip);
}
