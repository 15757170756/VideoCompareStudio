#include "export/video_exporter.h"

#include "media/hdr_tonemapper.h"

#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QSize>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <memory>
#include <vector>

namespace vcs {
namespace {

QString ffmpegErrorString(int errorCode)
{
    char buffer[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(errorCode, buffer, sizeof(buffer));
    return QString::fromLocal8Bit(buffer);
}

bool isSupportedExportMode(CompareMode mode)
{
    switch (mode) {
    case CompareMode::Split:
    case CompareMode::Wipe:
    case CompareMode::Overlay:
    case CompareMode::Blink:
    case CompareMode::Difference:
        return true;
    case CompareMode::Grid:
    default:
        return false;
    }
}

struct TimedImage {
    double seconds = 0.0;
    QImage image;
};

// One software-decoded export input. Frames are decoded strictly in
// presentation order and converted to bounded-size QImages as they are
// consumed, so a long export never buffers the whole clip.
class ExportSource {
public:
    ExportSource() = default;
    ~ExportSource() { close(); }

    ExportSource(const ExportSource&) = delete;
    ExportSource& operator=(const ExportSource&) = delete;

    bool open(
        const QString& path,
        double startSeconds,
        int maxDimension,
        bool preserveDifferencePrecision,
        QString& error);
    bool frameAt(double targetSeconds, QImage& image, QString& error);

    double frameRate() const { return frameRate_; }
    double durationSeconds() const { return durationSeconds_; }

    void close();

private:
    bool seekToStart(double startSeconds);
    bool nextRawFrame(bool& got, QString& error);
    bool nextConvertedImage(TimedImage& image, QString& error);
    bool produceMore(QString& error);
    bool appendDecodedImage(const AVFrame* frame, bool toneMapped, QString& error);
    bool convertFrame(const AVFrame* frame, bool toneMapped, QImage& image, QString& error);
    bool ensureToneMapper(const AVFrame* frame, QString& error);
    bool frameNeedsToneMap(const AVFrame* frame) const;
    qint64 resolvePts(const AVFrame* frame);
    QSize scaledSize(int width, int height) const;
    double ptsToSeconds(qint64 pts) const;

    AVFormatContext* format_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    AVStream* stream_ = nullptr;
    AVPacket* packet_ = nullptr;
    AVFrame* rawFrame_ = nullptr;
    SwsContext* sws_ = nullptr;
    std::unique_ptr<HdrToneMapper> toneMapper_;

    int streamIndex_ = -1;
    int maxDimension_ = 1280;
    bool preserveDifferencePrecision_ = false;
    AVRational timeBase_{0, 1};
    qint64 originPts_ = 0;
    bool hasLastPts_ = false;
    qint64 lastPts_ = 0;
    bool hdrHint_ = false;
    bool requiresDolbyVisionRpu_ = false;
    int sourceColorSpace_ = AVCOL_SPC_UNSPECIFIED;
    int sourcePrimaries_ = AVCOL_PRI_UNSPECIFIED;
    int sourceTransfer_ = AVCOL_TRC_UNSPECIFIED;
    int sourceRange_ = AVCOL_RANGE_UNSPECIFIED;
    int sourceChromaLocation_ = AVCHROMA_LOC_UNSPECIFIED;
    double frameRate_ = 0.0;
    double durationSeconds_ = 0.0;
    int sourceWidth_ = 0;
    int sourceHeight_ = 0;

    bool demuxEof_ = false;
    bool flushSent_ = false;
    bool streamFinished_ = false;
    std::deque<TimedImage> ready_;
    TimedImage lookahead_;
    bool hasLookahead_ = false;
    TimedImage current_;
    bool hasCurrent_ = false;
};

bool ExportSource::open(
    const QString& path,
    double startSeconds,
    int maxDimension,
    bool preserveDifferencePrecision,
    QString& error)
{
    close();
    preserveDifferencePrecision_ = preserveDifferencePrecision;
    maxDimension_ = qMax(64, maxDimension);

    const QByteArray encodedPath = QFileInfo(path).absoluteFilePath().toUtf8();
    int status = avformat_open_input(&format_, encodedPath.constData(), nullptr, nullptr);
    if (status < 0) {
        error = QStringLiteral("FFmpeg could not open the input (%1).")
                    .arg(ffmpegErrorString(status));
        return false;
    }
    status = avformat_find_stream_info(format_, nullptr);
    if (status < 0) {
        error = QStringLiteral("FFmpeg could not read stream information (%1).")
                    .arg(ffmpegErrorString(status));
        return false;
    }
    streamIndex_ = av_find_best_stream(format_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (streamIndex_ < 0) {
        error = QStringLiteral("The input has no video stream.");
        return false;
    }
    stream_ = format_->streams[streamIndex_];
    if (!stream_ || !stream_->codecpar) {
        error = QStringLiteral("The input video stream is incomplete.");
        return false;
    }
    if (stream_->time_base.num <= 0 || stream_->time_base.den <= 0) {
        error = QStringLiteral("The input video stream has an invalid time base.");
        return false;
    }
    timeBase_ = stream_->time_base;

    const AVCodecParameters* parameters = stream_->codecpar;
    const AVCodec* decoder = avcodec_find_decoder(parameters->codec_id);
    if (!decoder) {
        error = QStringLiteral("No software decoder for %1.")
                    .arg(QString::fromLatin1(avcodec_get_name(parameters->codec_id)));
        return false;
    }
    codec_ = avcodec_alloc_context3(decoder);
    if (!codec_) {
        error = QStringLiteral("avcodec_alloc_context3 failed.");
        return false;
    }
    status = avcodec_parameters_to_context(codec_, parameters);
    if (status < 0) {
        error = QStringLiteral("Cannot configure the software decoder (%1).")
                    .arg(ffmpegErrorString(status));
        return false;
    }
    codec_->pkt_timebase = timeBase_;
    codec_->thread_count = 0;
    codec_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    status = avcodec_open2(codec_, decoder, nullptr);
    if (status < 0) {
        error = QStringLiteral("Cannot open the software decoder (%1).")
                    .arg(ffmpegErrorString(status));
        return false;
    }

    packet_ = av_packet_alloc();
    rawFrame_ = av_frame_alloc();
    if (!packet_ || !rawFrame_) {
        error = QStringLiteral("Cannot allocate FFmpeg decode resources.");
        return false;
    }

    sourceWidth_ = parameters->width;
    sourceHeight_ = parameters->height;
    sourceColorSpace_ = parameters->color_space;
    sourcePrimaries_ = parameters->color_primaries;
    sourceTransfer_ = parameters->color_trc;
    sourceRange_ = parameters->color_range;
    sourceChromaLocation_ = static_cast<int>(parameters->chroma_location);
    const auto* dovi = av_packet_side_data_get(parameters->coded_side_data,
        parameters->nb_coded_side_data, AV_PKT_DATA_DOVI_CONF);
    requiresDolbyVisionRpu_ = dovi && dovi->data && dovi->size >= sizeof(AVDOVIDecoderConfigurationRecord)
        && reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(dovi->data)->dv_profile == 5;
    hdrHint_ = requiresDolbyVisionRpu_ || HdrToneMapper::isHdrTransfer(parameters->color_trc);
    originPts_ = stream_->start_time != AV_NOPTS_VALUE ? stream_->start_time : 0;

    const AVRational averageRate = stream_->avg_frame_rate;
    const AVRational nominalRate = stream_->r_frame_rate;
    if (averageRate.num > 0 && averageRate.den > 0) {
        frameRate_ = av_q2d(averageRate);
    } else if (nominalRate.num > 0 && nominalRate.den > 0) {
        frameRate_ = av_q2d(nominalRate);
    } else {
        const AVRational guessed = av_guess_frame_rate(format_, stream_, nullptr);
        if (guessed.num > 0 && guessed.den > 0) {
            frameRate_ = av_q2d(guessed);
        }
    }

    if (stream_->duration != AV_NOPTS_VALUE) {
        durationSeconds_ = static_cast<double>(stream_->duration) * av_q2d(timeBase_);
    } else if (format_->duration != AV_NOPTS_VALUE) {
        durationSeconds_ = static_cast<double>(format_->duration) / AV_TIME_BASE;
    }

    if (!seekToStart(startSeconds)) {
        // Seeking is an optimization. Decoding from the beginning still works
        // and frameAt() will skip forward using PTS, so keep going.
        avformat_flush(format_);
        avcodec_flush_buffers(codec_);
        av_packet_unref(packet_);
    }
    return true;
}

bool ExportSource::seekToStart(double startSeconds)
{
    if (startSeconds <= 0.0) {
        return true;
    }
    const qint64 offsetUs = static_cast<qint64>(std::llround(startSeconds * 1000000.0));
    const qint64 target = originPts_ + av_rescale_q(offsetUs, AV_TIME_BASE_Q, timeBase_);
    const int status = avformat_seek_file(
        format_, streamIndex_, std::numeric_limits<qint64>::min(), target, target,
        AVSEEK_FLAG_BACKWARD);
    if (status < 0) {
        return false;
    }
    avcodec_flush_buffers(codec_);
    avformat_flush(format_);
    av_packet_unref(packet_);
    demuxEof_ = false;
    flushSent_ = false;
    return true;
}

bool ExportSource::nextRawFrame(bool& got, QString& error)
{
    got = false;
    for (;;) {
        const int status = avcodec_receive_frame(codec_, rawFrame_);
        if (status == 0) {
            got = true;
            return true;
        }
        if (status == AVERROR_EOF) {
            return true;
        }
        if (status != AVERROR(EAGAIN)) {
            error = QStringLiteral("Video decode failed (%1).")
                        .arg(ffmpegErrorString(status));
            return false;
        }

        if (demuxEof_) {
            if (!flushSent_) {
                const int flushStatus = avcodec_send_packet(codec_, nullptr);
                if (flushStatus < 0 && flushStatus != AVERROR_EOF) {
                    error = QStringLiteral("Cannot drain the video decoder (%1).")
                                .arg(ffmpegErrorString(flushStatus));
                    return false;
                }
                flushSent_ = true;
                continue;
            }
            // The flush packet was sent and the decoder still has nothing.
            return true;
        }

        const int readStatus = av_read_frame(format_, packet_);
        if (readStatus == AVERROR_EOF) {
            demuxEof_ = true;
            continue;
        }
        if (readStatus < 0) {
            error = QStringLiteral("Demuxing failed (%1).")
                        .arg(ffmpegErrorString(readStatus));
            return false;
        }
        if (packet_->stream_index != streamIndex_) {
            av_packet_unref(packet_);
            continue;
        }
        const int sendStatus = avcodec_send_packet(codec_, packet_);
        av_packet_unref(packet_);
        if (sendStatus < 0 && sendStatus != AVERROR(EAGAIN)) {
            error = QStringLiteral("Video decode rejected a packet (%1).")
                        .arg(ffmpegErrorString(sendStatus));
            return false;
        }
    }
}

qint64 ExportSource::resolvePts(const AVFrame* frame)
{
    qint64 pts = frame->best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE) {
        pts = frame->pts;
    }
    if (pts == AV_NOPTS_VALUE) {
        // Missing timestamps are synthesized from the stream frame rate. This
        // is marked nowhere in the output (there is no per-frame metadata in
        // the exported comparison), so it is only a last-resort fallback.
        qint64 step = 0;
        if (frameRate_ > 0.0) {
            const AVRational rate = av_d2q(frameRate_, 1000000);
            if (rate.num > 0 && rate.den > 0) {
                step = av_rescale_q(1, av_inv_q(rate), timeBase_);
            }
        }
        if (step <= 0) {
            step = 1;
        }
        pts = hasLastPts_ ? lastPts_ + step : originPts_;
    }
    lastPts_ = pts;
    hasLastPts_ = true;
    return pts;
}

double ExportSource::ptsToSeconds(qint64 pts) const
{
    if (pts == AV_NOPTS_VALUE) {
        return 0.0;
    }
    return static_cast<double>(pts - originPts_) * av_q2d(timeBase_);
}

QSize ExportSource::scaledSize(int width, int height) const
{
    if (width <= 0 || height <= 0) {
        return QSize(2, 2);
    }
    const double scale = qMin(
        1.0, static_cast<double>(maxDimension_) / static_cast<double>(qMax(width, height)));
    return QSize(
        qMax(1, static_cast<int>(std::lround(width * scale))),
        qMax(1, static_cast<int>(std::lround(height * scale))));
}

bool ExportSource::frameNeedsToneMap(const AVFrame* frame) const
{
    if (HdrToneMapper::isHdrTransfer(frame->color_trc)) {
        return true;
    }
    if (!hdrHint_) {
        return false;
    }
    return frame->color_trc == AVCOL_TRC_UNSPECIFIED
        || frame->color_trc == AVCOL_TRC_RESERVED0;
}

bool ExportSource::ensureToneMapper(const AVFrame* frame, QString& error)
{
    if (!toneMapper_) {
        toneMapper_ = std::make_unique<HdrToneMapper>();
    }
    HdrSourceFormat format;
    format.width = frame->width;
    format.height = frame->height;
    format.pixelFormat = frame->format;
    format.colorSpace = frame->colorspace != AVCOL_SPC_UNSPECIFIED
        ? frame->colorspace : sourceColorSpace_;
    format.colorPrimaries = frame->color_primaries != AVCOL_PRI_UNSPECIFIED
        ? frame->color_primaries : sourcePrimaries_;
    format.colorTransfer = frame->color_trc != AVCOL_TRC_UNSPECIFIED
        ? frame->color_trc : sourceTransfer_;
    format.colorRange = frame->color_range != AVCOL_RANGE_UNSPECIFIED
        ? frame->color_range : sourceRange_;
    format.chromaLocation = static_cast<int>(frame->chroma_location) >= 0
        ? frame->chroma_location : sourceChromaLocation_;
    format.timeBaseNum = timeBase_.num;
    format.timeBaseDen = timeBase_.den;

    if (toneMapper_->isConfigured() && toneMapper_->matches(format)) {
        return true;
    }
    if (!toneMapper_->configure(format, error)) {
        error = QStringLiteral("HDR tone map unavailable: %1").arg(error);
        return false;
    }
    return true;
}

bool ExportSource::convertFrame(
    const AVFrame* frame, bool toneMapped, QImage& image, QString& error)
{
    if (!frame || frame->width <= 0 || frame->height <= 0) {
        error = QStringLiteral("The decoder returned an empty frame.");
        return false;
    }
    const QSize target = scaledSize(frame->width, frame->height);
    // libplacebo emits full-range BGRA. Native SDR frames keep their own
    // pixel format and range, matching DecoderSession's preview conversion.
    const AVPixelFormat sourceFormat = toneMapped
        ? AV_PIX_FMT_BGRA : static_cast<AVPixelFormat>(frame->format);
    if (sourceFormat == AV_PIX_FMT_NONE) {
        error = QStringLiteral("The decoder returned an unknown pixel format.");
        return false;
    }

    const bool highPrecision = preserveDifferencePrecision_ && !toneMapped;
    sws_ = sws_getCachedContext(
        sws_, frame->width, frame->height, sourceFormat,
        target.width(), target.height(), highPrecision ? AV_PIX_FMT_RGBA64LE : AV_PIX_FMT_BGRA,
        SWS_BILINEAR | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
    if (!sws_) {
        error = QStringLiteral("sws_getCachedContext failed for %1x%2 format %3.")
                    .arg(frame->width)
                    .arg(frame->height)
                    .arg(static_cast<int>(sourceFormat));
        return false;
    }

    int swsColorSpace = frame->width >= 1280 ? SWS_CS_ITU709 : SWS_CS_ITU601;
    if (frame->colorspace == AVCOL_SPC_BT709
        || (frame->colorspace == AVCOL_SPC_UNSPECIFIED && sourceColorSpace_ == AVCOL_SPC_BT709)) {
        swsColorSpace = SWS_CS_ITU709;
    } else if (frame->colorspace == AVCOL_SPC_BT2020_NCL
               || frame->colorspace == AVCOL_SPC_BT2020_CL
               || (frame->colorspace == AVCOL_SPC_UNSPECIFIED
                   && (sourceColorSpace_ == AVCOL_SPC_BT2020_NCL
                       || sourceColorSpace_ == AVCOL_SPC_BT2020_CL))) {
        swsColorSpace = SWS_CS_BT2020;
    }
    const int* coefficients = sws_getCoefficients(swsColorSpace);
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(sourceFormat);
    const bool sourceIsRgb = descriptor
        && (descriptor->flags & AV_PIX_FMT_FLAG_RGB) != 0;
    const int sourceRange = (toneMapped || sourceIsRgb
        || frame->color_range == AVCOL_RANGE_JPEG) ? 1 : 0;
    sws_setColorspaceDetails(
        sws_, coefficients, sourceRange, coefficients, 1, 0, 1 << 16, 1 << 16);

    QImage output(target, highPrecision ? QImage::Format_RGBA64 : QImage::Format_ARGB32);
    if (output.isNull()) {
        error = QStringLiteral("Could not allocate a %1x%2 preview image.")
                    .arg(target.width())
                    .arg(target.height());
        return false;
    }
    uint8_t* destination[4] = {output.bits(), nullptr, nullptr, nullptr};
    int destinationStride[4] = {static_cast<int>(output.bytesPerLine()), 0, 0, 0};
    const int scaledRows = sws_scale(
        sws_, frame->data, frame->linesize, 0, frame->height,
        destination, destinationStride);
    if (scaledRows != target.height()) {
        error = QStringLiteral("sws_scale returned %1 rows; expected %2.")
                    .arg(scaledRows)
                    .arg(target.height());
        return false;
    }
    image = std::move(output);
    return true;
}

bool ExportSource::appendDecodedImage(
    const AVFrame* frame, bool toneMapped, QString& error)
{
    QImage image;
    if (!convertFrame(frame, toneMapped, image, error)) {
        return false;
    }
    TimedImage timed;
    timed.seconds = ptsToSeconds(resolvePts(frame));
    timed.image = std::move(image);
    ready_.push_back(std::move(timed));
    return true;
}

bool ExportSource::produceMore(QString& error)
{
    for (;;) {
        if (!ready_.empty()) {
            return true;
        }
        if (streamFinished_) {
            return false;
        }

        bool got = false;
        if (!nextRawFrame(got, error)) {
            return false;
        }
        if (!got) {
            streamFinished_ = true;
            if (toneMapper_) {
                std::vector<AVFrame*> outputs;
                if (!toneMapper_->flush(outputs, error)) {
                    return false;
                }
                bool appended = true;
                for (AVFrame* output : outputs) {
                    if (appended) {
                        appended = appendDecodedImage(output, true, error);
                    }
                    av_frame_free(&output);
                }
                if (!appended) {
                    return false;
                }
            }
            return !ready_.empty();
        }

        if (requiresDolbyVisionRpu_ && !av_frame_get_side_data(rawFrame_, AV_FRAME_DATA_DOVI_METADATA)) {
            error = QStringLiteral("Dolby Vision Profile 5 frame is missing parsed RPU metadata; no compatible base layer.");
            return false;
        }
        if (requiresDolbyVisionRpu_ || frameNeedsToneMap(rawFrame_)) {
            if (!ensureToneMapper(rawFrame_, error)) {
                return false;
            }
            std::vector<AVFrame*> outputs;
            if (!toneMapper_->process(rawFrame_, outputs, error)) {
                return false;
            }
            bool appended = true;
            for (AVFrame* output : outputs) {
                if (appended) {
                    appended = appendDecodedImage(output, true, error);
                }
                av_frame_free(&output);
            }
            if (!appended) {
                return false;
            }
        } else if (!appendDecodedImage(rawFrame_, false, error)) {
            return false;
        }
        // A tone-map filter can lag its input. Loop and feed another frame.
    }
}

bool ExportSource::nextConvertedImage(TimedImage& image, QString& error)
{
    while (ready_.empty()) {
        if (!produceMore(error)) {
            return false;
        }
    }
    image = std::move(ready_.front());
    ready_.pop_front();
    return true;
}

bool ExportSource::frameAt(double targetSeconds, QImage& image, QString& error)
{
    for (;;) {
        if (!hasLookahead_) {
            TimedImage next;
            if (!nextConvertedImage(next, error)) {
                break;
            }
            lookahead_ = std::move(next);
            hasLookahead_ = true;
        }
        // Frames are presented in PTS order. Keep the newest frame that is not
        // later than the requested output time.
        if (lookahead_.seconds <= targetSeconds + 1e-9) {
            current_ = std::move(lookahead_);
            hasLookahead_ = false;
            hasCurrent_ = true;
        } else {
            break;
        }
    }
    if (!error.isEmpty()) {
        return false;
    }
    if (!hasCurrent_) {
        // targetSeconds precedes the first available frame (for example a
        // nonzero stream start). Use the earliest frame rather than a blank.
        if (hasLookahead_) {
            current_ = std::move(lookahead_);
            hasLookahead_ = false;
            hasCurrent_ = true;
        } else {
            error = QStringLiteral("No decoded frame is available at the export start.");
            return false;
        }
    }
    image = current_.image;
    return true;
}

void ExportSource::close()
{
    if (toneMapper_) {
        toneMapper_->reset();
        toneMapper_.reset();
    }
    if (sws_) {
        sws_freeContext(sws_);
        sws_ = nullptr;
    }
    if (rawFrame_) {
        av_frame_free(&rawFrame_);
    }
    if (packet_) {
        av_packet_free(&packet_);
    }
    if (codec_) {
        avcodec_free_context(&codec_);
    }
    if (format_) {
        avformat_close_input(&format_);
    }
    stream_ = nullptr;
    streamIndex_ = -1;
    ready_.clear();
    hasLookahead_ = false;
    hasCurrent_ = false;
    demuxEof_ = false;
    flushSent_ = false;
    streamFinished_ = false;
    hasLastPts_ = false;
    lastPts_ = 0;
    frameRate_ = 0.0;
    durationSeconds_ = 0.0;
    sourceWidth_ = 0;
    sourceHeight_ = 0;
}

// MP4 encoder with an automatic libx264 -> MPEG-4 Part 2 fallback. The output
// timeline starts at PTS 0, one tick per output frame in a 1/fps time base.
class Mp4Encoder {
public:
    Mp4Encoder() = default;
    ~Mp4Encoder() { close(); }

    Mp4Encoder(const Mp4Encoder&) = delete;
    Mp4Encoder& operator=(const Mp4Encoder&) = delete;

    bool open(
        const QString& path,
        int width,
        int height,
        double fps,
        QString& error);
    bool encode(const QImage& image, qint64 frameIndex, QString& error);
    bool finish(QString& error);

    int width() const { return width_; }
    int height() const { return height_; }
    bool usedMpeg4() const { return usedMpeg4_; }

private:
    bool openCodec(QString& error);
    bool openMuxer(const QString& path, QString& error);
    bool drainPackets(QString& error);
    void close();

    AVFormatContext* format_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    AVStream* stream_ = nullptr;
    SwsContext* sws_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVPacket* packet_ = nullptr;
    AVRational frameRate_{30, 1};
    int width_ = 0;
    int height_ = 0;
    bool usedMpeg4_ = false;
};

bool Mp4Encoder::open(
    const QString& path, int width, int height, double fps, QString& error)
{
    close();
    width_ = width & ~1;
    height_ = height & ~1;
    if (width_ < 2 || height_ < 2) {
        error = QStringLiteral("The export resolution is too small.");
        return false;
    }
    frameRate_ = av_d2q(fps, 1001);
    if (frameRate_.num <= 0 || frameRate_.den <= 0) {
        frameRate_ = AVRational{30, 1};
    }
    if (!openCodec(error)) {
        return false;
    }
    if (!openMuxer(path, error)) {
        return false;
    }

    frame_ = av_frame_alloc();
    packet_ = av_packet_alloc();
    if (!frame_ || !packet_) {
        error = QStringLiteral("Cannot allocate FFmpeg encode resources.");
        return false;
    }
    frame_->format = AV_PIX_FMT_YUV420P;
    frame_->width = width_;
    frame_->height = height_;
    const int bufferStatus = av_frame_get_buffer(frame_, 0);
    if (bufferStatus < 0) {
        error = QStringLiteral("Cannot allocate the YUV encode frame (%1).")
                    .arg(ffmpegErrorString(bufferStatus));
        return false;
    }
    return true;
}

bool Mp4Encoder::openCodec(QString& error)
{
    const AVRational codecTimeBase{frameRate_.den, frameRate_.num};
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    bool x264 = codec != nullptr;
    if (!codec) {
        codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
        x264 = false;
    }
    if (!codec) {
        error = QStringLiteral("FFmpeg has neither a libx264 nor an MPEG-4 encoder.");
        return false;
    }

    codec_ = avcodec_alloc_context3(codec);
    if (!codec_) {
        error = QStringLiteral("avcodec_alloc_context3 failed for the encoder.");
        return false;
    }
    codec_->width = width_;
    codec_->height = height_;
    codec_->pix_fmt = AV_PIX_FMT_YUV420P;
    codec_->time_base = codecTimeBase;
    codec_->framerate = frameRate_;
    codec_->gop_size = qMax(1, static_cast<int>(std::lround(av_q2d(frameRate_)))) * 2;
    codec_->max_b_frames = 0;
    codec_->thread_count = 0;
    codec_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if (x264) {
        if (codec_->priv_data) {
            av_opt_set(codec_->priv_data, "preset", "veryfast", 0);
            av_opt_set(codec_->priv_data, "crf", "20", 0);
        }
    } else {
        codec_->bit_rate = qBound<qint64>(Q_INT64_C(1000000), static_cast<qint64>(width_) * height_ * 4, Q_INT64_C(20000000));
    }

    int status = avcodec_open2(codec_, codec, nullptr);
    if (status < 0 && x264) {
        // A build can expose libx264 but fail to open it (missing runtime
        // library). Fall back to the native MPEG-4 encoder instead of failing.
        avcodec_free_context(&codec_);
        codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
        if (!codec) {
            error = QStringLiteral("libx264 failed and no MPEG-4 encoder is available.");
            return false;
        }
        codec_ = avcodec_alloc_context3(codec);
        if (!codec_) {
            error = QStringLiteral("avcodec_alloc_context3 failed for the fallback encoder.");
            return false;
        }
        codec_->width = width_;
        codec_->height = height_;
        codec_->pix_fmt = AV_PIX_FMT_YUV420P;
        codec_->time_base = codecTimeBase;
        codec_->framerate = frameRate_;
        codec_->gop_size = qMax(1, static_cast<int>(std::lround(av_q2d(frameRate_)))) * 2;
        codec_->max_b_frames = 0;
        codec_->thread_count = 0;
        codec_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        codec_->bit_rate = qBound<qint64>(Q_INT64_C(1000000), static_cast<qint64>(width_) * height_ * 4, Q_INT64_C(20000000));
        status = avcodec_open2(codec_, codec, nullptr);
        usedMpeg4_ = true;
    } else {
        usedMpeg4_ = !x264;
    }
    if (status < 0) {
        error = QStringLiteral("Cannot open the %1 encoder (%2).")
                    .arg(usedMpeg4_ ? QStringLiteral("MPEG-4") : QStringLiteral("libx264"))
                    .arg(ffmpegErrorString(status));
        return false;
    }
    return true;
}

bool Mp4Encoder::openMuxer(const QString& path, QString& error)
{
    const QByteArray encodedPath = QFileInfo(path).absoluteFilePath().toUtf8();
    int status = avformat_alloc_output_context2(
        &format_, nullptr, "mp4", encodedPath.constData());
    if (status < 0 || !format_) {
        error = QStringLiteral("Cannot create the MP4 muxer (%1).")
                    .arg(ffmpegErrorString(status));
        return false;
    }
    stream_ = avformat_new_stream(format_, nullptr);
    if (!stream_) {
        error = QStringLiteral("Cannot create the MP4 video stream.");
        return false;
    }
    stream_->time_base = codec_->time_base;
    stream_->avg_frame_rate = frameRate_;
    stream_->r_frame_rate = frameRate_;
    status = avcodec_parameters_from_context(stream_->codecpar, codec_);
    if (status < 0) {
        error = QStringLiteral("Cannot copy encoder parameters to the MP4 stream (%1).")
                    .arg(ffmpegErrorString(status));
        return false;
    }
    if (!(format_->oformat->flags & AVFMT_NOFILE)) {
        status = avio_open(&format_->pb, encodedPath.constData(), AVIO_FLAG_WRITE);
        if (status < 0) {
            error = QStringLiteral("Cannot open the output file (%1).")
                        .arg(ffmpegErrorString(status));
            return false;
        }
    }
    status = avformat_write_header(format_, nullptr);
    if (status < 0) {
        error = QStringLiteral("Cannot write the MP4 header (%1).")
                    .arg(ffmpegErrorString(status));
        return false;
    }
    return true;
}

bool Mp4Encoder::encode(const QImage& image, qint64 frameIndex, QString& error)
{
    if (!codec_ || !format_ || !stream_ || !frame_) {
        error = QStringLiteral("The encoder is not open.");
        return false;
    }
    if (!sws_) {
        sws_ = sws_getContext(
            width_, height_, AV_PIX_FMT_BGRA,
            width_, height_, AV_PIX_FMT_YUV420P,
            SWS_BILINEAR | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
        if (!sws_) {
            error = QStringLiteral("Cannot create the RGB -> YUV420P converter.");
            return false;
        }
    }
    const int* coefficients = sws_getCoefficients(SWS_CS_ITU709);
    sws_setColorspaceDetails(
        sws_, coefficients, 1, coefficients, 0, 0, 1 << 16, 1 << 16);

    QImage source = image.convertToFormat(QImage::Format_ARGB32);
    QImage resized;
    if (source.size() != QSize(width_, height_)) {
        resized = source.scaled(
            width_, height_, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        source = resized;
    }
    if (source.isNull()) {
        error = QStringLiteral("The composed frame could not be converted for encoding.");
        return false;
    }

    const int writable = av_frame_make_writable(frame_);
    if (writable < 0) {
        error = QStringLiteral("Cannot make the YUV encode frame writable (%1).")
                    .arg(ffmpegErrorString(writable));
        return false;
    }
    const uint8_t* sourceData[4] = {source.constBits(), nullptr, nullptr, nullptr};
    const int sourceStride[4] = {static_cast<int>(source.bytesPerLine()), 0, 0, 0};
    const int scaledRows = sws_scale(
        sws_, sourceData, sourceStride, 0, height_, frame_->data, frame_->linesize);
    if (scaledRows != height_) {
        error = QStringLiteral("sws_scale encoded %1 rows; expected %2.")
                    .arg(scaledRows)
                    .arg(height_);
        return false;
    }

    frame_->pts = frameIndex;
    const int sendStatus = avcodec_send_frame(codec_, frame_);
    if (sendStatus < 0) {
        error = QStringLiteral("Cannot submit a frame to the encoder (%1).")
                    .arg(ffmpegErrorString(sendStatus));
        return false;
    }
    return drainPackets(error);
}

bool Mp4Encoder::drainPackets(QString& error)
{
    for (;;) {
        const int status = avcodec_receive_packet(codec_, packet_);
        if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) {
            return true;
        }
        if (status < 0) {
            error = QStringLiteral("Video encoding failed (%1).")
                        .arg(ffmpegErrorString(status));
            return false;
        }
        av_packet_rescale_ts(packet_, codec_->time_base, stream_->time_base);
        packet_->stream_index = stream_->index;
        const int writeStatus = av_interleaved_write_frame(format_, packet_);
        av_packet_unref(packet_);
        if (writeStatus < 0) {
            error = QStringLiteral("Cannot write an MP4 packet (%1).")
                        .arg(ffmpegErrorString(writeStatus));
            return false;
        }
    }
}

bool Mp4Encoder::finish(QString& error)
{
    if (!codec_ || !format_ || !stream_) {
        error = QStringLiteral("The encoder is not open.");
        return false;
    }
    const int sendStatus = avcodec_send_frame(codec_, nullptr);
    if (sendStatus < 0 && sendStatus != AVERROR_EOF) {
        error = QStringLiteral("Cannot flush the encoder (%1).")
                    .arg(ffmpegErrorString(sendStatus));
        return false;
    }
    if (!drainPackets(error)) {
        return false;
    }
    const int trailerStatus = av_write_trailer(format_);
    if (trailerStatus < 0) {
        error = QStringLiteral("Cannot finalize the MP4 file (%1).")
                    .arg(ffmpegErrorString(trailerStatus));
        return false;
    }
    return true;
}

void Mp4Encoder::close()
{
    if (sws_) {
        sws_freeContext(sws_);
        sws_ = nullptr;
    }
    if (frame_) {
        av_frame_free(&frame_);
    }
    if (packet_) {
        av_packet_free(&packet_);
    }
    if (codec_) {
        avcodec_free_context(&codec_);
    }
    stream_ = nullptr;
    if (format_) {
        if (format_->pb) {
            avio_closep(&format_->pb);
        }
        avformat_free_context(format_);
        format_ = nullptr;
    }
}

} // namespace

VideoExportResult VideoExporter::run(
    const VideoExportRequest& request, const ProgressCallback& progress)
{
    VideoExportResult result;
    result.outputPath = request.outputPath;

    const auto fail = [&result](const QString& message) {
        result.ok = false;
        result.error = message;
        return result;
    };

    if (request.outputPath.trimmed().isEmpty()) {
        return fail(QStringLiteral("No output path was specified."));
    }
    if (!isSupportedExportMode(request.mode)) {
        if (request.mode == CompareMode::Grid) {
            return fail(QStringLiteral(
                "Grid mode cannot be exported: it has no single comparison image. "
                "Select Split, Wipe, Overlay, Blink or Difference."));
        }
        return fail(QStringLiteral("The selected comparison mode is not exportable."));
    }
    if (!QFileInfo::exists(request.referencePath)) {
        return fail(QStringLiteral("The reference file does not exist: %1")
                        .arg(request.referencePath));
    }
    if (!QFileInfo::exists(request.candidatePath)) {
        return fail(QStringLiteral("The candidate file does not exist: %1")
                        .arg(request.candidatePath));
    }
    const QFileInfo outputInfo(request.outputPath);
    if (!outputInfo.absoluteDir().exists()) {
        return fail(QStringLiteral("The output folder does not exist: %1")
                        .arg(outputInfo.absolutePath()));
    }
    if (!std::isfinite(request.referenceOffsetSeconds) || !std::isfinite(request.candidateOffsetSeconds)) {
        return fail(QStringLiteral("Source alignment offsets must be finite."));
    }
    const double start = std::max({0.0, request.startSeconds, -request.referenceOffsetSeconds, -request.candidateOffsetSeconds});
    if (!(request.endSeconds > start)) {
        return fail(QStringLiteral("The export end time must be after the start time."));
    }

    ExportSource reference;
    ExportSource candidate;
    QString error;
    const bool preserveDifferencePrecision = request.mode == CompareMode::Difference;
    if (!reference.open(request.referencePath, start + request.referenceOffsetSeconds, request.maxDimension,
                        preserveDifferencePrecision, error)) {
        return fail(QStringLiteral("Reference: %1").arg(error));
    }
    if (!candidate.open(request.candidatePath, start + request.candidateOffsetSeconds, request.maxDimension,
                        preserveDifferencePrecision, error)) {
        return fail(QStringLiteral("Candidate: %1").arg(error));
    }

    double fps = request.outputFps;
    if (!(fps > 0.0)) {
        fps = reference.frameRate();
    }
    if (!(fps > 0.0)) {
        fps = 30.0;
    }
    fps = qBound(1.0, fps, 60.0);
    AVRational fpsRational = av_d2q(fps, 1001);
    if (fpsRational.num <= 0 || fpsRational.den <= 0) {
        fpsRational = AVRational{30, 1};
    }
    fps = av_q2d(fpsRational);


    double end = request.endSeconds;
    if (reference.durationSeconds() > 0.0) {
        end = qMin(end, reference.durationSeconds() - request.referenceOffsetSeconds);
    }
    if (candidate.durationSeconds() > 0.0) {
        end = qMin(end, candidate.durationSeconds() - request.candidateOffsetSeconds);
    }
    if (!(end > start + 1e-6)) {
        return fail(QStringLiteral(
            "The requested export range is outside the available media duration."));
    }

    QImage referenceFrame;
    QImage candidateFrame;
    if (!reference.frameAt(start + request.referenceOffsetSeconds, referenceFrame, error)) {
        return fail(QStringLiteral("Reference: %1").arg(error));
    }
    error.clear();
    if (!candidate.frameAt(start + request.candidateOffsetSeconds, candidateFrame, error)) {
        return fail(QStringLiteral("Candidate: %1").arg(error));
    }
    if (referenceFrame.isNull() || candidateFrame.isNull()) {
        return fail(QStringLiteral("The decoder did not provide a frame at the export start."));
    }

    const QSize composedSize = referenceFrame.size().expandedTo(candidateFrame.size());
    const int outputWidth = qMax(2, composedSize.width() & ~1);
    const int outputHeight = qMax(2, composedSize.height() & ~1);

    Mp4Encoder encoder;
    if (!encoder.open(
            request.outputPath, outputWidth, outputHeight, fps, error)) {
        return fail(QStringLiteral("Encoder: %1").arg(error));
    }

    const qint64 totalFrames = qMax<qint64>(
        1, static_cast<qint64>(std::llround((end - start) * fps)));

    for (qint64 frameIndex = 0; frameIndex < totalFrames; ++frameIndex) {
        const double target = start + static_cast<double>(frameIndex) / fps;
        if (frameIndex > 0) {
            error.clear();
            if (!reference.frameAt(target + request.referenceOffsetSeconds, referenceFrame, error)) {
                return fail(QStringLiteral("Reference: %1").arg(error));
            }
            error.clear();
            if (!candidate.frameAt(target + request.candidateOffsetSeconds, candidateFrame, error)) {
                return fail(QStringLiteral("Candidate: %1").arg(error));
            }
        }

        QImage composed;
        if (request.mode == CompareMode::Difference) {
            composed = CompareEngine::composeLinearDifference16(
                referenceFrame, candidateFrame, request.differenceGain,
                request.referenceView, request.candidateView);
            if (composed.isNull()) {
                composed = CompareEngine::composeLinearDifference(
                    referenceFrame, candidateFrame, request.differenceGain,
                    request.referenceView, request.candidateView);
            }
        } else if (request.mode == CompareMode::Blink) {
            // Match the preview's 500 ms flicker cadence on the export timeline.
            const bool showCandidate =
                static_cast<qint64>(target * 2.0) % 2 != 0;
            composed = CompareEngine::compose(
                referenceFrame, candidateFrame, request.mode,
                request.wipePosition, request.overlayOpacity, showCandidate,
                request.differenceGain, request.referenceView, request.candidateView);
        } else {
            composed = CompareEngine::compose(
                referenceFrame, candidateFrame, request.mode,
                request.wipePosition, request.overlayOpacity, false,
                request.differenceGain, request.referenceView, request.candidateView);
        }
        if (composed.isNull()) {
            return fail(QStringLiteral(
                "Comparison composition failed for output frame %1.").arg(frameIndex));
        }
        error.clear();
        if (!encoder.encode(composed, frameIndex, error)) {
            return fail(QStringLiteral("Encode: %1").arg(error));
        }
        if (progress) {
            progress(static_cast<double>(frameIndex + 1) / static_cast<double>(totalFrames));
        }
    }

    error.clear();
    if (!encoder.finish(error)) {
        return fail(QStringLiteral("Finalize: %1").arg(error));
    }

    result.ok = true;
    result.error.clear();
    result.outputPath = QFileInfo(request.outputPath).absoluteFilePath();
    result.width = encoder.width();
    result.height = encoder.height();
    result.fps = fps;
    result.frameCount = totalFrames;
    result.durationSeconds = static_cast<double>(totalFrames) / fps;
    result.usedMpeg4 = encoder.usedMpeg4();
    return result;
}

} // namespace vcs
