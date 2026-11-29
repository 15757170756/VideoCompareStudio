#include "app/main_window.h"

#include "render/d3d11_context.h"
#include "ui/inspector_panel.h"
#include "ui/media_panel.h"
#include "ui/timeline_widget.h"
#include "ui/video_grid.h"

#include "render/d3d11_video_widget.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QSlider>
#include <QSignalBlocker>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QAbstractSpinBox>
#include <QMessageBox>
#include <QPair>
#include <QScreen>
#include <QScrollArea>
#include <QSplitter>
#include <QStatusBar>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>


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
        "QTabBar::tab:selected { background: #39475a; }"
        "QToolButton { background: #303a48; border: 1px solid #465264; border-radius: 4px; padding: 2px; }"
        "QToolButton:hover { background: #3a4656; }"
        "QToolButton:checked { background: #3f5a7a; border-color: #6f9fd0; }"
        "QSlider::groove:horizontal { height: 4px; background: #303a48; border-radius: 2px; }"
        "QSlider::sub-page:horizontal { background: #4f7fbf; border-radius: 2px; }"
        "QSlider::handle:horizontal { width: 12px; margin: -4px 0; border-radius: 6px; background: #a8c8f0; }"
        "QScrollBar:vertical { background: #171b22; width: 9px; margin: 0; }"
        "QScrollBar::handle:vertical { background: #465264; min-height: 18px; border-radius: 4px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
        "QScrollBar:horizontal { background: #171b22; height: 9px; margin: 0; }"
        "QScrollBar::handle:horizontal { background: #465264; min-width: 18px; border-radius: 4px; }"
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }"
        "QSplitter::handle { background: #2a323e; }");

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
    // The exporter runs on the global thread pool and reports progress through
    // this window. Let it finish before the Qt objects it references go away.
    if (exportWatcher_ && exportWatcher_->isRunning()) {
        exportWatcher_->waitForFinished();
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
    root->setSpacing(4);

    // Compact view toolbar: collapse side panels, shrink the bottom bar or go
    // fullscreen without touching the compare state.
    topBar_ = new QWidget(central);
    auto* topLayout = new QHBoxLayout(topBar_);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(4);
    auto makeToggle = [this, topLayout](const QString& text, bool checked) {
        auto* button = new QToolButton(topBar_);
        button->setText(text);
        button->setCheckable(true);
        button->setChecked(checked);
        button->setToolTip(text);
        topLayout->addWidget(button);
        return button;
    };
    mediaToggle_ = makeToggle("Media", true);
    inspectorToggle_ = makeToggle("Inspector", true);
    timelineToggle_ = makeToggle("Timeline", true);
    fillToggle_ = new QToolButton(topBar_);
    fillToggle_->setText("Fill");
    fillToggle_->setCheckable(true);
    fillToggle_->setToolTip("Fill each tile by cropping instead of letterboxing");
    topLayout->addWidget(fillToggle_);
    connect(fillToggle_, &QToolButton::toggled, this, [this](bool on) {
        if (videoGrid_) {
            videoGrid_->setFillMode(on);
        }
    });
    exportButton_ = new QToolButton(topBar_);
    exportButton_->setText(QStringLiteral("Export…"));
    exportButton_->setToolTip(QStringLiteral(
        "Export the selected reference/candidate pair as an MP4 video"));
    topLayout->addWidget(exportButton_);
    connect(exportButton_, &QToolButton::clicked, this, &MainWindow::chooseAndStartExport);
    topLayout->addStretch(1);
    fullscreenToggle_ = new QToolButton(topBar_);
    fullscreenToggle_->setText("Fullscreen (F11)");
    fullscreenToggle_->setToolTip("Toggle fullscreen playback (Esc to exit)");
    topLayout->addWidget(fullscreenToggle_);

    connect(mediaToggle_, &QToolButton::toggled, this, [this](bool on) {
        mediaPanelEnabled_ = on;
        updatePanelVisibility();
    });
    connect(inspectorToggle_, &QToolButton::toggled, this, [this](bool on) {
        inspectorEnabled_ = on;
        updatePanelVisibility();
    });
    connect(timelineToggle_, &QToolButton::toggled, this, [this](bool on) {
        timelineEnabled_ = on;
        updatePanelVisibility();
    });
    connect(fullscreenToggle_, &QToolButton::clicked, this, &MainWindow::toggleFullscreen);

    auto* mainSplitter = new QSplitter(Qt::Horizontal, central);

    mediaPanel_ = new MediaPanel(mainSplitter);
    mediaPanel_->setMinimumWidth(150);
    mediaPanel_->setMaximumWidth(300);

    auto* centerSplitter = new QSplitter(Qt::Horizontal, mainSplitter);
    videoGrid_ = new VideoGrid(d3d11Context_, centerSplitter);
    readoutLabel_ = new QLabel(this);
    readoutLabel_->setStyleSheet("color: #9aa5b5; padding-right: 8px;");
    readoutLabel_->setText(QStringLiteral("Zoom a tile to see source → box % · zoom"));
    readoutLabel_->setToolTip(QStringLiteral(
        "Live readout of the tile being zoomed/panned: source resolution, displayed "
        "video area, area width as % of source width, and active zoom."));
    statusBar()->addPermanentWidget(readoutLabel_);
    hdrStatusLabel_ = new QLabel(this);
    hdrStatusLabel_->setStyleSheet("color: #8fc7ff; padding-right: 8px;");
    hdrStatusLabel_->setVisible(false);
    statusBar()->addPermanentWidget(hdrStatusLabel_);
    fpsLabel_ = new QLabel(this);
    fpsLabel_->setStyleSheet("color: #9aa5b5; padding-right: 8px;");
    fpsLabel_->setText(QStringLiteral("FPS --"));
    statusBar()->addPermanentWidget(fpsLabel_);
    connect(videoGrid_, &VideoGrid::viewTransformReadout, this, [this](const QString& text) {
        if (readoutLabel_) {
            readoutLabel_->setText(text);
        }
    });
    connect(videoGrid_, &VideoGrid::viewTransformReadout, this, [this](const QString& text) {
        statusBar()->showMessage(text, 4000);
    });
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
    inspectorScroll_ = inspectorScroll;

    centerSplitter->addWidget(videoGrid_);
    unifiedGrid_ = new UnifiedGridView(d3d11Context_, centerSplitter);
    unifiedGrid_->setVisible(false);
    unifiedGrid_->setDropHandler([this](const QStringList& files) {
        openMediaFiles(files);
    });
    centerSplitter->addWidget(unifiedGrid_);
    centerSplitter->addWidget(inspectorScroll);
    centerSplitter->setStretchFactor(0, 1);
    centerSplitter->setSizes({1050, 340});

    mainSplitter->addWidget(mediaPanel_);
    mainSplitter->addWidget(centerSplitter);
    mainSplitter->setStretchFactor(0, 0);
    mainSplitter->setStretchFactor(1, 1);
    mainSplitter->setSizes({240, 1400});

    timeline_ = new TimelineWidget(central);
    timeline_->setMinimumHeight(78);

    // P2.7: one draggable offset bar per active source. Dragging re-seeks that
    // source to master time + offset without disturbing the other tiles.
    sourceOffsetBar_ = new QWidget(central);
    auto* offsetGrid = new QGridLayout(sourceOffsetBar_);
    offsetGrid->setContentsMargins(8, 0, 8, 4);
    offsetGrid->setHorizontalSpacing(10);
    offsetGrid->setVerticalSpacing(2);
    for (int slot = 0; slot < MaxSources; ++slot) {
        auto* cell = new QWidget(sourceOffsetBar_);
        auto* column = new QVBoxLayout(cell);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(2);
        auto* transport = new QHBoxLayout;
        auto button = [cell, transport, slot](const QString& label, const QString& name) {
            auto* control = new QToolButton(cell);
            control->setText(label);
            control->setAccessibleName(name + QStringLiteral(" %1").arg(QChar('A' + slot)));
            control->setToolTip(control->accessibleName());
            transport->addWidget(control);
            return control;
        };
        auto* back = button(QStringLiteral("◀|"), QStringLiteral("Previous frame"));
        auto* play = button(QStringLiteral("▶"), QStringLiteral("Independent playback"));
        auto* next = button(QStringLiteral("|▶"), QStringLiteral("Next frame"));
        auto* sync = button(QStringLiteral("Sync"), QStringLiteral("Rejoin master"));
        auto* position = new QSlider(Qt::Horizontal, cell);
        position->setAccessibleName(QStringLiteral("Source %1 position").arg(QChar('A' + slot)));
        position->setRange(0, 100000);
        position->setTracking(false);
        transport->addWidget(position, 1);
        sourcePositionSliders_[slot] = position;
        sourcePlayButtons_[slot] = play;
        sourceSyncButtons_[slot] = sync;
        connect(position, &QSlider::valueChanged, this, [this, slot](int value) {
            seekLocalSource(slot, slotMedia_[slot].durationSeconds * value / 100000.0);
        });
        connect(play, &QToolButton::clicked, this, [this, slot] {
            if (!decoderStarted_[slot] || sourceStartPending_[slot]) return;
            enterLocalSource(slot);
            auto& clock = sourceClocks_[slot];
            if (clock.isPlaying()) {
                clock.pause();
            } else {
                if (decoders_[slot].isTerminal() && !decoders_[slot].hasQueuedFrames()) {
                    seekLocalSource(slot, 0.0);
                }
                clock.play();
            }
            decoders_[slot].setPlaying(clock.isPlaying());
        });
        connect(sync, &QToolButton::clicked, this, [this, slot] {
            if (!sourceLocal_[slot] || !decoderStarted_[slot]) return;
            sourceLocal_[slot] = false;
            sourceClocks_[slot].pause();
            setSourceOffset(slot, sourceOffsetSliders_[slot]->value());
            decoders_[slot].setPlaying(masterClock_.isPlaying());
        });
        for (const auto& [control, delta] : {std::pair{back, -1}, std::pair{next, 1}}) {
            connect(control, &QToolButton::clicked, this, [this, slot, delta] {
                if (!decoderStarted_[slot] || sourceStartPending_[slot] || !currentFrames_[slot]) return;
                enterLocalSource(slot);
                sourceClocks_[slot].pause();
                decoders_[slot].setPlaying(false);
                decoders_[slot].step(delta, currentFrames_[slot]->timelinePtsUs);
                forceNextFrame_[slot] = true;
            });
        }
        column->addLayout(transport);
        auto* row = new QHBoxLayout;
        column->addLayout(row);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        auto* letter = new QLabel(QString(QChar(static_cast<ushort>('A' + slot))), cell);
        letter->setStyleSheet("color: #8fb8ff; font-weight: 600;");
        auto* slider = new QSlider(Qt::Horizontal, cell);
        slider->setRange(-2000, 2000);
        slider->setValue(0);
        slider->setFixedHeight(16);
        slider->setToolTip(QStringLiteral("Drag to shift source %1 by up to ±2 s")
                               .arg(QChar(static_cast<ushort>('A' + slot))));
        auto* value = new QLabel(QStringLiteral("0 ms"), cell);
        value->setStyleSheet("color: #9aa5b5; font-size: 10px;");
        value->setMinimumWidth(52);
        row->addWidget(letter);
        row->addWidget(slider, 1);
        row->addWidget(value);
        offsetGrid->addWidget(cell, slot / 4, slot % 4);
        cell->setVisible(false);
        sourceOffsetCells_[slot] = cell;
        sourceOffsetSliders_[slot] = slider;
        sourceOffsetValues_[slot] = value;
        connect(slider, &QSlider::valueChanged, this, [this, slot, value](int milliseconds) {
            value->setText(QStringLiteral("%1 ms").arg(milliseconds));
            setSourceOffset(slot, milliseconds);
        });
        // With tracking disabled a drag commits just once, on release. Keep
        // the numeric preview responsive without repeatedly flushing the decoder.
        slider->setTracking(false);
        connect(slider, &QSlider::sliderMoved, this, [value](int milliseconds) {
            value->setText(QStringLiteral("%1 ms").arg(milliseconds));
        });
    }
    sourceOffsetBar_->setVisible(false);

    root->addWidget(topBar_);
    root->addWidget(mainSplitter, 1);
    root->addWidget(timeline_);
    root->addWidget(sourceOffsetBar_);
    setCentralWidget(central);

    if (d3d11Context_) {
        bool hdrAvailable = false;
        const QString displayInfo = d3d11Context_->displayHdrInfo(&hdrAvailable);
        inspector_->setDisplayHdrInfo(displayInfo, hdrAvailable);
    }

    // Experimental unified surface: one swap chain for the whole grid.
    // Opt-in because the UIA test/accessibility model addresses per-tile widgets.
    if (qEnvironmentVariable("VCS_UNIFIED_GRID") == QStringLiteral("1")) {
        unifiedGridMode_ = true;
        unifiedGrid_->setTileCount(activeSlotCount_);
        unifiedGrid_->setVisible(true);
        videoGrid_->setVisible(false);
        setWindowTitle(QStringLiteral("VideoCompare Studio — Unified Grid (experimental)"));
    }

    connect(mediaPanel_, &MediaPanel::filesSelected,
            this, &MainWindow::addMediaFiles);
    connect(mediaPanel_, &MediaPanel::comparisonCountChanged,
            this, &MainWindow::setComparisonCount);
    connect(videoGrid_, &VideoGrid::fileDropped,
            this, &MainWindow::loadFileIntoTile);
    connect(mediaPanel_, &MediaPanel::linkViewsToggled, this, [this](bool linked) {
        videoGrid_->setLinkedViews(linked);
        inspector_->setLinkViews(linked);
    });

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
            for (int i = 0; i < activeSlotCount_; ++i) {
                if (slotLoaded_[i] && !sourceLocal_[i]) decoders_[i].setPlaying(false);
            }
        }
    });

    connect(timeline_, &TimelineWidget::seekRequested, this, [this](double seconds) {
        masterClock_.seek(seconds);
        const qint64 masterPtsUs = static_cast<qint64>(seconds * 1000000.0);
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (!slotLoaded_[i] || !decoderStarted_[i] || sourceLocal_[i]) continue;
            decoders_[i].seek(sourceStartPtsUs_[i] + masterPtsUs + sourceOffsetUs_[i]);
            forceNextFrame_[i] = true;
            sourceStartPending_[i] = false;
        }
        timeline_->setCurrentTime(masterClock_.currentTime());
    });

    connect(timeline_, &TimelineWidget::stepFramesRequested, this, [this](int delta) {
        masterClock_.pause();
        playWhenReady_ = false;
        timeline_->setPlaying(false);
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (!slotLoaded_[i] || sourceLocal_[i]) continue;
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
    connect(inspector_, &InspectorPanel::linkViewsChanged, this, [this](bool linked) {
        videoGrid_->setLinkedViews(linked);
        if (unifiedGrid_) {
            unifiedGrid_->setLinkedViews(linked);
        }
        mediaPanel_->setLinkViews(linked);
    });
    connect(inspector_, &InspectorPanel::resetViewsRequested,
            videoGrid_, &VideoGrid::resetAllViews);
    connect(inspector_, &InspectorPanel::fullResolutionRoiChanged, this, [this](bool enabled) {
        fullResolutionRoi_ = enabled;
    });
    connect(inspector_, &InspectorPanel::hdrSettingsChanged,
            this, &MainWindow::onHdrSettingsChanged);
    connect(inspector_, &InspectorPanel::abPreviewChanged, this, [this](bool enabled) {
        abPreviewPersistent_ = enabled;
        updateABSwapState();
    });
    connect(inspector_, &InspectorPanel::abFlickerEnabledChanged, this, [this](bool enabled) {
        abFlickerEnabled_ = enabled;
        updateABSwapState();
    });
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    Q_UNUSED(watched);

    if (event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_F11) {
            toggleFullscreen();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Escape && fullscreenMode_) {
            toggleFullscreen();
            return true;
        }
    }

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

void MainWindow::updateSourceOffsetBar()
{
    if (!sourceOffsetBar_) {
        return;
    }
    bool any = false;
    for (int slot = 0; slot < MaxSources; ++slot) {
        const bool visible = slot < activeSlotCount_ && slotLoaded_[slot];
        if (sourceOffsetCells_[slot] && sourceOffsetCells_[slot]->isVisible() != visible) {
            sourceOffsetCells_[slot]->setVisible(visible);
        }
        any = any || visible;
    }
    const bool wanted = any && !fullscreenMode_ && timelineEnabled_;
    if (sourceOffsetBar_->isVisible() != wanted) {
        sourceOffsetBar_->setVisible(wanted);
    }
}

void MainWindow::enterLocalSource(int slot)
{
    if (sourceLocal_[slot]) return;
    sourceLocal_[slot] = true;
    auto& clock = sourceClocks_[slot];
    clock.setDuration(slotMedia_[slot].durationSeconds);
    clock.seek(currentFrames_[slot] ? currentFrames_[slot]->timelinePtsUs / 1000000.0 : 0.0);
    if (masterClock_.isPlaying()) clock.play();
}

void MainWindow::seekLocalSource(int slot, double seconds)
{
    if (!decoderStarted_[slot] || sourceStartPending_[slot]) return;
    enterLocalSource(slot);
    auto& clock = sourceClocks_[slot];
    // A stream's duration is an exclusive bound. Seek slightly before EOF so
    // the decoder can return a last frame rather than an empty queue.
    const double target = qMax(0.0, qMin(seconds, clock.duration() - 0.001));
    clock.seek(target);
    decoders_[slot].seek(static_cast<qint64>(target * 1000000.0));
    forceNextFrame_[slot] = true;
}

void MainWindow::setSourceOffset(int slot, int milliseconds)
{
    if (slot < 0 || slot >= MaxSources) {
        return;
    }
    sourceOffsetUs_[slot] = static_cast<qint64>(milliseconds) * 1000;
    if (!slotLoaded_[slot] || !decoderStarted_[slot] || sourceLocal_[slot]) {
        return;
    }
    const qint64 masterPtsUs = static_cast<qint64>(masterClock_.currentTime() * 1000000.0);
    decoders_[slot].seek(sourceStartPtsUs_[slot] + masterPtsUs + sourceOffsetUs_[slot]);
    forceNextFrame_[slot] = true;
}

void MainWindow::updatePanelVisibility()
{
    if (!topBar_) {
        return;
    }
    topBar_->setVisible(!fullscreenMode_);
    if (mediaPanel_) {
        mediaPanel_->setVisible(!fullscreenMode_ && mediaPanelEnabled_);
    }
    if (inspectorScroll_) {
        inspectorScroll_->setVisible(!fullscreenMode_ && inspectorEnabled_);
    }
    if (timeline_) {
        timeline_->setVisible(!fullscreenMode_ && timelineEnabled_);
    }
}

void MainWindow::toggleFullscreen()
{
    fullscreenMode_ = !fullscreenMode_;
    if (fullscreenMode_) {
        showFullScreen();
    } else {
        showNormal();
    }
    updatePanelVisibility();
    statusBar()->showMessage(
        fullscreenMode_ ? "Fullscreen playback · F11 or Esc to exit" : "Windowed mode",
        2000);
}

void MainWindow::setCompareMode(int mode)
{
    onCompareSettingsChanged(qBound(0, mode, 5), referenceSlot_, targetSlot_,
                             wipePosition_, overlayOpacity_);
}

void MainWindow::setHdrOutputMode(int mode)
{
    hdrOutputMode_ = qBound(0, mode, 3);
    if (inspector_) {
        inspector_->setHdrOutputAllowed(hdrOutputMode_ >= 2);
    }
    applyHdrOutputMode();
}

void MainWindow::applyHdrOutputMode()
{
    auto output = D3D11VideoWidget::DisplayOutput::Sdr;
    if (hdrOutputMode_ == 2) {
        output = D3D11VideoWidget::DisplayOutput::ScRgb;
    } else if (hdrOutputMode_ == 3) {
        output = D3D11VideoWidget::DisplayOutput::Hdr10;
    }
    if (videoGrid_) {
        videoGrid_->setHdrOutputPreference(hdrOutputMode_);
    }
    const int target = output == D3D11VideoWidget::DisplayOutput::Sdr ? 0 : 1;
    for (int i = 0; i < MaxSources; ++i) {
        decoders_[i].setHdrOutputTarget(target);
    }
    // Refresh paused HDR tiles so the new output target is visible immediately.
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i] || !decoderStarted_[i] || !slotMedia_[i].isHdr) continue;
        const qint64 pts = currentFrames_[i] ? currentFrames_[i]->timelinePtsUs : 0;
        decoders_[i].seek(pts);
        forceNextFrame_[i] = true;
    }
    if (output != D3D11VideoWidget::DisplayOutput::Sdr) {
        statusBar()->showMessage(
            QStringLiteral("%1 output requested · refreshing tiles…")
                .arg(output == D3D11VideoWidget::DisplayOutput::Hdr10
                         ? QStringLiteral("HDR10")
                         : QStringLiteral("scRGB")),
            4000);
    }
}

