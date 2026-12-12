#include "media/media_probe.h"

#include <QFileInfo>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/packet.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/pixdesc.h>
#include <libavutil/mathematics.h>
#include <libavutil/pixfmt.h>
}

namespace vcs {
namespace {

QString chromaName(const AVPixFmtDescriptor* descriptor)
{
    if (!descriptor || descriptor->nb_components < 3) {
        return QStringLiteral("unknown");
    }
    if (descriptor->log2_chroma_w == 1 && descriptor->log2_chroma_h == 1) {
        return QStringLiteral("4:2:0");
    }
    if (descriptor->log2_chroma_w == 1 && descriptor->log2_chroma_h == 0) {
        return QStringLiteral("4:2:2");
    }
    if (descriptor->log2_chroma_w == 0 && descriptor->log2_chroma_h == 0) {
        return QStringLiteral("4:4:4");
    }
    return QStringLiteral("other");
}

int pixelFormatBitDepth(const AVPixFmtDescriptor* descriptor)
{
    if (!descriptor || descriptor->nb_components <= 0) {
        return 0;
    }
    int depth = 0;
    for (int i = 0; i < descriptor->nb_components; ++i) {
        depth = qMax(depth, descriptor->comp[i].depth);
    }
    return depth;
}

} // namespace

MediaProbeResult SceneMediaProbe::probe(const QString& path)
{
    const QFileInfo file(path);
    const QString key = file.absoluteFilePath();
    const auto size = file.size();
    const auto modified = file.lastModified();
    const bool regularFile = file.isFile() && file.isReadable();
    if (const auto* saved = cache_.object(key);
        saved && regularFile && modified.isValid() && saved->size == size && saved->modified == modified) {
        return saved->result;
    }
    cache_.remove(key);
    auto result = MediaProbe{}.probe(path);
    const QFileInfo after(path);
    if (result.ok && regularFile && modified.isValid() && after.size() == size && after.lastModified() == modified) {
        cache_.insert(key, new Entry{size, modified, result});
    }
    return result;
}

MediaProbeResult MediaProbe::probe(const QString& filePath) const
{
    MediaProbeResult result;
    AVFormatContext* formatContext = nullptr;

    const QByteArray encodedPath = QFileInfo(filePath).absoluteFilePath().toUtf8();
    int status = avformat_open_input(&formatContext, encodedPath.constData(), nullptr, nullptr);
    if (status < 0) {
        result.error = QStringLiteral("FFmpeg could not open this file (error %1).").arg(status);
        return result;
    }

    status = avformat_find_stream_info(formatContext, nullptr);
    if (status < 0) {
        result.error = QStringLiteral("FFmpeg could not read stream information (error %1).").arg(status);
        avformat_close_input(&formatContext);
        return result;
    }

    const int streamIndex = av_find_best_stream(
        formatContext, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (streamIndex < 0) {
        result.error = QStringLiteral("No video stream was found in this file.");
        avformat_close_input(&formatContext);
        return result;
    }

    // FFmpeg 9 takes a non-const AVStream* in av_guess_frame_rate().
    AVStream* stream = formatContext->streams[streamIndex];
    const AVCodecParameters* parameters = stream->codecpar;
    const auto pixelFormat = static_cast<AVPixelFormat>(parameters->format);
    const AVPixFmtDescriptor* descriptor = parameters->format >= 0
        ? av_pix_fmt_desc_get(pixelFormat) : nullptr;

    MediaMetadata metadata;
    const QFileInfo info(filePath);
    metadata.filePath = info.absoluteFilePath();
    metadata.fileName = info.fileName();
    metadata.codecId = static_cast<int>(parameters->codec_id);
    metadata.codecName = QString::fromLatin1(avcodec_get_name(parameters->codec_id));
    metadata.profile = parameters->profile;
    if (const char* profile = avcodec_profile_name(parameters->codec_id, parameters->profile)) {
        metadata.profileName = QString::fromLatin1(profile);
    }
    metadata.streamIndex = streamIndex;
    metadata.width = parameters->width;
    metadata.height = parameters->height;
    metadata.hasVideo = true;
    metadata.pixelFormat = descriptor
        ? QString::fromLatin1(av_get_pix_fmt_name(pixelFormat))
        : QStringLiteral("unknown");
    metadata.chromaSubsampling = chromaName(descriptor);
    metadata.bitDepth = parameters->bits_per_raw_sample > 0
        ? parameters->bits_per_raw_sample : pixelFormatBitDepth(descriptor);
    metadata.colorPrimaries = static_cast<int>(parameters->color_primaries);
    metadata.colorTransfer = static_cast<int>(parameters->color_trc);
    metadata.colorSpace = static_cast<int>(parameters->color_space);
    metadata.colorRange = static_cast<int>(parameters->color_range);
    metadata.isHdr = parameters->color_trc == AVCOL_TRC_SMPTE2084
        || parameters->color_trc == AVCOL_TRC_ARIB_STD_B67;
    for (int i = 0; i < parameters->nb_coded_side_data; ++i) {
        const AVPacketSideData& side = parameters->coded_side_data[i];
        if (side.type == AV_PKT_DATA_DOVI_CONF
            && side.size >= sizeof(AVDOVIDecoderConfigurationRecord)) {
            const auto* record =
                reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(side.data);
            metadata.dvProfile = record->dv_profile;
            // Profile 5 has no backward-compatible HDR10/HLG base layer and
            // can omit conventional CICP transfer tags entirely.
            if (metadata.dvProfile == 5) metadata.isHdr = true;
            metadata.dvLevel = record->dv_level;
            metadata.dvCompatibilityId = record->dv_bl_signal_compatibility_id;
            metadata.dvElPresent = record->el_present_flag != 0;
            break;
        }
    }

    metadata.timeBaseNum = stream->time_base.num;
    metadata.timeBaseDen = stream->time_base.den;
    if (stream->start_time != AV_NOPTS_VALUE && stream->time_base.den != 0) {
        metadata.startTimeUs = av_rescale_q(stream->start_time, stream->time_base, AV_TIME_BASE_Q);
    }

    const AVRational averageRate = stream->avg_frame_rate;
    const AVRational nominalRate = stream->r_frame_rate;
    if (averageRate.num > 0 && averageRate.den > 0) {
        metadata.frameRate = av_q2d(averageRate);
    } else {
        const AVRational guessed = av_guess_frame_rate(formatContext, stream, nullptr);
        if (guessed.num > 0 && guessed.den > 0) {
            metadata.frameRate = av_q2d(guessed);
        }
    }
    if (nominalRate.num > 0 && nominalRate.den > 0) {
        metadata.nominalFrameRate = av_q2d(nominalRate);
    }
    if (averageRate.num > 0 && averageRate.den > 0
        && nominalRate.num > 0 && nominalRate.den > 0) {
        metadata.variableFrameRate = av_cmp_q(averageRate, nominalRate) != 0;
    }

    if (stream->duration != AV_NOPTS_VALUE && stream->time_base.den != 0) {
        metadata.durationSeconds = static_cast<double>(stream->duration) * av_q2d(stream->time_base);
    } else if (formatContext->duration != AV_NOPTS_VALUE) {
        metadata.durationSeconds = static_cast<double>(formatContext->duration)
            / static_cast<double>(AV_TIME_BASE);
    }

    result.metadata = metadata;
    result.ok = true;
    avformat_close_input(&formatContext);
    return result;
}

} // namespace vcs
