# Known Bugs, Limitations and Risks

> This file intentionally distinguishes confirmed defects from known incomplete features and unverified risks. Do not promote a suspected issue to a confirmed bug without reproduction steps and logs.

## Fixed: 8K HDR 30 fps presentation pacing (2026-12-22)

After fixing the Display P3/BT.709 HDR tag gate, the 7680×4320 HEVC Main10 HDR sample decoded at ~30 hw frames/s but the default per-tile path presented only ~25.3 fps (463/18.3 s) because 73 of 536 Present calls returned `DXGI_ERROR_WAS_STILL_DRAWING` with `DXGI_PRESENT_DO_NOT_WAIT` and the frame was dropped. Increasing per-tile `BufferCount` 2→5 raised this from 12.5 to 25.3 fps. Three remaining causes were fixed: (1) MainWindow woke the decoder as soon as a frame was taken, so the next tone map was queued on the shared immediate context ahead of the tile's Present; it now calls `D3D11VideoWidget::presentImmediately()` (synchronous repaint + Present) first and only then `notifyFrameConsumed()`. (2) Sources below 45 fps retry a busy Present after 2 ms (60 Hz content must not retry: measured 30→24 fps). (3) An 8K source downscaled to a smaller target uses libplacebo's built-in bilinear sampler instead of Hermite+AA (hdrGpu p50 15.7→6.29 ms); `VCS_8K_SCALER=hermite` restores the quality filter, 4K/DV paths keep Hermite. Final 30 s default per-tile run: presented=838, taken=839, hwFrames=839, busy=14 (all recovered by retry); every complete 2 s window had 59–61 frames, 779/26.016 s = **29.94 fps**; ptsGap p50 32.5 ms / p95 41.9 ms; hdrGpu p50 6.29 ms. Before: 25.3 fps. Logs: `out/verify-1219/profile-8k-28-final30/`, `profile-4k60-11-final/` (single 4K60 DV per-tile 35.8 fps). CTest 37/37 on build 1821170BD0E0D9CC6B4C3D3934569304E3B8157C38EC104C763E9AEAAF66BACB.

Update 2026-12-22: the 4K display is active again. The required four-source 4K60 DV gate passed at 59.93–60.01 distinct frames/s, P95 gap 20.0–21.5 ms, longest 24.0–28.7 ms, fallback 0 (`out/verify-1219/dv-gate-4k-restored/`); CTest 37/37. The 8K30 per-tile test at the 4K-desktop target 3044×1712 also held 59–61 frames per complete 2 s with busy=0 and hdrGpu p50 5.24 ms (`profile-8k-29-4kdisplay/`).

## Fixed: hardware/software zoomed comparison showed different ROIs (2026-12-22)

Same clip in two slots, slot 1 forced D3D11VA, slot 2 forced software (`VCS_FORCE_DECODE=1=hardware,2=software`, a test-only override). At 2.01× linked zoom the hardware tile showed a second, ~4× crop while the software tile showed the correct 1909×1074 ROI: mean absolute difference 41.43/255, 83% of pixels >8. At 1× the difference was 3.88/255. The decoder had already rendered the visible ROI into `nativeSdrPreview` for zoom (`nativeSdrPreviewCropped=true`), but per-tile `D3D11VideoWidget::renderNativeSdrPreview()` applied `viewTransform_` to that already-cropped texture. `UnifiedGridView` already checked `alreadyCropped`; the per-tile path did not. It now passes `!alreadyCropped` to `videoGeometry()`, and `sourcePixelAt()` maps the pre-cropped texture back through `normalizedCrop()`. After the fix, both tiles show the same ROI at 2.01×; pixel diff 1.90/255; the pixel probe at the same screen position reports the same source pixel (1782,1137) and identical YUV/RGB in both tiles; Shift A/B held gives diff 0.000 and releasing restores 1.897. Logs/screenshots: `out/verify-1219/hard-soft-1/` (before), `hard-soft-3/` (after). CTest 37/37.

