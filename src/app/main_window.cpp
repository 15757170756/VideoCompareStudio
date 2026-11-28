#include "app/main_window.h"

#include "render/d3d11_context.h"
#include "ui/inspector_panel.h"
#include "ui/media_panel.h"
#include "ui/timeline_widget.h"
#include "ui/video_grid.h"

#include <QApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QAbstractSpinBox>
#include <QMessageBox>
#include <QScreen>
#include <QScrollArea>
#include <QSplitter>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace vcs {

MainWindow::MainWindow(
    const QString& ffmpegVersion,
    bool ffmpegReady,
    D3D11Context* d3d11Context,
    QWidget* parent)
    : QMainWindow(parent), d3d11Context_(d3d11Context)
{
    setWindowTitle("VideoCompare Studio");
    // Fit the initial window to the logical desktop area. On high-DPI layouts
    // (for example 1920x1080 at 200%) a fixed 1680x960 window would extend past
    // the screen and clip the right-hand grid columns.
    const QRect available = QGuiApplication::primaryScreen()
        ? QGuiApplication::primaryScreen()->availableGeometry()
        : QRect(0, 0, 1280, 800);
    const int initialWidth = qBound(720, available.width() - 40, 1680);
    const int initialHeight = qBound(480, available.height() - 60, 960);
    resize(initialWidth, initialHeight);
    setMinimumSize(qMin(1000, initialWidth), qMin(640, initialHeight));
    setStyleSheet(
        "QMainWindow, QWidget { background: #202630; color: #d8dee9; }"
        "QPushButton { background: #303a48; border: 1px solid #465264; "
        "border-radius: 4px; padding: 6px 10px; }"
        "QPushButton:hover { background: #3a4656; }"
        "QComboBox, QSpinBox { background: #171b22; border: 1px solid #465264; padding: 4px; }"
        "QTabWidget::pane { border: 1px solid #343b46; }"
        "QTabBar::tab { background: #252d38; padding: 6px 10px; }"
        "QTabBar::tab:selected { background: #39475a; }");

    buildUi();
    // Capture Shift press/release regardless of which child widget has focus.
    qApp->installEventFilter(this);

    probeWatcher_ = new QFutureWatcher<QVector<MediaProbeResult>>(this);
    connect(probeWatcher_, &QFutureWatcher<QVector<MediaProbeResult>>::finished,
            this, &MainWindow::onMediaProbeFinished);

    const QString ffmpegStatus = ffmpegReady
        ? QStringLiteral("FFmpeg %1").arg(ffmpegVersion)
        : QStringLiteral("FFmpeg initialization failed");
    const QString d3dStatus = d3d11Context_ && d3d11Context_->isInitialized()
        ? (d3d11Context_->isHardwareDecodeAvailable()
            ? QStringLiteral("D3D11 + FFmpeg D3D11VA ready")
            : QStringLiteral("D3D11 ready · software decode enabled"))
        : QStringLiteral("D3D11 unavailable · software preview fallback");
    statusBar()->showMessage(ffmpegStatus + "  |  " + d3dStatus);

    uiTimer_ = new QTimer(this);
    uiTimer_->setInterval(8);
    connect(uiTimer_, &QTimer::timeout, this, &MainWindow::updateTimeline);
    uiTimer_->start();
}

MainWindow::~MainWindow()
{
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    for (auto& decoder : decoders_) {
        decoder.stop();
    }
}

