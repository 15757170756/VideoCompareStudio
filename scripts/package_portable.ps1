param(
    [string]$Configuration = "Release",
    [string]$BuildDir = "build",
    [string]$OutputDir = "portable\VideoCompareStudio",
    [string]$FfmpegRoot = $env:FFMPEG_ROOT,
    [string]$PlaceboBuildDir,
    [string]$PlaceboRuntimeDir
)

$ErrorActionPreference = "Stop"

$exe = Join-Path $BuildDir "$Configuration\VideoCompareStudio.exe"
if (-not (Test-Path $exe)) {
    $exe = Join-Path $BuildDir 'VideoCompareStudio.exe' # Single-config Ninja builds.
    $cache = Join-Path $BuildDir 'CMakeCache.txt'
    if ((Test-Path -LiteralPath $cache -PathType Leaf) -and
        (Select-String -LiteralPath $cache -Pattern '^CMAKE_BUILD_TYPE:STRING=Debug$' -Quiet)) {
        throw 'A Debug build cannot be packaged with release Qt and CRT DLLs. Rebuild in Release.'
    }
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) {
        throw "Executable not found in $BuildDir. Build the project first."
    }
}

if (Test-Path -LiteralPath $OutputDir) {
    throw "Output directory already exists: $OutputDir. Use a new package directory."
}
if ([bool]$PlaceboBuildDir -ne [bool]$PlaceboRuntimeDir) {
    throw 'Native packaging requires both PlaceboBuildDir and PlaceboRuntimeDir.'
}
$nativeDlls = @()
if ($PlaceboBuildDir) {
    foreach ($dir in (Join-Path $PlaceboBuildDir 'src'), $PlaceboRuntimeDir) {
        $dlls = @(Get-ChildItem -LiteralPath $dir -Filter '*.dll' -File)
        if (!$dlls.Count) { throw "No native runtime DLLs in $dir" }
        $nativeDlls += $dlls
    }
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null

$exeDestination = Join-Path $OutputDir "VideoCompareStudio.exe"
Copy-Item $exe $exeDestination -Force
Copy-Item "scripts/generate_proxy.ps1" $OutputDir -Force
Copy-Item "README.md" $OutputDir -Force
if ($nativeDlls.Count) {
    foreach ($dll in $nativeDlls) { Copy-Item -LiteralPath $dll.FullName -Destination $OutputDir -Force }
    @'
@echo off
setlocal
set VCS_NATIVE_PLACEBO_D3D11=1
set VCS_UNIFIED_GRID=1
"%~dp0VideoCompareStudio.exe" %*
exit /b %errorlevel%
'@ | Set-Content -LiteralPath (Join-Path $OutputDir 'Launch-Native-HDR.cmd') -Encoding ASCII
}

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

if (Test-Path -LiteralPath (Join-Path $OutputDir 'vc_redist.x64.exe') -PathType Leaf) {
    Write-Host 'MSVC x64 redistributable included; install it separately only if the target machine lacks the runtime.'
} else {
    Write-Warning 'MSVC x64 redistributable was not bundled. Run packaging from the Visual Studio x64 developer environment or provide the runtime separately.'
}
Write-Host "Portable package created at: $OutputDir"
Write-Host "Test this folder on a clean Windows machine without Qt/FFmpeg DLLs on PATH."
Write-Host "If ffmpeg.exe / ffprobe.exe were bundled, generate_proxy.ps1 can use them beside the script."
