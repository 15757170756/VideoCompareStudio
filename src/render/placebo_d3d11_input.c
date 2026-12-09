#include "placebo_d3d11_input.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <libplacebo/renderer.h>
#include <libavutil/frame.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/hdr_dynamic_vivid_metadata.h>
#include <libplacebo/d3d11.h>
#include <libplacebo/utils/libav.h>

struct VcsPlaceboD3D11 {
    pl_d3d11 d3d;
    pl_renderer renderer;
};

struct VcsPlaceboPlanes {
    pl_tex y, uv;
};

struct VcsPlaceboInput {
    ID3D11Texture2D *texture;
    D3D11_TEXTURE2D_DESC description;
    struct VcsPlaceboPlanes planes[];
};

struct VcsPlaceboOutput {
    pl_tex wrapped;
};

void vcs_placebo_d3d11_release_input(struct VcsPlaceboD3D11 *bridge, struct VcsPlaceboInput **input)
{
    if (!input || !*input) return;
    struct VcsPlaceboInput *cached = *input;
    for (unsigned slice = 0; slice < cached->description.ArraySize; ++slice) {
        pl_tex_destroy(bridge->d3d->gpu, &cached->planes[slice].uv);
        pl_tex_destroy(bridge->d3d->gpu, &cached->planes[slice].y);
    }
    free(cached);
    *input = NULL;
}

void vcs_placebo_d3d11_release_output(struct VcsPlaceboD3D11 *bridge, struct VcsPlaceboOutput **output)
{
    if (!output || !*output) return;
    pl_tex_destroy(bridge->d3d->gpu, &(*output)->wrapped);
    free(*output);
    *output = NULL;
}

struct VcsPlaceboD3D11 *vcs_placebo_d3d11_create(ID3D11Device *device)
{
    if (!device) return NULL;
    struct VcsPlaceboD3D11 *bridge = calloc(1, sizeof(*bridge));
    if (!bridge) return NULL;
    bridge->d3d = pl_d3d11_create(NULL, &(struct pl_d3d11_params) {.device = device});
    if (bridge->d3d) bridge->renderer = pl_renderer_create(NULL, bridge->d3d->gpu);
    if (bridge->renderer) return bridge;
    vcs_placebo_d3d11_destroy(bridge);
    return NULL;
}

void vcs_placebo_d3d11_destroy(struct VcsPlaceboD3D11 *bridge)
{
    if (!bridge) return;
    pl_renderer_destroy(&bridge->renderer);
    pl_d3d11_destroy(&bridge->d3d);
    free(bridge);
}

static float scene_nits(AVRational value)
{
    return value.den > 0 && value.num > 0 && value.num <= value.den
        ? 10000.0f * value.num / value.den : 0.0f;
}

