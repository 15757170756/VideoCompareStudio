#include "ui/ui_text.h"
#include "app/main_window.h"
#include "ui/workspace_style.h"

#include "render/d3d11_context.h"
#include "render/playback_trace.h"
#include "media/source_pixel.h"
#include "ui/frame_step_button.h"
#include "ui/inspector_panel.h"
#include "ui/media_panel.h"
#include "ui/scene_browser.h"
#include <QComboBox>
#include "ui/timeline_widget.h"
#include "ui/video_grid.h"

#include "render/d3d11_video_widget.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixfmt.h>
}

#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QCursor>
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
#include <QMouseEvent>
#include <QPair>
#include <QScreen>
#include <QSaveFile>
#include <QStandardPaths>
#include <QToolTip>
#include <QUuid>
#include <QScrollArea>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>


namespace vcs {
namespace {

constexpr int WindowedPlaybackMargin = 6;

class InspectorRail final : public QToolButton {
public:
    explicit InspectorRail(QWidget* parent) : QToolButton(parent) {}

    QSize sizeHint() const override
    {
        const QFontMetrics metrics(font());
        const QString label = text();
        if (hasUprightLabel(label)) {
            int glyphWidth = 0;
            for (const auto character : label) {
                glyphWidth = qMax(glyphWidth, metrics.horizontalAdvance(character));
            }
            return {qMax(28, glyphWidth + 12), lineHeight(metrics) * static_cast<int>(label.size()) + 12};
        }
        return {qMax(28, metrics.height() + 12), qMax(96, metrics.horizontalAdvance(label) + 16)};
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QStyleOptionToolButton option;
        initStyleOption(&option);
        const QString label = text();
        if (hasUprightLabel(label)) {
            QPainter painter(this);
            painter.setFont(font());
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setBrush(underMouse() ? QColor(64, 68, 79) : QColor(52, 54, 62));
            painter.setPen(QColor(67, 70, 80));
            painter.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 9, 9);
            const int line = lineHeight(painter.fontMetrics());
            int y = (height() - line * static_cast<int>(label.size())) / 2;
            painter.setPen(palette().buttonText().color());
            for (const auto character : label) {
                painter.drawText(QRect(0, y, width(), line), Qt::AlignCenter | Qt::TextSingleLine,
                                 QString(character));
                y += line;
            }
            return;
        }
        QStylePainter painter(this);
        painter.translate(0, height());
        painter.rotate(-90);
        option.rect = QRect(0, 0, height(), width());
        painter.drawComplexControl(QStyle::CC_ToolButton, option);
    }

private:
    static bool hasUprightLabel(const QString& label)
    {
        return !label.isEmpty() && label.front().script() == QChar::Script_Han;
    }

    static int lineHeight(const QFontMetrics& metrics)
    {
        return metrics.height() + 4;
    }
};

// Compact media clock for the small per-source caption under each slider.
QString formatClock(double seconds)
{
    const qint64 totalMs = qMax<qint64>(0, qRound64(seconds * 1000.0));
    const qint64 hours = totalMs / 3600000;
    const qint64 minutes = (totalMs / 60000) % 60;
    const qint64 secs = (totalMs / 1000) % 60;
    const qint64 millis = totalMs % 1000;
    return hours > 0
        ? QStringLiteral("%1:%2:%3.%4")
              .arg(hours)
              .arg(minutes, 2, 10, QLatin1Char('0'))
              .arg(secs, 2, 10, QLatin1Char('0'))
              .arg(millis, 3, 10, QLatin1Char('0'))
        : QStringLiteral("%1:%2.%3")
              .arg(minutes, 2, 10, QLatin1Char('0'))
              .arg(secs, 2, 10, QLatin1Char('0'))
              .arg(millis, 3, 10, QLatin1Char('0'));
}

} // namespace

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
    setStyleSheet(QString::fromUtf8(workspaceStyle));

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
    // A single shared present can consume the latest eligible frames from all
    // tiles. Poll inside the 60 Hz period even when a DXGI present is retried.
    if (unifiedGridMode_) uiTimer_->setTimerType(Qt::PreciseTimer);
    uiTimer_->setInterval(unifiedGridMode_ ? 4 : 8);
    connect(uiTimer_, &QTimer::timeout, this, &MainWindow::updateTimeline);
    uiTimer_->start();
    if (profile::enabled) {
        if (qgetenv("VCS_PROFILE_HUD") == "0") infoToggle_->setChecked(false);
        const int count = qEnvironmentVariableIntValue("VCS_PROFILE_TILES");
        if (count > 0 && count <= MaxSources) setComparisonCount(count);
        if (qgetenv("VCS_PROFILE_FULLSCREEN") == "1")
            QTimer::singleShot(0, this, &MainWindow::toggleFullscreen);
    }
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
    if (probeWatcher_ && probeWatcher_->isRunning()) probeWatcher_->waitForFinished();
    if (sceneStopWatcher_) sceneStopWatcher_->waitForFinished();
    for (auto& decoder : decoders_) {
        decoder.stop();
    }
    hdrTraceWrite_.waitForFinished();
    flushHdrDecisions();
    hdrTraceWrite_.waitForFinished();
}