The remaining non-zero difference is the known scaler gap below, not a decode/value mismatch. Fully automated replay: `scripts/validate_hard_soft_zoom.ps1` (UI Automation + programmatic mouse wheel + Shift + LockBits pixel stats) passes 8/8 checks; `VCS_TRACE_VIEW=1` logs `VCS_VIEW A 2.011357` and `VCS_VIEW B 2.011357`, and the two tile screenshots differ by 1.885/255 at 2.01× (0.000 while Shift is held). Output: `out/verify-1219/hard-soft-auto-run.txt`, `out/verify-1219/hard-soft-auto/`.

The `VCS-SDR-YUV-Grid-013619f6.patch` SDR software YUV grid does not cover Canon 10-bit 4:2:2 (`yuv422p10le`) or HDR: its `describeGridYuv` accepts only 8-bit YUV420P/YUV444P SDR and rejects PQ/HLG. Applying it produced swYuvUploads=0 for Canon; no fps change (4-way ~10–11 fps). The patch was reverted after evaluation.

## Known gap: software and comparison previews do not use the shared scaler (2026-12-21)

D3D11VA SDR and HDR native previews now share the same libplacebo Lanczos-upscale/Hermite-downscale path and display-sized target. The software-decode preview path still uses swscale (`SWS_BICUBIC`) to full-size BGRA and then the tile's linear sampler; the comparison preview path has its own image pipeline; they do not therefore match the native scaler. Measured on the 4K test clip: at 1.00× hardware-vs-software mean absolute pixel difference 3.88/255 (15.3% of pixels >8), after zoom 2.01× 1.90/255 (5.3% >8), concentrated on fine edges. Pixel probe YUV/RGB values are identical. In the user's 6.92× fullscreen screenshot (`VideoCompare-20261222-074309-072-2e9032f2.png`) the hardware tile is visibly sharper: luma Laplacian magnitude mean 1.850 vs 0.912 and gradient 0.773 vs 0.514 (same 1920×1080 ROI) because the zoomed hardware preview is rendered with libplacebo Lanczos upscaling while software uses the GPU linear sampler. The comparison preview path has its own image pipeline; the D3D11 VideoProcessor fallback also uses driver filtering. Unify those paths (feed software frames through the same libplacebo scaler) before claiming pixel-exact SDR/HDR consistency for every decode mode.

## Fixed: zoomed Vivid preview collapsed to 3–7 fps (2026-12-20)

On the Intel N150, zooming four 4K30 HDR Vivid tiles to 2.49× made the native preview target the full 3840×2160 source raster; the HUD dropped to 2.7–5.7 fps (logs in `out/n150/lab-1219-remote/zoom5`). Zoomed Vivid tiles now render the visible normalized source ROI directly into the 960×540 display target through libplacebo `pl_frame.crop`; the compositor shows that already-cropped texture with an identity view. The same 12-second steady window after zoom measures 30.09 mapped and 30.01 distinct presented PTS/s per tile, matching the 29.80 fps before zoom. `native_vivid_viewport` verifies the crop and its clearing; the explicit Full-resolution ROI option still requests source-sized targets. See [the validation notes](docs/playback_validation_zh.md).

## Independent review P0

- Fixed: incorrect endianness in real-time SDR RGBA64 analysis; packed PQ is also no longer exposed as an SDR QImage.
- Fixed and verified by D3D11 readback: HDR10 channel order, scRGB gamut conversion, PQ ROI, incompatible SDR content on HDR swap chains, and physical client sizing.
- Still unverified: actual HDR monitor colorimetry and Windows mixed-DPI cross-monitor transitions. The DPI checks use effective Qt DPR simulation; they do not substitute for physical-monitor acceptance.

## Confirmed: multi-stream HDR throughput (2026-12-03)

