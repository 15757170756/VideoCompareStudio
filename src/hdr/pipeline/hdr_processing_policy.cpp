#include "hdr/pipeline/hdr_processing_policy.h"

namespace vcs {

const char* hdrPathName(VcsHdrPath path)
{
    switch (path) {
    case VCS_HDR_DIRECT: return "direct";
    case VCS_HDR_NATIVE_SDR: return "d3d11-sdr";
    case VCS_HDR_FILTER_SDR: return "filter-sdr";
    case VCS_HDR_FILTER_PQ: return "filter-pq";
    }
    return "unknown";
}

const char* hdrMetadataUseName(VcsHdrMetadataUse use)
{
    switch (use) {
    case VCS_HDR_METADATA_NONE: return "none";
    case VCS_HDR_METADATA_DOLBY_VISION: return "dolby-vision";
    case VCS_HDR_METADATA_HDR10PLUS_SCENE: return "hdr10plus-scene";
    case VCS_HDR_METADATA_HDR10PLUS_CURVE: return "hdr10plus-curve";
    case VCS_HDR_METADATA_CUVA_STATISTICS: return "cuva-statistics";
    case VCS_HDR_METADATA_FILTER_DOLBY_VISION: return "dolby-vision-via-filter";
    }
    return "unknown";
}

const char* hdrToneMapName(int mode)
{
    switch (mode) {
    case VCS_HDR_TONE_NONE: return "none";
    case VCS_HDR_TONE_AUTO: return "auto";
    case VCS_HDR_TONE_BT2390: return "bt.2390";
    case VCS_HDR_TONE_BT2446A: return "bt.2446a";
    case VCS_HDR_TONE_HABLE: return "hable";
    case VCS_HDR_TONE_MOBIUS: return "mobius";
    case VCS_HDR_TONE_SDR_REFERENCE: return "bt.2446a-sdr-reference";
    case VCS_HDR_TONE_ST2094_40: return "st2094-40";
    case VCS_HDR_TONE_P84_SDR: return "bt.2446a-p8.4";
    case VCS_HDR_TONE_HLG_SDR: return "bt.2446a-hlg";
    }
    return "unknown";
}

int requestedHdrOutput(int preference, bool hasHdrSource, bool fixedSdr)
{
    if (preference == 0 && hasHdrSource && !fixedSdr) return 2; // scRGB
    return preference >= 2 ? preference : 0;
}

int effectiveHdrOutput(int requested, bool displayHdr, bool sharedSdrGrid, bool rejected)
{
    return displayHdr && !sharedSdrGrid && !rejected ? requested : 0;
}

}
