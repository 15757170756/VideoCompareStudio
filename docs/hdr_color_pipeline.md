# HDR Color Pipeline — Product Requirement and Implementation Design

Status: **V1.0 P0 requirement**  
Applies to: Windows 10/11 x64, C++20, Qt 6, FFmpeg, Direct3D 11  
Primary GPU color engine: **libplacebo with its D3D11 backend**, plus a dedicated CUVA/HDR Vivid processing path.

> **Implementation status (2026-11-29):** this document is the target design,
> not a description of current behavior. The only implemented HDR path is the
> light-weight SDR preview tone map in `src/media/hdr_tonemapper.*` (FFmpeg
> `libplacebo` filter, BT.2390, SDR BT.709 output, system-memory frames). It
> covers PQ/HLG and the HLG base layer of Dolby Vision Profile 8, but not RPU
> processing, HDR10+, CUVA, HDR output, or libplacebo-on-D3D11 zero-copy. See
> `docs/hdr_pipeline.md` and `docs/dolby_vision_playback.md` for the verified
> scope.

## 1. Product requirement

VideoCompare Studio must correctly decode, interpret, transform, compare, and display SDR/HDR video. “The video plays” is not sufficient. The application must not silently treat PQ as SDR gamma, BT.2020 as BT.709, or Dolby Vision IPT-PQ-C2 as ordinary YUV.

Required input families:

| Family | Required signal / metadata |
|---|---|
| SDR | BT.709, BT.601, sRGB; matrix, range, transfer, primaries |
| HDR10 | BT.2020, PQ/ST 2084, mastering display ST 2086, MaxCLL/MaxFALL |
| HLG | BT.2020, ARIB STD-B67, correct HLG OETF/OOTF handling |
| HDR10+ | HDR10 base layer plus SMPTE ST 2094-40 dynamic metadata |
| Dolby Vision | Profile detection; prioritize P5, P8.1, P8.4; inspect P7 and report enhancement-layer limitations |
| HDR Vivid | CUVA 005.1 dynamic metadata, per-frame tone and color-saturation parameters |
| Camera Log | D-Log, D-Log M, D-Log2 and other known log curves are separate camera-log inputs; do not classify them as HDR transfer functions merely because they are wide-gamut or 10-bit |

iPhone Dolby Vision and Huawei HDR Vivid files are explicit acceptance targets. Canon R6 HEVC 10-bit 4:2:2 PQ is also an explicit target.

## 2. Architectural decision

### 2.1 Use libplacebo on the existing D3D11 device

Use libplacebo as the core GPU color-management / rendering engine, built with its D3D11 backend. Pass the existing `ID3D11Device` to `pl_d3d11_create`; wrap compatible FFmpeg D3D11VA textures with `pl_d3d11_wrap` where supported. This avoids introducing a mandatory Vulkan↔D3D11 interop path.

Responsibilities:
- YUV sampling and conversion using the correct matrix, range, chroma location, bit depth and transfer function.
- Linear-light / high-precision intermediate processing.
- Primaries conversion and gamut mapping.
- HDR-to-SDR tone mapping and HDR output rendering.
- Dolby Vision processing where supported by the selected libplacebo build and profile.
- HDR10+ dynamic tone mapping where the frame metadata is available and the selected build supports the relevant path.
- Scaling and final presentation into the shared D3D11 compositor.

Pin and record the libplacebo version and build options. Do not rely on an arbitrary system DLL. Add it as an explicit third-party dependency in CMake/package metadata after the Windows build has been validated.

### 2.2 HDR Vivid / CUVA path

FFmpeg exposes CUVA 005.1 dynamic metadata as `AV_FRAME_DATA_DYNAMIC_HDR_VIVID` / `AVDynamicHDRVivid` in supported builds. Metadata parsing is not equivalent to applying the CUVA transform.