void MainWindow::buildUi()
{
    auto* central = new QWidget(this);
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(QMargins(WindowedPlaybackMargin, WindowedPlaybackMargin,
                                      WindowedPlaybackMargin, WindowedPlaybackMargin));
    root->setSpacing(4);

    // Compact view toolbar: collapse side panels, shrink the bottom bar or go
    // fullscreen without touching the compare state.
    topBar_ = new QWidget(central);
    topBar_->setObjectName(QStringLiteral("topBar"));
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
    mediaToggle_ = makeToggle(uiText("Media"), true);
    inspectorToggle_ = makeToggle(uiText("Inspector"), inspectorEnabled_);
    timelineToggle_ = makeToggle(uiText("Timeline"), true);
    // Fit is the default. The grid itself keeps a source-aspect content
    // rectangle centered in the view, so same-aspect tiles meet without gaps;
    // only the outer margin shows the letterbox.
    auto* fillToggle = new QToolButton(topBar_);
    fillToggle->setText(uiText("Crop to fill"));
    fillToggle->setCheckable(true);
    fillToggle->setToolTip(uiText("Off: fit the entire frame. On: keep aspect ratio and crop the edges to fill each tile."));
    topLayout->addWidget(fillToggle);
    connect(fillToggle, &QToolButton::toggled, this, [this](bool on) {
        gridFillMode_ = on;
        if (videoGrid_) {
            videoGrid_->setFillMode(on);
        }
        if (unifiedGrid_) unifiedGrid_->setFillMode(on);
    });
    infoToggle_ = new QToolButton(topBar_);
    infoToggle_->setText(uiText("Info"));
    infoToggle_->setCheckable(true);
    infoToggle_->setChecked(true);
    infoToggle_->setToolTip(uiText("Show or hide the in-picture status text"));
    topLayout->addWidget(infoToggle_);
    connect(infoToggle_, &QToolButton::toggled, this, [this](bool on) {
        if (videoGrid_) {
            videoGrid_->setOverlayEnabled(on);
        }
        if (unifiedGrid_) unifiedGrid_->setOverlayEnabled(on);
    });
    exportButton_ = new QToolButton(topBar_);
    exportButton_->setText(uiText("Export…"));
    exportButton_->setToolTip(uiText("Export the current grid view with all visible sources, or the selected comparison, as an MP4 video"));
    topLayout->addWidget(exportButton_);
    connect(exportButton_, &QToolButton::clicked, this, &MainWindow::chooseAndStartExport);
    screenshotButton_ = new QToolButton(topBar_);
    screenshotButton_->setText(uiText("Screenshot (F12)"));
    screenshotButton_->setToolTip(uiText("Save the current video area as a PNG (F12)"));
    topLayout->addWidget(screenshotButton_);
    connect(screenshotButton_, &QToolButton::clicked, this, &MainWindow::captureScreenshot);
    topLayout->addStretch(1);
    fullscreenToggle_ = new QToolButton(topBar_);
    fullscreenToggle_->setText(uiText("Fullscreen (F11)"));
    fullscreenToggle_->setToolTip(uiText("Toggle fullscreen playback (Esc to exit)"));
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
    mediaPanel_->setMaximumWidth(360);

    auto* centerSplitter = new QSplitter(Qt::Horizontal, mainSplitter);
    videoGrid_ = new VideoGrid(d3d11Context_, centerSplitter);
    readoutLabel_ = new QLabel(this);
    readoutLabel_->setStyleSheet("color: #9aa5b5; padding-right: 8px;");
    readoutLabel_->setText(uiText("Zoom a tile to see source → box % · zoom"));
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

    auto* playbackArea = new QWidget(centerSplitter);
    auto* playbackLayout = new QVBoxLayout(playbackArea);
    playbackLayout->setContentsMargins(0, 0, 0, 0);
    playbackLayout->setSpacing(0);
    sourceTopBar_ = new QWidget(playbackArea);
    auto* topTransport = new QGridLayout(sourceTopBar_);
    topTransport->setContentsMargins(0, 0, 0, 0);
    topTransport->setSpacing(0);
    sourceTopBar_->hide();
    playbackLayout->addWidget(sourceTopBar_);
    playbackLayout->addWidget(videoGrid_, 1);
    centerSplitter->addWidget(playbackArea);
    unifiedGrid_ = new UnifiedGridView(d3d11Context_, playbackArea);
    unifiedGrid_->setVisible(false);
    unifiedGrid_->setDropHandler([this](int slot, const QStringList& files) {
        if (slot >= 0 && files.size() == 1) {
            loadFileIntoTile(slot, files.front());
        } else {
            openMediaFiles(files);
        }
    });
    playbackLayout->addWidget(unifiedGrid_, 1);

    fullscreenTransport_ = new QWidget(playbackArea);
    fullscreenTransport_->setAttribute(Qt::WA_NativeWindow);
    fullscreenTransport_->setAttribute(Qt::WA_StyledBackground);
    fullscreenTransport_->setObjectName(QStringLiteral("fullscreenTransport"));
    fullscreenTransport_->setStyleSheet(
        "#fullscreenTransport { background: #292d36; border-radius: 10px; }");
    auto* fullscreenControls = new QHBoxLayout(fullscreenTransport_);
    fullscreenControls->setContentsMargins(6, 5, 6, 5);
    fullscreenControls->setSpacing(4);
    auto fullscreenButton = [this, fullscreenControls](QStyle::StandardPixmap icon) {
        auto* button = new QToolButton(fullscreenTransport_);
        button->setIcon(style()->standardIcon(icon));
        button->setFocusPolicy(Qt::NoFocus);
        fullscreenControls->addWidget(button);
        return button;
    };
    fullscreenBack_ = fullscreenButton(QStyle::SP_MediaSkipBackward);
    fullscreenPlay_ = fullscreenButton(QStyle::SP_MediaPlay);
    fullscreenNext_ = fullscreenButton(QStyle::SP_MediaSkipForward);
    fullscreenFrameNumber_ = new QLabel(QStringLiteral("—"), fullscreenTransport_);
    fullscreenFrameNumber_->setAlignment(Qt::AlignCenter);
    fullscreenFrameNumber_->setMinimumWidth(60);
    fullscreenFrameNumber_->setAccessibleName(uiText("Current source frame"));
    fullscreenControls->addWidget(fullscreenFrameNumber_);
    connectStepButton(fullscreenBack_, [this](bool repeat) {
        stepSourceFrame(fullscreenTransportSlot_, -1, repeat);
    });
    connectStepButton(fullscreenNext_, [this](bool repeat) {
        stepSourceFrame(fullscreenTransportSlot_, 1, repeat);
    });
    connect(fullscreenPlay_, &QToolButton::clicked, this, [this] {
        toggleSourcePlayback(fullscreenTransportSlot_);
    });
    fullscreenTransport_->hide();
    fullscreenLinkViews_ = new QCheckBox(uiText("Link zoom/pan"), playbackArea);
    fullscreenLinkViews_->setAttribute(Qt::WA_NativeWindow);
    fullscreenLinkViews_->setStyleSheet("QCheckBox { background: #202630; color: #d8dee5; padding: 6px 8px; }");
    fullscreenLinkViews_->setToolTip(uiText("Clear the checkbox to zoom or pan each video independently."));
    fullscreenLinkViews_->setChecked(mediaPanel_->linkViews());
    fullscreenLinkViews_->hide();
    fullscreenTransportTimer_ = new QTimer(this);
    fullscreenTransportTimer_->setInterval(30);
    connect(fullscreenTransportTimer_, &QTimer::timeout, this, [this] { updateFullscreenTransport(); });
    centerSplitter->addWidget(inspectorScroll);
    inspectorRail_ = new QWidget(centerSplitter);
    inspectorRail_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    auto* railLayout = new QVBoxLayout(inspectorRail_);
    railLayout->setContentsMargins(0, 0, 0, 0);
    auto* inspectorTab = new InspectorRail(inspectorRail_);
    inspectorTab->setText(uiText("INSPECTOR"));
    inspectorTab->setAccessibleName(uiText("Toggle Inspector sidebar"));
    inspectorTab->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    railLayout->addWidget(inspectorTab);
    railLayout->addStretch();
    centerSplitter->addWidget(inspectorRail_);
    centerSplitter->setCollapsible(2, false);
    connect(inspectorTab, &QToolButton::clicked, inspectorToggle_, &QToolButton::toggle);
    centerSplitter->setStretchFactor(0, 1);
    centerSplitter->setSizes({1050, 340, 28});

    mainSplitter->addWidget(mediaPanel_);
    mainSplitter->addWidget(centerSplitter);
    mainSplitter->setStretchFactor(0, 0);
    mainSplitter->setStretchFactor(1, 1);
    mainSplitter->setSizes({240, 1400});

    timeline_ = new TimelineWidget(central);
    timeline_->setMinimumHeight(78);

    // P2.7: one draggable offset bar per active source. Dragging re-seeks that
    // source to master time + offset without disturbing the other tiles.
    sourceOffsetBar_ = new QWidget(playbackArea);
    auto* offsetGrid = new QGridLayout(sourceOffsetBar_);
    offsetGrid->setContentsMargins(0, 0, 0, 0);
    offsetGrid->setHorizontalSpacing(0);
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
        auto* back = button(QStringLiteral("◀|"), uiText("Previous frame"));
        auto* play = button(QStringLiteral("▶"), QStringLiteral("Independent playback"));
        auto* next = button(QStringLiteral("|▶"), uiText("Next frame"));
        auto* sync = button(uiText("Sync"), uiText("Rejoin master"));
        auto* position = new QSlider(Qt::Horizontal, cell);
        position->setAccessibleName(uiText("Source %1 position").arg(QChar('A' + slot)));
        position->setRange(0, 100000);
        position->setTracking(false);
        transport->addWidget(position, 1);
        sourcePositionSliders_[slot] = position;
        sourcePlayButtons_[slot] = play;
        sourceSyncButtons_[slot] = sync;
        auto* info = new QLabel(cell);
        info->setStyleSheet("color: #8a94a4; font-size: 9px;");
        info->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        info->setTextInteractionFlags(Qt::NoTextInteraction);
        sourceInfoLabels_[slot] = info;
        info->setContentsMargins(0, 0, 6, 0);
        connect(position, &QSlider::valueChanged, this, [this, slot](int value) {
            seekLocalSource(slot, slotMedia_[slot].durationSeconds * value / 100000.0);
        });
        connect(play, &QToolButton::clicked, this, [this, slot] { toggleSourcePlayback(slot); });
        connect(sync, &QToolButton::clicked, this, [this, slot] {
            if (!sourceLocal_[slot] || !decoderStarted_[slot]) return;
            sourceLocal_[slot] = false;
            deferredLocalStep_[slot] = 0;
            sourceClocks_[slot].pause();
            // The per-source offset slider was removed; rejoin at the master
            // timeline with no shift.
            setSourceOffset(slot, 0);
            decoders_[slot].setPlaying(masterClock_.isPlaying());
        });
        for (const auto& [control, delta] : {std::pair{back, -1}, std::pair{next, 1}}) {
            connectStepButton(control, [this, slot, delta](bool repeat) {
                stepSourceFrame(slot, delta, repeat);
            });
        }
        column->addLayout(transport);
        // Duration and total frame count sit directly under the slider.
        column->addWidget(sourceInfoLabels_[slot]);
        offsetGrid->addWidget(cell, slot / 4, slot % 4);
        cell->setVisible(false);
        sourceOffsetCells_[slot] = cell;
    }
    sourceOffsetBar_->setVisible(false);

    root->addWidget(topBar_);
    root->addWidget(mainSplitter, 1);
    root->addWidget(timeline_);
    playbackLayout->addWidget(sourceOffsetBar_);
    setCentralWidget(central);
    updatePanelVisibility();

    // An explicit override can select either renderer before the first source.
    updateGridRenderer();

    connect(mediaPanel_->sceneBrowser(), &SceneBrowser::sceneRequested,
            this, &MainWindow::openComparisonScene);
    connect(mediaPanel_, &MediaPanel::filesSelected,
            this, &MainWindow::addMediaFiles);
    connect(mediaPanel_, &MediaPanel::comparisonCountChanged,
            this, &MainWindow::setComparisonCount);
    connect(mediaPanel_, &MediaPanel::sourceDisplayNameChanged,
            videoGrid_, &VideoGrid::setTileDisplayName);
    connect(videoGrid_, &VideoGrid::fileDropped,
            this, &MainWindow::loadFileIntoTile);
    connect(videoGrid_, &VideoGrid::tileClicked, this, &MainWindow::selectCompareTile);
    unifiedGrid_->setClickHandler([this](int slot) { selectCompareTile(slot); });
    videoGrid_->setPointerHoverCallback([this](int slot, const QPointF& position, bool inside) {
        setPixelProbeHover(false, slot, position, inside);
    });
    unifiedGrid_->setPointerHoverCallback([this](int slot, const QPointF& position) {
        setPixelProbeHover(true, slot, position, slot >= 0);
    });
    pixelProbeLabel_ = new QLabel(this, Qt::ToolTip | Qt::FramelessWindowHint
                                        | Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput
                                        | Qt::WindowDoesNotAcceptFocus);
    pixelProbeLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
    pixelProbeLabel_->setAttribute(Qt::WA_ShowWithoutActivating);
    pixelProbeLabel_->setTextFormat(Qt::PlainText);
    pixelProbeLabel_->setStyleSheet(QStringLiteral(
        "QLabel { background: rgba(18, 22, 29, 238); color: #f2f5f8; "
        "border: 1px solid #556273; border-radius: 8px; padding: 9px 11px; "
        "font-family: 'Segoe UI', 'Microsoft YaHei UI'; font-size: 12px; }"));
    pixelProbeLabel_->hide();
    const auto setLinkedViews = [this](bool linked) {
        videoGrid_->setLinkedViews(linked);
        unifiedGrid_->setLinkedViews(linked);
        mediaPanel_->setLinkViews(linked);
        inspector_->setLinkViews(linked);
        const QSignalBlocker blocker(fullscreenLinkViews_);
        fullscreenLinkViews_->setChecked(linked);
    };
    connect(mediaPanel_, &MediaPanel::linkViewsToggled, this, setLinkedViews);
    connect(fullscreenLinkViews_, &QCheckBox::toggled, this, setLinkedViews);

    connect(timeline_, &TimelineWidget::playToggled, this, [this](bool playing) {
        if (playing) {
            resumePlayback();
        } else {
            pausePlayback();
        }
    });

    connect(timeline_, &TimelineWidget::seekRequested, this, [this](double seconds) {
        if (sceneSwitchBusy()) return;
        deferredGlobalStep_ = 0;
        stepAnchorPending_ = false;
        const bool resume = masterClock_.isPlaying() || playWhenReady_;
        masterClock_.pause();
        masterClock_.seek(seconds);
        masterSeekPending_ = false;
        const qint64 masterPtsUs = static_cast<qint64>(seconds * 1000000.0);
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (!slotLoaded_[i] || !decoderStarted_[i] || sourceLocal_[i]) continue;
            decoders_[i].setPlaying(false);
            decoders_[i].seek(sourceStartPtsUs_[i] + masterPtsUs + sourceOffsetUs_[i]);
            forceNextFrame_[i] = true;
            sourceStartPending_[i] = false;
            masterSeekPending_ = true;
        }
        playWhenReady_ = resume;
        timeline_->setCurrentTime(masterClock_.currentTime());
    });

    connect(timeline_, &TimelineWidget::stepFramesRequested,
            this, &MainWindow::stepFrames);

    connect(inspector_, &InspectorPanel::startFramesApplyRequested,
            this, &MainWindow::applyStartFrames);
    connect(inspector_, &InspectorPanel::compareSettingsChanged, this,
            [this](int mode, int reference, int target, double wipe, double opacity) {
        if (reference != referenceSlot_ || target != targetSlot_) {
            clickedCompareSlots_ = {-1, -1};
            updateCompareSelection();
        }
        onCompareSettingsChanged(mode, reference, target, wipe, opacity);
    });
    connect(inspector_, &InspectorPanel::linkViewsChanged, this, setLinkedViews);
    connect(inspector_, &InspectorPanel::resetViewsRequested,
            videoGrid_, &VideoGrid::resetAllViews);
    connect(inspector_, &InspectorPanel::fullResolutionRoiChanged, this, [this](bool enabled) {
        fullResolutionRoi_ = enabled;
        if (unifiedGrid_) unifiedGrid_->setFullResolutionRoi(enabled);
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

void MainWindow::dispatchGlobalStep()
{
    if (!deferredGlobalStep_) return;
    // The timeline shows a seek target immediately, but its decoded frame is
    // asynchronous. Do not use the pre-seek frame as the step anchor.
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (slotLoaded_[i] && decoderStarted_[i] && !sourceLocal_[i]
            && (forceNextFrame_[i] || sourceStartPending_[i])) return;
    }
    const int delta = deferredGlobalStep_;
    deferredGlobalStep_ = 0;
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i] || !decoderStarted_[i] || sourceLocal_[i]
            || !currentFrames_[i]) continue;
        decoders_[i].step(delta, currentFrames_[i]->timelinePtsUs);
        forceNextFrame_[i] = true;
        if (i == referenceSlot_) stepAnchorPending_ = true;
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (fullscreenMode_ && event->type() == QEvent::MouseButtonPress
        && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
        const auto* widget = qobject_cast<QWidget*>(watched);
        if (widget && isAncestorOf(widget) && widget != fullscreenTransport_ && widget != fullscreenLinkViews_
            && !fullscreenTransport_->isAncestorOf(widget)) {
            updateFullscreenTransport(true);
        }
    }

    if (event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_F11) {
            if (!keyEvent->isAutoRepeat()) toggleFullscreen();
            return true;
        }
        if (keyEvent->key() == Qt::Key_F12 && isActiveWindow()
            && keyEvent->modifiers() == Qt::NoModifier) {
            if (!keyEvent->isAutoRepeat()) captureScreenshot();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Escape && fullscreenMode_) {
            toggleFullscreen();
            return true;
        }
        // Space is the universal play/pause key in video players. Skip it while
        // a text field or spin box has focus so they keep their own Space.
        // Scene mode changes only unmodified Left/Right; Ctrl+Left/Right
        // retains the existing displayed-frame stepping behavior.
        if (keyEvent->key() == Qt::Key_Left || keyEvent->key() == Qt::Key_Right) {
            QWidget* focus = QApplication::focusWidget();
            const bool editingText = qobject_cast<QLineEdit*>(focus)
                || qobject_cast<QAbstractSpinBox*>(focus);
            if (!editingText && isActiveWindow()) {
                const int delta = keyEvent->key() == Qt::Key_Left ? -1 : 1;
                const bool repeat = keyEvent->isAutoRepeat();
                auto* browser = mediaPanel_->sceneBrowser();
                if (sceneSwitchBusy()) return true;
                if (browser->active()) {
                    if (keyEvent->modifiers() == Qt::NoModifier) {
                        if (qobject_cast<QComboBox*>(focus)) return false;
                        if (!repeat) browser->navigate(delta);
                        return true;
                    }
                    if (keyEvent->modifiers() != Qt::ControlModifier) return false;
                }
                const int focusedSlot = fullscreenStepSlot_ >= 0 ? fullscreenStepSlot_ : appliedSoloTile_;
                if (fullscreenMode_ && slotHasMedia(focusedSlot) && focusedSlot < activeSlotCount_) {
                    stepSourceFrame(focusedSlot, delta, repeat);
                } else {
                    bool busy = false;
                    if (repeat) {
                        for (int slot = 0; slot < activeSlotCount_; ++slot) {
                            busy |= slotLoaded_[slot] && decoderStarted_[slot] && !sourceLocal_[slot]
                                && (forceNextFrame_[slot] || sourceStartPending_[slot]);
                        }
                    }
                    if (!busy) stepFrames(delta);
                }
                return true;
            }
        }
        if (keyEvent->key() == Qt::Key_Space && !keyEvent->isAutoRepeat()) {
            QWidget* focus = QApplication::focusWidget();
            const bool editingText = qobject_cast<QLineEdit*>(focus)
                || qobject_cast<QAbstractSpinBox*>(focus);
            if (!editingText && isActiveWindow()) {
                togglePlayback();
                return true;
            }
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
        fullscreenTransportSlot_ = -1;
        fullscreenTransportReveal_.invalidate();
        if (fullscreenTransport_) fullscreenTransport_->hide();
        if (fullscreenLinkViews_) fullscreenLinkViews_->hide();
    }

    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::updateSourceOffsetBar()
{
    if (!sourceOffsetBar_) {
        return;
    }
    if (transportLayoutCount_ != activeSlotCount_) {
        transportLayoutCount_ = activeSlotCount_;
        auto* top = static_cast<QGridLayout*>(sourceTopBar_->layout());
        auto* bottom = static_cast<QGridLayout*>(sourceOffsetBar_->layout());
        const int columns = activeSlotCount_ == 4 ? 2 : qMin(activeSlotCount_, 4);
        for (int col = 0; col < 4; ++col) {
            top->setColumnStretch(col, col < columns ? 1 : 0);
            bottom->setColumnStretch(col, col < columns ? 1 : 0);
        }
        for (int slot = 0; slot < MaxSources; ++slot) {
            auto* cell = sourceOffsetCells_[slot];
            top->removeWidget(cell);
            bottom->removeWidget(cell);
            if (slot >= activeSlotCount_) { cell->hide(); continue; }
            if (activeSlotCount_ == 4 && slot < 2) top->addWidget(cell, 0, slot);
            else if (activeSlotCount_ == 4) bottom->addWidget(cell, 0, slot - 2);
            else bottom->addWidget(cell, slot / columns, slot % columns);
        }
    }
    // Independent transport only makes sense with more than one source. With a
    // single source the master timeline already controls it.
    const bool multipleSources = loadedSourceCount() > 1;
    bool topVisible = false;
    bool bottomVisible = false;
    for (int slot = 0; slot < MaxSources; ++slot) {
        const bool visible = multipleSources && slot < activeSlotCount_ && slotLoaded_[slot];
        sourceOffsetCells_[slot]->setVisible(visible);
        if (visible && activeSlotCount_ == 4 && slot < 2) topVisible = true;
        else if (visible) bottomVisible = true;
    }
    sourceTopBar_->setVisible(topVisible && !fullscreenMode_ && timelineEnabled_);
    sourceOffsetBar_->setVisible(bottomVisible && !fullscreenMode_ && timelineEnabled_);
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

void MainWindow::toggleSourcePlayback(int slot)
{
    if (sceneFirstFramesPending_) return;
    if (!slotHasMedia(slot) || !decoderStarted_[slot] || sourceStartPending_[slot]) return;
    enterLocalSource(slot);
    deferredLocalStep_[slot] = 0;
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
}

void MainWindow::stepSourceFrame(int slot, int delta, bool repeat)
{
    if (sceneFirstFramesPending_) return;
    if (!slotHasMedia(slot) || !decoderStarted_[slot] || sourceStartPending_[slot]
        || !currentFrames_[slot] || (repeat && forceNextFrame_[slot])) return;
    enterLocalSource(slot);
    sourceClocks_[slot].pause();
    decoders_[slot].setPlaying(false);
    deferredLocalStep_[slot] = delta;
    dispatchLocalStep(slot);
}

void MainWindow::dispatchLocalStep(int slot)
{
    const int delta = deferredLocalStep_[slot];
    if (!delta || !sourceLocal_[slot] || forceNextFrame_[slot] || sourceStartPending_[slot]
        || !currentFrames_[slot] || !decoderStarted_[slot]) return;
    deferredLocalStep_[slot] = 0;
    decoders_[slot].step(delta, currentFrames_[slot]->timelinePtsUs);
    forceNextFrame_[slot] = true;
}

void MainWindow::seekLocalSource(int slot, double seconds)
{
    if (sceneFirstFramesPending_) return;
    if (!decoderStarted_[slot] || sourceStartPending_[slot]) return;
    deferredLocalStep_[slot] = 0;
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
    if (inspectorRail_) inspectorRail_->setVisible(!fullscreenMode_);
    if (timeline_) {
        timeline_->setVisible(!fullscreenMode_ && timelineEnabled_);
    }
}

void MainWindow::toggleFullscreen()
{
    fullscreenMode_ = !fullscreenMode_;
    const int margin = fullscreenMode_ ? 0 : WindowedPlaybackMargin;
    centralWidget()->layout()->setContentsMargins(margin, margin, margin, margin);
    videoGrid_->setFullscreen(fullscreenMode_);
    if (fullscreenMode_) {
        showFullScreen();
        fullscreenTransportTimer_->start();
    } else {
        fullscreenTransportTimer_->stop();
        fullscreenTransport_->hide();
        fullscreenLinkViews_->hide();
        fullscreenTransportSlot_ = fullscreenStepSlot_ = -1;
        fullscreenTransportReveal_.invalidate();
        showNormal();
    }
    updatePanelVisibility();
    updateSourceOffsetBar();
    statusBar()->setVisible(!fullscreenMode_);
    updateGridLayout();
    statusBar()->showMessage(
        fullscreenMode_ ? uiText("Fullscreen playback · F12 screenshot · F11 or Esc to exit") : uiText("Windowed mode"),
        2000);
}

void MainWindow::captureScreenshot()
{
    auto* display = screen();
    QImage image;
    if (display) {
        if (fullscreenMode_) {
            image = display->grabWindow(0).toImage();
        } else {
            // Windowed mode: save only the current video grid (all tiles plus
            // their HUD), not the surrounding toolbar, panels or desktop.
            // Grab the screen and crop in physical pixels because Qt widget
            // geometry is device-independent while the screen grab is not.
            QWidget* area = unifiedGridMode_ ? static_cast<QWidget*>(unifiedGrid_)
                                             : static_cast<QWidget*>(videoGrid_);
            const QImage desktop = display->grabWindow(0).toImage();
            image = desktop;
            if (area && area->isVisible() && area->width() > 0 && area->height() > 0
                && !desktop.isNull()) {
                const QPoint origin = display->geometry().topLeft();
                const QPoint topLeft = area->mapToGlobal(QPoint(0, 0)) - origin;
                const qreal dpr = area->devicePixelRatioF() > 0.0 ? area->devicePixelRatioF() : 1.0;
                const QRect crop(qRound(topLeft.x() * dpr), qRound(topLeft.y() * dpr),
                                 qRound(area->width() * dpr), qRound(area->height() * dpr));
                const QRect available = crop.intersected(desktop.rect());
                if (!available.isEmpty()) image = desktop.copy(available);
            }
        }
    }
    if (image.isNull()) {
        QToolTip::showText(mapToGlobal(QPoint(16, 16)), uiText("Screen capture failed."), this);
        return;
    }

    const QString folder = QDir(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation))
        .filePath(QStringLiteral("VideoCompareStudio"));
    const QString filename = QStringLiteral("VideoCompare-%1-%2.png")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")),
             QUuid::createUuid().toString(QUuid::Id128).left(8));
    const QString path = QDir(folder).filePath(filename);
    auto* result = new QFutureWatcher<bool>(this);
    connect(result, &QFutureWatcher<bool>::finished, this, [this, result, path] {
        const QString message = result->result()
            ? uiText("Screenshot saved to %1").arg(QDir::toNativeSeparators(path))
            : uiText("Could not save screenshot to %1").arg(QDir::toNativeSeparators(path));
        result->deleteLater();
        QToolTip::showText(mapToGlobal(QPoint(16, 16)), message, this);
    });
    result->setFuture(QtConcurrent::run([image, folder, path] {
        if (!QDir().mkpath(folder)) return false;
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") && file.commit();
    }));
}