void MainWindow::updateABSwapState()
{
    const bool active = abFlickerEnabled_ && (shiftHeld_ || abPreviewPersistent_)
        && slotHasMedia(referenceSlot_) && slotHasMedia(targetSlot_)
        && referenceSlot_ != targetSlot_;
    const bool wasActive = unifiedGridMode_ ? abSwapUnified_ : videoGrid_->abSwapActive();
    videoGrid_->setABSwapActive(active);
    const bool isActive = active;
    if (unifiedGridMode_) {
        abSwapUnified_ = active;
        const auto& source = active ? currentFrames_[targetSlot_] : currentFrames_[referenceSlot_];
        if (source && !source->softwarePreview.isNull()) {
            unifiedGrid_->setTileImage(referenceSlot_, source->softwarePreview);
        }
        if (wasActive != isActive) {
            statusBar()->showMessage(
                isActive
                    ? QStringLiteral("A/B Flicker: showing Candidate in Reference tile · release Shift to restore")
                    : QStringLiteral("A/B Flicker: Reference restored"),
                1200);
        }
        return;
    }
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

void MainWindow::openFileInSlot(int slotIndex, const QString& path)
{
    loadFileIntoTile(slotIndex, path);
}

void MainWindow::startPlayback()
{
    autoPlayRequested_ = true;
    if (loadedSourceCount() > 0) {
        beginPlaybackWhenReady();
    }
}

void MainWindow::addMediaFiles(const QStringList& paths)
{
    if (paths.isEmpty()) {
        return;
    }
    if (probeWatcher_->isRunning()) {
        statusBar()->showMessage("A media-probe task is already running. Wait for it to finish.", 3500);
        return;
    }

    if (masterClock_.isPlaying()) {
        masterClock_.pause();
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (slotLoaded_[i] && !sourceLocal_[i]) decoders_[i].setPlaying(false);
        }
        timeline_->setPlaying(false);
    }

    // Grow the visible layout when the added batch needs more empty slots.
    int emptySlots = 0;
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i]) ++emptySlots;
    }
    if (emptySlots < paths.size() && activeSlotCount_ < MaxSources) {
        const int newCount = qMin(MaxSources, activeSlotCount_ + (paths.size() - emptySlots));
        setComparisonCount(newCount);
        emptySlots = 0;
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (!slotLoaded_[i]) ++emptySlots;
        }
    }

    QStringList accepted;
    QVector<int> targetSlots;
    for (const QString& path : paths) {
        int slot = -1;
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (!slotLoaded_[i] && !targetSlots.contains(i)) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            break;
        }
        targetSlots.append(slot);
        accepted.append(path);
    }

    if (accepted.isEmpty()) {
        QMessageBox::information(
            this,
            "No free comparison slot",
            "All visible slots are in use. Increase the number of sources in the "
            "Compare selector, or drop a file onto a specific tile to replace it.");
        return;
    }
    if (accepted.size() < paths.size()) {
        statusBar()->showMessage(
            QStringLiteral("Only %1 of %2 files fit into the visible slots.")
                .arg(accepted.size())
                .arg(paths.size()),
            5000);
    }

    pendingProbeSlots_ = targetSlots;
    statusBar()->showMessage(QStringLiteral("Reading metadata for %1 file(s) in background…").arg(accepted.size()));
    probeWatcher_->setFuture(QtConcurrent::run([accepted]() {
        QVector<MediaProbeResult> results;
        results.reserve(accepted.size());
        MediaProbe probe;
        for (const QString& path : accepted) {
            results.append(probe.probe(path));
        }
        return results;
    }));
}

