#include "media/hdr_metadata.h"

extern "C" {
#include <libavutil/frame.h>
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
