# HDR verification fixtures

These tests take local file paths. Keep the media outside Git.

| CMake variable | Fixture | Check |
|---|---|---|
| `VCS_PLACEBO_DOVI_CLIP` | DJI `dji_export_20260712_105316_1783824796171_compose_0.MOV` | P8.4 HLG, RPU reshaping fields, native SDR, filtered PQ, and fixed SDR |
| `VCS_PLACEBO_VIVID_CLIP` | Huawei `VID_20250101_095359.MP4` | CUVA statistics and playback, seek and step |
| `VCS_HDR10PLUS_METADATA_CLIP` | [FFmpeg FATE HEVC frame](https://fate-suite.ffmpeg.org/hevc/hdr10_plus_h265_sample.hevc) | ST 2094-40 structured data and native scene mapping |
| `VCS_HDR10PLUS_DELIVERY_CLIP` | [quietvoid HDR10+ `regular.mkv`](https://github.com/quietvoid/hdr10plus_tool/blob/main/assets/hevc_tests/regular.mkv) | Metadata changes on frame four at 125 ms. Continuous playback, direct seek and a step from frame three must select the same frame and render decision. |
| `VCS_PLACEBO_AUTHORED_CURVE_CLIP` | [quietvoid HDR10+ `multimsg-sei.hevc`](https://github.com/quietvoid/hdr10plus_tool/blob/main/assets/hevc_tests/multimsg-sei.hevc) | A valid authored single-window curve changes the native rendered pixels. |

Run the fixture tests in the configured D3D11/libplacebo build.

```powershell
ctest --test-dir out/hdr-gpu --output-on-failure -L hdr
```

The native tests assert that the RGB preview holds neither the decoder surface nor a CPU image. The PQ test covers the existing FFmpeg filter, including the preserved HLG tags on a PQ output and the PTS match when the filter buffers frames. The fixtures cover the listed metadata paths and do not establish HDR display conformance.
