#pragma once

#include <stdbool.h>

typedef enum VcsHdrMetadataUse {
    VCS_HDR_METADATA_NONE,
    VCS_HDR_METADATA_DOLBY_VISION,
    VCS_HDR_METADATA_HDR10PLUS_SCENE,
    VCS_HDR_METADATA_HDR10PLUS_CURVE,
    VCS_HDR_METADATA_CUVA_STATISTICS,
    VCS_HDR_METADATA_FILTER_DOLBY_VISION,
} VcsHdrMetadataUse;

typedef enum VcsHdrPath {
    VCS_HDR_DIRECT,
    VCS_HDR_NATIVE_SDR,
    VCS_HDR_FILTER_SDR,
    VCS_HDR_FILTER_PQ,
} VcsHdrPath;

typedef enum VcsHdrToneMap {
    VCS_HDR_TONE_NONE = -1,
    VCS_HDR_TONE_AUTO = 0,
    VCS_HDR_TONE_BT2390 = 1,
    VCS_HDR_TONE_BT2446A = 2,
    VCS_HDR_TONE_HABLE = 3,
    VCS_HDR_TONE_MOBIUS = 4,
    VCS_HDR_TONE_SDR_REFERENCE = 5,
    VCS_HDR_TONE_ST2094_40 = 6,
    VCS_HDR_TONE_P84_SDR = 7,
    VCS_HDR_TONE_HLG_SDR = 8,
} VcsHdrToneMap;

static inline float vcs_hdr_sdr_gamma(int mode)
{
    switch (mode) {
    case VCS_HDR_TONE_P84_SDR: return 0.8f;
    case VCS_HDR_TONE_HLG_SDR: return 0.64f;
    default: return 1.0f;
    }
}

typedef struct VcsHdrDecision {
    VcsHdrPath path;
    VcsHdrMetadataUse metadata;
    int tone_map_mode;
    bool fixed_sdr;
    bool fallback;
    bool cpu_pixel_transfer;
} VcsHdrDecision;

#ifdef __cplusplus
namespace vcs {
const char* hdrPathName(VcsHdrPath path);
const char* hdrMetadataUseName(VcsHdrMetadataUse use);
const char* hdrToneMapName(int mode);
int requestedHdrOutput(int preference, bool hasHdrSource, bool fixedSdr);
int effectiveHdrOutput(int requested, bool displayHdr, bool sharedSdrGrid, bool rejected);
}
#endif
