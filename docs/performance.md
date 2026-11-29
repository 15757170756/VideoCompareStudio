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
| Unified surface, CPU previews | 2 | 55.0% | 262 MB |
| Unified surface, hardware frames | 2 | 29.8% | 218 MB |
| Per-tile swap chains (default) | 4 | 24.2% | 367 MB |
| Unified surface, CPU previews | 4 | 31.1% | 447 MB |
| Unified surface, hardware frames | 4 | 16.1% | 395 MB |

## Interpretation

- The earlier unified-surface cost came from forcing a CPU preview readback for
  every tile. Hardware-decoded sources are now converted on the GPU
  (`HardwareFrameConverter`, ID3D11VideoProcessor) and sampled directly by the
  compositor, so the unified surface is now at or below the per-tile path in
  these runs (2 sources: 29.8% vs 30.6%; 4 sources: 16.1% vs 24.2%).
- Software/HDR tiles still use CPU previews; those paths were not measured
  separately here.
- The four-source run is not directly comparable to the two-source run: the
  clip mix differs and the HEVC 10-bit files are smaller.
- The exact run-to-run variance is a few percent; treat these as indicative,
  not benchmarks.

## Frame cadence

The status bar now shows an `FPS` label derived from the renderer's paint/present
counter (one count per painted frame; per-tile mode sums the tiles).

With `clipA_720p30` + `clipB_1080p25` playing for 10 s:

| Mode | FPS label | Reading |
|---|---|---|
| Per-tile | 55.0 | two tiles presenting 30 + 25 frames/s |
| Unified | 50.0 | one surface presenting ~50 frames/s |

The unified surface has a single present per displayed frame, so its number is
the surface refresh cadence rather than a sum of sources.

## Follow-ups

- Add a present/FPS counter so the comparison can include frame cadence.
- Measure HDR/software-decoded tiles separately (they still use CPU previews).