void MainWindow::updateFullscreenTransport(bool revealFromClick)
{
    if (!fullscreenMode_ || !isActiveWindow()) return;
    QWidget* grid = unifiedGridMode_ ? static_cast<QWidget*>(unifiedGrid_) : videoGrid_;
    const QPoint cursor = grid->mapFromGlobal(QCursor::pos());
    const QSize linkSize = fullscreenLinkViews_->sizeHint();
    const QRect corner(QPoint(0, 0), linkSize + QSize(24, 24));
    if (corner.contains(cursor) && (fullscreenLinkViews_->isVisible() || !QApplication::mouseButtons())) {
        fullscreenLinkViews_->setGeometry(QRect(grid->mapTo(fullscreenLinkViews_->parentWidget(), QPoint(8, 8)), linkSize));
        if (!fullscreenLinkViews_->isVisible()) {
            fullscreenLinkViews_->show();
            fullscreenLinkViews_->raise();
        }
    } else if (!fullscreenLinkViews_->isDown()) {
        fullscreenLinkViews_->hide();
    }
    if (fullscreenTransport_->isVisible()
        && (fullscreenBack_->isDown() || fullscreenPlay_->isDown() || fullscreenNext_->isDown())) return;

    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        if (!slotLoaded_[slot] || !decoderStarted_[slot]) continue;
        const QRect cell = unifiedGridMode_ ? unifiedGrid_->tileRect(slot) : videoGrid_->tileRect(slot);
        if (!cell.contains(cursor)) continue;
        const bool bottomRow = cell.center().y() > grid->rect().center().y();
        const int edgeDistance = bottomRow ? cell.bottom() - cursor.y() : cursor.y() - cell.top();
        const QSize size = fullscreenTransport_->sizeHint();
        const bool inEdgeStrip = edgeDistance <= size.height() + 20;
        if (revealFromClick) fullscreenTransportReveal_.start();
        const bool recentlyClicked = fullscreenTransportSlot_ == slot
            && fullscreenTransportReveal_.isValid() && fullscreenTransportReveal_.elapsed() < 1500;
        if (!inEdgeStrip && !revealFromClick && !recentlyClicked) break;

        const bool playing = sourceLocal_[slot] ? sourceClocks_[slot].isPlaying() : masterClock_.isPlaying();
        const auto frame = slotFrameNumber(slot);
        fullscreenFrameNumber_->setText(frame > 0 ? QString::number(frame) : QStringLiteral("—"));
        const auto playName = QStringLiteral("%1 source %2").arg(
            playing ? uiText("Pause") : uiText("Play"), QString(QChar('A' + slot)));
        if (fullscreenPlay_->accessibleName() != playName) {
            fullscreenPlay_->setAccessibleName(playName);
            fullscreenPlay_->setIcon(style()->standardIcon(playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay));
        }
        if (fullscreenTransportSlot_ != slot) {
            fullscreenBack_->setAccessibleName(uiText("Previous frame %1").arg(QChar('A' + slot)));
            fullscreenNext_->setAccessibleName(uiText("Next frame %1").arg(QChar('A' + slot)));
        }
        fullscreenTransportSlot_ = fullscreenStepSlot_ = slot;
        const int y = bottomRow ? cell.bottom() - size.height() - 8 : cell.top() + 9;
        const QPoint position = grid->mapTo(fullscreenTransport_->parentWidget(),
                                            QPoint(cell.center().x() - size.width() / 2, y));
        if (fullscreenTransport_->geometry() != QRect(position, size)) {
            fullscreenTransport_->setGeometry(QRect(position, size));
            fullscreenTransport_->raise();
        }
        if (!fullscreenTransport_->isVisible()) {
            fullscreenTransport_->show();
            fullscreenTransport_->raise();
        }
        return;
    }
    fullscreenTransportSlot_ = -1;
    fullscreenTransportReveal_.invalidate();
    fullscreenTransport_->hide();
}

void MainWindow::setCompareMode(int mode)
{
    onCompareSettingsChanged(qBound(0, mode, 5), referenceSlot_, targetSlot_,
                             wipePosition_, overlayOpacity_);
}

void MainWindow::setHdrOutputMode(int mode)
{
    hdrSwapChainRejected_ = false;
    hdrOutputMode_ = qBound(0, mode, 3);
    updateGridRenderer();
}

bool MainWindow::windowDisplayHdrEnabled(quintptr* monitorId, QString* displayInfo) const
{
    bool enabled = false;
    if (d3d11Context_) {
        const auto monitor = MonitorFromWindow(reinterpret_cast<HWND>(winId()), MONITOR_DEFAULTTONEAREST);
        if (monitorId) *monitorId = reinterpret_cast<quintptr>(monitor);
        if (monitor) {
            const auto info = d3d11Context_->displayHdrInfo(&enabled, monitor);
            if (displayInfo) *displayInfo = info;
        }
    }
    return enabled;
}

int MainWindow::hdrOutputRequest() const
{
    bool hasHdr = false;
    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        hasHdr |= slotLoaded_[slot] && slotMedia_[slot].isHdr;
    }
    static const bool fixedSdr = qEnvironmentVariableIntValue("VCS_HDR_FIXED_SDR") == 1;
    return requestedHdrOutput(hdrOutputMode_, hasHdr, fixedSdr);
}

void MainWindow::applyHdrOutputMode()
{
    const int previous = effectiveHdrOutputMode_;
    effectiveHdrOutputMode_ = effectiveHdrOutput(hdrOutputRequest(), hdrMonitorEnabled_,
                                                unifiedGridMode_, hdrSwapChainRejected_);
    updatePreviewRequirements();
    if (effectiveHdrOutputMode_ >= 2 && effectiveHdrOutputMode_ != previous) {
        statusBar()->showMessage(
            QStringLiteral("%1 output requested · refreshing tiles…")
                .arg(effectiveHdrOutputMode_ == 3
                         ? QStringLiteral("HDR10")
                         : QStringLiteral("scRGB")),
            4000);
    }
}

void MainWindow::setStartupCompareTiles(int first, int second)
{
    startupCompareTiles_ = std::array{first, second};
}

void MainWindow::selectCompareTile(int slot)
{
    if (slot >= activeSlotCount_ || !slotHasMedia(slot)) return;
    auto& [first, second] = clickedCompareSlots_;
    if (slot == second || (slot == first && second < 0)) return;
    if (first < 0) {
        first = slot;
        updateCompareSelection();
        updateABSwapState();
        return;
    }
    if (second >= 0) first = second;
    second = slot;
    updateCompareSelection();
    inspector_->setCompareSlots(first, second);
    onCompareSettingsChanged(compareMode_, first, second, wipePosition_, overlayOpacity_);
}

void MainWindow::updateCompareSelection()
{
    auto& [first, second] = clickedCompareSlots_;
    if (second >= activeSlotCount_ || !slotHasMedia(second)) second = -1;
    if (first >= activeSlotCount_ || !slotHasMedia(first)) {
        first = second;
        second = -1;
    }
    videoGrid_->setCompareSelection(first, second);
    unifiedGrid_->setCompareSelection(first, second);
}

void MainWindow::updateABSwapState()
{
    const bool waitingForSecond = clickedCompareSlots_[0] >= 0 && clickedCompareSlots_[1] < 0;
    const bool active = !sceneFirstFramesPending_ && abFlickerEnabled_
        && ((shiftHeld_ && !waitingForSecond) || abPreviewPersistent_)
        && slotHasMedia(referenceSlot_) && slotHasMedia(targetSlot_)
        && referenceSlot_ != targetSlot_;
    const bool wasActive = unifiedGridMode_ ? abSwapUnified_ : videoGrid_->abSwapActive();
    videoGrid_->setABSwapActive(active);
    const bool isActive = active;
    unifiedGrid_->setABPreview(unifiedGridMode_ && active ? referenceSlot_ : -1,
                               unifiedGridMode_ && active ? targetSlot_ : -1);
    if (unifiedGridMode_) {
        abSwapUnified_ = active;
        if (currentFrames_[referenceSlot_]) {
            updateUnifiedTile(referenceSlot_, currentFrames_[referenceSlot_]);
        }
        if (wasActive != isActive) {
            statusBar()->showMessage(
                isActive
                    ? uiText("A/B Flicker: showing Candidate in Reference tile · release Shift to restore")
                    : uiText("A/B Flicker: Reference restored"),
                1200);
        }
        return;
    }
    if (wasActive != isActive) {
        statusBar()->showMessage(
            isActive
                ? uiText("A/B Flicker: showing Candidate in Reference tile · release Shift to restore")
                : uiText("A/B Flicker: Reference restored"),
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

void MainWindow::stepFrames(int delta)
{
    if (sceneFirstFramesPending_) return;
    if (delta == 0 || loadedSourceCount() == 0) return;
    masterClock_.pause();
    playbackWarmup_.invalidate();
    playWhenReady_ = false;
    timeline_->setPlaying(false);
    deferredGlobalStep_ = delta;
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (slotLoaded_[i] && !sourceLocal_[i]) decoders_[i].setPlaying(false);
    }
    dispatchGlobalStep();
}

void MainWindow::togglePlayback()
{
    if (sceneFirstFramesPending_) return;
    if (loadedSourceCount() == 0) {
        return;
    }
    bool playing = masterClock_.isPlaying() || playWhenReady_;
    for (int i = 0; i < activeSlotCount_ && !playing; ++i) {
        if (sourceLocal_[i] && sourceClocks_[i].isPlaying()) playing = true;
    }
    if (qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") == 1) {
        qInfo("VCS_TOGGLE %s", playing ? "pause" : "play");
    }
    if (playing) {
        pausePlayback();
        statusBar()->showMessage(uiText("Paused · Space to play"), 1500);
        return;
    }
    resumePlayback();
    statusBar()->showMessage(uiText("Playing · Space to pause"), 1500);
}

void MainWindow::pausePlayback()
{
    playbackWarmup_.invalidate();
    playWhenReady_ = false;
    masterClock_.pause();
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i]) continue;
        // Independent sources own their clock, so pause it explicitly; a
        // master-clock pause alone would leave them running.
        sourceClocks_[i].pause();
        decoders_[i].setPlaying(false);
    }
    timeline_->setPlaying(false);
}