Implement a dedicated CUVA 005.1 processing module and D3D11 shader:
- Read the per-frame `AVDynamicHDRVivid` side data.
- Preserve the metadata with its decoded frame and PTS (never associate metadata by packet arrival order).
- Apply the CUVA base tone-mapping parameters, three-spline parameters, target display luminance and color-saturation mapping according to the applicable CUVA specification.
- Convert the resulting signal into the same linear working space and target-display pipeline used by the other HDR formats.
- If metadata is absent, malformed, unsupported-version, or not carried through the selected decoder, fall back only to the correctly tagged PQ/HLG base signal and show an explicit warning badge. Never claim “HDR Vivid dynamic rendering” in this fallback state.

The Huawei HarmonyOS native playback APIs are not Windows APIs. They are not a dependency for this Windows application; the Windows path must parse and process the standard's metadata itself.

## 3. Input metadata model

Every decoded frame must carry immutable source color metadata plus per-frame dynamic metadata.

### Stream-level fields
- `AVColorPrimaries`
- `AVColorTransferCharacteristic`
- `AVColorSpace` (matrix coefficients)
- `AVColorRange`
- chroma location
- pixel format, bit depth, chroma subsampling
- sample aspect ratio
- mastering display metadata (ST 2086)
- content light metadata (MaxCLL / MaxFALL)
- Dolby Vision configuration/profile/level/BL compatibility ID, when available

### Per-frame fields
- frame PTS and stream time_base
- HDR10+ (`AV_FRAME_DATA_DYNAMIC_HDR_PLUS`, ST 2094-40)
- Dolby Vision RPU / parsed DOVI metadata
- HDR Vivid (`AV_FRAME_DATA_DYNAMIC_HDR_VIVID`, CUVA 005.1)
- any other supported dynamic metadata side data

Metadata must travel with the decoded `AVFrame` through frame reordering, queueing, seeking, and presentation. B-frame reordering means packet-order metadata association is unsafe.

## 4. Processing pipeline

```text
Compressed packet
    |
    v
FFmpeg demux + decoder
    |
    +--> stream color description / codec configuration
    |
    +--> decoded AVFrame + PTS + frame side data
              |
              v
      Source signal interpretation
      - matrix/range/chroma reconstruction
      - bit depth / pixel format
      - PQ / HLG / SDR / DV base signal
              |
              v
      Dynamic metadata application
      - HDR10+ ST 2094-40
      - Dolby Vision RPU (supported profile path)
      - HDR Vivid CUVA 005.1 custom shader
              |
              v
      High-precision linear working space
      (float / FP16; no early BGRA8 quantization)
              |
              v
      Target display adaptation
      - tone mapping
      - gamut mapping
      - display peak / black level
              |
              v
      Shared D3D11 compositor
      - 1/2/4/8 video grid
      - ROI / Wipe / Overlay / Difference
      - UI overlays in a defined reference-white space
              |
              v
      HDR scRGB / HDR10 output OR SDR BT.709 output
```

Do not use `sws_scale` to create the final display image for HDR. It may be used for explicitly labeled proxy generation or diagnostic conversions, but it is not the application's HDR color-management engine.

## 5. Display output modes

### 5.1 HDR-capable monitor

- Detect output capabilities using DXGI output interfaces, including `IDXGIOutput6::GetDesc1` where available.
- Use a flip-model swap chain.
- Preferred general-purpose composition path: `DXGI_FORMAT_R16G16B16A16_FLOAT` (scRGB), allowing blending and Qt-independent video overlays without clamping HDR values to [0, 1].
- Optional optimized HDR10 path: `DXGI_FORMAT_R10G10B10A2_UNORM` with `DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020` when the swap chain reports support and the rendering mode does not require incompatible alpha blending.
- Set HDR10 static output metadata only when applicable and supported. Do not confuse this static DXGI metadata API with a general pass-through mechanism for Dolby Vision, HDR10+, or HDR Vivid dynamic metadata.
- Respect actual display peak / minimum luminance where available; allow a manual override because EDID values may be missing or inaccurate.

### 5.2 SDR monitor

- Convert every input into a common BT.709 SDR output.
- Use a configurable target reference white (default 100 nits; allow 203 nits as an alternate workflow target).
- Apply tone mapping and gamut mapping before quantization.
- Dither to the final output precision.
- Never simply clamp PQ/HLG values into an 8-bit BGRA surface.

