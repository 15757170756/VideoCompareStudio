# Acceptance Criteria — Current Product Scope

This document defines what must be demonstrated before a feature can be called complete. Source presence alone is not acceptance.

## A. Application and source management

- Windows 10/11 x64 Release build starts without development-only DLL paths.
- User can load, remove and reload 1–8 video sources.
- Workspace shows the selected 1–8 sources (default 2); the layout expands from 1×1 up to 2×4 as the count grows.
- Invalid media produces a useful per-source error without crashing the session.
- Probing and decoding do not block the UI thread.

## B. Playback and synchronization

- Each source has its own decoder and timestamp/time base.
- Master clock controls all sources.
- Synchronization uses decoded presentation timestamps, not average FPS.
- Per-source start frame means display-order frame ordinal after B-frame reordering.
- Global seek and frame stepping have documented mixed-FPS behavior.
- Rapid seeks supersede old requests; stale frames cannot appear after the newer seek completes.
- EOF on one source does not deadlock or permanently stall the session.
- PTS diagnostics can be enabled for each source.

## C. View controls and A/B Flicker

- Linked zoom/pan applies a consistent transform to all loaded tiles.
- Independent zoom/pan allows each source to align the same face/text/feature manually.
- Reset restores a predictable full-frame view.
- Select Reference and Candidate sources.
- Hold Shift: Candidate appears in Reference tile; release: Reference returns.
- Candidate's own tile remains visible and keeps playing.
- A/B does not seek, pause or restart decoders.
- A/B uses the Candidate frame selected for the current master-clock target.
- A/B resets on application deactivation and works after seek, step and pair change.
- With independent transforms, Candidate ROI is shown during A/B and Reference ROI is restored after release.

## D. Comparison modes

- Grid, Split, Wipe, Overlay and Blink work with selected Reference/Candidate.
- Compare preview does not force all eight streams through CPU readback.
- Difference identifies its comparison domain and scaling/transform policy.
- Technical Difference does not use proxies or 1280×720 preview frames.
- HDR technical Difference operates in a documented common high-precision linear/perceptual domain.

## E. Decode policy

- D3D11VA is selected only when the exact stream profile/bit depth/chroma format is supported by the active GPU and FFmpeg build.
- Failed hardware negotiation falls back cleanly to software decode.
- Proxy preview is explicitly identified and mapped to original source time.
- Original source decode remains available for technical analysis.
- Canon R6 HEVC 10-bit 4:2:2 PQ clips retain correct timing and color metadata.

## F. HDR color management

- SDR BT.709 range/matrix handling is correct.
- HDR10 PQ and HLG are rendered correctly to both HDR and SDR displays.
- HDR10+ dynamic metadata is associated with the displayed decoded frame after reordering and seeking.
- Dolby Vision profile is identified and the applied/fallback state is explicit for P5, P8.1, P8.4 and P7.
- HDR Vivid CUVA 005.1 is only marked applied after actual processing is verified.
- No PQ/HLG signal is simply clamped to BGRA8.
- All comparison tiles use a consistent output target while preserving per-source input interpretation.

## G. Export and session workflow

- Comparison export is deterministic and independent of real-time preview drops.
- Output layout, dimensions, frame rate, codec, bit depth and color metadata are explicit.
- Export supports progress, cancellation and error reporting.
- Session save/load restores media references, offsets, start frames, compare pair/mode and ROI transforms.

## H. Release packaging

- Portable folder includes all required Qt runtime/plugins and FFmpeg DLLs.
- A clean-machine test passes without Qt/FFmpeg development tools on PATH.
- Third-party license notices are reviewed and included as required.
- Known limitations and supported formats are documented.
