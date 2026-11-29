# GPU Hardware Decode — RTX 4060 Ti 8GB

## Executive summary

The 0.3.1 source baseline already contains an FFmpeg D3D11VA hardware-decode path. This 0.3.2 change makes the selected per-source decoder path visible in each video tile. It has now been **verified on the target RTX 4060 Ti machine** (2026-11-28) for H.264 8-bit, HEVC Main10 4:2:0 and HEVC 4:2:2 10-bit:

| Tile | Source | Result |
|---|---|---|
| A | H.264 1280×720@30, yuv420p 8-bit | `GPU decode · D3D11VA` |
| B | H.264 1920×1080@25, yuv420p 8-bit | `GPU decode · D3D11VA` |
| C | HEVC Main10 1920×1080@30, yuv420p10le | `GPU decode · D3D11VA` |
| D | HEVC Rext 1280×720@30, yuv422p10le | `CPU decode · software` (expected 4:2:2 fallback) |

Both H.264 sessions and the HEVC Main10 session decoded four sources concurrently under the master clock; the 4:2:2 source was rejected by the decode planner for pre-Blackwell NVIDIA and reopened in software without a restart loop.

Target machine:
- Windows 11 x64
- Intel Core i5-12600KF
- 48GB DDR4
- NVIDIA GeForce RTX 4060 Ti 8GB (Ada Lovelace)
- NVMe SSD

## Existing implementation audit

The current source contains the following path:

1. `D3D11Context::initialize()` creates a D3D11 device, preferring the NVIDIA DXGI adapter, with `D3D11_CREATE_DEVICE_VIDEO_SUPPORT`.
2. It creates an FFmpeg `AV_HWDEVICE_TYPE_D3D11VA` context using the same `ID3D11Device` and immediate context as the renderer.
3. A recursive mutex is wired into FFmpeg D3D11VA lock/unlock callbacks. The renderer uses the same mutex when touching the immediate context.
4. `DecodePlanner` checks whether the selected FFmpeg decoder advertises D3D11VA. The RTX 40/Ada path explicitly routes HEVC 10-bit 4:2:2 to software decode.
5. `DecoderSession::openDecoder(true)` attaches the shared `hw_device_ctx`, requests `AV_PIX_FMT_D3D11`, and keeps native hardware `AVFrame`s alive.
6. The first decoded frame is checked. If hardware open/decode fails, the session reopens in software mode and resumes near the last committed PTS.
7. `D3D11VideoWidget::renderHardwareFrame()` reads the D3D11 texture and array slice from the native FFmpeg frame and presents it through `ID3D11VideoProcessorInputView`. The normal hardware presentation path does not call `av_hwframe_transfer_data()`.
8. `VideoTile` now shows the actual active mode after the decoder has produced its first frame: `GPU decode · D3D11VA`, `CPU decode · software`, or `Proxy preview`.

Relevant source files:
- `src/render/d3d11_context.cpp`
- `src/media/decode_planner.cpp`
- `src/media/decoder_session.cpp`
- `src/render/d3d11_video_widget.cpp`
- `src/ui/video_tile.cpp`

## Expected decode policy for this machine

| Source format | Expected path | Notes |
|---|---|---|
| H.264 8-bit 4:2:0 | D3D11VA when exposed by FFmpeg/driver | Confirm with a real clip |
| HEVC Main 8-bit 4:2:0 | D3D11VA when exposed | Confirm profile/level |
| HEVC Main10 10-bit 4:2:0 | D3D11VA when exposed | Common HDR10/HLG decode path; display transform is separate |
| AV1 Main 8/10-bit 4:2:0 | D3D11VA when exposed | RTX 4060 Ti lists AV1 decode support |
| HEVC 10-bit 4:2:2 | Software decode | RTX 4060 Ti / Ada does not provide the required native 4:2:2 NVDEC path |
| Dolby Vision / HDR Vivid | Decode path depends on base-layer codec/profile | Decoding does not imply dynamic-metadata rendering support |

