# VideoCompare Studio — Project Status

> Baseline: `0.3.1` (Phase 3 + Shift A/B Flicker source snapshot)  
> Handoff revision: `0.3.1-harness-handoff-2026-11-28`  
> Target: Windows 10/11 x64, MSVC 2022, C++20, Qt 6, FFmpeg, Direct3D 11.

## Inspector rail cleanup · 2026-12-25

Removed the duplicate vertical `INSPECTOR` tab at the far right of the window. The **Inspector** checkbox in the top toolbar remains the single open/close control for the right-hand inspector panel. A real UI Automation check confirmed the rail is absent and the toolbar toggle changes Off → On → Off, opening and closing the panel. CTest is **37/37** and the four-source 4K60 Dolby Vision gate passed again (exit 0, all runs near 60 fps per tile). New portable exe SHA-256: `18EFE824F542F7261B7E93BC927D8F2BDB18E8299C192845BF6956C5103BCB80`.

## Timeline slider, Video tab icon, native multi-source view export · 2026-12-23

The timeline's leading stretch now pushes the seek slider down with the bottom-aligned transport buttons (at 3840×2160 UI scale the slider bottom is 6 px above the Play button top instead of floating at the top of the timeline bar). The **Videos** tab now uses a blue video/play icon matching the **Folders** tab.

In the default **Grid** view, **Export…** now exports the current multi-source picture rather than only a selected pair: all visible sources in the same 1×2 / 1×3 / 2×2 / … layout, each source's own zoom/pan, and the current Fit/Crop-to-fill state. It uses the largest source raster (3840×2160 for the test data) and highest source frame rate (29.97 fps). Split/Wipe/Overlay/Blink/Difference still export the selected reference/candidate pair, now also at native windowed resolution. The legacy two-source CLI keeps its 1280 default unless `--export-max-dimension 0` is passed.

Export encoding now follows the highest source profile: HEVC 10-bit inputs produce HEVC Main10 10-bit 4:2:0 at 4K/29.97. The encoder tries GPU `hevc_nvenc` (P010LE) first, then CPU `libx265`, then the existing libx264/MPEG-4 fallbacks; other inputs stay on libx264. The completion dialog reports encoder name, bit depth and GPU/CPU. Zoomed tiles are resampled with swscale Lanczos on CPU; it is high-quality interpolation, not recovered detail, and the composed QImage is still 8-bit RGB even though the encoded stream can be 10-bit. Export still has no audio track and no HDR output.

New `scripts/validate_export_view.ps1` passed **84/84 checks** on real 4K clips: 2/3/4-source exports are all 3840×2160 HEVC Main10 `yuv420p10le` at 29.9697 fps with the expected preview-fit grid bounds (2-source 1080-row letterbox, 3-source 720-row, 4-source full 2×2), distinct tiles, Crop-to-fill full-frame output, and a 1.44× zoom matching the centered source crop (PSNR 39.09 dB). The encoder was `hevc_nvenc` GPU. `scripts/validate_scene_workflow.ps1` was rerun after the UI changes: **280 checks, 0 failures**. CTest is **37/37**.

The display returned to 3840×2160, and the final four-source 4K60 Dolby Vision gate passed on the final `7F25CFAFFAAABD0F7A0DEF1F9307139D3659F3DAEB135D3157D3C423DBF5A44B` binary: all four tiles 60.00 distinct frames/s in every run, 4/4 runs, exit 0 (`out/verify-1219/dv-gate-export-view-validation.txt`). An earlier gate invocation without the Qt `bin`/plugin directories on PATH failed CTest with missing `Qt6Widgets.dll`; that was an environment error and the rerun above used the proper Qt environment.

The 1.0 Release was built with the native D3D11/libplacebo path enabled (`-DVCS_HAVE_NATIVE_PLACEBO_D3D11=1`; linked `vcs_placebo_d3d11`; `libplacebo-402.dll` shipped). libplacebo source was previously only an external sibling clone; it is now pinned as the `3rdparty/libplacebo` Git submodule at `1618bccccdec31bcf9ef87064f2d1b5af32505e5` (`v7.387.0-169-g1618bccc`). CMake falls back to that source path when `VCS_PLACEBO_SOURCE_DIR` is unset, and the build/probe scripts prefer it. This is a source-only follow-up commit; the already-published 1.0 asset was built from the same libplacebo revision, so its binary is unchanged. See [Native D3D11/libplacebo build](docs/native_libplacebo_build.md).

## Scene browser: two automatic folder modes and real-data workflow · 2026-12-22

The folder browser now has only **Single folder** (default) and **Compare folders**. The third `Single folder / by name`, the manual file list selection, `Files per scene` and `Open selected together` are hidden/removed from the UI. Single-folder mode groups every file by the leading number before the first underscore (`00_`, `01_`, ...) and includes every file of that number; model slots are sorted by the model token (Luna, Pocket3, Pocket4, Pocket4P) and scene sizes may vary. Compare-folders mode auto-adds every entered/browsed/dropped folder and auto-loads the first complete scene (exact relative names first, numeric prefix fallback); the `−` button removes a model and the new configuration auto-loads, so ModelA/ModelB → ModelA/ModelC only needs remove then add. Changing modes clears the previous folder layout. First successful comparison and every changed folder configuration auto-save a `.vcset.json`; reopening restores the saved start scene. Legacy mode 2 manifests still load as single-folder.

`scripts/validate_scene_workflow.ps1` runs the real windowed UI end to end (UIA + Win32 input). It passed **280 checks, 0 failures**: single folder 20 scenes (00↔19, both boundary buttons disabled), multi folder complete scenes 00/02/03/07 (00↔07), remove/add model, playback + 2-notch wheel zoom to 1.44× while playing + pause + right-click reset, playback resuming after Next, both JSON reloads, and repeated full forward/backward cycles. Output: `out/verify-1219/scene-workflow-run.txt`, `out/verify-1219/scene-workflow/`. The reusable checklist is `docs/scene_workflow_checklist_zh.md`.

Also in this pass: the bottom-left timeline playback controls are bottom-aligned to the timeline's bottom edge (no 4 px bottom gap), and the in-picture HUD font sizes are smaller: filename 15→13 px, details 12→10 px, red note 18→15 px. `VCS_TRACE_VIEW=1` now logs unified-grid wheel/reset transforms as well.

CTest is **37/37**. The 4K60 four-source gate attempt on this build did not pass because the active display had changed to the 1920×1080 `USB Mobile Monitor Virtual Display` (the VX2478-4K-HD monitor is not attached): the four-tile target halved (762×429 versus 1525×858) and frame rate fell to about 21 fps. Log: `out/verify-1219/dv-gate-scene-workflow-validation.txt`. After the 4K display was connected again, this gate was rerun on 2026-12-23 and passed (see the top section).

## Windowed screenshot and hard-vs-soft sharpness check · 2026-12-22

