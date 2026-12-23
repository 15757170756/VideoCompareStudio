# Native D3D11/libplacebo build

## What the 1.0 Release used

The current Windows Release is **not** built only with FFmpeg's Vulkan
`libplacebo` filter. It has the native D3D11 path enabled as well:

- `out/hdr-gpu/CMakeFiles/vcs_core.dir/flags.make` contains
  `-DVCS_HAVE_NATIVE_PLACEBO_D3D11=1`.
- `vcs_core` links `vcs_placebo_d3d11`, which is linked with the built
  `libplacebo.lib` from `third_party/build-libplacebo-d3d11-clang/src`.
- The portable folder contains `libplacebo-402.dll` (plus
  `shaderc_shared.dll` and `spirv-cross-c-shared.dll`).
- The final 4K60 Dolby Vision gate ran on that binary: 4/4 runs passed at
  60.00 fps per tile, with the hardware D3D11VA → native libplacebo path.

The FFmpeg `libplacebo` filter is a separate dependency. FFmpeg itself must
still be a build with `avfilter` and the `libplacebo` filter for the fallback
preview and for HDR output paths that do not use the native renderer.

## Pinned source

The exact libplacebo revision used for the 1.0 build is now a Git submodule:

- Path: `3rdparty/libplacebo`
- Upstream: <https://github.com/haasn/libplacebo.git>
- Commit: `1618bccccdec31bcf9ef87064f2d1b5af32505e5`
  (`v7.387.0-169-g1618bccc`, 2026-11-26)

Fresh clone:

```powershell
git submodule update --init 3rdparty/libplacebo
```

When `VCS_PLACEBO_SOURCE_DIR` is not set, CMake now defaults it to the
submodule when `src/include/libplacebo/d3d11.h` is present. The repository
still keeps the built library and generated config outside the source tree,
pointed to by `VCS_PLACEBO_BUILD_DIR`, because the library is built with
Clang/Meson while the application uses MSVC for most targets.

`scripts/build_libplacebo_d3d11.cmd` now prefers
`3rdparty\libplacebo` when present, and keeps the old external
`..\libplacebo` path as a fallback. Its other build inputs (LLVM/Clang,
Python/Meson, pkgconf, shaderc, SPIRV-Cross and the `third_party` build tree)
remain local build prerequisites—those are not all vendored in this
repository.

## Rebuilding with the native path

Typical cache values on the verified machine:

```text
VCS_PLACEBO_SOURCE_DIR  = F:/GitHub_Repository/video_cmp/VideoCompareStudio/3rdparty/libplacebo
VCS_PLACEBO_BUILD_DIR   = F:/GitHub_Repository/video_cmp/third_party/build-libplacebo-d3d11-clang
VCS_PLACEBO_RUNTIME_DIR = F:/GitHub_Repository/video_cmp/third_party/install/bin
```

Configure with Clang for C/C++ (the native interop probe requires Clang):

```powershell
scripts\build_libplacebo_d3d11.cmd <python.exe> <vcvars64.bat> <LLVM-bin>
cmake -S . -B out\hdr-gpu -G "NMake Makefiles" `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_C_COMPILER=<LLVM-bin>\clang.exe `
  -DCMAKE_CXX_COMPILER=<LLVM-bin>\clang++.exe `
  -DQt6_DIR=<Qt6-cmake-dir> -DFFMPEG_ROOT=<ffmpeg-root> `
  -DVCS_PLACEBO_BUILD_DIR=<third_party>\build-libplacebo-d3d11-clang `
  -DVCS_PLACEBO_RUNTIME_DIR=<third_party>\install\bin
cmake --build out\hdr-gpu
```

With `VCS_PLACEBO_BUILD_DIR` set and the pinned source present,
`VCS_HAVE_NATIVE_PLACEBO_D3D11=1` is added automatically. Setting
`VCS_NATIVE_PLACEBO_D3D11=0` at runtime forces the FFmpeg libplacebo filter
fallback; leaving it unset uses the native path when supported.

The submodule and build-instruction commit does not change the released
1.0 executable; the Release 1.0 asset was built from the same libplacebo
revision before the submodule pointer was added.
