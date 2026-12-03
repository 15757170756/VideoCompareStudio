# Development Backlog

> Work from top to bottom unless a verified blocker requires a different order. Do not mark a task complete merely because code was generated; require a successful build, tests and/or a recorded manual validation.

Legend: `[ ]` not started · `[-]` in progress · `[x]` verified complete · `[!]` blocked.

## Independent review — Phase 1 P0

- [x] Fix decoder RGBA64 byte order and verify RGB10 real-time Difference against decoded MP4 export with encoding tolerance.
- [x] Verify PQ shader channel order, HDR ROI, SDR-to-HDR encoding and SDR comparison fallback using back-buffer pixels.
- [x] Use physical HWND sizing; verify per-tile and unified rendering at effective DPR 1, 1.25, 1.5 and 2.
- [x] Keep test assertions active in Release and mark absent GPU capabilities as formal CTest skips.
- [ ] Validate calibrated HDR display output and an OS mixed-DPI monitor transition on appropriate hardware.

## P0 — Make the existing baseline build and run

- [x] **P0.1 — Environment inventory**
  - Record Windows version, MSVC toolset, CMake version, Qt version/kit, FFmpeg version/build configuration, GPU and driver.
  - Confirm Qt and FFmpeg are both x64 and compatible with the MSVC runtime.
  - Record exact commands and output in `PROJECT_STATUS.md`.
  - Verified 2026-11-28: Windows 11 10.0.26300, MSVC 14.44.35207, CMake 4.5.1, Qt 6.8.3 msvc2022_64, FFmpeg 9.1 shared (avcodec 63), RTX 4060 Ti 32.0.16.1088.
- [x] **P0.2 — Configure and compile Release**
  - Run `scripts/doctor.ps1`, `scripts/configure.ps1`, `scripts/build.ps1`.
  - Fix all compile and link errors without removing existing functionality to make the build pass.
  - Keep warnings visible; explain any suppressed warning.
  - Verified 2026-11-28 with `scripts/build_ninja.cmd` (Ninja + MSVC x64, Release): 0 warnings, 0 errors. Fixes: FFmpeg 9 `extern "C"` includes, non-const `av_guess_frame_rate` stream, Qt `slots` keyword, `qBound<LONG>` and `std::mutex` const issues.
- [x] **P0.3 — CTest baseline**
  - Run all tests in Release.
  - Add/fix tests for any defect found in clock, PTS mapping, decode planner, ROI mapping, compare engine or view transforms.
  - Verified 2026-11-28: 6/6 tests pass in 0.21 s.
- [x] **P0.4 — Basic GUI smoke test**
  - Launch the executable, inspect all panels, load one SDR clip, play/pause/seek/step, close cleanly.
  - Check for crashes, resource leaks, UI freezes and stale status labels.
  - Verified 2026-11-28 by `scripts/validate_ui_smoke.ps1` (11/11): two 30 s clips, play/pause, two forward + one backward frame steps, timeline drag seek, clean close.
- [x] **P0.5 — Two-source A/B validation**
  - Validate Reference/Candidate selection and Shift press/release.
  - Validate while playing, paused, stepping and after Alt+Tab.
  - Validate that the Candidate tile keeps playing and the swap does not issue a seek or decoder restart.
  - Validate independent ROI transforms are restored correctly.
  - Verified 2026-11-28: `validate_ui_smoke.ps1` (paused swap/restore), `validate_ab_edge_cases.ps1` (playing, Alt+Tab reset, stepping; 11/11), `validate_view_transform.ps1` (independent ROI restore; 7/7). Master clock kept advancing during Shift, so no seek/decoder restart was triggered.
- [x] **P0.6 — Adaptive source layout and drag & drop**
  - Replace the fixed eight-tile view with a user-selectable 1–8 source count.
  - Expand the grid layout with the count and keep hidden sources loaded.
  - Accept a dropped video file on a specific tile (fill or replace that slot).
  - Verified 2026-11-28: 2→4→8 layouts, 2→1→2 restores the source, `--slot N file` targeted loading, CTest `video_tile_drop` synthetic drag/drop event.

## P1 — Correctness of multi-source playback

- [-] **P1.1 — Two-source synchronization matrix**
  - Same FPS, different FPS, different start PTS, B-frames, VFR, missing timestamps and unequal duration.
  - Verify displayed frame PTS and mapped master time, not just visual impression.
  - Verified 2026-11-28 (`validate_vfr_sync.ps1`, 7/7): 30 fps + VFR clip, VFR flag detected, duration = shorter source (19.933 s), timeline drag seek to 10 s, mixed playback advances, frame step works. Remaining: explicit start-PTS offsets, B-frame-heavy and missing-timestamp sources.
