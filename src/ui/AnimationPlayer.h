#pragma once

#include "AnimationPlaybackSchedule.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QWidget>
#include <QStringList>

class QSlider;
class QPushButton;
class QLabel;
class QTimer;
class QDoubleSpinBox;
class QComboBox;
class QCheckBox;
class ResultDataset;

class AnimationPlayer : public QWidget
{
    Q_OBJECT

public:
    enum class PlaybackMode { FrameIndex, PhysicalTime };
    Q_ENUM(PlaybackMode)

    explicit AnimationPlayer(QWidget* parent = nullptr);

    void setResultDataset(ResultDataset* results);
    void setSelectedDataset(ResultDataset* results, const QString& datasetId);
    // Explicit workspace/user intent, as opposed to a decoder acknowledgement.
    void setSelectionIntent(ResultDataset* results, const QString& datasetId);

    int currentTimestep() const;
    QString currentDatasetId() const;
    int currentFrameIndex() const { return currentIndex_; }
    bool isPlaying() const { return playing_; }
    PlaybackMode playbackMode() const { return mode_; }
    void setPlaybackMode(PlaybackMode mode);
    double playbackSpeed() const;
    void setPlaybackSpeed(double speed);
    bool loopEnabled() const;
    void setLoopEnabled(bool enabled);
    bool physicalPlaybackAvailable() const { return physicalAvailable_; }
    // The selected result has frames in time (the row is worth showing).
    bool animatable() const { return seriesAnimatable_; }
    QString physicalPlaybackUnavailableReason() const { return physicalUnavailableReason_; }

    // Async consumers capture this token with their read request. A completion
    // may acknowledge the selected frame only while the token/source/id match.
    // Source/field changes, seek and Stop invalidate older requests. Existing
    // datasetChanged remains the synchronous/legacy selection interface.
    quint64 selectionGeneration() const { return selectionGeneration_; }
    bool acceptPresentedDataset(ResultDataset* results, const QString& datasetId, quint64 generation);

signals:
    void frameChanged(int timestep);
    void datasetChanged(const QString& datasetId);
    void datasetSelectionRequested(const QString& datasetId, quint64 generation);
    void selectionInvalidated(quint64 generation);
    // Persistence belongs to the containing workspace, never to a machine-wide
    // setting hidden in the player. Restoring these three settings does not Play.
    void playbackSettingsChanged();
    void animatableChanged(bool animatable);

public slots:
    void play();
    void pause();
    void stop();
    void stepForward();
    void stepBack();
    void seekToFrame(int index);

private slots:
    void onTimerTick();

private:
    friend class AnimationPlaybackTests;
    void setupUI();
    void updateLabels();
    void selectFrame(int index, bool notify);
    void configureSchedule();
    void armTimer();
    void invalidateSelection();
    void requestCurrentFrame();
    bool canPlay() const;
    qint64 now() const;

    QPointer<ResultDataset> results_;
    QMetaObject::Connection sourceDestroyed_;
    QList<int> timesteps_;
    QStringList datasetIds_;
    QString sourceIdentity_;
    bool seriesAnimatable_ = false;
    bool physicalAvailable_ = false;
    QString physicalUnavailableReason_;
    std::vector<double> physicalTimes_;
    AnimationPlaybackSchedule schedule_;
    QElapsedTimer clock_;
    PlaybackMode mode_ = PlaybackMode::FrameIndex;
    quint64 selectionGeneration_ = 0;
    bool pendingSelection_ = false;
    int currentIndex_ = 0;

    QPushButton* playBtn_ = nullptr;
    QPushButton* pauseBtn_ = nullptr;
    QPushButton* stopBtn_ = nullptr;
    QPushButton* stepFwdBtn_ = nullptr;
    QPushButton* stepBackBtn_ = nullptr;
    QSlider* scrubBar_ = nullptr;
    QLabel* frameLabel_ = nullptr;
    QDoubleSpinBox* speedSpin_ = nullptr;
    QComboBox* modeCombo_ = nullptr;
    QCheckBox* loopCheck_ = nullptr;
    QTimer* timer_ = nullptr;
    bool playing_ = false;
};
