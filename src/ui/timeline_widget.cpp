#include "ui/ui_text.h"
#include "ui/timeline_widget.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QSlider>
#include <QSignalBlocker>
#include <QStyle>
#include <QToolButton>

namespace vcs {

namespace {
QString formatTime(double seconds)
{
    const int totalMilliseconds = qMax(0, static_cast<int>(seconds * 1000.0));
    const int hours = totalMilliseconds / 3600000;
    const int minutes = (totalMilliseconds / 60000) % 60;
    const int secs = (totalMilliseconds / 1000) % 60;
    const int millis = totalMilliseconds % 1000;
    return QStringLiteral("%1:%2:%3.%4")
        .arg(hours, 2, 10, QLatin1Char('0'))
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'))
        .arg(millis, 3, 10, QLatin1Char('0'));
}
}

TimelineWidget::TimelineWidget(QWidget* parent)
    : QWidget(parent)
{
    auto* root = new QVBoxLayout(this);
    // Keep the playback rows at the bottom edge of the window. The leading
    // stretch pushes both the seek slider and the buttons down together so the
    // slider no longer floats at the top of a tall timeline bar.
    root->setContentsMargins(8, 2, 8, 0);
    root->setSpacing(3);
    root->addStretch(1);

    slider_ = new QSlider(Qt::Horizontal, this);
    slider_->setAccessibleName(uiText("Timeline position"));
    slider_->setRange(0, 10000);
    // A groove click should be a useful seek step, not 0.1% of the clip.
    slider_->setPageStep(500);
    slider_->setFixedHeight(18);
    root->addWidget(slider_);

    auto makeButton = [this](QStyle::StandardPixmap pixmap, const QString& name) {
        auto* button = new QToolButton(this);
        button->setAutoRaise(true);
        button->setIcon(style()->standardIcon(pixmap));
        button->setIconSize(QSize(18, 18));
        button->setFixedSize(34, 28);
        button->setToolTip(name);
        button->setAccessibleName(name);
        return button;
    };

    auto* controls = new QHBoxLayout();
    controls->setSpacing(4);
    auto* stepBack = makeButton(QStyle::SP_MediaSeekBackward, uiText("Previous frame"));
    playButton_ = makeButton(QStyle::SP_MediaPlay, uiText("Play"));
    playButton_->setFixedSize(42, 30);
    playButton_->setIconSize(QSize(22, 22));
    auto* stepForward = makeButton(QStyle::SP_MediaSeekForward, uiText("Next frame"));
    timeLabel_ = new QLabel("00:00:00.000 / 00:00:00.000", this);
    timeLabel_->setStyleSheet("color: #9aa5b5; font-size: 11px;");

    controls->addWidget(stepBack, 0, Qt::AlignBottom);
    controls->addWidget(playButton_, 0, Qt::AlignBottom);
    controls->addWidget(stepForward, 0, Qt::AlignBottom);
    controls->addStretch(1);
    controls->addWidget(timeLabel_);
    root->addLayout(controls);

    connect(playButton_, &QToolButton::clicked, this, [this]() {
        playing_ = !playing_;
        setPlaying(playing_);
        emit playToggled(playing_);
    });
    connect(stepBack, &QToolButton::clicked, this, [this]() {
        emit stepFramesRequested(-1);
    });
    connect(stepForward, &QToolButton::clicked, this, [this]() {
        emit stepFramesRequested(1);
    });
    connect(slider_, &QSlider::sliderPressed, this, [this]() {
        sliderHeld_ = true;
    });
    connect(slider_, &QSlider::sliderReleased, this, [this]() {
        sliderHeld_ = false;
        const double fraction = static_cast<double>(slider_->value()) / slider_->maximum();
        emit seekRequested(fraction * durationSeconds_);
    });
}

void TimelineWidget::setDuration(double seconds)
{
    durationSeconds_ = qMax(0.0, seconds);
    setCurrentTime(0.0);
}

void TimelineWidget::setCurrentTime(double seconds)
{
    const double clamped = qBound(0.0, seconds, durationSeconds_);
    currentSeconds_ = clamped;
    const QSignalBlocker blocker(slider_);
    const int value = durationSeconds_ > 0.0
        ? static_cast<int>((clamped / durationSeconds_) * slider_->maximum())
        : 0;
    if (!sliderHeld_) {
        slider_->setValue(value);
    }
    updateTimeLabel();
}

void TimelineWidget::setFrameNumber(qint64 frameNumber)
{
    frameNumber_ = frameNumber;
    updateTimeLabel();
}

void TimelineWidget::updateTimeLabel()
{
    QString text = QStringLiteral("%1 / %2")
        .arg(formatTime(currentSeconds_), formatTime(durationSeconds_));
    if (frameNumber_ >= 0) {
        text += totalFrames_ > 0
            ? uiText(" · frame %1 / %2").arg(frameNumber_).arg(totalFrames_)
            : uiText(" · frame %1").arg(frameNumber_);
    }
    timeLabel_->setText(text);
}

void TimelineWidget::setTotalFrames(qint64 totalFrames)
{
    totalFrames_ = qMax<qint64>(0, totalFrames);
    updateTimeLabel();
}

void TimelineWidget::setPlaying(bool playing)
{
    playing_ = playing;
    playButton_->setIcon(style()->standardIcon(
        playing_ ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay));
    playButton_->setToolTip(playing_ ? uiText("Pause") : uiText("Play"));
    playButton_->setAccessibleName(playing_ ? uiText("Pause") : uiText("Play"));
}

} // namespace vcs