The opt-in unified SDR grid with pooled native preview textures reached 56.89 distinct source frames/s per tile on the same P8.4 sample in a 45-second run. It missed the 59 fps threshold. See [the benchmark](docs/performance_4k60.md#four-source-hdr-preview). The measurements below are from the earlier per-tile configuration.

Measured on RTX 4060 Ti with the P8.4 4K60 clip, native D3D11 preview:

| Tiles | Presents/s per tile | Max shared-context wait |
|---|---|---|
| 1 | 58.5 | 19 ms |
| 4 | 29–34 | 65–103 ms |

Non-native (default MSVC build without libplacebo-on-D3D11) reaches only ~15 fps for one 4K HDR stream; the native path is now enabled by default in builds that link it (`VCS_NATIVE_PLACEBO_D3D11=0` forces the old path).

Eliminated as the cause: tone-map pixel cost (display-sized output changed nothing), UI-thread paint time (only 3 ticks over 8 ms in 12 s), and swap-chain blocking (`DXGI_PRESENT_DO_NOT_WAIT` changed nothing). The remaining limit is 4 decoders serialising on the one shared immediate context; each waits ~16–20 ms on average. Next step is the single-swapchain compositor path (or per-decoder devices) rather than more per-tile tuning.

## A. Confirmed incomplete features / limitations

| ID | Severity | Area | Current limitation | Required action |
|---|---|---|---|---|
| LIM-001 | High | HDR | The tone-map selector drives libplacebo; the decoder emits HDR10 PQ 10-bit frames and tiles present them through an R10G10B10A2 HDR10 or FP16 scRGB swap chain, with SDR fallback. `--hdr-output` and the Color tab select the path; the status bar reports the number of tiles with an active HDR swap chain. Visual grading on an HDR display is still unverified. | Validate on an HDR display; wire target peak/gamut controls. |
| LIM-002 | Medium | Difference | Difference uses 16-bit RGBA64 analysis previews in linear light for SDR sources. HDR sources are tone-mapped to 8-bit first and fall back to the 8-bit path; analysis is still computed at preview resolution, not full source raster. | Add a bit-depth-preserving HDR analysis path (or full-resolution 16-bit analysis) and quantify error versus a decode-domain reference. |
| LIM-003 | Performance | ROI | Opt-in native ROI previews are available at source resolution when zoomed. They keep full frames in the bounded decode queue, increasing memory and CPU cost; the normal path stays capped at 1280×720. | Profile several zoomed 4K sources before making the option a default. |
| LIM-004 | Medium | Rendering | Eight separate tile swap chains are used | Profile, then consider a centralized compositor |
| LIM-005 | Medium | Seek | First seek to an unindexed frame scans from the source origin. Repeat seeks use the bounded per-decoder raw-PTS index where target and successor are verified. | Ambiguous timestamps fall back to a display-order scan; index reuse across decoder restarts is not implemented. |
| LIM-006 | Medium | Export | Export supports Split/Wipe/Overlay/Blink/Difference through `CompareEngine` and a native multi-source Grid view (all visible sources, per-tile zoom/pan, fit/fill). Windowed export uses the original raster and the highest source fps; HEVC 10-bit sources use HEVC Main10 10-bit 4:2:0 with NVENC GPU first (P010LE), CPU libx265 fallback, then libx264. It has **no audio track**, does **not produce HDR output** (HDR sources use the SDR BT.709 libplacebo BT.2390 tone map), and the composed QImage is 8-bit RGB even when the encoded stream is 10-bit. The legacy two-source CLI still defaults to a 1280-pixel preview cap unless `--export-max-dimension 0` is passed. | Add audio passthrough/encoding and a true high-bit-depth HDR output path if required; keep `scripts/validate_export.ps1` and `scripts/validate_export_view.ps1` current. |
| LIM-007 | Medium | Project | Session save/load is not implemented | Add session serialization |
| LIM-008 | Medium | Audio | Audio playback, synchronization and mixing are not implemented | Define whether audio is required; implement if needed |
| LIM-009 | High | Decode | 8-way 4K60 HEVC 4:2:2 software real-time playback is not guaranteed | Profile and provide preview proxy workflow |
| LIM-010 | Medium | Proxy | Proxy generation exists as a script, not a complete automatic source manager | Add explicit proxy mapping and preview-only guardrails |
| LIM-011 | High | HDR / Dolby Vision | The stream DOVI configuration record is parsed and reported. Profile 8 (HLG base) applies the decoder RPU through libplacebo and is verified; other profiles are reported as "base layer only" because their RPU path is not validated. HDR10+ and HDR Vivid/CUVA side data are detected and reported as **not applied**. HDR/scRGB output does not exist. | Validate P5/P8.1/P8.4/P7, implement HDR10+/CUVA application, add HDR output and display validation; libplacebo D3D11 zero-copy for throughput |
| LIM-012 | High | UI / tile overlay | ~~A live per-tile resolution/zoom readout cannot use a QLabel or tooltip~~ **Resolved 2026-11-29:** the readout is now rendered inside the D3D11 swap chain (GDI `DrawTextW` bitmap uploaded to a dynamic texture, drawn with the existing shader + alpha blend before Present). No Qt text, no extra HWND. 12/12 clean launches, CTest + all UI suites pass. | Keep the D3D overlay path; avoid QLabel/tooltip/layered-window overlays inside tiles |
| LIM-013 | High | HDR preview performance | HDR preview needs software decode plus a CPU-side libplacebo graph. On the RTX 4060 Ti the FFmpeg reference chain for the 4K60 HLG sample runs at 45 fps (0.755× real time) and the app preview is slower (~0.4×); the working set for one 4K HDR source is ~1.4 GB. Playback therefore falls behind the master clock and 8 simultaneous HDR sources are not practical | Move the 720p output into the GPU filter (`w=1280:h=720`) and/or add the libplacebo D3D11 zero-copy path (TASKS P4.8) |
| LIM-014 | Medium | HDR filters | The FFmpeg `libplacebo` filter requires a working Vulkan device. If graph creation fails, the app reports `HDR tone map unavailable` and shows the old unconverted preview rather than crashing | Add an explicit non-Vulkan SDR fallback tone map or require the dependency in packaging |

## B. Not yet verified on target Windows environment

| ID | Severity | Area | What is unknown | Reproduction / verification |
|---|---|---|---|---|
| UNV-001 | Critical | Build | ~~Full MSVC/Qt/FFmpeg build has not been run for this snapshot~~ | **Resolved 2026-11-28**: configure/build/CTest pass; see `PROJECT_STATUS.md` |
| UNV-002 | High | D3D11VA | Shared device/context and video processor behavior on AMD/Intel GPUs | Two sessions verified on NVIDIA RTX 4060 Ti only |
| UNV-003 | High | 8-way sync | Mixed FPS/VFR/unequal start PTS under load | Run P1.1/P1.2 matrix and log displayed PTS |
| UNV-004 | High | A/B | Shift press/release, focus loss, pair change and ROI restoration | Run A/B checklist in `docs/phase3_validation_prompt.md` |
| UNV-005 | High | R6 media | HEVC 10-bit 4:2:2 PQ playback and fallback path | Test original Canon R6 clips |
| UNV-006 | Critical | HDR | No display-reference validation on HDR/SDR monitors. The SDR BT.709 tone-mapped preview now matches the libplacebo CLI reference numerically, but only on one HLG sample and one SDR desktop | Complete the P4 acceptance matrix (HLG/PQ, HDR10+, P8.1/P8.4, SDR and HDR displays) |
| UNV-007 | Medium | Packaging | Portable folder not tested on clean Windows | Run portable packaging and clean-machine test |

## B2. Fixed during the 2026-11-28 baseline build

| ID | Area | Symptom | Fix |
|---|---|---|---|
| FIX-001 | Rendering | Empty video tiles showed the default white native-window background | `D3D11VideoWidget::paintEvent` now always creates the swap chain and presents a dark clear |
| FIX-002 | UI / high DPI | On a 4K display at 200%, the inspector could push the timeline below the visible area; long labels forced the window wider than the screen | Inspector hosted in a `QScrollArea`; window sized from `QScreen::availableGeometry`; shorter A/B and start-frame captions. The tile labels keep the original single-line layout (see FIX-006). |
| FIX-003 | Build | FFmpeg 9.1 headers are not wrapped in `extern "C"`, causing unresolved mangled symbols | `pts_mapper.cpp` includes FFmpeg headers inside `extern "C"` |
| FIX-004 | Build | `av_guess_frame_rate()` takes `AVStream*` in FFmpeg 9 | `media_probe.cpp` uses a non-const stream pointer |
| FIX-005 | Build | `slots` local variable collided with the Qt keyword; `qBound<LONG>` overload ambiguity; `std::mutex` locked from a const method | Renamed local, explicit `LONG` casts, `mutable` frame mutex |
| FIX-006 | UI / Qt | Calling `QLabel::setStyleSheet` from `VideoTile::setPlaybackStatus` on the 8 ms status path crashed Qt 6.8.3 (0xC0000005 in Qt6Widgets) once a source was loaded | The decode-path label keeps the style set in its constructor and only changes its text; mode colors were dropped |
| FIX-007 | UI / Timeline | Seeking by clicking/dragging the timeline while paused did nothing: the 8 ms UI timer reset the slider value before `sliderReleased`, so the seek used the old position | `TimelineWidget` ignores `setCurrentTime` slider updates while the user holds the handle (`sliderHeld_`); groove page step increased to 5% |
| FIX-008 | HDR / frame step | Backward frame stepping on an HDR source produced no new frame. libplacebo's frame queue silently discards inputs whose PTS goes backwards until the timeline catches up, so after a backward seek only frames at/after the old position were emitted | `HdrToneMapper` now PTS-matches filter outputs to the inputs actually submitted, drops stale completions, and rebuilds the filter graph for a backward seek (`prepareForSeek`). `scripts/validate_hdr_tonemap.ps1` covers forward and backward stepping |
| FIX-009 | Build / verification | Intermittent `0xC0000409` startup crashes during this HDR task were traced to a mixed Release build: an earlier link failed with `LNK1104` because a probe app instance still held `VideoCompareStudio.exe`, leaving inconsistent objects | Close running instances before linking; `cmake --build build --target clean` followed by a full rebuild eliminated the crashes (68 HDR-sample launches after the clean rebuild passed). Always rebuild cleanly after a failed link |

FIX-006 reproduction: take the 0.3.2 `video_tile.cpp` (which re-applies a stylesheet per status branch) and load one H.264 clip. The process exits within a few seconds with APPCRASH in Qt6Widgets. Text-only updates, constant text, and removing the status call all run stably, which isolates the failure to the repeated stylesheet application. The full root cause inside Qt was not determined; the workaround is intentionally minimal.

Environment issue (not a code defect): an interrupted Visual Studio Installer operation removed the MSVC toolset and Windows SDK payloads. The Visual Studio Installer was used to re-add `VC.Tools.x86.x64` and the Windows 11 SDK. `scripts/build_ninja.cmd` documents the working build entry point.

## C. A/B Flicker edge cases to test

1. Shift press while a text field, spin box, combo box or slider has focus. Current code explicitly excludes `QLineEdit` and `QAbstractSpinBox`; other interactive controls need review.
2. Hold Shift while changing Reference/Candidate selectors.
3. Hold Shift while seeking, applying start-frame offsets or stepping.
4. Hold Shift, then Alt+Tab or minimize the app; the reference tile must restore.
5. Remove/reload a source while Shift is held.
6. Candidate reaches EOF while Reference continues.
7. Link/unlink zoom while Shift is held.
8. Candidate frame is late or unavailable for a master-clock tick; avoid presenting a stale candidate frame without status indication.

## D. Bug report template

For every confirmed defect, add:

- ID and date;
- build/commit and dependency versions;
- source files/functions involved;
- exact reproduction steps;
- expected vs actual behavior;
- relevant logs, PTS values, media metadata and GPU/decoder path;
- root cause (if known);
- fix commit and regression test.

Do not delete historical bug entries; mark them fixed with the fixing commit and test reference.


## HDR10+ / CUVA application blocked

The FFmpeg libplacebo filter (9.1) exposes pply_dolbyvision but no HDR10+/CUVA metadata option, so per-frame HDR10+ peaks are parsed and displayed but cannot be applied to the tone map without a custom libplacebo graph. Real HDR10+/CUVA samples are also required for verification.
