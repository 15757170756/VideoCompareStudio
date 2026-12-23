# Batch scene navigation — implementation & acceptance

Updated 2026-12-22: folder comparisons are automatic. The old manual selection,
**Files per scene**, **Open selected together** and **Single folder / by name**
controls are no longer exposed. There are exactly two modes.

## Use

In the left Media panel, open **Folders** and paste a folder path at the top
(or use **Browse…**). A folder that directly contains supported videos is added
to the comparison and processed immediately. Rows are no longer added only by a
right-click context menu. A folder with no direct videos (for example the
common parent of several model folders) only fills the subfolder list so it can
be opened first without adding an empty slot.

### Single folder

Pick **Single folder** and enter one folder such as `G:\tmp\横评对比`. Video
files are grouped by the leading digits before the first underscore
(`00_Luna...`, `00_Pocket3...`, `00_Pocket4...`, `00_Pocket4P...` become scene
`00`). Every file with the same prefix participates. The part between the first
and second underscore is the model token; slots are in natural model-token
order (Luna, Pocket3, Pocket4, Pocket4P), then natural filename order. Scenes
may have different participant counts (the real folder has 2–4 per scene).
The first complete scene opens automatically. Files without a numeric prefix
form one naturally ordered `All videos` comparison (up to eight); a numbered
group with more than eight videos is marked incomplete and skipped.

### Multiple folders

Pick **Compare folders** and enter the model folders one at a time, drag/drop
them, or add them with **Browse…**. Example order:
`G:\tmp\多文件夹\luna_ultra`, `pocket3`, `pocket4`, `pocket4p`. Folder order is
the A/B/C/D model slot order. The first complete scene opens automatically as
soon as enough folders exist; no right-click or manual file selection is
needed. Matching first uses the same relative filename stem in every folder;
when that cannot produce a complete scene, it matches the numeric prefix before
the first underscore. **Match by file order** remains available for folders
with equal clip counts in the same natural order.

The folder list has **−**, **↑** and **↓**. Removing a model folder refreshes
the catalog and auto-loads the remaining comparison; adding a replacement
folder auto-loads it too. For example, with ModelA and ModelB loaded, select
ModelB and press **−**, then enter ModelC: the new comparison is ModelA/ModelC
and the file slots update immediately. Folder order changes reload the same
way. Scenes with a missing model are shown as incomplete and skipped.

### Navigation, playback and persistence

The scene list shows complete scenes only. **Next →** / **← Prev** (or
Left/Right while scene navigation is active) move to the next complete group.
Navigation stops at the last/first group rather than wrapping. Ctrl+Left/Right
and the transport buttons still step frames. Previous/next become disabled at
the two boundaries. A scene switch pauses the old decoders and publishes the
new scene only after all of its first frames are ready; probe/first-frame
failure leaves the old scene intact and keeps the user in the browser. If
playback was running, it resumes after the new scene becomes ready.

The first successful comparison automatically writes a `.vcset.json` to
`video_cmp_json` beside the executable. A changed folder list (remove/add/
reorder) writes its own manifest after its first successful load. The manifest
records all candidate scenes including incomplete slots, exact relative file
paths, the mode, folder roots and the starting scene. Paste that JSON path (or
use **Load set**) to reopen it: the saved start scene returns and Next/Prev,
playback, zoom and pause behave exactly as before. Older version 2 manifests
using the removed `mode: 2` by-name layout are still accepted as single-folder
manifests; version 1 manifests still load as a compatibility path. **Save set**
writes a user-chosen shareable copy; **Load set** can relocate missing media
roots. Automatic manifests store absolute roots, while an explicit Save set
stores roots relative to the manifest when possible.

Right-clicking a scene still opens it directly. Right-clicking a file in the
(hidden) legacy file list is not part of the current UI flow.

## Implementation

- `compare/scene_catalog.*`: natural ordering, exact multi-folder match and
  numeric-prefix fallback, `matchSingleFolderScenes` for automatic single-folder
  groups, complete-scene navigation. Legacy stride/named helpers remain for
  reading older data but are not used by the two UI modes.
- `ui/scene_browser.*`: two-item mode combo; path entry and browsing add
  directly; `refresh()` auto-requests `catalog_.initialIndex`; a
  `suppressAutoLoad_` guard lets JSON loading install its saved scene without a
  spurious second request. Changing modes clears the previous folder layout.
  The single-folder file list, stride and by-name controls are hidden; model
  folder remove/up/down remain active.
- `MainWindow::openComparisonScene` probes all paths on the existing
  QtConcurrent watcher. On probe failure the old scene remains intact. On
  success it pauses playback, clears old presentation and comparison
  overrides, stops existing decoders and starts the new group in the same
  slots. It retains existing renderer policies, ROI transforms, link mode,
  comparison mode and HDR preferences. Temporal offsets, per-source local
  clocks and start-frame numbers reset to zero; the new scene starts at its
  first frame. `sceneResumePlayback_` restores playback after the new scene is
  ready.