void MainWindow::buildUi()
{
    auto* central = new QWidget(this);
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    auto* mainSplitter = new QSplitter(Qt::Horizontal, central);

    mediaPanel_ = new MediaPanel(mainSplitter);
    mediaPanel_->setMinimumWidth(150);
    mediaPanel_->setMaximumWidth(300);

    auto* centerSplitter = new QSplitter(Qt::Horizontal, mainSplitter);
    videoGrid_ = new VideoGrid(d3d11Context_, centerSplitter);
    inspector_ = new InspectorPanel(centerSplitter);
    // The inspector has a tall tab stack. On small logical desktops (for
    // example 1920x1080 at 200%) its minimum height would push the timeline
    // below the screen, so it lives in a scroll area instead.
    auto* inspectorScroll = new QScrollArea(centerSplitter);
    inspectorScroll->setWidgetResizable(true);
    inspectorScroll->setFrameShape(QFrame::NoFrame);
    inspectorScroll->setWidget(inspector_);
    inspectorScroll->setMinimumWidth(200);
    inspectorScroll->setMaximumWidth(380);

    centerSplitter->addWidget(videoGrid_);
    centerSplitter->addWidget(inspectorScroll);
    centerSplitter->setStretchFactor(0, 1);
    centerSplitter->setSizes({1050, 340});

    mainSplitter->addWidget(mediaPanel_);
    mainSplitter->addWidget(centerSplitter);
    mainSplitter->setStretchFactor(0, 0);
    mainSplitter->setStretchFactor(1, 1);
    mainSplitter->setSizes({240, 1400});

    timeline_ = new TimelineWidget(central);
    timeline_->setMinimumHeight(100);

    root->addWidget(mainSplitter, 1);
    root->addWidget(timeline_);
    setCentralWidget(central);

    connect(mediaPanel_, &MediaPanel::filesSelected,
            this, &MainWindow::addMediaFiles);

    connect(timeline_, &TimelineWidget::playToggled, this, [this](bool playing) {
        if (playing) {
            if (anyStartSeekPending()) {
                playWhenReady_ = true;
                timeline_->setPlaying(false);
                statusBar()->showMessage("Waiting for all source start frames to be ready…", 3000);
                return;
            }
            beginPlaybackWhenReady();
        } else {
            playWhenReady_ = false;
            masterClock_.pause();
            for (int i = 0; i < mediaItems_.size(); ++i) {
                decoders_[i].setPlaying(false);
            }
        }
    });

    connect(timeline_, &TimelineWidget::seekRequested, this, [this](double seconds) {
        masterClock_.seek(seconds);
        const qint64 masterPtsUs = static_cast<qint64>(seconds * 1000000.0);
        for (int i = 0; i < mediaItems_.size(); ++i) {
            if (!decoderStarted_[i]) continue;
            decoders_[i].seek(sourceStartPtsUs_[i] + masterPtsUs);
            forceNextFrame_[i] = true;
            sourceStartPending_[i] = false;
        }
        timeline_->setCurrentTime(masterClock_.currentTime());
    });

    connect(timeline_, &TimelineWidget::stepFramesRequested, this, [this](int delta) {
        masterClock_.pause();
        playWhenReady_ = false;
        timeline_->setPlaying(false);
        for (int i = 0; i < mediaItems_.size(); ++i) {
            decoders_[i].setPlaying(false);
            if (!currentFrames_[i]) continue;
            decoders_[i].step(delta, currentFrames_[i]->timelinePtsUs);
            forceNextFrame_[i] = true;
            sourceStartPending_[i] = false;
        }
        stepAnchorPending_ = true;
    });

    connect(inspector_, &InspectorPanel::startFramesApplyRequested,
            this, &MainWindow::applyStartFrames);
    connect(inspector_, &InspectorPanel::compareSettingsChanged,
            this, &MainWindow::onCompareSettingsChanged);
    connect(inspector_, &InspectorPanel::linkViewsChanged,
            videoGrid_, &VideoGrid::setLinkedViews);
    connect(inspector_, &InspectorPanel::resetViewsRequested,
            videoGrid_, &VideoGrid::resetAllViews);
    connect(inspector_, &InspectorPanel::hdrSettingsChanged,
            this, &MainWindow::onHdrSettingsChanged);
    connect(inspector_, &InspectorPanel::abFlickerEnabledChanged, this, [this](bool enabled) {
        abFlickerEnabled_ = enabled;
        updateABSwapState();
    });
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    Q_UNUSED(watched);

    if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Shift && !keyEvent->isAutoRepeat()) {
            if (event->type() == QEvent::KeyPress) {
                QWidget* focus = QApplication::focusWidget();
                const bool editingText = qobject_cast<QLineEdit*>(focus)
                    || qobject_cast<QAbstractSpinBox*>(focus);
                if (!editingText) {
                    shiftHeld_ = true;
                }
            } else {
                shiftHeld_ = false;
            }
            updateABSwapState();
        }
    } else if (event->type() == QEvent::ApplicationDeactivate
               || (watched == this
                   && (event->type() == QEvent::WindowDeactivate
                       || event->type() == QEvent::Hide))) {
        // KeyRelease may go to another application after Alt+Tab.
        shiftHeld_ = false;
        updateABSwapState();
    }

    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::updateABSwapState()
{
    const bool active = abFlickerEnabled_ && shiftHeld_
        && referenceSlot_ >= 0 && referenceSlot_ < mediaItems_.size()
        && targetSlot_ >= 0 && targetSlot_ < mediaItems_.size()
        && referenceSlot_ != targetSlot_;
    const bool wasActive = videoGrid_->abSwapActive();
    videoGrid_->setABSwapActive(active);
    const bool isActive = videoGrid_->abSwapActive();
    if (wasActive != isActive) {
        statusBar()->showMessage(
            isActive
                ? QStringLiteral("A/B Flicker: showing Candidate in Reference tile · release Shift to restore")
                : QStringLiteral("A/B Flicker: Reference restored"),
            1200);
    }
}

