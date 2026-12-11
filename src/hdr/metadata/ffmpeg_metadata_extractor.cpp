#include "hdr/metadata/hdr_metadata.h"

extern "C" {
#include "hdr/metadata/ffmpeg_metadata_view.h"
}

namespace vcs {

template <typename T>
static std::shared_ptr<const T> retainSideData(
    const AVFrame* frame, AVFrameSideDataType type, unsigned& present, HdrBlock block)
{
    const auto* side = av_frame_get_side_data(frame, type);
    if (!side) return {};
    present |= block;
    if (!vcs_hdr_has_size(side, sizeof(T)) || !side->buf) return {};
    auto* ref = av_buffer_ref(side->buf);
    if (!ref) return {};
    std::shared_ptr<AVBufferRef> buffer(ref, [](AVBufferRef* value) { av_buffer_unref(&value); });
    return {std::move(buffer), reinterpret_cast<const T*>(side->data)};
}

HdrFrameMetadata extractHdrFrameMetadata(const AVFrame* frame)
{
    if (!frame) return {};
    HdrFrameMetadata metadata;
    metadata.primaries = frame->color_primaries;
    metadata.transfer = frame->color_trc;
    metadata.matrix = frame->colorspace;
    metadata.range = frame->color_range;
    auto& present = metadata.present;
    metadata.mastering = retainSideData<AVMasteringDisplayMetadata>(
        frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, present, HdrMastering);
    metadata.light = retainSideData<AVContentLightMetadata>(
        frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL, present, HdrContentLight);
    metadata.dolbyVision = retainSideData<AVDOVIMetadata>(
        frame, AV_FRAME_DATA_DOVI_METADATA, present, HdrDolbyVision);
    metadata.hdr10Plus = retainSideData<AVDynamicHDRPlus>(
        frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS, present, Hdr10Plus);
    metadata.vivid = retainSideData<AVDynamicHDRVivid>(
        frame, AV_FRAME_DATA_DYNAMIC_HDR_VIVID, present, HdrVivid);
    metadata.ambient = retainSideData<AVAmbientViewingEnvironment>(
        frame, AV_FRAME_DATA_AMBIENT_VIEWING_ENVIRONMENT, present, HdrAmbient);
    return metadata;
}

DynamicHdrFlags detectDynamicHdr(const AVFrame* frame)
{
    DynamicHdrFlags flags;
    if (!frame) {
        return flags;
    }
    flags.dovi = av_frame_get_side_data(frame, AV_FRAME_DATA_DOVI_METADATA) != nullptr;
    flags.hdr10Plus = av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS) != nullptr;
    flags.vivid = av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_VIVID) != nullptr;
    return flags;
}

HdrDynamicInfo parseHdrDynamic(const AVFrame* frame)
{
    HdrDynamicInfo info;
    if (!frame) {
        return info;
    }
    if (const AVFrameSideData* side =
            av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS)) {
        if (side->data && side->size >= sizeof(AVDynamicHDRPlus)) {
            const auto* hdrPlus = reinterpret_cast<const AVDynamicHDRPlus*>(side->data);
            info.hdr10Plus = true;
            const AVRational peak = hdrPlus->targeted_system_display_maximum_luminance;
            if (peak.den > 0) {
                info.hdr10PlusPeakNits = static_cast<double>(peak.num) / peak.den;
            }
        }
    }
    if (const AVFrameSideData* side =
            av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_VIVID)) {
        if (side->data && side->size >= sizeof(AVDynamicHDRVivid)) {
            const auto* vivid = reinterpret_cast<const AVDynamicHDRVivid*>(side->data);
            info.vivid = true;
            const AVRational peak =
                vivid->params[0].tm_params[0].targeted_system_display_maximum_luminance;
            if (vivid->num_windows == 1 && vivid->params[0].tone_mapping_mode_flag == 1
                && vivid->params[0].tone_mapping_param_num > 0
                && vivid->params[0].tone_mapping_param_num <= 2
                && peak.den > 0 && peak.num >= 0 && peak.num <= peak.den) {
                info.vividTargetPeakNormalized = static_cast<double>(peak.num) / peak.den;
            }
        }
    }
    return info;
}

QString doviStatusText(int profile, int baseLayerCompatibilityId)
{
    if (profile == 8) {
        switch (baseLayerCompatibilityId) {
        case 1: return QStringLiteral(" · DV P8.1 (HDR10 base) RPU enabled");
        case 2: return QStringLiteral(" · DV P8.2 (SDR base) RPU enabled");
        case 4: return QStringLiteral(" · DV P8.4 (HLG base) RPU enabled");
        default: return QStringLiteral(" · DV P8 RPU enabled");
        }
    }
    if (profile == 5) {
        return QStringLiteral(" · DV P5 RPU enabled (no compatible base layer)");
    }
    if (profile > 0) {
        return QStringLiteral(" · DV P%1 base layer only (RPU not validated)").arg(profile);
    }
    return {};
}

} // namespace vcs