The normal (non-fullscreen) toolbar now has a **Screenshot (F12)** button; F12 also works in windowed mode. It saves only the current video-grid rectangle (tiles + in-picture HUD, without toolbar, side panels, timeline or desktop) as a PNG. The screen grab is cropped using the grid's device-pixel ratio; fullscreen F12 keeps saving the whole screen. `scripts/validate_windowed_screenshot.ps1` verified the windowed capture is pixel-for-pixel equal to the current screen crop (2780×1540) and that windowed and fullscreen F12 both save new PNGs (fullscreen 3840×2160). Output: `out/verify-1219/windowed-screenshot/`.

The user's 3840×2160 screenshot `VideoCompare-20261222-074309-072-2e9032f2.png` (same clip, 6.92×, visible 555×312, after the zoom double-crop fix) confirms the hardware tile is sharper: over the same 1920×1080 picture area, luma Laplacian magnitude mean 1.850 vs 0.912 and mean gradient 0.773 vs 0.514 for hardware vs software (mean abs pixel diff 1.785/255). At 6.92× the hardware native path uses libplacebo Lanczos upscaling of the 555×312 ROI, while software uses a GPU linear sampler over the 3840×2160 BGRA frame; at 1× it is Hermite+AA vs linear. This is the known scaler gap, not a decoded-value difference. Decode policy is unchanged: normal playback prefers hardware whenever available; `VCS_FORCE_DECODE` is test-only.

## 8K HDR tag gate and Canon 4:2:2 evaluation · 2026-12-21

An 8K30 HDR sample (7680×4320 HEVC Main10, `yuv420p10le`, PQ limited, primaries SMPTE432/Display P3, matrix BT.709) was rejected by the native libplacebo HDR gate because it required BT.2020 primaries and BT.2020_NCL matrix. It fell back to CPU transfer + FFmpeg libplacebo filter (`path=filter-sdr fallback=1 cpu_transfer=1`) and presented ~7 fps. The gate now accepts any primaries/matrix libplacebo can map, still defaulting untagged input; the sample now renders native `d3d11-sdr` from the P010 decoder surface at display target 1522×856. `D3D11VideoWidget` per-tile swap-chain buffers changed 2→5: default per-tile playback rose from 12.5 to 25.3 presented fps. The remaining presentation-pacing issue is fixed: MainWindow now presents a per-tile frame synchronously before waking the decoder, so the next tone map cannot be queued ahead of the tile's Present; sub-45 fps sources retry a busy Present after 2 ms; and >=8K sources use libplacebo's built-in bilinear downscale (hdrGpu p50 15.7 → 6.29 ms; `VCS_8K_SCALER=hermite` restores the quality filter). Final 30 s default per-tile run: 838 presented / 839 taken / 839 hwFrames, every complete 2 s window 59–61 frames, 779/26.016 s = 29.94 fps, ptsGap p50 32.5 ms / p95 41.9 ms. Single 4K60 DV per-tile also rose from ~30 to 35.8 fps. Logs: `out/verify-1219/profile-8k-28-final30/`, `profile-4k60-11-final/`.

The supplied `VCS-SDR-YUV-Grid-013619f6.patch` was applied and built (38/38 CTest) but does not apply to the Canon 4:2:2 clips: those are HEVC Rext `yuv422p10le` 4K59.94. Its `describeGridYuv` only accepts 8-bit `AV_PIX_FMT_YUV420P`/`YUV444P` and rejects PQ/HLG (swYuvUploads=0). Four-way Canon 3E2A3729 fps was ~10.2–11.1 with the switch off and 9.85 with it on (slot 1), no improvement; Canon HDR 422 already used libplacebo three-plane upload (`mapped=352`, target 3840×2160). The patch was reverted after evaluation. Details and logs are in [the validation notes](docs/playback_validation_zh.md).

Environment at the time of that run: the 4K monitor was inactive; the 1920×1080 USB virtual display gave only 21 fps on the four-source DV gate. The 4K display was restored on 2026-12-22 and the gate then passed (below); CTest 37/37.

## 4K display restored; hardware vs software zoom consistency · 2026-12-22

On the restored 3840×2160 display the four-source 4K60 DV gate passed: all four tiles 59.93–60.01 distinct frames/s, P95 gap 20.0–21.5 ms, longest gap 24.0–28.7 ms, fallback 0 (`out/verify-1219/dv-gate-4k-restored/`). The 8K30 HDR per-tile path was rechecked at the 4K-desktop target 3044×1712: 59–61 frames in every complete 2 s window, busy=0, hdrGpu p50 5.24 ms (`out/verify-1219/profile-8k-29-4kdisplay/`). CTest 37/37.

Added `VCS_FORCE_DECODE` (1-based slot, e.g. `1=hardware,2=software`) as a test-only override. With the same 3840×2160 HEVC Main10 clip in both slots, local zoom (2.01×) and clicking the two tiles then holding Shift exposed a real per-tile bug: after zoom the hardware tile was cropped a second time by `renderNativeSdrPreview()` because its native preview texture already contained the zoom ROI (`nativeSdrPreviewCropped`). Hardware and software showed different ROIs (mean abs difference 41.43/255). The per-tile path now skips the view transform for pre-cropped native previews and maps the pixel probe through the crop; after the fix both show the same ROI at 2.01×, the probe returns the same source pixel and YUV/RGB values, and Shift A/B equality is exact (0). A residual difference remains at 1.00× (mean abs 3.88/255) and 2.01× (1.90/255) because hardware uses libplacebo Hermite+AA while software uses swscale→BGRA→GPU linear sampling; details and logs are in [the validation notes](docs/playback_validation_zh.md), `out/verify-1219/hard-soft-{1,3}/`.

The whole flow is now reproducible without manual input: `scripts/validate_hard_soft_zoom.ps1` launches the app with forced per-slot decode modes, reads tile rectangles and mode labels through UI Automation, sends a programmatic 5-notch mouse wheel (1.15^5 = 2.011357), snapshots, clicks both tiles, holds/releases Shift and computes on-screen pixel statistics. Latest run: 8/8 checks passed; `VCS_TRACE_VIEW=1` showed both tiles at exactly 2.011357; hardware-vs-software mean abs 1.885/255 at 2.01× (5.2% pixels >8), 0.000 while Shift is held, 1.885 again after release. `VCS_TRACE_VIEW` is an env-gated diagnostic log; the automated script and its screenshots are `out/verify-1219/hard-soft-auto/` with `hard-soft-auto-run.txt`. Note the published preview.4 exe predates this fix; the current verified build is `E541A6F8ADAD8B3E2A3565A2B40BD50EAFF49594186B4DD2434A1766E61AF34A`.

## Paused raw-pixel inspector and scaling options · 2026-12-20

Paused hover over a tile now shows the source pixel coordinate, format/bit depth/range/matrix, raw YUV codes and matrix/range-converted source RGB. Values come from the decoded source frame (NV12/P010 after an on-demand GPU readback for D3D11VA), not from the scaled or tone-mapped preview. YUV422P shares horizontal chroma, YUV444P does not, and 10-bit codes stay in 0–1023. HDR rows are explicitly labelled as source codes only; tone-mapped RGB is not presented as original data. The new `source_pixel` CTest covers 420/422/444, NV12, P010LE, RGB24, bit-depth and matrix/range cases and pointer mapping.

