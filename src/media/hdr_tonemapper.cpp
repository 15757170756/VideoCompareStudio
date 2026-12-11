#include "media/hdr_tonemapper.h"

#include <algorithm>

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}

namespace vcs {
namespace {

QString ffmpegErrorString(int errorCode)
{
    char buffer[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(errorCode, buffer, sizeof(buffer));
    return QString::fromLocal8Bit(buffer);
}

// Appends an input colour property to the buffer-source argument list. Unknown
// values are omitted so libplacebo falls back to the frame tags it receives.
void appendColorArgument(
    QString& args, const char* option, const char* value)
{
    if (!value) {
        return;
    }
    args += QLatin1Char(':');
    args += QLatin1String(option);
    args += QLatin1Char('=');
    args += QLatin1String(value);
}

} // namespace

HdrToneMapper::HdrToneMapper() = default;

HdrToneMapper::~HdrToneMapper()
{
    destroyGraph();
}

bool HdrToneMapper::isHdrTransfer(int colorTransfer)
{
    return colorTransfer == AVCOL_TRC_SMPTE2084
        || colorTransfer == AVCOL_TRC_ARIB_STD_B67;
}

bool HdrToneMapper::configure(const HdrSourceFormat& format, QString& error)
{
    hasFormat_ = false;
    if (!format.isValid()) {
        error = QStringLiteral("HDR tone map source format is incomplete.");
        failureReason_ = error;
        return false;
    }
    if (format.pixelFormat == AV_PIX_FMT_D3D11) {
        error = QStringLiteral(
            "HDR tone mapping needs a system-memory frame; D3D11VA frames must be "
            "transferred before filtering.");
        failureReason_ = error;
        return false;
    }

    destroyGraph();
    format_ = format;
    hasFormat_ = true;
    failureReason_.clear();
    if (!buildGraph(error)) {
        hasFormat_ = false;
        return false;
    }
    return true;
}

bool HdrToneMapper::isConfigured() const
{
    return graph_ != nullptr;
}

bool HdrToneMapper::matches(const HdrSourceFormat& format) const
{
    return hasFormat_
        && format_.width == format.width
        && format_.height == format.height
        && format_.pixelFormat == format.pixelFormat
        && format_.colorSpace == format.colorSpace
        && format_.colorPrimaries == format.colorPrimaries
        && format_.colorTransfer == format.colorTransfer
        && format_.colorRange == format.colorRange
        && format_.chromaLocation == format.chromaLocation
        && format_.timeBaseNum == format.timeBaseNum
        && format_.timeBaseDen == format.timeBaseDen;
}

void HdrToneMapper::setOutputTarget(OutputTarget target)
{
    if (outputTarget_ == target) {
        return;
    }
    outputTarget_ = target;
    destroyGraph();
}

void HdrToneMapper::setTonemapping(const QString& tonemapping, float gamma)
{
    if (tonemapping_ == tonemapping && gamma_ == gamma) {
        return;
    }
    tonemapping_ = tonemapping;
    gamma_ = gamma;
    // Keep the format so the next process() rebuilds the graph.
    destroyGraph();
}

bool HdrToneMapper::buildGraph(QString& error)
{
    destroyGraph();

    const AVFilter* bufferSource = avfilter_get_by_name("buffer");
    const AVFilter* bufferSink = avfilter_get_by_name("buffersink");
    const AVFilter* libplacebo = avfilter_get_by_name("libplacebo");
    if (!bufferSource || !bufferSink) {
        error = QStringLiteral("The FFmpeg buffer/buffersink filters are unavailable.");
        failureReason_ = error;
        return false;
    }
    if (!libplacebo) {
        error = QStringLiteral(
            "The FFmpeg libplacebo filter is unavailable in this build; HDR preview "
            "tone mapping cannot run.");
        failureReason_ = error;
        return false;
    }

    graph_ = avfilter_graph_alloc();
    if (!graph_) {
        error = QStringLiteral("avfilter_graph_alloc failed.");
        failureReason_ = error;
        return false;
    }
    // libplacebo does its own GPU work; extra CPU filter threads would only add
    // scheduling overhead for a single-frame graph.
    graph_->nb_threads = 1;

    const char* pixelFormatName = av_get_pix_fmt_name(
        static_cast<AVPixelFormat>(format_.pixelFormat));
    if (!pixelFormatName) {
        error = QStringLiteral("Unsupported HDR input pixel format %1.")
            .arg(format_.pixelFormat);
        failureReason_ = error;
        destroyGraph();
        return false;
    }

    QString sourceArgs = QStringLiteral("video_size=%1x%2:pix_fmt=%3:time_base=%4/%5:pixel_aspect=1/1")
        .arg(format_.width)
        .arg(format_.height)
        .arg(QLatin1String(pixelFormatName))
        .arg(format_.timeBaseNum)
        .arg(format_.timeBaseDen);
    // The FFmpeg buffer source exposes colorspace/range but not primaries or
    // transfer. libplacebo reads the primaries/transfer from the AVFrame itself,
    // so those are stamped onto every staged frame in process().
    appendColorArgument(sourceArgs, "colorspace",
        av_color_space_name(static_cast<AVColorSpace>(format_.colorSpace)));
    appendColorArgument(sourceArgs, "range",
        av_color_range_name(static_cast<AVColorRange>(format_.colorRange)));
    appendColorArgument(sourceArgs, "chroma_location",
        av_chroma_location_name(static_cast<AVChromaLocation>(format_.chromaLocation)));

    const QByteArray sourceArgsUtf8 = sourceArgs.toUtf8();
    int result = avfilter_graph_create_filter(
        &source_, bufferSource, "hdr_in", sourceArgsUtf8.constData(), nullptr, graph_);
    if (result < 0) {
        error = QStringLiteral("Cannot create the HDR buffer source: %1")
            .arg(ffmpegErrorString(result));
        failureReason_ = error;
        destroyGraph();
        return false;
    }

    // Exact SDR BT.709 output. Dolby Vision RPU reshaping is enabled: the
    // filter consumes AV_FRAME_DATA_DOVI_METADATA when present and is a no-op
    // for plain HLG/PQ sources. The frame clone in process() preserves that
    // side data from the decoder.
    QString toneMapArguments = QStringLiteral("tonemapping=%1:range=tv:apply_dolbyvision=%2")
                                   .arg(tonemapping_).arg(fixedSdr_ ? 0 : 1);
    if (fixedSdr_) toneMapArguments += QStringLiteral(":peak_detect=0");
    if (gamma_ != 1.0f) {
        toneMapArguments += QStringLiteral(":gamma=%1:peak_detect=0:contrast_recovery=0").arg(gamma_);
    }
    if (outputTarget_ == OutputTarget::Hdr10Pq) {
        // HDR10 presentation: PQ BT.2020 in a 10-bit buffer.
        toneMapArguments += QStringLiteral(
            ":colorspace=bt2020nc:color_primaries=bt2020:color_trc=smpte2084:format=x2rgb10le");
    } else if (fixedSdr_ || gamma_ != 1.0f) {
        toneMapArguments += QStringLiteral(
            ":colorspace=bt709:color_primaries=bt709:color_trc=iec61966-2-1:format=bgra");
    } else {
        toneMapArguments += QStringLiteral(
            ":colorspace=bt709:color_primaries=bt709:color_trc=bt709:format=bgra");
    }
    const QByteArray toneMapArgs = toneMapArguments.toUtf8();
    AVFilterContext* tonemap = nullptr;
    result = avfilter_graph_create_filter(
        &tonemap, libplacebo, "hdr_tonemap", toneMapArgs.constData(), nullptr, graph_);
    if (result < 0) {
        error = QStringLiteral("Cannot create the libplacebo tone mapper: %1")
            .arg(ffmpegErrorString(result));
        failureReason_ = error;
        destroyGraph();
        return false;
    }

    result = avfilter_graph_create_filter(
        &sink_, bufferSink, "hdr_out", nullptr, nullptr, graph_);
    if (result < 0) {
        error = QStringLiteral("Cannot create the HDR buffer sink: %1")
            .arg(ffmpegErrorString(result));
        failureReason_ = error;
        destroyGraph();
        return false;
    }

    result = avfilter_link(source_, 0, tonemap, 0);
    if (result >= 0) {
        result = avfilter_link(tonemap, 0, sink_, 0);
    }
    if (result < 0) {
        error = QStringLiteral("Cannot link the HDR tone-map graph: %1")
            .arg(ffmpegErrorString(result));
        failureReason_ = error;
        destroyGraph();
        return false;
    }

    result = avfilter_graph_config(graph_, nullptr);
    if (result < 0) {
        // The usual cause is an unusable Vulkan device for libplacebo. Keep the
        // decoder alive and let the session report an explicit fallback status.
        error = QStringLiteral("Cannot initialise the libplacebo tone mapper: %1")
            .arg(ffmpegErrorString(result));
        failureReason_ = error;
        destroyGraph();
        return false;
    }
    return true;
}

void HdrToneMapper::setFixedSdr(bool fixed)
{
    if (fixedSdr_ == fixed) return;
    fixedSdr_ = fixed;
    destroyGraph();
}

bool HdrToneMapper::process(
    const AVFrame* input, std::vector<AVFrame*>& outputs, QString& error,
    std::vector<FrameRecord>* records, VcsHdrDecision decision)
{
    if (!input) {
        error = QStringLiteral("HDR tone mapper received a null frame.");
        return false;
    }
    if (!hasFormat_) {
        error = QStringLiteral("HDR tone mapper is not configured.");
        return false;
    }
    if (!graph_) {
        if (!buildGraph(error)) {
            return false;
        }
        // A rebuilt graph starts a fresh timeline.
        pendingInputs_.clear();
        hasLastInputPts_ = false;
        ptsMatchingVerified_ = false;
    }

    AVFrame* staged = av_frame_clone(input);
    if (!staged) {
        error = QStringLiteral("av_frame_clone failed for the HDR input frame.");
        return false;
    }
    // Stamp the negotiated source tags onto the frame so libplacebo sees the
    // same primaries/transfer/range the graph was configured with, even when the
    // decoder left them unspecified on individual frames.
    staged->color_trc = static_cast<AVColorTransferCharacteristic>(format_.colorTransfer);
    staged->color_primaries = static_cast<AVColorPrimaries>(format_.colorPrimaries);
    staged->colorspace = static_cast<AVColorSpace>(format_.colorSpace);
    staged->color_range = static_cast<AVColorRange>(format_.colorRange);
    if (format_.chromaLocation >= 0) {
        staged->chroma_location = static_cast<AVChromaLocation>(format_.chromaLocation);
    }

    if (fixedSdr_) {
        av_frame_remove_side_data(staged, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
        av_frame_remove_side_data(staged, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
        av_frame_remove_side_data(staged, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
        av_frame_remove_side_data(staged, AV_FRAME_DATA_DYNAMIC_HDR_VIVID);
        av_frame_remove_side_data(staged, AV_FRAME_DATA_AMBIENT_VIEWING_ENVIRONMENT);
    }
    const qint64 inputPts = staged->pts;
    const int addResult = av_buffersrc_add_frame_flags(
        source_, staged, AV_BUFFERSRC_FLAG_KEEP_REF);
    av_frame_free(&staged);
    if (addResult < 0) {
        error = QStringLiteral("libplacebo rejected the HDR frame: %1")
            .arg(ffmpegErrorString(addResult));
        destroyGraph();
        pendingInputs_.clear();
        hasLastInputPts_ = false;
        return false;
    }
    // libplacebo is asynchronous: this frame's output usually arrives with the
    // next input. Remember the PTS so a late output can be matched to the input
    // that produced it, and stale pre-seek outputs can be discarded.
    FrameRecord record;
    if (records) {
        record.source = extractHdrFrameMetadata(input);
        decision.path = outputTarget_ == OutputTarget::Hdr10Pq ? VCS_HDR_FILTER_PQ : VCS_HDR_FILTER_SDR;
        if (!fixedSdr_ && record.source.dolbyVision) {
            decision.metadata = VCS_HDR_METADATA_FILTER_DOLBY_VISION;
        }
        record.decision = decision;
    }
    pendingInputs_.push_back({inputPts, std::move(record)});
    if (inputPts != AV_NOPTS_VALUE) {
        lastInputPts_ = inputPts;
        hasLastInputPts_ = true;
    }

    if (!drain(outputs, error)) {
        destroyGraph();
        pendingInputs_.clear();
        hasLastInputPts_ = false;
        return false;
    }
    retainMatchedOutputs(outputs, records);
    return true;
}

bool HdrToneMapper::flush(std::vector<AVFrame*>& outputs, QString& error, std::vector<FrameRecord>* records)
{
    if (!graph_) {
        pendingInputs_.clear();
        hasLastInputPts_ = false;
        return true;
    }
    const int result = av_buffersrc_add_frame_flags(source_, nullptr, 0);
    if (result < 0 && result != AVERROR_EOF) {
        error = QStringLiteral("Cannot flush the HDR tone mapper: %1")
            .arg(ffmpegErrorString(result));
        destroyGraph();
        pendingInputs_.clear();
        hasLastInputPts_ = false;
        return false;
    }
    const bool drained = drain(outputs, error);
    if (drained) {
        retainMatchedOutputs(outputs, records);
    }
    pendingInputs_.clear();
    hasLastInputPts_ = false;
    ptsMatchingVerified_ = false;
    // A filter graph is not reusable after end-of-stream. Release it; process()
    // rebuilds it if playback restarts from a seek.
    destroyGraph();
    return drained;
}

void HdrToneMapper::prepareForSeek(qint64 targetPts)
{
    // A seek is a timestamp discontinuity for libplacebo: its internal queue
    // keeps the old timeline, so a forward step can produce outputs whose PTS no
    // longer matches the pending input list and every completion is discarded as
    // stale. Rebuilding the graph on any seek keeps step/seek deterministic; the
    // cost is one graph rebuild per seek, not per frame.
    Q_UNUSED(targetPts);
    reset();
}

void HdrToneMapper::reset()
{
    destroyGraph();
    pendingInputs_.clear();
    hasLastInputPts_ = false;
    lastInputPts_ = 0;
    ptsMatchingVerified_ = false;
    discardedOutputCount_ = 0;
    hasFormat_ = false;
    failureReason_.clear();
}

bool HdrToneMapper::drain(std::vector<AVFrame*>& outputs, QString& error)
{
    for (;;) {
        AVFrame* toneMapped = av_frame_alloc();
        if (!toneMapped) {
            error = QStringLiteral("av_frame_alloc failed for the SDR output frame.");
            return false;
        }
        const int result = av_buffersink_get_frame(sink_, toneMapped);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) {
            av_frame_free(&toneMapped);
            return true;
        }
        if (result < 0) {
            av_frame_free(&toneMapped);
            error = QStringLiteral("libplacebo tone mapping failed: %1")
                .arg(ffmpegErrorString(result));
            return false;
        }
        outputs.push_back(toneMapped);
    }
}

void HdrToneMapper::retainMatchedOutputs(std::vector<AVFrame*>& outputs, std::vector<FrameRecord>* records)
{
    std::vector<AVFrame*> matched;
    matched.reserve(outputs.size());
    for (AVFrame* frame : outputs) {
        if (pendingInputs_.empty()) {
            // No input is waiting for this output; it belongs to a discarded
            // pre-seek graph state.
            av_frame_free(&frame);
            ++discardedOutputCount_;
            continue;
        }
        const qint64 outputPts = frame->pts;
        auto position = pendingInputs_.end();
        bool matchedByPts = false;
        if (outputPts != AV_NOPTS_VALUE) {
            position = std::find_if(pendingInputs_.begin(), pendingInputs_.end(),
                                    [outputPts](const auto& input) { return input.pts == outputPts; });
            matchedByPts = position != pendingInputs_.end();
        }
        if (position == pendingInputs_.end()) {
            if (!ptsMatchingVerified_) {
                // Missing timestamps, or a filter that has not yet proven it
                // preserves input PTS: pair in FIFO order so the preview cannot
                // freeze. Once a PTS match succeeds, stale pre-seek completions
                // are dropped instead.
                position = pendingInputs_.begin();
            } else {
                // A different timestamp means this completion predates the last
                // decoder seek. Drop it rather than display a pre-seek frame.
                av_frame_free(&frame);
                ++discardedOutputCount_;
                continue;
            }
        }
        // Carry the matched input timestamp onto the output frame. libplacebo
        // outputs frequently have AV_NOPTS_VALUE or a graph-relative PTS, which
        // makes every tone-mapped frame look like PTS 0 downstream and breaks
        // frame stepping (all candidates compare equal to the step base).
        if (position->pts != AV_NOPTS_VALUE) {
            frame->pts = position->pts;
            // Filter outputs can keep a stale best_effort_timestamp of 0; the
            // decoder prefers it over pts, so it must be updated too.
            frame->best_effort_timestamp = position->pts;
        }
        if (matchedByPts) {
            ptsMatchingVerified_ = true;
        }
        if (records) records->push_back(std::move(position->record));
        pendingInputs_.erase(pendingInputs_.begin(), std::next(position));
        matched.push_back(frame);
    }
    outputs.swap(matched);
}

void HdrToneMapper::destroyGraph()
{
    // avfilter_graph_free also frees the child filter contexts.
    source_ = nullptr;
    sink_ = nullptr;
    if (graph_) {
        avfilter_graph_free(&graph_);
    }
    graph_ = nullptr;
}

} // namespace vcs
