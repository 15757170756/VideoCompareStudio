# Phase 2 — single-source decode and D3D11 presentation

## Implemented in this milestone

- One asynchronous FFmpeg decoder worker for source A.
- Demuxing and decoding through `libavformat` / `libavcodec`.
- Software frames retain their native `AVFrame`; BGRA is generated only as a display preview.
- Hardware frames retain the D3D11VA `AVFrame` and its texture/slice reference.
- FFmpeg D3D11VA is initialized from the same `ID3D11Device` and immediate context used by the renderer. FFmpeg lock callbacks and a shared recursive mutex serialize immediate-context access between the decoder worker and UI renderer.
- The D3D11 renderer passes a D3D11VA texture directly to `ID3D11VideoProcessorInputView`; no CPU readback is used on the normal hardware path.
- Software preview frames are uploaded to a reusable BGRA D3D11 texture and rendered with a fullscreen-triangle shader.
- If the video processor cannot consume a hardware surface, a CPU-transfer fallback is attempted for preview only.
- Background Qt Concurrent metadata probing keeps file inspection off the UI thread. A bounded 6-frame queue separates the decode worker from the UI thread.
- The UI timer selects frames against the master clock; the decoder does not pace itself with a guessed FPS.

## Timestamp policy

- Use `AVFrame::best_effort_timestamp`; fall back to `AVFrame::pts`.
- Convert with the selected stream's exact `time_base` using `av_rescale_q`.
- Normalize to the first displayed frame's PTS for the source-relative timeline. `PtsMapper` also accepts a per-source master-timeline offset; Phase 3 will wire the session alignment modes to it.
- B-frame reordering is handled by FFmpeg's receive-frame output order and best-effort timestamp.
- VFR playback uses actual per-frame PTS. Nominal/average FPS is used only as a marked last-resort timestamp synthesis fallback when the stream has no usable timestamp.
- Seeking goes to a preceding keyframe and decodes forward to the first display-time frame at/after the requested timeline position.
- Frame stepping seeks by PTS rather than incrementing a frame index. Reverse stepping decodes forward from a preceding keyframe and selects the previous displayed timestamp.

## Hardware / software / proxy policy

1. Check whether the selected decoder advertises D3D11VA.
2. Check adapter vendor and source metadata before attempting hardware decode.
3. On known pre-Blackwell NVIDIA adapter IDs (including the RTX 4060 Ti / Ada target), HEVC 10-bit 4:2:2 is routed to software decode; a codec-level D3D11VA flag is not treated as proof of profile support.
4. Even after a hardware open succeeds, the first hardware frame is validated. If hardware negotiation or decode fails, reopen with software decode and seek to the last displayed position.
5. If software decode pressure exceeds the configured high-resolution stream budget and a sibling proxy exists, select `<source path>.vcsproxy.mp4` for preview.
6. Proxies are preview-only. Native source frames remain the required input for pixel-exact Difference, PSNR, SSIM, and other analytical operations.

The current single-source UI passes one active high-resolution stream to the planner. Phase 3 will pass the session-wide count for all active sources.

## Canon R6 HEVC 10-bit 4:2:2 / PQ notes

- The source's pixel format, bit depth, chroma subsampling, profile, and color metadata are recorded by `MediaProbe`.
- On the user's RTX 4060 Ti class of NVIDIA hardware, HEVC 10-bit 4:2:2 is not selected for NVDEC/D3D11VA. Software decode is the source-quality fallback.
- `scripts/generate_proxy.ps1` creates a sibling `.vcsproxy.mp4`. It requires `ffprobe` to classify the transfer function safely. For PQ/HLG it requires an FFmpeg build with `libx265` and emits a 10-bit 4:2:0 HEVC Main10 proxy; SDR sources use H.264 8-bit 4:2:0.
- The renderer signals BT.2020/PQ/HLG input color space through D3D11.1 where available. The current BGRA8 preview is not a reference-grade HDR monitor pipeline and does not guarantee correct HDR-to-SDR tone mapping. *(Superseded 2026-11-29 by the libplacebo SDR BT.709 tone-map preview; see `docs/hdr_pipeline.md`.)*
- `sws_scale` preview conversion applies Y'CbCr matrix/range conversion, but does not perform PQ/HLG display-referred tone mapping.
- The original decoded `AVFrame` remains retained so future analytical paths can preserve 10-bit 4:2:2 data.

## Not yet implemented

- In-app proxy generation and automatic switch to a newly generated proxy.
- Multi-source decoder manager and 8-way PTS synchronization.
- Shared single-swapchain compositor for all 8 tiles. Phase 2 intentionally validates one source surface; Phase 3 should centralize rendering instead of scaling eight independent swapchains.
- Reference-grade HDR display/tone mapping and HDR output.
- ROI rendering, Difference Map, metrics, and export.

## Windows verification checklist

Run on Windows 10/11 x64 with MSVC 2022, Qt 6 MSVC x64, FFmpeg development libraries and a Windows SDK:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  "-DQt6_DIR=$env:Qt6_DIR" "-DFFMPEG_ROOT=$env:FFMPEG_ROOT" -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Manual tests:

1. H.264 1080p SDR: software/hardware path opens and displays.
2. H.265 4:2:0 10-bit: hardware path is attempted, then first-frame negotiation is validated.
3. H.265 4:2:2 10-bit PQ from Canon R6: NVIDIA path selects software; proxy recommendation appears.
4. A file with B-frames: displayed PTS is monotonic in presentation order.
5. VFR clip: displayed timestamps follow actual PTS intervals, not a constant-FPS clock.
6. Seek to a non-keyframe time: the first presented frame is at/after the requested timestamp.
7. Step forward/backward repeatedly: frame PTS changes monotonically in the requested direction.
8. Pause for 30 seconds: worker does not continue unbounded decoding or grow the queue beyond 6 frames.
9. Force a D3D11VA failure: software fallback resumes without returning to the start.
10. Close the application during playback: decoder thread joins and FFmpeg/COM resources are released.
