#pragma once

#include <QWidget>

class QLabel;
class QPushButton;
class QSlider;

namespace vcs {

class TimelineWidget : public QWidget {
    Q_OBJECT

public:
    explicit TimelineWidget(QWidget* parent = nullptr);
    void setDuration(double seconds);
    void setCurrentTime(double seconds);
    void setPlaying(bool playing);

signals:
    void playToggled(bool playing);
    void seekRequested(double seconds);
    void stepFramesRequested(int frameDelta);

private:
    QSlider* slider_ = nullptr;
    QLabel* timeLabel_ = nullptr;
    QPushButton* playButton_ = nullptr;
    double durationSeconds_ = 0.0;
    bool playing_ = false;
    // True while the user holds the slider handle. The 8 ms UI timer must not
    // overwrite the handle position during a drag, otherwise the release value
    // is lost and seeking appears to do nothing.
    bool sliderHeld_ = false;
};

} // namespace vcs