void MainWindow::openMediaFiles(const QStringList& paths)
{
    if (!paths.isEmpty()) {
        addMediaFiles(paths);
    }
}

void MainWindow::startPlayback()
{
    autoPlayRequested_ = true;
    if (!mediaItems_.isEmpty()) {
        beginPlaybackWhenReady();
    }
}

void MainWindow::addMediaFiles(const QStringList& paths)
{
    if (probeWatcher_->isRunning()) {
        statusBar()->showMessage("A media-probe task is already running. Wait for it to finish.", 3500);
        return;
    }

    if (masterClock_.isPlaying()) {
        masterClock_.pause();
        for (int i = 0; i < mediaItems_.size(); ++i) decoders_[i].setPlaying(false);
        timeline_->setPlaying(false);
    }

    statusBar()->showMessage(QStringLiteral("Reading metadata for %1 file(s) in background…").arg(paths.size()));
    probeWatcher_->setFuture(QtConcurrent::run([paths]() {
        QVector<MediaProbeResult> results;
        results.reserve(paths.size());
        MediaProbe probe;
        for (const QString& path : paths) {
            results.append(probe.probe(path));
        }
        return results;
    }));
}

void MainWindow::onMediaProbeFinished()
{
    QStringList errors;
    const QVector<MediaProbeResult> results = probeWatcher_->result();

    for (const MediaProbeResult& result : results) {
        if (mediaItems_.size() >= MaxSources) {
            errors << "The session supports up to 8 video sources.";
            break;
        }
        if (!result.ok) {
            errors << result.error;
            continue;
        }
        mediaItems_.append(result.metadata);
    }

    refreshMediaViews();

    for (int i = 0; i < mediaItems_.size(); ++i) {
        if (!decoderStarted_[i]) {
            startDecoderForSlot(i);
        }
    }

    updatePreviewRequirements();
    videoGrid_->setABComparePair(referenceSlot_, targetSlot_);
    updateABSwapState();
    if (autoPlayRequested_ && errors.isEmpty() && !mediaItems_.isEmpty()) {
        beginPlaybackWhenReady();
    }
    if (!errors.isEmpty()) {
        QMessageBox::warning(this, "Some files could not be added", errors.join('\n'));
    }
}

void MainWindow::startDecoderForSlot(int slot)
{
    if (slot < 0 || slot >= mediaItems_.size() || slot >= MaxSources || decoderStarted_[slot]) {
        return;
    }
    const bool previewRequired = compareMode_ != static_cast<int>(CompareMode::Grid)
        && (slot == referenceSlot_ || slot == targetSlot_);
    decoders_[slot].setPreviewRequired(previewRequired);
    const bool started = decoders_[slot].start(
        mediaItems_[slot], d3d11Context_, qMax(1, mediaItems_.size()));
    decoderStarted_[slot] = started;
    sourceStartPending_[slot] = started;
    forceNextFrame_[slot] = started;
    requestedStartFrames_[slot] = 0;
    sourceStartPtsUs_[slot] = 0;
    currentFrames_[slot].reset();
    videoGrid_->setFrame(slot, {});
    videoGrid_->setPlaybackStatus(slot, QStringLiteral("Opening decoder…"));
}

