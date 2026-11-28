# OpenCode Task: HDR Color Pipeline Foundation

Read `AGENTS.md`, `README.md`, and `docs/hdr_color_pipeline.md` first.

This is an implementation task, not a request to claim HDR support prematurely.

## Goal
Implement HDR-0 and prepare HDR-1:
1. Add a source/decoded-frame color metadata model.
2. Preserve stream-level color tags and per-frame HDR dynamic metadata through the decoder.
3. Add metadata diagnostics to the Inspector UI.
4. Add a CMake-controlled libplacebo dependency with D3D11 backend detection.
5. Reuse the existing `ID3D11Device`; do not create an unrelated Vulkan device or copy frames to CPU as the normal path.
6. Add tests for metadata classification and side-data lifetime/association.

## Constraints
- Do not implement guessed HDR Vivid math. First map FFmpeg's `AVDynamicHDRVivid` fields and the CUVA 005.1 equations to tests/reference vectors.
- Do not claim Dolby Vision P7 FEL support unless the enhancement layer is actually reconstructed.
- Do not reduce P010 / 10-bit 4:2:2 source frames to BGRA8 before color management.
- Keep the app buildable if libplacebo is unavailable by making the feature gate explicit; however, the release configuration intended for full HDR must fail configuration if the required libplacebo D3D11 backend is missing.
- Add an explicit status for every unsupported/fallback dynamic-metadata path.
- Do not modify the 8-way synchronization architecture while implementing metadata transport.

## Deliverables
- `src/color/source_color_info.h/.cpp`
- `src/color/hdr_metadata.h/.cpp`
- `src/color/color_pipeline.h`
- CMake dependency detection for libplacebo (D3D11 backend).
- Inspector labels for detected transfer/primaries/matrix/range/bit depth/chroma and HDR profile/metadata state.
- Unit tests and a sample-clip test manifest.
- Updated README with accurate implemented / not-implemented status.

## Validation
- Build with the exact FFmpeg and libplacebo versions selected for Windows MSVC x64.
- Test HDR10, HLG, HDR10+, Dolby Vision P5/P8.1/P8.4 and HDR Vivid samples.
- Verify frame side data follows the decoded frame PTS across B-frame reorder and seek.
- Verify the existing SDR preview remains unchanged when HDR processing is disabled.
- Report every test that could not be run; never fabricate test results.
