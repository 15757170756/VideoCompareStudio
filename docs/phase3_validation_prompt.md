# Windows Build and Runtime Validation — Phase 3 + A/B Flicker

Use this checklist after reading `AGENTS.md`, `PROJECT_STATUS.md`, `TASKS.md`, `BUGS.md`, `DECISIONS.md` and the relevant design documents.

## 1. Build baseline

```powershell
./scripts/doctor.ps1
./scripts/configure.ps1 -Qt6Dir $env:Qt6_DIR -FfmpegRoot $env:FFMPEG_ROOT
./scripts/build.ps1 -Configuration Release
```

Capture dependency versions, configure/build/test exit codes and the first failure. Do not claim a clean build if the command did not run.

## 2. Basic media set

Use local files including:
- 23.976 / 24 / 25 / 29.97 / 30 / 50 / 59.94 / 60 fps;
- one VFR phone clip;
- one B-frame-heavy H.264 or HEVC clip;
- one HEVC 10-bit 4:2:2 PQ Canon R6 clip;
- one SDR BT.709 clip;
- one HDR10 or HLG clip.

## 3. Multi-source tests

1. Load 2, then 4, then 8 sources.
2. Apply different start frame indices to each source.
3. Play/pause/seek/step repeatedly.
4. Verify the source PTS selected for each master target.
5. Test different frame rates, VFR, B-frames, non-zero stream start PTS and unequal durations.
6. Rapidly seek while decoding; ensure stale queued frames are discarded.
7. Test one source reaching EOF while others continue.
8. Monitor CPU, RAM, GPU, VRAM, queue depth, frame lateness and dropped frames.

## 4. View and comparison tests

1. Toggle linked and independent zoom/pan.
2. Align the same face/text/feature manually across sources.
3. Verify Split, Wipe, Overlay and Blink while playing and paused.
4. Confirm only selected compare sources request optional CPU previews.
5. Verify Difference labels its current 8-bit preview-space limitations.

## 5. A/B Flicker manual validation

1. Load at least two sources and select A as Reference and B as Candidate in the Compare tab.
2. Start synchronized playback; hold Shift and verify A's tile shows B's latest selected frame.
3. Release Shift and verify A's own frame returns immediately.
4. Verify B's tile remains visible and continues playing.
5. Confirm no seek, pause or decoder restart occurs on Shift press/release.
6. Repeat while paused and while stepping.
7. Repeat with mixed frame rates and different start-frame offsets.
8. Change Reference/Candidate while Shift is held; verify the previous Reference is restored and the new pair becomes active.
9. Alt+Tab or minimize while Shift is held; verify Reference is restored.
10. Disable A/B Flicker; verify Shift no longer swaps the display.
11. With Link off, give A and B different ROI transforms. Hold Shift and verify B's ROI appears in A's tile; release and verify A's original ROI returns.
12. Test Shift while each Inspector control has focus, especially combo boxes and sliders.

## 6. HDR tests

Do not claim HDR support until the dedicated pipeline is integrated and tested on at least one HDR display and one SDR display with known reference clips. Use the full matrix in `docs/hdr_color_pipeline.md`.

## 7. Evidence required

For each test record:
- build/commit and dependency versions;
- source media identity and ffprobe summary;
- expected and actual behavior;
- master target time, source target PTS and displayed PTS;
- decoder path and GPU;
- CPU/GPU/VRAM and queue metrics where relevant;
- logs or screenshots for failures.
