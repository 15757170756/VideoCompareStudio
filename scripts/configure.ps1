param(
    [string]$Qt6Dir = $env:Qt6_DIR,
    [string]$FfmpegRoot = $env:FFMPEG_ROOT,
    [string]$BuildDir = "build"
)

$ErrorActionPreference = "Stop"
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not [System.IO.Path]::IsPathRooted($BuildDir)) {
    $BuildDir = Join-Path $projectRoot $BuildDir
}

if ([string]::IsNullOrWhiteSpace($Qt6Dir)) {
    throw "Set Qt6_DIR to the folder containing Qt6Config.cmake (for example C:\Qt\6.x.x\msvc2022_64\lib\cmake\Qt6)."
}
if (-not (Test-Path (Join-Path $Qt6Dir "Qt6Config.cmake"))) {
    throw "Qt6Config.cmake was not found under Qt6_DIR: $Qt6Dir"
}
if ([string]::IsNullOrWhiteSpace($FfmpegRoot)) {
    throw "Set FFMPEG_ROOT to an FFmpeg x64 development package root containing include, lib, and bin folders."
}
foreach ($required in @("include/libavformat/avformat.h", "lib", "bin")) {
    if (-not (Test-Path (Join-Path $FfmpegRoot $required))) {
        throw "FFmpeg package is missing '$required': $FfmpegRoot"
    }
}

cmake -S $projectRoot -B $BuildDir `
    -G "Visual Studio 17 2022" -A x64 `
    "-DQt6_DIR=$Qt6Dir" `
    "-DFFMPEG_ROOT=$FfmpegRoot" `
    -DBUILD_TESTING=ON

if ($LASTEXITCODE -ne 0) {
    throw "CMake configure failed with exit code $LASTEXITCODE."
}
Write-Host "Configured VideoCompare Studio at $BuildDir" -ForegroundColor Green
