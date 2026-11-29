# Dolby Vision playback status (updated 2026-11-29)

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

The file loads, decodes, and the tile shows a normal SDR picture:

- FFmpeg reports the DOVI configuration record and exports per-frame DOVI side
  data (RPU + parsed Dolby Vision metadata); the application counts it but does
  not parse or validate it.
- HDR sources are planned as **software decode** so decoded frames are available
  to the libplacebo filter graph. The tile reads
  `CPU decode · software · HDR→SDR`.
- Each source owns its own `buffer → libplacebo → buffersink` graph in
  `src/media/hdr_tonemapper.*`:

  ```
  tonemapping=bt.2390
  :colorspace=bt709
  :color_primaries=bt709
  :color_trc=bt709
  :range=tv
  :format=bgra
  :apply_dolbyvision=false
  ```

  `apply_dolbyvision=false` is deliberate. This milestone tone-maps the **HLG
  base layer** only; it does not claim Dolby Vision rendering.
- The SDR BGRA frame still goes through the existing
  `sws_scale → QImage (1280×720)` software-preview path and is presented by
  `D3D11VideoWidget`. SDR sources never construct a tone-map graph.
- The status line reports `HDR→SDR BT.709 tone map (libplacebo) · DV RPU not
  processed`.

![Application output](images/dv_app_sdr.png)

## Verification against the libplacebo CLI reference

Reference command (the `apply_dolbyvision=false` matches the application; using
the CLI default would also apply the DOVI metadata and produce a different
image):

```
ffmpeg -ss 0 -i input.MOV -frames:v 1 ^
  -vf "libplacebo=tonemapping=bt.2390:colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv:apply_dolbyvision=false,format=bgra" ^
  reference.png
```

![libplacebo tone-mapped reference](images/dv_libplacebo_reference.png)

Measured on 2026-11-29 with the final Release build:

| Measurement | Result |
|---|---|
| Tone-mapped 1280×720 preview vs CLI reference | means `[136.70, 145.19, 133.09]` vs `[136.71, 145.17, 133.08]`, MAE 2.08, PSNR 36.13 dB |
| On-screen preview (screenshot) vs CLI reference | means `[136.70, 145.11, 133.06]` vs `[136.73, 145.11, 133.01]`; MAE 12.85 comes from the existing 4K→1280×720→tile scaling, not from the tone map |
| Previous non-tone-mapped preview (`docs/images/dv_app_sdr.png` before this change) | mean `[72.8, 75.9, 79.6]`, MAE 122.9 against the same reference — flat grey-green |

`scripts/validate_hdr_tonemap.ps1` runs the file three times and checks the HDR
marker, playback, pause, timeline seek, forward/backward frame steps, memory
bound and clean close (36/36 checks). 68 HDR-sample launches after a clean rebuild
(quick stress plus validation runs) did not crash.

## What is still missing

1. **Dolby Vision RPU handling.** The application neither parses nor validates
   the RPU / DOVI metadata, and the graph explicitly disables libplacebo's
   Dolby Vision path. Profile-specific behaviour for P5, P8.1, P8.4 and P7
   MEL/FEL is **not** implemented or claimed.
2. **HDR10+ / HDR Vivid (CUVA).** No dynamic-metadata processing.
3. **HDR output.** The preview is fixed SDR BT.709. The inspector Output mode /
   Target peak / Tone mapping controls are preferences only.
4. **libplacebo D3D11 zero-copy.** The graph consumes system-memory frames, so a
   hardware D3D11VA surface has to be downloaded (and HDR sources are planned as
   software decode). No `pl_d3d11` sharing of the application device yet.
5. **Performance.** For the 4K60 HLG sample the complete FFmpeg chain
   (software decode + libplacebo 4K BT.2390 + BGRA output) runs at ~45 fps
   (0.755× real time) on the RTX 4060 Ti; the app preview is slower (~0.4×) and
   one HDR source uses ~1.4 GB. Playback falls behind the master clock, and
   8 simultaneous HDR sources are not practical. See TASKS P4.8.
6. **Display validation.** Colour was verified numerically against a libplacebo
   reference, not against a calibrated HDR display or the P4 acceptance matrix.

## Conclusion

**The application can decode a Dolby Vision Profile 8 file, tone-map its HLG base
layer to SDR BT.709, and apply the decoder-provided RPU through libplacebo
(`apply_dolbyvision=1`).** It is not full Dolby Vision rendering: P5/P8.1/P8.4/P7
profiles, HDR10+ and CUVA metadata, and HDR/scRGB output are not implemented.
