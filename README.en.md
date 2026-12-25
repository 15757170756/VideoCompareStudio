# VideoCompare Studio

Windows desktop application for synchronized comparison of up to eight videos, intended for general video review and SR/VSR/JDD algorithm evaluation.

- **Current source baseline:** 0.3.1 — Phase 3 + Shift A/B Flicker
- **Stack:** C++20, Qt 6 Widgets, FFmpeg, Direct3D 11, CMake, MSVC 2022 x64
- **Default layout:** user-selectable 1–8 sources (default 2); up to 8 tiles in a 2 × 4 grid
- **Distribution target:** portable Windows folder
- The Windows executable opens directly as a desktop app. Benchmark scripts can still redirect diagnostic output to a log.
- **Primary development agent:** DeepSeek Harness

## Read this first

1. [`HARNESS_START_HERE.md`](HARNESS_START_HERE.md) — first prompt to give DeepSeek Harness.
2. [`PROJECT_STATUS.md`](PROJECT_STATUS.md) — what exists and what has actually been verified.
3. [`TASKS.md`](TASKS.md) — prioritized implementation backlog.
4. [`BUGS.md`](BUGS.md) — known gaps and unverified risks.
5. [`DECISIONS.md`](DECISIONS.md) — technical decisions that should not be casually changed.
6. [`AGENTS.md`](AGENTS.md) — coding-agent rules.

## Current implementation snapshot

The source tree contains:

- Qt6 desktop shell with media panel, adaptive 1–8 source grid, timeline and Inspector tabs.
- Source count selector (1–8) expands the layout: 1 → 1×1, 2 → 1×2, 3 → 1×3, 4 → 2×2, 5–6 → 2×3, 7–8 → 2×4.
- Drag & drop a video file onto any tile to fill or replace that specific source, including in the unified grid. The same file can be dropped onto multiple tiles while media probing is in progress.
- `Link zoom/pan` in the media panel (synced with the Inspector View tab): uncheck it to zoom and pan each video independently.
- Standard transport buttons (system play/pause/step icons), compact bottom bar, styled sliders and scrollbars.
- The Inspector starts collapsed. Use the top toolbar's **Inspector** toggle to expand or collapse it (there is no separate right-edge tab). The toolbar also toggles the Media panel and Timeline. `Fullscreen (F11)` removes window margins and tile borders while preserving video aspect ratio. Press `Esc` to return to windowed mode.
- Click **Screenshot (F12)** in the windowed toolbar to save only the current video grid (tiles plus their in-picture HUD, not the toolbar, panels, timeline or desktop) as an SDR PNG in `Pictures/VideoCompareStudio`. `F12` also works in windowed mode; in fullscreen it still saves the whole monitor image.
- Leave **Output mode** at **Auto (monitor)** and **Tone mapping** at **Auto / metadata-aware** for ordinary playback. HDR sources use scRGB when Windows HDR is active on the window's display and the swap chain supports it. On an SDR display, HDR sources use the automatic SDR preview. SDR tiles use SDR presentation in either case. Explicit output modes remain available.
- The Color inspector's **DJI Dolby Vision · PotPlayer SDR reference** preset uses the HLG base layer of single-layer Dolby Vision P8.4 with BT.2446 Method A and the gamma and saturation parameters from the mpv comparison. It ignores dynamic metadata in this preset and runs on the native D3D11/libplacebo SDR path without mpv.
- **Auto / metadata-aware** keeps the Dolby Vision RPU active for single-layer P8.4 SDR playback. It uses BT.2446 Method A with a full-frame gamma adjustment to preserve cloud and sky gradations that were compressed by the previous default. The same settings are used for the native D3D11 preview and the FFmpeg/libplacebo SDR filter.
- Ordinary HLG and HLG-based HDR Vivid use a separate automatic BT.2446 Method A SDR exposure. The native HDR Vivid path uses valid CUVA scene luminance statistics automatically, with `VCS_CUVA_SCENE_STATISTICS=0` available for comparison. The CUVA authored tone and saturation curves require separate implementation.
- On eligible native D3D11 inputs, Auto, BT.2390, BT.2446 A, Hable and Mobius all keep SDR preview on the GPU. A tone-map switch during playback takes effect as queued frames drain. An HDR output request that falls back to SDR retains the automatic unified grid for high-throughput sources. Target peak remains a preference and editing it does not seek the sources.
- Decoded frames carry the original colour tags and FFmpeg HDR metadata alongside the chosen render path. `VCS_TRACE_HDR_DECISION=1` logs the selected frame's source PTS, tag and metadata presence, applied dynamic metadata, and CPU transfer or fallback status. For a fixed SDR comparison, start with `VCS_HDR_FIXED_SDR=1` and select SDR BT.709. Eligible HLG, PQ and single-layer Dolby Vision P8.1/P8.4 sources use a shared BT.2390 SDR target with source-specific metadata adaptation and peak detection disabled. See [HDR test fixtures](tests/hdr/fixtures/README.md).
- In fullscreen, click a video or hover near its top edge (bottom edge for tiles on the lower row) to show that source's previous-frame, play/pause and next-frame controls and the current frame number. Hold a frame button or the frame-step shortcut to step continuously. The shortcut targets the last selected tile in fullscreen.
- While paused, hovering a video tile shows a source-pixel panel with `Pixel (x, y)`, the raw YUV codes (10-bit stays in 0–1023) and source RGB converted with the stream matrix and Full/Limited range. The values are read from the raw decoded frame, never from the scaled preview or a screenshot; letterbox bars show no readout. HDR input is labelled as source codes only and is not presented as tone-mapped RGB.
- Move the pointer to the upper-left corner in fullscreen to show **Link zoom/pan**. Clear the checkbox to align each video independently. After zooming in, a drag keeps controlling the tile where it started.
- `Space` toggles play/pause for the whole session (independent sources included). Left/Right step one displayed frame in ordinary playback. During scene navigation use Ctrl+Left/Right for frame stepping. These shortcuts are ignored while a text field or spin box has focus. Each tile's HUD shows its own presented frame rate (or `paused`). Frame position is reported as `frame current / total` — on the timeline for a single source, and under each per-source slider together with `current / total` time when several sources are open. Frame numbers stay exact after a seek for constant-frame-rate sources.
- Embedded application icon (`resources/app_icon.ico` for the exe, `resources/app_icon.png` for the window/taskbar).
- Up to eight FFmpeg decoder sessions coordinated by one master clock.
- Per-source start-frame selection by exact decoded display order, with a verified in-memory index for repeat seeks.
- Per-source PTS start offsets and timestamp-based frame selection.
- Global seek and frame stepping.
- Linked and independent zoom/pan.
- In **Folders**, choose **Single folder** and enter one path: files are grouped automatically by the leading number before the first underscore (`00_`, `01_`, `02_`, ...), all files of that number participate, and the first complete group opens automatically. Choose **Compare folders** to enter or browse model folders one at a time: each path is added and auto-loaded immediately (no right-click or manual file selection), **−** removes a model and adding another auto-reloads the replacement, and **↑/↓** reorder slots. Exact filename matching is tried first, then numeric scene-prefix matching. Left/Right switch scenes and Ctrl+Left/Right step frames while navigation is active; boundaries do not wrap. [Scene workflow and verification](docs/scene_navigation.md)
- Right-click a scene in **Folders** to open it. The first successful comparison, and every changed folder/model configuration, auto-saves a `.vcset.json` beside the executable in `video_cmp_json`. Reopen it (or **Load set**) to return to the saved start scene and continue the same navigation, playback, zoom and pause. **Save set** exports a shareable copy. [Sharing a comparison set](docs/scene_navigation.md#use)
- Selected-pair Split, Wipe, Overlay, Blink and preview Difference modes.
- **Export…** in the default Grid view writes the current multi-source picture: every visible tile, each tile's zoom/pan, and the current fit/fill state. It keeps the largest source raster and highest source frame rate. HEVC 10-bit sources are encoded as HEVC Main10 10-bit 4:2:0, using NVIDIA NVENC when available and CPU libx265 otherwise; other inputs use libx264. Split/Wipe/Overlay/Blink/Difference still export the selected Reference/Candidate pair. No `ffmpeg.exe` subprocess is used.
- Left-click two video tiles to select the Reference and Candidate. Red borders mark the pair. Selecting a third tile replaces the earliest selection. Hold Shift to show the Candidate in the Reference tile, then release to restore the Reference.
- D3D11 video presentation and an initial software fallback/preview path.
- Per-tile decoder-path indicator: `GPU decode · D3D11VA`, `CPU decode · software` or `Proxy preview`.
- HDR (PQ/HLG, including a Dolby Vision Profile 8 HLG base layer) is tone-mapped to SDR BT.709 for the preview through an FFmpeg `libplacebo` filter graph (BT.2390), with `AVFilter` added to the runtime dependencies. Compatible HDR sources use D3D11VA and transfer frames to the filter graph; unsupported inputs retain software decode. An optional Clang build with `VCS_PLACEBO_BUILD_DIR` and `VCS_NATIVE_PLACEBO_D3D11=1` enables native D3D11 tone mapping for eligible SDR Grid previews, including the optional unified grid, without downloading video frames. HDR swap-chain output, CPU comparisons and Dolby Vision profiles other than single-layer P8.1/P8.4 retain the existing graph. Eligible P8.1/P8.4 previews apply FFmpeg’s parsed RPU directly in the D3D11 libplacebo renderer. The optional `scripts\measure_dv_present.ps1 -Clip <file> -RequireLoop` measures distinct source timestamps after swap-chain Present returns; it does not measure physical display scan-out. The native preview can use valid single-window HDR10+ scene luminance in BT.2390 (pixel-tested with synthetic metadata and the single-frame `multimsg-sei.hevc` fixture from [hdr10plus_tool](https://github.com/quietvoid/hdr10plus_tool/tree/main/assets/hevc_tests)); `VCS_HDR10PLUS_AUTHORED_CURVE=1` additionally opts into libplacebo’s ST 2094-40 mapper for valid authored single-window curves (pixel-tested with the same bitstream fixture). `VCS_CUVA_SCENE_STATISTICS=1` also enables the native CUVA scene luminance statistics for manually selected tone maps. Both formats can also be tested without private footage: [FFmpeg FATE's HEVC fixtures](https://fate-suite.ffmpeg.org/hevc/) include `hdr_vivid_h265_sample.hevc` and `hdr10_plus_h265_sample.hevc`. Run `scripts\probe_placebo_d3d11.cmd` with the fixture path and a frame count of `1`; check for `Bitstream CUVA RGB sums` or `Bitstream HDR10+ authored curve RGB sums` in the output.
- `D3D11Compositor::composeGrid` draws the unified grid into one render target. The executable enables it automatically for SDR preview of at least four 3840×2160-or-larger sources at 29 fps or above, including 29.97 fps camera footage.
- A/B Flicker also works in the unified grid. Besides holding Shift, the Compare tab has a persistent `Show Candidate in Reference` checkbox (keyboard-free accessibility alternative). Verified by toggling that checkbox via UI Automation: the reference tile switched to the candidate frame (mean pixel delta 63.8) and restored on uncheck (delta 0.6).
- The unified grid samples eligible limited-range BT.709 P010 decoder textures directly. Other SDR hardware frames use the video processor with a reusable viewport-sized GPU texture. Eligible HDR frames use the native D3D11 libplacebo mapper with pooled RGB targets and cached texture views.
- Add `-TraceStages` to `scripts/measure_tile_fps.ps1` to measure decoder delivery, shared D3D11 context contention, and DXGI submissions separately. [Playback stage timing](docs/performance_4k60.md#playback-stage-timing)
- Tiles are gap-free: the grid has zero margins/spacing, tile frames have no border, and the title/decode status are drawn inside the picture HUD (short prefix) instead of dedicated label rows. Hidden 1×1 transparent labels keep the per-tile UI Automation names (`A  file`, `GPU decode`, HDR state) available to the validation scripts.
- The status bar shows an `FPS` label derived from the renderer present counter (per-tile mode sums the tiles, unified mode counts its single surface). With two clips it reads 55.0 for per-tile and 50.0 for the unified surface; see `docs/performance.md`.
- Comparison modes also work on the unified surface: the selected pair is composed into the target cell with the same `D3D11Compositor` pass. `CompareMode` values are mapped explicitly to shader modes (the two enums have different orders; a direct cast had swapped Wipe/Overlay/Blink and is fixed with a unit check).
- Set `VCS_UNIFIED_GRID=1` to force one SDR swap chain, or `VCS_UNIFIED_GRID=0` to force per-tile swap chains. The unified grid supports linked or independent view controls, drag and drop, A/B Flicker and comparison modes. Native D3D11 libplacebo builds try the GPU HDR-to-SDR path on feature-level 11 or higher. Decoder-only NV12/P010 textures can use one reusable GPU copy per session before tone mapping. Set `VCS_NATIVE_PLACEBO_D3D11=0` to force the FFmpeg route.
- All comparison modes (Wipe, Split, Overlay, Blink and Difference) are composed on the GPU in one `D3D11Compositor` pass. Difference still reports MAE/PSNR, but the statistics are computed on the CPU at a throttled 2 Hz. For compatible same-size SDR analysis inputs, the GPU Difference shader samples 16-bit textures without first quantizing them to 8-bit, and statistics use the high-depth data when the cropped sizes match. HDR inputs still use preview-space Difference, not reference-grade HDR analysis. GPU/CPU agreement is covered by `d3d11_compositor` (overlay within 2 code values). `--compare-mode wipe|split|overlay|blink|difference` selects a mode without the combo.
- HDR10+ (ST 2094-40) and CUVA/HDR Vivid dynamic metadata are parsed per frame (targeted display peak in nits) and shown in the tile status as `HDR10+ peak N nits (not applied)`; the unit test builds synthetic side data for both formats (`hdr_metadata`, 10/10).\n- The probe parses the DOVI configuration record into `MediaMetadata` (`dvProfile`, `dvLevel`, `dvCompatibilityId`, `dvElPresent`) and the Color tab shows it in the Signal column, e.g. `HDR · HLG · DV P8`, with level/EL/compatibility details in the cell tooltip. Only Profile 8 claims RPU application; other profiles are reported as base-layer-only.
- The decoder can target HDR10 PQ (10-bit X2RGB10LE) and tiles present it through an R10G10B10A2 HDR10 or FP16 scRGB swap chain; unsupported colour spaces fall back to SDR. `--hdr-output` and the Color tab select the path, and the status bar reports how many tiles hold an active HDR swap chain. Programmatic checks: activation (`hdr10_present`) and frame-level agreement with the ffmpeg/libplacebo CLI reference (MAE 0.33, max 1 code value; `validate_hdr10_frame.ps1`). Visual HDR grading on an HDR display is still unverified.
- The Color tab reports the DXGI output's current HDR capability (e.g. `Display: SDR only · max 270 nits`) and keeps HDR modes disabled while the output reports SDR; `--hdr-output` can force the choice for validation.
- The tone-map selector (auto / BT.2390 / BT.2446 A / Hable / Mobius) drives the libplacebo graph; target peak and gamut remain preferences.

**This is a source implementation snapshot, not a Windows-verified release.** See `PROJECT_STATUS.md` and `BUGS.md` for the exact status.

## Important limitations

- The Windows/MSVC/Qt/FFmpeg build and real 8-source playback must be verified on the target PC.
- HDR10 PQ and scRGB output use per-tile swap chains and the FFmpeg libplacebo route. A hardware-decoded frame using that route is transferred to system memory. Real HDR display grading and the Inspector target-peak control remain pending.
- DV Profile 8 decodes and its HLG base layer is tone-mapped; see [`docs/dolby_vision_playback.md`](docs/dolby_vision_playback.md).
- The timeline shows the reference source’s absolute display-order frame number when known. A time seek into an unindexed range leaves the frame number blank rather than estimating it from FPS; seeking by frame builds the verified index.
- Each tile shows a top-centre readout (source resolution → displayed video area, area/source %, zoom ×, visible region) rendered inside the D3D11 swap chain with GDI text.
- Each loaded source has a full-duration seek bar and play/pause and frame-step controls under the master timeline. Using a source's transport detaches it from the master; select that source's **Sync** button to rejoin at the current master position plus its configured alignment offset. The ±2 s offset bar remains for linked playback.
- Grid view shows the full frame by default, without cropping. Multiple same-aspect sources form a source-aspect grid centered as one block: leftover bars stay outside the whole grid, so adjacent pictures still meet with no gaps when the window aspect differs from the video. Mixed source aspects leave bars inside the mismatched cells. **Crop to fill** remains available as a manual option and crops edges to fill every cell.
- Keep 4K60 sources on an SSD. Four/eight simultaneous 4K60 streams exceed a mechanical HDD's read throughput; the portable app location itself does not need to be on the SSD.
- Difference runs in linear light on 16-bit RGBA64 analysis previews (SDR sources) and reports MAE/PSNR. HDR sources are tone-mapped to 8-bit SDR first, so their difference falls back to the 8-bit path. Analysis previews use the same preview resolution (up to 1280×720), not full source raster.
- Software playback and CPU comparison previews always keep the decoded dimensions. **Inspector → View → Full-resolution ROI preview** requests source-sized GPU targets when zooming. A 3840×2160 BGRA preview alone uses about 32 MiB per frame. The 8-bit difference mode retains its original precision.
- Requested HDR10/scRGB output uses per-tile swap chains. Use the [four-source HDR benchmark](docs/performance_4k60.md#four-source-hdr-preview) to measure throughput on the target PC.
- The first seek to an unindexed frame scans from the source origin. Subsequent seeks to verified frames can land by raw PTS and check the next frame before displaying; ambiguous timestamps fall back to an exact scan. The bounded index is local to each decoder session and is not saved to disk.
- 8×4K60 HEVC 4:2:2 software decoding is not guaranteed to be real-time.
- Comparison export is offline only: decoding is still software. HEVC Main10 encoding prefers the NVENC GPU (P010LE) and falls back to CPU libx265; the legacy/libx264 path is used for non-10-bit-HEVC inputs. Exports contain no audio track, and HDR sources go through the existing SDR BT.709 libplacebo tone map (HDR output is not implemented). The encoded stream can be 10-bit, but the composed QImage is 8-bit RGB, so this is not a bit-depth-accurate HDR/10-bit pipeline.

## Windows development prerequisites

- Windows 10/11 x64.
- Visual Studio 2022 with Desktop development with C++ and Windows SDK.
- CMake 3.24 or newer.
- Qt 6 MSVC 2022 x64, including Widgets, Concurrent and LinguistTools. Set `VCS_UI_LANGUAGE=en` before launching if you want English UI or run English automation scripts.
- FFmpeg x64 development package containing `include`, `lib` and `bin`.
- The FFmpeg build must include `avfilter` and the `libplacebo` filter with a working Vulkan device for HDR preview (verified with FFmpeg 9.1 full build shared; `ffmpeg -filters` shows `libplacebo`).
- Native D3D11/libplacebo preview is compiled into Release 1.0 (`VCS_HAVE_NATIVE_PLACEBO_D3D11=1`). Its source is pinned as the `3rdparty/libplacebo` submodule at commit `1618bccc` and is configured through the external Clang/Meson build tree; see [Native D3D11/libplacebo build](docs/native_libplacebo_build.md).
- Qt and FFmpeg must use compatible architecture/toolchain/runtime builds.

Set environment variables:

```powershell
$env:Qt6_DIR = "C:\Qt\6.x.x\msvc2022_64\lib\cmake\Qt6"
$env:FFMPEG_ROOT = "D:\SDK\ffmpeg-shared"
```

## Configure, build and test

Run from the repository root in a Visual Studio 2022 x64 Developer PowerShell:

```powershell
./scripts/doctor.ps1
./scripts/configure.ps1 -Qt6Dir $env:Qt6_DIR -FfmpegRoot $env:FFMPEG_ROOT
./scripts/build.ps1 -Configuration Release
```

Equivalent direct commands:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DQt6_DIR="$env:Qt6_DIR" `
  -DFFMPEG_ROOT="$env:FFMPEG_ROOT" `
  -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

## Command line

```powershell
VideoCompareStudio.exe [video files...] [--slot N <file>]... [--play]
```

Files passed on the command line fill the visible slots in order; `--slot N <file>`
loads a file into a specific one-based slot (2–8) and grows the layout when
needed. `--play` starts synchronized playback after probing and start-frame
seeks finish. This path is also used for repeatable smoke tests.

### Unattended export

```powershell
VideoCompareStudio.exe --export-out build\compare.mp4 `
  --export-start 0 --export-end 2 --export-mode 2 `
  --export-ref build\testmedia\clipA_720p30.mp4 `
  --export-cand build\testmedia\clipB_1080p25.mp4
```

To export the current multi-source Grid view (2–8 tiles, native resolution):

```powershell
VideoCompareStudio.exe --export-out build\grid.mp4 `
  --export-view --export-start 0 --export-end 2 `
  --export-input build\testmedia\clipA_720p30.mp4 `
  --export-input build\testmedia\clipB_1080p25.mp4 `
  --export-input build\testmedia\clipC_hevc10_420.mp4 `
  --export-input build\testmedia\clipD_hevc10_422.mp4
```

`--export-input` may be repeated for up to eight tiles. `--export-view-scale`
sets the same zoom for all tiles in this headless path (the window uses each
tile's actual zoom/pan), and `--export-view-fill` enables Crop to fill. Grid-view
export always uses the source raster, the highest source frame rate, and the
highest source codec profile (HEVC Main10 when any input is 10-bit HEVC).

The application loads both files through the normal probe/decoder path, waits
for the first decoded frame of each source, runs the export, prints the absolute
output path to stdout and exits with code 0 on success or 1 on failure. Optional
`--hdr-output hdr10|scrgb|sdr` selects the HDR presentation path. It forces the
choice even when the display probe reports SDR (useful for validation); the
status bar then reports how many tiles actually hold an HDR swap chain, and
unsupported colour spaces fall back to SDR. `--export-fps <fps>` overrides the output frame rate. `--export-max-dimension <px>`
sets the longest edge of the decoded previews (0–8192, default 1280; 0 keeps the
source raster), which also determines the output resolution. `--export-mode` uses the
CompareMode values: 1 Split, 2 Wipe, 3 Overlay, 4 Blink, 5 Difference; Grid (0)
is rejected in this legacy two-source path because it has no single comparison
image. Use `--export-view` for the current multi-source Grid view.

## Comparison export

The top toolbar's **Export…** button in Grid mode writes the current multi-source
view: all visible sources, the same 1×2 / 1×3 / 2×2 / … grid as the preview,
each tile's zoom/pan, and the current Crop-to-fill state. It exports the full
common duration of all active sources. In Split, Wipe, Overlay, Blink or
Difference mode it keeps the older behavior: the selected Reference/Candidate
pair, the current compare mode, wipe position, overlay opacity and both
per-source view transforms.

- Offline composition and encoding run on a `QtConcurrent` worker; the status
  bar shows percentage progress and the button is disabled until the export
  finishes. Failures show the exporter error in a message box.
- All inputs are decoded with FFmpeg software decoders. Output frames are
  paired by PTS on the export timeline (never by frame index): each output time
  uses the newest source frame at or before it, and a missing source frame
  reuses the previous one.
- The windowed UI uses the original source raster (0 maximum-dimension cap), so
  the test 4K sources produce 3840×2160 output. The legacy two-source CLI
  default remains a 1280-pixel long edge unless `--export-max-dimension 0` is
  passed. The output uses the largest source raster and highest source frame
  rate; the two-source comparison path keeps the reference stream rate.
- If any source is HEVC 10-bit, the output is HEVC Main10 10-bit 4:2:0. The
  encoder tries `hevc_nvenc` (GPU, P010LE) first, then `libx265` (CPU), then
  falls back to libx264. Other inputs use libx264 (CRF 20), then MPEG-4 Part 2.
  The completion dialog reports the encoder and bit depth. The MP4 video
  timeline starts at PTS 0.
- The export zoom is resampled on the CPU with swscale Lanczos (the same
  quality class as the hardware preview's Lanczos path). It interpolates the
  visible source crop; it does not invent detail, so heavy zoom can look
  softer. The composed RGB image is 8-bit even when the encoded stream is
  10-bit.
- The output frame rate is clamped to 1–60 fps.
- There is no audio track.
- HDR (PQ/HLG) sources go through the same libplacebo BT.2390 SDR BT.709 tone
  map as the preview. HDR output is not implemented.
- In the two-source comparison path, Split/Wipe/Overlay/Blink/Difference are
  supported; Blink alternates Reference and Candidate every 500 ms on the
  export timeline. Grid mode is handled by the multi-source view path above.

## Verified local build (Ninja)

The machine documented in `PROJECT_STATUS.md` builds with Ninja + MSVC because the Visual Studio "CMake tools" component is not installed. `scripts/build_ninja.cmd` expects `ninja.exe` in the VS CMake tools folder or in `build/tools/ninja.exe`.

```powershell
./scripts/build_ninja.cmd            # configure
./scripts/build_ninja.cmd build      # build Release
ctest --test-dir build -C Release --output-on-failure
```

Test clips can be generated with the bundled FFmpeg:

```powershell
$ff = "$env:FFMPEG_ROOT/bin/ffmpeg.exe"
& $ff -y -f lavfi -i "testsrc2=size=1280x720:rate=30" -t 30 -c:v libx264 -pix_fmt yuv420p build/testmedia/clipA_720p30.mp4
& $ff -y -f lavfi -i "testsrc2=size=1920x1080:rate=25" -t 30 -c:v libx264 -pix_fmt yuv420p build/testmedia/clipB_1080p25.mp4
& $ff -y -f lavfi -i "testsrc2=size=1920x1080:rate=30" -t 6 -c:v libx265 -pix_fmt yuv420p10le -x265-params log-level=error build/testmedia/clipC_hevc10_420.mp4
& $ff -y -f lavfi -i "testsrc2=size=1280x720:rate=30" -t 6 -c:v libx265 -pix_fmt yuv422p10le -x265-params log-level=error build/testmedia/clipD_hevc10_422.mp4
& $ff -y -f lavfi -i "testsrc2=size=1280x720:rate=30" -t 20 -vf "select='not(mod(n,3))'" -fps_mode vfr -c:v libx264 -pix_fmt yuv420p build/testmedia/clipE_vfr.mp4
```

## Validation scripts

All harnesses expect the generated clips under `build/testmedia`. The UI
harnesses drive the real Qt widgets through UI Automation; `validate_export.ps1`
drives the unattended `--export-*` path and verifies the produced MP4 files with
`ffprobe`.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_ui_smoke.ps1        # 11 checks: play/pause/step/seek/A-B/close
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_ab_edge_cases.ps1    # 11 checks: Shift while playing, Alt+Tab, stepping
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_view_transform.ps1   #  7 checks: independent zoom/pan and ROI restore
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_vfr_sync.ps1         #  7 checks: VFR detection, duration, seek, step
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_eight_sources.ps1    #  7 checks: 8 sources, pause, memory, close
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\stress_eight_4k60.ps1        # 7 checks: 8 x 4K60, GPU/VRAM sampling, clock tracking
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_hdr_tonemap.ps1     # 12 checks x 3 runs: HDR tone map, play/seek/step, close
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_export.ps1          # 20 checks: Wipe + Difference MP4 export verified with ffprobe
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_export_view.ps1     # 84 checks: 2/3/4-source native grid, zoom, fill, HEVC Main10
```

`validate_hdr_tonemap.ps1` needs a real HDR clip (default: the DJI Dolby Vision
Profile 8 HLG sample) and verifies the per-tile `HDR→SDR` marker, playback, seek,
frame stepping and a clean close, saving a window screenshot per run.

They bring the application window to the foreground while running and report PASS/FAIL plus an exit code.

## GPU diagnostics

```powershell
./scripts/gpu_diagnostics.ps1
./scripts/gpu_diagnostics.ps1 -InputFile "D:\Media\sample.mp4"
./scripts/test_d3d11va.ps1 -InputFile "D:\Media\sample.mp4" -Mode D3D11VA
./scripts/test_d3d11va.ps1 -InputFile "D:\Media\sample.mp4" -Mode Software
```

The application reports the negotiated path per tile after the first decoded frame. On the verified RTX 4060 Ti machine, H.264 8-bit and HEVC Main10 4:2:0 use D3D11VA, while HEVC 4:2:2 10-bit falls back to software by design.

## Portable packaging

After a successful Release build, run packaging from the Visual Studio x64 Developer PowerShell with the Qt `bin` directory on `PATH`. This lets `windeployqt` bundle the x64 MSVC redistributable; the launcher does not install it.

```powershell
./scripts/package_portable.ps1 -Configuration Release -FfmpegRoot $env:FFMPEG_ROOT
```

For a native HDR preview package, build the interop configuration with `-DCMAKE_BUILD_TYPE=Release`, then supply `-BuildDir`, `-PlaceboBuildDir`, and `-PlaceboRuntimeDir` to the packaging script. Use a fresh `-OutputDir`. Open `VideoCompareStudio.exe` for automatic renderer selection. `Launch-Native-HDR.cmd` can still force the shared SDR renderer and the native mapper. Benchmark the automatic selection with `scripts/measure_tile_fps.ps1 -Automatic -Maximized -Portable -Executable <exe>`.

Test the resulting `portable\VideoCompareStudio` folder on a clean Windows machine without Qt/FFmpeg development directories on `PATH`. Review FFmpeg licensing and redistribution notices before distributing binaries.

## Design documents

- [`docs/architecture.md`](docs/architecture.md)
- [`docs/sync_engine.md`](docs/sync_engine.md)
- [`docs/ui_design.md`](docs/ui_design.md)
- [`docs/hdr_pipeline.md`](docs/hdr_pipeline.md)
- [`docs/hdr_color_pipeline.md`](docs/hdr_color_pipeline.md) — detailed HDR requirements and acceptance matrix
- [`docs/phase3_multi_source.md`](docs/phase3_multi_source.md)
- [`docs/performance_4k60.md`](docs/performance_4k60.md) — 8 × 4K60 H.264 / HEVC Main10 stress results
- [`docs/dolby_vision_playback.md`](docs/dolby_vision_playback.md) — DOVI Profile 8 test: HLG base + RPU applied via libplacebo, P5/P7 etc. still unvalidated
- [`docs/gpu_hardware_decode_4060ti.md`](docs/gpu_hardware_decode_4060ti.md) — D3D11VA path, expected decode policy and diagnostics
- [`docs/phase3_validation_prompt.md`](docs/phase3_validation_prompt.md)
- [`docs/harness_workflow.md`](docs/harness_workflow.md)

## Development rule

Implement one coherent task at a time. Compile, test, record evidence and update the project status before moving to the next task. Do not treat generated code or a visible UI control as proof that the end-to-end feature works.