void MainWindow::resumePlayback()
{
    if (sceneFirstFramesPending_) return;
    clearPixelProbeHold();
    deferredGlobalStep_ = 0;
    if (anyStartSeekPending()) {
        playWhenReady_ = true;
        timeline_->setPlaying(false);
        statusBar()->showMessage(uiText("Waiting for all source start frames to be ready…"), 3000);
        return;
    }
    beginPlaybackWhenReady();
    // A source that was stepped independently is not driven by the master
    // clock; resume its own clock so Play continues from the shown frame.
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i] || !sourceLocal_[i]) continue;
        if (decoders_[i].isTerminal() && !decoders_[i].hasQueuedFrames()) {
            seekLocalSource(i, 0.0);
        } else if (!sourceClocks_[i].isPlaying() && currentFrames_[i]) {
            // Frame stepping moves the picture but not the clock; continue from
            // the frame the user is actually looking at.
            sourceClocks_[i].seek(currentFrames_[i]->timelinePtsUs / 1000000.0);
        }
        sourceClocks_[i].play();
        decoders_[i].setPlaying(true);
    }
}

void MainWindow::addMediaFiles(const QStringList& paths)
{
    if (sceneSwitchBusy()) return;
    if (paths.isEmpty()) {
        return;
    }
    if (!pendingProbeSlots_.isEmpty()) {
        statusBar()->showMessage(uiText("A media-probe task is already running. Wait for it to finish."), 3500);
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

    mediaPanel_->sceneBrowser()->deactivate();
    pendingProbeSlots_ = targetSlots;
    statusBar()->showMessage(uiText("Reading metadata for %1 file(s) in background…").arg(accepted.size()));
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

void MainWindow::openComparisonScene(const QStringList& paths, const QString& name)
{
    auto* browser = mediaPanel_->sceneBrowser();
    if (paths.isEmpty() || paths.size() > MaxSources || sceneSwitchBusy()
        || !pendingProbeSlots_.isEmpty() || !queuedSlotLoads_.isEmpty() || exportRunning_) {
        browser->finishRequest(false, uiText("Cannot switch scenes while another load/export is in progress."));
        return;
    }
    sceneProbePending_ = true;
    sceneSwitchWait_.start();
    pendingSceneName_ = name;
    pendingSceneWarning_.clear();
    pendingScenePaths_ = paths;
    mediaPanel_->setSceneSwitchBusy(true);
    statusBar()->showMessage(uiText("Checking all files for scene %1…").arg(name));
    // The old scene remains intact while the worker probes every candidate.
    // A failed probe must never partially replace the current comparison.
    probeWatcher_->setFuture(QtConcurrent::run([this, paths]() {
        QVector<MediaProbeResult> results;
        results.reserve(paths.size());
        for (const QString& path : paths) results.append(sceneMediaProbe_.probe(path));
        return results;
    }));
}

void MainWindow::setSceneTransportEnabled(bool enabled)
{
    timeline_->setEnabled(enabled);
    inspector_->setEnabled(enabled);
    sourceTopBar_->setEnabled(enabled);
    sourceOffsetBar_->setEnabled(enabled);
    fullscreenTransport_->setEnabled(enabled);
}

void MainWindow::commitComparisonScene(const QVector<MediaProbeResult>& results)
{
    QStringList errors;
    if (results.size() != pendingScenePaths_.size()) errors << uiText("Incomplete probe results.");
    for (int i = 0; i < results.size(); ++i) {
        if (!results[i].ok) errors << tr("%1: %2").arg(pendingScenePaths_.value(i), results[i].error);
    }
    if (!errors.isEmpty()) {
        const QString message = uiText("Scene not switched: %1").arg(errors.join("; "));
        mediaPanel_->sceneBrowser()->finishRequest(false, message);
        mediaPanel_->setSceneSwitchBusy(false);
        pendingScenePaths_.clear();
        pendingSceneName_.clear();
        statusBar()->showMessage(message, 8000);
        return;
    }
    // Technical comparison may intentionally use different rasters/rates. Warn,
    // rather than silently resize/re-time the sources or reject a valid scene.
    QStringList mismatches;
    const auto& reference = results.front().metadata;
    for (int i = 1; i < results.size(); ++i) {
        const auto& media = results[i].metadata;
        if (media.width != reference.width || media.height != reference.height
            || std::abs(media.frameRate - reference.frameRate) > 0.01
            || media.variableFrameRate != reference.variableFrameRate) {
            mismatches << QString(QChar(static_cast<ushort>('A' + i)));
        }
    }
    if (!mismatches.isEmpty()) pendingSceneWarning_ = uiText("Resolution/FPS differs from slot A: %1. Verify alignment.").arg(mismatches.join(", "));
    sceneResumePlayback_ = masterClock_.isPlaying() || playWhenReady_;
    for (int slot = 0; slot < activeSlotCount_; ++slot)
        sceneResumePlayback_ |= sourceLocal_[slot] && sourceClocks_[slot].isPlaying();
    pausePlayback();
    masterSeekPending_ = false;
    sceneFirstFramesPending_ = true;
    setSceneTransportEnabled(false);
    autoPlayRequested_ = false;
    // Restore the true ROI before dropping the transient Shift A/B view.
    videoGrid_->setABSwapActive(false);
    abSwapUnified_ = false;
    unifiedGrid_->setABPreview(-1, -1);
    videoGrid_->clearComparisonImages();
    unifiedGrid_->clearComparison();
    // Drop old surfaces before stopping decoders to avoid unnecessarily pinning
    // hardware frame pools. No old/new image can coexist in the comparison grid.
    const auto oldDecoders = decoderStarted_;
    for (int slot = 0; slot < MaxSources; ++slot) {
        currentFrames_[slot].reset();
        sceneFirstFrames_[slot].reset();
        videoGrid_->setFrame(slot, {});
        unifiedGrid_->clearTile(slot);
        decoderStarted_[slot] = false;
        slotLoaded_[slot] = false;
        slotMedia_[slot] = {};
        sourceLocal_[slot] = false;
        sourceClocks_[slot] = MasterClock{};
        sourceStartPtsUs_[slot] = 0;
        sourceOffsetUs_[slot] = 0;
        requestedStartFrames_[slot] = 0;
        sourceStartPending_[slot] = false;
        forceNextFrame_[slot] = false;
        deferredLocalStep_[slot] = 0;
        roiRefreshPending_[slot] = false;
        scenePreviewRetried_[slot] = false;
    }
    if (std::none_of(oldDecoders.begin(), oldDecoders.end(), [](bool started) { return started; })) {
        startComparisonScene(results);
        return;
    }
    sceneStopWatcher_ = new QFutureWatcher<void>(this);
    connect(sceneStopWatcher_, &QFutureWatcher<void>::finished, this, [this, results] {
        sceneStopWatcher_->deleteLater();
        sceneStopWatcher_ = nullptr;
        startComparisonScene(results);
    });
    sceneStopWatcher_->setFuture(QtConcurrent::run([this, oldDecoders] {
        for (int slot = 0; slot < MaxSources; ++slot) {
            if (oldDecoders[slot]) decoders_[slot].requestStop();
        }
        for (int slot = 0; slot < MaxSources; ++slot) {
            if (oldDecoders[slot]) decoders_[slot].stop();
        }
    }));
}

void MainWindow::startComparisonScene(const QVector<MediaProbeResult>& results)
{
    masterClock_.seek(0.0);
    deferredGlobalStep_ = 0;
    stepAnchorPending_ = false;
    lastCompareMode_ = -1;
    lastCompareReferenceImageKey_ = -1;
    lastCompareTargetImageKey_ = -1;
    hasLastCompareViews_ = false;
    lastDecoderStatus_.clear();
    activeSlotCount_ = static_cast<int>(results.size());
    referenceSlot_ = qBound(0, referenceSlot_, activeSlotCount_ - 1);
    targetSlot_ = qBound(0, targetSlot_, activeSlotCount_ - 1);
    if (targetSlot_ == referenceSlot_ && activeSlotCount_ > 1)
        targetSlot_ = referenceSlot_ == 0 ? 1 : 0;
    inspector_->setCompareSlots(referenceSlot_, targetSlot_);
    inspector_->resetStartFrameValues();
    mediaPanel_->setComparisonCount(activeSlotCount_);
    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        slotMedia_[slot] = results[slot].metadata;
        slotLoaded_[slot] = true;
    }
    refreshMediaViews();
    videoGrid_->setABComparePair(referenceSlot_, targetSlot_);
    updateGridLayout();
    updateSourceOffsetBar();
    // Configure the same HDR/ROI/analysis policies before starting the new workers.
    updatePreviewRequirements();
    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        const bool inPair = compareMode_ != static_cast<int>(CompareMode::Grid)
            && (slot == referenceSlot_ || slot == targetSlot_);
        const bool zoomed = inPair
            ? activeViewTransform(referenceSlot_).scale > 1.0001 || activeViewTransform(targetSlot_).scale > 1.0001
            : activeViewTransform(slot).scale > 1.0001;
        decoders_[slot].setFullResolutionPreview(fullResolutionRoi_ && zoomed);
        startDecoderForSlot(slot);
    }
    pendingScenePaths_.clear();
    sceneFirstFrameWait_.start();
    sceneWarmupWait_.invalidate();
    statusBar()->showMessage(uiText("Scene %1: waiting for all first frames…").arg(pendingSceneName_));
}

void MainWindow::pollComparisonScene()
{
    bool allResolved = true;
    QStringList failures;
    const bool timeout = sceneFirstFrameWait_.hasExpired(30000);
    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        if (!sceneFirstFrames_[slot] && decoderStarted_[slot]) {
            DecodedFramePtr frame;
            if (decoders_[slot].tryTakeNextFrame(frame)) {
                const bool comparePreview = compareMode_ != static_cast<int>(CompareMode::Grid)
                    && (slot == referenceSlot_ || slot == targetSlot_);
                if (comparePreview && frame->softwarePreview.isNull() && !scenePreviewRetried_[slot]) {
                    scenePreviewRetried_[slot] = true;
                    decoders_[slot].seek(frame->timelinePtsUs);
                } else {
                    sceneFirstFrames_[slot] = frame;
                    // Start filling each bounded queue as soon as its first
                    // frame is staged. The master clock still waits for the group.
                    if (sceneResumePlayback_) decoders_[slot].setPlaying(true);
                }
            }
        }
        if (sceneFirstFrames_[slot]) {
            const bool comparePreview = compareMode_ != static_cast<int>(CompareMode::Grid)
                && (slot == referenceSlot_ || slot == targetSlot_);
            if (comparePreview && sceneFirstFrames_[slot]->softwarePreview.isNull()) {
                failures << uiText("%1: comparison preview unavailable").arg(QString(QChar(static_cast<ushort>('A' + slot))));
            }
            continue;
        }
        if (!decoderStarted_[slot] || (decoders_[slot].isTerminal() && !decoders_[slot].hasQueuedFrames()) || timeout) {
            const QString detail = decoders_[slot].lastError();
            failures << tr("%1: %2").arg(QString(QChar(static_cast<ushort>('A' + slot))),
                detail.isEmpty() ? (timeout ? uiText("first-frame timeout") : uiText("no decoded frame")) : detail);
        } else {
            allResolved = false;
        }
    }
    if (!allResolved) return;
    if (sceneResumePlayback_ && failures.isEmpty() && !timeout) {
        constexpr std::size_t startupFrames = 2;
        constexpr int maxWarmupMs = 200;
        if (!sceneWarmupWait_.isValid()) sceneWarmupWait_.start();
        if (!sceneWarmupWait_.hasExpired(maxWarmupMs)) {
            for (int slot = 0; slot < activeSlotCount_; ++slot) {
                if (!decoders_[slot].isTerminal() && decoders_[slot].queuedFrameCount() < startupFrames) return;
            }
        }
    }
    if (tracePlaybackStages()) {
        QStringList depths;
        for (int slot = 0; slot < activeSlotCount_; ++slot) {
            depths << QString::number(decoders_[slot].queuedFrameCount());
        }
        qInfo("VCS_SCENE_READY %s total=%lld first_frames_and_buffer=%lld queued=%s",
            qPrintable(pendingSceneName_), static_cast<long long>(sceneSwitchWait_.elapsed()),
            static_cast<long long>(sceneFirstFrameWait_.elapsed()), qPrintable(depths.join(',')));
    }
    if (!failures.isEmpty()) {
        for (int slot = 0; slot < activeSlotCount_; ++slot) {
            decoders_[slot].setPlaying(false);
        }
    }
    // All resolved: publish the same scene in one UI tick. A failed tile stays
    // empty rather than retaining any frame from the old scene.
    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        currentFrames_[slot] = std::move(sceneFirstFrames_[slot]);
        sourceStartPending_[slot] = false;
        forceNextFrame_[slot] = false;
        const auto& frame = currentFrames_[slot];
        if (!frame) {
            videoGrid_->setPlaybackStatus(slot, uiText("Scene first frame unavailable"));
            continue;
        }
        sourceStartPtsUs_[slot] = frame->timelinePtsUs;
        if (qEnvironmentVariableIntValue("VCS_TRACE_HDR_DECISION") == 1) recordHdrDecision(slot, *frame);
        if (unifiedGridMode_) updateUnifiedTile(slot, frame, false);
        else videoGrid_->setFrame(slot, frame);
    }
    sceneFirstFramesPending_ = false;
    updatePlaybackDuration();
    updateABSwapState();
    updateComparisonPreview();
    if (unifiedGridMode_) unifiedGrid_->presentVideoFrames();
    timeline_->setCurrentTime(0.0);
    timeline_->setFrameNumber(slotFrameNumber(referenceSlot_));
    timeline_->setTotalFrames(slotTotalFrames(referenceSlot_));
    setSceneTransportEnabled(true);
    mediaPanel_->setSceneSwitchBusy(false);
    QString message;
    if (!failures.isEmpty()) message = uiText("Scene opened with unavailable frames/preview (paused): %1").arg(failures.join("; "));
    if (!pendingSceneWarning_.isEmpty()) {
        if (!message.isEmpty()) message += "\n";
        message += pendingSceneWarning_;
    }
    mediaPanel_->sceneBrowser()->finishRequest(true, message);
    if (failures.isEmpty() && sceneResumePlayback_) beginPlaybackWhenReady();
    statusBar()->showMessage(message.isEmpty() ? uiText("Scene %1 ready").arg(pendingSceneName_) : message, 5000);
    pendingSceneName_.clear();
    pendingSceneWarning_.clear();
}

