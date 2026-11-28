# Phase 2 task status

| Task | Status | Notes |
|---|---|---|
| Single-source FFmpeg demux/decode worker | Implemented in code | Windows runtime verification pending |
| Background metadata probing | Implemented in code | Qt Concurrent worker; GUI remains responsive |
| Bounded decoded-frame queue | Implemented in code | 6-frame cap |
| D3D11 device shared with FFmpeg D3D11VA | Implemented in code | `av_hwdevice_ctx_alloc` + shared COM device/context + recursive context lock callbacks |
| Direct D3D11VA texture presentation | Implemented in code | Video processor input view; CPU transfer only fallback |
| Software decode + BGRA preview | Implemented in code | Native AVFrame retained |
| PTS mapper | Implemented in code | Stream time base; unit test added |
| VFR/B-frame-aware seek and step | Implemented in code | Uses best-effort PTS; manual test pending |
| HEVC 10-bit 4:2:2 NVIDIA decode rejection | Implemented in code | Software fallback and proxy recommendation |
| Existing proxy selection | Implemented in code | Sibling `.vcsproxy.mp4`, only when planner selects Proxy |
| Proxy generation helper | Implemented | `scripts/generate_proxy.ps1`; can use bundled CLI or PATH |
| In-app proxy generation | Not implemented | Follow-up task |
| 8-way playback and sync | Not implemented | Phase 3 |
| HDR reference display/tone mapping | Not implemented | Metadata signalling only |

## Next engineering tasks

1. Build and debug on Windows/MSVC with the exact FFmpeg distribution.
2. Verify D3D11VA `AVFrame::data[0]/data[1]` texture/slice interpretation against the bundled FFmpeg version.
3. Verify `ID3D11VideoProcessor` accepts the FFmpeg decoder surface formats used by NV12/P010.
4. Add a native HDR color pipeline or integrate a tested color-management library.
5. Add in-app proxy generation and progress/cancel controls.
6. Replace per-tile swapchains with one shared D3D11 compositor before scaling to 8 simultaneous streams.
