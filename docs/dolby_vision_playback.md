# Dolby Vision playback status (2026-11-29)

## Test source

`E:\HuaWei\dji_pocket4p\dji_export_20260712_105316_1783824796171_compose_0.MOV`

| Property | Value |
|---|---|
| Container / codec | MOV, HEVC Main10 |
| Resolution / rate | 3840×2160 @ 60 fps, 66.4 s |
| Pixel format | yuv420p10le, TV range |
| Transfer / primaries | HLG (`arib-std-b67`) / BT.2020 |
| Dolby Vision | **Profile 8**, level 7, BL present, EL absent, RPU present, compatibility id 4 |

## What the application does today

The file loads and decodes:

- FFmpeg reports the DOVI configuration record and keeps the RPU side data.
- The decoder negotiates **D3D11VA** and the tile shows `GPU decode · D3D11VA`.
- The tile also shows `HDR` because the stream transfer is HLG.

![Application output](images/dv_app_sdr.png)

The renderer is **not** applying a Dolby Vision or HLG tone map. It only:

1. converts the D3D11VA surface to BGRA for the preview texture, and
2. tells the D3D11 video processor the YCbCr matrix (BT.2020) and range.

There is no PQ/HLG EOTF inverse, no DV RPU processing, no mastering-display
mapping and no target-display tone mapping. The result is visibly wrong: the sky
and building are flat grey-green and the vegetation is over-saturated compared
with a tone-mapped reference.

## Reference rendering

The same frame through `ffmpeg` + `libplacebo`:

```
ffmpeg -i input.MOV -frames:v 1 ^
  -vf "libplacebo=tonemapping=bt.2390:colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv" ^
  reference.png
```

![libplacebo tone-mapped reference](images/dv_libplacebo_reference.png)

The reference is a normal SDR BT.709 image: neutral overcast sky, natural greens
and readable building detail.

## Conclusion

**The application can decode a Dolby Vision Profile 8 file today, but it cannot
play it correctly.** Colour and tone mapping are not reference-correct. Do not
describe the current output as Dolby Vision playback or HDR-accurate preview.

## What is required

A validated HDR pipeline, in this order:

1. **Metadata** — read the DOVI configuration record and per-frame RPU side data
   from `AVFrame`, including profile, BL/EL compatibility, target display and
   scene/frame metadata. Preserve it through seeking and frame reordering.
2. **libplacebo integration** — `F:\GitHub_Repository\video_cmp\libplacebo` is
   available as source. Build it with D3D11 support and share the application's
   D3D11 device. Let libplacebo perform the YUV→RGB conversion, HLG/PQ EOTF,
   Dolby Vision reshaping (where supported) and BT.2390 tone mapping to the
   chosen output.
3. **Display target** — SDR BT.709 now; HDR10 output only after a validated
   swap-chain format and monitor capability check.
4. **Truthful fallback** — if libplacebo or the DV profile cannot be handled,
   show an explicit status such as `DV P8 · tone map unavailable` and fall back
   to a generic HLG→SDR transform rather than silently showing the raw signal.
5. **Validation** — compare against the libplacebo CLI reference above, then
   against a known HDR display and the acceptance matrix in
   `docs/hdr_color_pipeline.md`.

Until then the HDR inspector controls remain preferences only and do not change
rendered pixels.