void MainWindow::refreshMediaViews()
{
    videoGrid_->setMediaItems(mediaItems_);
    for (int i = 0; i < currentFrames_.size(); ++i) {
        if (currentFrames_[i]) videoGrid_->setFrame(i, currentFrames_[i]);
    }
    inspector_->setMediaItems(mediaItems_);
    updatePlaybackDuration();
}

void MainWindow::updatePlaybackDuration()
{
    double duration = 0.0;
    bool first = true;
    for (int i = 0; i < mediaItems_.size(); ++i) {
        const double remaining = qMax(
            0.0, mediaItems_[i].durationSeconds
                - static_cast<double>(sourceStartPtsUs_[i]) / 1000000.0);
        if (remaining <= 0.0) continue;
        duration = first ? remaining : qMin(duration, remaining);
        first = false;
    }
    masterClock_.setDuration(duration);
    if (duration > 0.0 && masterClock_.currentTime() > duration) {
        masterClock_.seek(duration);
    }
    timeline_->setDuration(duration);
    timeline_->setCurrentTime(masterClock_.currentTime());
}

bool MainWindow::anyStartSeekPending() const
{
    for (int i = 0; i < mediaItems_.size(); ++i) {
        if (sourceStartPending_[i]) return true;
    }
    return false;
}

void MainWindow::beginPlaybackWhenReady()
{
    if (anyStartSeekPending()) {
        playWhenReady_ = true;
        return;
    }
    playWhenReady_ = false;
    masterClock_.play();
    for (int i = 0; i < mediaItems_.size(); ++i) {
        decoders_[i].setPlaying(true);
    }
    timeline_->setPlaying(true);
}

void MainWindow::applyStartFrames(const QVector<qint64>& frameNumbers)
{
    if (mediaItems_.isEmpty()) return;

    masterClock_.pause();
    masterClock_.seek(0.0);
    playWhenReady_ = false;
    stepAnchorPending_ = false;
    timeline_->setPlaying(false);

    for (int i = 0; i < mediaItems_.size(); ++i) {
        decoders_[i].setPlaying(false);
        const qint64 requested = i < frameNumbers.size() ? qMax<qint64>(0, frameNumbers[i]) : 0;
        requestedStartFrames_[i] = requested;
        sourceStartPtsUs_[i] = 0;
        sourceStartPending_[i] = true;
        forceNextFrame_[i] = true;
        currentFrames_[i].reset();
        videoGrid_->setFrame(i, {});
        decoders_[i].seekToFrameIndex(requested);
    }
    updatePlaybackDuration();
    statusBar()->showMessage("Applying exact display-order start frames to all loaded sources…", 5000);
}

void MainWindow::onCompareSettingsChanged(
    int mode, int referenceSlot, int targetSlot, double wipePosition, double overlayOpacity)
{
    const int newReference = qBound(0, referenceSlot, MaxSources - 1);
    const int newTarget = qBound(0, targetSlot, MaxSources - 1);
    const bool pairChanged = newReference != referenceSlot_ || newTarget != targetSlot_;
    const bool modeChanged = mode != compareMode_;
    const bool enteringCompare = compareMode_ == static_cast<int>(CompareMode::Grid)
        && mode != static_cast<int>(CompareMode::Grid);

    compareMode_ = mode;
    referenceSlot_ = newReference;
    targetSlot_ = newTarget;
    if (pairChanged) {
        videoGrid_->setABComparePair(referenceSlot_, targetSlot_);
    }
    wipePosition_ = wipePosition;
    overlayOpacity_ = overlayOpacity;
    lastCompareReferencePts_ = -1;
    lastCompareTargetPts_ = -1;
    lastCompareMode_ = -1;
    hasLastCompareViews_ = false;
    if (pairChanged || modeChanged) {
        videoGrid_->clearComparisonImages();
    }
    updatePreviewRequirements();

    // Only seek when a new source pair enters the comparison pipeline. Moving
    // the Wipe or Opacity slider must not repeatedly interrupt video playback.
    if (compareMode_ != static_cast<int>(CompareMode::Grid)
        && (pairChanged || enteringCompare)) {
        const qint64 masterPtsUs = static_cast<qint64>(masterClock_.currentTime() * 1000000.0);
        const int compareSlots[] = {referenceSlot_, targetSlot_};
        for (int slot : compareSlots) {
            if (slot < mediaItems_.size() && decoderStarted_[slot]
                && !sourceStartPending_[slot]) {
                decoders_[slot].seek(sourceStartPtsUs_[slot] + masterPtsUs);
                forceNextFrame_[slot] = true;
            }
        }
    }
    updateABSwapState();
}