void MainWindow::onMediaProbeFinished()
{
    QStringList errors;
    const QVector<MediaProbeResult> results = probeWatcher_->result();
    if (sceneProbePending_) {
        sceneProbePending_ = false;
        pendingProbeSlots_.clear();
        commitComparisonScene(results);
        return;
    }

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
    refreshMediaViews();

    for (int i = 0; i < activeSlotCount_; ++i) {
        if (slotLoaded_[i] && !decoderStarted_[i]) {
            startDecoderForSlot(i);
        }
    }

    updatePreviewRequirements();
    videoGrid_->setABComparePair(referenceSlot_, targetSlot_);
    updateABSwapState();
    if (autoPlayRequested_ && queuedSlotLoads_.isEmpty() && errors.isEmpty() && loadedSourceCount() > 0) {
        // Decode ahead while the UI presents the first frame and builds its HUD.
        // The clock still waits for the actual display-order start PTS.
        if (unifiedGridMode_ && masterClock_.currentTime() == 0.0) {
            for (int i = 0; i < activeSlotCount_; ++i)
                if (sourceStartPending_[i] && !sourceLocal_[i]) decoders_[i].setPlaying(true);
        }
        beginPlaybackWhenReady();
    }
    if (!errors.isEmpty()) {
        QMessageBox::warning(this, uiText("Some files could not be added"), errors.join('\n'));
    }
    pendingProbeSlots_.clear();
    if (!queuedSlotLoads_.isEmpty()) {
        const QPair<int, QString> next = queuedSlotLoads_.takeFirst();
        loadFileIntoTile(next.first, next.second);
    }
}

void MainWindow::setComparisonCount(int count)
{
    count = qBound(1, count, MaxSources);
    if (sceneSwitchBusy()) { mediaPanel_->setComparisonCount(activeSlotCount_); return; }
    if (count != activeSlotCount_) mediaPanel_->sceneBrowser()->deactivate();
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
    if (sceneSwitchBusy()) {
        statusBar()->showMessage(uiText("Finish the scene switch before replacing a single tile."), 3000);
        return;
    }
    if (slotIndex < 0 || slotIndex >= MaxSources || path.isEmpty()) {
        return;
    }
    if (!pendingProbeSlots_.isEmpty()) {
        // Queue the request instead of dropping it: drops can arrive while a
        // previous probe is still running.
        queuedSlotLoads_.append(qMakePair(slotIndex, path));
        statusBar()->showMessage(uiText("Queued the dropped file until the current probe finishes."), 3000);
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

    mediaPanel_->sceneBrowser()->deactivate();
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
    if (slot >= 0 && slot < MaxSources) deferredLocalStep_[slot] = 0;
    if (slot < 0 || slot >= MaxSources || !slotLoaded_[slot] || decoderStarted_[slot]) {
        return;
    }
    const bool previewRequired = compareMode_ != static_cast<int>(CompareMode::Grid)
        && (slot == referenceSlot_ || slot == targetSlot_);
    decoders_[slot].setPreviewRequired(previewRequired);
    decoders_[slot].setHdrToneMapAlgorithm(hdrToneMapMode_);
    decoders_[slot].setNativePreviewTargetSize(unifiedGridMode_
        ? unifiedGrid_->previewContentSize(slot, QSize(slotMedia_[slot].width, slotMedia_[slot].height))
        : videoGrid_->previewContentSize(slot));
    const bool started = decoders_[slot].start(
        slotMedia_[slot], d3d11Context_, qMax(1, loadedSourceCount()), slot);
    decoderStarted_[slot] = started;
    sourceStartPending_[slot] = started;
    forceNextFrame_[slot] = started;
    requestedStartFrames_[slot] = 0;
    sourceStartPtsUs_[slot] = 0;
    currentFrames_[slot].reset();
    videoGrid_->setFrame(slot, {});
    if (unifiedGridMode_) unifiedGrid_->clearTile(slot);
    videoGrid_->setPlaybackStatus(slot, QStringLiteral("Opening decoder…"));
    if (started && masterClock_.isPlaying()) {
        decoders_[slot].setPlaying(true);
    }
}

void MainWindow::refreshMediaViews()
{
    updateCompareSelection();
    videoGrid_->setActiveTileCount(activeSlotCount_);

    QVector<QPair<int, MediaMetadata>> sources;
    for (int slot = 0; slot < MaxSources; ++slot) {
        if (slotLoaded_[slot]) {
            videoGrid_->setTileMedia(slot, slotMedia_[slot]);
            sources.append(qMakePair(slot, slotMedia_[slot]));
        } else {
            videoGrid_->clearTile(slot);
            if (unifiedGridMode_) unifiedGrid_->clearTile(slot);
        }
    }
    updateGridRenderer();
    if (!unifiedGridMode_) {
        for (int i = 0; i < currentFrames_.size(); ++i) {
            if (currentFrames_[i]) videoGrid_->setFrame(i, currentFrames_[i]);
        }
    }
    mediaPanel_->setSources(sources);
    inspector_->setSlotMedia(slotMedia_, slotLoaded_);
    if (startupCompareTiles_) {
        const auto [first, second] = *startupCompareTiles_;
        if (first < activeSlotCount_ && second < activeSlotCount_
            && slotHasMedia(first) && slotHasMedia(second)) {
            startupCompareTiles_.reset();
            selectCompareTile(first);
            selectCompareTile(second);
            if (qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") != 0) {
                qInfo("VCS_COMPARE_SELECTED %d %d", first + 1, second + 1);
            }
        }
    }
    updatePlaybackDuration();
}

int MainWindow::gridCadenceAnchor() const
{
    int anchor = -1;
    bool mixedRates = false;
    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        if (!slotLoaded_[slot]) continue;
        const auto& media = slotMedia_[slot];
        if (!decoderStarted_[slot] || sourceLocal_[slot] || sourceStartPending_[slot] || forceNextFrame_[slot]
            || media.variableFrameRate || std::abs(media.frameRate - 60.0) > 0.1) return -1;
        if (anchor < 0) anchor = slot;
        else if (std::abs(media.frameRate - slotMedia_[anchor].frameRate) > 0.01) mixedRates = true;
    }
    return mixedRates ? anchor : -1;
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
    if (masterSeekPending_) return true;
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
    // Buffer two upcoming frames per linked decoder before starting the clock.
    // Retry from the UI timer, never wait on a worker on the GUI thread.
    const bool warmup = unifiedGridMode_ && !masterClock_.isPlaying()
        && masterClock_.currentTime() == 0.0 && loadedSourceCount() > 1;
    bool ready = true;
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i] || sourceLocal_[i] || !decoderStarted_[i]) continue;
        if (!decoders_[i].isPlaying()) decoders_[i].setPlaying(true);
        if (warmup && !decoders_[i].isTerminal() && decoders_[i].queuedFrameCount() < 2)
            ready = false;
    }
    if (!ready) {
        if (!playbackWarmup_.isValid()) playbackWarmup_.start();
        if (!playbackWarmup_.hasExpired(200)) {
            playWhenReady_ = true;
            return;
        }
    }
    playbackWarmup_.invalidate();
    playWhenReady_ = false;
    masterClock_.play();
    timeline_->setPlaying(true);
}

void MainWindow::applyStartFrames(const QVector<qint64>& frameNumbers)
{
    if (sceneFirstFramesPending_) return;
    if (loadedSourceCount() == 0) return;

    masterClock_.pause();
    masterClock_.seek(0.0);
    playbackWarmup_.invalidate();
    playWhenReady_ = false;
    masterSeekPending_ = false;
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
        if (unifiedGridMode_) unifiedGrid_->clearTile(i);
        decoders_[i].seekToFrameIndex(requested);
    }
    updatePlaybackDuration();
    statusBar()->showMessage(uiText("Applying exact display-order start frames to all loaded sources…"), 5000);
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

    if (pairChanged && abSwapUnified_) {
        abSwapUnified_ = false;
        updateUnifiedTile(referenceSlot_, currentFrames_[referenceSlot_]);
    }
    compareMode_ = mode;
    referenceSlot_ = newReference;
    targetSlot_ = newTarget;
    if (pairChanged) {
        videoGrid_->setABComparePair(referenceSlot_, targetSlot_);
    }
    wipePosition_ = wipePosition;
    overlayOpacity_ = overlayOpacity;
    lastCompareReferenceImageKey_ = -1;
    lastCompareTargetImageKey_ = -1;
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
        // Software frames always carry their preview. The unified grid does not
        // need a readback while an unopened decoder still reports CPU mode.
        const bool needed = compareMode_ != static_cast<int>(CompareMode::Grid)
            && (i == referenceSlot_ || i == targetSlot_) && slotLoaded_[i];
        decoders_[i].setPreviewRequired(needed);
        // Comparison consumes real SDR operands, never packed PQ interpreted as BGRA.
        const bool hdrTile = effectiveHdrOutputMode_ >= 2 && !needed &&
            i < activeSlotCount_ && slotLoaded_[i] && slotMedia_[i].isHdr;
        videoGrid_->setTileHdrOutputPreference(i, hdrTile ? effectiveHdrOutputMode_ : 0);
        const bool changed = decoders_[i].setHdrOutputTarget(hdrTile ? 1 : 0);
        if (changed && i < activeSlotCount_ && slotLoaded_[i] && decoderStarted_[i]
            && slotMedia_[i].isHdr) {
            if (sourceStartPending_[i]) {
                decoders_[i].seekToFrameIndex(requestedStartFrames_[i]);
            } else {
                decoders_[i].seek(currentFrames_[i] ? currentFrames_[i]->timelinePtsUs : 0);
            }
            forceNextFrame_[i] = true;
        }
    }
}

void MainWindow::updateFullResolutionRoi()
{
    // Shift A/B swaps existing frames only. Never trigger a decoder refresh as
    // a side effect of the temporary view transform while Shift is held.
    if (videoGrid_->abSwapActive() || abSwapUnified_) return;
    const bool compare = compareMode_ != static_cast<int>(CompareMode::Grid);
    const auto zoomed = [this](int slot) {
        const auto transform = activeViewTransform(slot);
        return slotHasMedia(slot) && transform.scale > 1.0001;
    };
    const bool pairZoomed = compare && (zoomed(referenceSlot_) || zoomed(targetSlot_));
    for (int slot = 0; slot < MaxSources; ++slot) {
        const bool active = slot < activeSlotCount_ && slotLoaded_[slot] && decoderStarted_[slot];
        const bool inPair = compare && (slot == referenceSlot_ || slot == targetSlot_);
        const bool slotZoomed = inPair ? pairZoomed : zoomed(slot);
        const auto& frame = currentFrames_[slot];
        const bool nativePreview = frame && frame->nativeSdrPreview;
        // The explicit option keeps a source-sized preview. Otherwise a zoomed
        // native HDR preview (Vivid, HLG/PQ, DV) renders its visible source ROI
        // straight into the normal display-sized target. That preserves source
        // sampling detail without forcing four full-size libplacebo passes
        // (N150 Vivid zoom dropped to 3-7 fps).
        const bool fullWanted = fullResolutionRoi_ && active && slotZoomed;
        const bool cropWanted = !fullResolutionRoi_ && nativePreview && active && slotZoomed;
        bool changed = decoders_[slot].setFullResolutionPreview(fullWanted);
        if (cropWanted) {
            const auto crop = activeViewTransform(slot).normalizedCrop();
            changed |= decoders_[slot].setNativePreviewCrop(crop[0], crop[1], crop[2], crop[3]);
        } else {
            changed |= decoders_[slot].setNativePreviewCrop(0.0f, 0.0f, 0.0f, 0.0f);
        }
        if (changed) {
            roiRefreshPending_[slot] = active;
        } else if (!fullWanted && !cropWanted) {
            roiRefreshPending_[slot] = false;
        }
        if (!roiRefreshPending_[slot] || forceNextFrame_[slot] || sourceStartPending_[slot]) continue;
        if (!frame) continue;
        roiRefreshPending_[slot] = false;
        const bool playing = sourceLocal_[slot] ? sourceClocks_[slot].isPlaying() : masterClock_.isPlaying();
        if (playing || (!nativePreview && frame->hardwareFrame && !inPair)) continue;
        const auto displayed = nativePreview ? frame->nativeSdrPreviewSize : frame->softwarePreview.size();
        if (displayed == QSize(frame->width, frame->height)) continue;
        // A paused viewer will not consume newer frames. Request one refresh
        // at the current PTS whenever the native ROI target or crop changes.
        decoders_[slot].seek(frame->timelinePtsUs);
        forceNextFrame_[slot] = true;
    }
}

void MainWindow::setPixelProbeHover(bool unified, int slot, const QPointF& position, bool inside)
{
    if (!inside || slot < 0) {
        pixelProbeHovered_ = false;
        pixelProbeSlot_ = -1;
        hidePixelProbe();
        return;
    }
    pixelProbeHovered_ = true;
    pixelProbeUnified_ = unified;
    pixelProbeSlot_ = slot;
    pixelProbeLocalPosition_ = position;
    updatePixelProbe();
}

void MainWindow::hidePixelProbe()
{
    if (pixelProbeLabel_) pixelProbeLabel_->hide();
}

