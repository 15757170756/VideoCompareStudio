#pragma once

#include <QWidget>

class QLabel;
class QToolButton;
class QSlider;

namespace vcs {

class TimelineWidget : public QWidget {
    Q_OBJECT

public:
    explicit TimelineWidget(QWidget* parent = nullptr);
    void setDuration(double seconds);
    void setCurrentTime(double seconds);
    void setFrameNumber(qint64 frameNumber);
    void setTotalFrames(qint64 totalFrames);
    void setPlaying(bool playing);

signals:
    void playToggled(bool playing);
    void seekRequested(double seconds);
    void stepFramesRequested(int frameDelta);

private:
    QSlider* slider_ = nullptr;
    QLabel* timeLabel_ = nullptr;
    QToolButton* playButton_ = nullptr;
    double durationSeconds_ = 0.0;
    double currentSeconds_ = 0.0;
    qint64 frameNumber_ = -1;
    qint64 totalFrames_ = 0;
    bool playing_ = false;
    // True while the user holds the slider handle. The 8 ms UI timer must not
    // overwrite the handle position during a drag, otherwise the release value
    // is lost and seeking appears to do nothing.
    bool sliderHeld_ = false;

private:
    void updateTimeLabel();
};

} // namespace vcs
