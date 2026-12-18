# 8 × 4K60 Playback Stress Report

## Portable release check

Run `scripts/validate_portable_release.ps1 -DolbyVision4k60Clip <path>`
with a clean Release build and the exact executable to be distributed.
The check runs CTest followed by four 30-second playback runs of the
same DJI Dolby Vision P8.4 clip. It alternates between no selection and
selecting tiles 1 and 3. Each tile must sustain 59 distinct frames/s or
more through the sample window, stay under the 100 ms maximum gap and
use the native HDR-to-SDR preview. The script leaves the logs in
`out/release-validation`. Run detailed tracing separately because its
logging affects playback throughput.

Alternating 15-second runs on the RTX 4060 Ti returned 58.26 and 58.91
fps for preview.2, and 59.61 and 59.69 fps for preview.3. The current
diagnostics build ran at 59.36 fps without detailed stage logging and
46.66–47.33 fps with it in separate 12-second passes. These measurements
cannot establish the cause of the user's earlier slow run on another system.

With one-pixel comparison borders, the rectangle-clear implementation
delivered 59.92 and 60.00 fps without selection and 57.78 and 57.08 fps
with two selected tiles. After changing the unified renderer to draw the
borders as thin GPU rectangles, a second four-run check delivered
58.72 and 59.25 fps without selection and 59.38 and 59.51 fps with
two selected tiles. The longest gap in those final runs was 39.1 ms.
The final build passed all 31 functional tests and failed the playback
gate on the first no-selection run.

## Follow-up on shared-context stalls

In a 13-second four-stream DJI P8.4 run on RTX 4060 Ti, the current and
previous builds both presented about 12.5 distinct frames/s per tile.
The DXGI Present call was around 0.1 ms at P95. In the current build,
logged waits of at least 3 ms had P95 values of 65 ms for decoding and
66 ms for tone mapping. The compositor took about 154 ms at P95 to
acquire the context after a rejected attempt. These values come from the
instrumented run and describe its selected samples.

The same run held 740–742 MiB of resident process memory, around 2,823 MiB
of dedicated GPU memory and 261 MiB of shared GPU memory over three
samples. Each decoder logged 26 padded P010 surfaces at 3840×2176.
Four such pools represent about 2,486 MiB before driver padding and other
resources. The short run cannot establish long-term allocation behavior.
The Intel system still needs its own adapter, queue and budget trace.

## Four-source HDR preview

On RTX 4060 Ti with the native D3D11 libplacebo Release build, four independent
decoders opened the same DJI 3840×2160 60 fps Dolby Vision P8.4 source. The
unified grid sampled GPU RGB targets and submitted all four tiles through one
SDR swap chain. A 16-second run measured 55.87 distinct source frames/s per
tile after warm-up, with a 32 ms P95 gap and a 42 ms longest gap. A 45-second
run measured 56.89 frames/s per tile, a 21 ms P95 gap and a 266 ms longest
gap. It failed the 59 fps threshold. The long run created 64 targets in
three bursts at startup and when the viewport sizes changed. The test
measures successful Present returns. Separately, the native interop probe
rendered 32 consecutive D3D11VA frames of a 3840×2160 HLG source.

A follow-up used the same Release executable on F: and ran two 20-second
four-decoder tests with the original clip on G: and then its copy on F:.
The G: run measured 53.98 distinct frames/s per tile (P95 31 ms, max
130 ms). The F: run measured 59.42 (P95 22 ms, max 48 ms). These are
single runs in a fixed order, so cache and background activity may
contribute to the difference.

The maximized default layout was also tested with the native mapper and
four per-tile flip chains. In the instrumented test, the tiles submitted
21.88–33.38 distinct frames/s. Immediate presents reached 29.78–49.77 and
still missed the target. The packaged `Launch-Native-HDR.cmd` now enables
the unified path and its two-line playback HUD. With Windows-only PATH, the
maximized package played four copies of the G: clip for 25 seconds at
57.89 distinct frames/s per tile, with a 27 ms P95 gap and a 52 ms maximum.
The 35-second F: run measured 55.79 frames/s per tile, with a 23 ms P95
gap and a 148 ms maximum. A one-millisecond timed wait for the compositor
lock measured 54.71 frames/s on the same F: run and was reverted. The
maximized package still misses the 59 fps acceptance threshold.

Run the benchmark against a native libplacebo build:

```powershell
.\scripts\measure_tile_fps.ps1 -Clip '<4K60 HDR file>' -Tiles 4 -Seconds 45 -Unified -Executable '<VideoCompareStudio.exe>' -MinimumFps 59
```