- `MainWindow::pollComparisonScene` stages first frames independently, then
  submits the resolved scene in one GUI tick. A terminal/30-second first-frame
  failure is shown in the sidebar; missing frames stay blank and playback
  remains paused. Mismatched raster/FPS is a warning, not an automatic resize
  or retime.
- `VCS_TRACE_VIEW=1` logs each `D3D11VideoWidget` and unified-grid linked wheel
  transform. The workflow test uses these logs to assert equal zoom on all
  participants; it is an env-gated diagnostic log.

## Windows verification — 2026-12-22

Release native D3D11/libplacebo build `8B788D92…` in `out/hdr-gpu`:
CTest **37/37** after the scene-browser and catalog test rewrite. Earlier
verification before this UI redesign was 30/30 CTest and used the removed
manual stride/name flow; those steps are superseded by the automatic workflow
below. The four-source 4K60 Dolby Vision gate **could not be rerun on this
pass**: the active Windows display changed to `USB Mobile Monitor Virtual
Display` at 1920×1080 (the VX2478-4K-HD monitor is currently not attached /
`CM_PROB_PHANTOM`), so `validate_portable_release.ps1` measured the 1080p
target (762×429 for the four-tile case versus 1525×858 on the previous 4K
run) and failed at about 21 fps (`out/verify-1219/dv-gate-scene-workflow-validation.txt`).
That was the previously documented virtual-display limitation, not a scene
browser change. On 2026-12-23 the 4K display was active again and the gate
passed on the final `7F25CFAF…` binary (all four tiles 60.00 fps, 4/4 runs;
`out/verify-1219/dv-gate-export-view-validation.txt`).

`scripts/validate_scene_workflow.ps1` drives the real windowed UI with UI
Automation and Win32 mouse/keyboard input. It does not set a decode override.
It passed **280 checks, 0 failures** on the real 68-clip folder and the four
model folders. Evidence: `out/verify-1219/scene-workflow-run.txt`,
`out/verify-1219/scene-workflow/` (12 screenshots and `diagnostics.log`).

- Single folder `G:\tmp\横评对比`: entering the path produced scenes
  `00`(4), `01`(2), `02`(4), `03`(4), `04`(2), `05`(2), `06`(4), `07`(4),
  `08`(4), `09`(2), `10`(2), `11`(4), `12`(2), `13`(4), `14`(4), `15`(4),
  `16`(4), `17`(4), `18`(4), `19`(4), auto-opened 00 as four hardware-decoded
  tiles and wrote `横评对比-6fd6a5cf66ea.vcset.json` (mode 1, one root, 20
  scenes). The test walked **00→19**, verified Next is disabled at 19, walked
  **19→00**, verified Previous is disabled at 00, and repeated 00↔01. Each
  load was matched against the `VCS_SCENE_READY` log name and the UIA tile
  count (A–D for 4-participant scenes).
- At scene 02 the test clicked Play, watched the timeline time advance, sent
  two linked wheel notches, and read the unified-grid `VCS_VIEW` log: all four
  slots reported **1.440000×** (1.2²). Playback stayed in Pause mode through
  the zoom, time stopped after clicking Pause, right-click reset all tiles to
  **1.000000×**, and the paused state remained. It then started playback,
  clicked Next, and verified playback resumed and frames continued advancing
  after scene 03 loaded.
- The same full cycle (including play→zoom→pause→reset and Next-while-playing)
  was repeated after reopening the generated single-folder JSON: the saved
  start scene 00 reopened as four tiles and the 20-scene navigation ran again.
- Multiple folders: entering `luna_ultra` alone did not load a scene. Adding
  `pocket3` auto-loaded scene 00 with two tiles and wrote a manifest. Removing
  the `pocket3` row (select + **−**) cleared the scene and showed the
  "Add another model folder" hint. Adding `pocket4` auto-loaded a two-tile
  comparison; adding `pocket4p` auto-loaded three tiles; adding `pocket3`
  back auto-loaded four tiles. Complete intersections were exactly
  `00, 02, 03, 07`; the four-folder manifest (mode 0, four roots) contains six
  scene records because 05 and 06 are incomplete in some models, exactly as
  recorded in previous manifests.
- The multi-folder cycle walked **00→02→03→07**, verified Next disabled at 07,
  walked **07→03→02→00**, verified Previous disabled at 00, and repeated
  00↔02. At scene 00 it ran the same play→2-notch zoom (1.44×)→pause→reset
  checks and Next-while-playing resume. Reopening
  `多文件夹-7b369e32b07d.vcset.json` restored the four model-folder rows,
  reopened saved scene 00 and repeated the whole cycle again.
- The workflow script waits for all `VCS_SCENE_READY` log lines and for the
  UIA "Scene n/N" label before the next action. It never saw an error dialog,
  a failed probe, or a dead process. It always closes the app it launched and
  copies the diagnostic log to its output directory.

See `docs/scene_workflow_checklist_zh.md` for the step-by-step reusable
checklist to run for every future change to scene loading, playback, zoom,
folder handling, or screenshot/UI interactions.
