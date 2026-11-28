# Phase 3 — Synchronization Design Notes

This is the historical Phase 3 design note. The current implementation snapshot and remaining gaps are described in `PROJECT_STATUS.md`; the detailed synchronization contract is in `sync_engine.md`.

## Current baseline mapping

The current MainWindow scheduler maps each source as:

```text
sourceTargetPtsUs[i] = sourceStartPtsUs[i] + masterTimeUs
```

`sourceStartPtsUs[i]` is resolved from the actual decoded display-order frame selected as that source's start frame. Do not assume unrelated container start timestamps share a common wall-clock origin.

## Important distinctions

- A user-selected start frame is a decoded display-order frame ordinal, not a packet index.
- PTS must be rescaled using the stream's exact rational time base.
- VFR must preserve actual timestamp intervals.
- FFmpeg decoder output is already reordered into presentation order; count/compare decoded frames, not packet order.
- A manual time offset is a separate feature and must be given an explicit sign convention and UI. Do not claim it exists merely because a PTS mapper type can represent a timeline offset.

## Scheduling requirements

- One monotonic master clock drives the session.
- Each source retains its own decode worker and bounded queue.
- Present the newest eligible frame at or before the source target time, subject to a documented late-frame policy.
- A lower-frame-rate source holds its last eligible frame between source timestamps.
- One source reaching EOF must not stall all other sources.
- A newer seek must supersede stale work and stale queued frames.

See `sync_engine.md` for the detailed algorithm and test matrix.