void MainWindow::clearPixelProbeHold()
{
    if (pixelProbeHoldActive_) {
        for (auto& decoder : decoders_) decoder.setSourceProbeHold(false);
        pixelProbeHoldActive_ = false;
    }
    for (int i = 0; i < MaxSources; ++i) {
        pixelProbeRefreshPending_[i] = false;
        pixelProbeCacheCpu_[i].reset();
        pixelProbeCacheSource_[i].reset();
        if (currentFrames_[i]) currentFrames_[i]->sourceProbeFrame.reset();
    }
    hidePixelProbe();
}

void MainWindow::updatePixelProbe()
{
    if (!pixelProbeLabel_ || !pixelProbeHovered_ || pixelProbeSlot_ < 0) {
        hidePixelProbe();
        return;
    }
    if (!isActiveWindow() || !isVisible() || sceneSwitchBusy()
        || compareMode_ != static_cast<int>(CompareMode::Grid)
        || videoGrid_->abSwapActive() || abSwapUnified_) {
        hidePixelProbe();
        return;
    }
    bool playing = masterClock_.isPlaying() || playWhenReady_;
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (slotLoaded_[i] && sourceLocal_[i] && sourceClocks_[i].isPlaying()) playing = true;
    }
    if (playing) {
        if (pixelProbeHoldActive_) clearPixelProbeHold();
        hidePixelProbe();
        return;
    }

    int slot = pixelProbeSlot_;
    int sourceX = 0;
    int sourceY = 0;
    if (pixelProbeUnified_) {
        if (!unifiedGridMode_ || !unifiedGrid_) {
            hidePixelProbe();
            return;
        }
        int hitSlot = -1;
        if (!unifiedGrid_->sourcePixelAt(pixelProbeLocalPosition_, &hitSlot, &sourceX, &sourceY)) {
            hidePixelProbe();
            return;
        }
        slot = hitSlot;
        pixelProbeSlot_ = hitSlot;
    } else {
        if (unifiedGridMode_ || !videoGrid_
            || !videoGrid_->sourcePixelAt(slot, pixelProbeLocalPosition_, &sourceX, &sourceY)) {
            hidePixelProbe();
            return;
        }
    }
    if (slot < 0 || slot >= activeSlotCount_ || !slotLoaded_[slot] || !decoderStarted_[slot]) {
        hidePixelProbe();
        return;
    }
    const auto frame = currentFrames_[slot];
    if (!frame) {
        hidePixelProbe();
        return;
    }

    std::shared_ptr<AVFrame> raw;
    if (frame->sourceProbeFrame) {
        raw = frame->sourceProbeFrame;
    } else if (!frame->toneMapped && !frame->toneMappedHdr10 && frame->nativeFrame) {
        raw = frame->nativeFrame;
    }
    if (!raw) {
        // HDR native/filter previews release their decoder surface after tone
        // mapping. Ask the decoder for one raw frame at the same paused PTS.
        if (!pixelProbeRefreshPending_[slot]) {
            pixelProbeRefreshPending_[slot] = true;
            decoders_[slot].setSourceProbeHold(true);
            pixelProbeHoldActive_ = true;
            decoders_[slot].seek(frame->timelinePtsUs);
            forceNextFrame_[slot] = true;
        }
        hidePixelProbe();
        return;
    }
    pixelProbeRefreshPending_[slot] = false;

    std::shared_ptr<AVFrame> cpu = raw;
    if (raw->format == AV_PIX_FMT_D3D11) {
        const auto cached = pixelProbeCacheSource_[slot].lock();
        if (cached.get() == raw.get() && pixelProbeCacheCpu_[slot]) {
            cpu = pixelProbeCacheCpu_[slot];
        } else {
            // hwframe_transfer_data copies the decoded NV12/P010 planes; it
            // does not scale, tone-map or change the coded bit depth.
            auto transferred = std::shared_ptr<AVFrame>(
                av_frame_alloc(), [](AVFrame* value) { if (value) av_frame_free(&value); });
            if (!transferred || av_hwframe_transfer_data(transferred.get(), raw.get(), 0) < 0) {
                hidePixelProbe();
                return;
            }
            av_frame_copy_props(transferred.get(), raw.get());
            pixelProbeCacheSource_[slot] = raw;
            pixelProbeCacheCpu_[slot] = transferred;
            cpu = std::move(transferred);
        }
    }

    const SourcePixelTags frameTags{
        frame->sourceColor.matrix, frame->sourceColor.range,
        frame->sourceColor.primaries, frame->sourceColor.transfer};
    const SourcePixelTags containerTags{
        slotMedia_[slot].colorSpace, slotMedia_[slot].colorRange,
        slotMedia_[slot].colorPrimaries, slotMedia_[slot].colorTransfer};
    const SourcePixelTags tags = resolveSourcePixelTags(
        frameTags, containerTags, cpu->format, frame->width, frame->height);
    const SourcePixelSample sample = sampleSourcePixel(*cpu, sourceX, sourceY, tags);
    if (!sample.valid) {
        hidePixelProbe();
        return;
    }

    QString text = QStringLiteral("Pixel (%1, %2)\n").arg(sourceX).arg(sourceY);
    if (sample.yuv) {
        QString meta = raw->format == AV_PIX_FMT_D3D11
            ? QStringLiteral("D3D11VA %1").arg(sample.formatName) : sample.formatName;
        meta += QStringLiteral(" · %1-bit · %2 · %3")
                    .arg(sample.bitDepth)
                    .arg(sourcePixelRangeName(tags.range), sourcePixelMatrixName(tags.matrix));
        if (sample.hdr) meta += QStringLiteral(" · ") + sourcePixelTransferName(tags.transfer);
        text += meta + QLatin1Char('\n');
        text += QStringLiteral("Y %1   U %2   V %3\n")
                    .arg(sample.rawY).arg(sample.rawU).arg(sample.rawV);
        if (sample.hasRgb) {
            if (sample.hdr) {
                text += QStringLiteral("RGB (source %1/%2, %3-bit)  %4, %5, %6\n")
                            .arg(sourcePixelMatrixName(tags.matrix))
                            .arg(sourcePixelTransferName(tags.transfer))
                            .arg(sample.bitDepth).arg(sample.r).arg(sample.g).arg(sample.b);
            } else {
                text += QStringLiteral("RGB (%1)  %2, %3, %4\n")
                            .arg(sourcePixelMatrixName(tags.matrix))
                            .arg(sample.r).arg(sample.g).arg(sample.b);
            }
        } else {
            text += QStringLiteral("RGB: unsupported source matrix\n");
        }
        if (sample.hdr) text += uiText("Source codes only; not tone-mapped");
    } else {
        text += QStringLiteral("%1 · %2-bit").arg(sample.formatName).arg(sample.bitDepth);
        if (sample.hdr) text += QStringLiteral(" · ") + sourcePixelTransferName(tags.transfer);
        text += QLatin1Char('\n');
        text += QStringLiteral("RGB  %1, %2, %3").arg(sample.r).arg(sample.g).arg(sample.b);
    }

    pixelProbeLabel_->setText(text);
    pixelProbeLabel_->adjustSize();
    const QPoint cursor = QCursor::pos();
    QRect available = screen() ? screen()->availableGeometry() : QRect(cursor - QPoint(100, 100), QSize(800, 600));
    if (const QScreen* cursorScreen = QGuiApplication::screenAt(cursor)) {
        available = cursorScreen->availableGeometry();
    }
    QPoint at = cursor + QPoint(18, 20);
    if (at.x() + pixelProbeLabel_->width() > available.right()) {
        at.setX(cursor.x() - 18 - pixelProbeLabel_->width());
    }
    if (at.y() + pixelProbeLabel_->height() > available.bottom()) {
        at.setY(cursor.y() - 18 - pixelProbeLabel_->height());
    }
    at.setX(qMax(available.left(), at.x()));
    at.setY(qMax(available.top(), at.y()));
    pixelProbeLabel_->move(at);
    pixelProbeLabel_->show();
    pixelProbeLabel_->raise();
}

void MainWindow::onHdrSettingsChanged(int outputMode, int targetPeakNits, int toneMapMode)
{
    const bool outputChanged = hdrOutputMode_ != outputMode;
    const bool toneMapChanged = hdrToneMapMode_ != toneMapMode;
    const int previousEffectiveOutput = effectiveHdrOutputMode_;
    hdrOutputMode_ = outputMode;
    hdrTargetPeakNits_ = targetPeakNits;
    hdrToneMapMode_ = toneMapMode;
    if (!outputChanged && !toneMapChanged) return;
    if (toneMapChanged) {
        for (auto& decoder : decoders_) decoder.setHdrToneMapAlgorithm(hdrToneMapMode_);
    }
    if (outputChanged) {
        hdrSwapChainRejected_ = false;
        updateGridRenderer();
    }
    // Playing sources pick up the new tone map as their bounded queues drain.
    // An actual output format change already refreshes frames in applyHdrOutputMode().
    if (toneMapChanged && effectiveHdrOutputMode_ == previousEffectiveOutput) {
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (!slotLoaded_[i] || !decoderStarted_[i] || !slotMedia_[i].isHdr
                || sourceStartPending_[i] || !currentFrames_[i]) continue;
            if (sourceLocal_[i] ? sourceClocks_[i].isPlaying() : masterClock_.isPlaying()) continue;
            decoders_[i].seek(currentFrames_[i]->timelinePtsUs);
            forceNextFrame_[i] = true;
        }
    }
    if (!toneMapChanged) return;
    statusBar()->showMessage(
        hdrToneMapMode_ == 5
            ? uiText("DJI reference uses BT.2446 A on the P8.4 HLG base layer for native SDR preview.")
            :
        QStringLiteral("Tone map set to %1 · SDR BT.709 preview updates now; "
                       "output mode and target peak remain preferences.")
            .arg(hdrToneMapMode_ == 0 ? QStringLiteral("auto")
                 : hdrToneMapMode_ == 1 ? QStringLiteral("BT.2390")
                 : hdrToneMapMode_ == 2 ? QStringLiteral("BT.2446 A")
                 : hdrToneMapMode_ == 3 ? QStringLiteral("Hable")
                                        : QStringLiteral("Mobius")),
        6500);
}

ViewTransform MainWindow::activeViewTransform(int slot) const
{
    return unifiedGridMode_ && unifiedGrid_ ? unifiedGrid_->viewTransform(slot) : videoGrid_->viewTransform(slot);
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

    const bool highDepth = compareMode_ == static_cast<int>(CompareMode::Difference)
        && reference->analysisTrueDepth && candidate->analysisTrueDepth
        && reference->analysisPreview.format() == QImage::Format_RGBA64
        && candidate->analysisPreview.format() == QImage::Format_RGBA64
        && reference->analysisPreview.size() == candidate->analysisPreview.size();
    const QImage& referenceImage = highDepth ? reference->analysisPreview : reference->softwarePreview;
    const QImage& candidateImage = highDepth ? candidate->analysisPreview : candidate->softwarePreview;
    const bool blink = compareMode_ == static_cast<int>(CompareMode::Blink)
        && ((QDateTime::currentMSecsSinceEpoch() / 500) % 2) != 0;
    const ViewTransform referenceView = activeViewTransform(referenceSlot_);
    const ViewTransform targetView = activeViewTransform(targetSlot_);
    const bool viewsChanged = !hasLastCompareViews_
        || referenceView.scale != lastCompareReferenceView_.scale
        || referenceView.panX != lastCompareReferenceView_.panX
        || referenceView.panY != lastCompareReferenceView_.panY
        || targetView.scale != lastCompareTargetView_.scale
        || targetView.panX != lastCompareTargetView_.panX
        || targetView.panY != lastCompareTargetView_.panY;
    if (lastCompareReferenceImageKey_ == referenceImage.cacheKey()
        && lastCompareTargetImageKey_ == candidateImage.cacheKey()
        && lastCompareMode_ == compareMode_
        && highDepth == lastCompareHighDepth_
        && !viewsChanged
        && (compareMode_ != static_cast<int>(CompareMode::Blink) || blink == lastBlinkState_)) {
        return;
    }

    {
        // All non-Grid modes are composed by the D3D11 compositor.
        videoGrid_->setComparisonPair(targetSlot_, referenceImage,
                                      candidateImage, compareMode_,
                                      wipePosition_, overlayOpacity_, blink, referenceView, targetView);
        if (unifiedGridMode_ && unifiedGrid_) {
            unifiedGrid_->setComparisonPair(targetSlot_, referenceImage,
                                            candidateImage, compareMode_,
                                            wipePosition_, overlayOpacity_, blink, referenceView, targetView);
        }
        lastCompareReferenceImageKey_ = referenceImage.cacheKey();
        lastCompareTargetImageKey_ = candidateImage.cacheKey();
        lastCompareMode_ = compareMode_;
        lastCompareHighDepth_ = highDepth;
        lastBlinkState_ = blink;
        lastCompareReferenceView_ = referenceView;
        lastCompareTargetView_ = targetView;
        hasLastCompareViews_ = true;
        return;
    }

}

void MainWindow::updateUnifiedTile(int slot, const DecodedFramePtr& frame, bool requestPaint)
{
    if (!unifiedGridMode_ || !unifiedGrid_ || !frame) {
        return;
    }
    const auto present = [this, requestPaint](int target, const DecodedFramePtr& source) {
        if (!source) return;
        if (profile::enabled) unifiedGrid_->setProfilePts(target, source->timelinePtsUs, source->synthesizedTimestamp);
        if (source->nativeSdrPreview) {
            unifiedGrid_->setTileGpuPreview(target, source, requestPaint);
        } else if (source->nativeFrame && source->nativeFrame->format == AV_PIX_FMT_D3D11) {
            unifiedGrid_->setTileHardwareFrame(target, source->nativeFrame, requestPaint);
        } else if (!source->softwarePreview.isNull()) {
            unifiedGrid_->setTileImage(target, source->softwarePreview, requestPaint);
        }
    };
    present(slot, abSwapUnified_ && slot == referenceSlot_ ? currentFrames_[targetSlot_] : frame);
    if (abSwapUnified_ && slot == targetSlot_) present(referenceSlot_, frame);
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
    lastCompareReferenceImageKey_ = -1;
    lastCompareTargetImageKey_ = -1;
}

