# JDD/SR batch scene navigation — implementation & acceptance

## Use

Left Media panel → Folders. Mode `Model folders`: add or drag four folders; order is A/B/C/D. Optionally include subdirectories. Select/double-click a matching scene; missing and duplicate relative stems are disabled. Folder matching is case-folded and ignores the extension only, so different model-specific filename suffixes are not stripped automatically. The scanner excludes `.vcsproxy.mp4`, ignores symlinks and recognizes common video suffixes. It does not open every video to probe the directory.

Mode `Single folder / by name`: add one folder and select the desired models from one numbered scene. For files like `00_Luna_clip.mp4` and `00_Pocket3_clip.MP4`, the prefix before the first underscore is the scene number and the next field is the model name. Click **Open selected models**. Scene navigation retains the selected models and skips scenes with missing or ambiguous matches.

Mode `Single folder / fixed groups`: add one folder, set the total files per scene (for example, 5), select files from one naturally sorted group and click **Open selected models**. The same positions are used in every group. Groups start at the first sorted file and require consistent group size and model order.

Left/Right switch scenes when scene navigation is active; Ctrl+Left/Right retains frame stepping. Existing transport buttons still step frames. Space plays/pauses; Shift A/B remains unchanged. Scene navigation ignores repeated keys while a switch is pending. Exit scene navigation retains the loaded videos and returns to ordinary arrow-key stepping. Individual file loads or a different source count deactivate scene navigation. Configuration changes invalidate the current catalog until another scene is opened.

Right-click a video name to open that video. When several model files are selected, the menu also offers **Open selected models**. Right-click a complete scene to open it.

**Save set** proposes a `.vcset.json` in the first media folder. It records every scene's exact files in slot order and the scene that was open when saved. Paths within each media folder are relative to that folder. The folder path is relative to the JSON when the filesystem permits it. Keep the folder layout when sharing the manifest with the footage. **Load set** prompts for unavailable media folders and opens the saved scene when its files are available. Added files do not change saved scene membership. Older version 1 sets still use their original scan and grouping rules.

## Implementation

- `compare/scene_catalog.*`: platform-independent natural ordering, exact multi-folder match, stride-based catalog, complete scene navigation.
- `ui/scene_browser.*`: scan, select, list, navigation, persistence, drag/drop. `MediaPanel` hosts Videos and Folders tabs.
- `MainWindow::openComparisonScene` probes all paths on the existing QtConcurrent watcher. On probe failure the old scene remains intact. On success it pauses playback, clears old presentation and comparison overrides, stops existing decoders and starts the new group in the same slots. It retains existing renderer policies, ROI transforms, link mode, comparison mode and HDR preferences. Temporal offsets, per-source local clocks and start-frame numbers reset to zero; the new scene starts at its first frame.
- `MainWindow::pollComparisonScene` stages first frames independently, then submits the resolved scene in one GUI tick (one unified-grid present where applicable). A terminal/30-second first-frame failure is shown in the sidebar; missing frames stay blank and playback remains paused. Mismatched raster/FPS is a warning, not an automatic resize or retime. The barrier does not guarantee physical scan-out atomicity across independent swap chains.
- The code uses the existing DecoderSession, master clock and D3D11/HDR policies unchanged. It does not create a proxy or a second player. Renderer selection may still change with source characteristics under existing rules.

## Windows verification — 2026-12-12

The Release native D3D11/libplacebo build in `out/hdr-gpu` passed 30/30 CTest tests. The catalog and Qt sidebar tests cover natural ordering, missing and duplicate relative stems, nonconsecutive selections with a stride of five, boundaries, incomplete trailing groups and probe-failure handling in the sidebar.

The portable build was also exercised with three generated 320×180 H.264 scenes with distinct frame colors. The four-folder case opened four clips and switched them together with Right. Ctrl+Right advanced to frame 2 of the same scene. The single-folder case kept model positions 1, 3, 4 and 5 with a group size of five while switching forward and backward. During the first run a paused tile retained the old scene when its swap chain was busy. The per-tile renderer now schedules a repaint after a busy nonblocking Present while paused. The repaired build displayed the new scene in all four tiles in both modes.

The Windows smoke test used the per-tile SDR renderer. It did not measure switching latency or four-source 4K60 HDR throughput. Directory scanning is synchronous. Scene navigation opens the requested group on demand, caches successful probes while file size and modification time match, and retires old decoders on a worker before initializing the next group.

The name-based mode was also tested on a 68-clip, 20-scene camera comparison folder. Scene 00 opened Luna, Pocket3, Pocket4 and Pocket4P. Right skipped scene 01 and displayed all four views of scene 02. Left returned to scene 00 in the same slot order.