void MainWindow::updatePreviewRequirements()
{
    for (int i = 0; i < MaxSources; ++i) {
        const bool needed = compareMode_ != static_cast<int>(CompareMode::Grid)
            && (i == referenceSlot_ || i == targetSlot_);
        decoders_[i].setPreviewRequired(needed);
    }
}

void MainWindow::onHdrSettingsChanged(int outputMode, int targetPeakNits, int toneMapMode)
{
    hdrOutputMode_ = outputMode;
    hdrTargetPeakNits_ = targetPeakNits;
    hdrToneMapMode_ = toneMapMode;
    statusBar()->showMessage(
        QStringLiteral("Color preferences stored · output %1 · target %2 nits · tone map %3. "
                       "Pixel transforms remain pending libplacebo / Dolby Vision / CUVA integration.")
            .arg(hdrOutputMode_)
            .arg(hdrTargetPeakNits_)
            .arg(hdrToneMapMode_),
        6500);
}

void MainWindow::updateComparisonPreview()
{
    if (compareMode_ == static_cast<int>(CompareMode::Grid)
        || referenceSlot_ >= mediaItems_.size() || targetSlot_ >= mediaItems_.size()
        || referenceSlot_ == targetSlot_) {
        return; // Overrides are cleared when the mode/pair changes, not every UI tick.
    }

    const auto& reference = currentFrames_[referenceSlot_];
    const auto& candidate = currentFrames_[targetSlot_];
    if (!reference || !candidate
        || reference->softwarePreview.isNull() || candidate->softwarePreview.isNull()) {
        return;
    }

    const bool blink = compareMode_ == static_cast<int>(CompareMode::Blink)
        && ((QDateTime::currentMSecsSinceEpoch() / 500) % 2) != 0;
    const ViewTransform referenceView = videoGrid_->viewTransform(referenceSlot_);
    const ViewTransform targetView = videoGrid_->viewTransform(targetSlot_);
    const bool viewsChanged = !hasLastCompareViews_
        || referenceView.scale != lastCompareReferenceView_.scale
        || referenceView.panX != lastCompareReferenceView_.panX
        || referenceView.panY != lastCompareReferenceView_.panY
        || targetView.scale != lastCompareTargetView_.scale
        || targetView.panX != lastCompareTargetView_.panX
        || targetView.panY != lastCompareTargetView_.panY;
    if (lastCompareReferencePts_ == reference->timelinePtsUs
        && lastCompareTargetPts_ == candidate->timelinePtsUs
        && lastCompareMode_ == compareMode_
        && !viewsChanged
        && (compareMode_ != static_cast<int>(CompareMode::Blink) || blink == lastBlinkState_)) {
        return;
    }

    const QImage output = CompareEngine::compose(
        reference->softwarePreview,
        candidate->softwarePreview,
        static_cast<CompareMode>(compareMode_),
        wipePosition_,
        overlayOpacity_,
        blink,
        4.0,
        referenceView,
        targetView);
    if (!output.isNull()) {
        videoGrid_->setComparisonImage(targetSlot_, output);
        lastCompareReferencePts_ = reference->timelinePtsUs;
        lastCompareTargetPts_ = candidate->timelinePtsUs;
        lastCompareMode_ = compareMode_;
        lastBlinkState_ = blink;
        lastCompareReferenceView_ = referenceView;
        lastCompareTargetView_ = targetView;
        hasLastCompareViews_ = true;
    }
}

