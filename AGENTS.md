# AI coding-agent instructions

## Project constraints
- Product: VideoCompare Studio, Windows desktop application.
- Language: C++20.
- UI: Qt 6 Widgets.
- Media: FFmpeg libraries (libavformat, libavcodec, libavutil, libswscale, libswresample, libavfilter for the HDR libplacebo preview graph).
- Graphics: Direct3D 11.
- Build: CMake + MSVC 2022 x64.
- Default view: user-selectable 1–8 sources (default 2); layout expands with the selected count (1×1, 1×2, 1×3, 2×2, 2×3, 2×4), up to 8 sources.
- Decode policy: adaptive hardware decode -> software fallback -> proxy workflow when available.
- Distribution target: portable folder, no installer required.

## Architecture boundaries
- `ui/` contains Qt widgets and presentation logic only.
- `media/` owns probing, demuxing, decoding, frame queues, and decode planning.
- `sync/` owns the master clock, timestamp mapping, and synchronization policy.
- `render/` owns D3D11 resources and GPU presentation.
- `compare/` owns ROI mapping, wipe/overlay/difference operations.
- `export/` owns offline composition and encoding (to be added in later phases).
- `project/` owns session serialization (to be added in later phases).
- Do not put FFmpeg calls directly in UI widgets.
- Do not block the GUI thread with probing, decoding, or export work.
- The Phase 2 hardware path shares one D3D11 device/context between FFmpeg D3D11VA and the D3D11 video-processor renderer. All immediate-context access must use the shared recursive mutex / FFmpeg lock callbacks.
- Keep each decoded-frame queue bounded (currently three frames per source) because queued D3D11VA frames pin decoder surfaces and software previews consume substantial memory.
- The app automatically uses a single D3D11 swap chain for SDR preview when at least four loaded sources are 3840×2160 or larger and at least 50 fps. Smaller workloads and requested HDR10/scRGB output use per-tile swap chains. Use `VCS_UNIFIED_GRID=0` for tests that address per-tile widgets through UI Automation, or `VCS_UNIFIED_GRID=1` to force the unified SDR renderer. A hybrid path (`D3D11VideoWidget::setCompositionView`) can present a region of a shared composition texture.

## Media correctness
- Never assume all sources have the same frame rate or constant frame rate.
- Use stream PTS/time_base for synchronization; do not synchronize by `frame_index++`.
- Preserve source bit depth and pixel format for analytical paths.
- Do not use proxy frames for pixel-accurate Difference/PSNR/SSIM calculations.
- Hardware decode support must be confirmed at decoder-open / pixel-format negotiation time.
- A codec-level D3D11VA capability flag alone does not prove that a specific GPU supports a particular profile, bit depth, or chroma format.
- Treat missing/invalid timestamps explicitly; do not silently invent frame timing. Any fallback timestamp synthesis must be marked on the decoded frame.
- For HEVC 10-bit 4:2:2 on pre-Blackwell NVIDIA adapters, use software decode or a preview proxy; always retain the original source decode path for analysis.
- The HDR preview is a libplacebo BT.2390 SDR BT.709 tone map verified against the FFmpeg CLI reference on one HLG/DV-P8 sample. HDR sources decode with D3D11VA and are downloaded per frame into the libplacebo graph; HDR10 PQ and scRGB presentation are implemented and verified programmatically (the frame matches the FFmpeg/libplacebo CLI reference within MAE 0.33); Dolby Vision RPU application is limited to Profile 8 base-layer playback; HDR10+/CUVA metadata is parsed (peak nits) but cannot be applied through the FFmpeg libplacebo filter, which exposes only apply_dolbyvision - applying it needs a custom libplacebo graph and real samples. Visual HDR grading on an HDR display is unverified.
- Use RAII for FFmpeg and COM resources.

## C++ conventions
- Prefer value types and explicit ownership.
- Use `std::unique_ptr`, `std::vector`, and WRL `ComPtr` where appropriate.
- Keep public headers self-contained.
- Avoid raw owning pointers.
- Use `QString` at the Qt boundary and UTF-8/native path conversion deliberately.
- Keep functions small and document non-obvious timing/color conversions.