Hardware capability is not inferred from codec name alone. The decoder must advertise D3D11VA, FFmpeg must successfully initialize the device context, the decoder must negotiate `AV_PIX_FMT_D3D11`, and a real frame must decode. If any stage fails, software fallback is expected.

## Important distinction: decode vs display color

D3D11VA only accelerates decompression. The current renderer uses D3D11 Video
Processor and currently outputs to an SDR BGRA8 swap-chain surface. It signals
some BT.709 / BT.2020 / PQ / HLG input tags. HDR sources are planned as software
decode and tone-mapped to SDR BT.709 with the FFmpeg libplacebo filter (BT.2390);
this is a verified SDR preview, but not a reference-grade HDR pipeline. HDR10+,
Dolby Vision RPU and HDR Vivid CUVA rendering remain separate work items, and
libplacebo D3D11 zero-copy/interop is not implemented.

## Build requirements

Use a Windows x64 FFmpeg development build that includes D3D11VA. The linked FFmpeg headers, import libraries and DLLs must come from the same build/version and be compatible with the MSVC toolchain. The `ffmpeg -hwaccels` output must list `d3d11va`.

The NVIDIA display driver must be installed and current enough for the chosen FFmpeg build. Do not install CUDA Toolkit merely to use D3D11VA; the current decode path uses Direct3D 11 and FFmpeg's D3D11VA hwdevice context.

## Diagnostics

Run from the repository root:

```powershell
./scripts/gpu_diagnostics.ps1
./scripts/gpu_diagnostics.ps1 -InputFile "D:\Media\sample_4k_hevc.mp4"
```

Run a decoder smoke test:

```powershell
./scripts/test_d3d11va.ps1 -InputFile "D:\Media\sample_4k_hevc.mp4" -Mode D3D11VA
./scripts/test_d3d11va.ps1 -InputFile "D:\Media\sample_r6_422.mp4" -Mode Software
```

These CLI tests validate FFmpeg's decoder path. They do not prove that the application's native D3D11 texture presentation is zero-copy; confirm that in the application by checking the per-tile decoder label and `D3D11VideoWidget::renderStatus()`.

## Required Windows acceptance tests

1. Open a known H.264 1080p 4:2:0 clip. Verify the tile shows `GPU decode · D3D11VA`.
2. Open a HEVC Main10 4:2:0 4K clip. Verify D3D11VA is selected if the FFmpeg build/driver advertises the profile.
3. Open AV1 10-bit 4:2:0. Verify D3D11VA where supported by the FFmpeg build.
4. Open Canon R6 HEVC 10-bit 4:2:2 PQ. Verify the tile shows `CPU decode · software`; no repeated hardware initialization loop.
5. Force an unsupported hardware profile or temporarily disable D3D11VA in a test build. Verify software fallback resumes without returning to the beginning.
6. Play 1, 2, 4 and 8 sources. Record dropped frames, per-source PTS, CPU usage, GPU Video Decode, GPU 3D, dedicated VRAM and shared VRAM.
7. Run 8 x 1080p30 for 30 minutes. Treat 8 x 1080p60 and 4 x 4K30 as performance targets to measure, not pre-certified capabilities.
8. Repeat pause, seek, frame-step, Shift A/B and application shutdown while hardware frames are queued.

## Known limits

- Hardware decoding and native D3D11VA frame presentation are verified for the four cases above; 8 simultaneous D3D11VA sessions and 4K throughput are still unbenchmarked.
- The per-tile decode label is text-only. Re-applying `QLabel::setStyleSheet` from the 8 ms status update path crashed Qt 6.8.3 in this environment (see `BUGS.md` FIX-006), so the label keeps its constructor style and changes text only.
- The renderer still uses one swap chain per tile; a shared compositor is a future optimization.
- Selected-pair comparison can request CPU preview transfer from hardware frames. This is intentional for the current preview-space comparison implementation, but it is not a zero-copy analytical Difference pipeline.
- HEVC 4:2:2 uses CPU decode. Proxy generation/selection is preview-only and must not replace the original source for technical analysis/export.
