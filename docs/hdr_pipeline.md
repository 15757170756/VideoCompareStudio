# HDR Color Pipeline — Implementation Entry Point

This document is the short implementation contract. The detailed requirements and acceptance matrix are in [`hdr_color_pipeline.md`](hdr_color_pipeline.md).

## Current truth

The current 0.3.1 code has a Color inspector and static signal summary. The selected output mode, target peak and tone-map preference are stored as UI state. **They do not yet drive a validated pixel transform.** Do not claim correct HDR rendering until the pipeline below is implemented and measured on Windows.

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

1. Pin and record FFmpeg and libplacebo versions/build options.
2. Prove a minimal libplacebo D3D11 render path using one SDR, one PQ and one HLG reference clip.
3. Extend decoded-frame metadata ownership so per-frame dynamic metadata survives B-frame reordering, queues, seek and presentation.
4. Implement HDR10 and HLG output to HDR and SDR displays.
5. Add HDR10+ ST 2094-40.
6. Add Dolby Vision profile-aware paths and explicit fallback states.
7. Add CUVA 005.1 HDR Vivid parsing/processing.
8. Add high-precision comparison in a declared common linear/perceptual domain.
9. Run the acceptance matrix in `hdr_color_pipeline.md`.

## Non-negotiable correctness rules

- Do not tone-map PQ/HLG by clamping into BGRA8.
- Do not use `sws_scale` as the final HDR display color-management engine.
- Do not associate dynamic metadata by packet order; associate it with the decoded frame after reorder.
- Do not subtract raw YUV code values from differently tagged sources.
- Keep display comparison and technical comparison as separate modes.
- Proxies are preview-only.