## Build and test
- After code changes, run the functional suite and the four-stream 4K60 Dolby Vision P8.4 playback check on the current Release binary. Use `scripts/validate_portable_release.ps1` with the test clip and a portable folder containing that exact binary. It alternates between ordinary playback and playback with two comparison borders. Treat a failed check as a release blocker and retain the log.
- Configure:
  `cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DQt6_DIR="<Qt6 cmake package dir>" -DFFMPEG_ROOT="<FFmpeg root>"`
- Build:
  `cmake --build build --config Release --parallel`
- Test:
  `ctest --test-dir build -C Release --output-on-failure`
- Add unit tests for timestamp mapping, ROI transforms, and compare math.
- Do not claim a feature is complete unless it is implemented and covered by a test or a documented manual verification.

## Phase discipline
- Phase 1 established the scaffold and UI shell.
- Phase 2 implemented one asynchronous FFmpeg decode + D3D11 presentation vertical slice.
- Phase 3 source code implements up to eight independent decoders, one MasterClock, per-source start-frame PTS offsets, linked/independent view transforms, selected-pair comparison modes and HDR inspector controls. Windows/MSVC runtime verification is still required.
- HDR inspector controls do not drive the fixed libplacebo BT.2390 SDR tone map; HDR10/scRGB output and Dolby Vision Profile 8 RPU application are implemented and verified programmatically; HDR10+ and CUVA metadata are still not processed.
- Difference has a 16-bit linear-light path for SDR analysis previews; the GPU path is 8-bit preview-space.
- Implement and verify one vertical slice at a time.
- Keep the application buildable after each task.
- Update the current phase documents and `README.md` when behavior or dependencies change.


## Multi-source sync, compare and view controls
- The application supports up to eight independent DecoderSession workers coordinated by one MasterClock.
- Each source has its own display-order start-frame index and sourceStartPtsUs. Master time maps to each source as `sourceStartPtsUs + masterTimeUs`.
- Start-frame selection must count decoded display-order AVFrames after B-frame reorder. Do not convert frame numbers to seconds using average FPS; that fails for VFR.
- Play must wait for all requested start-frame seeks to complete or report out-of-range status.
- Frame stepping requests one display-order frame from each active source. Mixed frame rates mean their resulting PTS values may differ.
- Each tile owns an independent normalized ViewTransform. Linked mode broadcasts one transform; unlinked mode must preserve independent per-source pan/zoom.
- Compare modes operate on an explicitly selected reference/candidate pair. Difference offers a 16-bit linear-light SDR path for analysis previews and an 8-bit preview-space GPU path; never present either as HDR-reference-grade analysis.
- Only the selected compare pair may request optional CPU preview transfer from D3D11VA surfaces. Ordinary Grid mode must retain direct GPU presentation.
- The HDR Color inspector exposes user preferences and detected static input tags. The Color tab selections drive the decoder/libplacebo tone map and the swap-chain output mode (HDR10, scRGB or SDR). HDR10+ and CUVA metadata are detected and their per-frame peak luminance is parsed (unit-tested with synthetic side data) but not applied to the tone map; Dolby Vision RPU application is limited to Profile 8 base-layer playback.


## A/B Flicker comparison
- The Compare tab's Reference and Candidate selectors define the A/B pair.
- When enabled, holding Shift temporarily displays the Candidate's latest synchronized decoded frame inside the Reference tile; releasing Shift restores the Reference.
- This must reuse the existing `DecodedFramePtr` values. Never seek, pause, re-decode, or make a CPU copy just to toggle A/B.
- The Candidate tile remains visible and keeps playing.
- A/B Flicker temporarily takes precedence over a comparison-image override in the Reference tile; restore that override on Shift release.
- With independent view transforms, the Reference tile temporarily adopts Candidate's ROI transform and restores its own transform on release.
- Reset the temporary state on application/window deactivation so a missed key-release event cannot leave the wrong image displayed.


## DeepSeek Harness handoff
- The primary local coding agent for this repository is DeepSeek Harness. The first prompt is in `HARNESS_START_HERE.md`.
- Default to one agent and a low-cost coding model for scoped work. Escalate only with a minimal reproduction, exact logs and relevant source paths.
- Harness must not assume generated code compiles, must not treat UI placeholders as complete, and must not report unrun tests as passed.
- Keep durable context in the project Markdown files rather than relying on long chat history. See `docs/harness_workflow.md`.
