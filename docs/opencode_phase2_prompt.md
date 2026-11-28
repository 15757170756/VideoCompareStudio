# OpenCode task — build and verify Phase 2

Read `AGENTS.md`, `README.md`, `docs/phase2_decoder_pipeline.md`, and `docs/phase2_tasks.md` before editing.

The current branch contains a Phase 2 code implementation, but it has not yet been compiled on Windows. Do not assume the Windows-specific code is build-clean.

## Task order

1. Configure with the installed Qt 6 MSVC x64 kit and FFmpeg development package.
2. Build Release and Debug; fix all compile/link errors without removing D3D11VA lock callbacks or weakening PTS handling.
3. Run all CTest tests and add tests for any bug found in PTS mapping, decode planning, and ROI mapping.
4. Test H.264 1080p SDR, HEVC 10-bit 4:2:0, and Canon R6 HEVC 10-bit 4:2:2 PQ.
5. Verify D3D11VA frames are passed from `AVFrame::data[0]/data[1]` to the video processor without CPU readback on the normal path.
6. Force D3D11VA open/first-frame failure and verify software fallback resumes at the last displayed PTS rather than restarting at zero.
7. Verify seek, VFR, B-frame presentation order, forward/backward frame stepping, queue bounds, and clean shutdown.
8. Update the phase documents with exact build/test results. Distinguish code implemented, compiled, and runtime verified.

## Constraints

- Do not implement 8-way decoding in this task. Phase 2 is source A only.
- Do not scale eight independent swapchains; Phase 3 must use one shared compositor/swapchain.
- Do not use proxy frames for pixel-exact metrics.
- Do not claim reference-grade HDR/PQ preview. Current BGRA8 preview is not a complete HDR tone-mapping pipeline.
- Do not silently treat unknown transfer metadata as SDR when generating a proxy.
- Keep all FFmpeg demux/decode/probe work off the GUI thread.

## Build commands

```powershell
$env:Qt6_DIR = "C:\Qt\6.x.x\msvc2022_64\lib\cmake\Qt6"
$env:FFMPEG_ROOT = "C:\deps\ffmpeg"
.\scripts\configure.ps1
.\scripts\build.ps1 -Configuration Release
.\scripts\package_portable.ps1 -Configuration Release
```

When reporting back, list the exact compiler/toolchain, Qt and FFmpeg versions, CTest results, tested GPU/driver, and tested media formats.