The 960×540 preview target is derived from the current tile cell, display DPR and source aspect, not a constant. libplacebo D3D11 previews now use the mpv defaults: **Lanczos upscaling and Hermite downscaling** with anti-aliasing (Bicubic is optional and slower). D3D11VA SDR previews in Grid now take the same libplacebo path and filters as HDR (NV12/P010 original surface to the display-sized target) instead of the compositor's linear sampler. `previewContentSize` and `contentSizeHint` no longer cap at the source, so Lanczos upscaling also applies below display size; zoomed native previews now crop the visible source ROI for all HDR, not just Vivid. N150 low-power still defaults to bilinear for all native previews where target != source: the measured quality paths were single-digit fps versus 26–30 fps for bilinear; `VCS_VIVID_SCALER=mpv` forces quality and `bilinear`/`hermite`/`bicubic` remain fast presets. Final Release `CDB0063EDA2BAAEF13F764C0B41E0EE500890F4F516C4E758DA4555C84AAFF0D` passed 37/37 CTest and the four-run 4K60 DV gate at 60.00/60.00/60.00/60.00 fps; RTX four-way 4K60 SDR smoke held 60.2 fps per tile. See [the full notes](docs/playback_validation_zh.md).

## Fit-centered gapless grid (Crop to fill off) · 2026-12-20

The default is again full-frame Fit, never cropping. `UnifiedGridView::gridContentRect` now makes a source-aspect content rectangle for all cells and centers the whole grid: with same-aspect sources the leftover bars move outside the grid and adjacent pictures meet exactly. The compositor's per-cell viewports, HUD, comparison overlays, borders, hit testing, pixel probe and `previewContentSize` all share that content rect. Mixed source aspects still leave bars inside cells that differ from the anchor aspect; this cannot be eliminated without cropping or stretching. `Crop to fill` remains an optional manual toggle (off by default). Regression coverage checks a 2.4:1 source pair in a 16:9 target has seamless row and column boundaries with bars only outside. The 3840×2160 four-HDR default-fit screenshot is `out/verify-1219/fit-gapless-4vivid/screen.png`. Final Release `B7366124AD0A965CC67DF6080C476816A2CA2F80A2E843B67422929D0FB08E3F` passed 37/37 CTest and the four-run DV gate at 60.00/60.01/60.00/60.00 fps. See [the scaling and HDR strategy notes](docs/scaling_hdr_strategy.md).

## Vivid zoom ROI and final HDR regression · 2026-12-20

