#include "placebo_d3d11_input.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <libplacebo/renderer.h>
#include "hdr/metadata/ffmpeg_metadata_view.h"
#include "hdr/pipeline/placebo_metadata.h"
#include <libplacebo/d3d11.h>
#include <libplacebo/utils/libav.h>

struct VcsPlaceboD3D11 {
    pl_d3d11 d3d;
    pl_renderer renderer;
    bool vivid_viewport;
};

void vcs_placebo_d3d11_set_vivid_viewport(struct VcsPlaceboD3D11 *bridge, bool enabled)
{
    bridge->vivid_viewport = enabled;
}

struct VcsPlaceboPlanes {
    pl_tex y, uv;
};

struct VcsPlaceboInput {
    pl_tex upload[4];
    ID3D11Texture2D *texture;
    D3D11_TEXTURE2D_DESC description;
    struct VcsPlaceboPlanes planes[];
};

struct VcsPlaceboOutput {
    pl_tex wrapped;
};

struct VcsNormalizedCrop {
    float x, y, width, height;
};

static void apply_crop(struct pl_frame *src, const AVFrame *frame, struct VcsNormalizedCrop crop)
{
    if (!(crop.width > 0.0f && crop.height > 0.0f)) return;
    const float x0 = fminf(fmaxf(crop.x, 0.0f), 1.0f);
    const float y0 = fminf(fmaxf(crop.y, 0.0f), 1.0f);
    const float x1 = fminf(x0 + crop.width, 1.0f);
    const float y1 = fminf(y0 + crop.height, 1.0f);
    if (!(x1 > x0 && y1 > y0)) return;
    src->crop = (pl_rect2df){x0 * frame->width, y0 * frame->height,
                             x1 * frame->width, y1 * frame->height};
}

