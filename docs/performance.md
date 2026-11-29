# Render-path performance measurements

Measured on 2026-11-29 with the Release build.

## Method

`scripts/measure_perf.ps1 -Sources <n> [-Unified]` launches
`VideoCompareStudio.exe --play` with the first `n` clips from
`build/testmedia`, waits 5 s for warm-up, then samples
`TotalProcessorTime` and `WorkingSet64` over 10 s.

Reported `CpuPercentOfOneCore` is process CPU seconds divided by wall
seconds (100% = one full core; the process may use several threads).

This is **not** a frame-rate measurement: the application has no exported
present counter. It measures the cost of the render path under identical
playback and identical clip set.

## Environment

- Windows 11, MSVC 19.44 Release, Qt 6.8.3, FFmpeg 9.1 shared
- NVIDIA RTX 4060 Ti, 3840x2160 display at 200% scaling
- Clips: `clipA_720p30`, `clipB_1080p25`, `clipC_hevc10_420`, `clipD_hevc10_422`

## Results

| Mode | Sources | CPU (% of one core) | Working set |
|---|---|---|---|
| Per-tile swap chains (default) | 2 | 30.6% | 201 MB |
| Unified surface (`VCS_UNIFIED_GRID=1`) | 2 | 55.0% | 262 MB |
| Per-tile swap chains (default) | 4 | 24.2% | 367 MB |
| Unified surface (`VCS_UNIFIED_GRID=1`) | 4 | 31.1% | 447 MB |

## Interpretation

- The unified surface costs more CPU (roughly +29% at four sources, +80% at
  two sources in these runs) because it forces a CPU preview readback for
  every tile; the default path keeps D3D11VA frames on the GPU.
- Memory is higher by 60-80 MB for the same reason (per-tile BGRA previews).
- The four-source run is not directly comparable to the two-source run: the
  clip mix differs and the HEVC 10-bit files are smaller.
- Conclusion: per-tile swap chains stay the default; the unified surface
  remains experimental until preview readback can be avoided (for example by
  sampling D3D11VA textures directly in the compositor).

## Follow-ups

- Add a present/FPS counter so the comparison can include frame cadence.
- Feed hardware frames into the unified compositor to remove the readback cost.
