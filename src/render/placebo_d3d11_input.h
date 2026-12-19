#pragma once

#include "hdr/pipeline/hdr_processing_policy.h"
#include <d3d11.h>

struct AVFrame;
struct VcsPlaceboD3D11;
struct VcsPlaceboInput;
struct VcsPlaceboOutput;

#ifdef __cplusplus
extern "C" {
#endif

// All calls must be serialized with users of the shared immediate context.
struct VcsPlaceboD3D11 *vcs_placebo_d3d11_create(ID3D11Device *device);
void vcs_placebo_d3d11_set_vivid_viewport(struct VcsPlaceboD3D11 *bridge, bool enabled);
void vcs_placebo_d3d11_destroy(struct VcsPlaceboD3D11 *bridge);
void vcs_placebo_d3d11_release_input(struct VcsPlaceboD3D11 *bridge, struct VcsPlaceboInput **input);
void vcs_placebo_d3d11_release_output(struct VcsPlaceboD3D11 *bridge, struct VcsPlaceboOutput **output);

// Render limited-range BT.2020 HLG/PQ into a caller-owned RGBA8 render target
// on the same device. The caller retains the frame through this call.
// Eligible single-window HDR10+ scene luminance informs BT.2390. When
// requested, valid authored curves instead use libplacebo's ST 2094-40 mapper.
// Optional CUVA statistics guide BT.2390; the CUVA authored transform is not applied.
// D3D11 surfaces remain on the device. The cached variant also accepts
// software YUV422P10LE frames and uploads their original planes once.
bool vcs_placebo_d3d11_render(struct VcsPlaceboD3D11 *bridge,
                              const struct AVFrame *frame, ID3D11Texture2D *target,
                              bool use_authored_curve, bool use_vivid_statistics,
                              bool *vivid_statistics_used);
bool vcs_placebo_d3d11_render_cached(struct VcsPlaceboD3D11 *bridge,
                                     struct VcsPlaceboInput **input, const struct AVFrame *frame,
                                     struct VcsPlaceboOutput **output, ID3D11Texture2D *target, bool use_authored_curve,
                                     bool use_vivid_statistics, int tone_map_mode, bool use_reference_sdr,
                                     bool *vivid_statistics_used, VcsHdrDecision *decision);

#ifdef __cplusplus
}
#endif