void MainWindow::updateGridRenderer()
{
    static const QByteArray override = qgetenv("VCS_UNIFIED_GRID");
    int demandingSources = 0;
    bool highRatePreview = false;
    // Four 4K30 sources can also starve an independent tile swap chain.
    // Include 30000/1001 and small variations in measured average frame rate.
    constexpr double minUnifiedFrameRate = 29.0;
    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        const auto& media = slotMedia_[slot];
        if (!slotLoaded_[slot] || media.width < 3840 || media.height < 2160) continue;
        if (media.frameRate >= minUnifiedFrameRate) ++demandingSources;
        // Avoid per-tile video processor stalls on high-rate SDR P010.
        // Software 4:2:2 PQ can use the same paced RGB grid after upload.
        if (media.frameRate >= 50 && ((!media.isHdr && media.bitDepth == 10)
            || media.isHevc422TenBit())) highRatePreview = true;
    }
    quintptr monitor = 0;
    QString displayInfo;
    const bool displayHdr = windowDisplayHdrEnabled(&monitor, &displayInfo);
    if (monitor != hdrMonitor_ || displayHdr != hdrMonitorEnabled_) {
        hdrSwapChainRejected_ = false;
        for (int slot = 0; slot < MaxSources; ++slot) videoGrid_->setTileHdrOutputPreference(slot, 0);
    }
    hdrMonitor_ = monitor;
    hdrMonitorEnabled_ = displayHdr;
    if (inspector_ && !displayInfo.isEmpty()) inspector_->setDisplayHdrInfo(displayInfo, displayHdr);
    const bool canPresentHdr = effectiveHdrOutput(hdrOutputRequest(), displayHdr, false, hdrSwapChainRejected_) >= 2;
    const bool unified = d3d11Context_ && d3d11Context_->isInitialized()
        && (override == "1" || (override != "0" && (demandingSources >= 4 || highRatePreview) && !canPresentHdr));
    if (unifiedGridMode_ == unified) {
        applyHdrOutputMode();
        return;
    }

    videoGrid_->setABSwapActive(false);
    for (int slot = 0; slot < MaxSources; ++slot) {
        if (unified) unifiedGrid_->setViewTransform(slot, videoGrid_->viewTransform(slot));
        else videoGrid_->setViewTransform(slot, unifiedGrid_->viewTransform(slot));
    }
    unifiedGridMode_ = unified;
    if (unified) {
        videoGrid_->hide();
        videoGrid_->releasePresentation();
        unifiedGrid_->setTileCount(activeSlotCount_);
        unifiedGrid_->show();
    } else {
        unifiedGrid_->hide();
        unifiedGrid_->releasePresentation();
        videoGrid_->show();
    }
    setWindowTitle(unified ? QStringLiteral("VideoCompare Studio — Unified Grid")
                           : QStringLiteral("VideoCompare Studio"));
    if (uiTimer_) {
        uiTimer_->setTimerType(unified ? Qt::PreciseTimer : Qt::CoarseTimer);
        uiTimer_->setInterval(unified ? 4 : 8);
    }
    lastFpsMs_ = 0;
    lastCompareMode_ = -1;
    appliedSoloTile_ = -2;
    updateGridLayout();
    applyHdrOutputMode();
    for (int slot = 0; slot < activeSlotCount_; ++slot) {
        if (!currentFrames_[slot]) continue;
        if (unified) updateUnifiedTile(slot, currentFrames_[slot]);
        else videoGrid_->setFrame(slot, currentFrames_[slot]);
    }
    updateABSwapState();
    updateComparisonPreview();
}

void MainWindow::updateGridLayout()
{
    // A single loaded source always owns the whole playback area. Extra empty
    // tiles are wasted screen space, in windowed and fullscreen alike.
    const int loaded = loadedSourceCount();
    int solo = -1;
    const int count = activeSlotCount_;
    // Fullscreen with one video: the single tile owns the whole screen.
    // Windowed keeps the requested 2/3/4-up layout so other slots stay visible
    // and can receive files.
    if (fullscreenMode_ && loaded == 1) {
        for (int slot = 0; slot < activeSlotCount_; ++slot) {
            if (slotHasMedia(slot)) { solo = slot; break; }
        }
    }
    if (solo == appliedSoloTile_ && count == appliedGridCount_) return;
    appliedSoloTile_ = solo;
    appliedGridCount_ = count;
    videoGrid_->setSoloTile(solo);
    videoGrid_->setActiveTileCount(count);
    if (unifiedGrid_) {
        unifiedGrid_->setSoloTile(solo);
        unifiedGrid_->setTileCount(count);
    }
}

void MainWindow::recordHdrDecision(int slot, const DecodedFrame& frame)
{
    const auto& source = frame.sourceColor;
    const auto& decision = frame.hdrDecision;
    if (!source.present && decision.path == VCS_HDR_DIRECT && !decision.fallback) return;
    if (hdrTraceBatch_.size() >= 32 * 1024) {
        ++hdrTraceDropped_;
        return;
    }
    char line[384];
    const int length = std::snprintf(
        line, sizeof(line),
        "VCS_HDR_FRAME tile=%d pts=%lld timeline_us=%lld synthesized=%d "
        "primaries=%d transfer=%d matrix=%d range=%d blocks=0x%x "
        "path=%s used=%s operator=%s fixed_sdr=%d fallback=%d cpu_transfer=%d\n",
        slot + 1, static_cast<long long>(frame.sourcePts),
        static_cast<long long>(frame.timelinePtsUs), int(frame.synthesizedTimestamp),
        source.primaries, source.transfer, source.matrix, source.range, source.present,
        hdrPathName(decision.path), hdrMetadataUseName(decision.metadata), hdrToneMapName(decision.tone_map_mode),
        int(decision.fixed_sdr), int(decision.fallback), int(decision.cpu_pixel_transfer));
    if (length < 0 || length >= static_cast<int>(sizeof(line))) {
        ++hdrTraceDropped_;
        return;
    }
    if (hdrTraceBatch_.isEmpty()) hdrTraceAge_.start();
    hdrTraceBatch_.append(line, length);
}

void MainWindow::flushHdrDecisions()
{
    if (hdrTraceWrite_.isRunning() || (hdrTraceBatch_.isEmpty() && !hdrTraceDropped_)) return;
    // The worker owns text only. Logging cannot pin a decoder or preview texture.
    auto batch = std::exchange(hdrTraceBatch_, {});
    const unsigned dropped = std::exchange(hdrTraceDropped_, 0);
    hdrTraceWrite_ = QtConcurrent::run([batch = std::move(batch), dropped] {
        if (!batch.isEmpty()) qInfo("%s", batch.constData());
        if (dropped) qWarning("VCS_HDR_TRACE dropped=%u", dropped);
    });
}

void MainWindow::updateTimeline()
{
    const GuiPlaybackStage stage("playback_tick");
    profile::uiHeartbeat();
    profile::Timer tickProfile{profile::uiTick};
    // The scene barrier stages one first frame per decoder. Normal playback
    // cannot consume or present them until the entire new group is resolved.
    if (sceneFirstFramesPending_) {
        if (!sceneStopWatcher_) pollComparisonScene();
        return;
    }
    static const bool trace = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") == 1;
    QElapsedTimer uiTick;
    if (trace || tracePlaybackStages()) uiTick.start();
    if (tracePlaybackStages() && masterClock_.isPlaying()) {
        static QElapsedTimer sample;
        if (!sample.isValid() || sample.elapsed() >= 1000) {
            sample.start();
            QStringList sources;
            for (int slot = 0; slot < activeSlotCount_; ++slot) {
                const auto& frame = currentFrames_[slot];
                if (!slotHasMedia(slot)) continue;
                sources << QStringLiteral("%1:pts=%2,queued=%3,route=%4")
                    .arg(slot + 1).arg(frame ? frame->timelinePtsUs : -1)
                    .arg(decoders_[slot].queuedFrameCount())
                    .arg(!frame ? "waiting" : frame->nativeSdrPreview ? "native_hdr"
                        : frame->toneMapped ? "filter_hdr" : frame->hardwareFrame ? "d3d11va" : "software");
            }
            qInfo().noquote() << "VCS_PLAYBACK" << (unifiedGridMode_ ? "unified" : "per_tile")
                << "master_s" << masterClock_.currentTime() << sources.join(' ');
        }
        if (gridPlaybackTick_.isValid()) {
            const auto gapUs = gridPlaybackTick_.nsecsElapsed() / 1000;
            if (gapUs >= 18000) qInfo("VCS_STAGE ui_gap %lld", static_cast<long long>(gapUs));
        }
        gridPlaybackTick_.start();
    } else {
        gridPlaybackTick_.invalidate();
    }
    struct TickReporter {
        bool active;
        QElapsedTimer& timer;
        qint64 frameStageStart = 0;
        qint64 presentStageStart = 0;
        qint64 controlsStageStart = 0;
        ~TickReporter() {
            if (active) {
                const qint64 us = timer.nsecsElapsed() / 1000;
                if (us >= 8000) qInfo("VCS_UI_TICK %lld", static_cast<long long>(us));
                if (tracePlaybackStages() && us >= 18000) {
                    qInfo("VCS_STAGE ui_sections %lld %lld %lld %lld",
                          static_cast<long long>(frameStageStart),
                          static_cast<long long>(presentStageStart - frameStageStart),
                          static_cast<long long>(controlsStageStart - presentStageStart),
                          static_cast<long long>(us - controlsStageStart));
                }
            }
        }
    } tickReporter{trace || tracePlaybackStages(), uiTick};
    updateSourceOffsetBar();
    updateGridLayout();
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
    if (videoGrid_) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - lastHdrStatusMs_ >= 500) {
            lastHdrStatusMs_ = now;
            quintptr monitor = 0;
            const bool enabled = windowDisplayHdrEnabled(&monitor);
            if (monitor != hdrMonitor_ || enabled != hdrMonitorEnabled_) {
                updateGridRenderer();
            } else if (effectiveHdrOutputMode_ >= 2 && videoGrid_->anyHdrOutputRejected()) {
                // WCG/HDR may be enabled while the requested DXGI color space
                // still fails. Regenerate real SDR frames instead of blank PQ tiles.
                hdrSwapChainRejected_ = true;
                updateGridRenderer();
            }
            const int active = videoGrid_->hdrActiveCount();
            if (hdrStatusLabel_) {
                hdrStatusLabel_->setVisible(hdrOutputRequest() >= 2);
                hdrStatusLabel_->setText(
                    effectiveHdrOutputMode_ < 2
                        ? (!hdrMonitorEnabled_ ? (hdrOutputMode_ == 0
                                 ? QStringLiteral("Auto · HDR→SDR")
                                 : QStringLiteral("SDR fallback · Windows HDR not active on this display"))
                           : unifiedGridMode_ ? QStringLiteral("SDR fallback · unified grid uses SDR")
                           : QStringLiteral("SDR fallback · requested DXGI HDR swap chain rejected"))
                        : QStringLiteral("%1 output · %2 tile(s) HDR active")
                        .arg(effectiveHdrOutputMode_ == 3 ? QStringLiteral("HDR10")
                                                 : QStringLiteral("scRGB"))
                        .arg(active));
            }
        }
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
                const auto referenceView = activeViewTransform(referenceSlot_);
                const auto candidateView = activeViewTransform(targetSlot_);
                CompareEngine::DifferenceStats stats;
                if (reference->analysisTrueDepth && candidate->analysisTrueDepth) {
                    stats = CompareEngine::computeLinearDifferenceStats16(
                        reference->analysisPreview, candidate->analysisPreview, referenceView, candidateView);
                }
                const bool precise = stats.valid;
                if (!precise) {
                    stats = CompareEngine::computeLinearDifferenceStats(
                        reference->softwarePreview, candidate->softwarePreview, referenceView, candidateView);
                }
                if (stats.valid) {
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
    if (tickReporter.active) tickReporter.frameStageStart = uiTick.nsecsElapsed() / 1000;
    const qint64 masterPtsUs = static_cast<qint64>(masterSeconds * 1000000.0);
    const bool submitGrid = unifiedGridMode_ && unifiedGrid_->isVisible()
        && compareMode_ == static_cast<int>(CompareMode::Grid);
    const int cadenceAnchor = submitGrid && masterClock_.isPlaying() ? gridCadenceAnchor() : -1;
    qint64 cadencePtsUs = -1;
    std::array<bool, MaxSources> refillSlots{};
    std::array<bool, MaxSources> perTileFramesChanged{};
    bool unifiedFramesChanged = false;
    bool immediatePositionUpdate = false;

    static const bool traceHdr = qEnvironmentVariableIntValue("VCS_TRACE_HDR_DECISION") == 1;

    // Keep the pre-seek grid visible until every linked decoder has a frame
    // for this seek, or reaches the end of a shorter source.
    if (masterSeekPending_) {
        masterSeekPending_ = false;
        for (int i = 0; i < activeSlotCount_; ++i) {
            if (slotLoaded_[i] && decoderStarted_[i] && !sourceLocal_[i] && forceNextFrame_[i]
                && !decoders_[i].hasQueuedFrames() && !decoders_[i].isTerminal()) {
                masterSeekPending_ = true;
                break;
            }
        }
    }

    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i] || !decoderStarted_[i]) continue;
        if (masterSeekPending_ && !sourceLocal_[i]) continue;

        if (sourceStartPending_[i] || forceNextFrame_[i]) {
            DecodedFramePtr frame;
            if (decoders_[i].tryTakeNextFrame(frame)) {
                if (traceHdr) recordHdrDecision(i, *frame);
                immediatePositionUpdate = true;
                currentFrames_[i] = frame;
                if (unifiedGridMode_) {
                    updateUnifiedTile(i, frame, !submitGrid);
                    unifiedFramesChanged = true;
                } else {
                    videoGrid_->setFrame(i, frame);
                }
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
                deferredLocalStep_[i] = 0;
                videoGrid_->setPlaybackStatus(i, QStringLiteral(
                    "Requested start/seek frame is beyond the available video range."));
            }
        } else if (sourceLocal_[i] ? sourceClocks_[i].isPlaying() : masterClock_.isPlaying()) {
            qint64 targetSourcePtsUs = sourceLocal_[i]
                ? static_cast<qint64>(sourceClocks_[i].currentTime() * 1000000.0)
                : sourceStartPtsUs_[i] + masterPtsUs + sourceOffsetUs_[i];
            if (cadencePtsUs >= 0) {
                // Pick the closest PTS to the anchor's displayed frame. The
                // half-frame window groups 59.94 and 60 Hz sources in one present.
                targetSourcePtsUs = sourceStartPtsUs_[i] + sourceOffsetUs_[i]
                    + cadencePtsUs + qRound64(500000.0 / slotMedia_[i].frameRate);
            }
            DecodedFramePtr frame;
            if (decoders_[i].tryTakeFrameForTime(targetSourcePtsUs, frame, true)) {
                if (traceHdr) recordHdrDecision(i, *frame);
                refillSlots[i] = true;
                currentFrames_[i] = frame;
                if (unifiedGridMode_) {
                    updateUnifiedTile(i, frame, !submitGrid);
                    unifiedFramesChanged = true;
                } else {
                    videoGrid_->setFrame(i, frame);
                    perTileFramesChanged[i] = true;
                }
            }
            if (i == cadenceAnchor && currentFrames_[i]) {
                const qint64 anchorPtsUs = currentFrames_[i]->timelinePtsUs - sourceStartPtsUs_[i] - sourceOffsetUs_[i];
                // Keep the other tiles advancing if the anchor decoder stalls.
                if (masterPtsUs - anchorPtsUs < 32000) cadencePtsUs = anchorPtsUs;
            }
        }
        if (unifiedGridMode_ && currentFrames_[i]) {
            const auto& frame = currentFrames_[i];
            const bool playing = sourceLocal_[i] ? sourceClocks_[i].isPlaying() : masterClock_.isPlaying();
            unifiedGrid_->setTileHud(i, videoGrid_->tileHudText(i),
                                    QSize(frame->width, frame->height), playing, frame->timelinePtsUs);
        }
    }

    // Submit the selected frames before waking workers that share the GPU context.
    if (traceHdr && !hdrTraceBatch_.isEmpty() &&
        (hdrTraceBatch_.size() >= 8192 || hdrTraceAge_.elapsed() >= 250)) flushHdrDecisions();
    if (tickReporter.active) tickReporter.presentStageStart = uiTick.nsecsElapsed() / 1000;
    if (unifiedFramesChanged && submitGrid) unifiedGrid_->presentVideoFrames();
    // A per-tile widget normally paints from the event loop. If the decoder
    // worker is woken first it queues the next tone map on the shared GPU
    // context, so the tile's Present sees that work ahead of its own draw and
    // returns WAS_STILL_DRAWING. Present the tile synchronously, then refill.
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (perTileFramesChanged[i]) videoGrid_->presentImmediately(i);
    }
    for (int i = 0; i < activeSlotCount_; ++i) {
        if (refillSlots[i]) decoders_[i].notifyFrameConsumed();
    }
    if (tickReporter.active) tickReporter.controlsStageStart = uiTick.nsecsElapsed() / 1000;

    profile::Timer controlsProfile{profile::controlsCpu};
    // Transport text and sliders do not need to redraw at the video frame rate.
    const bool updatePosition = !submitGrid || !masterClock_.isPlaying() || immediatePositionUpdate
        || !gridPositionUpdate_.isValid() || gridPositionUpdate_.hasExpired(80);
    if (updatePosition) gridPositionUpdate_.start();

    for (int i = 0; i < activeSlotCount_; ++i) {
        if (!slotLoaded_[i] || !decoderStarted_[i]) continue;

        if (sourceLocal_[i] && (decoders_[i].isTerminal() && !decoders_[i].hasQueuedFrames())) {
            sourceClocks_[i].pause();
            decoders_[i].setPlaying(false);
        } else if (sourceLocal_[i] && !sourceClocks_[i].isPlaying()) {
            decoders_[i].setPlaying(false);
        }
        dispatchLocalStep(i);
        // Keep the decoder's tone-map target aligned with the displayed box.
        decoders_[i].setNativePreviewTargetSize(unifiedGridMode_
            ? unifiedGrid_->previewContentSize(i, QSize(slotMedia_[i].width, slotMedia_[i].height))
            : videoGrid_->previewContentSize(i));
        const bool localPlaying = sourceLocal_[i] ? sourceClocks_[i].isPlaying() : masterClock_.isPlaying();
        const QString icon = localPlaying ? QStringLiteral("Ⅱ") : QStringLiteral("▶");
        if (sourcePlayButtons_[i]->text() != icon) sourcePlayButtons_[i]->setText(icon);
        sourceSyncButtons_[i]->setEnabled(sourceLocal_[i]);
        auto* position = sourcePositionSliders_[i];
        if (updatePosition && !position->isSliderDown() && slotMedia_[i].durationSeconds > 0.0) {
            const QSignalBlocker blocked(position);
            const double seconds = currentFrames_[i] ? currentFrames_[i]->timelinePtsUs / 1000000.0 : 0.0;
            position->setValue(qRound(qBound(0.0, seconds / slotMedia_[i].durationSeconds, 1.0) * 100000));
        }
        if (auto* info = sourceInfoLabels_[i]; updatePosition && info && slotMedia_[i].durationSeconds > 0.0) {
            const double duration = slotMedia_[i].durationSeconds;
            const double current = currentFrames_[i]
                ? currentFrames_[i]->timelinePtsUs / 1000000.0 : 0.0;
            const qint64 totalFrames = slotTotalFrames(i);
            const qint64 frameNumber = slotFrameNumber(i);
            QString text = QStringLiteral("%1 / %2")
                .arg(formatClock(current), formatClock(duration));
            if (frameNumber > 0 && totalFrames > 0) {
                text += uiText(" · frame %1 / %2").arg(frameNumber).arg(totalFrames);
            } else if (slotMedia_[i].variableFrameRate) {
                text += QStringLiteral(" · VFR");
            }
            if (info->text() != text) info->setText(text);
        }
        videoGrid_->setPlaybackActive(i, localPlaying);
        videoGrid_->setPlaybackStatus(i, decoders_[i].statusMessage());
    }

    if (stepAnchorPending_) {
        bool referenceDone = referenceSlot_ >= activeSlotCount_
            || !slotHasMedia(referenceSlot_)
            || !forceNextFrame_[referenceSlot_];
        if (referenceDone) stepAnchorPending_ = false;
    }
    dispatchGlobalStep();

    if (playWhenReady_ && !anyStartSeekPending()) {
        beginPlaybackWhenReady();
    }

    if (!masterSeekPending_ && !masterClock_.isPlaying() && masterClock_.duration() > 0.0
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
    updatePixelProbe();
    updateComparisonPreview();
    if (updatePosition || !masterClock_.isPlaying()) {
        timeline_->setCurrentTime(masterClock_.currentTime());
        timeline_->setFrameNumber(slotFrameNumber(referenceSlot_));
        timeline_->setTotalFrames(slotTotalFrames(referenceSlot_));
    }
    if (!masterClock_.isPlaying()) {
        timeline_->setPlaying(false);
    }
    updateDecoderStatus();
}

