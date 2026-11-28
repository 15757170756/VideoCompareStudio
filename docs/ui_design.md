# UI Design and Interaction Specification

## 1. Main window layout

The target workspace is a Windows desktop window with three primary regions:

1. **Media panel (left)** — source list, add/remove/reorder and source state.
2. **Video workspace (center)** — adaptive grid for the selected 1–8 sources (default 2, up to eight tiles A–H). Video files can be dropped directly onto a tile.
3. **Inspector (right)** — Sync, Compare and Color tabs.
4. **Timeline / transport (bottom)** — master play/pause, seek, frame step, session time and playback status.

The current implementation uses Qt6 Widgets and QSplitter-based layout. Verify resizing, minimum sizes, DPI scaling and keyboard focus on Windows.

## 2. Video tiles

Each tile should show:
- source letter A–H;
- filename;
- resolution, frame rate, codec, pixel format and bit depth;
- VFR/HDR indicators when detected;
- decoder path (D3D11VA/software/proxy) and warning state;
- current PTS/frame index where diagnostics are enabled.

Mouse interaction:
- wheel: zoom around a predictable anchor (current implementation uses normalized scale/pan; improve anchor behavior if required);
- left drag while zoomed: pan;
- right click: reset that tile;
- linked-view option: propagate zoom/pan to all tiles;
- unlinked-view option: allow each tile to be aligned independently.

## 3. Sync tab

Per source A–H:
- enable/disable source;
- start frame (display-order frame ordinal);
- optional time offset (microseconds or a human-readable timecode, with one canonical internal unit);
- current frame/PTS diagnostics;
- seek/apply state and error/out-of-range state.

Apply start frames should pause/gate playback, issue all requests, wait for completion or explicit failure, then establish the master-clock zero. Do not silently treat a failed seek as frame zero.

## 4. Compare tab

Controls:
- Reference source selector;
- Candidate source selector;
- mode: Grid / Split / Wipe / Overlay / Blink / Difference;
- Wipe position;
- Overlay opacity;
- Difference gain/threshold/visualization when implemented;
- A/B Flicker enable checkbox.

### A/B Flicker

- Select A as Reference and B as Candidate.
- Hold Shift: temporarily show B in A's tile.
- Release Shift: restore A.
- B's own tile remains visible and continues playing.
- The swap must not seek or restart a decoder.
- When independent ROI is enabled, the Reference tile temporarily adopts Candidate's transform and restores its own transform on release.
- Reset the swap on app deactivation / Alt+Tab.
- Do not trigger while the user is editing text or numeric values. Review other interactive controls such as sliders and combo boxes.

## 5. Color tab

The current Color tab is a preference/metadata UI, not a complete color pipeline. It must show distinct states:
- detected;
- parsed;
- applied;
- fallback;
- unsupported/unknown.

Never use a generic “HDR supported” label when only a transfer tag was detected. See `hdr_pipeline.md`.

## 6. Status and errors

Use non-modal status for routine events and clear per-source diagnostics for decode errors. Modal dialogs should be reserved for blocking user decisions. Do not overwrite a useful error message every 8 ms with a generic playback status.

## 7. Accessibility and usability

- All key actions must be discoverable via tooltips/help.
- Provide a way to disable Shift A/B Flicker.
- Ensure key state resets when the app loses focus.
- Avoid stealing Shift while the user edits controls.
- Support keyboard navigation and high-DPI scaling.
- Keep UI thread work bounded; rendering and decoding must not block widget interaction.
