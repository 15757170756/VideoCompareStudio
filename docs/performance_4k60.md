# 8 × 4K60 Playback Stress Report

Date: 2026-11-28  
Machine: Windows 11, i5-12600KF, 48 GB DDR4, NVIDIA RTX 4060 Ti 8 GB (driver 32.0.16.1088)  
Build: Release, MSVC 19.44, Qt 6.8.3, FFmpeg 9.1 (D3D11VA)

## Material

| Set | Codec | Resolution / rate | Bit depth | Duration | Encode |
|---|---|---|---|---|---|
| H.264 | H.264 High | 3840×2160 @ 60 | 8-bit 4:2:0 | 60 s | NVENC p1, 40 Mbps CBR, 60 Mbps max |
| HEVC | HEVC Main10 | 3840×2160 @ 60 | 10-bit 4:2:0 | 60 s | NVENC p1, 40 Mbps CBR, 60 Mbps max |

Each set was copied to eight files (`clip4k60_1.mp4` … `clip4k60_8.mp4`) so the
application opens eight independent 4K60 decoders. Content is FFmpeg `testsrc2`
(synthetic, high-detail; no film grain, no audio).

## Method

`scripts/stress_eight_4k60.ps1`:

1. Launch `VideoCompareStudio.exe` with the eight clips.
2. Wait until all eight tiles report a decoder path.
3. Start playback and measure the master clock against wall time at fixed
   checkpoints (2 s and 10 s). No screenshot or accessibility work happens
   between the checkpoints, because 4K PNG encoding itself takes seconds under
   full load and would contaminate the measurement.
4. Capture each tile region twice (500 ms apart) and count how many tiles
   changed image.
5. Sample `nvidia-smi` once per second: GPU 3D utilization, decoder utilization,
   VRAM used, board power. Sample the process working set at the same time.
6. Pause, export the samples to CSV and close the application.

## Results

| Metric | H.264 8-bit | HEVC Main10 10-bit |
|---|---|---|
| D3D11VA negotiation | 8 / 8 GPU | 8 / 8 GPU |
| Software fallback | 0 | 0 |
| Decoder errors | 0 | 0 |
| 2 s clock delta | 179 ms | 117 ms |
| 10 s clock delta | 205 ms | 159 ms |
| Decoder utilization avg / max | 85 % / 92 % | 79 % / 94 % |
| GPU 3D utilization avg | 8 % | 15 % |
| VRAM peak (whole system, 8188 MiB) | 4 867 MB | 7 570 MB |
| Process working set | 751 MB | 957 MB |
| Tiles updating within 500 ms | 8 / 8 | 8 / 8 |
| Board power avg | 41.7 W | 45.1 W |
| Application stayed alive | yes | yes |

Screenshots: `build/stress_4k60_h264.png`, `build/stress_4k60_hevc.png`.
Samples: `build/stress_4k60_h264_samples.csv`, `build/stress_4k60_hevc_samples.csv`.

## Interpretation

- Eight simultaneous 4K60 streams are hardware-decoded on a single RTX 4060 Ti
  and stay real-time: the master clock remains within ~0.2 s of wall time after
  ten seconds of 8-way playback.
- The decoder engine is the limiting resource (85–94 % utilization). GPU 3D and
  encode engines are mostly idle; this is a decode-bound workload.
- H.264 4K60 leaves roughly 3.3 GB of VRAM headroom on an 8 GB card.
- HEVC Main10 4K60 uses P010 surfaces and larger decoder pools: peak VRAM
  7 570 MiB of 8 188 MiB leaves only ~600 MiB headroom. Closing other GPU-heavy
  applications is recommended for this load; an 8 GB card is at its practical
  limit.
- "Tiles updating" only proves that frames reach the screen within the capture
  interval. The application does not yet expose per-source dropped/late frame
  counters, so sub-frame timing quality is not measured here.

## Reproduce

```powershell
# Generate one 60 s 4K60 clip, then copy it eight times
$ff = "$env:FFMPEG_ROOT/bin/ffmpeg.exe"
& $ff -y -f lavfi -i "testsrc2=size=3840x2160:rate=60" -t 60 -c:v h264_nvenc `
  -preset p1 -tune ll -b:v 40M -maxrate 60M -bufsize 60M -pix_fmt yuv420p build\stress4k\clip4k60.mp4
1..8 | ForEach-Object { Copy-Item build\stress4k\clip4k60.mp4 "build\stress4k\clip4k60_$_.mp4" -Force }

powershell -NoProfile -ExecutionPolicy Bypass -File scripts\stress_eight_4k60.ps1 -DurationSec 6
```

For HEVC Main10, encode with `-c:v hevc_nvenc -pix_fmt p010le` into
`build\stress4k\hevc\` and pass `-ClipDir build\stress4k\hevc`.