void MainWindow::onMediaProbeFinished()
{
    QStringList errors;
    const QVector<MediaProbeResult> results = probeWatcher_->result();

    for (int i = 0; i < results.size() && i < pendingProbeSlots_.size(); ++i) {
        const int slot = pendingProbeSlots_[i];
        const MediaProbeResult& result = results[i];
        if (!result.ok) {
            errors << result.error;
            continue;
        }
        if (decoderStarted_[slot]) {
            decoders_[slot].stop();
            decoderStarted_[slot] = false;
        }
        sourceLocal_[slot] = false;
        sourceClocks_[slot] = MasterClock{};
        slotMedia_[slot] = result.metadata;
        slotLoaded_[slot] = true;
        currentFrames_[slot].reset();
        sourceStartPtsUs_[slot] = 0;
        sourceStartPending_[slot] = false;
        forceNextFrame_[slot] = false;
        requestedStartFrames_[slot] = 0;
    }
    pendingProbeSlots_.clear();

    refreshMediaViews();

    for (int i = 0; i < activeSlotCount_; ++i) {
        if (slotLoaded_[i] && !decoderStarted_[i]) {
            startDecoderForSlot(i);
        }
    }

    updatePreviewRequirements();
    videoGrid_->setABComparePair(referenceSlot_, targetSlot_);
    updateABSwapState();
    if (autoPlayRequested_ && errors.isEmpty() && loadedSourceCount() > 0) {
        beginPlaybackWhenReady();
    }
    if (!errors.isEmpty()) {
        if (exportCommandLine_) {
            QTextStream stream(stderr);
            stream << errors.join('\n') << Qt::endl;
            pendingCommandLineExport_.reset();
            QCoreApplication::exit(1);
            return;
        }
        QMessageBox::warning(this, "Some files could not be added", errors.join('\n'));
    }
    if (!queuedSlotLoads_.isEmpty()) {
        const QPair<int, QString> next = queuedSlotLoads_.takeFirst();
        QTimer::singleShot(0, this, [this, next]() {
            loadFileIntoTile(next.first, next.second);
        });
    }
}