### 5.3 Do not claim bitstream passthrough

For the normal desktop comparison view, “HDR output” means decoded, color-managed rendering to the HDR desktop/display path. It does not mean forwarding the compressed Dolby Vision/HDR10+/HDR Vivid bitstream unchanged over HDMI. Dynamic metadata must be consumed by the application renderer when the OS/display path does not expose a matching dynamic-metadata transport.

## 6. Dolby Vision profile policy

Dolby Vision is not one interchangeable format. Detect and display the profile and base-layer compatibility.

- **P5**: no ordinary HDR10-compatible fallback. Requires Dolby Vision RPU processing / IPT-PQ-C2 handling. Use the validated libplacebo Dolby Vision path. If unavailable, mark the file as “DV P5 metadata not applied”; do not present it as color-correct merely because it decodes.
- **P8.1**: HDR10-compatible base layer. At minimum, render the base layer as HDR10 correctly. Apply RPU only when the selected processing path is validated.
- **P8.4**: HLG-compatible base layer, common in iPhone user-generated Dolby Vision workflows. At minimum, render the base layer as HLG correctly. Apply RPU only when validated.
- **P7**: dual-layer format. Decode and identify BL/EL/RPU separately. Base-layer fallback may be offered, but full enhancement-layer reconstruction must not be claimed until tested with MEL and FEL samples.
- Other profiles: report exact profile and a truthful supported/fallback state.

Dolby Vision certification, trademark usage, codec distribution and any commercial licensing requirements must be reviewed separately. “Supports Dolby Vision metadata processing” must not be represented as “Dolby-certified”.

## 7. Tone-mapping policy

Expose at least:
- Auto / metadata-aware
- BT.2390
- BT.2446 Method A (where applicable)
- SMPTE ST 2094-40 for HDR10+
- SMPTE ST 2094-10 for Dolby Vision paths supported by the engine
- Hable / Mobius / Reinhard / spline as optional creative / comparison modes

Default behavior:
- HDR10: BT.2390 or metadata-aware automatic mapping.
- HLG: HLG-aware OOTF followed by target-display adaptation.
- HDR10+: use ST 2094-40 dynamic metadata when present; static HDR10 fallback must be visibly reported.
- Dolby Vision: use the validated profile-specific DV path; do not substitute a generic PQ curve for P5.
- HDR Vivid: use CUVA 005.1 metadata path; base-layer fallback must be visibly reported.

All eight sources must use a consistent output target (same target peak, reference white and output gamut) during a comparison session, while each source retains its own correct input interpretation and metadata.

## 8. Comparison correctness

Provide two distinct comparison domains:

1. **Display comparison**: each source is rendered through the same selected display target and output transform. This answers “what does the viewer see on this monitor?”
2. **Source/technical comparison**: compare decoded source values after conversion into a common high-precision linear working space, before display tone mapping. This answers “how do the decoded source signals differ?”

Difference Map must not subtract raw YUV code values from differently tagged HDR/SDR sources. For HDR comparisons, use common linear-light values or a documented perceptual metric such as ICtCp / ΔEITP. Preserve the original unmodified frame for analytical operations. Proxy frames are never valid for pixel-exact analysis.

## 9. UI requirements

Each source inspector must show:
- detected format: SDR / HDR10 / HLG / HDR10+ / Dolby Vision P5/P8.1/P8.4/P7 / HDR Vivid
- primaries, transfer, matrix and range
- bit depth and chroma subsampling
- mastering display peak and MaxCLL / MaxFALL when present
- dynamic metadata present / missing / applied / fallback
- decoder path: D3D11VA or software
- display transform: HDR scRGB or SDR tone-mapped

Global display panel:
- Auto HDR display / SDR BT.709 / manual target nits
- output peak luminance and reference white
- tone-mapping algorithm
- gamut-mapping mode
- metadata-aware toggle
- reference / display comparison mode

