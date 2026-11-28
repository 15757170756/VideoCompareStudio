param(
    [string]$Configuration = "Release",
    [string]$BuildDir = "build",
    [string]$OutputDir = "portable\VideoCompareStudio",
    [string]$FfmpegRoot = $env:FFMPEG_ROOT
)

$ErrorActionPreference = "Stop"

$exe = Join-Path $BuildDir "$Configuration\VideoCompareStudio.exe"
if (-not (Test-Path $exe)) {
    throw "Executable not found: $exe. Build the project first."
}

if (Test-Path $OutputDir) {
    Remove-Item $OutputDir -Recurse -Force
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null

$exeDestination = Join-Path $OutputDir "VideoCompareStudio.exe"
Copy-Item $exe $exeDestination -Force
Copy-Item "scripts/generate_proxy.ps1" $OutputDir -Force
Copy-Item "README.md" $OutputDir -Force

if ($FfmpegRoot -and (Test-Path (Join-Path $FfmpegRoot "bin/ffmpeg.exe"))) {
    Copy-Item (Join-Path $FfmpegRoot "bin/ffmpeg.exe") $OutputDir -Force
}
if ($FfmpegRoot -and (Test-Path (Join-Path $FfmpegRoot "bin/ffprobe.exe"))) {
    Copy-Item (Join-Path $FfmpegRoot "bin/ffprobe.exe") $OutputDir -Force
}

# Copy FFmpeg DLLs and any other runtime DLLs already staged beside the build output.
$buildExeDir = Split-Path (Resolve-Path $exe).Path -Parent
Get-ChildItem $buildExeDir -Filter "*.dll" -File | ForEach-Object {
    Copy-Item $_.FullName $OutputDir -Force
}

$deployTool = Get-Command "windeployqt.exe" -ErrorAction SilentlyContinue
if (-not $deployTool) {
    $deployTool = Get-Command "windeployqt" -ErrorAction SilentlyContinue
}
if (-not $deployTool) {
    throw "windeployqt was not found. Add the Qt MSVC kit bin folder to PATH."
}

& $deployTool.Source --dir $OutputDir --release --no-translations --compiler-runtime $exeDestination
if ($LASTEXITCODE -ne 0) {
    throw "windeployqt failed."
}

Write-Host "Portable package created at: $OutputDir"
Write-Host "Test this folder on a clean Windows machine without Qt/FFmpeg DLLs on PATH."
Write-Host "If ffmpeg.exe / ffprobe.exe were bundled, generate_proxy.ps1 can use them beside the script."