void MainWindow::setComparisonCount(int count)
{
    count = qBound(1, count, MaxSources);
    if (count == activeSlotCount_) {
        mediaPanel_->setComparisonCount(count);
        videoGrid_->setActiveTileCount(count);
        if (unifiedGrid_) unifiedGrid_->setTileCount(count);
        return;
    }

    if (count < activeSlotCount_) {
        for (int slot = count; slot < MaxSources; ++slot) {
            if (!slotLoaded_[slot] && !decoderStarted_[slot]) {
                continue;
            }
            // Keep the source loaded and its tile metadata intact so increasing
            // the count again restores it; only stop the decoder to save GPU
            // and memory while the tile is hidden.
            decoders_[slot].stop();
            decoderStarted_[slot] = false;
            sourceLocal_[slot] = false;
            sourceClocks_[slot] = MasterClock{};
            sourceStartPending_[slot] = false;
            forceNextFrame_[slot] = false;
            currentFrames_[slot].reset();
            sourceStartPtsUs_[slot] = 0;
        }
    }

    activeSlotCount_ = count;
    if (referenceSlot_ >= activeSlotCount_) {
        referenceSlot_ = 0;
    }
    if (targetSlot_ >= activeSlotCount_ || targetSlot_ == referenceSlot_) {
        targetSlot_ = activeSlotCount_ > 1 ? (referenceSlot_ == 0 ? 1 : 0) : referenceSlot_;
    }

    mediaPanel_->setComparisonCount(count);
    videoGrid_->setActiveTileCount(count);
    refreshMediaViews();

    // Restart decoders for sources that became visible again and align them to
    // the current master-clock position instead of restarting from frame zero.
    const qint64 masterPtsUs = static_cast<qint64>(masterClock_.currentTime() * 1000000.0);
    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        if (!slotLoaded_[slot] || decoderStarted_[slot]) {
            continue;
        }
        startDecoderForSlot(slot);
        if (decoderStarted_[slot] && masterPtsUs > 0) {
            decoders_[slot].seek(masterPtsUs);
            sourceLocal_[slot] = false;
            sourceClocks_[slot] = MasterClock{};
            sourceStartPending_[slot] = false;
            forceNextFrame_[slot] = true;
        }
    }

    updatePreviewRequirements();
    videoGrid_->setABComparePair(referenceSlot_, targetSlot_);
    updateABSwapState();
    statusBar()->showMessage(
        QStringLiteral("Comparison layout: %1 source%2")
            .arg(count)
            .arg(count == 1 ? QString() : QStringLiteral("s")),
        2500);
}

