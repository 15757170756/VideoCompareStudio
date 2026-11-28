# Architecture and Engineering Decisions

> Record decisions that constrain future implementation. Change a decision only with an explicit rationale, migration impact and test plan.

## D-001 — Product target

- Windows desktop, x64.
- C++20, Qt 6 Widgets, CMake, MSVC 2022.
- FFmpeg for demux/decode/encode.
- Direct3D 11 for GPU presentation and future composition.
- Portable folder distribution; no installer required for the first release.

## D-002 — Eight-source workspace

- Maximum of eight video sources.
- Default layout is 2 rows × 4 columns.
- Each source owns an independent decoder session and bounded frame queue.
- The GUI must remain responsive during probing, decoding, proxy generation and export.

## D-003 — Time synchronization source of truth

- Use decoded presentation timestamps and each stream's exact rational `time_base`.
- Never use nominal/average FPS as the synchronization clock.
- One master clock controls session time.
- Per-source start PTS and user offset map master time to source time.
- VFR and B-frame streams must be handled in display order.

## D-004 — Independent start frame

- User-entered start frame means display-order frame ordinal, not packet number and not `frame / avg_fps`.
- The current implementation scans decoded frames from source origin to find the requested ordinal.
- A future frame index cache may accelerate seeking but must not weaken VFR correctness.

## D-005 — Adaptive decoding

- Prefer D3D11VA only after validating actual stream/GPU compatibility during decoder initialization and pixel-format negotiation.
- Fall back to software decode when hardware decode cannot correctly handle the stream.
- Offer proxy preview when decode cost exceeds the interactive budget.
- Proxy content must be clearly identified and must never silently feed source-accurate Difference or metrics.

## D-006 — GPU ownership

- Share a D3D11 device/context between FFmpeg D3D11VA and the renderer where supported.
- Keep explicit synchronization around shared immediate-context use.
- Use COM `ComPtr` and RAII for FFmpeg/D3D11 resources.
- Do not introduce CPU readback in the ordinary Grid playback path.
- Current per-tile swap chains are an incremental implementation; a central compositor remains a later optimization.

## D-007 — Preview vs analysis

- Interactive preview and technical analysis are separate pipelines.
- Preserve the original decoded frame and source pixel format for analysis.
- Do not use 1280×720 preview frames or proxies for pixel-accurate metrics.
- State the color transform and comparison domain in the UI and exported metadata.

## D-008 — Compare modes

- The user explicitly selects Reference and Candidate sources.
- Grid, Split, Wipe, Overlay, Blink and Difference are compare presentation modes.
- Difference must declare whether it is display-referred, linear-light or perceptual-domain.
- Current implementation is only preview-space BGRA difference; it is not a validated technical metric.

## D-009 — A/B Flicker

- Hold Shift: show Candidate's latest synchronized decoded frame inside the Reference tile.
- Release Shift: restore Reference.
- Candidate's own tile remains visible.
- Reuse decoded-frame references; do not seek, pause, restart or re-decode to switch.
- Independent ROI: Reference temporarily adopts Candidate's transform and restores its own transform on release.
- Reset temporary swap on application/window deactivation.

## D-010 — HDR color management

- HDR is a release-critical feature, not a cosmetic UI preference.
- Evaluate a pinned libplacebo build with D3D11 support as the primary rendering/color-management engine.
- Keep per-frame dynamic metadata associated with the decoded/reordered frame.
- Explicitly distinguish detected, parsed, applied and fallback metadata states.
- Dolby Vision and HDR Vivid support must be profile/version-specific and validated; never claim support from metadata detection alone.
- Separate display comparison from technical comparison before tone mapping.

## D-011 — Model-assisted development workflow

- DeepSeek Harness is the primary local coding agent for this handoff.
- Use DeepSeek V4.1 Flash for routine implementation and test repair.
- Escalate difficult concurrency, D3D11, FFmpeg timestamp and HDR issues to a stronger model only after capturing a minimal reproduction and logs.
- Start with one agent; avoid parallel agents editing the same subsystem.
- Keep durable state in this repository, not only in chat context.
- No feature is complete until its acceptance criteria are met and recorded.
