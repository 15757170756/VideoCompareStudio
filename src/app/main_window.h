#pragma once

#include "compare/compare_engine.h"
#include "export/video_exporter.h"
#include "render/unified_grid_view.h"
#include "media/decoder_session.h"
#include "media/media_probe.h"
#include "media/media_types.h"
#include "sync/master_clock.h"

#include <QMainWindow>
#include <QByteArray>
#include <QEvent>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QPointF>
#include <QVector>
#include <QStringList>

#include <array>
#include <memory>
#include <optional>

class QTimer;
class QCheckBox;
class QScrollArea;
class QToolButton;
class QLabel;
class QSlider;

namespace vcs {

class D3D11Context;
class MediaPanel;
class VideoGrid;
class TimelineWidget;
class InspectorPanel;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow(
        const QString& ffmpegVersion,
        bool ffmpegReady,
        D3D11Context* d3d11Context,
        QWidget* parent = nullptr);
    ~MainWindow() override;

    // Used by the command line entry point and tests to load sources without
    // driving the Add-videos file dialog.
    void openMediaFiles(const QStringList& paths);
    // Loads one file into a specific zero-based slot, growing the visible layout
    // when needed. Shares the drop-handler code path.
    void openFileInSlot(int slotIndex, const QString& path);
    // Starts master-clock playback once all sources finish their start-frame seek.
    void startPlayback();
    void togglePlayback();
    void resumePlayback();
    void pausePlayback();
    void stepFrames(int delta);
    // Unattended export used by the --export-* command line. Loads both files,
    // waits for the first decoded frame of each, exports, then exits the
    // application with status 0 (success) or 1 (failure).
    // 0=auto/SDR, 2=scRGB, 3=HDR10. Used by --hdr-output and the Color tab.
    void setHdrOutputMode(int mode);
    // Applies a CompareMode value (0=Grid .. 5=Difference) without the combo.
    void setCompareMode(int mode);
    void setStartupCompareTiles(int first, int second);

private slots:
    void addMediaFiles(const QStringList& paths);
    void updateTimeline();
    void onMediaProbeFinished();
    void applyStartFrames(const QVector<qint64>& frameNumbers);
    void onCompareSettingsChanged(int mode, int referenceSlot, int targetSlot,
                                  double wipePosition, double overlayOpacity);
    void onHdrSettingsChanged(int outputMode, int targetPeakNits, int toneMapMode);
    void setComparisonCount(int count);
    void loadFileIntoTile(int slotIndex, const QString& path);
    void chooseAndStartExport();
    void onExportFinished();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildUi();
    void updateABSwapState();
    void selectCompareTile(int slot);
    void updateCompareSelection();
    void refreshMediaViews();
    int gridCadenceAnchor() const;
    void startDecoderForSlot(int slot);
    void openComparisonScene(const QStringList& paths, const QString& name);
    void commitComparisonScene(const QVector<MediaProbeResult>& results);
    void startComparisonScene(const QVector<MediaProbeResult>& results);
    void pollComparisonScene();
    void setSceneTransportEnabled(bool enabled);
    bool sceneSwitchBusy() const { return sceneProbePending_ || sceneFirstFramesPending_; }
    void updatePlaybackDuration();
    void beginPlaybackWhenReady();
    void updateDecoderStatus();
    void recordHdrDecision(int slot, const DecodedFrame& frame);
    void flushHdrDecisions();
    void updateComparisonPreview();
    void updatePreviewRequirements();
    void updateFullResolutionRoi();
    void updatePixelProbe();
    void hidePixelProbe();
    void setPixelProbeHover(bool unified, int slot, const QPointF& position, bool inside);
    void clearPixelProbeHold();
    void applyHdrOutputMode();
    void updateUnifiedTile(int slot, const DecodedFramePtr& frame, bool requestPaint = true);
    void restartPlaybackLoop();
    bool anyStartSeekPending() const;
    void dispatchGlobalStep();
    void dispatchLocalStep(int slot);
    bool slotHasMedia(int slot) const;
    int loadedSourceCount() const;
    void updatePanelVisibility();
    void toggleFullscreen();
    void captureScreenshot();
    void updateSourceOffsetBar();
    void updateFullscreenTransport(bool revealFromClick = false);
    void toggleSourcePlayback(int slot);
    void stepSourceFrame(int slot, int delta, bool repeat);
    void updateGridLayout();
    void updateGridRenderer();
    int appliedSoloTile_ = -2;
    int appliedGridCount_ = -1;
    void setSourceOffset(int slot, int milliseconds);
    void startExport(const VideoExportRequest& request);
    qint64 slotFrameNumber(int slot) const;
    qint64 slotTotalFrames(int slot) const;
    double exportSourceOffsetSeconds(int slot) const;
    double exportEndSeconds() const;
    double exportEndSecondsForSlots(const QVector<int>& exportSlots) const;
    ViewTransform activeViewTransform(int slot) const;