void MainWindow::loadFileIntoTile(int slotIndex, const QString& path)
{
    if (slotIndex < 0 || slotIndex >= MaxSources || path.isEmpty()) {
        return;
    }
    if (probeWatcher_->isRunning()) {
        // Queue the request instead of dropping it: drops can arrive while a
        // previous probe is still running.
        queuedSlotLoads_.append(qMakePair(slotIndex, path));
        statusBar()->showMessage("Queued the dropped file until the current probe finishes.", 3000);
        return;
    }
    if (masterClock_.isPlaying()) {
        masterClock_.pause();
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (slotLoaded_[i] && !sourceLocal_[i]) decoders_[i].setPlaying(false);
        }
        timeline_->setPlaying(false);
    }
    if (slotIndex >= activeSlotCount_) {
        setComparisonCount(slotIndex + 1);
    }

    pendingProbeSlots_ = QVector<int>{slotIndex};
    const QChar slotLabel = QChar(static_cast<ushort>('A' + slotIndex));
    statusBar()->showMessage(
        QStringLiteral("Loading %1 into slot %2…").arg(QFileInfo(path).fileName(), QString(slotLabel)),
        4000);
    probeWatcher_->setFuture(QtConcurrent::run([path]() {
        QVector<MediaProbeResult> results;
        MediaProbe probe;
        results.append(probe.probe(path));
        return results;
    }));
}

bool MainWindow::slotHasMedia(int slot) const
{
    return slot >= 0 && slot < MaxSources && slotLoaded_[slot];
}

int MainWindow::loadedSourceCount() const
{
    int count = 0;
    for (bool loaded : slotLoaded_) {
        if (loaded) ++count;
    }
    return count;
}

void MainWindow::startDecoderForSlot(int slot)
{
    if (slot < 0 || slot >= MaxSources || !slotLoaded_[slot] || decoderStarted_[slot]) {
        return;
    }
    const bool previewRequired = compareMode_ != static_cast<int>(CompareMode::Grid)
        && (slot == referenceSlot_ || slot == targetSlot_);
    decoders_[slot].setPreviewRequired(previewRequired);
    const bool started = decoders_[slot].start(
        slotMedia_[slot], d3d11Context_, qMax(1, loadedSourceCount()));
    decoderStarted_[slot] = started;
    sourceStartPending_[slot] = started;
    forceNextFrame_[slot] = started;
    requestedStartFrames_[slot] = 0;
    sourceStartPtsUs_[slot] = 0;
    currentFrames_[slot].reset();
    videoGrid_->setFrame(slot, {});
    videoGrid_->setPlaybackStatus(slot, QStringLiteral("Opening decoder…"));
    if (started && masterClock_.isPlaying()) {
        decoders_[slot].setPlaying(true);
    }
}

void MainWindow::refreshMediaViews()
{
    videoGrid_->setActiveTileCount(activeSlotCount_);

    QVector<QPair<int, MediaMetadata>> sources;
    for (int slot = 0; slot < MaxSources; ++slot) {
        if (slotLoaded_[slot]) {
            videoGrid_->setTileMedia(slot, slotMedia_[slot]);
            sources.append(qMakePair(slot, slotMedia_[slot]));
        } else {
            videoGrid_->clearTile(slot);
        }
    }
    for (int i = 0; i < currentFrames_.size(); ++i) {
        if (currentFrames_[i]) videoGrid_->setFrame(i, currentFrames_[i]);
    }
    mediaPanel_->setSources(sources);
    inspector_->setSlotMedia(slotMedia_, slotLoaded_);
    updatePlaybackDuration();
}

void MainWindow::updatePlaybackDuration()
{
    double duration = 0.0;
    bool first = true;
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i]) continue;
        const double remaining = qMax(
            0.0, slotMedia_[i].durationSeconds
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
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (slotLoaded_[i] && sourceStartPending_[i]) return true;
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
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (slotLoaded_[i] && !sourceLocal_[i]) decoders_[i].setPlaying(true);
    }
    timeline_->setPlaying(true);
}

void MainWindow::applyStartFrames(const QVector<qint64>& frameNumbers)
{
    if (loadedSourceCount() == 0) return;

    masterClock_.pause();
    masterClock_.seek(0.0);
    playWhenReady_ = false;
    stepAnchorPending_ = false;
    timeline_->setPlaying(false);

    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i]) continue;
        decoders_[i].setPlaying(false);
        sourceLocal_[i] = false;
        sourceClocks_[i] = MasterClock{};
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
    const bool differenceToggled =
        (mode == static_cast<int>(CompareMode::Difference))
        != (compareMode_ == static_cast<int>(CompareMode::Difference));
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
        if (unifiedGrid_) {
            unifiedGrid_->clearComparison();
        }
    }
    updatePreviewRequirements();

    // Only seek when a new source pair enters the comparison pipeline. Moving
    // the Wipe or Opacity slider must not repeatedly interrupt video playback.
    if (compareMode_ != static_cast<int>(CompareMode::Grid)
        && (pairChanged || enteringCompare || differenceToggled)) {
        const qint64 masterPtsUs = static_cast<qint64>(masterClock_.currentTime() * 1000000.0);
        const int compareSlots[] = {referenceSlot_, targetSlot_};
        for (int slot : compareSlots) {
            if (slot < activeSlotCount_ && slotHasMedia(slot) && decoderStarted_[slot]
                && !sourceStartPending_[slot]) {
                const qint64 target = sourceLocal_[slot] && currentFrames_[slot]
                    ? currentFrames_[slot]->timelinePtsUs
                    : sourceStartPtsUs_[slot] + masterPtsUs + sourceOffsetUs_[slot];
                decoders_[slot].seek(target);
                forceNextFrame_[slot] = true;
            }
        }
    }
    updateABSwapState();
}

void MainWindow::updatePreviewRequirements()
{
    for (int i = 0; i < MaxSources; ++i) {
        const bool differencePair = compareMode_ == static_cast<int>(CompareMode::Difference)
        && (i == referenceSlot_ || i == targetSlot_) && slotLoaded_[i];
    decoders_[i].setAnalysisPreviewRequired(differencePair);
    const bool needed = (compareMode_ != static_cast<int>(CompareMode::Grid)
            && (i == referenceSlot_ || i == targetSlot_)
            && slotLoaded_[i])
        || (unifiedGridMode_ && slotLoaded_[i]
            && decoders_[i].activeMode() != DecodeMode::HardwareD3D11VA);
        decoders_[i].setPreviewRequired(needed);
    }
}

