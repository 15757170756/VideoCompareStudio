#include "hdr/pipeline/placebo_metadata.h"

static float scene_nits(AVRational value)
{
    return value.den > 0 && value.num > 0 && value.num <= value.den
        ? 10000.0f * value.num / value.den : 0.0f;
}

// Use ST 2094-40 scene luminance for BT.2390, not the targeted display peak.
// Multi-window transforms are not implemented.
bool vcs_map_hdr10plus_scene(const AVDynamicHDRPlus *plus, struct pl_hdr_metadata *hdr)
{
    if (plus->num_windows != 1 || plus->application_version > 1) return false;
    const AVHDRPlusColorTransformParams *window = &plus->params[0];
    const unsigned count = window->num_distribution_maxrgb_percentiles;
    const float fallback = count && count <= sizeof(window->distribution_maxrgb) / sizeof(window->distribution_maxrgb[0])
        ? scene_nits(window->distribution_maxrgb[count - 1].percentile) : 0.0f;
    float peaks[3];
    float max = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float value = scene_nits(window->maxscl[i]);
        peaks[i] = value ? value : fallback;
        if (peaks[i] > max) max = peaks[i];
    }
    const float average = scene_nits(window->average_maxrgb);
    // libplacebo requires both a peak and an average for HDR10+ metadata.
    if (!max || !average || average > max) return false;
    for (int i = 0; i < 3; ++i) hdr->scene_max[i] = peaks[i];
    hdr->scene_avg = average;
    return true;
}

// Called after the scene mapper accepted the application and window.
bool vcs_map_hdr10plus_curve(const AVDynamicHDRPlus *plus, struct pl_hdr_metadata *hdr)
{
    const AVHDRPlusColorTransformParams *w = &plus->params[0];
    const AVRational target = plus->targeted_system_display_maximum_luminance;
    const unsigned n = w->num_bezier_curve_anchors;
    if (w->tone_mapping_flag != 1 || target.den <= 0 || target.num <= 0 ||
        av_q2d(target) > 10000.0 || !vcs_hdr_unit_interval(w->knee_point_x) ||
        !vcs_hdr_unit_interval(w->knee_point_y) || w->knee_point_x.num >= w->knee_point_x.den ||
        n == 0 || n > sizeof(hdr->ootf.anchors) / sizeof(hdr->ootf.anchors[0]))
        return false;
    struct pl_hdr_bezier curve = {
        .target_luma = av_q2d(target), .knee_x = av_q2d(w->knee_point_x),
        .knee_y = av_q2d(w->knee_point_y), .num_anchors = n,
    };
    for (unsigned i = 0; i < n; ++i) {
        if (!vcs_hdr_unit_interval(w->bezier_curve_anchors[i])) return false;
        curve.anchors[i] = av_q2d(w->bezier_curve_anchors[i]);
        if (i && curve.anchors[i] < curve.anchors[i - 1]) return false;
    }
    hdr->ootf = curve;
    return true;
}