    static constexpr int MaxSources = 8;
        qint64 lastHdrStatusMs_ = 0;
    qint64 lastDifferenceStatsMs_ = 0;
    qint64 lastFpsMs_ = 0;
    QElapsedTimer gridPositionUpdate_;
    QElapsedTimer gridPlaybackTick_;
    qint64 lastFrameCount_ = 0;
    bool fullResolutionRoi_ = false;
    std::array<bool, MaxSources> roiRefreshPending_{};
    // Paused hover pixel inspector. It reads raw decoded samples, never the
    // display preview. CPU cache entries are keyed by the retained AVFrame.
    QLabel* pixelProbeLabel_ = nullptr;
    bool pixelProbeHovered_ = false;
    bool pixelProbeUnified_ = false;
    int pixelProbeSlot_ = -1;
    QPointF pixelProbeLocalPosition_;
    std::array<bool, MaxSources> pixelProbeRefreshPending_{};
    std::array<std::weak_ptr<AVFrame>, MaxSources> pixelProbeCacheSource_;
    std::array<std::shared_ptr<AVFrame>, MaxSources> pixelProbeCacheCpu_;
    bool pixelProbeHoldActive_ = false;

    D3D11Context* d3d11Context_ = nullptr;
    MediaPanel* mediaPanel_ = nullptr;
    VideoGrid* videoGrid_ = nullptr;
    TimelineWidget* timeline_ = nullptr;
    InspectorPanel* inspector_ = nullptr;
    QScrollArea* inspectorScroll_ = nullptr;
    QWidget* topBar_ = nullptr;
    QToolButton* mediaToggle_ = nullptr;
    QToolButton* inspectorToggle_ = nullptr;
    QWidget* inspectorRail_ = nullptr;
    QToolButton* timelineToggle_ = nullptr;
    QToolButton* fullscreenToggle_ = nullptr;
    QToolButton* infoToggle_ = nullptr;
    QLabel* readoutLabel_ = nullptr;
    QLabel* hdrStatusLabel_ = nullptr;
    QLabel* fpsLabel_ = nullptr;
    UnifiedGridView* unifiedGrid_ = nullptr;
    bool unifiedGridMode_ = false;
    bool abSwapUnified_ = false;
    bool abPreviewPersistent_ = false;
    bool loopPlayback_ = true;
    void seekLocalSource(int slot, double seconds);
    void enterLocalSource(int slot);
    QWidget* sourceOffsetBar_ = nullptr;
    QWidget* sourceTopBar_ = nullptr;
    QWidget* fullscreenTransport_ = nullptr;
    QCheckBox* fullscreenLinkViews_ = nullptr;
    QTimer* fullscreenTransportTimer_ = nullptr;
    QToolButton* fullscreenBack_ = nullptr;
    QToolButton* fullscreenPlay_ = nullptr;
    QToolButton* fullscreenNext_ = nullptr;
    QLabel* fullscreenFrameNumber_ = nullptr;
    int fullscreenTransportSlot_ = -1;
    int fullscreenStepSlot_ = -1;
    QElapsedTimer fullscreenTransportReveal_;
    int transportLayoutCount_ = 0;
    std::array<MasterClock, MaxSources> sourceClocks_{};
    std::array<bool, MaxSources> sourceLocal_{};
    std::array<int, MaxSources> deferredLocalStep_{};
    std::array<QSlider*, MaxSources> sourcePositionSliders_{};
    std::array<QLabel*, MaxSources> sourceInfoLabels_{};
    std::array<QToolButton*, MaxSources> sourcePlayButtons_{};
    std::array<QToolButton*, MaxSources> sourceSyncButtons_{};
    std::array<QWidget*, MaxSources> sourceOffsetCells_{};
    std::array<qint64, MaxSources> sourceOffsetUs_{};
    bool mediaPanelEnabled_ = true;
    bool inspectorEnabled_ = false;
    bool timelineEnabled_ = true;
    bool fullscreenMode_ = false;
    bool gridFillMode_ = false;