void MainWindow::updateFullResolutionRoi()
{
    // Shift A/B swaps existing frames only. Never trigger a decoder refresh as
    // a side effect of the temporary view transform while Shift is held.
    if (videoGrid_->abSwapActive()) return;
    const bool compare = compareMode_ != static_cast<int>(CompareMode::Grid);
    const auto zoomed = [this](int slot) {
        return slotHasMedia(slot) && videoGrid_->viewTransform(slot).scale > 1.0001;
    };
    const bool pairZoomed = compare && (zoomed(referenceSlot_) || zoomed(targetSlot_));
    for (int slot = 0; slot < MaxSources; ++slot) {
        const bool active = slot < activeSlotCount_ && slotLoaded_[slot] && decoderStarted_[slot];
        const bool inPair = compare && (slot == referenceSlot_ || slot == targetSlot_);
        const bool wanted = fullResolutionRoi_ && active && (inPair ? pairZoomed : zoomed(slot));
        if (decoders_[slot].setFullResolutionPreview(wanted) || !wanted) {
            roiRefreshPending_[slot] = wanted;
        }
        if (!roiRefreshPending_[slot] || forceNextFrame_[slot] || sourceStartPending_[slot]) continue;
        const auto& frame = currentFrames_[slot];
        if (!frame) continue;
        roiRefreshPending_[slot] = false;
        const bool playing = sourceLocal_[slot] ? sourceClocks_[slot].isPlaying() : masterClock_.isPlaying();
        if (playing || (frame->hardwareFrame && !inPair)) continue;
        if (frame->softwarePreview.size() == QSize(frame->width, frame->height)) continue;
        // A paused viewer will not consume newer frames. Request one refresh
        // at the current PTS when entering native ROI mode, not on every pan.
        decoders_[slot].seek(frame->timelinePtsUs);
        forceNextFrame_[slot] = true;
    }
}

void MainWindow::onHdrSettingsChanged(int outputMode, int targetPeakNits, int toneMapMode)
{
    const int previousOutputMode = hdrOutputMode_;
    hdrOutputMode_ = outputMode;
    hdrTargetPeakNits_ = targetPeakNits;
    hdrToneMapMode_ = toneMapMode;
    if (hdrOutputMode_ != previousOutputMode) {
        applyHdrOutputMode();
    }
    for (int i = 0; i < MaxSources; ++i) {
        decoders_[i].setHdrToneMapAlgorithm(hdrToneMapMode_);
    }
    // Rebuild the graph on the next frame and refresh paused HDR tiles so the
    // algorithm change is visible immediately.
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i] || !decoderStarted_[i] || !slotMedia_[i].isHdr) continue;
        const qint64 pts = currentFrames_[i] ? currentFrames_[i]->timelinePtsUs : 0;
        decoders_[i].seek(pts);
        forceNextFrame_[i] = true;
    }
    statusBar()->showMessage(
        QStringLiteral("Tone map set to %1 · SDR BT.709 preview updates now; "
                       "output mode and target peak remain preferences.")
            .arg(hdrToneMapMode_ == 0 ? QStringLiteral("auto")
                 : hdrToneMapMode_ == 1 ? QStringLiteral("BT.2390")
                 : hdrToneMapMode_ == 2 ? QStringLiteral("BT.2446 A")
                 : hdrToneMapMode_ == 3 ? QStringLiteral("Hable")
                                        : QStringLiteral("Mobius")),
        6500);
}

void MainWindow::updateComparisonPreview()
{
    if (compareMode_ == static_cast<int>(CompareMode::Grid)
        || !slotHasMedia(referenceSlot_) || !slotHasMedia(targetSlot_)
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

    {
        // All non-Grid modes are composed by the D3D11 compositor.
        videoGrid_->setComparisonPair(targetSlot_, reference->softwarePreview,
                                      candidate->softwarePreview, compareMode_,
                                      wipePosition_, overlayOpacity_, blink);
        if (unifiedGridMode_ && unifiedGrid_) {
            unifiedGrid_->setComparisonPair(targetSlot_, reference->softwarePreview,
                                            candidate->softwarePreview, compareMode_,
                                            wipePosition_, overlayOpacity_, blink);
        }
        lastCompareReferencePts_ = reference->timelinePtsUs;
        lastCompareTargetPts_ = candidate->timelinePtsUs;
        lastCompareMode_ = compareMode_;
        lastBlinkState_ = blink;
        lastCompareReferenceView_ = referenceView;
        lastCompareTargetView_ = targetView;
        hasLastCompareViews_ = true;
        return;
    }

}

void MainWindow::updateUnifiedTile(int slot, const DecodedFramePtr& frame)
{
    if (!unifiedGridMode_ || !unifiedGrid_ || !frame) {
        return;
    }
    if (frame->nativeFrame && frame->nativeFrame->format == AV_PIX_FMT_D3D11) {
        if (!unifiedHardwareSeen_[slot]) {
            unifiedHardwareSeen_[slot] = true;
            decoders_[slot].setPreviewRequired(false);
        }
        unifiedGrid_->setTileHardwareFrame(slot, frame->nativeFrame.get());
        return;
    }
    if (abSwapUnified_ && slot == referenceSlot_) {
        const auto& candidate = currentFrames_[targetSlot_];
        if (candidate && !candidate->softwarePreview.isNull()) {
            unifiedGrid_->setTileImage(slot, candidate->softwarePreview);
            return;
        }
    }
    if (!frame->softwarePreview.isNull()) {
        unifiedGrid_->setTileImage(slot, frame->softwarePreview);
    }
    if (slot >= 0 && slot < activeSlotCount_ && slotLoaded_[slot]) {
        const MediaMetadata& media = slotMedia_[slot];
        const QString label = QStringLiteral("%1 · %2×%3 · %4 fps")
            .arg(QChar(QLatin1Char('A' + slot)))
            .arg(media.width)
            .arg(media.height)
            .arg(media.nominalFrameRate > 0.0 ? media.nominalFrameRate : media.frameRate,
                 0, 'f', 2);
        if (unifiedLabels_[slot] != label) {
            unifiedLabels_[slot] = label;
            unifiedGrid_->setTileLabel(slot, label);
        }
    }
}

void MainWindow::restartPlaybackLoop()
{
    masterClock_.seek(0.0);
    masterClock_.play();
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i] || !decoderStarted_[i] || sourceLocal_[i]) continue;
        decoders_[i].seek(sourceStartPtsUs_[i] + sourceOffsetUs_[i]);
        decoders_[i].setPlaying(true);
        forceNextFrame_[i] = true;
        sourceStartPending_[i] = false;
    }
    timeline_->setPlaying(true);
    hasLastCompareViews_ = false;
    lastCompareReferencePts_ = -1;
    lastCompareTargetPts_ = -1;
}

