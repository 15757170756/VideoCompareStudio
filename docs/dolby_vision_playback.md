# Dolby Vision playback verification

The normal HDR path decodes with D3D11VA when supported, transfers the pixels to system memory, and copies the frame properties (including parsed Dolby Vision side data) before the FFmpeg libplacebo graph. The graph enables `apply_dolbyvision=1`. The separate native D3D11 HDR-to-SDR experiment deliberately bypasses Dolby Vision sources and leaves them on this graph.

Profile 5 has no compatible base-layer preview. The player recognizes it from the stream configuration even when conventional color tags are absent, and does not display an unmapped frame if RPU processing is unavailable. Profile 8 status distinguishes the compatible base layer. Profile 7 enhancement-layer reconstruction is not verified.

## P8.4 native SDR preview pacing on RTX 4060 Ti

The 3840×2160 60 fps DJI P8.4 clip (`dji_export_20260712_105316_1783824796171_compose_0.MOV`) was played for 75 seconds, crossing one loop. The native D3D11 route applied RPU without a CPU upload in the presentation trace. `scripts/measure_dv_present.ps1` recorded 55.81 distinct source frames/s, 307 skipped source timestamps, and a 24 ms P95 interval between successful Present returns (not physical scan-out). Forcing the 8 ms Qt UI timer to `Qt::PreciseTimer` did not improve the result: 55.59 fps, 323 skipped, 24 ms P95. The timer experiment was reverted. These runs do not isolate the remaining loss to decoder starvation, GUI scheduling, or swap-chain contention.

An opt-in `VCS_NATIVE_PRESENT_IMMEDIATE=1` experiment submits native SDR previews at sync interval 0 (no tearing flag). In consecutive 24-second runs on the same clip, distinct Present submissions rose from 56.45 to 58.99 fps and queue drops went from 66 to 23. DWM can replace submissions before scan-out, so this is not evidence of equivalent displayed frame rates and the default remains sync interval 1. A later 75-second Release-build interval-0 run crossed one loop with 57.04 distinct submissions/s, 218 skipped timestamps and P95 30 ms; it did not reproduce the shorter run’s improvement. The earlier Release portable interval-1 run registered 57.31 fps, 198 skipped and P95 24 ms. These were separate runs, not measured scan-out.

A separate 24-second sync-interval-1 A/B tested two versus three swap-chain buffers. Three buffers reduced queue drops (66 to 57) and the maximum Present call duration (37.22 to 15.17 ms), but submission rate only rose from 56.75 to 57.06 fps, while P95 submission interval regressed from 22 to 24 ms. The experiment was reverted; it did not establish an improvement in overall pacing.

## Profile 5 playback control regression

A complete short Profile 5 segment was stream-copied 30 times to make an 8.48-second, 480-frame fixture (Profile 5 configuration retained). With the default FFmpeg/libplacebo route, `scripts/validate_hdr_tonemap.ps1 -Runs 1 -Clip <fixture> -ExpectedDecoderStatus 'DV P5'` passed all 13 checks, including playback, pause, nonzero seek and forward/backward step. This is a repeated-segment transport test, not an arbitrary long-clip or real-time throughput guarantee. Profile 5 still does not use the native D3D11 tone mapper in the application.

## Numeric checks on RTX 4060 Ti

The [validation script](../scripts/validate_hdr10_frame.ps1) compares the first 10-bit PQ output frame against FFmpeg libplacebo references with RPU enabled and disabled. These are code-value checks, not an HDR monitor or Dolby Vision output certification.

| Input | Tested path | Checks | MAE, RPU on | MAE, RPU off |
|---|---|---:|---:|---:|
| P5, Dolby Glass Blowing | D3D11VA | 6/6 | 0.00 | 122.46 |
| P8.1, Dolby Glass Blowing | D3D11VA | 6/6 | 0.00 | 4.87 |
| P8.4, DJI HLG | D3D11VA | 6/6 | 0.00 | 115.38 |
| P8.4, DJI HLG | Software | 6/6 | 0.34 | 115.38 |

Hardware output matched all sampled channels against the RPU-enabled reference on each clip. P8.1 and P8.4 were also tested separately for HDR-to-SDR playback, pause, seek and frame stepping (12/12 each); that P8.1 playback test used [dovi_tool's regular.mkv](https://github.com/quietvoid/dovi_tool/blob/main/assets/hevc_tests/regular.mkv). The Glass Blowing numeric fixtures were short remuxes of the complete initial packets from [Chromium media test data](https://chromium.googlesource.com/chromium/src/+/b18d1379d18fdd7a4fcd39f32104314b2452d2e0/media/test/data/README.md#7). They are not bundled with the application.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\validate_hdr10_frame.ps1 -Clip 'D:\media\dv-p81.mp4' -HardwareOnly
```

Still unverified: Profile 7 MEL/FEL reconstruction, sustained P5 playback and visual validation on a calibrated HDR display. Output is SDR, HDR10 PQ or scRGB as configured, not native Dolby Vision signaling.