    // Per-slot source model. Slots can be filled out of order by dragging a file
    // onto a specific tile; only the first activeSlotCount_ slots are visible.
    std::array<MediaMetadata, MaxSources> slotMedia_{};
    std::array<bool, MaxSources> slotLoaded_{};
    int activeSlotCount_ = 2;
    QVector<int> pendingProbeSlots_;
    QVector<QPair<int, QString>> queuedSlotLoads_;
    bool sceneProbePending_ = false;
    bool sceneFirstFramesPending_ = false;
    bool sceneResumePlayback_ = false;
    bool masterSeekPending_ = false;
    QString pendingSceneName_;
    QString pendingSceneWarning_;
    QStringList pendingScenePaths_;
    QElapsedTimer sceneFirstFrameWait_;
    QElapsedTimer sceneSwitchWait_;
    QElapsedTimer sceneWarmupWait_;
    std::array<DecodedFramePtr, MaxSources> sceneFirstFrames_{};
    std::array<bool, MaxSources> scenePreviewRetried_{};

    MasterClock masterClock_;
    std::array<DecoderSession, MaxSources> decoders_;
    std::array<DecodedFramePtr, MaxSources> currentFrames_{};
    std::array<qint64, MaxSources> sourceStartPtsUs_{};
    std::array<bool, MaxSources> decoderStarted_{};
    std::array<bool, MaxSources> sourceStartPending_{};
    std::array<bool, MaxSources> forceNextFrame_{};
    std::array<qint64, MaxSources> requestedStartFrames_{};

    QTimer* uiTimer_ = nullptr;
    QByteArray hdrTraceBatch_;
    QFuture<void> hdrTraceWrite_;
    QElapsedTimer hdrTraceAge_;
    unsigned hdrTraceDropped_ = 0;
    QFutureWatcher<QVector<MediaProbeResult>>* probeWatcher_ = nullptr;
    QFutureWatcher<void>* sceneStopWatcher_ = nullptr;
    SceneMediaProbe sceneMediaProbe_;
    QFutureWatcher<VideoExportResult>* exportWatcher_ = nullptr;
    QToolButton* exportButton_ = nullptr;
    QToolButton* screenshotButton_ = nullptr;
    bool exportRunning_ = false;

    bool playWhenReady_ = false;
    QElapsedTimer playbackWarmup_;
    bool autoPlayRequested_ = false;
    bool stepAnchorPending_ = false;
    int deferredGlobalStep_ = 0;
    bool abFlickerEnabled_ = true;
    bool shiftHeld_ = false;
    int compareMode_ = static_cast<int>(CompareMode::Grid);
    int referenceSlot_ = 0;
    std::array<int, 2> clickedCompareSlots_{-1, -1};
    std::optional<std::array<int, 2>> startupCompareTiles_;
    int targetSlot_ = 1;
    double wipePosition_ = 0.5;
    double overlayOpacity_ = 0.5;
    int hdrOutputMode_ = 0;
    int effectiveHdrOutputMode_ = 0;
    quintptr hdrMonitor_ = 0;
    bool hdrSwapChainRejected_ = false;
    bool hdrMonitorEnabled_ = false;
    bool windowDisplayHdrEnabled(quintptr* monitorId = nullptr, QString* displayInfo = nullptr) const;
    int hdrOutputRequest() const;
    int hdrTargetPeakNits_ = 600;
    int hdrToneMapMode_ = 0;
    qint64 lastCompareReferenceImageKey_ = -1;
    qint64 lastCompareTargetImageKey_ = -1;
    int lastCompareMode_ = -1;
    bool lastCompareHighDepth_ = false;
    bool lastBlinkState_ = false;
    bool hasLastCompareViews_ = false;
    ViewTransform lastCompareReferenceView_;
    ViewTransform lastCompareTargetView_;
    QString lastDecoderStatus_;
};

} // namespace vcs
