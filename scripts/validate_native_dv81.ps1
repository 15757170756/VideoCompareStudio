# Validate native P8.1 playback across a repeated short segment's keyframe boundaries.
param([Parameter(Mandatory)][string]$Segment)
$ErrorActionPreference = 'Stop'
$Segment = (Resolve-Path -LiteralPath $Segment).Path
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$deps = Split-Path $root
$t = Join-Path $deps 'third_party'
$bin = Join-Path $deps 'ffmpeg-9.1-full_build-shared\bin'
$env:PATH = "$t\build-libplacebo-d3d11-clang\src;$t\install\bin;$bin;$deps\6.8.3\msvc2022_64\bin;$env:PATH"
$env:VCS_NATIVE_PLACEBO_D3D11 = '1'
$env:VCS_UNIFIED_GRID = '0'
$out = Join-Path $root 'build\dv-p81-regression.mp4'
& (Join-Path $bin 'ffmpeg.exe') -v error -xerror -stream_loop 19 -i $Segment -map 0:v:0 -c copy -strict unofficial -y $out
if ($LASTEXITCODE) { throw 'Could not repeat the complete P8.1 segment' }
$probe = & (Join-Path $bin 'ffprobe.exe') -v error -count_frames -select_streams v:0 -show_streams -of json $out
if ($LASTEXITCODE) { throw 'Could not verify the repeated clip' }
$stream = ($probe | ConvertFrom-Json).streams[0]
if ([double]$stream.duration -lt 3 -or -not ($stream.side_data_list | Where-Object { $_.dv_profile -eq 8 -and $_.dv_bl_signal_compatibility_id -eq 1 })) {
    throw 'Fixture must retain P8.1 configuration and at least three seconds of video'
}
& (Join-Path $root 'build\interop-clang\probe_placebo_d3d11.exe') $out 1 --require-rpu
if ($LASTEXITCODE) { throw 'P8.1 RPU pixel check failed' }
& (Join-Path $PSScriptRoot 'validate_hdr_tonemap.ps1') -Exe (Join-Path $root 'build\interop-clang\VideoCompareStudio.exe') -Clip $out -Runs 1 -ExpectedDecoderStatus 'DV RPU applied on GPU'
exit $LASTEXITCODE