qint64 MainWindow::slotFrameNumber(int slot) const
{
    if (!slotHasMedia(slot) || slot >= static_cast<int>(currentFrames_.size())) return -1;
    const auto& frame = currentFrames_[slot];
    if (!frame) return -1;
    if (frame->displayOrdinal >= 0) return frame->displayOrdinal + 1;
    const auto& media = slotMedia_[slot];
    if (media.frameRate <= 0.0 || media.variableFrameRate) return -1;
    return qRound64(frame->timelinePtsUs * media.frameRate / 1e6) + 1;
}

qint64 MainWindow::slotTotalFrames(int slot) const
{
    if (!slotHasMedia(slot)) return 0;
    const auto& media = slotMedia_[slot];
    if (media.frameRate <= 0.0 || media.durationSeconds <= 0.0) return 0;
    return qRound64(media.durationSeconds * media.frameRate);
}

double MainWindow::exportSourceOffsetSeconds(int slot) const
{
    return (sourceStartPtsUs_[slot] + sourceOffsetUs_[slot]) / 1e6;
}

double MainWindow::exportEndSeconds() const
{
    return exportEndSecondsForSlots(QVector<int>{referenceSlot_, targetSlot_});
}

double MainWindow::exportEndSecondsForSlots(const QVector<int>& exportSlots) const
{
    double start = 0.0;
    double end = std::numeric_limits<double>::infinity();
    for (const int slot : exportSlots) {
        if (!slotHasMedia(slot)) return 0.0;
        const double offset = exportSourceOffsetSeconds(slot);
        start = qMax(start, -offset);
        const double duration = slotMedia_[slot].durationSeconds;
        if (duration > 0.0) end = qMin(end, duration - offset);
    }
    return std::isfinite(end) && end > start ? end : 0.0;
}

void MainWindow::chooseAndStartExport()
{
    if (sceneSwitchBusy()) return;
    if (exportRunning_) {
        return;
    }
    const bool gridView = compareMode_ == static_cast<int>(CompareMode::Grid);
    QVector<int> exportSlots;
    if (gridView) {
        for (int slot = 0; slot < activeSlotCount_; ++slot) {
            if (slotHasMedia(slot)) {
                exportSlots.append(slot);
            }
        }
        if (exportSlots.isEmpty()) {
            QMessageBox::warning(
                this, uiText("Export comparison"),
                uiText("Load at least one video source before exporting."));
            return;
        }
    } else {
        if (!slotHasMedia(referenceSlot_) || !slotHasMedia(targetSlot_)
            || referenceSlot_ == targetSlot_) {
            QMessageBox::warning(
                this, uiText("Export comparison"),
                uiText("Load a reference and a candidate source before exporting."));
            return;
        }
        exportSlots = QVector<int>{referenceSlot_, targetSlot_};
    }
    const double exportEnd = exportEndSecondsForSlots(exportSlots);
    if (!(exportEnd > 0.0)) {
        QMessageBox::warning(
            this, uiText("Export comparison"),
            uiText("The selected sources have no known overlapping range at their current alignment."));
        return;
    }

    const QFileInfo referenceInfo(slotMedia_[exportSlots.first()].filePath);
    QString suggestedName;
    if (gridView) {
        suggestedName = QStringLiteral("%1_%2way.mp4")
            .arg(referenceInfo.completeBaseName()).arg(exportSlots.size());
    } else {
        const QFileInfo candidateInfo(slotMedia_[targetSlot_].filePath);
        suggestedName = QStringLiteral("%1_vs_%2.mp4")
            .arg(referenceInfo.completeBaseName(), candidateInfo.completeBaseName());
    }
    QString outputPath = QFileDialog::getSaveFileName(
        this,
        uiText("Export comparison as MP4"),
        QDir(referenceInfo.absolutePath()).filePath(suggestedName),
        uiText("MP4 video (*.mp4)"));
    if (outputPath.isEmpty()) {
        return;
    }
    if (!outputPath.endsWith(QStringLiteral(".mp4"), Qt::CaseInsensitive)) {
        outputPath += QStringLiteral(".mp4");
    }

    VideoExportRequest request;
    request.outputPath = outputPath;
    request.startSeconds = 0.0;
    request.endSeconds = exportEnd;
    // The windowed export uses the original source raster instead of the old
    // 1280-pixel preview cap.
    request.maxDimension = 0;
    if (gridView) {
        // Grid export is a recording of the current view: every visible tile,
        // its own zoom/pan transform, the current fit/fill mode, and the
        // largest source resolution and frame rate among the active videos.
        request.gridFill = gridFillMode_;
        request.outputFps = 0.0;
        for (const int slot : exportSlots) {
            request.sources.push_back(VideoExportSource{
                slotMedia_[slot].filePath,
                exportSourceOffsetSeconds(slot),
                activeViewTransform(slot)});
        }
    } else {
        request.referencePath = slotMedia_[referenceSlot_].filePath;
        request.candidatePath = slotMedia_[targetSlot_].filePath;
        request.mode = static_cast<CompareMode>(compareMode_);
        request.wipePosition = wipePosition_;
        request.overlayOpacity = overlayOpacity_;
        // Offline export follows the configured master alignment, not local playheads.
        request.referenceOffsetSeconds = exportSourceOffsetSeconds(referenceSlot_);
        request.candidateOffsetSeconds = exportSourceOffsetSeconds(targetSlot_);
        request.outputFps = slotMedia_[referenceSlot_].frameRate;
        request.referenceView = activeViewTransform(referenceSlot_);
        request.candidateView = activeViewTransform(targetSlot_);
    }
    startExport(request);
}

void MainWindow::startExport(const VideoExportRequest& request)
{
    exportRunning_ = true;
    if (exportButton_) {
        exportButton_->setEnabled(false);
    }
    statusBar()->showMessage(uiText("Exporting comparison video… 0%"));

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
                uiText("Exporting comparison video… %1%").arg(percent));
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
    if (exportButton_) {
        exportButton_->setEnabled(true);
    }

    if (result.ok) {
        statusBar()->showMessage(
            QStringLiteral("Export complete: %1").arg(result.outputPath), 12000);
        QMessageBox::information(
            this, uiText("Export complete"),
            QStringLiteral("%1\n%2 × %3 · %4 fps · %5 frames · %6 s\n%7 · %8-bit%9")
                .arg(result.outputPath)
                .arg(result.width)
                .arg(result.height)
                .arg(result.fps, 0, 'f', 2)
                .arg(result.frameCount)
                .arg(result.durationSeconds, 0, 'f', 2)
                .arg(result.encoderName.isEmpty() ? QStringLiteral("video") : result.encoderName)
                .arg(result.bitDepth)
                .arg(result.usedGpu ? QStringLiteral(" · GPU") : QStringLiteral(" · CPU")));
        return;
    }

    statusBar()->showMessage(
        QStringLiteral("Export failed: %1").arg(result.error), 12000);
    QMessageBox::critical(this, uiText("Export failed"), result.error);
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