Zoomed Vivid tiles now render the visible source ROI directly into the display-sized native target instead of creating a 3840×2160 intermediate. On Intel N150, four 4K30 Vivid streams at 2.49× zoom went from a source-sized target and 2.7–5.7 HUD fps to a 960×540 target with 30.09 mapped and 30.01 distinct presented PTS/s in a 12-second steady window; the crop matches the centre of the source-size preview at RGB MAE 0.54/255. An explicit Full-resolution ROI choice keeps the previous source-sized path. See [measurements and test scope](docs/playback_validation_zh.md#最终回归与补充验证2026-12-20).

The same Windows Release binary passed 36/36 CTest and the four-run 4K60 Dolby Vision gate (59.60–59.99 fps per tile, zero fallback presents). The 10-bit 4:2:2 PQ software upload reaches 46.05 fps from 28.85 with the upload disabled and matches the fixed-BT.2390 filter reference at MAE 0.108/255; it is not real-time. High-rate 10-bit SDR reaches 59.88 fps single and 59.95 fps with four tiles.

## Grid startup, presentation and Vivid viewport · 2026-12-19

Contiguous startup slots are probed together. The unified grid primes linked decoders before clock start. The tested RTX 4060 Ti uses three swap-chain buffers and up to two pending flips. The tested Intel N150 uses direct plane sampling only for downscaled Vivid SDR previews with valid scene statistics. A seek back to the first display frame can recover its missing CUVA side data. See [measurements, test scope and overrides](docs/playback_validation_zh.md). The same Release executable passed 35 functional tests and the four-run P8.4 gate. Startup latency remains measurable. UHD 770 and AMD remain unverified.

## Unified grid scheduling · 2026-12-18

The diagnostic branch now yields a bounded submission opportunity to a starved grid and polls DXGI frame latency before composing during playback. See [measurements and limitations](docs/gpu_profile_zh.md) and [the HDR Vivid A/B test](docs/gpu_profile_usage_zh.md). The physical RTX display passed the portable regression with and without selection borders. The virtual display failed the same FPS check. A new N150 measurement is still needed.

## Opt-in playback profiling

The diagnostic branch adds periodic playback counters and sampled D3D11 queries. See [the experiment record](docs/gpu_profile_zh.md) and [capture guide](docs/gpu_profile_usage_zh.md). Default swap chain sizing and frame queue limits are unchanged. The three-buffer experiment requires explicit profiling settings. Intel and AMD measurement remains outstanding.

## Window assistant and Chinese interface

- Simplified Chinese is the default interface language. The workspace uses rounded controls and a shared folder icon.
- The Window Assistant edits all loaded slots in one dialog. The original filename wraps to fit the tile, followed by the optional larger red note. Notes follow their slots across scene switches in the current session.
- Two left-clicked video tiles form a rolling A/B pair, marked by red borders. Holding Shift uses the existing synchronized frame references. Dragging to pan leaves the pair unchanged.
- The Windows GUI was checked with four sources, saving notes for A and D together and checking the labels in windowed and F11 fullscreen modes. Windows Release CTest passed 31/31.

## Cross-vendor GPU playback

- Device selection follows the Windows DXGI high-performance adapter preference. SDR continues to use D3D11VA where the adapter supports the source codec and profile.
- The native libplacebo HDR-to-SDR path now accepts standard D3D11VA NV12/P010 decoder surfaces. When a surface is not directly shader-readable, it is copied GPU-to-GPU into a reusable texture. The Dolby Vision seek and ROI tests passed for both surface paths on an RTX 4060 Ti. Intel and AMD hardware throughput remains unverified.
- In a four-stream 4K60 SDR comparison on this machine, both the previous portable build and the new build dropped frames. The stage trace put the 95th percentile of logged FFmpeg shared-context waits around 60 ms while DXGI Present calls took about 0.1 ms. The same pattern appeared on both drives.

## Automatic comparison manifests

- Opening a folder comparison for the first time writes its complete catalog to `video_cmp_json` beside the executable. The catalog preserves missing slots and uses absolute media roots with relative paths inside each root.
- The Windows app opened the original four-camera test set by scene number and advanced from 03 to 07 with the Right key, skipping two incomplete scenes. A separate four-camera, single-folder scan saved 20 scene entries, 14 of them complete. Loading the generated multi-folder manifest reopened all four sources at 00. Windows Release CTest passed 30/30.
- The scene list now hides incomplete groups and numbers the visible scenes consecutively. The two existing manifests reopened with 4 and 14 visible scenes respectively. Manually verified that slot D kept its name through fullscreen playback, switching 03 → 07 → 03, and frame stepping. Windows Release CTest passed 30/30.

## Four-source 4K30 scene playback

- The SDR unified renderer now covers four or more UHD sources at 29 fps or higher. With the original camera clips in scenes 00 and 02, separate swap chains had reduced tile D to 3.71 and 2.34 presented frames/s. The new automatic path delivered 29.99 and 29.42 frames/s per tile in the same tests. Loading the comparison JSON and switching 00 → 02 → 00 during playback also kept the unified renderer active. Windows Release CTest passed 30/30.
- Repeat scene navigation caches metadata and moves decoder teardown off the UI thread. Opening a different scene still waits for its four first frames. The main timeline holds the previous views until linked sources have resolved a seek, then resumes the master clock.
- Playback resumed by a scene switch fills the existing bounded decoder queues before restarting the master clock. In a fullscreen 14 → 15 → 16 → 15 → 14 → 15 run, four repeat switches presented 90 distinct frames per tile in the first three seconds. The first entry into scene 15 presented 76–78 frames per tile in that window. Individual demux reads from the original HDD took up to 130 ms during that entry. Direct playback of scene 15 from HDD and SSD reached about 29.97 fps per tile in separate runs.
- Local MP4/MOV/M4V playback now uses a 1 MiB compressed-input buffer per UHD source when at least four UHD sources are active. In a fullscreen 02 → 03 → 02 → 03 run from the original HDD, each tile presented 89, 88 and 90 distinct frames respectively in the first three seconds after each switch. Longest subsequent gaps during the first 30 seconds were 75, 106 and 46 ms respectively. The older portable build also played scene 03 smoothly when opened directly, so that run does not establish a before-and-after gain during scene navigation. Windows Release CTest passed 30/30.

## JDD/SR scene navigation — 2026-12-12

- The Media panel's Folders tab supports one folder per model and fixed-size groups within one folder. Scene changes reuse the existing decoders and presentation paths, retaining view and comparison preferences.
- Windows Release CTest passed 30/30, including the catalog and Qt sidebar cases. [Scene workflow and verification](docs/scene_navigation.md)
- The single-folder name mode recognizes files such as `00_Luna_clip.mp4` and skips groups missing any selected model.

## Automatic HDR output and HLG preview — 2026-12-11

- Auto output checks the window's display. It chooses scRGB for HDR tiles when Windows HDR is active and the renderer accepts the swap chain. SDR tiles retain SDR presentation. An SDR display, rejected HDR swap chain or forced SDR grid routes HDR sources to SDR preview.
- The default HDR-to-SDR rule distinguishes Dolby Vision P8.4 from non-Dolby HLG. HLG uses BT.2446 A with a shared gamma of 0.64, selected from the two Windows Media Player reference captures. The native HDR Vivid path additionally applies valid CUVA scene-luminance statistics.
- On the same aligned references used in the HLG verification below, native GPU mean RGB error changed from 55.19 to 7.19 on DJI HLG and from 51.95 to 9.16 on Huawei Vivid. This validates the sampled SDR presentation. HDR route selection is covered by policy tests and HDR presentation tests, while visual comparison on a physical HDR monitor remains unverified.

## HLG and HDR Vivid SDR verification — 2026-12-11

- Compared the current native BT.2390 SDR preview against the FFmpeg/libplacebo CLI with the same curve and peak detection disabled. Across three sampled frames per clip, RGB MAE was 0.32–0.33 for DJI `DJI_20260812221654_0011_D.MP4` and 0.92–1.10 for Huawei `VID_20250101_095359.MP4` on an 8-bit scale.
- Aligned to Windows Media Player captures by image gradients. DJI frame 257 was the best match among several nearly identical frames (approximately 4.271 s). Huawei matched frame 131 (4.339 s). Native BT.2390 RGB MAE against the Windows captures was 55.19 and 51.95 respectively in the image area away from overlays. A BT.2446 A trial measured 27.07 and 25.69. The GPU previews contained almost no near-white clipping in the sampled regions, but the bright areas were much brighter than the Windows references.
- HDR Vivid scene statistics changed the GPU output by 2.16–2.24 RGB codes on three other sampled frames. At frame 131, enabling them improved the Windows comparison from 51.95 to 49.80. The portable build also displayed this clip sideways because it did not apply the container's 90-degree display transform. The comparison image was rotated offline for colour measurement.

## Dolby Vision P8.4 SDR highlight detail — 2026-12-10

- The default SDR preview for single-layer P8.4 applies BT.2446 Method A and a global gamma of 0.8 with the RPU active. The native path uses libplacebo on D3D11 and the SDR filter applies the same mapping settings. New decoders take the Color inspector's tone-mapping selection before opening.
- The Windows Media Player reference aligned to source frame 1659 (27.633 s). In the right-hand cloud patch, the 10th–90th percentile of 8-bit luma was 235–246 before, 176–203 after and 181–210 in the reference. Mean RGB error over the picture region above the controls dropped from 50.47 to 7.37. These figures describe this SDR reference frame. Release CTest passed 28/28.

## Per-frame HDR metadata and processing policy — 2026-12-09

- `DecodedFrame` retains FFmpeg's original colour tags and structured mastering, content-light, Dolby Vision, HDR10+, CUVA and ambient side data. The snapshot owns only side-data buffers. The existing FFmpeg/libplacebo filter associates delayed outputs with the input snapshot by PTS; the native D3D11 bridge records the operator and metadata it applied.
- Real DJI P8.4, Huawei CUVA and HDR10+ clips pass matching checks for continuous playback, direct seek and frame stepping. The HDR10+ fixture changes average MaxRGB from 1037/100000 to 297/100000 at 125 ms, and all three routes retrieve the new value. The Dolby Vision filtered PQ route preserves the original HLG tags.
- The opt-in fixed SDR comparison shares BT.2390 and the SDR target across compatible sources while bypassing metadata adaptation. Source-specific metadata remains available for inspection. `VCS_TRACE_HDR_DECISION=1` writes bounded background batches of per-frame decisions. HDR Vivid still applies only scene statistics when enabled.
- In a 35-second paired portable run with four independent 4K60 P8.4 decoders on RTX 4060 Ti, the prior build measured 58.45 fps per tile and this build measured 60.00 fps. Each allocated 26 decoder slices per source and 24 preview targets during those runs, with zero fallback presents. A 25-second run with batched diagnostics measured 59.97 fps, with 5,706 frame decisions and zero CPU transfers, fallbacks or dropped log records. Other runs without diagnostics measured 55.67 and 57.13 fps, so sustained 59+ fps across repeated runs remains unverified.

## Fullscreen screenshot — 2026-12-08

- F12 captures the screen containing the fullscreen player and saves the desktop image as an SDR PNG in `Pictures/VideoCompareStudio`. PNG encoding and saving run in the background. On the 3840×2160 display, all 720 sampled RGB pixels matched an independent desktop capture of the paused Dolby Vision clip in SDR preview. Release CTest passed 18/18.
- Matched screenshots for the DJI Dolby Vision P8.4 clip against decoded display-order frames using image gradients. PotPlayer's PNG and the centered video region of the iPhone HEIC both matched source frame 1156 (one-based). The player PNGs matched source frames 1154 and 1200. FFmpeg identified separate base and gain map images in the iPhone HEIC.

## DJI Dolby Vision SDR reference preview — 2026-12-09

- The opt-in Color preset uses native D3D11/libplacebo to map the Dolby Vision P8.4 HLG base layer to SDR using BT.2446 Method A. It applies the gamma and saturation adjustments from the mpv comparison and replaces the previous per-channel output curve.
- On DJI frame 1156 (one-based), 640×360 GPU readback MAE against the aligned PotPlayer SDR PNG was 7.35 in 8-bit RGB codes over the inner 616×336 pixels, versus 40.49 with default BT.2390/RPU. MAE against the mpv preset was 7.19 on frame 1156 and 5.32 on frame 1891. Release CTest passed 18/18, including the GPU check that removing RPU leaves the reference result unchanged.

## Live HDR settings changes — 2026-12-08

- Auto, BT.2446 A, Hable and Mobius now use the native D3D11 mapper when the source qualifies. Editing the peak preference no longer seeks the decoders. A request for HDR10 or scRGB on an SDR display retains the shared SDR swap chain when the workload qualifies.
- Repeatedly switched eight Output mode and Tone mapping combinations while playing four copies of the DJI Dolby Vision sample on the SDR monitor. Each tile submitted 59.69 distinct frames/s across the run. The longest interval was 87.6 ms and all measured previews stayed on the native GPU path. Release CTest passed 18/18, including repeated native operator changes.

## Four-source playback acceptance — 2026-12-05

- Fixed partial black grids after switching from SDR to Dolby Vision. The shared D3D11 context retained libplacebo's tile-sized scissor rectangle. Grid, comparison, HUD, and per-tile texture draws now bind their own rasterizer state. The regression test injects the old state and checks all four tiles. A local check also switched four D3D11VA decoders from the DJI SDR source to the DJI Dolby Vision P8.4 source in the same grid and verified the rendered pixels in all four tiles near 3.3 seconds.
- The default portable Release build passed the 59 fps gate on RTX 4060 Ti in two 60-second runs using four independent decoders per run and DJI originals from G:. Main 10 SDR measured 59.94 distinct source frames/s per tile, with a 25.0 ms longest submission gap. Dolby Vision P8.4 to SDR measured 60.00 fps per tile, with a 28.3 ms longest submission gap. Neither run had any software-preview presents.
- HUD rasterization runs off the playback thread. The unified grid reuses decoder and libplacebo texture views, and eligible SDR P010 frames are sampled directly. The acceptance benchmark writes its buffered submission records after playback. Release CTest passed 18/18. [Playback stage timing](docs/performance_4k60.md#view-reuse-and-buffered-benchmarking)
- Four different DJI 4K SDR/Dolby Vision sources at 59.94 and 60 fps also passed a 60-second run at 59.95 fps in each tile. The grid grouped nearby decoded timestamps into one submission, with at most 8.33 ms between source timestamps in the measured frames.

## Four-source playback stage timing — 2026-12-04

- Maximized playback with four independent DJI decoders on RTX 4060 Ti measured 57.19–57.23 distinct frames/s per tile for Main 10 SDR and 52.92–52.95 for Dolby Vision P8.4 to SDR. Both missed the 59 fps target. Release CTest passed 18/18.
- The renderer submits the grid before asking workers to refill, bypasses Qt repaints for video frames, and reuses HUD textures. With stage tracing, SDR compositor retry events of at least 3 ms fell from 928 to 52 in 35 seconds. Long UI timing gaps are still present. [Playback stage timing](docs/performance_4k60.md#playback-stage-timing)
- Grid view defaults to Fill when multiple sources are visible, so adjacent pictures meet at the cell edges. An explicit Fill choice stays in effect for the session. The D3D11 compositor readback test verifies both center seams and the final row and column at odd physical dimensions.

## Four-source HDR GPU preview — 2026-12-03

- The opt-in unified grid uses pooled native D3D11 libplacebo output textures and one nonblocking SDR swap-chain present. Eligible HDR video pixels stay on the shared GPU from decode through composition.
- On RTX 4060 Ti, four independent decoders of the DJI 4K60 Dolby Vision P8.4 clip measured 56.89 distinct presented source frames/s per tile with a 21 ms P95 gap in a 45-second run. It missed the 59 fps threshold. Release CTest passed 17/17, including native Dolby Vision RPU and ROI tests. See [the benchmark](docs/performance_4k60.md#four-source-hdr-preview).
- The existing per-tile HDR10/scRGB output still uses the FFmpeg filter route. Unified HDR output, shared output color management, and format-specific tone-map improvements remain open.
- Single-file drops on the unified grid now target the tile under the cursor. Repeated drops are queued by slot until the current probe result is applied. The grid regression test covers four drops of the same path and verifies the same GPU image in all four cells.

## Packaged high-throughput HDR preview — 2026-12-04

- `Launch-Native-HDR.cmd` enables the single-swap-chain renderer in the native package. It keeps the existing source transport controls, a two-line frame-rate and geometry overlay, and the Info and Fill controls.
- Maximized four-source playback with Windows-only PATH measured 57.89 frames/s per tile on the G: Dolby Vision sample and 55.79 on the F: copy in separate runs. Steady 60 fps remains open. See [the benchmark](docs/performance_4k60.md#four-source-hdr-preview).
- Fullscreen clears the main layout margins and the per-tile frame border. The border test checks that the video tile can use its full content rectangle in fullscreen and restores the inset on return to windowed mode. Verified in the packaged per-tile player by opening the 3840×2160 Pocket 4 Pro SDR source and pressing F11. The HUD reported a 3840×2160 content area at 100%, and the image reached all four edges.
- Fullscreen now overlays per-source previous/next, play/pause and current frame number without shrinking the playback grid. Verified in packaged per-tile and unified modes. The four-source check exercised upper/lower placement, keyboard stepping, independent playback and auto-hide. The frame-step button test covers immediate press, hold-to-repeat and release. Release CTest passed 18/18.
- The unified SDR GPU renderer converts to viewport-sized textures and skips conversion when the displayed frame and preview size are unchanged. Four copies of the DJI 120 Mb/s Main 10 SDR sample measured 54.82 distinct frames/s in each tile, with no lower-row imbalance. See the [four-source SDR measurements](docs/performance_4k60.md#four-source-dji-4k-sdr-playback).
- The executable now selects the shared renderer automatically for four or more UHD sources at 50 fps or above during SDR preview. Switching renderers releases the old swap chains and cached presentation resources. The four-decoder DJI test saved 190–192 MiB of dedicated VRAM by reducing application-reserved D3D11VA surfaces. An ICAT playback and memory comparison is recorded [with the test data](docs/performance_4k60.md#automatic-renderer-and-memory-comparison).

## P0 independent review — 2026-12-02

- Windows Release build and default CTest: 15/15. Release assertions are explicitly enabled; GPU capability skips are reported as skipped by CTest.
- Real-time SDR analysis conversion now writes little-endian RGBA64. A lossless RGB10 fixture with a one-code red delta produced live Difference RGB (12,0,0), encoded MP4 RGB (9,0,0), and identical-input black. The three-code output allowance covers the 8-bit YUV encoding round trip, not input loss.
- HDR10 and scRGB back-buffer tests cover channel order, RGB/gray patches, HDR ROI, SDR encoding, SDR comparison transitions and stale PQ rejection. Windowed per-tile and unified GPU readback tests passed at effective Qt DPR 1, 1.25, 1.5 and 2. This is a same-display test, not an OS multi-monitor DPI transition or calibrated HDR output validation.
- HDR comparison currently requests genuine SDR decoder operands and presents to an SDR swap chain. It is not HDR-native analytic Difference.

## 1. Executive status

This repository builds and runs on the target Windows machine as of 2026-11-29. The 0.3.1 Phase 3 source tree was configured, compiled, tested (7/7 CTest) and exercised with two real H.264 clips: both tiles decoded through D3D11VA and played in sync under the master clock. On 2026-11-29 the HDR preview path was extended with a real libplacebo SDR BT.709 tone map and verified against the DJI Dolby Vision Profile 8 (HLG base) sample.

It is still **not a release-verified application**: 8-source load, VFR/mixed-FPS matrices, Canon HEVC 10-bit 4:2:2, HDR displays, portable packaging and the full A/B checklist remain unverified.

**Next focus: verify on an HDR display (visual grading), provide HDR10+/CUVA and DV P5/P8.1/P8.4/P7 samples, and unblock the libplacebo D3D11 build.** See the dated verification summary at the end of this file.

### Build environment used for this verification

| Item | Value |
|---|---|
| OS | Windows 11 专业版 (10.0.26300) |
| GPU | NVIDIA GeForce RTX 4060 Ti, driver 32.0.16.1088 |
| Visual Studio | Community 2022 17.14.45, MSVC toolset 14.44.35207 |
| Windows SDK | 10.0.26100.0 |
| CMake | 4.5.1 |
| Qt | 6.8.3 msvc2022_64 |
| FFmpeg | 9.1 shared full build (libavcodec 63, libavformat 63, libavutil 61, libavfilter 12 with `libplacebo`) |
| Generator | Ninja 1.12.1 + MSVC x64 (Release) |

The Visual Studio instance was in an incomplete state after an interrupted installer operation; the MSVC toolset and SDK were restored with the Visual Studio Installer. `scripts/build_ninja.cmd` is the reproducible local build entry point for this machine (Ninja is used because the VS "CMake tools" component is not installed).

## 2. Feature status

Status vocabulary:
- **Source implemented / unverified**: code is present; Windows runtime behavior still needs validation.
- **Partial**: a UI or an initial implementation exists, but the end-to-end behavior is incomplete.
- **Not implemented**: no production implementation is present yet.

| Area | Current status | Evidence / limitation |
|---|---|---|
| Qt6 desktop shell | Verified (2-source smoke test) | Launches at 1680×960 logical; panels, timeline and status bar render |
| Adaptive 1–8 source layout | Verified | Compare selector expands the grid (1×1, 1×2, 1×3, 2×2, 2×3, 2×4); 2- and 8-source runs verified |
| Drag & drop into a specific tile | Verified | Synthetic `QDropEvent` test (`video_tile_drop`) plus slot-targeted loading; empty tiles show a drop hint |
| Independent zoom/pan control | Verified | `Link zoom/pan` in the media panel (synced with the Inspector View tab); tile A zoomed to 1.15× while tile B stayed 1.00× |
| Application icon | Added | `resources/app_icon.ico` embedded in the exe; PNG window icon via a Qt resource |
| Per-tile resolution/zoom readout | Verified | Drawn inside the D3D11 swap chain via GDI bitmap + existing shader (no Qt text, no HWND); shows source → display area, % of source, zoom ×, visible region. 12/12 launches |
| Standard transport controls | Verified | System play/pause/step icons, compact bottom bar, styled sliders/scrollbars |
| Collapsible panels + fullscreen | Verified | Top toolbar toggles Media/Inspector/Timeline; F11/Esc enters/exits video-only fullscreen |
| Per-source drag seek | Not implemented | Alignment currently uses per-source start frames in the Sync tab |
| FFmpeg media probing | Verified (H.264 MP4) | `src/media/media_probe.*`, metadata shown in tiles |
| Independent decoder sessions | Verified (2 sessions) | Both sessions decoded concurrently through D3D11VA |
| Master clock and source PTS offsets | Partial | Playback, pause, step and seek verified with 30 fps + 25 fps and 30 fps + VFR sources; explicit start-PTS offsets and B-frame matrices still pending |
| Per-source start frame selection | Source implemented / unverified | Decode-order scan from source origin; slow for large frame numbers |
| Global seek / frame stepping | Source implemented / unverified | Must validate mixed FPS, VFR, B-frame behavior |
| Linked / independent zoom and pan | Source implemented / unverified | `ViewTransform`, `VideoGrid`, `D3D11VideoWidget` |
| Shift-held A/B Flicker | Verified (playing/paused/stepping/Alt+Tab/ROI) | `validate_ui_smoke.ps1`, `validate_ab_edge_cases.ps1` and `validate_view_transform.ps1` cover live candidate frames, deactivation reset and exact ROI restore |
| Split / Wipe / Overlay / Blink | Partial | Selected-pair CPU preview composition |
| Difference Map | Partial | 8-bit BGRA preview-space difference only; not a source-domain metric |
| D3D11VA presentation | Verified (4 concurrent sources) | H.264 8-bit ×2 and HEVC Main10 4:2:0 decoded on GPU; HEVC 4:2:2 10-bit fell back to software |
| Per-tile decode-path indicator | Verified | Tiles report `GPU decode · D3D11VA` / `CPU decode · software` / `Proxy preview` |
| Software decode fallback | Partial | Initial fallback exists; codec/profile/pixel-format matrix needs validation |
| 4:2:2 10-bit PQ playback | Partial | Synthetic HEVC Rext 4:2:2 10-bit verified on the software path; real Canon R6 PQ sample still pending |
| Proxy generation | Partial | `scripts/generate_proxy.ps1` is a manual helper, not a complete adaptive proxy manager |
| HDR inspector | Partial | UI and static signal summary exist; the output/target/tone-map controls are preferences only and do not transform pixels |
| HDR10 / HLG color management | Partial (SDR tone map verified) | PQ/HLG sources (including a DV P8 HLG base layer) are tone-mapped to SDR BT.709 with FFmpeg **libplacebo** (`tonemapping=bt.2390`). HDR/scRGB output and reference-grade HDR display validation are still absent. See `docs/hdr_pipeline.md` |
| HDR10+ dynamic metadata | Not implemented end-to-end | Per-frame metadata retention and rendering must be implemented and tested |
| Dolby Vision profile-aware rendering | Verified (Profile 8 HLG, RPU applied) | DOVI Profile 8 (HLG base, RPU present) is tone-mapped to SDR BT.709 with `apply_dolbyvision=1`; the decoder-attached RPU side data is confirmed present and consumed. P5/P8.1/P8.4/P7, HDR10+ and CUVA are not yet validated. See `docs/dolby_vision_playback.md` |
| HDR Vivid / CUVA 005.1 | Not implemented end-to-end | Requires actual metadata parsing and validated processing path |
| Full-resolution software ROI | Implemented | Software playback and CPU comparison keep the decoded dimensions. `test_native_roi` checks source size and seek stability. |
| Central D3D11 compositor | Not implemented | Current renderer uses per-tile swap chains |
| Comparison video export | Not implemented | No production export engine yet |
| Session save/load | Not implemented | No project/session serialization yet |
| Audio sync/mix | Not implemented | Current scope is video comparison |
| Windows portable package | Partial | Packaging script exists; clean-machine validation required |

## 3. Current architecture snapshot

- `src/app`: application orchestration and UI-to-engine coordination.
- `src/ui`: media panel with 1–8 source selector, adaptive grid, timeline and inspector.
- `src/media`: FFmpeg probing, decode planning, frame ownership and decoder worker.
- `src/sync`: master clock and PTS mapping.
- `src/render`: D3D11 device and per-tile video presentation.
- `src/compare`: ROI mapping and preview comparison composition.
- `src/export`: not yet present; planned.
- `src/project`: not yet present; planned.

## 4. Current A/B Flicker behavior

1. Select Reference A and Candidate B in the Compare inspector.
2. With A/B Flicker enabled, hold Shift to show B's latest decoded frame in A's tile.
3. Release Shift to restore A.
4. B's own tile remains visible.
5. The implementation reuses `DecodedFramePtr` objects and does not intentionally seek, pause or re-decode when toggling.
6. With independent view transforms, A temporarily adopts B's ROI transform and restores A's saved transform when Shift is released.
7. Application deactivation resets the temporary state to avoid a stuck swap.

This is source-level behavior only until the Windows manual validation cases in `docs/phase3_validation_prompt.md` pass.

## 5. Verification status

| Verification | Status |
|---|---|
| ZIP archive integrity | Passed when handoff archive was assembled |
| Standalone `ViewTransform` test in authoring environment | Passed previously |
| Full CMake configure on Windows | **Passed** 2026-11-28 (Ninja, MSVC 19.44.35230, SDK 10.0.26100) |
| MSVC Release build | **Passed** 2026-11-28, 0 warnings of C4xxx/C5xxx level |
| CTest on Windows | **Passed** 2026-11-29, 7/7 tests |
| Two-source real-video playback | **Passed** 2026-11-28: clipA 1280×720@30 H.264, clipB 1920×1080@25 H.264; D3D11VA on both; timeline advanced 3.520 s → 5.689 s in 2 s |
| Four-source mixed-codec hardware decode | **Passed** 2026-11-28: H.264 8-bit ×2 + HEVC Main10 4:2:0 → `GPU decode · D3D11VA`; HEVC Rext 4:2:2 10-bit → `CPU decode · software` |
| Automated UI smoke test | **Passed** 2026-11-28: `scripts/validate_ui_smoke.ps1`, 11/11 checks (play, pause, frame step ±, timeline drag seek, Shift A/B, clean close) |
| A/B edge cases | **Passed** 2026-11-28: `scripts/validate_ab_edge_cases.ps1`, 11/11 (Shift while playing, live candidate updates, Alt+Tab reset without key release, Shift while stepping) |
| Independent view / ROI restore | **Passed** 2026-11-28: `scripts/validate_view_transform.ps1`, 7/7 (unlinked zoom, Candidate view on Shift, exact Reference ROI restore) |
| VFR / mixed frame rate | **Passed** 2026-11-28: `scripts/validate_vfr_sync.ps1`, 7/7 (VFR flag, shorter-source duration, PTS seek, mixed playback, frame step) |
| Eight-source short-run stability | **Passed** 2026-11-28: `scripts/validate_eight_sources.ps1`, 7/7 (8 sources, GPU=6/CPU=2, 649 MB working set, pause, clean close) |
| Eight × 4K60 (H.264 and HEVC Main10) | **Passed** 2026-11-28: `scripts/stress_eight_4k60.ps1`, 7/7 each; 8/8 D3D11VA, 10 s clock delta ≤ 205 ms, decoder 79–94 %, VRAM peak 4.9 GB / 7.6 GB of 8 GB. See `docs/performance_4k60.md` |
| Adaptive source layout and drag & drop | **Passed** 2026-11-28: count 2→4→8 re-layout, 2→1→2 restores the hidden source, `--slot` targeted loading, CTest `video_tile_drop` (synthetic drop event) |
| Independent zoom/pan and link toggle | **Passed** 2026-11-29: unchecking `Link zoom/pan` zooms tile A only (1.15×) while B stays 1.00×; media-panel and Inspector checkboxes stay in sync |
| UI polish: transport, panels, fullscreen | **Passed** 2026-11-29: system-icon transport buttons, Media/Inspector/Timeline collapse, F11 fullscreen and Esc restore; CTest 7/7 and all five UI suites still pass |
| Dolby Vision Profile 8 playback | **Verified: HLG base + RPU → SDR BT.709** 2026-11-29: DJI 4K60 Profile 8 file uses software decode + libplacebo BT.2390 with `apply_dolbyvision=1`; frame side data (`Dolby Vision RPU Data`/`Metadata`) confirmed present via ffprobe, and RPU on/off changes the output, so the app now consumes it. |
| HDR preview automated validation | **Passed** 2026-11-29: `scripts/validate_hdr_tonemap.ps1`, 12/12 checks × 3 runs (HDR→SDR marker, playback, pause, seek, forward/backward step, memory, clean close) |
| HDR startup stability | **Passed** 2026-11-29: 68 HDR-sample launches after a clean rebuild (quick launch stress + automated validation runs), no crash |
| Canon R6 HEVC 10-bit 4:2:2 PQ sample | Not run |
| HDR display validation on HDR and SDR monitors | Not run |
| Portable folder on clean Windows machine | Not run |

### Build / test evidence (2026-11-28)

- Configure: `scripts\build_ninja.cmd` → `The CXX compiler identification is MSVC 19.44.35230.0`, `Build files have been written to: .../build` (exit 0).
- Build: `scripts\build_ninja.cmd build` → `VideoCompareStudio.exe` linked, 0 warnings (exit 0).
- Test: `ctest --test-dir build -C Release --output-on-failure` → 100% tests passed, 6/6, 0.21 s (exit 0).
- Runtime: launched `VideoCompareStudio.exe <clipA> <clipB> --play`; status bar reported `A: D3D11VA decode active · shared D3D11 device | B: D3D11VA decode active · shared D3D11 device`; screenshots `build/play_t1.png` / `build/play_t2.png` show decoded frames and advancing timeline.
- Four-source run (2026-11-28): `build/shot_gpu4.png` shows A/B `GPU decode · D3D11VA`, C (HEVC Main10 4:2:0) `GPU decode · D3D11VA`, D (HEVC Rext 4:2:2 10-bit) `CPU decode · software`, timeline at 6.000/6.000 s.
- Diagnostics: `scripts/gpu_diagnostics.ps1` and `scripts/test_d3d11va.ps1` copied from the 0.3.2 GPU handoff; see `docs/gpu_hardware_decode_4060ti.md`.
- Automated UI smoke (2026-11-28): `powershell -ExecutionPolicy Bypass -File scripts/validate_ui_smoke.ps1` → 11/11 PASS. It found and fixed FIX-007: the 8 ms timer reset the timeline slider while the user was dragging, so paused seeks did nothing.
- Full validation set (2026-11-28): `validate_ab_edge_cases.ps1` 11/11, `validate_view_transform.ps1` 7/7, `validate_vfr_sync.ps1` 7/7, `validate_eight_sources.ps1` 7/7. Total 43 automated UI checks pass against two-to-eight real decoded sources.

Two build-blocking FFmpeg 9.1 API differences were fixed:
- FFmpeg 9 headers no longer wrap declarations in `extern "C"`; `src/sync/pts_mapper.cpp` now includes them inside an `extern "C"` block.
- `av_guess_frame_rate()` takes a non-const `AVStream*` in FFmpeg 9 (`src/media/media_probe.cpp`).

Additional compile fixes: `slots` is a Qt keyword (renamed local in `main_window.cpp`), `qBound<LONG>` overload ambiguity in `d3d11_video_widget.cpp`, and `std::mutex` const-correctness in `decoder_session.h`.

### HDR tone-map evidence (2026-11-29)

- Dependency: CMake now finds and links `avfilter`; the POST_BUILD step copies `avfilter-12.dll` beside the executable. The FFmpeg build exposes `libplacebo` (`ffmpeg -filters` → `libplacebo N->V`).
- Implementation: `src/media/hdr_tonemapper.*` builds `buffer → libplacebo → buffersink` with
  `tonemapping=bt.2390:colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv:apply_dolbyvision=false:format=bgra`.
  `apply_dolbyvision=1` consumes the decoder-attached RPU; a plain HLG/PQ source (no DOVI side data) is unchanged.
- Decode policy: HDR sources plan software decode (`DecodePlan::hdrToneMapRequiresSoftware`); the tile shows `CPU decode · software · HDR→SDR` and the full status reads `HDR→SDR BT.709 tone map (libplacebo) · DV RPU applied` when the decoder provides DOVI metadata.
- Tone-mapped 1280×720 preview (captured through a temporary hook, removed afterwards): mean RGB `[136.70, 145.19, 133.09]` vs the libplacebo CLI reference `[136.71, 145.17, 133.08]`, MAE 2.08, PSNR 36.13 dB.
- Final-build window screenshot at t=0 (`build/hdr_final_t0.png`, copied to `docs/images/dv_app_sdr.png`): preview mean `[136.70, 145.11, 133.06]` vs CLI reference `[136.73, 145.11, 133.01]`. The previous non-tone-mapped software path measured mean `[72.8, 75.9, 79.6]`, MAE 122.9 versus the same reference.
- `scripts/validate_hdr_tonemap.ps1`: 36/36 checks over 3 runs (marker, playback, pause, seek, forward/backward step, memory bound, clean close); 68 HDR-sample launches after a clean rebuild (quick stress and validation runs) without a crash.
- `ffmpeg` throughput reference on the RTX 4060 Ti for the 4K60 HLG sample: decode only 95 fps, +720p scale 83 fps, +libplacebo 4K BT.2390 + BGRA 45 fps (0.755× real time). HDR preview therefore falls behind real time; this is a preview-only limitation.

## 6. Immediate next action

P0.1–P0.5 are verified. Next:
1. P1.1/P1.2 remainder — explicit start-PTS offsets, B-frame-heavy sources, 8×1080p uniform load, repeated seek/step cycles and the 30-minute soak with GPU/VRAM counters.
2. P3.1/P3.2 — AV1 10-bit and real Canon R6 HEVC 10-bit 4:2:2 PQ samples.
3. HDR follow-up (P4) — preview-resolution libplacebo output and/or a faster HDR decode path so 4K60 HLG preview is not limited to ~25 fps; DV RPU + HDR10+ metadata; libplacebo D3D11 (zero-copy) integration; HDR display output.
4. P2 — full-resolution ROI and a defined comparison domain before any Difference/PSNR work.

Use `build/testmedia/clipA…clipE` (30 s H.264, HEVC 10-bit and VFR clips) and the five `scripts/validate_*.ps1` harnesses for repeatable checks.

## 7. Update discipline

At the end of every meaningful task, update:
- this file: current implementation and verification status;
- `TASKS.md`: task state and next task;
- `BUGS.md`: confirmed bugs, limitations and regressions;
- `DECISIONS.md`: only when a technical decision changes;
- the relevant design document and tests.

### Authoring-environment unit-test evidence

The following dependency-light tests were compiled with `g++ -std=c++20` and executed successfully while assembling this handoff package:
- `tests/test_master_clock.cpp` + `src/sync/master_clock.cpp`;
- `tests/test_roi_mapper.cpp` + `src/compare/roi_mapper.cpp`;
- `tests/test_view_transform.cpp`.

These are not substitutes for the full Windows CMake/CTest suite. Qt/FFmpeg-dependent tests and the application itself were not built in this environment.

## Verification summary - 2026-11-29 (current tree)

Executed on the target machine with the Release/Ninja build:

| Suite | Result |
|---|---|
| CTest (unit + GPU) | 15/15 |
| validate_ui_smoke.ps1 | 11/11 |
| validate_ab_edge_cases.ps1 | 11/11 |
| validate_vfr_sync.ps1 | 7/7 |
| validate_eight_sources.ps1 | 7/7 |
| validate_hdr_tonemap.ps1 | 36/36 |
| validate_source_transport.ps1 | all checks pass |
| validate_export.ps1 | 30/30 |
| validate_view_transform.ps1 | 7/7 |
| validate_hdr10_frame.ps1 | 5/5, MAE 0.33 / max 1 code value vs ffmpeg CLI |

Implemented and verified programmatically: HDR uses D3D11VA decode followed by a per-frame download into the libplacebo graph; HDR10 PQ and scRGB presentation,
16-bit linear-light Difference for SDR analysis previews, GPU composition for
all comparison modes, exact frame seek index, full-resolution ROI, per-source
transport, offline MP4 export, DOVI configuration parsing (Profile 8 RPU
application only), and an opt-in unified single-swapchain compositor with
D3D11VA hardware-frame conversion (see docs/unified_surface.md and
docs/performance.md).

Still unverified or blocked:

- Visual HDR grading on a real HDR display (this machine reports SDR, 270 nits).
- HDR10+ and CUVA metadata application: no samples; only presence is detected.
- Dolby Vision profiles other than P8 (P5/P8.1/P8.4/P7): no samples.
- libplacebo D3D11 zero-copy interop: SPIRV-Cross/shaderc cannot be fetched
  (GitHub unreachable from this environment).
- Unified surface as the default: UI Automation addresses per-tile widgets;
  see docs/unified_surface.md for the attempted accessibility approaches.
