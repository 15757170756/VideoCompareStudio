# Phase 3 — 8-Source Synchronized Comparison Workspace

## User-visible behavior

### 1. Eight independent decoders, one master timeline
Each loaded source owns a `DecoderSession` worker. The UI owns one `MasterClock`.
For source i:

`sourceTargetPtsUs[i] = sourceStartPtsUs[i] + masterTimeUs`

Frames are selected using decoded display timestamps (`best_effort_timestamp` / stream time_base), not `frame_index++` and not nominal FPS.

### 2. Independent start frame for every source
The Sync tab provides an integer `Start frame` for A–H. `Apply start frames`:
1. Pauses the master clock and all decoders.
2. Issues `seekToFrameIndex(N)` to each source.
3. Each decoder seeks to source origin, flushes decoder state, and decodes in display order until the requested frame ordinal is reached.
4. The actual PTS of the selected frame becomes that source's `sourceStartPtsUs`.
5. Playback remains blocked until all start-frame seeks finish or report an out-of-range/error state.
6. Pressing Play starts all sessions against the same master-clock zero.

This scans from source origin and is intentionally exact for VFR / B-frame streams. It may be slow for a very large frame number. A persistent PTS index cache is a future optimization, not a correctness shortcut.

### 3. Per-source frame-rate behavior
Each source keeps its own native frame cadence. The master clock advances in wall-clock seconds. At each UI tick, each decoder supplies the newest frame whose mapped source PTS is not later than its target PTS. A 30 fps source therefore updates less often than a 60 fps source without being forced to duplicate or invent frame timestamps.

### 4. Frame stepping
Step forward/back pauses all sources and requests one display-order frame step from each source that currently has a displayed frame. The selected reference source anchors the master timeline after the step. This is a per-source frame step; with mixed frame rates, the resulting source PTS values are not expected to be identical.

### 5. Linked and independent view transforms
Each tile stores its own `ViewTransform { scale, panX, panY }`.
- Mouse wheel: zoom the tile under the pointer.
- Left drag while zoomed: pan that tile.
- Right click: reset that tile.
- `Link zoom and pan across all sources` on: the same normalized transform is broadcast to all tiles.
- Link off: each tile remains independently zoomable/pannable so the user can align a face, text region, or other feature manually.
- Re-enabling Link applies the most recently changed transform to all sources.
- Compare modes apply the reference tile's and candidate tile's transforms independently before composing, so the user can turn Link off and manually pan each source until the same face / text / feature is aligned.

Zoom/pan is applied to the D3D11 video-processor source rectangle for native hardware frames and to the preview-image crop for software/comparison images.

### 6. Comparison modes
The Compare tab selects a reference and candidate source. The candidate tile becomes the comparison canvas:
- Grid: ordinary view with the currently selected 1–8 sources (default 2).
- Split: reference/candidate side by side.
- Wipe: horizontal reveal with draggable slider.
- Overlay: alpha blend.
- Blink: 500 ms A/B alternation.
- Difference: amplified absolute RGB difference.

To avoid forcing CPU readback on all eight streams, only the selected reference and candidate are asked to produce optional 1280x720 CPU preview images. For hardware-decoded streams this uses an explicit D3D11 surface transfer only while a CPU preview comparison mode is active. Ordinary Grid playback retains the direct D3D11 presentation path.

**Important accuracy boundary:** current Difference is a display-preview difference on 8-bit BGRA preview images. It is not a source-pixel metric, not a linear-light HDR difference, and not suitable for PSNR/SSIM claims. A future GPU comparison engine must operate in a common high-precision working space.

### 7. HDR / Color tab
The Color tab now exposes:
- output preference: Auto / SDR BT.709 / HDR scRGB FP16 / HDR10 PQ
- tone-map preference: Auto / BT.2390 / BT.2446 A / Hable / Mobius
- target peak luminance
- per-source static input signal summary: HDR/SDR flag, transfer characteristic, primaries, bit depth and chroma subsampling

These controls are UI/settings hooks only. The preview applies a fixed libplacebo
BT.2390 SDR BT.709 tone map for PQ/HLG sources, but the controls do not change
it, and Dolby Vision RPU / HDR10+ / CUVA metadata is not processed. The separate
`docs/hdr_color_pipeline.md` requirement remains authoritative.

## Current performance architecture and limits

- Eight independent `DecoderSession` workers are supported.
- Decoded queue depth is reduced to three frames per source to limit pinned D3D11VA surfaces and RAM.
- Selected comparison pair may create CPU preview frames; this is intentionally opt-in.
- Current design still has per-tile swap chains. A single shared D3D11 compositor remains a performance optimization for a later pass.
- Eight simultaneous 4K60 software-decoded HEVC 4:2:2 streams are not promised to be real-time. Use proxies for interactive preview; original frames remain the analysis source.

## Validation checklist

1. Load 8 clips with different frame rates (24/25/30/50/60/120).
2. Set distinct start frames A–H, including a large index and a VFR clip.
3. Apply start frames; verify each displayed frame ordinal and PTS.
4. Start playback; verify all sources begin on the same master-clock event.
5. Pause/resume 100 times; verify no cumulative PTS drift.
6. Seek global timeline to random positions; verify source target PTS = start PTS + master time.
7. Step forward/back; verify each source moves exactly one display-order frame.
8. Toggle linked zoom; zoom/pan on A and verify all tiles share transform.
9. Disable link; independently align faces in A–H; verify transforms remain independent.
10. Test Split/Wipe/Overlay/Blink/Difference using SDR software-decoded samples.
11. Test compare mode with hardware-decoded sources; verify CPU preview is generated only for the selected pair and direct path resumes in Grid mode.
12. Monitor CPU, RAM, GPU, VRAM and dropped frames during 8-source 1080p60 and mixed 4K tests.


## 8. A/B Flicker Comparison (hold Shift)

The Compare tab's Reference and Candidate selectors define the A/B pair. With
`A/B Flicker` enabled (default), holding Shift temporarily displays the current
Candidate frame inside the Reference tile. Releasing Shift restores the original
Reference frame. The Candidate tile remains visible and continues playing.

Implementation details:
- Shift press/release is observed through a QApplication-level event filter, so
  it works regardless of which video tile currently has focus.
- The application does not seek, pause, re-decode, or copy the Candidate frame.
  VideoGrid retains the latest DecodedFramePtr for every source and temporarily
  routes the Candidate frame to the Reference tile.
- Both sources continue following the same MasterClock and their own
  `sourceStartPtsUs + masterTimeUs` offsets.
- If the application loses activation (Alt+Tab), the temporary swap is cleared
  even if the Shift release event is delivered to another application.
- The shortcut is ignored while a QLineEdit or numeric spin-box editor has
  keyboard focus, avoiding accidental flicker while editing values.
- A/B Flicker takes precedence over a Wipe/Overlay preview in the Reference tile
  while Shift is held. Releasing Shift restores the normal tile/comparison output.
- The toggle can be disabled from the Compare tab.

Manual validation:
1. Load at least two sources and select A as Reference and B as Candidate.
2. Start synchronized playback.
3. Hold and release Shift repeatedly; verify only the Reference tile alternates
   between A and B while the Candidate tile continues playing normally.
4. Repeat while paused and while stepping frames.
5. Repeat with different frame rates and independent start-frame offsets.
6. Change the Reference/Candidate pair while Shift is held; verify the previous
   Reference tile is restored and the new pair becomes active.
7. Alt+Tab while Shift is held; verify the Reference tile is restored.
8. Disable A/B Flicker; verify Shift no longer changes the displayed source.
