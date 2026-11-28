# Synchronization Engine Design

## 1. Goals

Synchronize up to eight independent video sources while preserving each source's native frame cadence. The engine must tolerate different start timestamps, frame rates, variable frame rate (VFR), B-frame reordering, different durations, seek operations and per-source start-frame offsets.

## 2. Time domains

Each source `i` has:

- stream time base `tb_i = num/den`;
- decoded presentation timestamp `pts_i` (prefer `best_effort_timestamp`, then `pts`);
- normalized source time in microseconds;
- user-selected start frame, resolved to an actual decoded display-order PTS;
- optional manual offset in microseconds.

The master clock is expressed in seconds or integer microseconds from the session start. The current implementation maps:

```text
source_target_pts_us[i] = source_start_pts_us[i] + master_time_us
```

If a manual offset is added, define its sign unambiguously and include it in this mapping. Do not mix wall-clock time, stream-relative time and raw PTS ticks in the same variable.

## 3. Timestamp conversion

Convert using rational arithmetic:

```cpp
sourcePtsUs = av_rescale_q(pts, streamTimeBase, AVRational{1, 1'000'000});
```

Do not use `avg_frame_rate` or `r_frame_rate` to map timestamps. Those fields are metadata/estimates, not a reliable VFR clock.

Missing PTS policy:
- record that the timestamp is missing;
- use a documented fallback only when necessary for playback continuity;
- mark synthesized timestamps on the decoded frame;
- never use synthesized timing as evidence for exact technical synchronization without warning.

## 4. Display-order frame selection

The decoder may receive packets in decode order. Frame-index selection must count decoded frames after the decoder has performed reordering. The current implementation resolves start frame `N` by scanning from source origin until the Nth eligible display-order frame is decoded.

This is exact but potentially slow. A future index cache should store a mapping from display-order frame ordinal to timestamp/keyframe seek point and validate its index against the source identity (path, size, modification time, stream parameters or content hash).

## 5. Master-clock scheduling

Recommended scheduling loop:

1. Read master clock target time.
2. For each active source, convert target master time to target source time using its offset/start PTS.
3. Consume decoded frames in presentation order while frame PTS is not later than the target (subject to a documented tolerance/late-frame policy).
4. Present the newest eligible frame.
5. Keep future frames queued; do not present a frame whose mapped PTS is materially ahead of the master target.
6. Record per-source displayed PTS, target PTS, queue depth and lateness for diagnostics.

The current UI scheduler polls decoder queues. DeepSeek Harness must inspect the exact implementation and verify that it cannot display arbitrarily stale frames, skip required frames during stepping, or deadlock when one source reaches EOF.

## 6. Seek protocol

A seek must be generation-based or otherwise cancellable:

- increment a seek generation/request ID;
- pause or gate presentation;
- flush stale queued frames;
- seek to a preceding keyframe;
- flush codec buffers;
- decode forward in display order to the requested presentation target;
- discard results from older generations;
- publish the first valid frame for the new request;
- resume only when required sources have completed or reported an explicit error/out-of-range result.

Rapid seek requests must supersede earlier requests. A stale frame from an earlier request must never appear after the newer request is acknowledged.

## 7. Frame stepping

Step forward/backward means one decoded display-order frame per active source, not one common nominal-FPS duration. With mixed frame rates, the resulting source timestamps can differ. The UI must make this behavior clear and retain the selected reference source as the session-time anchor where that policy is used.

Reverse stepping may require a frame cache or decode-from-keyframe strategy; do not assume a decoder can step backward natively.

## 8. A/B Flicker timing

A/B Flicker must use the Candidate frame selected for the current master-clock target. It should be a presentation-source substitution only:

- no decoder seek;
- no pause/restart;
- no packet re-read;
- no full-frame CPU copy;
- no change to the master clock.

For mixed frame rates, Candidate naturally contributes the newest eligible frame for the same master target. Expose frame PTS/time diagnostics so stale-frame issues can be distinguished from genuine model differences.

## 9. Required tests

- CFR 24/25/30/50/60 fps pairs;
- mixed FPS pairs;
- VFR clips with known presentation timestamps;
- B-frame-heavy H.264/HEVC;
- non-zero and negative stream start timestamps;
- missing PTS / synthesized timestamp case;
- unequal durations and EOF;
- rapid seek supersession;
- frame step forward/back;
- per-source start frame offsets;
- Shift A/B while playing, paused and stepping;
- A/B after seek and after source pair change.

Every synchronization test should log the master target time, source target PTS, displayed PTS, frame ordinal (when known) and lateness.
