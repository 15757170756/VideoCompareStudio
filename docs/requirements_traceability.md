# Requirements-to-Code Traceability

This table helps an agent locate the existing implementation before changing it. It is not a statement that the feature is runtime-verified.

| Requirement | Current source entry points | Current state / next check |
|---|---|---|
| Application startup / D3D11 init | `src/main.cpp`, `src/render/d3d11_context.*` | Build and launch on Windows |
| Media probing | `src/media/media_probe.*`, `src/media/media_types.h` | Validate stream metadata and error paths |
| Decode planning | `src/media/decode_planner.*` | Verify exact GPU/profile/chroma capability policy |
| FFmpeg decoder worker | `src/media/decoder_session.*` | Audit locking, cancellation, queue bounds, seek generations |
| Eight-source ownership | `src/app/main_window.h`, `src/app/main_window.cpp` | Runtime stress test with 8 sources |
| Master clock | `src/sync/master_clock.*` | Unit test exists; validate UI scheduler integration |
| PTS mapping | `src/sync/pts_mapper.*`, `src/media/decoder_session.cpp` | Test VFR, B-frames, missing PTS and non-zero start times |
| Start-frame selection | `DecoderSession::seekToFrameIndex`, `MainWindow::applyStartFrames` | Exact display-order scan exists; large seek is slow |
| Frame stepping | `MainWindow::updateTimeline`, decoder commands | Validate forward/back and mixed FPS |
| Adaptive 1–8 source grid | `src/ui/video_grid.*`, `src/ui/video_tile.*`, `src/ui/media_panel.*` | UI runtime validation |
| Linked/independent ROI | `src/render/view_transform.h`, `src/render/d3d11_video_widget.*`, `src/ui/video_grid.cpp` | Validate D3D11 crop and transform callbacks |
| Shift A/B Flicker | `MainWindow::eventFilter`, `MainWindow::updateABSwapState`, `VideoGrid::setABSwapActive`, `VideoGrid::refreshTileDisplay` | Windows manual validation required |
| Split/Wipe/Overlay/Blink/Difference | `src/compare/compare_engine.*`, `MainWindow::updateComparisonPreview` | Current CPU preview path only |
| HDR inspector | `src/ui/inspector_panel.*`, `MainWindow::onHdrSettingsChanged` | UI only; no validated pixel transform |
| D3D11VA renderer | `src/render/d3d11_video_widget.*`, `src/render/d3d11_context.*` | GPU/runtime validation required |
| Proxy helper | `scripts/generate_proxy.ps1` | Manual helper only; not automatic proxy manager |
| Portable packaging | `scripts/package_portable.ps1` | Clean-machine test required |
| Comparison export | Not present | Implement under planned `src/export/` |
| Session save/load | Not present | Implement under planned `src/project/` |

## Change ownership guidance

- Synchronization changes: read `docs/sync_engine.md` first; coordinate changes across `media/`, `sync/` and `app/`.
- Rendering changes: read `docs/architecture.md` and `docs/hdr_pipeline.md`; preserve D3D11 resource ownership.
- Compare/A-B changes: read `docs/ui_design.md` and `docs/phase3_multi_source.md`; add tests for state transitions and frame freshness.
- HDR changes: read both HDR documents before modifying frame metadata or renderer formats.
