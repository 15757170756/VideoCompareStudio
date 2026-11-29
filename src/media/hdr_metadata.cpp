#include "media/hdr_metadata.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/hdr_dynamic_vivid_metadata.h>
}

namespace vcs {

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
            if (peak.den > 0) {
                info.vividPeakNits = static_cast<double>(peak.num) / peak.den;
            }
        }
    }
    return info;
}

QString doviStatusText(int profile)
{
    if (profile == 8) {
        return QStringLiteral(" · DV P8 RPU applied");
    }
    if (profile > 0) {
        return QStringLiteral(" · DV P%1 base layer only (RPU not validated)").arg(profile);
    }
    return {};
}

} // namespace vcs