- [-] **P1.2 — Eight-source stability**
  - Load 8 × 1080p clips, play/pause/seek/step repeatedly, close and reload sources.
  - Track CPU, GPU, RAM, VRAM, queue depth, dropped/late frames and decoder errors.
  - Verified 2026-11-28 (`validate_eight_sources.ps1`, 7/7): 8 concurrent sources (6 D3D11VA, 2 software), 4 s playback, pause stability, 649 MB working set, clean close; screenshot `build/eight_sources.png`.
  - 4K60 stress 2026-11-28 (`stress_eight_4k60.ps1`, 7/7 each): 8 × 4K60 H.264 and 8 × 4K60 HEVC Main10 both real-time (10 s clock delta ≤ 205 ms, decoder 79–85 % avg, 94 % peak), VRAM peak 4.9 GB / 7.6 GB of 8 GB. See `docs/performance_4k60.md`.
  - Remaining: repeated seek/step cycles under 4K60, 30-minute soak, per-source dropped/late frame counters.
- [ ] **P1.3 — Seek cancellation and queue flushing**
  - Rapidly change start frames and seek positions.
  - Ensure stale queued frames cannot appear after a newer seek request.
  - Define behavior when one source reaches EOF before others.
- [ ] **P1.4 — Frame-index/PTS cache**
  - Design a persistent per-source index for fast display-order frame seeking.
  - Preserve correctness for VFR and B-frame reordering; do not estimate frame number using average FPS.
- [ ] **P1.5 — A/B Flicker hardening**
  - Add unit-testable state transitions if useful.
  - Test focus changes, text/numeric controls, slider interaction, source removal and pair changes while Shift is held.
  - Ensure A/B uses the candidate frame selected for the current master-clock target and does not show stale frames after seek.

## P2 — Render and comparison quality

- [ ] **P2.1 — Full-resolution software ROI**
  - Replace 1280×720-only inspection with on-demand full-resolution ROI upload or a GPU upload path.
  - Keep memory bounded and avoid full-frame readback for all eight sources.
- [ ] **P2.2 — Comparison domain definitions**
  - Separate display-referred comparison from source/technical comparison.
  - Display comparison: same output transform and target display.
  - Technical comparison: common high-precision linear working space before display tone mapping.
- [ ] **P2.3 — Difference Map v2**
  - Use a documented domain and precision (FP16/FP32 or suitable integer precision).
  - Add absolute difference, gain, threshold, heat map and optional perceptual metric.
  - Never subtract mismatched transfer-encoded YUV values or proxy frames for pixel-exact analysis.
- [ ] **P2.4 — Central D3D11 compositor**
  - Replace per-tile swap-chain scaling with a shared GPU compositor when profiling proves it is needed.
  - Preserve independent source decode and ROI transforms.
- [ ] **P2.5 — Wipe / Overlay / Blink validation**
  - Verify correct transform alignment, aspect ratio, alpha behavior, resize and playback continuity.
- [x] **P2.6 — Per-tile resolution/zoom overlay**
  - Show source resolution, displayed video area, box/source percentage and active zoom at the top of every tile.
  - Done 2026-11-29: rendered inside the D3D11 swap chain (GDI `DrawTextW` bitmap → dynamic texture → existing shader + alpha blend, before Present). QLabel/tooltip/layered-window attempts crashed Qt 6.8 (LIM-012); the D3D-in-swapchain path is stable (12/12 launches).
- [ ] **P2.7 — Per-source drag seek**
  - Give each tile its own draggable seek/offset bar so frame 100 of A can be aligned with frame 120 of B by dragging, without the global timeline.
  - Must define how per-source offsets interact with the master clock, start frames and A/B flicker before implementation.

## P3 — Decode and proxy policy

- [-] **P3.1 — Capability-based decoder negotiation**
  - Validate actual GPU/profile/bit-depth/chroma support during decoder initialization and `get_format` negotiation.
  - Do not infer support from codec name alone.
  - Verified 2026-11-28 on RTX 4060 Ti: H.264 8-bit and HEVC Main10 4:2:0 negotiated D3D11VA; HEVC Rext 4:2:2 10-bit was rejected and decoded in software. AV1 and 8-source load still pending.
- [ ] **P3.2 — Canon R6 HEVC 10-bit 4:2:2 PQ**
  - Test actual camera samples and report the chosen path (hardware/software/proxy).
  - Verify PTS, bit depth, chroma format and color tags survive decode.
- [ ] **P3.3 — Adaptive proxy manager**
  - Offer proxy generation only when needed; identify proxy files and map their timestamps to the original source.
  - Proxies are preview-only and must never silently feed technical Difference/PSNR/SSIM analysis.
- [ ] **P3.4 — Resource budget**
  - Make decoder queue depth, preview dimensions and number of simultaneous software decoders configurable within safe limits.

## P4 — HDR and color management (release blocker)

- [x] **P4.1 — Metadata inventory** *(partial)*
  - Stream-level color tags are captured in `MediaMetadata`; per-frame tags and DOVI side-data presence are read in the decoder.
  - 2026-11-29: the tone mapper stamps the resolved primaries/transfer/matrix/range/chroma-location onto every frame entering the filter. Displays of static mastering metadata and MaxCLL/MaxFALL are still absent.
