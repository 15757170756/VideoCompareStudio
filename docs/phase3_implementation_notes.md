# Phase 3 implementation notes

## Implemented in this source package

### Multi-source playback
- MainWindow owns eight DecoderSession instances and one MasterClock.
- Each loaded source starts an independent decoder worker.
- Per-source start frame is an exact display-order ordinal. The decoder seeks to source origin and scans decoded AVFrames after B-frame reorder until the requested ordinal is reached.
- The selected frame PTS becomes `sourceStartPtsUs[i]`.
- During playback the scheduler requests `sourceStartPtsUs[i] + masterTimeUs`.
- Global seek is mapped independently to each source.
- Frame step requests one decoded display-order frame from each active source. The reference source anchors the master timeline.

### View controls
- Each D3D11VideoWidget stores its own normalized scale/pan.
- Linked mode broadcasts the changed transform to all eight tiles.
- Unlinked mode retains each tile's transform independently.
- Wheel zoom, drag pan and right-click reset are implemented.
- Hardware frames use D3D11 Video Processor source cropping; software frames use preview-image cropping.
- Compare modes crop reference and candidate independently before composition, so the user can manually align the same feature in unlinked mode.
- Current software/compare previews are capped at 1280×720. Zoom works, but a 4K software-decoded source can be upscaled from this preview; full-resolution on-demand ROI upload is still required for pixel-level inspection. Native D3D11VA frames retain their full decoded resolution.

### Compare modes
- Split, Wipe, Overlay, Blink and Difference are implemented for the selected reference/candidate pair.
- A/B Flicker is implemented: holding Shift temporarily routes the Candidate's latest decoded frame into the Reference tile; releasing Shift restores the Reference. It uses the existing decoded-frame references and does not seek or re-decode.
- Only those two decoders request optional low-resolution CPU previews.
- Hardware preview readback is opt-in; Grid mode retains direct D3D11VA presentation.
- Wipe and opacity controls update the composition without seeking/restarting the decoders.

### HDR inspector
- Output preference, tone-map preference and target peak controls are present.
- MainWindow stores the selected preferences.
- The input table reports static HDR/SDR, transfer, primaries, bit depth and chroma summary.
- 2026-11-29: the **preview** is now a fixed libplacebo BT.2390 SDR BT.709 tone map for PQ/HLG sources (`src/media/hdr_tonemapper.*`). The controls above remain preferences and do not change it.

## Not yet complete / must not be represented as complete
- Windows/MSVC build and real 8-stream runtime validation have not been performed in this authoring environment.
- The HDR inspector controls do not drive the fixed SDR tone map. Dolby Vision RPUs, HDR10+, CUVA/HDR Vivid, HDR/scRGB output and libplacebo D3D11 zero-copy remain open (`hdr_color_pipeline.md`, TASKS P4).
- Current CPU Difference is an amplified 8-bit BGRA preview difference, not a high-precision source-domain / linear-light / HDR metric.
- Software-decoded 4K ROI zoom currently uses the 1280×720 preview; it is not a full-resolution pixel inspector.
- Per-tile D3D11 swapchains remain. A centralized D3D11 compositor is not yet implemented.
- 8-way 4K60 HEVC 4:2:2 software decode is not guaranteed to be real-time. Use proxies for preview.
- 4K60 HLG preview (software decode + libplacebo tone map) runs below real time (~0.4× in the app, FFmpeg reference 45 fps); see BUGS LIM-013.
- Large frame-index selection scans from source origin. A cached frame-index/PTS index is a future optimization.
- No audio synchronization/mixing is implemented.

## Windows validation order
1. Compile Release and run all CTest tests.
2. Load two clips with different frame rates; test per-source start frames and master-time mapping.
3. Load eight clips and test pause/resume/seek/step.
4. Test VFR and B-frame frame-index selection against known frame/PTS markers.
5. Test linked and independent zoom/pan, including face alignment in Wipe/Overlay.
6. Test CPU preview readback in compare mode and confirm it is disabled in Grid mode.
7. Profile 8×1080p60, 4×4K60 and mixed 4:2:2/HDR sessions.
8. Validate HDR: the SDR tone map is checked against the libplacebo CLI reference; HDR display output and the full P4 acceptance matrix are still open.
