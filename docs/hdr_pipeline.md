# HDR Color Pipeline — Implementation Entry Point

This document is the short implementation contract. The detailed requirements and acceptance matrix are in [`hdr_color_pipeline.md`](hdr_color_pipeline.md).

## Current truth (2026-11-29)

The 0.3.1 code has a Color inspector and static signal summary. The selected
output mode, target peak and tone-map preference are stored as UI state and
**do not drive the pixel transform**.

What is implemented and verified is one fixed path: HDR sources (PQ / HLG,
including a Dolby Vision Profile 8 HLG base layer) are decoded in software and
passed through a per-source FFmpeg `libplacebo` graph that performs BT.2390 tone
mapping to **SDR BT.709** (`src/media/hdr_tonemapper.*`). The result is a
display-space preview; it is not reference-grade HDR rendering, no HDR/scRGB
output exists, Dolby Vision RPUs are not processed (`apply_dolbyvision=false`),
and HDR10+/CUVA metadata is ignored. See
[`dolby_vision_playback.md`](dolby_vision_playback.md) for the measured
comparison against the libplacebo CLI reference.

Do not claim correct HDR display rendering until the pipeline below is
implemented and measured on target displays. The SDR tone map is verified only
on one HLG sample and one SDR desktop.

## Implemented SDR preview slice

```text
FFmpeg demux + software HEVC decode
  -> decoded AVFrame (PQ/HLG, BT.2020, TV range)
  -> HdrToneMapper: buffer -> libplacebo (bt.2390, bt709 output, bgra)
  -> SDR AVFrame (PTS preserved)
  -> sws_scale to 1280x720 BGRA QImage
  -> D3D11VideoWidget software-preview path
```

- One filter graph per decoder session (8 HDR sources → 8 graphs).
- Output PTS are matched to the input PTS that produced them; libplacebo
  completes asynchronously one frame later.
- A backward seek rebuilds the graph because libplacebo's frame queue drops
  inputs whose timestamps go backwards.
- If the graph cannot be created (no Vulkan device, missing filter), the session
  keeps playing with the old non-tone-mapped preview and reports
  `HDR tone map unavailable` instead of crashing.

## Required pipeline

```text
FFmpeg demux/decode
  -> decoded AVFrame in display order
  -> source color tags + frame side data
  -> source interpretation (range/matrix/primaries/transfer/chroma)
  -> dynamic metadata application (when supported)
  -> high-precision working space (FP16/FP32)
  -> target display transform (tone/gamut mapping)
  -> shared D3D11 composition
  -> HDR scRGB/HDR10 output or SDR BT.709 output
```

## Required formats and truthful fallback

- SDR BT.709 / BT.601
- HDR10 PQ / BT.2020 / mastering metadata / MaxCLL / MaxFALL
- HLG / BT.2020
- HDR10+ ST 2094-40 dynamic metadata
- Dolby Vision profiles P5, P8.1, P8.4 and P7 with profile-specific support/fallback labels
- HDR Vivid / CUVA 005.1 with version-aware metadata handling
- Canon R6 HEVC 10-bit 4:2:2 PQ decode and preview path

Metadata detection is not metadata application. A base-layer fallback is not full Dolby Vision or HDR Vivid rendering. Dolby certification and codec licensing are separate questions from technical decode/render support.

## Recommended implementation sequence

1. Pin and record FFmpeg and libplacebo versions/build options. *(FFmpeg 9.1
   full shared build with Vulkan libplacebo; recorded 2026-11-29.)*
2. Prove a minimal libplacebo render path using one SDR, one PQ and one HLG
   reference clip. *(SDR preview tone map done for one HLG sample; PQ and
   display output still open.)*
3. Extend decoded-frame metadata ownership so per-frame dynamic metadata survives B-frame reordering, queues, seek and presentation.
4. Implement HDR10 and HLG output to HDR and SDR displays.
5. Add HDR10+ ST 2094-40.
6. Add Dolby Vision profile-aware paths and explicit fallback states.
7. Add CUVA 005.1 HDR Vivid parsing/processing.
8. Add high-precision comparison in a declared common linear/perceptual domain.
9. Run the acceptance matrix in `hdr_color_pipeline.md`.
10. Move the libplacebo output to the preview size and/or add the D3D11
    zero-copy path so 4K60 HDR preview is not limited to ~25 fps (TASKS P4.8).

## Non-negotiable correctness rules

- Do not tone-map PQ/HLG by clamping into BGRA8.
- Do not use `sws_scale` as the final HDR display color-management engine. In the
  implemented SDR preview slice, `sws_scale` only downsizes the already
  tone-mapped SDR frame to 1280×720; it performs no PQ/HLG transform.
- Do not associate dynamic metadata by packet order; associate it with the decoded frame after reorder.
- Do not subtract raw YUV code values from differently tagged sources.
- Keep display comparison and technical comparison as separate modes.
- Proxies are preview-only.
