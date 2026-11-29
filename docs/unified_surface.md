# Unified surface (single swap chain)

`VCS_UNIFIED_GRID=1` switches the Grid view from per-tile D3D11 swap chains to
one `UnifiedGridView` window with a single swap chain.

## What works today

- One `D3D11Compositor` pass draws every tile into the swap chain with per-tile
  letterboxed viewports (`composeGrid`).
- Per-tile wheel zoom, left-drag pan, right-click reset, and linked/independent
  zoom following the View tab.
- File drag & drop routed to `openMediaFiles`.
- HUD labels (`A · 1280×720 · 30.00 fps`) drawn with an alpha-blended textured
  quad.
- A/B Flicker: the candidate frame replaces the reference tile while Shift is
  held or the persistent `Show Candidate in Reference` checkbox is on.
- Comparison modes (Wipe / Split / Overlay / Blink / Difference) composed into
  the target cell.
- D3D11VA hardware frames are converted by `ID3D11VideoProcessor` into BGRA
  textures and sampled directly; hardware tiles no longer request CPU previews.
  Software/HDR tiles still use CPU previews.

## Performance (2 / 4 sources, 10 s)

| Mode | CPU (% of one core) | Working set | FPS label |
|---|---|---|---|
| Per-tile | 30.6% / 24.2% | 201 / 367 MB | 55.0 (sum of tiles) |
| Unified, hardware frames | 29.8% / 16.1% | 218 / 395 MB | 50.0 (single surface) |

## Why it is not the default yet

A trial (`VCS_UNIFIED_GRID` default-on) was run against the validation suite:

- `validate_ui_smoke`: 9/10
- `validate_eight_sources`: 5/7
- `validate_ab_edge_cases`: aborted (Reference tile preview region not found)
- `validate_hdr_tonemap`: 24/33
- `validate_export`: 30/30 (unaffected)

The failures are because the UI Automation/accessibility model addresses
per-tile widgets (tile regions, per-tile readouts/labels). A single native
surface has no per-tile accessible children, so tile-level checks and
assistive access break.

## Path to defaulting

1. Expose per-tile accessible regions (custom `QAccessibleInterface` or real
   per-tile child windows with names, geometry and readout text).
2. Surface per-tile decoder/status labels inside the unified HUD.
3. Add HDR10/scRGB swap-chain support to the unified surface.
4. Re-run the full validation suite with the unified path enabled.

### Attempt: custom QAccessibleInterface

A second attempt registered a `QAccessibleWidget` subclass for `UnifiedGridView`
with virtual per-tile children (`QAccessible::Pane` and, after that failed,
`QAccessible::ListItem`). UIA queries for names starting with `A  ` only
returned the media-panel list items; the virtual children never appeared.
Whether the factory is bypassed by Qt's built-in widget interface or the
Windows bridge only materializes children for native elements is unresolved.
The experiment was reverted.

Practical options remaining:

1. Give each tile a real native child window that only serves as an
   accessibility surface (historical layered/child overlays caused
   `0xC0000409`/`0xC0000374`, so this needs careful isolation and stress
   testing).
2. Keep the per-tile `VideoGrid` as the accessible/UI-Automation surface and
   use the unified compositor only as an internal optimisation behind it
   (compose once, then blit regions into per-tile swap chains).
3. Adjust the validation scripts to accept name-based tile discovery and make
   the unified surface default once the automation model is updated. This is a
   test-model change, not a product change, and should be reviewed explicitly.

## Hybrid slice: tile presents a region of a shared composition

Route 2 is now bootstrapped: `D3D11VideoWidget::setCompositionView(view,
normalizedRect)` presents a sub-rectangle of an externally composed texture
using a dedicated shader and constant-buffer rect. A test builds an 8×4
red/green texture, shows the left half through a tile (red) and then the right
half (green), verifying 3/3 (`composition_view`). This keeps per-tile windows
(and therefore the existing accessibility model) while allowing one compositor
to produce the pixels.

### Attempt: transparent QFrame proxies

A first attempt created eight transparent, mouse-transparent `QFrame` children
positioned over each tile cell and set their accessible names. They did **not**
appear in the UI Automation tree (queries for `ClassName == "QFrame"` returned
nothing, even with the visibility condition removed). The likely reasons are
that non-native child widgets do not surface through the native D3D host window,
and/or Qt skips transparent mouse-transparent widgets in accessibility. The
experiment was reverted; the next attempt should either use real native child
windows (which risks the compositing/layering problems seen in earlier overlay
work) or a custom `QAccessibleInterface` registered for `UnifiedGridView`.
