#pragma once

#include "media/decoded_frame.h"
#include "media/display_frame_index.h"
#include "media/hdr_tonemapper.h"
#include "media/media_types.h"
#include "sync/pts_mapper.h"

#include <QString>
#include <QFile>
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

extern "C" {
#include <libavutil/pixfmt.h>
}

struct AVBufferRef;
struct AVCodecContext;
struct AVFormatContext;
struct AVIOContext;
struct AVPacket;
struct SwsContext;
struct AVStream;
struct VcsPlaceboInput;

namespace vcs {

class D3D11Context;

class DecoderSession {
public:
    DecoderSession() = default;
    ~DecoderSession();

    DecoderSession(const DecoderSession&) = delete;
    DecoderSession& operator=(const DecoderSession&) = delete;

    bool start(const MediaMetadata& metadata, D3D11Context* d3d11Context, int activeHighResolutionStreams = 1, int profileSlot = -1);
    void requestStop();
    void stop();
    void setPlaying(bool playing);
    void seek(qint64 timelinePtsUs);
    // Exact display-order seek with a decoder-verified timestamp index and
    // a sequential fallback for unindexed or ambiguous timestamps.
    void seekToFrameIndex(qint64 frameIndex);
    void step(int frameDelta, qint64 currentDisplayedPtsUs);
    void setPreviewRequired(bool required);
    // Controls the native GPU tone-map target only. CPU previews always
    // use source dimensions. This does not enable readback.
    bool setFullResolutionPreview(bool enabled);
    // Native SDR preview target size in physical display pixels. Empty keeps
    // the source raster. Zoomed inspection always requests the source raster so
    // ROI sampling keeps full detail.
    void setNativePreviewTargetSize(QSize size);
    // Normalized source rectangle for a zoomed Vivid preview. The native
    // renderer samples this ROI directly into the normal display-sized target,
    // so zooming does not require a source-sized intermediate texture.
    // A non-positive width clears the rectangle. Returns true when it changed.
    bool setNativePreviewCrop(float x, float y, float width, float height);
    // While paused, retain the raw source frame on produced DecodedFrames so
    // the pixel inspector reads original coded samples, including HDR inputs
    // whose native preview normally releases the decoder surface.
    void setSourceProbeHold(bool hold);
    // High-precision Difference input. Only generated for sources that already
    // need a software preview; adds a 16-bit conversion of the same pixels.
    void setAnalysisPreviewRequired(bool required);
    // 0=auto, 1=bt.2390, 2=bt.2446a, 3=hable, 4=mobius. Applies to the next
    // HDR tone-map graph (existing graph is rebuilt).
    void setHdrToneMapAlgorithm(int algorithm);
    // 0=SDR BT.709 preview, 1=HDR10 PQ (10-bit X2RGB10LE). The HDR10 target is
    // decoded-side only; no HDR swap chain is created yet.
    bool setHdrOutputTarget(int target);

    bool tryTakeFrameForTime(qint64 targetPtsUs, DecodedFramePtr& frame, bool deferRefill = false);
    void notifyFrameConsumed();
    bool tryTakeNextFrame(DecodedFramePtr& frame);

    bool isReady() const;
    bool isPlaying() const;
    bool isTerminal() const;
    bool hasQueuedFrames() const;
    std::size_t queuedFrameCount() const;
    DecodeMode activeMode() const;
    bool proxyRecommended() const;
    QString statusMessage() const;
    QString lastError() const;
    qint64 decodedFrameCount() const;

private:
    enum class ReadResult { Frame, EndOfFile, Error };

    void workerMain();
    bool openInput();
    bool configureBufferedInput(const QString& path);
    void closeInput();
    bool openDecoder(bool hardware);
    void closeDecoder();
    bool seekTo(qint64 timelinePtsUs);
    bool seekToSourcePts(qint64 targetPts);
    bool tryIndexedFrame(qint64 ordinal, DisplayFrameIndex::Landing landing, DecodedFramePtr& selected);
    ReadResult decodeNextFrame(DecodedFramePtr& frame, QString& error);
    bool receiveAvailableFrames(QString& error);
    bool processDecodedFrame(AVFrame* rawFrame, QString& error);
    bool drainToneMapper(QString& error);
    bool frameNeedsToneMapping(const AVFrame* frame) const;
    HdrSourceFormat resolveHdrFormat(const AVFrame* frame) const;
    DecodedFramePtr makeDecodedFrame(
        std::shared_ptr<AVFrame> rawFrame, QString& error, bool toneMapped = false,
        bool nativePreviewOnly = false);
    bool fallbackToSoftware(qint64 resumeAtPtsUs, QString& error);
    void pushFrame(const DecodedFramePtr& frame);
    void clearFrames();
    bool consumeCommands(
        std::optional<qint64>& seekRequest,
        std::optional<qint64>& frameIndexRequest,
        int& stepRequest,
        qint64& stepBasePts);
    void setStatus(const QString& message, const QString& error = QString());
    static AVPixelFormat chooseHardwarePixelFormat(AVCodecContext* codecContext, const AVPixelFormat* formats);