The unified playback path uses the shared device and immediate-context lock,
one RGB texture pool, one compositor paint per batch of tile updates, and
nonblocking DXGI Present. HDR10 PQ and scRGB remain on the separate per-tile
output path. The eight-source SDR stress report below covers a different
configuration.

## Four-source DJI 4K SDR playback

Four independent decoders opened `DJI_20260823151323_0041_D.MP4` on G:.
The source is 3840×2160 HEVC Main 10 BT.709 at 60000/1001 fps and about
120 Mb/s of video. Both runs used maximized playback on RTX 4060 Ti.

| Renderer | A fps | B fps | C fps | D fps | Worst tile P95 gap | Longest gap |
|---|---:|---:|---:|---:|---:|---:|
| Per-tile, 22 s | 31.68 | 34.76 | 34.88 | 26.49 | 74 ms | 220 ms |
| Unified with viewport conversion, 45 s | 54.82 | 54.82 | 54.82 | 54.82 | 30 ms | 131 ms |

The unified run presented every slot on the same swap chain and reported
zero software-preview presents. GPU utilization averaged 25% and decoder
utilization averaged 74% and peaked at 98%. These samples do not establish
the cause of each stall. The lower row did not fall behind the upper row,
and the run remained below steady 60 fps.

### Automatic renderer and memory comparison

WDDM process counters, in MiB, on the same RTX 4060 Ti. ICAT 0.6.17.321
loaded four NTFS hard links to the original and displayed four columns at
1× playback. Its measurements sum its five processes. ICAT's per-video
presentation counts were unavailable, and its viewport arrangement differs
from the two-by-two VideoCompare Studio layout.

| Run | Resident RAM | Private commit | Dedicated VRAM | Distinct frames/s per tile |
|---|---:|---:|---:|---:|
| VideoCompare Studio before, forced unified, 20 s | 713–786 | 884–954 | 2896 | 52.02 |
| VideoCompare Studio after, automatic, 25 s | 722–756 | 882–919 | 2704–2706 | 50.53 |
| ICAT, separate four-stream playback samples | 1970–2021 | 2077–2154 | 2922–2955 | Unmeasured |

FFmpeg allocated a 26-slice P010 array per source in the new run, with
coded dimensions of 3840×2176. Four arrays account for about 2486 MiB
before driver overhead. Reducing two application-reserved slices per array
saves about 191 MiB. Measured dedicated usage fell by 190–192 MiB. The
automatically selected renderer had equal per-tile throughput and zero
software-preview presents, but missed the real-time target. These short
runs do not establish a long-duration leak or rule one out.

The presentation queue is capped at three frames per source. Decoder
reference surfaces are allocated separately in the D3D11VA arrays.
Ordinary SDR Grid playback stays on the GPU. CPU HDR fallback,
comparison analysis and export can allocate separate system-memory
frames and need their own memory benchmarks. The remaining live-playback
timing investigation should distinguish shared immediate-context waits
from decode delivery and DXGI/DWM pacing.

### Playback stage timing

The benchmark's `-TraceStages` option adds producer timing, decoder
queue backpressure, shared D3D11 context contention, accepted DXGI
present intervals, and UI timer gaps. The RTX 4060 Ti tests here used four
independent decoders, the original G: files, and maximized playback.

- Decoder generation measures wall time from the last successful enqueue
  to the next frame ready for enqueue. It includes demux and preview work.
  Queue wait measures subsequent time waiting for a free slot.
- FFmpeg context wait measures mutex acquisition. Compositor context retry
  measures time from the first failed acquisition to a successful retry,
  including event-loop delay. Slow-event rows only include samples above
  the thresholds printed with them.
- Accepted DXGI present intervals measure successful application
  submissions. The per-tile distinct-frame rates exclude repeats.
  Neither measurement observes the monitor's scan-out.

The SDR baseline measured 50.58 distinct frames/s per tile, with a 37 ms
P95 frame gap. During several long stalls, all four workers generated a
frame in roughly 1 ms and then waited roughly 100 ms for queue space.
The DXGI call itself had a 0.24 ms P95. The baseline logged 928 compositor
context retry spans of at least 3 ms after warm-up in 35 seconds.

The grid now selects all due frames before submitting one D3D11 composite,
then wakes the workers to refill the bounded queues. It bypasses Qt
repaints for regular video frames and uses a cancellable retry when the
shared context or swap chain is busy. Transport position text and sliders
update less frequently during playback. HUD text preparation runs outside
the shared context lock, and only a size change requires new HUD textures.