// Use ST 2094-40 scene luminance for BT.2390, not the targeted display peak.
// The authored Bézier curve and multi-window transforms are not implemented.
static bool map_hdr10plus_scene(const AVFrame *frame, struct pl_hdr_metadata *hdr)
{
    if (frame->color_trc != AVCOL_TRC_SMPTE2084) return false;
    const AVFrameSideData *sd = av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
    if (!sd || !sd->data || sd->size < sizeof(AVDynamicHDRPlus)) return false;
    const AVDynamicHDRPlus *plus = (const AVDynamicHDRPlus *) sd->data;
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

static bool unit_interval(AVRational value)
{
    return value.den > 0 && value.num >= 0 && value.num <= value.den;
}

// Only called after map_hdr10plus_scene validated the side-data buffer.
static bool map_hdr10plus_curve(const AVFrame *frame, struct pl_hdr_metadata *hdr)
{
    const AVFrameSideData *sd = av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
    const AVDynamicHDRPlus *plus = (const AVDynamicHDRPlus *) sd->data;
    const AVHDRPlusColorTransformParams *w = &plus->params[0];
    const AVRational target = plus->targeted_system_display_maximum_luminance;
    const unsigned n = w->num_bezier_curve_anchors;
    if (w->tone_mapping_flag != 1 || target.den <= 0 || target.num <= 0 ||
        av_q2d(target) > 10000.0 || !unit_interval(w->knee_point_x) ||
        !unit_interval(w->knee_point_y) || w->knee_point_x.num >= w->knee_point_x.den ||
        n == 0 || n > sizeof(hdr->ootf.anchors) / sizeof(hdr->ootf.anchors[0]))
        return false;
    struct pl_hdr_bezier curve = {
        .target_luma = av_q2d(target), .knee_x = av_q2d(w->knee_point_x),
        .knee_y = av_q2d(w->knee_point_y), .num_anchors = n,
    };
    for (unsigned i = 0; i < n; ++i) {
        if (!unit_interval(w->bezier_curve_anchors[i])) return false;
        curve.anchors[i] = av_q2d(w->bezier_curve_anchors[i]);
        if (i && curve.anchors[i] < curve.anchors[i - 1]) return false;
    }
    hdr->ootf = curve;
    return true;
}

// T/UWA 005.1 Appendix A carries MaxRGB statistics in normalized PQ even
// for HLG input. These are not the target-display or authored-curve fields.
static bool map_vivid_statistics(const AVFrame *frame, struct pl_hdr_metadata *hdr)
{
    const AVFrameSideData *sd = av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_VIVID);
    if (!sd || !sd->data || sd->size < sizeof(AVDynamicHDRVivid)) return false;
    const AVDynamicHDRVivid *vivid = (const AVDynamicHDRVivid *) sd->data;
    if (vivid->system_start_code != 1 || vivid->num_windows != 1) return false;
    const AVRational maximum = vivid->params[0].maximum_maxrgb;
    const AVRational average = vivid->params[0].average_maxrgb;
    if (!unit_interval(maximum) || !unit_interval(average) || average.num == 0 ||
        av_cmp_q(average, maximum) > 0) return false;
    const float max_nits = pl_hdr_rescale(PL_HDR_PQ, PL_HDR_NITS, av_q2d(maximum));
    hdr->scene_max[0] = hdr->scene_max[1] = hdr->scene_max[2] = max_nits;
    hdr->scene_avg = pl_hdr_rescale(PL_HDR_PQ, PL_HDR_NITS, av_q2d(average));
    return true;
}