Use explicit status labels, e.g.:
- `HDR10+ · ST2094-40 applied`
- `Dolby Vision P8.4 · HLG base fallback (RPU not applied)`
- `HDR Vivid · CUVA metadata detected and applied`
- `HDR Vivid · metadata detected, unsupported version — HLG/PQ base fallback`

## 10. Acceptance test matrix

A release cannot claim full HDR support until these are tested on Windows with known reference clips and at least one HDR display plus one SDR display.

| Test asset | Required result |
|---|---|
| SDR BT.709 limited/full range | Correct black/white levels and no range washout |
| HDR10 PQ BT.2020 with ST 2086 + MaxCLL/FALL | Correct metadata display, HDR output and SDR tone map |
| HLG BT.2020 | Correct HLG transfer / OOTF; no washed-out or over-dark image |
| HDR10+ ST 2094-40 | Per-frame metadata is retained and changes the mapped result; static fallback visibly identified |
| Dolby Vision P5 | RPU-aware processing; no generic-HDR10 false success |
| Dolby Vision P8.1 | HDR10 base fallback plus validated RPU processing state |
| Dolby Vision P8.4 iPhone sample | HLG base fallback plus validated RPU processing state |
| Dolby Vision P7 MEL/FEL | Correct profile identification; full EL support only claimed if validated |
| HDR Vivid HEVC sample | CUVA metadata detected and applied; fallback state explicit |
| Canon R6 HEVC 10-bit 4:2:2 PQ | Software decode / proxy preview as required; source bit depth and PQ metadata preserved |
| Mixed HDR10 + HLG + DV + Vivid + SDR grid | All eight tiles rendered under one consistent target display configuration |
| HDR A/B / Difference | No subtraction of mismatched transfer-encoded code values |

Also test seeking, frame stepping and VFR: dynamic metadata must correspond to the displayed decoded frame after B-frame reordering, not to the most recently read packet.

## 11. Implementation order

### HDR-0 — Dependency and metadata foundation
- Pin an FFmpeg build that exposes required frame side data.
- Pin libplacebo with D3D11 backend enabled.
- Add metadata inspection to `MediaProbe` and `DecodedFrame`.
- Add HDR format/profile diagnostics and a sample-clip test manifest.

### HDR-1 — Correct SDR and HDR10/HLG rendering
- Add high-precision working surfaces.
- Integrate libplacebo D3D11 with the existing `ID3D11Device`.
- Implement SDR output tone mapping and HDR scRGB output.
- Validate PQ, HLG, BT.2020, range and mastering metadata.

### HDR-2 — HDR10+ and Dolby Vision
- Preserve per-frame ST 2094-40 and DOVI side data.
- Integrate and validate metadata-aware processing.
- Add profile-specific capability reporting and fallback UI.
- Test P5, P8.1 and P8.4 separately; P7 BL/EL separately.

### HDR-3 — HDR Vivid
- Parse `AV_FRAME_DATA_DYNAMIC_HDR_VIVID`.
- Implement CUVA 005.1 transform in a dedicated D3D11 shader.
- Validate base tone curve, 3-spline, target luminance and saturation mapping against reference vectors / reference implementation.
- Add explicit unsupported-metadata fallback.

### HDR-4 — Eight-way comparison and export
- One shared high-precision D3D11 compositor.
- Same output target across all eight inputs.
- HDR-aware Wipe / Overlay / ROI / Difference.
- Export in SDR BT.709 and HDR10 PQ modes with correct output metadata; dynamic metadata preservation/export is a separate explicit capability, never implied by rendering support.

## 12. Engineering guardrails

- Never down-convert HDR source frames to BGRA8 before color conversion and tone mapping.
- Never infer transfer function solely from codec name or bit depth.
- Never infer Dolby Vision profile solely from “PQ” color tags.
- Never treat D-Log / D-Log M / D-Log2 as HDR10/HLG.
- Never silently discard per-frame HDR metadata during frame queueing or seek.
- Never advertise a profile as fully supported until its reference clips pass on both HDR and SDR outputs.
- Maintain a deterministic, frame-indexed reference-render mode for visual regression tests; disable adaptive peak detection when exact reproducibility is required.
