#pragma once

#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/hdr_dynamic_vivid_metadata.h>
#include <libplacebo/colorspace.h>

static inline bool vcs_hdr_unit_interval(AVRational value)
{
    return value.den > 0 && value.num >= 0 && value.num <= value.den;
}

bool vcs_map_hdr10plus_scene(const AVDynamicHDRPlus *plus, struct pl_hdr_metadata *hdr);
bool vcs_map_hdr10plus_curve(const AVDynamicHDRPlus *plus, struct pl_hdr_metadata *hdr);
bool vcs_map_cuva_statistics(const AVDynamicHDRVivid *vivid, struct pl_hdr_metadata *hdr);