static bool render_frame(struct VcsPlaceboD3D11 *bridge, struct VcsPlaceboInput **cache, const AVFrame *frame,
                         pl_tex target, bool use_authored_curve, bool use_vivid_statistics,
                         int tone_map_mode, bool use_reference_sdr,
                         bool *vivid_statistics_used)
{
    pl_gpu gpu = bridge->d3d->gpu;
    if (!target || !target->params.renderable || !frame ||
        frame->format != AV_PIX_FMT_D3D11 || !frame->data[0] ||
        frame->color_primaries != AVCOL_PRI_BT2020 || frame->colorspace != AVCOL_SPC_BT2020_NCL ||
        (frame->color_range != AVCOL_RANGE_MPEG && frame->color_range != AVCOL_RANGE_JPEG) ||
        (frame->color_trc != AVCOL_TRC_ARIB_STD_B67 && frame->color_trc != AVCOL_TRC_SMPTE2084))
        return false;

    ID3D11Texture2D *texture = (ID3D11Texture2D *) frame->data[0];
    D3D11_TEXTURE2D_DESC desc;
    if (cache && *cache && (*cache)->texture == texture) desc = (*cache)->description;
    else texture->lpVtbl->GetDesc(texture, &desc);
    const intptr_t slice = (intptr_t) frame->data[1];
    const bool p010 = desc.Format == DXGI_FORMAT_P010;
    if ((!p010 && desc.Format != DXGI_FORMAT_NV12) || slice < 0 ||
        (uintptr_t) slice >= desc.ArraySize || !(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) ||
        frame->width <= 0 || frame->height <= 0 ||
        (unsigned) frame->width > desc.Width || (unsigned) frame->height > desc.Height)
        return false;

    struct pl_d3d11_wrap_params wrap = {
        .tex = (ID3D11Resource *) texture, .array_slice = (int) slice,
        .fmt = p010 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM,
        .w = desc.Width, .h = desc.Height,
    };
    struct VcsPlaceboPlanes temporary = {0};
    struct VcsPlaceboPlanes *planes = &temporary;
    if (cache) {
        if (*cache && (*cache)->texture != texture) vcs_placebo_d3d11_release_input(bridge, cache);
        if (!*cache && desc.ArraySize > 1) {
            *cache = calloc(1, sizeof(**cache) + desc.ArraySize * sizeof(*planes));
            if (*cache) {
                (*cache)->texture = texture;
                (*cache)->description = desc;
            }
        }
        if (*cache) planes = &(*cache)->planes[slice];
    }
    if (!planes->y) planes->y = pl_d3d11_wrap(gpu, &wrap);
    if (planes->y && !planes->uv) {
        wrap.fmt = p010 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
        wrap.w /= 2;
        wrap.h /= 2;
        planes->uv = pl_d3d11_wrap(gpu, &wrap);
    }
    pl_tex y = planes->y;
    pl_tex uv = planes->uv;
    bool ok = false;
    bool mapped_vivid = false;
    if (y && uv && y->params.sampleable && uv->params.sampleable) {
        struct pl_frame src = {
            .num_planes = 2,
            .planes = {{.texture = y, .components = 1, .component_mapping = {0}},
                       {.texture = uv, .components = 2, .component_mapping = {1, 2}}},
            .repr = {.sys = PL_COLOR_SYSTEM_BT_2020_NC, .levels = PL_COLOR_LEVELS_LIMITED,
                     .bits = {p010 ? 16 : 8, p010 ? 10 : 8, p010 ? 6 : 0}},
            .color = {.primaries = PL_COLOR_PRIM_BT_2020,
                      .transfer = frame->color_trc == AVCOL_TRC_ARIB_STD_B67 ? PL_COLOR_TRC_HLG : PL_COLOR_TRC_PQ},
            .crop = {0, 0, frame->width, frame->height},
        };
        // NV12/P010 have subsampled chroma; use the decoded sample siting.
        pl_frame_set_chroma_location(&src, pl_chroma_from_av(frame->chroma_location));
        // Keep the existing HDR defaults only for unspecified signal tags.
        if (frame->color_range != AVCOL_RANGE_UNSPECIFIED)
            src.repr.levels = pl_levels_from_av(frame->color_range);
        const enum pl_color_system matrix = pl_system_from_av(frame->colorspace);
        if (matrix != PL_COLOR_SYSTEM_UNKNOWN && matrix != PL_COLOR_SYSTEM_RGB)
            src.repr.sys = matrix;
        const enum pl_color_primaries primaries = pl_primaries_from_av(frame->color_primaries);
        if (primaries != PL_COLOR_PRIM_UNKNOWN) src.color.primaries = primaries;
        const AVFrameSideData *mastering = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
        const AVFrameSideData *light = av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
        pl_map_hdr_metadata(&src.color.hdr, &(struct pl_av_hdr_metadata) {
            .mdm = mastering && mastering->size >= sizeof(AVMasteringDisplayMetadata) ? (const AVMasteringDisplayMetadata *) mastering->data : NULL,
            .clm = light && light->size >= sizeof(AVContentLightMetadata) ? (const AVContentLightMetadata *) light->data : NULL,
        });
        struct pl_frame out = {
            .num_planes = 1,
            .planes = {{.texture = target, .components = 4, .component_mapping = {0, 1, 2, 3}}},
            .repr = pl_color_repr_rgb, .color = pl_color_space_srgb,
        };
        struct pl_render_params params = pl_render_default_params;
        struct pl_color_map_params colors = pl_color_map_default_params;
        switch (tone_map_mode) {
        case 2: colors.tone_mapping_function = &pl_tone_map_bt2446a; break;
        case 3: colors.tone_mapping_function = &pl_tone_map_hable; break;
        case 4: colors.tone_mapping_function = &pl_tone_map_mobius; break;
        default: colors.tone_mapping_function = &pl_tone_map_bt2390; break;
        }
        struct pl_color_adjustment adjustment = pl_color_adjustment_neutral;
        if (use_reference_sdr) {
            // Match mpv gpu-next's equalizer for gamma -18 and saturation -8.
            adjustment.gamma = powf(8.0f, -0.18f);
            adjustment.saturation = 0.92f;
            params.color_adjustment = &adjustment;
            colors.tone_mapping_function = &pl_tone_map_bt2446a;
        }
        struct pl_dovi_metadata dovi = {0};
        const AVFrameSideData *rpu = av_frame_get_side_data(frame, AV_FRAME_DATA_DOVI_METADATA);
        if (!use_reference_sdr && rpu && rpu->size >= sizeof(AVDOVIMetadata)) {
            pl_map_avdovi_metadata(&src.color, &src.repr, &dovi, (const AVDOVIMetadata *) rpu->data);
        } else if (!use_reference_sdr && map_hdr10plus_scene(frame, &src.color.hdr)) {
            colors.metadata = PL_HDR_METADATA_HDR10PLUS;
            if (tone_map_mode <= 1 && use_authored_curve && map_hdr10plus_curve(frame, &src.color.hdr))
                colors.tone_mapping_function = &pl_tone_map_st2094_40;
        } else if (!use_reference_sdr && use_vivid_statistics && map_vivid_statistics(frame, &src.color.hdr)) {
            mapped_vivid = true;
            // Despite the enum name this selects generic scene_max/scene_avg
            // luminance fields; no HDR10+ nor CUVA authored curve is used.
            colors.metadata = PL_HDR_METADATA_HDR10PLUS;
        }
        params.color_map_params = &colors;
        // A renderer is shared across sources; do not carry peak history between them.
        params.peak_detect_params = NULL;
        ok = pl_render_image(bridge->renderer, &src, &out, &params);
        // The decoder, mapper and compositor enqueue onto the same immediate
        // context. Resource references and slice reuse are ordered there, so
        // an explicit driver Flush per decoded frame is unnecessary.
        ok = ok && !pl_gpu_is_failed(gpu);
    }
    pl_tex_destroy(gpu, &temporary.uv);
    pl_tex_destroy(gpu, &temporary.y);
    if (vivid_statistics_used) *vivid_statistics_used = ok && mapped_vivid;
    return ok;
}

