$ErrorActionPreference = "Continue"

function Write-Check([string]$Name, [bool]$Ok, [string]$Detail) {
    $mark = if ($Ok) { "[OK]" } else { "[MISSING]" }
    $color = if ($Ok) { "Green" } else { "Yellow" }
    Write-Host ("{0,-11} {1,-22} {2}" -f $mark, $Name, $Detail) -ForegroundColor $color
}

Write-Host "VideoCompare Studio environment doctor" -ForegroundColor Cyan
Write-Host "Project: $((Resolve-Path (Join-Path $PSScriptRoot '..')).Path)"

$cmake = Get-Command cmake -ErrorAction SilentlyContinue
Write-Check "CMake" ($null -ne $cmake) $(if ($cmake) { (& cmake --version | Select-Object -First 1) } else { "Install CMake >= 3.24" })

$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
Write-Check "MSVC" ($null -ne $cl) $(if ($cl) { "cl.exe is on PATH (Developer PowerShell recommended)" } else { "Open x64 Native Tools / Developer PowerShell for VS 2022" })

$qtDir = $env:Qt6_DIR
$qtConfig = if ($qtDir) { Join-Path $qtDir "Qt6Config.cmake" } else { "" }
Write-Check "Qt6_DIR" ($qtConfig -and (Test-Path $qtConfig)) $(if ($qtConfig -and (Test-Path $qtConfig)) { $qtDir } else { "Set Qt6_DIR to Qt MSVC 2022 x64 lib/cmake/Qt6" })

$ffmpegRoot = $env:FFMPEG_ROOT
$ffmpegOk = $false
if ($ffmpegRoot) {
    $ffmpegOk = (Test-Path (Join-Path $ffmpegRoot "include/libavformat/avformat.h")) -and
                (Test-Path (Join-Path $ffmpegRoot "lib")) -and
                (Test-Path (Join-Path $ffmpegRoot "bin"))
}
Write-Check "FFMPEG_ROOT" $ffmpegOk $(if ($ffmpegOk) { $ffmpegRoot } else { "Set to x64 FFmpeg dev package root (include/lib/bin)" })

$ffmpegExe = if ($ffmpegRoot) { Join-Path $ffmpegRoot "bin/ffmpeg.exe" } else { "" }
if ($ffmpegExe -and (Test-Path $ffmpegExe)) {
    $version = (& $ffmpegExe -hide_banner -version | Select-Object -First 1)
    Write-Check "ffmpeg.exe" $true $version
} else {
    Write-Check "ffmpeg.exe" $false "Optional for playback core; required by proxy helper when bundled locally"
}

Write-Host "`nIf MSVC/Qt6/FFmpeg checks are missing, fix the environment before configuring CMake." -ForegroundColor Cyan
