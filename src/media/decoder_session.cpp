#include "media/decoder_session.h"
#include "hdr/metadata/hdr_metadata.h"

#include "media/decode_planner.h"
#include "render/d3d11_context.h"
#include "render/playback_trace.h"

#include <QElapsedTimer>
#include <QFileInfo>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace vcs {
namespace {

constexpr int ReferenceSdrToneMap = 5;

quint64 packNativePreviewCrop(float x, float y, float width, float height)
{
    if (!(width > 0.0f && height > 0.0f)) return 0;
    const float left = qBound(0.0f, x, 1.0f);
    const float top = qBound(0.0f, y, 1.0f);
    const float right = qBound(left, left + width, 1.0f);
    const float bottom = qBound(top, top + height, 1.0f);
    if (!(right > left && bottom > top)) return 0;
    if (left <= 0.0f && top <= 0.0f && right >= 1.0f && bottom >= 1.0f) return 0;
    const auto encode = [](float value) {
        return static_cast<quint64>(qRound(qBound(0.0f, value, 1.0f) * 65535.0f));
    };
    return encode(left) | (encode(top) << 16) | (encode(right - left) << 32)
        | (encode(bottom - top) << 48);
}

QString toneMapAlgorithmName(int algorithm)
{
    switch (algorithm) {
    case 0: return QStringLiteral("auto");
    case 2:
    case VCS_HDR_TONE_P84_SDR:
    case VCS_HDR_TONE_HLG_SDR: return QStringLiteral("bt.2446a");
    case 3: return QStringLiteral("hable");
    case 4: return QStringLiteral("mobius");
    default: return QStringLiteral("bt.2390");
    }
}

QString ffmpegErrorString(int errorCode)
{
    char buffer[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(errorCode, buffer, sizeof(buffer));
    return QString::fromLocal8Bit(buffer);
}

std::shared_ptr<AVFrame> ownFrame(AVFrame* frame)
{
    return std::shared_ptr<AVFrame>(frame, [](AVFrame* value) {
        if (value) {
            av_frame_free(&value);
        }
    });
}

} // namespace

DecoderSession::~DecoderSession()
{
    stop();
}

bool DecoderSession::start(
    const MediaMetadata& metadata, D3D11Context* d3d11Context, int activeHighResolutionStreams, int profileSlot)
{
    stop();
    profileSlot_ = profileSlot;
    metadata_ = metadata;
    decodePath_ = metadata.filePath;
    activeHighResolutionStreams_ = qMax(1, activeHighResolutionStreams);
    selectedProxy_ = false;
    d3d11Context_ = d3d11Context;
    stopRequested_.store(false);
    ready_.store(false);
    playing_.store(false);
    terminal_.store(false);
    proxyRecommended_.store(false);
    decodedFrameCount_.store(0);
    lastDisplayedPtsUs_.store(-1);
    lastQueuedPtsUs_.store(-1);
    activeModeValue_.store(static_cast<int>(DecodeMode::Software));
    timestampOriginPts_ = 0;
    firstVividMetadata_.reset();
    lastSourcePts_ = 0;
    frameIndex_ = 0;
    nextDisplayOrdinal_ = 0;
    displayFrameIndex_ = DisplayFrameIndex{};
    hasTimestampOrigin_ = false;
    demuxEof_ = false;
    decoderEofSent_ = false;
    if (toneMapper_) {
        toneMapper_->reset();
        toneMapper_.reset();
    }
    toneMapActive_ = false;
    toneMapDisabled_ = false;
    toneMapDrained_ = false;
    doviMetadataFrameCount_ = 0;
    doviProfile_ = -1;
    doviLevel_ = 0;
    doviCompatibilityId_ = -1;
    doviElPresent_ = false;
    hdr10PlusFrameCount_ = 0;
    vividFrameCount_ = 0;
    toneMapFailure_.clear();
    decodedPending_.clear();
    clearFrames();
    {
        std::lock_guard lock(commandMutex_);
        pendingSeekUs_.reset();
        pendingFrameIndex_.reset();
        pendingStep_ = 0;
        pendingStepBasePtsUs_ = 0;
    }
    {
        std::lock_guard lock(statusMutex_);
        statusMessage_.clear();
        lastError_.clear();
    }
    setStatus(QStringLiteral("Opening %1…").arg(metadata.fileName));
    worker_ = std::thread(&DecoderSession::workerMain, this);
    return true;
}

void DecoderSession::requestStop()
{
    stopRequested_.store(true);
    playing_.store(false);
    commandCondition_.notify_all();
    frameCondition_.notify_all();
}

void DecoderSession::stop()
{
    requestStop();
    if (worker_.joinable()) {
        worker_.join();
    }
    closeDecoder();
    if (packet_) {
        av_packet_free(&packet_);
    }
    closeInput();
    if (swsContext_) {
        sws_freeContext(swsContext_);
        swsContext_ = nullptr;
    }
    if (swsAnalysisContext_) {
        sws_freeContext(swsAnalysisContext_);
        swsAnalysisContext_ = nullptr;
    }
    videoStream_ = nullptr;
    videoStreamIndex_ = -1;
    if (toneMapper_) {
        toneMapper_->reset();
        toneMapper_.reset();
    }
    toneMapActive_ = false;
    ready_.store(false);
    terminal_.store(true);
    clearFrames();
}

void DecoderSession::setPlaying(bool playing)
{
    playing_.store(playing);
    commandCondition_.notify_all();
}

void DecoderSession::seek(qint64 timelinePtsUs)
{
    terminal_.store(false);
    {
        std::lock_guard lock(commandMutex_);
        pendingSeekUs_ = qMax<qint64>(0, timelinePtsUs);
        pendingFrameIndex_.reset();
        pendingStep_ = 0;
    }
    clearFrames();
    commandCondition_.notify_all();
}

void DecoderSession::seekToFrameIndex(qint64 frameIndex)
{
    playing_.store(false);
    terminal_.store(false);
    {
        std::lock_guard lock(commandMutex_);
        pendingFrameIndex_ = qMax<qint64>(0, frameIndex);
        pendingSeekUs_.reset();
        pendingStep_ = 0;
    }
    clearFrames();
    commandCondition_.notify_all();
}

void DecoderSession::setPreviewRequired(bool required)
{
    previewRequired_.store(required);
}

bool DecoderSession::setFullResolutionPreview(bool enabled)
{
    return fullResolutionPreview_.exchange(enabled) != enabled;
}

void DecoderSession::setAnalysisPreviewRequired(bool required)
{
    analysisPreviewRequired_.store(required);
}

void DecoderSession::setHdrToneMapAlgorithm(int algorithm)
{
    toneMapAlgorithm_.store(qBound(0, algorithm, ReferenceSdrToneMap));
}

void DecoderSession::setNativePreviewTargetSize(QSize size)
{
    const int w = qBound(0, size.width(), 8192);
    const int h = qBound(0, size.height(), 8192);
    nativePreviewTargetWidth_.store(w < 2 || h < 2 ? 0 : w);
    nativePreviewTargetHeight_.store(w < 2 || h < 2 ? 0 : h);
}

bool DecoderSession::setNativePreviewCrop(float x, float y, float width, float height)
{
    const quint64 packed = packNativePreviewCrop(x, y, width, height);
    return nativePreviewCrop_.exchange(packed) != packed;
}

void DecoderSession::setSourceProbeHold(bool hold)
{
    sourceProbeHold_.store(hold);
}

bool DecoderSession::setHdrOutputTarget(int target)
{
    target = qBound(0, target, 1);
    return hdrOutputTarget_.exchange(target) != target;
}

void DecoderSession::step(int frameDelta, qint64 currentDisplayedPtsUs)
{
    if (frameDelta == 0) {
        return;
    }
    terminal_.store(false);
    {
        std::lock_guard lock(commandMutex_);
        pendingStep_ = frameDelta > 0 ? 1 : -1;
        pendingStepBasePtsUs_ = qMax<qint64>(0, currentDisplayedPtsUs);
        pendingSeekUs_.reset();
        pendingFrameIndex_.reset();
    }
    playing_.store(false);
    clearFrames();
    commandCondition_.notify_all();
}

bool DecoderSession::tryTakeFrameForTime(qint64 targetPtsUs, DecodedFramePtr& frame, bool deferRefill)
{
    std::lock_guard lock(frameMutex_);
    if (frames_.empty()) {
        return false;
    }

    while (frames_.size() >= 2 && frames_[1]->timelinePtsUs <= targetPtsUs) {
        static const bool trace = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") == 1;
        profile::count(profile::queueDrops, profileSlot_);
        if (frames_.front()->nativeSdrPreview) profile::count(profile::mappedDrops, profileSlot_);
        if (trace) qInfo("VCS_QUEUE_DROP %lld", static_cast<long long>(frames_.front()->timelinePtsUs));
        frames_.pop_front();
    }

    if (!frames_.empty() && frames_.front()->timelinePtsUs <= targetPtsUs) {
        profile::count(profile::taken, profileSlot_);
        frame = frames_.front();
        frames_.pop_front();
        lastDisplayedPtsUs_.store(frame->timelinePtsUs);
        if (!deferRefill) notifyFrameConsumed();
        return true;
    }
    return false;
}

void DecoderSession::notifyFrameConsumed()
{
    frameCondition_.notify_all();
}

bool DecoderSession::tryTakeNextFrame(DecodedFramePtr& frame)
{
    std::lock_guard lock(frameMutex_);
    if (frames_.empty()) {
        return false;
    }
    frame = frames_.front();
    frames_.pop_front();
    lastDisplayedPtsUs_.store(frame->timelinePtsUs);
    frameCondition_.notify_all();
    return true;
}

bool DecoderSession::isReady() const
{
    return ready_.load();
}

bool DecoderSession::isPlaying() const
{
    return playing_.load();
}

bool DecoderSession::isTerminal() const
{
    return terminal_.load();
}

bool DecoderSession::hasQueuedFrames() const
{
    return queuedFrameCount() != 0;
}

std::size_t DecoderSession::queuedFrameCount() const
{
    std::lock_guard lock(frameMutex_);
    return frames_.size();
}

DecodeMode DecoderSession::activeMode() const
{
    return static_cast<DecodeMode>(activeModeValue_.load());
}

bool DecoderSession::proxyRecommended() const
{
    return proxyRecommended_.load();
}

QString DecoderSession::statusMessage() const
{
    std::lock_guard lock(statusMutex_);
    if (lastError_.isEmpty()) {
        return statusMessage_;
    }
    return statusMessage_ + QStringLiteral(" — ") + lastError_;
}

QString DecoderSession::lastError() const
{
    std::lock_guard lock(statusMutex_);
    return lastError_;
}

qint64 DecoderSession::decodedFrameCount() const
{
    return decodedFrameCount_.load();
}

void DecoderSession::setStatus(const QString& message, const QString& error)
{
    std::lock_guard lock(statusMutex_);
    statusMessage_ = message;
    lastError_ = error;
}

bool DecoderSession::configureBufferedInput(const QString& path)
{
    constexpr int bufferSize = 1024 * 1024;
    mediaFile_.setFileName(path);
    if (!mediaFile_.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) return false;
    auto* buffer = static_cast<unsigned char*>(av_malloc(bufferSize));
    if (!buffer) {
        mediaFile_.close();
        return false;
    }
    bufferedIo_ = avio_alloc_context(buffer, bufferSize, 0, this,
        [](void* opaque, uint8_t* destination, int size) -> int {
            auto& session = *static_cast<DecoderSession*>(opaque);
            if (session.stopRequested_.load()) return AVERROR_EXIT;
            const qint64 count = session.mediaFile_.read(reinterpret_cast<char*>(destination), size);
            if (count < 0) return AVERROR(EIO);
            return count == 0 ? AVERROR_EOF : static_cast<int>(count);
        }, nullptr,
        [](void* opaque, int64_t offset, int whence) -> int64_t {
            auto& file = static_cast<DecoderSession*>(opaque)->mediaFile_;
            const int origin = whence & ~AVSEEK_FORCE;
            if (origin == AVSEEK_SIZE) return file.size();
            qint64 base = 0;
            switch (origin) {
            case SEEK_SET: break;
            case SEEK_CUR: base = file.pos(); break;
            case SEEK_END: base = file.size(); break;
            default: return AVERROR(EINVAL);
            }
            if (base < 0 || offset < -base || offset > std::numeric_limits<qint64>::max() - base) {
                return AVERROR(EINVAL);
            }
            const qint64 target = base + offset;
            return file.seek(target) ? target : AVERROR(EIO);
        });
    if (!bufferedIo_) {
        av_free(buffer);
        mediaFile_.close();
        return false;
    }
    formatContext_->pb = bufferedIo_;
    formatContext_->flags |= AVFMT_FLAG_CUSTOM_IO;
    return true;
}

void DecoderSession::closeInput()
{
    avformat_close_input(&formatContext_);
    if (bufferedIo_) {
        av_freep(&bufferedIo_->buffer);
        avio_context_free(&bufferedIo_);
    }
    if (mediaFile_.isOpen()) mediaFile_.close();
}

bool DecoderSession::openInput()
{
    const QFileInfo input(decodePath_.isEmpty() ? metadata_.filePath : decodePath_);
    const QString path = input.absoluteFilePath();
    const QByteArray encodedPath = path.toUtf8();
    const auto open = [&](bool buffered) {
        formatContext_ = avformat_alloc_context();
        if (!formatContext_) return AVERROR(ENOMEM);
        formatContext_->interrupt_callback = {[](void* opaque) -> int {
            return static_cast<DecoderSession*>(opaque)->stopRequested_.load();
        }, this};
        if (buffered) configureBufferedInput(path);
        const int result = avformat_open_input(&formatContext_, encodedPath.constData(), nullptr, nullptr);
        return result < 0 ? result : avformat_find_stream_info(formatContext_, nullptr);
    };
    const QString suffix = input.suffix().toLower();
    // A larger compressed-input buffer reduces small interleaved reads when
    // several UHD clips share a disk. The decoded-frame queue is unchanged.
    const bool buffered = activeHighResolutionStreams_ >= 4
        && metadata_.width >= 3840 && metadata_.height >= 2160
        && (suffix == "mp4" || suffix == "mov" || suffix == "m4v")
        && input.isFile() && !path.startsWith(QStringLiteral("//"));
    int result = open(buffered);
    if (result < 0 && bufferedIo_ && !stopRequested_.load()) {
        closeInput();
        result = open(false);
    }
    if (result < 0) {
        setStatus(QStringLiteral("Cannot open media"), ffmpegErrorString(result));
        return false;
    }

    videoStreamIndex_ = av_find_best_stream(
        formatContext_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoStreamIndex_ < 0) {
        setStatus(QStringLiteral("No video stream found"), ffmpegErrorString(videoStreamIndex_));
        return false;
    }

    videoStream_ = formatContext_->streams[videoStreamIndex_];
    doviProfile_ = -1;
    doviLevel_ = 0;
    doviCompatibilityId_ = -1;
    doviElPresent_ = false;
    if (videoStream_->codecpar) {
        const AVCodecParameters* parameters = videoStream_->codecpar;
        for (int i = 0; i < parameters->nb_coded_side_data; ++i) {
            const AVPacketSideData& side = parameters->coded_side_data[i];
            if (side.type == AV_PKT_DATA_DOVI_CONF
                && side.size >= sizeof(AVDOVIDecoderConfigurationRecord)) {
                const auto* record =
                    reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(side.data);
                doviProfile_ = record->dv_profile;
                doviLevel_ = record->dv_level;
                doviCompatibilityId_ = record->dv_bl_signal_compatibility_id;
                doviElPresent_ = record->el_present_flag != 0;
                break;
            }
        }
    }
    packet_ = av_packet_alloc();
    if (!packet_) {
        setStatus(QStringLiteral("Cannot allocate FFmpeg packet"), QStringLiteral("av_packet_alloc failed"));
        return false;
    }
    return true;
}

bool DecoderSession::openDecoder(bool hardware)
{
    closeDecoder();
    // A decoder reopen (hardware -> software fallback) can change the emitted
    // pixel format, so the filter graph is rebuilt on the next HDR frame.
    if (toneMapper_) {
        toneMapper_->reset();
        toneMapper_.reset();
    }
    toneMapActive_ = false;
    toneMapDrained_ = false;
    const AVCodecParameters* parameters = videoStream_->codecpar;
    const AVCodec* decoder = avcodec_find_decoder(parameters->codec_id);
    if (!decoder) {
        setStatus(QStringLiteral("No decoder for %1").arg(metadata_.codecName),
                  QStringLiteral("avcodec_find_decoder returned null"));
        return false;
    }

    codecContext_ = avcodec_alloc_context3(decoder);
    if (!codecContext_) {
        setStatus(QStringLiteral("Cannot allocate decoder"), QStringLiteral("avcodec_alloc_context3 failed"));
        return false;
    }

    int result = avcodec_parameters_to_context(codecContext_, parameters);
    if (result < 0) {
        setStatus(QStringLiteral("Cannot configure decoder"), ffmpegErrorString(result));
        closeDecoder();
        return false;
    }
    codecContext_->pkt_timebase = videoStream_->time_base;

    if (hardware) {
        if (!d3d11Context_ || !d3d11Context_->ffmpegHardwareDeviceContext()) {
            closeDecoder();
            return false;
        }
        codecContext_->get_format = &DecoderSession::chooseHardwarePixelFormat;
        codecContext_->hw_device_ctx = av_buffer_ref(d3d11Context_->ffmpegHardwareDeviceContext());
        // FFmpeg already reserves the codec's reference frames. Add only the
        // display queue, current frame, and two presentation/seek handoffs.
        codecContext_->extra_hw_frames = static_cast<int>(MaxQueuedFrames) + 3;
        if (!codecContext_->hw_device_ctx) {
            closeDecoder();
            return false;
        }
    } else {
        codecContext_->thread_count = 0;
        codecContext_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    }

    result = avcodec_open2(codecContext_, decoder, nullptr);
    if (result < 0) {
        setStatus(hardware ? QStringLiteral("D3D11VA decoder open failed; retrying software")
                           : QStringLiteral("Software decoder open failed"),
                  ffmpegErrorString(result));
        closeDecoder();
        return false;
    }

    activeModeValue_.store(static_cast<int>(hardware
        ? DecodeMode::HardwareD3D11VA : DecodeMode::Software));
    if (tracePlaybackStages()) {
        qInfo().noquote() << "VCS_DECODER" << (hardware ? "d3d11va_requested" : "software")
            << metadata_.codecName << metadata_.width << metadata_.height << metadata_.frameRate;
    }
    demuxEof_ = false;
    decoderEofSent_ = false;
    decodedPending_.clear();
    return true;
}

void DecoderSession::closeDecoder()
{
    if (nativeHdrInput_) d3d11Context_->releaseNativeHdrInput(nativeHdrInput_);
    nativeHdrSampleableCopy_.Reset();
    if (codecContext_) {
        avcodec_free_context(&codecContext_);
    }
}

bool DecoderSession::seekTo(qint64 timelinePtsUs)
{
    return hasTimestampOrigin_ && seekToSourcePts(ptsMapper_.toSourcePts(timelinePtsUs));
}

bool DecoderSession::seekToSourcePts(qint64 targetPts)
{
    if (!formatContext_ || !videoStream_ || !codecContext_ || !hasTimestampOrigin_) {
        return false;
    }
    const int result = avformat_seek_file(
        formatContext_, videoStreamIndex_, std::numeric_limits<qint64>::min(),
        targetPts, targetPts, AVSEEK_FLAG_BACKWARD);
    if (result < 0) {
        setStatus(QStringLiteral("Seek failed"), ffmpegErrorString(result));
        return false;
    }

    nextDisplayOrdinal_ = targetPts == timestampOriginPts_ ? 0 : -1;
    avcodec_flush_buffers(codecContext_);
    avformat_flush(formatContext_);
    av_packet_unref(packet_);
    decodedPending_.clear();
    // A backward seek invalidates libplacebo's timestamp queue; the tone mapper
    // rebuilds its graph on the next frame. Forward seeks only drop in-flight
    // inputs.
    if (toneMapper_) {
        toneMapper_->prepareForSeek(targetPts);
    }
    toneMapDrained_ = false;
    demuxEof_ = false;
    decoderEofSent_ = false;
    return true;
}

bool DecoderSession::tryIndexedFrame(
    qint64 ordinal, DisplayFrameIndex::Landing landing, DecodedFramePtr& selected)
{
    if (!seekToSourcePts(landing.targetPts)) return false;

    QString error;
    DecodedFramePtr candidate;
    while (decodeNextFrame(candidate, error) == ReadResult::Frame) {
        if (candidate->synthesizedTimestamp) return false;
        if (candidate->sourcePts < landing.targetPts) continue;
        if (candidate->sourcePts != landing.targetPts) return false;

        DecodedFramePtr next;
        if (decodeNextFrame(next, error) != ReadResult::Frame
            || next->synthesizedTimestamp || next->sourcePts != landing.nextPts) {
            return false;
        }
        candidate->decodeOrdinal = ordinal;
        candidate->displayOrdinal = ordinal;
        next->displayOrdinal = ordinal + 1;
        // The target and successor verified the landing. Continue absolute
        // numbering for already buffered filter output and subsequent frames.
        nextDisplayOrdinal_ = ordinal + 2;
        for (auto& pending : decodedPending_) {
            pending->displayOrdinal = nextDisplayOrdinal_++;
            displayFrameIndex_.observe(pending->displayOrdinal, pending->sourcePts,
                                       pending->synthesizedTimestamp);
        }
        // Return the lookahead to the decoder; playback still sees every frame.
        decodedPending_.push_front(std::move(next));
        selected = std::move(candidate);
        return true;
    }
    return false;
}

AVPixelFormat DecoderSession::chooseHardwarePixelFormat(
    AVCodecContext*, const AVPixelFormat* formats)
{
    for (const AVPixelFormat* format = formats; *format != AV_PIX_FMT_NONE; ++format) {
        if (*format == AV_PIX_FMT_D3D11) {
            return *format;
        }
    }
    return AV_PIX_FMT_NONE;
}

DecodedFramePtr DecoderSession::makeDecodedFrame(
    std::shared_ptr<AVFrame> rawFrame, QString& error, bool toneMapped, bool nativePreviewOnly)
{
    if (!rawFrame) {
        return {};
    }
    AVFrame* frame = rawFrame.get();
    if (doviProfile_ == 5 && !toneMapped) {
        error = QStringLiteral("Dolby Vision Profile 5 requires RPU tone mapping; no compatible base preview.");
        return {};
    }

    auto result = std::make_shared<DecodedFrame>();
    result->nativeFrame = std::move(rawFrame);
    if (!toneMapped || nativePreviewOnly) {
        result->sourceColor = extractHdrFrameMetadata(frame);
    }
    result->width = frame->width;
    result->height = frame->height;
    result->pixelFormat = frame->format;
    result->hardwareFrame = frame->format == AV_PIX_FMT_D3D11;
    result->toneMapped = toneMapped;
    result->toneMappedHdr10 = toneMapped && frame->format == AV_PIX_FMT_X2RGB10LE;

    qint64 sourcePts = frame->best_effort_timestamp;
    if (sourcePts == AV_NOPTS_VALUE) {
        sourcePts = frame->pts;
    }
    if (sourcePts == AV_NOPTS_VALUE) {
        result->synthesizedTimestamp = true;
        qint64 stepTicks = 0;
        if (metadata_.frameRate > 0.0 && videoStream_->time_base.num > 0) {
            const AVRational frameRate = av_d2q(metadata_.frameRate, 1000000);
            stepTicks = av_rescale_q(1, av_inv_q(frameRate), videoStream_->time_base);
        }
        if (stepTicks <= 0) {
            stepTicks = 1;
        }
        sourcePts = hasTimestampOrigin_ ? lastSourcePts_ + stepTicks
                                        : (videoStream_->start_time != AV_NOPTS_VALUE
                                               ? videoStream_->start_time : 0);
    }

    if (!hasTimestampOrigin_) {
        timestampOriginPts_ = sourcePts;
        ptsMapper_.configure(timestampOriginPts_, videoStream_->time_base.num, videoStream_->time_base.den);
        hasTimestampOrigin_ = true;
    }
    lastSourcePts_ = sourcePts;
    result->sourcePts = sourcePts;
    result->timelinePtsUs = ptsMapper_.toTimelineUs(sourcePts);
    result->timelinePtsUs = qMax<qint64>(0, result->timelinePtsUs);
    // Frames before the first displayable source timestamp can appear when
    // seeking to a preceding keyframe. They are decoder preroll, not user frames.
    result->decodeOrdinal = sourcePts < timestampOriginPts_ ? -1 : frameIndex_++;
    if (result->decodeOrdinal >= 0) {
        if (nextDisplayOrdinal_ == 0 && sourcePts != timestampOriginPts_) nextDisplayOrdinal_ = -1;
        if (nextDisplayOrdinal_ >= 0) {
            result->displayOrdinal = nextDisplayOrdinal_++;
            displayFrameIndex_.observe(result->displayOrdinal, sourcePts, result->synthesizedTimestamp);
        } else if (!result->synthesizedTimestamp) {
            result->displayOrdinal = displayFrameIndex_.ordinalForPts(sourcePts).value_or(-1);
        }
    }


    // A packed PQ frame is not an SDR QImage, even if swscale can unpack it.
    if (!nativePreviewOnly && !result->toneMappedHdr10 && (!result->hardwareFrame || previewRequired_.load())) {
        AVFrame* transferredFrame = nullptr;
        const AVFrame* previewSource = frame;
        if (result->hardwareFrame) {
            profile::count(profile::transferAttempts);
            transferredFrame = av_frame_alloc();
            if (!transferredFrame
                || av_hwframe_transfer_data(transferredFrame, frame, 0) < 0) {
                if (transferredFrame) {
                    av_frame_free(&transferredFrame);
                }
                // Native D3D11 frame remains valid for zero-copy presentation.
                // A preview is optional and only required by CPU compare modes.
                previewSource = nullptr;
            } else {
                previewSource = transferredFrame;
            }
        }

        if (previewSource) {
            const auto sourceFormat = static_cast<AVPixelFormat>(previewSource->format);
            // Only the renderer fits pixels to a viewport.
            const int previewWidth = previewSource->width;
            const int previewHeight = previewSource->height;
            swsContext_ = sws_getCachedContext(
                swsContext_, previewSource->width, previewSource->height, sourceFormat,
                previewWidth, previewHeight, AV_PIX_FMT_BGRA,
                SWS_BICUBIC | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
            if (!swsContext_) {
                if (transferredFrame) av_frame_free(&transferredFrame);
                error = QStringLiteral("sws_getCachedContext failed for %1x%2 format %3")
                    .arg(previewSource->width).arg(previewSource->height).arg(previewSource->format);
                return {};
            }

            int swsColorSpace = previewSource->width >= 1280 ? SWS_CS_ITU709 : SWS_CS_ITU601;
            if (previewSource->colorspace == AVCOL_SPC_BT709) {
                swsColorSpace = SWS_CS_ITU709;
            } else if (previewSource->colorspace == AVCOL_SPC_BT2020_NCL
                       || previewSource->colorspace == AVCOL_SPC_BT2020_CL) {
                swsColorSpace = SWS_CS_BT2020;
            }
            const int* coefficients = sws_getCoefficients(swsColorSpace);
            // libplacebo emits full-range RGB even though the SDR output is
            // tagged tv/limited. Treating RGB as limited here would stretch the
            // tone-mapped preview and wash out the image.
            const AVPixFmtDescriptor* sourceDescriptor = av_pix_fmt_desc_get(sourceFormat);
            const bool sourceIsRgb = sourceDescriptor
                && (sourceDescriptor->flags & AV_PIX_FMT_FLAG_RGB) != 0;
            const int sourceRange =
                (sourceIsRgb || previewSource->color_range == AVCOL_RANGE_JPEG) ? 1 : 0;
            sws_setColorspaceDetails(
                swsContext_, coefficients, sourceRange, coefficients, 1,
                0, 1 << 16, 1 << 16);

            QImage preview(previewWidth, previewHeight, QImage::Format_ARGB32);
            if (preview.isNull()) {
                if (transferredFrame) av_frame_free(&transferredFrame);
                error = QStringLiteral("Could not allocate preview image.");
                return {};
            }
            uint8_t* destination[4] = { preview.bits(), nullptr, nullptr, nullptr };
            int destinationStride[4] = { static_cast<int>(preview.bytesPerLine()), 0, 0, 0 };
            const int scaledRows = sws_scale(
                swsContext_, previewSource->data, previewSource->linesize, 0, previewSource->height,
                destination, destinationStride);
            if (scaledRows == previewHeight) {
                result->softwarePreview = std::move(preview);
                // 16-bit analysis preview for high-precision Difference. This is
                // true source depth only when the frame was not tone-mapped; an
                // HDR frame has already passed through an 8-bit SDR filter.
                if (analysisPreviewRequired_.load() && !toneMapped) {
                    swsAnalysisContext_ = sws_getCachedContext(
                        swsAnalysisContext_, previewSource->width, previewSource->height,
                        sourceFormat, previewWidth, previewHeight, AV_PIX_FMT_RGBA64LE,
                        SWS_BILINEAR | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
                    if (swsAnalysisContext_) {
                        sws_setColorspaceDetails(
                            swsAnalysisContext_, coefficients, sourceRange, coefficients, 1,
                            0, 1 << 16, 1 << 16);
                        QImage analysis(previewWidth, previewHeight, QImage::Format_RGBA64);
                        if (!analysis.isNull()) {
                            uint8_t* analysisDst[4] = {analysis.bits(), nullptr, nullptr, nullptr};
                            int analysisStride[4] = {
                                static_cast<int>(analysis.bytesPerLine()), 0, 0, 0};
                            if (sws_scale(swsAnalysisContext_, previewSource->data,
                                          previewSource->linesize, 0, previewSource->height,
                                          analysisDst, analysisStride) == previewHeight) {
                                result->analysisPreview = std::move(analysis);
                                result->analysisTrueDepth = true;
                            }
                        }
                    }
                }
            } else {                error = QStringLiteral("sws_scale returned %1 rows; expected %2.")
                    .arg(scaledRows).arg(previewHeight);
                if (transferredFrame) av_frame_free(&transferredFrame);
                return {};
            }
        }
        if (transferredFrame) {
            av_frame_free(&transferredFrame);
        }
    }

    // A tone-mapped frame is presented from its SDR preview. Keeping the 4K BGRA
    // filter output in the bounded frame queue would only waste memory.
    if (toneMapped && !result->softwarePreview.isNull()
        && hdrOutputTarget_.load() == 0) {
        result->nativeFrame.reset();
    }

    decodedFrameCount_.fetch_add(1);
    return result;
}

bool DecoderSession::frameNeedsToneMapping(const AVFrame* frame) const
{
    if (!frame) {
        return false;
    }
    if (doviProfile_ == 5) {
        return detectDynamicHdr(frame).dovi;
    }
    if (HdrToneMapper::isHdrTransfer(frame->color_trc)) {
        return true;
    }
    if (!metadata_.isHdr) {
        return false;
    }
    // The stream advertises PQ/HLG but this frame has no explicit transfer.
    // Treat only missing/unspecified tags as HDR; an explicit SDR tag wins so an
    // SDR source is never routed through the filter by accident.
    return frame->color_trc == AVCOL_TRC_UNSPECIFIED
        || frame->color_trc == AVCOL_TRC_RESERVED0;
}

HdrSourceFormat DecoderSession::resolveHdrFormat(const AVFrame* frame) const
{
    HdrSourceFormat format;
    format.width = frame->width;
    format.height = frame->height;
    format.pixelFormat = frame->format;
    if (videoStream_) {
        format.timeBaseNum = videoStream_->time_base.num;
        format.timeBaseDen = videoStream_->time_base.den;
    }
    if (format.timeBaseDen <= 0) {
        format.timeBaseNum = 1;
        format.timeBaseDen = 1000000;
    }

    format.colorTransfer = HdrToneMapper::isHdrTransfer(frame->color_trc)
        ? frame->color_trc : metadata_.colorTransfer;
    const int primaries = frame->color_primaries != AVCOL_PRI_UNSPECIFIED
        ? frame->color_primaries : metadata_.colorPrimaries;
    // PQ/HLG streams are BT.2020 in practice; default to it only when the
    // container and the frame both leave the primaries unspecified.
    format.colorPrimaries = primaries != AVCOL_PRI_UNSPECIFIED
        ? primaries : AVCOL_PRI_BT2020;
    const int colorSpace = frame->colorspace != AVCOL_SPC_UNSPECIFIED
        ? frame->colorspace : metadata_.colorSpace;
    format.colorSpace = colorSpace != AVCOL_SPC_UNSPECIFIED
        ? colorSpace : AVCOL_SPC_BT2020_NCL;
    const int colorRange = frame->color_range != AVCOL_RANGE_UNSPECIFIED
        ? frame->color_range : metadata_.colorRange;
    format.colorRange = colorRange != AVCOL_RANGE_UNSPECIFIED
        ? colorRange : AVCOL_RANGE_MPEG;
    format.chromaLocation = frame->chroma_location != AVCHROMA_LOC_UNSPECIFIED
        ? frame->chroma_location : -1;
    return format;
}

bool DecoderSession::drainToneMapper(QString& error)
{
    if (toneMapDrained_ || !toneMapper_) {
        return true;
    }
    toneMapDrained_ = true;
    if (!toneMapper_->isConfigured()) {
        return true;
    }

    std::vector<AVFrame*> sdrFrames;
    QString filterError;
    std::vector<HdrToneMapper::FrameRecord> records;
    if (!toneMapper_->flush(sdrFrames, filterError, &records)) {
        toneMapFailure_ = filterError;
        toneMapDisabled_ = true;
        toneMapActive_ = false;
        for (AVFrame* frame : sdrFrames) {
            av_frame_free(&frame);
        }
        return true; // keep the decoder alive; the queue simply ends earlier
    }
    for (size_t i = 0; i < sdrFrames.size(); ++i) {
        auto decoded = makeDecodedFrame(ownFrame(sdrFrames[i]), error, true);
        if (!decoded) return false;
        decoded->sourceColor = std::move(records[i].source);
        decoded->hdrDecision = records[i].decision;
        decodedPending_.push_back(std::move(decoded));
    }
    return true;
}

bool DecoderSession::processDecodedFrame(AVFrame* rawFrame, QString& error)
{
    auto ownedFrame = ownFrame(rawFrame);
    if (!ownedFrame) {
        return true;
    }
    // On the Huawei fixture FFmpeg supplies CUVA on the initial frame but
    // omits it when the codec is flushed and the first frame is decoded again.
    // Retain just the side-data buffer, never a texture or another frame's SEI.
    const auto pts = rawFrame->best_effort_timestamp != AV_NOPTS_VALUE
        ? rawFrame->best_effort_timestamp : rawFrame->pts;
    if (nextDisplayOrdinal_ == 0 && pts != AV_NOPTS_VALUE && !selectedProxy_) {
        constexpr auto type = AV_FRAME_DATA_DYNAMIC_HDR_VIVID;
        const auto* side = av_frame_get_side_data(rawFrame, type);
        if (!hasTimestampOrigin_ && side && side->buf && side->data == side->buf->data
            && side->size == side->buf->size) {
            firstVividMetadata_.reset(av_buffer_ref(side->buf), [](AVBufferRef* ref) { av_buffer_unref(&ref); });
        } else if (hasTimestampOrigin_ && pts == timestampOriginPts_ && !side && firstVividMetadata_) {
            auto* ref = av_buffer_ref(firstVividMetadata_.get());
            if (ref && !av_frame_new_side_data_from_buf(rawFrame, type, ref)) av_buffer_unref(&ref);
        }
    }
    static const bool trace = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") != 0 || tracePlaybackStages();
    if (profile::enabled) {
        if (rawFrame->format == AV_PIX_FMT_D3D11 && rawFrame->data[0]) {
            profile::count(profile::hwFrames);
            D3D11_TEXTURE2D_DESC desc{};
            reinterpret_cast<ID3D11Texture2D*>(rawFrame->data[0])->GetDesc(&desc);
            profile::surface(profileSlot_, desc);
        } else profile::count(profile::swFrames);
    }
    if (trace && frameIndex_ == 0 && rawFrame->format == AV_PIX_FMT_D3D11 && rawFrame->data[0]) {
        D3D11_TEXTURE2D_DESC desc{};
        reinterpret_cast<ID3D11Texture2D*>(rawFrame->data[0])->GetDesc(&desc);
        qInfo("VCS_DECODER_POOL %ux%u slices=%u dxgi=%u", desc.Width, desc.Height,
              desc.ArraySize, static_cast<unsigned>(desc.Format));
    }
    if (av_frame_get_side_data(rawFrame, AV_FRAME_DATA_DOVI_METADATA)) {
        ++doviMetadataFrameCount_;
    }
    const DynamicHdrFlags dynamicHdr = detectDynamicHdr(rawFrame);
    if (dynamicHdr.hdr10Plus) {
        ++hdr10PlusFrameCount_;
    }
    if (dynamicHdr.vivid) {
        ++vividFrameCount_;
    }
    const HdrDynamicInfo dynamicInfo = parseHdrDynamic(rawFrame);
    if (dynamicInfo.hdr10PlusPeakNits > 0.0) {
        hdr10PlusPeakNits_ = dynamicInfo.hdr10PlusPeakNits;
    }
    if (dynamicInfo.vividTargetPeakNormalized > 0.0) {
        vividTargetPeakNormalized_ = dynamicInfo.vividTargetPeakNormalized;
    }

    if (toneMapDisabled_ || !frameNeedsToneMapping(rawFrame)) {
#ifdef VCS_HAVE_NATIVE_PLACEBO_D3D11
        // Use the same libplacebo scaler for hardware SDR previews as for HDR.
        // The grid's linear sampler otherwise downsamples a 4K SDR source
        // differently from the tone-mapped HDR tile next to it.
        if (!toneMapDisabled_ && d3d11Context_ && d3d11Context_->nativeHdrPreviewEnabled()
            && !previewRequired_.load() && !analysisPreviewRequired_.load()
            && hdrOutputTarget_.load() == 0 && !selectedProxy_
            && rawFrame->format == AV_PIX_FMT_D3D11 && rawFrame->data[0]
            && rawFrame->width > 0 && rawFrame->height > 0) {
            const int hintedWidth = nativePreviewTargetWidth_.load();
            const int hintedHeight = nativePreviewTargetHeight_.load();
            if (hintedWidth >= 2 && hintedHeight >= 2
                && (hintedWidth != rawFrame->width || hintedHeight != rawFrame->height)) {
                const quint64 cropBits = nativePreviewCrop_.load();
                const auto cropChannel = [cropBits](int shift) {
                    return static_cast<float>((cropBits >> shift) & 0xffffu) / 65535.0f;
                };
                const bool cropped = cropBits != 0;
                VcsHdrDecision decision{};
                bool vividStatisticsUsed = false;
                auto view = d3d11Context_->renderNativeHdrPreview(
                    rawFrame, static_cast<unsigned>(hintedWidth), static_cast<unsigned>(hintedHeight),
                    vividStatisticsUsed, nativeHdrInput_, nativeHdrSampleableCopy_,
                    VCS_HDR_TONE_NONE, false, decision,
                    cropChannel(0), cropChannel(16), cropChannel(32), cropChannel(48));
                if (view) {
                    auto decoded = makeDecodedFrame(ownedFrame, error, false, true);
                    if (!decoded) return false;
                    decoded->nativeSdrPreview = std::move(view);
                    decoded->nativeSdrPreviewSize = QSize(hintedWidth, hintedHeight);
                    decoded->nativeSdrPreviewCropped = cropped;
                    if (sourceProbeHold_.load()) decoded->sourceProbeFrame = ownedFrame;
                    decoded->vividStatisticsUsed = vividStatisticsUsed;
                    decoded->hdrDecision = decision;
                    decodedPending_.push_back(std::move(decoded));
                    return true;
                }
            }
        }
#endif
        auto decoded = makeDecodedFrame(std::move(ownedFrame), error, false);
        if (!decoded) {
            return false;
        }
        decoded->hdrDecision.fallback = toneMapDisabled_;
        decodedPending_.push_back(std::move(decoded));
        return true;
    }

    static const bool fixedComparison = qEnvironmentVariableIntValue("VCS_HDR_FIXED_SDR") == 1;
    const int requestedTarget = hdrOutputTarget_.load();
    const bool fixedSdr = fixedComparison && requestedTarget == 0
        && (doviProfile_ <= 0 ? doviMetadataFrameCount_ == 0
            : doviProfile_ == 8 && !doviElPresent_ &&
                  (doviCompatibilityId_ == 1 || doviCompatibilityId_ == 4));
    const int selectedToneMap = toneMapAlgorithm_.load();
    const bool autoSdr = !fixedSdr && requestedTarget == 0 && selectedToneMap == VCS_HDR_TONE_AUTO;
    const bool p84AutoSdr = autoSdr
        && doviProfile_ == 8 && doviCompatibilityId_ == 4 && !doviElPresent_;
    const bool hlgAutoSdr = autoSdr && doviProfile_ <= 0 && doviMetadataFrameCount_ == 0 &&
        (rawFrame->color_trc == AVCOL_TRC_ARIB_STD_B67 ||
         (rawFrame->color_trc == AVCOL_TRC_UNSPECIFIED && metadata_.colorTransfer == AVCOL_TRC_ARIB_STD_B67));
    int toneMapAlgorithm = selectedToneMap;
    if (fixedSdr) toneMapAlgorithm = VCS_HDR_TONE_BT2390;
    else if (p84AutoSdr) toneMapAlgorithm = VCS_HDR_TONE_P84_SDR;
    else if (hlgAutoSdr) toneMapAlgorithm = VCS_HDR_TONE_HLG_SDR;
    VcsHdrDecision decision{};
    decision.fixed_sdr = fixedSdr;
    decision.tone_map_mode = toneMapAlgorithm == ReferenceSdrToneMap ? VCS_HDR_TONE_BT2390 : toneMapAlgorithm;
#ifdef VCS_HAVE_NATIVE_PLACEBO_D3D11
    const int nativeToneMap = toneMapAlgorithm;
    const bool referenceSdr = nativeToneMap == ReferenceSdrToneMap
        && doviProfile_ == 8 && doviCompatibilityId_ == 4 && !doviElPresent_;
    // Software 4:2:2 PQ needs one upload but can stay on the GPU from
    // tone mapping through presentation. Never shrink the source raster.
    static const bool allow422 = qgetenv("VCS_SOFTWARE_422_GPU") != "0";
    const bool upload422 = allow422 && rawFrame->format == AV_PIX_FMT_YUV422P10LE
        && rawFrame->color_trc == AVCOL_TRC_SMPTE2084 && doviProfile_ <= 0
        && !dynamicHdr.any() && !selectedProxy_ && !analysisPreviewRequired_.load();
    // SDR GPU previews only, including single-layer P8.1/P8.4 with parsed RPU.
    // CPU comparison, HDR output and other DV profiles retain the filter path.
    if (d3d11Context_ && d3d11Context_->nativeHdrPreviewEnabled()
        && (rawFrame->format == AV_PIX_FMT_D3D11 || upload422)
        && (referenceSdr || (doviProfile_ <= 0 && !dynamicHdr.dovi && doviMetadataFrameCount_ == 0)
            || (doviProfile_ == 8 && (doviCompatibilityId_ == 1 || doviCompatibilityId_ == 4)
                && !doviElPresent_ && dynamicHdr.dovi))
        && !previewRequired_.load() && rawFrame->width > 0 && rawFrame->height > 0
        && requestedTarget == 0) {
        // Tone-map straight to the displayed pixel count when the tile is not
        // zoomed; the source raster is kept for ROI inspection.
        int targetWidth = rawFrame->width;
        int targetHeight = rawFrame->height;
        if (!upload422 && !fullResolutionPreview_.load()) {
            const int hintedWidth = nativePreviewTargetWidth_.load();
            const int hintedHeight = nativePreviewTargetHeight_.load();
            if (hintedWidth >= 2 && hintedHeight >= 2) {
                targetWidth = hintedWidth;
                targetHeight = hintedHeight;
            }
        }
        static const bool traceTarget = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") == 1;
        static thread_local int loggedWidth = -1;
        if (traceTarget && loggedWidth != targetWidth) {
            loggedWidth = targetWidth;
            qInfo("VCS_TARGET %dx%d", targetWidth, targetHeight);
        }
        const quint64 cropBits = nativePreviewCrop_.load();
        const auto cropChannel = [cropBits](int shift) {
            return static_cast<float>((cropBits >> shift) & 0xffffu) / 65535.0f;
        };
        const bool cropped = cropBits != 0;
        const float cropX = cropChannel(0);
        const float cropY = cropChannel(16);
        const float cropW = cropChannel(32);
        const float cropH = cropChannel(48);
        bool vividStatisticsUsed = false;
        auto view = d3d11Context_->renderNativeHdrPreview(
            rawFrame, static_cast<unsigned>(targetWidth), static_cast<unsigned>(targetHeight),
            vividStatisticsUsed, nativeHdrInput_, nativeHdrSampleableCopy_, nativeToneMap, referenceSdr, decision,
            cropX, cropY, cropW, cropH);
        if (view) {
            auto decoded = makeDecodedFrame(ownedFrame, error, true, true);
            if (!decoded) return false;
            profile::count(profile::mapped);
            if (upload422) decision.cpu_pixel_transfer = true;
            if (vividStatisticsUsed) profile::count(profile::vividUsed);
            if (decision.metadata == VCS_HDR_METADATA_DOLBY_VISION) profile::count(profile::rpu);
            decoded->nativeSdrPreview = std::move(view);
            decoded->nativeSdrPreviewSize = QSize(targetWidth, targetHeight);
            decoded->nativeSdrPreviewCropped = cropped;
            if (sourceProbeHold_.load()) decoded->sourceProbeFrame = ownedFrame;
            // The RGB target now owns the preview. Keeping the AVFrame here
            // would pin the decoder array slice until the presentation queue drains.
            decoded->nativeFrame.reset();
            decoded->vividStatisticsUsed = vividStatisticsUsed;
            decoded->hdrDecision = decision;
            decoded->nativeDoviRpuUsed = decision.metadata == VCS_HDR_METADATA_DOLBY_VISION;
            toneMapActive_ = true;
            decodedPending_.push_back(std::move(decoded));
            return true;
        }
        profile::count(profile::fallback);
        decision.fallback = true;
    }
#endif

    // The fallback FFmpeg libplacebo graph consumes system-memory frames.
    std::shared_ptr<AVFrame> toneInput = ownedFrame;
    if (rawFrame->format == AV_PIX_FMT_D3D11) {
        decision.cpu_pixel_transfer = true;
        AVFrame* transferred = av_frame_alloc();
        // Hardware transfer copies pixels, not timing, color tags or RPU/HDR side data.
        profile::count(profile::transferAttempts);
        if (!transferred || av_hwframe_transfer_data(transferred, rawFrame, 0) < 0
            || av_frame_copy_props(transferred, rawFrame) < 0) {
            if (transferred) {
                av_frame_free(&transferred);
            }
            toneMapFailure_ = QStringLiteral(
                "A D3D11VA HDR frame could not be transferred to system memory for "
                "tone mapping.");
            toneMapDisabled_ = true;
            auto decoded = makeDecodedFrame(std::move(ownedFrame), error, false);
            if (!decoded) {
                return false;
            }
            decoded->hdrDecision.fallback = true;
            decodedPending_.push_back(std::move(decoded));
            return true;
        }
        toneInput = ownFrame(transferred);
    }

    const HdrSourceFormat format = resolveHdrFormat(toneInput.get());
    const int requestedAlgorithm = toneMapAlgorithm;
    const float gamma = vcs_hdr_sdr_gamma(toneMapAlgorithm);
    if (!toneMapper_) {
        toneMapper_ = std::make_unique<HdrToneMapper>();
        appliedToneMapAlgorithm_ = requestedAlgorithm;
        appliedHdrOutputTarget_ = requestedTarget;
        toneMapper_->setTonemapping(toneMapAlgorithmName(requestedAlgorithm), gamma);
        toneMapper_->setOutputTarget(requestedTarget == 1
            ? HdrToneMapper::OutputTarget::Hdr10Pq
            : HdrToneMapper::OutputTarget::SdrBt709);
    } else {
        if (requestedAlgorithm != appliedToneMapAlgorithm_) {
            appliedToneMapAlgorithm_ = requestedAlgorithm;
            toneMapper_->setTonemapping(toneMapAlgorithmName(requestedAlgorithm), gamma);
        }
        if (requestedTarget != appliedHdrOutputTarget_) {
            appliedHdrOutputTarget_ = requestedTarget;
            toneMapper_->setOutputTarget(requestedTarget == 1
                ? HdrToneMapper::OutputTarget::Hdr10Pq
                : HdrToneMapper::OutputTarget::SdrBt709);
        }
    }
    toneMapper_->setFixedSdr(fixedSdr);
    if (!toneMapper_->isConfigured() || !toneMapper_->matches(format)) {
        QString configureError;
        if (!toneMapper_->configure(format, configureError)) {
            toneMapFailure_ = configureError;
            toneMapDisabled_ = true;
            toneMapActive_ = false;
            auto decoded = makeDecodedFrame(std::move(ownedFrame), error, false);
            if (!decoded) {
                return false;
            }
            decoded->hdrDecision.fallback = true;
            decoded->hdrDecision.cpu_pixel_transfer = decision.cpu_pixel_transfer;
            decodedPending_.push_back(std::move(decoded));
            return true;
        }
        toneMapDrained_ = false;
    }

    // A new input frame means the previous end-of-stream drain (if any) is over.
    toneMapDrained_ = false;
    std::vector<AVFrame*> sdrFrames;
    QString filterError;
    std::vector<HdrToneMapper::FrameRecord> records;
    if (!toneMapper_->process(toneInput.get(), sdrFrames, filterError, &records, decision)) {
        for (AVFrame* frame : sdrFrames) {
            av_frame_free(&frame);
        }
        toneMapFailure_ = filterError;
        toneMapDisabled_ = true;
        toneMapActive_ = false;
        // Filter failure must not kill playback: fall back to the previous direct
        // preview path (colours will be wrong, and the status says so).
        auto decoded = makeDecodedFrame(std::move(ownedFrame), error, false);
        if (!decoded) {
            return false;
        }
        decoded->hdrDecision.fallback = true;
        decoded->hdrDecision.cpu_pixel_transfer = decision.cpu_pixel_transfer;
        decodedPending_.push_back(std::move(decoded));
        return true;
    }

    if (!sdrFrames.empty()) {
        toneMapActive_ = true;
    }
    for (size_t i = 0; i < sdrFrames.size(); ++i) {
        auto decoded = makeDecodedFrame(ownFrame(sdrFrames[i]), error, true);
        if (!decoded) return false;
        decoded->sourceColor = std::move(records[i].source);
        decoded->hdrDecision = records[i].decision;
        if (sourceProbeHold_.load() && toneInput) decoded->sourceProbeFrame = toneInput;
        decodedPending_.push_back(std::move(decoded));
    }
    return true;
}

bool DecoderSession::receiveAvailableFrames(QString& error)
{
    for (;;) {
        AVFrame* rawFrame = av_frame_alloc();
        if (!rawFrame) {
            error = QStringLiteral("av_frame_alloc failed");
            return false;
        }

        const int result = avcodec_receive_frame(codecContext_, rawFrame);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) {
            av_frame_free(&rawFrame);
            if (decoderEofSent_) {
                return drainToneMapper(error);
            }
            return true;
        }
        if (result < 0) {
            av_frame_free(&rawFrame);
            error = ffmpegErrorString(result);
            return false;
        }

        if (!processDecodedFrame(rawFrame, error)) {
            // processDecodedFrame takes ownership of rawFrame.
            return false;
        }
    }
}

DecoderSession::ReadResult DecoderSession::decodeNextFrame(DecodedFramePtr& frame, QString& error)
{
    if (!decodedPending_.empty()) {
        frame = std::move(decodedPending_.front());
        decodedPending_.pop_front();
        return ReadResult::Frame;
    }

    while (!stopRequested_.load()) {
        if (demuxEof_) {
            if (!decoderEofSent_) {
                int sendResult = avcodec_send_packet(codecContext_, nullptr);
                if (sendResult == AVERROR(EAGAIN)) {
                    if (!receiveAvailableFrames(error)) {
                        return ReadResult::Error;
                    }
                    sendResult = avcodec_send_packet(codecContext_, nullptr);
                }
                if (sendResult < 0 && sendResult != AVERROR_EOF) {
                    error = ffmpegErrorString(sendResult);
                    return ReadResult::Error;
                }
                decoderEofSent_ = true;
            }
            if (!receiveAvailableFrames(error)) {
                return ReadResult::Error;
            }
            if (!decodedPending_.empty()) {
                frame = std::move(decodedPending_.front());
                decodedPending_.pop_front();
                return ReadResult::Frame;
            }
            return ReadResult::EndOfFile;
        }

        QElapsedTimer packetRead;
        if (tracePlaybackStages()) packetRead.start();
        const int readResult = av_read_frame(formatContext_, packet_);
        if (packetRead.isValid()) {
            const auto readUs = packetRead.nsecsElapsed() / 1000;
            if (readUs >= 10000 && !stopRequested_.load()) {
                qInfo("VCS_READ_STALL %lld %s", static_cast<long long>(readUs),
                    qPrintable(metadata_.fileName));
            }
        }
        if (readResult == AVERROR_EOF) {
            demuxEof_ = true;
            continue;
        }
        if (readResult < 0) {
            error = ffmpegErrorString(readResult);
            return ReadResult::Error;
        }

        if (packet_->stream_index != videoStreamIndex_) {
            av_packet_unref(packet_);
            continue;
        }

        int sendResult = avcodec_send_packet(codecContext_, packet_);
        if (sendResult == AVERROR(EAGAIN)) {
            if (!receiveAvailableFrames(error)) {
                av_packet_unref(packet_);
                return ReadResult::Error;
            }
            sendResult = avcodec_send_packet(codecContext_, packet_);
        }
        av_packet_unref(packet_);

        if (sendResult < 0) {
            error = ffmpegErrorString(sendResult);
            return ReadResult::Error;
        }
        if (!receiveAvailableFrames(error)) {
            return ReadResult::Error;
        }
        if (!decodedPending_.empty()) {
            frame = std::move(decodedPending_.front());
            decodedPending_.pop_front();
            return ReadResult::Frame;
        }
    }
    return ReadResult::EndOfFile;
}

bool DecoderSession::fallbackToSoftware(qint64 resumeAtPtsUs, QString& error)
{
    setStatus(QStringLiteral("D3D11VA failed; reopening with software decode…"));
    if (!openDecoder(false)) {
        error = lastError();
        return false;
    }

    if (hasTimestampOrigin_) {
        if (!seekTo(resumeAtPtsUs)) {
            error = lastError();
            return false;
        }
        // Seeking lands on a keyframe. Decode forward to the first display-time
        // frame at/after the resume point so a hardware failure cannot rewind playback.
        for (;;) {
            DecodedFramePtr resumed;
            const ReadResult readResult = decodeNextFrame(resumed, error);
            if (readResult == ReadResult::Error) {
                return false;
            }
            if (readResult == ReadResult::EndOfFile) {
                break;
            }
            if (resumed->decodeOrdinal >= 0 && resumed->timelinePtsUs >= resumeAtPtsUs) {
                decodedPending_.push_front(std::move(resumed));
                break;
            }
        }
    } else {
        const qint64 startPts = videoStream_->start_time != AV_NOPTS_VALUE
            ? videoStream_->start_time : 0;
        const int seekResult = avformat_seek_file(
            formatContext_, videoStreamIndex_, std::numeric_limits<qint64>::min(),
            startPts, startPts, AVSEEK_FLAG_BACKWARD);
        if (seekResult < 0) {
            error = ffmpegErrorString(seekResult);
            return false;
        }
        avcodec_flush_buffers(codecContext_);
        avformat_flush(formatContext_);
        av_packet_unref(packet_);
        demuxEof_ = false;
        decoderEofSent_ = false;
        decodedPending_.clear();
    }

    activeModeValue_.store(static_cast<int>(DecodeMode::Software));
    setStatus(QStringLiteral("Software decode active"));
    return true;
}

void DecoderSession::pushFrame(const DecodedFramePtr& frame)
{
    if (!frame) {
        return;
    }
    QElapsedTimer wait;
    static thread_local QElapsedTimer decodeGap;
    const auto decodeUs = tracePlaybackStages() && decodeGap.isValid()
        ? decodeGap.nsecsElapsed() / 1000 : 0;
    if (tracePlaybackStages()) wait.start();
    std::unique_lock lock(frameMutex_);
    const auto queueStart = profile::start();
    frameCondition_.wait(lock, [this]() {
        return frames_.size() < MaxQueuedFrames || stopRequested_.load();
    });
    profile::elapsed(profile::queueWait, queueStart);
    if (stopRequested_.load()) {
        return;
    }
    // A seek/step can be requested while the worker is waiting for queue space.
    // Never enqueue a pre-command frame after the UI has cleared the queue.
    {
        std::lock_guard commandLock(commandMutex_);
        if (pendingSeekUs_.has_value() || pendingFrameIndex_.has_value() || pendingStep_ != 0) {
            return;
        }
    }
    frames_.push_back(frame);
    lastQueuedPtsUs_.store(frame->timelinePtsUs);
    frameCondition_.notify_all();
    lock.unlock();
    if (tracePlaybackStages()) {
        const auto waitUs = wait.nsecsElapsed() / 1000;
        if (decodeUs >= 12000 || waitUs >= 28000) {
            qInfo("VCS_STAGE decode_delivery %lld %lld %lld",
                  static_cast<long long>(frame->timelinePtsUs),
                  static_cast<long long>(decodeUs), static_cast<long long>(waitUs));
        }
        decodeGap.start();
    }
}

void DecoderSession::clearFrames()
{
    std::lock_guard lock(frameMutex_);
    frames_.clear();
    lastQueuedPtsUs_.store(-1);
    frameCondition_.notify_all();
}

bool DecoderSession::consumeCommands(
    std::optional<qint64>& seekRequest,
    std::optional<qint64>& frameIndexRequest,
    int& stepRequest,
    qint64& stepBasePts)
{
    std::lock_guard lock(commandMutex_);
    if (pendingFrameIndex_) {
        frameIndexRequest = pendingFrameIndex_;
        pendingFrameIndex_.reset();
        seekRequest.reset();
        stepRequest = 0;
        return true;
    }
    if (pendingSeekUs_) {
        seekRequest = pendingSeekUs_;
        pendingSeekUs_.reset();
        frameIndexRequest.reset();
        stepRequest = 0;
        return true;
    }
    if (pendingStep_ != 0) {
        stepRequest = pendingStep_;
        stepBasePts = pendingStepBasePtsUs_;
        pendingStep_ = 0;
        frameIndexRequest.reset();
        return true;
    }
    return false;
}

void DecoderSession::workerMain()
{
    profile::worker = profileSlot_;
    DecodePlanner planner;
    const QString proxyPath = metadata_.filePath + QStringLiteral(".vcsproxy.mp4");
    const bool proxyAvailable = QFileInfo::exists(proxyPath);
    DecodePlan plan = planner.makePlan(
        metadata_, activeHighResolutionStreams_,
        d3d11Context_ && d3d11Context_->isHardwareDecodeAvailable(),
        proxyAvailable,
        d3d11Context_ ? d3d11Context_->adapterVendorId() : 0,
        d3d11Context_ ? d3d11Context_->adapterDeviceId() : 0);
    // Test hook for comparing decode paths with the same source: e.g.
    // VCS_FORCE_DECODE="1=hardware,2=software" (slots are one-based; a bare
    // "software" forces every slot). Normal playback leaves this unset.
    if (const QByteArray forcedDecode = qgetenv("VCS_FORCE_DECODE"); !forcedDecode.isEmpty()) {
        for (const QByteArray& token : forcedDecode.split(',')) {
            const QByteArray entry = token.trimmed();
            if (entry.isEmpty()) continue;
            int slot = 0;
            QByteArray mode = entry;
            if (const qsizetype equal = entry.indexOf('='); equal >= 0) {
                slot = entry.left(equal).toInt();
                mode = entry.mid(equal + 1).trimmed();
            }
            if (slot != 0 && slot != profileSlot_ + 1) continue;
            mode = mode.toLower();
            if (mode == "software") {
                plan.mode = DecodeMode::Software;
                plan.proxyRecommended = false;
                plan.hardwareRejectedForFormat = false;
                plan.reason = QStringLiteral("Software decode forced by VCS_FORCE_DECODE.");
            } else if (mode == "hardware" || mode == "d3d11va") {
                plan.mode = DecodeMode::HardwareD3D11VA;
                plan.proxyRecommended = false;
                plan.hdrToneMapRequiresSoftware = false;
                plan.reason = QStringLiteral("D3D11VA decode forced by VCS_FORCE_DECODE.");
            }
        }
    }
    proxyRecommended_.store(plan.proxyRecommended);
    selectedProxy_ = plan.mode == DecodeMode::Proxy;
    if (selectedProxy_) {
        decodePath_ = proxyPath;
    }

    bool inputOpened = openInput();
    if (!inputOpened && selectedProxy_) {
        const QString proxyError = lastError();
        closeInput();
        if (packet_) {
            av_packet_free(&packet_);
        }
        videoStream_ = nullptr;
        videoStreamIndex_ = -1;
        selectedProxy_ = false;
        decodePath_ = metadata_.filePath;
        proxyRecommended_.store(true);
        setStatus(QStringLiteral("Proxy unavailable; falling back to source decode"), proxyError);
        inputOpened = openInput();
    }

    if (!inputOpened) {
        closeInput();
        if (packet_) {
            av_packet_free(&packet_);
        }
        videoStream_ = nullptr;
        videoStreamIndex_ = -1;
        ready_.store(false);
        playing_.store(false);
        terminal_.store(true);
        return;
    }

    bool hardwareRequested = plan.mode == DecodeMode::HardwareD3D11VA && !selectedProxy_;
    if (!openDecoder(hardwareRequested)) {
        if (hardwareRequested) {
            hardwareRequested = false;
            if (!openDecoder(false)) {
                playing_.store(false);
                terminal_.store(true);
                setStatus(QStringLiteral("Decoder initialization failed"), lastError());
                return;
            }
        } else {
            playing_.store(false);
            terminal_.store(true);
            setStatus(QStringLiteral("Decoder initialization failed"), lastError());
            return;
        }
    }

    if (selectedProxy_) {
        activeModeValue_.store(static_cast<int>(DecodeMode::Proxy));
    }

    DecodedFramePtr firstFrame;
    QString decodeError;
    ReadResult firstResult = decodeNextFrame(firstFrame, decodeError);
    if (firstResult == ReadResult::Error && hardwareRequested) {
        if (!fallbackToSoftware(0, decodeError)) {
            playing_.store(false);
            terminal_.store(true);
            setStatus(QStringLiteral("Hardware and software decode both failed"), decodeError);
            return;
        }
        firstResult = decodeNextFrame(firstFrame, decodeError);
    }
    if (firstResult != ReadResult::Frame) {
        playing_.store(false);
        terminal_.store(true);
        setStatus(QStringLiteral("Could not decode the first video frame"), decodeError);
        return;
    }

    ready_.store(true);
    QString activeText;
    if (activeMode() == DecodeMode::HardwareD3D11VA) {
        activeText = QStringLiteral("D3D11VA decode active · shared D3D11 device");
    } else if (activeMode() == DecodeMode::Proxy) {
        activeText = QStringLiteral("Proxy decode active · preview only");
    } else {
        activeText = QStringLiteral("Software decode active · source frames retained");
    }
    if (plan.hardwareRejectedForFormat) {
        activeText += QStringLiteral(" · HEVC 10-bit 4:2:2 rejected for this NVIDIA NVDEC generation");
    }
    if (proxyRecommended_.load()) {
        activeText += QStringLiteral(" · proxy recommended for multi-stream preview");
    }
    // The tone-map graph is configured on the first HDR frame. Report what is
    // true: an SDR tone map is applied and Dolby Vision RPUs are consumed when
    // the decoder attaches them.
    if (firstFrame->nativeSdrPreview && firstFrame->toneMapped) {
        activeText += QStringLiteral(" · HDR→SDR tone map (native libplacebo D3D11)");
        if (firstFrame->nativeDoviRpuUsed) {
            activeText += QStringLiteral(" · DV RPU applied on GPU");
        }
        if (vividFrameCount_ > 0) {
            activeText += firstFrame->vividStatisticsUsed
                ? QStringLiteral(" | CUVA detected; scene statistics only when valid")
                : QStringLiteral(" | CUVA metadata not applied");
        }
        if (hdr10PlusFrameCount_ > 0) {
            activeText += qEnvironmentVariableIntValue("VCS_HDR10PLUS_AUTHORED_CURVE") == 1
                ? QStringLiteral(" | HDR10+ detected; authored curve when valid")
                : QStringLiteral(" | HDR10+ detected; scene luminance only when valid");
        }
    } else if (firstFrame->nativeSdrPreview) {
        activeText += QStringLiteral(" · native libplacebo D3D11 preview");
    } else if (toneMapper_ && toneMapper_->isConfigured()) {
        activeText += QStringLiteral(" · HDR→SDR BT.709 tone map (libplacebo)");
        if (doviMetadataFrameCount_ > 0) {
            const QString doviText = doviStatusText(doviProfile_, doviCompatibilityId_);
            activeText += doviText.isEmpty()
                ? QStringLiteral(" · DV RPU detected (profile unknown)")
                : doviText;
        }
        if (hdr10PlusFrameCount_ > 0) {
            activeText += hdr10PlusPeakNits_ > 0.0
                ? QStringLiteral(" | HDR10+ peak %1 nits (not applied)")
                      .arg(hdr10PlusPeakNits_, 0, 'f', 0)
                : QStringLiteral(" | HDR10+ metadata not applied");
        }
        if (vividFrameCount_ > 0) {
            activeText += vividTargetPeakNormalized_ > 0.0
                ? QStringLiteral(" | CUVA peak %1 normalized (not applied)")
                      .arg(vividTargetPeakNormalized_, 0, 'f', 4)
                : QStringLiteral(" | CUVA/HDR Vivid metadata not applied");
        }
    } else if (metadata_.isHdr) {
        activeText += QStringLiteral(" · HDR tone map unavailable");
        if (!toneMapFailure_.isEmpty()) {
            activeText += QStringLiteral(" (%1)").arg(toneMapFailure_);
        }
    }
    setStatus(activeText);
    pushFrame(firstFrame);

    while (!stopRequested_.load()) {
        std::optional<qint64> seekRequest;
        std::optional<qint64> frameIndexRequest;
        int stepRequest = 0;
        qint64 stepBasePts = 0;
        consumeCommands(seekRequest, frameIndexRequest, stepRequest, stepBasePts);

        if (frameIndexRequest.has_value()) {
            const qint64 requestedIndex = qMax<qint64>(0, *frameIndexRequest);
            DecodedFramePtr indexed;
            const auto landing = displayFrameIndex_.lookup(requestedIndex);
            if (landing && tryIndexedFrame(requestedIndex, *landing, indexed)) {
                terminal_.store(false);
                pushFrame(indexed);
                setStatus(QStringLiteral("Positioned at display frame %1 (indexed)").arg(requestedIndex));
                continue;
            }
            if (stopRequested_.load()) break;
            setStatus(QStringLiteral("Scanning display order to frame %1…").arg(requestedIndex));
            if (!seekTo(0)) {
                setStatus(QStringLiteral("Frame-index seek failed"), lastError());
                playing_.store(false);
                terminal_.store(true);
                continue;
            }
            // Reset the display-order counter after returning to the source origin.
            // Frames decoded before the original first timestamp are marked as preroll
            // (decodeOrdinal == -1) and do not count toward the requested index.
            frameIndex_ = 0;
            qint64 nominalStepTicks = 1;
            if (metadata_.frameRate > 0.0 && videoStream_->time_base.num > 0) {
                const AVRational rate = av_d2q(metadata_.frameRate, 1000000);
                nominalStepTicks = av_rescale_q(
                    1, av_inv_q(rate), videoStream_->time_base);
                nominalStepTicks = qMax<qint64>(1, nominalStepTicks);
            }
            // If the stream has missing frame PTS, restart timestamp synthesis
            // from the source origin rather than from the last pre-seek frame.
            lastSourcePts_ = timestampOriginPts_ - nominalStepTicks;
            DecodedFramePtr selected;
            bool found = false;
            for (;;) {
                const ReadResult result = decodeNextFrame(selected, decodeError);
                if (result == ReadResult::Error) {
                    if (activeMode() == DecodeMode::HardwareD3D11VA
                        && fallbackToSoftware(0, decodeError)) {
                        // Restart the exact frame scan from source origin after
                        // switching decoder implementations.
                        if (seekTo(0)) {
                            frameIndex_ = 0;
                            continue;
                        }
                    }
                    setStatus(QStringLiteral("Frame-index seek decode failed"), decodeError);
                    playing_.store(false);
                    terminal_.store(true);
                    break;
                }
                if (result == ReadResult::EndOfFile) {
                    terminal_.store(true);
                    setStatus(QStringLiteral("Requested start frame %1 is beyond end of source.")
                                  .arg(requestedIndex));
                    break;
                }
                if (selected->decodeOrdinal < 0) {
                    continue;
                }
                if (selected->decodeOrdinal >= requestedIndex) {
                    // Learn the successor before publishing so repeated exact
                    // seeks to this frame can use the verified timestamp pair.
                    DecodedFramePtr next;
                    QString lookaheadError;
                    if (decodeNextFrame(next, lookaheadError) == ReadResult::Frame) {
                        decodedPending_.push_front(std::move(next));
                    }
                    terminal_.store(false);
                    pushFrame(selected);
                    found = true;
                    break;
                }
            }
            if (found) {
                setStatus(QStringLiteral("Positioned at display frame %1").arg(requestedIndex));
            }
            continue;
        }

        if (seekRequest.has_value()) {
            if (!seekTo(*seekRequest)) {
                playing_.store(false);
                terminal_.store(true);
                continue;
            }
            DecodedFramePtr selected;
            DecodedFramePtr lastBeforeEnd;
            for (;;) {
                const ReadResult result = decodeNextFrame(selected, decodeError);
                if (result == ReadResult::Error) {
                    if (activeMode() == DecodeMode::HardwareD3D11VA
                        && fallbackToSoftware(*seekRequest, decodeError)) {
                        continue;
                    }
                    setStatus(QStringLiteral("Decode failed after seek"), decodeError);
                    playing_.store(false);
                    terminal_.store(true);
                    break;
                }
                if (result == ReadResult::EndOfFile) {
                    terminal_.store(true);
                    if (lastBeforeEnd) pushFrame(lastBeforeEnd);
                    break;
                }
                if (selected->decodeOrdinal < 0) {
                    continue;
                }
                if (selected->timelinePtsUs >= *seekRequest) {
                    terminal_.store(false);
                    pushFrame(selected);
                    break;
                }
                lastBeforeEnd = selected;
            }
            continue;
        }

        if (stepRequest != 0) {
            if (stepRequest < 0 && stepBasePts == 0) {
                if (seekTo(0)) {
                    DecodedFramePtr first;
                    bool foundFirst = false;
                    for (;;) {
                        const ReadResult result = decodeNextFrame(first, decodeError);
                        if (result != ReadResult::Frame) break;
                        if (first->decodeOrdinal >= 0) {
                            foundFirst = true;
                            break;
                        }
                    }
                    if (foundFirst) {
                        terminal_.store(false);
                        pushFrame(first);
                    } else {
                        terminal_.store(true);
                    }
                } else {
                    terminal_.store(true);
                }
                continue;
            }
            const qint64 target = stepRequest > 0
                ? stepBasePts + 1 : qMax<qint64>(0, stepBasePts - 1);
            // A microsecond before a displayed frame can round back to its
            // own source tick. Exclude that tick when stepping backwards.
            const bool sought = stepRequest > 0 ? seekTo(target)
                : hasTimestampOrigin_ && seekToSourcePts(ptsMapper_.toSourcePts(stepBasePts) - 1);
            if (!sought) {
                terminal_.store(true);
                continue;
            }

            DecodedFramePtr selected;
            DecodedFramePtr previous;
            for (;;) {
                const ReadResult result = decodeNextFrame(selected, decodeError);
                if (result == ReadResult::Error) {
                    if (activeMode() == DecodeMode::HardwareD3D11VA
                        && fallbackToSoftware(target, decodeError)) {
                        continue;
                    }
                    setStatus(QStringLiteral("Frame step failed"), decodeError);
                    terminal_.store(true);
                    break;
                }
                if (result == ReadResult::EndOfFile) {
                    if (stepRequest < 0 && previous) {
                        terminal_.store(false);
                        pushFrame(previous);
                    } else {
                        terminal_.store(true);
                    }
                    break;
                }

                if (selected->decodeOrdinal < 0) {
                    continue;
                }

                if (stepRequest > 0) {
                    if (selected->timelinePtsUs > stepBasePts) {
                        terminal_.store(false);
                        pushFrame(selected);
                        break;
                    }
                } else {
                    if (selected->timelinePtsUs >= stepBasePts) {
                        if (previous) {
                            terminal_.store(false);
                            pushFrame(previous);
                        } else {
                            terminal_.store(true);
                        }
                        break;
                    }
                    previous = selected;
                }
            }
            continue;
        }

        if (playing_.load()) {
            DecodedFramePtr next;
            const ReadResult result = decodeNextFrame(next, decodeError);
            if (result == ReadResult::Frame) {
                pushFrame(next);
                continue;
            }
            if (result == ReadResult::Error && activeMode() == DecodeMode::HardwareD3D11VA) {
                const qint64 lastDisplayed = lastDisplayedPtsUs_.load();
                const qint64 lastQueued = lastQueuedPtsUs_.load();
                const qint64 lastCommitted = qMax(lastDisplayed, lastQueued);
                const qint64 resumePts = qMax<qint64>(0, lastCommitted + (lastCommitted >= 0 ? 1 : 0));
                if (fallbackToSoftware(resumePts, decodeError)) {
                    continue;
                }
            }
            if (result == ReadResult::EndOfFile) {
                playing_.store(false);
                terminal_.store(true);
                setStatus(QStringLiteral("End of file"));
            } else {
                playing_.store(false);
                terminal_.store(true);
                setStatus(QStringLiteral("Decode stopped after error"), decodeError);
            }
            continue;
        }

        std::unique_lock lock(commandMutex_);
        commandCondition_.wait_for(lock, std::chrono::milliseconds(50), [this]() {
            return stopRequested_.load() || playing_.load()
                || pendingSeekUs_.has_value() || pendingFrameIndex_.has_value()
                || pendingStep_ != 0;
        });
    }

    ready_.store(false);
    terminal_.store(true);
    setStatus(QStringLiteral("Decoder stopped"));
}

} // namespace vcs