| Maximized 35 s with stage tracing | Distinct frames/s per tile | P95 frame gap | Longest gap | Compositor context retries ≥3 ms |
|---|---:|---:|---:|---:|
| DJI Main 10 SDR baseline | 50.58 | 37 ms | 139 ms | 928 |
| DJI Main 10 SDR, updated portable build | 57.19–57.23 | 21 ms | 108 ms | 52 |
| DJI Dolby Vision P8.4 to SDR, updated portable build | 52.92–52.95 | 31 ms | 166 ms | 83 |

Both portable runs had zero software fallback presents. The P95 of
successful DXGI call duration was about 0.1 ms for each clip. On the
updated build, FFmpeg context waits peaked at 18.2 ms (SDR) and 17.8 ms
(Dolby Vision). UI timer gaps reached 125.8 and 164.5 ms, respectively.
The Dolby Vision producer logs also contained 99 generation intervals
past 12 ms and one reached 150.2 ms. Those intervals include workload
and scheduling delays, so they do not isolate the GPU tone-map duration.
The Dolby Vision run allocated 24 native preview targets over the
viewport setup and playback. Both measured rates miss the 59 fps gate.

With stage tracing off, separate 40-second portable runs measured 57.34
fps per tile for SDR (P95 22 ms, max 262 ms) and 54.25–54.28 fps for
Dolby Vision to SDR (P95 30 ms, max 156 ms). Both triggered the
`-MinimumFps 59` failure. In the traced SDR run, a 125.8 ms UI timer gap
coincided with all four producers waiting about 125 ms for queue space
after generating a frame in under 1 ms.

With default Fill enabled, separate 35-second runs on the portable build
measured 57.87 fps per tile for SDR with stage tracing (P95 20 ms, max
126 ms), and 52.74 fps per tile for Dolby Vision to SDR without stage
tracing (P95 34 ms, max 157 ms). Both used the four independent decoders
and reported zero software-preview presents. These individual runs
do not isolate the performance cost of Fill.

### View reuse and buffered benchmarking

The compositor can sample limited-range BT.709 P010 directly from the
decoder array. It retains plane SRVs for the active array and uses the
video processor for other frame formats. The HDR renderer similarly reuses
libplacebo input views per decoder pool and output views per pooled target.
HUD rasterization runs in the thread pool. The grid uses the previous HUD
image while text is being rendered.

Routine unified-grid benchmarks store monotonic submission times and tile
PTS in memory and write the records during application shutdown. Live
`-TraceStages` output still writes synchronously and is intended for
diagnosis. Its wall-clock results can differ from the buffered acceptance runs.

Two 45-second buffered development runs on RTX 4060 Ti passed the 59 fps
gate for all four independent decoders. Main 10 SDR measured 59.94 fps per
tile (P95 20.1 ms, max 27.3 ms). Dolby Vision P8.4 to SDR measured
59.99 fps per tile (P95 19.2 ms, max 23.2 ms). Both used G: originals,
with no software-preview presents.

The default portable Release package was then retested with the 59 fps
gate for 60 seconds per clip, with no feature overrides. The four SDR
tiles each measured 59.94 fps (P95 20.1 ms, max 25.0 ms). The four Dolby
Vision P8.4 to SDR tiles each measured 60.00 fps (P95 20.4 ms, max
28.3 ms). No software-preview presents were recorded. The test measured
distinct source frames accepted by DXGI.

Four different 4K clips (one Dolby Vision P8.4 and three SDR) exposed a
second issue. With independently advanced 59.94 and 60 fps sources, the
59.94 fps clips measured 57.21 fps while the two 60 fps clips measured
59.98 fps. The unified grid now uses the displayed PTS of the first
active source to pick nearby frames from the other synchronized CFR
sources when their rates are clustered around 60 fps. Each source keeps
its own timestamps and offsets. Variable-rate sources and independent
transport use their normal time-based selection.

The same four-file, 60-second run with the revised scheduler delivered
59.95 distinct frames/s for every tile (P95 20.1 ms, max 28.2 ms). The
maximum difference between the four source timestamps in any measured
submission was 8.33 ms. Moving the 60 fps Dolby Vision source into the
first tile and repeating the run measured 60.00 fps on the two 60 fps
sources and 59.94 fps on the two 59.94 fps sources (P95 20.1 ms, max
36.1 ms). There were no software-preview presents in either order.

## Eight-source SDR stress test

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