    MediaMetadata metadata_;
    QString decodePath_;
    int activeHighResolutionStreams_ = 1;
    bool selectedProxy_ = false;
    D3D11Context* d3d11Context_ = nullptr;
    VcsPlaceboInput* nativeHdrInput_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> nativeHdrSampleableCopy_;
    int profileSlot_ = -1;
    std::thread worker_;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> ready_{false};
    std::atomic<bool> playing_{false};
    std::atomic<bool> terminal_{false};
    std::atomic<bool> proxyRecommended_{false};
    std::atomic<int> activeModeValue_{static_cast<int>(DecodeMode::Software)};
    std::atomic<qint64> decodedFrameCount_{0};
    std::atomic<qint64> lastDisplayedPtsUs_{-1};
    std::atomic<qint64> lastQueuedPtsUs_{-1};
    std::atomic<bool> previewRequired_{false};
    std::atomic<bool> fullResolutionPreview_{false};
    std::atomic<int> nativePreviewTargetWidth_{0};
    std::atomic<int> nativePreviewTargetHeight_{0};
    // Packed 16-bit normalized x, y, width, height; zero means the full frame.
    std::atomic<quint64> nativePreviewCrop_{0};
    std::atomic<bool> sourceProbeHold_{false};
    std::atomic<bool> analysisPreviewRequired_{false};
    std::atomic<int> toneMapAlgorithm_{1};
    std::atomic<int> hdrOutputTarget_{0};

    mutable std::mutex statusMutex_;
    QString statusMessage_;
    QString lastError_;

    std::mutex commandMutex_;
    std::condition_variable commandCondition_;
    std::optional<qint64> pendingSeekUs_;
    std::optional<qint64> pendingFrameIndex_;
    int pendingStep_ = 0;
    qint64 pendingStepBasePtsUs_ = 0;

    mutable std::mutex frameMutex_;
    std::condition_variable frameCondition_;
    std::deque<DecodedFramePtr> frames_;
    static constexpr std::size_t MaxQueuedFrames = 3;

    AVFormatContext* formatContext_ = nullptr;
    AVIOContext* bufferedIo_ = nullptr;
    QFile mediaFile_;
    AVCodecContext* codecContext_ = nullptr;
    AVPacket* packet_ = nullptr;
    AVStream* videoStream_ = nullptr;
    SwsContext* swsContext_ = nullptr;
    SwsContext* swsAnalysisContext_ = nullptr;
    int videoStreamIndex_ = -1;
    qint64 timestampOriginPts_ = 0;
    std::shared_ptr<AVBufferRef> firstVividMetadata_;
    PtsMapper ptsMapper_;
    qint64 lastSourcePts_ = 0;
    qint64 frameIndex_ = 0;
    qint64 nextDisplayOrdinal_ = 0;
    DisplayFrameIndex displayFrameIndex_;
    bool hasTimestampOrigin_ = false;
    bool demuxEof_ = false;
    bool decoderEofSent_ = false;
    std::deque<DecodedFramePtr> decodedPending_;

    // HDR PQ/HLG -> SDR BT.709 preview tone mapping. One graph per session, used
    // only on the worker thread. SDR sources never construct one.
    std::unique_ptr<HdrToneMapper> toneMapper_;
    bool toneMapActive_ = false;
    bool toneMapDisabled_ = false;
    bool toneMapDrained_ = false;
    qint64 doviMetadataFrameCount_ = 0;
    int doviProfile_ = -1;
    int doviLevel_ = 0;
    int doviCompatibilityId_ = -1;
    bool doviElPresent_ = false;
    qint64 hdr10PlusFrameCount_ = 0;
    qint64 vividFrameCount_ = 0;
    double hdr10PlusPeakNits_ = 0.0;
    double vividTargetPeakNormalized_ = 0.0;
    QString toneMapFailure_;
    int appliedToneMapAlgorithm_ = 1;
    int appliedHdrOutputTarget_ = 0;
};

} // namespace vcs
