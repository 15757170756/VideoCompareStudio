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
};

} // namespace vcs