void MainWindow::updateTimeline()
{
    const double masterSeconds = masterClock_.currentTime();
    const qint64 masterPtsUs = static_cast<qint64>(masterSeconds * 1000000.0);

    for (int i = 0; i < mediaItems_.size(); ++i) {
        if (!decoderStarted_[i]) continue;

        if (sourceStartPending_[i] || forceNextFrame_[i]) {
            DecodedFramePtr frame;
            if (decoders_[i].tryTakeNextFrame(frame)) {
                currentFrames_[i] = frame;
                videoGrid_->setFrame(i, frame);
                const bool wasStartPending = sourceStartPending_[i];
                if (wasStartPending) {
                    sourceStartPtsUs_[i] = frame->timelinePtsUs;
                    sourceStartPending_[i] = false;
                    updatePlaybackDuration();
                }
                forceNextFrame_[i] = false;
                const bool comparePreviewNeeded =
                    compareMode_ != static_cast<int>(CompareMode::Grid)
                    && (i == referenceSlot_ || i == targetSlot_);
                if (wasStartPending && comparePreviewNeeded && frame->softwarePreview.isNull()) {
                    // The selected start frame may have entered the queue just
                    // before preview readback was enabled. Re-decode it once.
                    decoders_[i].seek(sourceStartPtsUs_[i]);
                    forceNextFrame_[i] = true;
                }
                if (stepAnchorPending_ && i == referenceSlot_) {
                    const double relative = qMax<qint64>(
                        0, frame->timelinePtsUs - sourceStartPtsUs_[i]) / 1000000.0;
                    masterClock_.seek(relative);
                }
            } else if (decoders_[i].isTerminal() && !decoders_[i].hasQueuedFrames()) {
                // A requested frame beyond EOF must not hold the whole session
                // in a permanent "waiting for start frames" state.
                sourceStartPending_[i] = false;
                forceNextFrame_[i] = false;
                videoGrid_->setPlaybackStatus(i, QStringLiteral(
                    "Requested start/seek frame is beyond the available video range."));
            }
        } else if (masterClock_.isPlaying()) {
            const qint64 targetSourcePtsUs = sourceStartPtsUs_[i] + masterPtsUs;
            DecodedFramePtr frame;
            if (decoders_[i].tryTakeFrameForTime(targetSourcePtsUs, frame)) {
                currentFrames_[i] = frame;
                videoGrid_->setFrame(i, frame);
            }
        }
        videoGrid_->setPlaybackStatus(i, decoders_[i].statusMessage());
    }

    if (stepAnchorPending_) {
        bool referenceDone = referenceSlot_ >= mediaItems_.size()
            || !forceNextFrame_[referenceSlot_];
        if (referenceDone) stepAnchorPending_ = false;
    }

    if (playWhenReady_ && !anyStartSeekPending()) {
        beginPlaybackWhenReady();
    }

    if (!masterClock_.isPlaying() && masterClock_.duration() > 0.0
        && masterClock_.currentTime() >= masterClock_.duration() - 0.001) {
        for (int i = 0; i < mediaItems_.size(); ++i) decoders_[i].setPlaying(false);
        timeline_->setPlaying(false);
    }

    if (masterClock_.isPlaying()) {
        bool allEnded = true;
        for (int i = 0; i < mediaItems_.size(); ++i) {
            if (!decoders_[i].isTerminal() || decoders_[i].hasQueuedFrames()) {
                allEnded = false;
                break;
            }
        }
        if (allEnded && !mediaItems_.isEmpty()) {
            masterClock_.pause();
            for (int i = 0; i < mediaItems_.size(); ++i) decoders_[i].setPlaying(false);
            timeline_->setPlaying(false);
        }
    }

    updateComparisonPreview();
    timeline_->setCurrentTime(masterClock_.currentTime());
    if (!masterClock_.isPlaying()) {
        timeline_->setPlaying(false);
    }
    updateDecoderStatus();
}

void MainWindow::updateDecoderStatus()
{
    QStringList statuses;
    for (int i = 0; i < mediaItems_.size(); ++i) {
        const QString message = decoders_[i].statusMessage();
        if (!message.isEmpty()) {
            statuses << QStringLiteral("%1: %2").arg(QString(QChar(static_cast<ushort>('A' + i))), message);
        }
    }
    const QString combined = statuses.join("  |  ");
    if (!combined.isEmpty() && combined != lastDecoderStatus_) {
        lastDecoderStatus_ = combined;
        statusBar()->showMessage(combined, 4000);
    }
}

} // namespace vcs