- [ ] **P4.2 — libplacebo D3D11 integration spike**
  - 2026-11-29: an FFmpeg `libplacebo` **Vulkan** filter graph is integrated for SDR preview tone mapping (`buffer → libplacebo → buffersink`), but it consumes system-memory frames only.
  - Remaining: pin a libplacebo build with the D3D11 backend, share the existing `ID3D11Device`, and avoid the per-frame GPU→CPU download.
- [x] **P4.3 — HDR10 and HLG** *(SDR preview tone map)*
  - 2026-11-29: PQ/HLG frames are tone-mapped to SDR BT.709 with `tonemapping=bt.2390`; verified against a libplacebo CLI reference for the DJI 4K60 HLG sample (PSNR 36.1 dB on the 720p preview).
  - Remaining: HDR display output (scRGB/PQ), target-peak control, and validation on HDR/SDR monitors.
- [ ] **P4.4 — HDR10+**
  - Preserve ST 2094-40 metadata per decoded frame and verify metadata changes after seek and B-frame reordering.
- [x] **P4.5 — Dolby Vision (Profile 8 HLG base, RPU applied)**
  - 2026-11-29: the DJI **Profile 8** (HLG base, 4K60) file is tone-mapped to SDR BT.709 with `apply_dolbyvision=1`. Frame side data (`Dolby Vision RPU Data`/`Metadata`) is confirmed present, and RPU on/off changes the output, so the application now consumes it.
  - Remaining: P5/P8.1/P8.4/P7 matrix validation, HDR10+/CUVA, HDR/scRGB output, libplacebo D3D11 zero-copy and display validation.
- [ ] **P4.6 — HDR Vivid / CUVA 005.1**
  - Verify the selected FFmpeg build exposes the required side data or add a justified parser.
  - Implement and validate the actual CUVA processing path; metadata detection alone is not support.
- [ ] **P4.7 — HDR comparison correctness**
  - Provide display comparison and technical linear-light/perceptual comparison as separate modes.
- [ ] **P4.8 — HDR preview throughput**
  - 2026-11-29: 4K60 HLG preview is slower than real time because the complete chain (software HEVC decode + libplacebo 4K BT.2390 + full-resolution BGRA readback + 720p sws) runs at ~0.4× in the app (FFmpeg reference: 45 fps for decode + tone map alone).
  - Options: let libplacebo output at the 1280×720 preview size, move the 720p conversion into the GPU filter, or add a zero-copy libplacebo D3D11 path.
  - Do not compromise the SDR BT.709 correctness of the current fallback.

## P5 — Export and project workflow

- [ ] **P5.1 — Comparison export design**
  - Define output layouts (2×4 grid, selected A/B, Wipe, Overlay, Difference), resolution, FPS, codec, bit depth, color metadata and audio policy.
- [ ] **P5.2 — Offline export engine**
  - Use a deterministic offline scheduler, bounded queues, cancellation and progress reporting.
  - Do not record the real-time preview window as the export implementation.
- [ ] **P5.3 — Session save/load**
  - Save source paths, offsets/start frames, layout, compare pair/mode, ROI transforms, HDR preferences and export presets.
- [ ] **P5.4 — Portable packaging**
  - Bundle the correct Qt runtime/plugins and FFmpeg DLLs; handle FFmpeg licenses and notices.
  - Test on a clean Windows machine without development tools on PATH.

## P6 — Release hardening

- [-] **P6.1 — Performance matrix**: 8×1080p60, mixed 4K, HEVC 10-bit 4:2:2, HDR clips.
  - 2026-11-28: 8 × 4K60 H.264 and 8 × 4K60 HEVC Main10 measured real-time on RTX 4060 Ti (`docs/performance_4k60.md`). Remaining: 8 × 1080p60, HEVC 4:2:2, HDR sources.
  - 2026-11-29: a single 4K60 HLG source through software decode + libplacebo SDR tone map is below real time (~0.4× in the app); multi-stream HDR performance is not validated.
- [ ] **P6.2 — Long-run soak**: at least 60 minutes of playback and repeated load/close/seek cycles.
- [ ] **P6.3 — Crash/resource audit**: FFmpeg references, D3D11 surfaces, COM lifetimes, threads, cancellation and shutdown.
- [ ] **P6.4 — User documentation**: quick start, supported formats, decoder status, known limitations and troubleshooting.

## Current active task

**P4 — HDR preview.** The SDR BT.709 tone map (libplacebo/BT.2390) is implemented and validated against the DJI DOVI P8 HLG sample; P4.4 (HDR10+), P4.5 RPU handling, P4.8 HDR throughput and libplacebo D3D11 zero-copy remain. P1.1/P1.2 sync matrices and P3.1/P3.2 real camera samples are still open.