bool vcs_placebo_d3d11_render_cached(struct VcsPlaceboD3D11 *bridge,
                                     struct VcsPlaceboInput **cache, const AVFrame *frame,
                                     struct VcsPlaceboOutput **output, ID3D11Texture2D *target, bool use_authored_curve,
                                     bool use_vivid_statistics, int tone_map_mode, bool use_reference_sdr,
                                     bool *vivid_statistics_used)
{
    if (vivid_statistics_used) *vivid_statistics_used = false;
    if (!bridge || !target || !frame || frame->format != AV_PIX_FMT_D3D11 || !frame->data[0])
        return false;
    ID3D11Texture2D *input = (ID3D11Texture2D *) frame->data[0];
    if (!cache || !*cache || (*cache)->texture != input) {
        ID3D11Device *device = NULL;
        input->lpVtbl->GetDevice(input, &device);
        bool same = device == bridge->d3d->device;
        device->lpVtbl->Release(device);
        if (!same) return false;
    }

    pl_gpu gpu = bridge->d3d->gpu;
    pl_tex temporary = NULL;
    pl_tex out = output && *output ? (*output)->wrapped : NULL;
    if (!out) {
        ID3D11Device *device = NULL;
        target->lpVtbl->GetDevice(target, &device);
        bool same = device == bridge->d3d->device;
        device->lpVtbl->Release(device);
        if (!same) return false;
        D3D11_TEXTURE2D_DESC desc;
        target->lpVtbl->GetDesc(target, &desc);
        if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM || desc.ArraySize != 1 ||
            !(desc.BindFlags & D3D11_BIND_RENDER_TARGET)) return false;
        temporary = out = pl_d3d11_wrap(gpu, &(struct pl_d3d11_wrap_params) {
            .tex = (ID3D11Resource *) target,
        });
        if (out && output) {
            *output = malloc(sizeof(**output));
            if (*output) {
                (*output)->wrapped = out;
                temporary = NULL;
            }
        }
    }
    bool ok = out && render_frame(bridge, cache, frame, out, use_authored_curve,
                                 use_vivid_statistics, tone_map_mode, use_reference_sdr, vivid_statistics_used);
    pl_tex_destroy(gpu, &temporary);
    return ok;
}

bool vcs_placebo_d3d11_render(struct VcsPlaceboD3D11 *bridge,
                              const AVFrame *frame, ID3D11Texture2D *target,
                              bool use_authored_curve, bool use_vivid_statistics,
                              bool *vivid_statistics_used)
{
    return vcs_placebo_d3d11_render_cached(bridge, NULL, frame, NULL, target,
                                          use_authored_curve, use_vivid_statistics, 1, false, vivid_statistics_used);
}