void MainWindow::updateTimeline()
{
    updateSourceOffsetBar();
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - lastFpsMs_ >= 1000) {
            const qint64 total = unifiedGridMode_ && unifiedGrid_
                ? unifiedGrid_->frameCount() : videoGrid_->frameCount();
            const double seconds = (now - lastFpsMs_) / 1000.0;
            if (lastFpsMs_ > 0 && seconds > 0.0 && fpsLabel_) {
                fpsLabel_->setText(QStringLiteral("FPS %1")
                    .arg((total - lastFrameCount_) / seconds, 0, 'f', 1));
            }
            lastFpsMs_ = now;
            lastFrameCount_ = total;
        }
    }
    if (hdrOutputMode_ >= 2 && videoGrid_) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - lastHdrStatusMs_ >= 500) {
            lastHdrStatusMs_ = now;
            const int active = videoGrid_->hdrActiveCount();
            if (hdrStatusLabel_) {
                hdrStatusLabel_->setVisible(true);
                hdrStatusLabel_->setText(
                    QStringLiteral("%1 output · %2 tile(s) HDR active")
                        .arg(hdrOutputMode_ == 3 ? QStringLiteral("HDR10")
                                                 : QStringLiteral("scRGB"))
                        .arg(active));
            }
        }
    } else if (hdrStatusLabel_ && hdrStatusLabel_->isVisible()) {
        hdrStatusLabel_->setVisible(false);
    }

    if (compareMode_ == static_cast<int>(CompareMode::Difference)
        && slotHasMedia(referenceSlot_) && slotHasMedia(targetSlot_)) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - lastDifferenceStatsMs_ >= 500) {
            lastDifferenceStatsMs_ = now;
            const auto& reference = currentFrames_[referenceSlot_];
            const auto& candidate = currentFrames_[targetSlot_];
            if (reference && candidate && !reference->softwarePreview.isNull()
                && !candidate->softwarePreview.isNull()) {
                const auto stats = CompareEngine::computeLinearDifferenceStats(
                    reference->softwarePreview, candidate->softwarePreview,
                    videoGrid_->viewTransform(referenceSlot_),
                    videoGrid_->viewTransform(targetSlot_));
                if (stats.valid) {
                    const bool precise = reference->analysisTrueDepth
                        && candidate->analysisTrueDepth;
                    statusBar()->showMessage(
                        QStringLiteral("Difference · %1 · MAE %2 · PSNR %3 dB")
                            .arg(precise ? QStringLiteral("16-bit linear")
                                         : QStringLiteral("8-bit preview linear"))
                            .arg(stats.meanAbsoluteDifference, 0, 'f', 4)
                            .arg(stats.psnrDb, 0, 'f', 2),
                        1500);
                }
            }
        }
    }
    const double masterSeconds = masterClock_.currentTime();
    const qint64 masterPtsUs = static_cast<qint64>(masterSeconds * 1000000.0);

    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i] || !decoderStarted_[i]) continue;

        if (sourceStartPending_[i] || forceNextFrame_[i]) {
            DecodedFramePtr frame;
            if (decoders_[i].tryTakeNextFrame(frame)) {
                currentFrames_[i] = frame;
                videoGrid_->setFrame(i, frame);
                updateUnifiedTile(i, frame);
                const bool wasStartPending = sourceStartPending_[i];
                if (wasStartPending) {
                    sourceStartPtsUs_[i] = frame->timelinePtsUs;
                    sourceStartPending_[i] = false;
                    updatePlaybackDuration();
                }
                forceNextFrame_[i] = false;
                if (i == referenceSlot_ || i == targetSlot_) lastCompareMode_ = -1;
                const bool comparePreviewNeeded =
                    compareMode_ != static_cast<int>(CompareMode::Grid)
                    && (i == referenceSlot_ || i == targetSlot_);
                if (wasStartPending && comparePreviewNeeded && frame->softwarePreview.isNull()) {
                    // The selected start frame may have entered the queue just
                    // before preview readback was enabled. Re-decode it once.
                    decoders_[i].seek(sourceStartPtsUs_[i] + sourceOffsetUs_[i]);
                    forceNextFrame_[i] = true;
                }
                if (sourceLocal_[i] && !sourceClocks_[i].isPlaying()) {
                    sourceClocks_[i].seek(frame->timelinePtsUs / 1000000.0);
                }
                if (stepAnchorPending_ && i == referenceSlot_ && !sourceLocal_[i]) {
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
        } else if (sourceLocal_[i] ? sourceClocks_[i].isPlaying() : masterClock_.isPlaying()) {
            const qint64 targetSourcePtsUs = sourceLocal_[i]
                ? static_cast<qint64>(sourceClocks_[i].currentTime() * 1000000.0)
                : sourceStartPtsUs_[i] + masterPtsUs + sourceOffsetUs_[i];
            DecodedFramePtr frame;
            if (decoders_[i].tryTakeFrameForTime(targetSourcePtsUs, frame)) {
                currentFrames_[i] = frame;
                videoGrid_->setFrame(i, frame);
                updateUnifiedTile(i, frame);
            }
        }
        if (sourceLocal_[i] && (decoders_[i].isTerminal() && !decoders_[i].hasQueuedFrames())) {
            sourceClocks_[i].pause();
            decoders_[i].setPlaying(false);
        } else if (sourceLocal_[i] && !sourceClocks_[i].isPlaying()) {
            decoders_[i].setPlaying(false);
        }
        const bool localPlaying = sourceLocal_[i] ? sourceClocks_[i].isPlaying() : masterClock_.isPlaying();
        const QString icon = localPlaying ? QStringLiteral("Ⅱ") : QStringLiteral("▶");
        if (sourcePlayButtons_[i]->text() != icon) sourcePlayButtons_[i]->setText(icon);
        sourceSyncButtons_[i]->setEnabled(sourceLocal_[i]);
        auto* position = sourcePositionSliders_[i];
        if (!position->isSliderDown() && slotMedia_[i].durationSeconds > 0.0) {
            const QSignalBlocker blocked(position);
            const double seconds = currentFrames_[i] ? currentFrames_[i]->timelinePtsUs / 1000000.0 : 0.0;
            position->setValue(qRound(qBound(0.0, seconds / slotMedia_[i].durationSeconds, 1.0) * 100000));
        }
        videoGrid_->setPlaybackStatus(i, decoders_[i].statusMessage());
    }

    if (stepAnchorPending_) {
        bool referenceDone = referenceSlot_ >= activeSlotCount_
            || !slotHasMedia(referenceSlot_)
            || !forceNextFrame_[referenceSlot_];
        if (referenceDone) stepAnchorPending_ = false;
    }

    if (playWhenReady_ && !anyStartSeekPending()) {
        beginPlaybackWhenReady();
    }

    if (!masterClock_.isPlaying() && masterClock_.duration() > 0.0
        && masterClock_.currentTime() >= masterClock_.duration() - 0.001) {
        if (loopPlayback_ && loadedSourceCount() > 0) {
            restartPlaybackLoop();
        } else {
            for (int i = 0; i < activeSlotCount_; ++i) {
                if (slotLoaded_[i] && !sourceLocal_[i]) decoders_[i].setPlaying(false);
            }
            timeline_->setPlaying(false);
        }
    }

    if (masterClock_.isPlaying() && loadedSourceCount() > 0) {
        bool allEnded = true;
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (!slotLoaded_[i] || sourceLocal_[i]) continue;
            if (!decoders_[i].isTerminal() || decoders_[i].hasQueuedFrames()) {
                allEnded = false;
                break;
            }
        }
        if (allEnded) {
            if (loopPlayback_ && loadedSourceCount() > 0) {
                restartPlaybackLoop();
            } else {
                masterClock_.pause();
                for (int i = 0; i < activeSlotCount_; ++i) {
                    if (slotLoaded_[i] && !sourceLocal_[i]) decoders_[i].setPlaying(false);
                }
                timeline_->setPlaying(false);
            }
        }
    }

    updateFullResolutionRoi();
    updateComparisonPreview();
    timeline_->setCurrentTime(masterClock_.currentTime());
    const auto& referenceFrame = currentFrames_[referenceSlot_];
    timeline_->setFrameNumber(referenceFrame
        ? static_cast<qint64>(referenceFrame->decodeOrdinal) + 1 : -1);
    if (!masterClock_.isPlaying()) {
        timeline_->setPlaying(false);
    }
    updateDecoderStatus();
}

double MainWindow::exportDurationSeconds() const
{
    double duration = 0.0;
    const int exportSlots[] = {referenceSlot_, targetSlot_};
    for (const int slot : exportSlots) {
        if (!slotHasMedia(slot)) {
            continue;
        }
        const double sourceDuration = slotMedia_[slot].durationSeconds;
        if (sourceDuration <= 0.0) {
            continue;
        }
        duration = duration <= 0.0 ? sourceDuration : qMin(duration, sourceDuration);
    }
    return duration;
}

