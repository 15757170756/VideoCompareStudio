#include "hdr/pipeline/placebo_metadata.h"

// T/UWA 005.1 Appendix A carries MaxRGB statistics in normalized PQ even
// for HLG input. These are not the target-display or authored-curve fields.
bool vcs_map_cuva_statistics(const AVDynamicHDRVivid *vivid, struct pl_hdr_metadata *hdr)
{
    if (vivid->system_start_code != 1 || vivid->num_windows != 1) return false;
    const AVRational maximum = vivid->params[0].maximum_maxrgb;
    const AVRational average = vivid->params[0].average_maxrgb;
    if (!vcs_hdr_unit_interval(maximum) || !vcs_hdr_unit_interval(average) || average.num == 0 ||
        av_cmp_q(average, maximum) > 0) return false;
    const float max_nits = pl_hdr_rescale(PL_HDR_PQ, PL_HDR_NITS, av_q2d(maximum));
    hdr->scene_max[0] = hdr->scene_max[1] = hdr->scene_max[2] = max_nits;
    hdr->scene_avg = pl_hdr_rescale(PL_HDR_PQ, PL_HDR_NITS, av_q2d(average));
    return true;
}
