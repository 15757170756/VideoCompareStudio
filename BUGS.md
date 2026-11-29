# Known Bugs, Limitations and Risks

> This file intentionally distinguishes confirmed defects from known incomplete features and unverified risks. Do not promote a suspected issue to a confirmed bug without reproduction steps and logs.

## A. Confirmed incomplete features / limitations

| ID | Severity | Area | Current limitation | Required action |
|---|---|---|---|---|
| LIM-001 | Release blocker | HDR | Inspector controls store preferences but do not yet apply a validated pixel transform | Implement and validate the HDR pipeline |
| LIM-002 | High | Difference | Current Difference is 8-bit BGRA preview-space subtraction | Implement high-precision, domain-defined comparison |
| LIM-003 | High | ROI | Software preview path is capped at 1280×720 | Add on-demand full-resolution ROI |
| LIM-004 | Medium | Rendering | Eight separate tile swap chains are used | Profile, then consider a centralized compositor |
| LIM-005 | Medium | Seek | Exact frame-number selection scans from source origin | Add persistent frame index/PTS cache |
| LIM-006 | High | Export | Comparison video export is not implemented | Add offline export engine |
| LIM-007 | Medium | Project | Session save/load is not implemented | Add session serialization |
| LIM-008 | Medium | Audio | Audio playback, synchronization and mixing are not implemented | Define whether audio is required; implement if needed |
| LIM-009 | High | Decode | 8-way 4K60 HEVC 4:2:2 software real-time playback is not guaranteed | Profile and provide preview proxy workflow |
| LIM-010 | Medium | Proxy | Proxy generation exists as a script, not a complete automatic source manager | Add explicit proxy mapping and preview-only guardrails |
| LIM-011 | Release blocker | HDR / Dolby Vision | A DOVI Profile 8 (HLG base) file decodes but receives no RPU processing or HLG/PQ tone mapping; colours are not reference-correct | Integrate libplacebo and validate against `docs/dolby_vision_playback.md` |
| LIM-012 | High | UI / tile overlay | A live per-tile resolution/zoom readout cannot use a QLabel or tooltip: changing text or tooltips inside a tile that hosts a native D3D child intermittently crashed Qt 6.8 (`0xC0000005`, QtCore/Gui/Widgets). Even a static extra label reproduced it. A D3D texture text-overlay attempt also crashed (`0xC0000409`) and was reverted. | Render the readout with native DirectWrite/GDI inside the D3D pass, without Qt text/QLabel updates while the swap chain is live |

## B. Not yet verified on target Windows environment

| ID | Severity | Area | What is unknown | Reproduction / verification |
|---|---|---|---|---|
| UNV-001 | Critical | Build | ~~Full MSVC/Qt/FFmpeg build has not been run for this snapshot~~ | **Resolved 2026-11-28**: configure/build/CTest pass; see `PROJECT_STATUS.md` |
| UNV-002 | High | D3D11VA | Shared device/context and video processor behavior on AMD/Intel GPUs | Two sessions verified on NVIDIA RTX 4060 Ti only |
| UNV-003 | High | 8-way sync | Mixed FPS/VFR/unequal start PTS under load | Run P1.1/P1.2 matrix and log displayed PTS |
| UNV-004 | High | A/B | Shift press/release, focus loss, pair change and ROI restoration | Run A/B checklist in `docs/phase3_validation_prompt.md` |
| UNV-005 | High | R6 media | HEVC 10-bit 4:2:2 PQ playback and fallback path | Test original Canon R6 clips |
| UNV-006 | Critical | HDR | No display-reference validation on HDR/SDR monitors | Complete P4 acceptance matrix |
| UNV-007 | Medium | Packaging | Portable folder not tested on clean Windows | Run portable packaging and clean-machine test |

## B2. Fixed during the 2026-11-28 baseline build

| ID | Area | Symptom | Fix |
|---|---|---|---|
| FIX-001 | Rendering | Empty video tiles showed the default white native-window background | `D3D11VideoWidget::paintEvent` now always creates the swap chain and presents a dark clear |
| FIX-002 | UI / high DPI | On a 4K display at 200%, the inspector could push the timeline below the visible area; long labels forced the window wider than the screen | Inspector hosted in a `QScrollArea`; window sized from `QScreen::availableGeometry`; shorter A/B and start-frame captions. The tile labels keep the original single-line layout (see FIX-006). |
| FIX-003 | Build | FFmpeg 9.1 headers are not wrapped in `extern "C"`, causing unresolved mangled symbols | `pts_mapper.cpp` includes FFmpeg headers inside `extern "C"` |
| FIX-004 | Build | `av_guess_frame_rate()` takes `AVStream*` in FFmpeg 9 | `media_probe.cpp` uses a non-const stream pointer |
| FIX-005 | Build | `slots` local variable collided with the Qt keyword; `qBound<LONG>` overload ambiguity; `std::mutex` locked from a const method | Renamed local, explicit `LONG` casts, `mutable` frame mutex |
| FIX-006 | UI / Qt | Calling `QLabel::setStyleSheet` from `VideoTile::setPlaybackStatus` on the 8 ms status path crashed Qt 6.8.3 (0xC0000005 in Qt6Widgets) once a source was loaded | The decode-path label keeps the style set in its constructor and only changes its text; mode colors were dropped |
| FIX-007 | UI / Timeline | Seeking by clicking/dragging the timeline while paused did nothing: the 8 ms UI timer reset the slider value before `sliderReleased`, so the seek used the old position | `TimelineWidget` ignores `setCurrentTime` slider updates while the user holds the handle (`sliderHeld_`); groove page step increased to 5% |

FIX-006 reproduction: take the 0.3.2 `video_tile.cpp` (which re-applies a stylesheet per status branch) and load one H.264 clip. The process exits within a few seconds with APPCRASH in Qt6Widgets. Text-only updates, constant text, and removing the status call all run stably, which isolates the failure to the repeated stylesheet application. The full root cause inside Qt was not determined; the workaround is intentionally minimal.

Environment issue (not a code defect): an interrupted Visual Studio Installer operation removed the MSVC toolset and Windows SDK payloads. The Visual Studio Installer was used to re-add `VC.Tools.x86.x64` and the Windows 11 SDK. `scripts/build_ninja.cmd` documents the working build entry point.

## C. A/B Flicker edge cases to test

1. Shift press while a text field, spin box, combo box or slider has focus. Current code explicitly excludes `QLineEdit` and `QAbstractSpinBox`; other interactive controls need review.
2. Hold Shift while changing Reference/Candidate selectors.
3. Hold Shift while seeking, applying start-frame offsets or stepping.
4. Hold Shift, then Alt+Tab or minimize the app; the reference tile must restore.
5. Remove/reload a source while Shift is held.
6. Candidate reaches EOF while Reference continues.
7. Link/unlink zoom while Shift is held.
8. Candidate frame is late or unavailable for a master-clock tick; avoid presenting a stale candidate frame without status indication.

## D. Bug report template

For every confirmed defect, add:

- ID and date;
- build/commit and dependency versions;
- source files/functions involved;
- exact reproduction steps;
- expected vs actual behavior;
- relevant logs, PTS values, media metadata and GPU/decoder path;
- root cause (if known);
- fix commit and regression test.

Do not delete historical bug entries; mark them fixed with the fixing commit and test reference.