void vcs_placebo_d3d11_release_input(struct VcsPlaceboD3D11 *bridge, struct VcsPlaceboInput **input)
{
    if (!input || !*input) return;
    struct VcsPlaceboInput *cached = *input;
    for (int i = 0; i < 4; ++i) pl_tex_destroy(bridge->d3d->gpu, &cached->upload[i]);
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

static bool render_mapped(struct VcsPlaceboD3D11 *bridge, const AVFrame *frame,
                          struct pl_frame src, pl_tex target, bool use_authored_curve,
                          bool use_vivid_statistics, int tone_map_mode, bool use_reference_sdr,
                          VcsHdrDecision *decision)
{
    pl_gpu gpu = bridge->d3d->gpu;
    VcsHdrMetadataUse metadata_used = VCS_HDR_METADATA_NONE;
    struct pl_frame out = {
        .num_planes = 1,
        .planes = {{.texture = target, .components = 4, .component_mapping = {0, 1, 2, 3}}},
        .repr = pl_color_repr_rgb, .color = pl_color_space_srgb,
    };
    struct pl_render_params params = pl_render_default_params;
    struct pl_color_map_params colors = pl_color_map_default_params;
    switch (tone_map_mode) {
    case 2:
    case VCS_HDR_TONE_HLG_SDR:
    case VCS_HDR_TONE_P84_SDR: colors.tone_mapping_function = &pl_tone_map_bt2446a; break;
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
    } else if (vcs_hdr_sdr_gamma(tone_map_mode) != 1.0f) {
        adjustment.gamma = vcs_hdr_sdr_gamma(tone_map_mode);
        params.color_adjustment = &adjustment;
    }
    struct pl_dovi_metadata dovi = {0};
    const bool use_dynamic = !use_reference_sdr && !decision->fixed_sdr;
    const AVFrameSideData *rpu = vcs_hdr_side_data(frame, AV_FRAME_DATA_DOVI_METADATA, sizeof(AVDOVIMetadata));
    const AVFrameSideData *plus = vcs_hdr_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS, sizeof(AVDynamicHDRPlus));
    const AVFrameSideData *vivid = vcs_hdr_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_VIVID, sizeof(AVDynamicHDRVivid));
    if (use_dynamic && rpu) {
        metadata_used = VCS_HDR_METADATA_DOLBY_VISION;
        pl_map_avdovi_metadata(&src.color, &src.repr, &dovi, (const AVDOVIMetadata *) rpu->data);
    } else if (use_dynamic && plus && frame->color_trc == AVCOL_TRC_SMPTE2084 &&
               vcs_map_hdr10plus_scene((const AVDynamicHDRPlus *) plus->data, &src.color.hdr)) {
        colors.metadata = PL_HDR_METADATA_HDR10PLUS;
        metadata_used = VCS_HDR_METADATA_HDR10PLUS_SCENE;
        if (tone_map_mode <= 1 && use_authored_curve &&
            vcs_map_hdr10plus_curve((const AVDynamicHDRPlus *) plus->data, &src.color.hdr)) {
            colors.tone_mapping_function = &pl_tone_map_st2094_40;
            metadata_used = VCS_HDR_METADATA_HDR10PLUS_CURVE;
        }
    } else if (use_dynamic && use_vivid_statistics && vivid &&
               vcs_map_cuva_statistics((const AVDynamicHDRVivid *) vivid->data, &src.color.hdr)) {
        metadata_used = VCS_HDR_METADATA_CUVA_STATISTICS;
        // Despite the enum name this selects generic scene_max/scene_avg
        // luminance fields; no HDR10+ nor CUVA authored curve is used.
        colors.metadata = PL_HDR_METADATA_HDR10PLUS;
    }
    params.color_map_params = &colors;
    // Use the mpv defaults: Lanczos for upsampling a smaller source region and
    // Hermite for downsampling to the visible tile. Anti-aliasing stays
    // enabled (it widens the kernel when downscaling). Bicubic is an optional
    // sharper/slower override, selected for measurement via the fast profiles.
    params.upscaler = &pl_filter_lanczos;
    params.downscaler = &pl_filter_hermite;

    // The N150 low-power path (including SDR and all HDR previews) keeps its
    // fast-profile default:
    // measured single-digit fps presented with the quality downscaler versus
    // about 26-30 fps with built-in bilinear sampling. This matches mpv having
    // a separate fast profile for weak GPUs. VCS_VIVID_SCALER=mpv forces the
    // quality default; bilinear/hermite/bicubic select explicit fast presets
    // (hermite/bicubic skip the widened anti-alias kernel).
    if (bridge->vivid_viewport
        && (target->params.w != (unsigned) frame->width
            || target->params.h != (unsigned) frame->height)) {
        const char *scaler = getenv("VCS_VIVID_SCALER");
        if (!scaler || !*scaler) scaler = "bilinear";
        if (strcmp(scaler, "bilinear") == 0) {
            params.upscaler = NULL;
            params.downscaler = NULL;
        } else if (strcmp(scaler, "hermite") == 0) {
            params.downscaler = &pl_filter_hermite;
            params.skip_anti_aliasing = true;
        } else if (strcmp(scaler, "bicubic") == 0) {
            params.downscaler = &pl_filter_bicubic;
            params.skip_anti_aliasing = true;
        }
    }
    // 8K HDR on a 1080p preview is a 5x downscale. Hermite with anti-aliasing
    // measured ~16 ms per frame on the RTX 4060 Ti (at its ~450 MHz P3 clock),
    // which occasionally exceeds a 30 Hz frame budget and makes Present return
    // WAS_STILL_DRAWING. The built-in bilinear sampler costs ~6 ms and keeps
    // 8K30 at 30 presented/s. Limit the trade-off to >=8K sources so 4K/DV
    // previews keep the shared Hermite path; VCS_8K_SCALER=hermite restores
    // the quality downscaler for 8K.
    const char *eightKScaler = getenv("VCS_8K_SCALER");
    const uint64_t sourcePixels = (uint64_t) frame->width * (uint64_t) frame->height;
    if (sourcePixels >= 7680ull * 4320ull
        && (target->params.w < (unsigned) frame->width || target->params.h < (unsigned) frame->height)
        && (!eightKScaler || (strcmp(eightKScaler, "hermite") != 0
                             && strcmp(eightKScaler, "quality") != 0))) {
        params.upscaler = NULL;
        params.downscaler = NULL;
    }
    // A renderer is shared across sources; do not carry peak history between them.
    params.peak_detect_params = NULL;
    bool ok = pl_render_image(bridge->renderer, &src, &out, &params);
    // The decoder, mapper and compositor enqueue onto the same immediate
    // context. Resource references and slice reuse are ordered there, so
    // an explicit driver Flush per decoded frame is unnecessary.
    ok = ok && !pl_gpu_is_failed(gpu);
    if (ok) decision->metadata = metadata_used;
    return ok;
}

