# VideoCompare Studio Architecture

## 1. Product scope

A Windows desktop application for comparing up to eight synchronized videos. Primary use cases include general video review and image/video algorithm evaluation (SR, VSR, JDD, ISP and related pipelines).

The application must distinguish three things:

1. **Source decode** — the original media signal and its timestamps/metadata.
2. **Interactive preview** — a bounded, responsive view that may use a lower-resolution preview or proxy when clearly identified.
3. **Technical comparison/export** — deterministic, high-precision processing that must not silently use a lossy preview proxy.

## 2. Implemented source layout

```text
src/
├── app/       MainWindow and application orchestration
├── ui/        Media panel, video grid/tiles, timeline, Inspector
├── media/     FFmpeg probing, decode planning, decoder sessions, frame types
├── sync/      Master clock and PTS mapping
├── render/    D3D11 context, per-tile presentation, view transforms
└── compare/   ROI mapping and preview comparison composition

planned, not yet implemented:
├── export/    Deterministic offline composition and encoding
└── project/   Session serialization and project management
```

## 3. Runtime ownership graph

```text
Qt GUI thread
  MainWindow
   ├── MediaPanel
   ├── VideoGrid (1–8 visible tiles)
   ├── TimelineWidget
   └── InspectorPanel

MainWindow / session coordinator
  ├── MasterClock
  ├── DecoderSession A ... H
  │    ├── FFmpeg format/codec contexts
  │    ├── demux/decode worker
  │    └── bounded decoded-frame queue
  ├── per-source start PTS / requested frame state
  └── CompareEngine (selected pair preview)

D3D11Context
  ├── shared D3D11 device/context
  └── per-tile D3D11VideoWidget presentation (current implementation)
```

The current MainWindow is the coordinator. As the codebase matures, consider extracting `SessionManager`, `SyncEngine` and `RenderEngine` interfaces, but do not perform a broad refactor before the current baseline builds and tests.

## 4. Threading and resource rules

- Qt widgets and user interaction run on the GUI thread.
- Media probing runs asynchronously.
- Each decoder session owns its FFmpeg worker and bounded output queue.
- Decoder workers must not call QWidget methods.
- D3D11 immediate-context access shared with FFmpeg D3D11VA must use the established lock/callback discipline.
- Use RAII for `AVFormatContext`, `AVCodecContext`, `AVPacket`, `AVFrame`, D3D11 COM interfaces and worker shutdown.
- Stop/join decoder workers before destroying the shared D3D11 device/context.
- Queue sizes and preview memory must remain bounded across eight sources.

## 5. Adaptive decode policy

Target policy:

1. Probe codec/profile, dimensions, pixel format, bit depth, chroma subsampling and color metadata.
2. Attempt D3D11VA only if the active adapter and decoder support the exact stream profile.
3. Validate the actual hardware pixel format offered during FFmpeg negotiation.
4. Fall back to software decode if the hardware path is unavailable or incorrect.
5. If software decode cannot meet the interactive budget, offer a preview proxy.
6. Preserve the original decode/source path for technical comparison; proxies are preview-only.

The current code contains initial hardware/software selection logic. It must be tested against real GPUs and source clips before this policy is considered complete.

## 6. Synchronization

The master clock is the session timeline. Each source retains its own time base, decoded PTS and resolved start PTS. The current mapping is:

```text
sourceTargetPtsUs[i] = sourceStartPtsUs[i] + masterTimeUs
```

Frame selection must use presentation timestamps, not `frame_index++` or nominal FPS. See `docs/sync_engine.md`.

## 7. Rendering and comparison

Current rendering:
- Native D3D11VA frames are presented through a D3D11 video-processor path where supported.
- Software frames can be converted to a bounded BGRA preview and uploaded to a D3D11 texture.
- Each tile currently owns its own swap chain.
- The selected reference/candidate pair can request optional CPU previews for comparison composition.

Target rendering:
- A centralized D3D11 compositor with explicit color-managed intermediate surfaces.
- Shared layout/ROI transforms for all tiles and compare modes.
- No CPU readback in ordinary playback.
- Full-resolution ROI and technical difference paths that preserve precision.

## 8. Color management

Color management is not complete in the current source snapshot. The Inspector is a preference and metadata UI only. The intended implementation is described in `docs/hdr_pipeline.md` and `docs/hdr_color_pipeline.md`.

## 9. Current phase boundary

Phase 3 code exists for multi-source orchestration, source start-frame offsets, view transforms, selected-pair comparison modes and A/B Flicker. The next phase is not another broad UI rewrite: it is **Windows build verification, real-media validation, correctness fixes and then the missing high-precision/HDR/export subsystems**.