void MainWindow::chooseAndStartExport()
{
    if (exportRunning_) {
        return;
    }
    if (!slotHasMedia(referenceSlot_) || !slotHasMedia(targetSlot_)
        || referenceSlot_ == targetSlot_) {
        QMessageBox::warning(
            this, "Export comparison",
            "Load a reference and a candidate source before exporting.");
        return;
    }
    if (compareMode_ == static_cast<int>(CompareMode::Grid)) {
        QMessageBox::information(
            this, "Export comparison",
            "Grid mode has no single comparison image. Select Split, Wipe, "
            "Overlay, Blink or Difference in the Compare tab, then export.");
        return;
    }
    const double duration = exportDurationSeconds();
    if (!(duration > 0.0)) {
        QMessageBox::warning(
            this, "Export comparison",
            "The selected sources do not report a usable duration.");
        return;
    }

    const QFileInfo referenceInfo(slotMedia_[referenceSlot_].filePath);
    const QFileInfo candidateInfo(slotMedia_[targetSlot_].filePath);
    const QString suggestedName = QStringLiteral("%1_vs_%2.mp4")
        .arg(referenceInfo.completeBaseName(), candidateInfo.completeBaseName());
    QString outputPath = QFileDialog::getSaveFileName(
        this,
        "Export comparison as MP4",
        QDir(referenceInfo.absolutePath()).filePath(suggestedName),
        "MP4 video (*.mp4)");
    if (outputPath.isEmpty()) {
        return;
    }
    if (!outputPath.endsWith(QStringLiteral(".mp4"), Qt::CaseInsensitive)) {
        outputPath += QStringLiteral(".mp4");
    }

    VideoExportRequest request;
    request.referencePath = slotMedia_[referenceSlot_].filePath;
    request.candidatePath = slotMedia_[targetSlot_].filePath;
    request.outputPath = outputPath;
    request.mode = static_cast<CompareMode>(compareMode_);
    request.wipePosition = wipePosition_;
    request.overlayOpacity = overlayOpacity_;
    request.startSeconds = 0.0;
    request.endSeconds = duration;
    request.outputFps = slotMedia_[referenceSlot_].frameRate;
    request.referenceView = videoGrid_->viewTransform(referenceSlot_);
    request.candidateView = videoGrid_->viewTransform(targetSlot_);
    startExport(request, false);
}

void MainWindow::startExport(const VideoExportRequest& request, bool commandLine)
{
    exportRunning_ = true;
    exportCommandLine_ = commandLine;
    if (exportButton_) {
        exportButton_->setEnabled(false);
    }
    statusBar()->showMessage(QStringLiteral("Exporting comparison video… 0%"));

    if (!exportWatcher_) {
        exportWatcher_ = new QFutureWatcher<VideoExportResult>(this);
        connect(exportWatcher_, &QFutureWatcher<VideoExportResult>::finished,
                this, &MainWindow::onExportFinished);
    }

    const VideoExportRequest requestCopy = request;
    auto reportProgress = [this](double fraction) {
        const int percent = qBound(
            0, static_cast<int>(std::lround(fraction * 100.0)), 100);
        QMetaObject::invokeMethod(this, [this, percent]() {
            statusBar()->showMessage(
                QStringLiteral("Exporting comparison video… %1%").arg(percent));
        }, Qt::QueuedConnection);
    };
    exportWatcher_->setFuture(QtConcurrent::run([requestCopy, reportProgress]() {
        return VideoExporter::run(requestCopy, reportProgress);
    }));
}

void MainWindow::onExportFinished()
{
    if (!exportWatcher_) {
        return;
    }
    const VideoExportResult result = exportWatcher_->result();
    exportRunning_ = false;
    const bool commandLine = exportCommandLine_;
    exportCommandLine_ = false;
    if (exportButton_) {
        exportButton_->setEnabled(true);
    }

    if (result.ok) {
        statusBar()->showMessage(
            QStringLiteral("Export complete: %1").arg(result.outputPath), 12000);
        if (commandLine) {
            QTextStream stream(stdout);
            stream << result.outputPath << '\n';
            stream.flush();
            QCoreApplication::exit(0);
        } else {
            QMessageBox::information(
                this, "Export complete",
                QStringLiteral("%1\n%2 × %3 · %4 fps · %5 frames · %6 s")
                    .arg(result.outputPath)
                    .arg(result.width)
                    .arg(result.height)
                    .arg(result.fps, 0, 'f', 2)
                    .arg(result.frameCount)
                    .arg(result.durationSeconds, 0, 'f', 2));
        }
        return;
    }

    statusBar()->showMessage(
        QStringLiteral("Export failed: %1").arg(result.error), 12000);
    if (commandLine) {
        QTextStream stream(stderr);
        stream << result.error << '\n';
        stream.flush();
        QCoreApplication::exit(1);
    } else {
        QMessageBox::critical(this, "Export failed", result.error);
    }
}

bool MainWindow::startCommandLineExport(const VideoExportRequest& request)
{
    if (request.referencePath.isEmpty() || request.candidatePath.isEmpty()
        || request.outputPath.isEmpty()) {
        return false;
    }
    if (!QFileInfo::exists(request.referencePath)
        || !QFileInfo::exists(request.candidatePath)) {
        return false;
    }

    pendingCommandLineExport_ = request;
    exportCommandLine_ = true;
    if (activeSlotCount_ < 2) {
        setComparisonCount(2);
    }
    // Loading through the normal slot path exercises the real probe and decoder
    // startup, and the timer below waits until both first frames are displayed.
    openFileInSlot(0, request.referencePath);
    openFileInSlot(1, request.candidatePath);

    if (!commandLineExportTimer_) {
        commandLineExportTimer_ = new QTimer(this);
        commandLineExportTimer_->setInterval(50);
        connect(commandLineExportTimer_, &QTimer::timeout,
                this, &MainWindow::maybeStartCommandLineExport);
    }
    commandLineWaitMs_ = 0;
    commandLineExportTimer_->start();
    return true;
}

void MainWindow::maybeStartCommandLineExport()
{
    if (!pendingCommandLineExport_) {
        if (commandLineExportTimer_) {
            commandLineExportTimer_->stop();
        }
        return;
    }
    commandLineWaitMs_ += commandLineExportTimer_ ? commandLineExportTimer_->interval() : 50;
    const bool firstFramesReady = slotLoaded_[0] && slotLoaded_[1]
        && currentFrames_[0] && currentFrames_[1]
        && !sourceStartPending_[0] && !sourceStartPending_[1];
    if (!firstFramesReady && commandLineWaitMs_ < 20000) {
        return;
    }
    if (commandLineExportTimer_) {
        commandLineExportTimer_->stop();
    }
    if (!firstFramesReady) {
        QTextStream stream(stderr);
        stream << "Command line export timed out waiting for the first decoded frame."
               << '\n';
        stream.flush();
        pendingCommandLineExport_.reset();
        QCoreApplication::exit(1);
        return;
    }

    const VideoExportRequest request = *pendingCommandLineExport_;
    pendingCommandLineExport_.reset();
    startExport(request, true);
}

void MainWindow::updateDecoderStatus()
{
    QStringList statuses;
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i]) continue;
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