static bool render_frame(struct VcsPlaceboD3D11 *bridge, struct VcsPlaceboInput **cache, const AVFrame *frame,
                         pl_tex target, bool use_authored_curve, bool use_vivid_statistics,
                         int tone_map_mode, bool use_reference_sdr,
                         VcsHdrDecision *decision, struct VcsNormalizedCrop crop)
{
    pl_gpu gpu = bridge->d3d->gpu;
    if (!target || !target->params.renderable || !frame || !frame->data[0])
        return false;
    const bool hdrInput = frame->color_trc == AVCOL_TRC_ARIB_STD_B67
        || frame->color_trc == AVCOL_TRC_SMPTE2084;
    const enum pl_color_transfer inputTransfer = pl_transfer_from_av(frame->color_trc);
    const enum pl_color_system inputMatrix = pl_system_from_av(frame->colorspace);
    const enum pl_color_primaries inputPrimaries = pl_primaries_from_av(frame->color_primaries);
    if ((frame->color_range != AVCOL_RANGE_MPEG
            && frame->color_range != AVCOL_RANGE_JPEG
            && frame->color_range != AVCOL_RANGE_UNSPECIFIED)
        || (!hdrInput && inputTransfer == PL_COLOR_TRC_UNKNOWN))
        return false;
    // HDR cameras are not all BT.2020/BT.2020-NCL. The 8K HDR sample uses
    // Display P3 primaries (SMPTE432) with a BT.709 matrix and PQ. Accept any
    // tags libplacebo can map instead of falling back to CPU frame transfer and
    // the FFmpeg filter just because the pair is not BT.2020.
    if (inputMatrix == PL_COLOR_SYSTEM_UNKNOWN && frame->colorspace != AVCOL_SPC_UNSPECIFIED)
        return false;
    if (inputPrimaries == PL_COLOR_PRIM_UNKNOWN && frame->color_primaries != AVCOL_PRI_UNSPECIFIED)
        return false;

    if (frame->format == AV_PIX_FMT_YUV422P10LE) {
        // Keep the decoded 10-bit 4:2:2 planes intact. libplacebo handles
        // the AVFrame strides, bit alignment, chroma siting and HDR tags.
        if (!cache || !frame->data[1] || !frame->data[2]) return false;
        if (*cache && (*cache)->texture) vcs_placebo_d3d11_release_input(bridge, cache);
        if (!*cache) *cache = calloc(1, sizeof(**cache));
        if (!*cache) return false;
        struct pl_frame src = {0};
        if (!pl_map_avframe_ex(gpu, &src, &(struct pl_avframe_params) {
                .frame = frame, .tex = (*cache)->upload, .map_dovi = false,
            })) return false;
        if (decision->fixed_sdr) src.color.hdr = (struct pl_hdr_metadata) {0};
        apply_crop(&src, frame, crop);
        bool ok = render_mapped(bridge, frame, src, target, use_authored_curve,
                                use_vivid_statistics, tone_map_mode, use_reference_sdr, decision);
        pl_unmap_avframe(gpu, &src);
        return ok;
    }
    if (frame->format != AV_PIX_FMT_D3D11) return false;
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
        if (!*cache) {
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
    if (y && uv && y->params.sampleable && uv->params.sampleable) {
        const enum pl_color_levels inputLevels = pl_levels_from_av(frame->color_range);
        struct pl_frame src = {
            .num_planes = 2,
            .planes = {{.texture = y, .components = 1, .component_mapping = {0}},
                       {.texture = uv, .components = 2, .component_mapping = {1, 2}}},
            .repr = {.sys = inputMatrix != PL_COLOR_SYSTEM_UNKNOWN ? inputMatrix
                         : (hdrInput ? PL_COLOR_SYSTEM_BT_2020_NC
                                     : (frame->height >= 720 ? PL_COLOR_SYSTEM_BT_709
                                                             : PL_COLOR_SYSTEM_BT_601)),
                     .levels = inputLevels != PL_COLOR_LEVELS_UNKNOWN ? inputLevels
                                                                            : PL_COLOR_LEVELS_LIMITED,
                     .bits = {p010 ? 16 : 8, p010 ? 10 : 8, p010 ? 6 : 0}},
            .color = {.primaries = inputPrimaries != PL_COLOR_PRIM_UNKNOWN ? inputPrimaries
                         : (hdrInput ? PL_COLOR_PRIM_BT_2020 : PL_COLOR_PRIM_BT_709),
                      .transfer = hdrInput
                          ? (frame->color_trc == AVCOL_TRC_ARIB_STD_B67
                                     || tone_map_mode == VCS_HDR_TONE_HLG_SDR
                                 ? PL_COLOR_TRC_HLG : PL_COLOR_TRC_PQ)
                          : inputTransfer},
            .crop = {0, 0, frame->width, frame->height},
        };
        // NV12/P010 have subsampled chroma; use the decoded sample siting.
        pl_frame_set_chroma_location(&src, pl_chroma_from_av(frame->chroma_location));
        apply_crop(&src, frame, crop);
        // Keep the existing HDR defaults only for unspecified signal tags.
        if (frame->color_range != AVCOL_RANGE_UNSPECIFIED)
            src.repr.levels = pl_levels_from_av(frame->color_range);
        const AVFrameSideData *mastering = decision->fixed_sdr ? NULL : vcs_hdr_side_data(
            frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, sizeof(AVMasteringDisplayMetadata));
        const AVFrameSideData *light = decision->fixed_sdr ? NULL : vcs_hdr_side_data(
            frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL, sizeof(AVContentLightMetadata));
        pl_map_hdr_metadata(&src.color.hdr, &(struct pl_av_hdr_metadata) {
            .mdm = mastering ? (const AVMasteringDisplayMetadata *) mastering->data : NULL,
            .clm = light ? (const AVContentLightMetadata *) light->data : NULL,
        });
        ok = render_mapped(bridge, frame, src, target, use_authored_curve,
                           use_vivid_statistics, tone_map_mode, use_reference_sdr, decision);
    }
    pl_tex_destroy(gpu, &temporary.uv);
    pl_tex_destroy(gpu, &temporary.y);
    return ok;
}

bool vcs_placebo_d3d11_render_cached_roi(struct VcsPlaceboD3D11 *bridge,
                                         struct VcsPlaceboInput **cache, const AVFrame *frame,
                                         struct VcsPlaceboOutput **output, ID3D11Texture2D *target,
                                         bool use_authored_curve, bool use_vivid_statistics,
                                         int tone_map_mode, bool use_reference_sdr,
                                         bool *vivid_statistics_used, VcsHdrDecision *decision,
                                         float crop_x, float crop_y, float crop_w, float crop_h)
{
    if (vivid_statistics_used) *vivid_statistics_used = false;
    VcsHdrDecision local = {0};
    if (!decision) decision = &local;
    if (!bridge || !target || !frame || !frame->data[0])
        return false;
    ID3D11Texture2D *input = (ID3D11Texture2D *) frame->data[0];
    if (frame->format == AV_PIX_FMT_D3D11 && (!cache || !*cache || (*cache)->texture != input)) {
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
                                 use_vivid_statistics, tone_map_mode, use_reference_sdr, decision,
                                 (struct VcsNormalizedCrop){crop_x, crop_y, crop_w, crop_h});
    if (ok) {
        decision->path = VCS_HDR_NATIVE_SDR;
        if (use_reference_sdr) {
            decision->tone_map_mode = VCS_HDR_TONE_SDR_REFERENCE;
        } else if (vcs_hdr_sdr_gamma(tone_map_mode) != 1.0f) {
            decision->tone_map_mode = tone_map_mode;
        } else if (decision->metadata == VCS_HDR_METADATA_HDR10PLUS_CURVE) {
            decision->tone_map_mode = VCS_HDR_TONE_ST2094_40;
        } else {
            decision->tone_map_mode = tone_map_mode >= VCS_HDR_TONE_BT2446A && tone_map_mode <= VCS_HDR_TONE_MOBIUS
                ? tone_map_mode : VCS_HDR_TONE_BT2390;
        }
        if (vivid_statistics_used) *vivid_statistics_used = decision->metadata == VCS_HDR_METADATA_CUVA_STATISTICS;
    }
    pl_tex_destroy(gpu, &temporary);
    return ok;
}

bool vcs_placebo_d3d11_render_cached(struct VcsPlaceboD3D11 *bridge,
                                     struct VcsPlaceboInput **cache, const AVFrame *frame,
                                     struct VcsPlaceboOutput **output, ID3D11Texture2D *target,
                                     bool use_authored_curve, bool use_vivid_statistics,
                                     int tone_map_mode, bool use_reference_sdr,
                                     bool *vivid_statistics_used, VcsHdrDecision *decision)
{
    return vcs_placebo_d3d11_render_cached_roi(bridge, cache, frame, output, target,
                                              use_authored_curve, use_vivid_statistics,
                                              tone_map_mode, use_reference_sdr,
                                              vivid_statistics_used, decision,
                                              0.0f, 0.0f, 0.0f, 0.0f);
}

bool vcs_placebo_d3d11_render(struct VcsPlaceboD3D11 *bridge,
                              const AVFrame *frame, ID3D11Texture2D *target,
                              bool use_authored_curve, bool use_vivid_statistics,
                              bool *vivid_statistics_used)
{
    return vcs_placebo_d3d11_render_cached(bridge, NULL, frame, NULL, target,
                                          use_authored_curve, use_vivid_statistics, 1, false, vivid_statistics_used, NULL);
}
