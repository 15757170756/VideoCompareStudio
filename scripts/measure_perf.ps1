param(
    [int]$Seconds = 10,
    [int]$Sources = 4,
    [switch]$Unified,
    [string]$Label = ''
)

# Measures steady-state CPU (percent of one core) and working set for a running
# VideoCompare Studio session. Not a frame-rate counter: it reports the cost of
# the render path under identical playback.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$exe = Join-Path $root 'build\VideoCompareStudio.exe'
$media = Join-Path $root 'build\testmedia'
if (-not (Test-Path $exe)) { throw "Missing $exe" }

$allFiles = @(
    (Join-Path $media 'clipA_720p30.mp4'),
    (Join-Path $media 'clipB_1080p25.mp4'),
    (Join-Path $media 'clipC_hevc10_420.mp4'),
    (Join-Path $media 'clipD_hevc10_422.mp4')
)

$files = $allFiles[0..([math]::Min($Sources, $allFiles.Count) - 1)]

$env:PATH = "F:\GitHub_Repository\video_cmp\6.8.3\msvc2022_64\bin;F:\GitHub_Repository\video_cmp\ffmpeg-9.1-full_build-shared\bin;$env:PATH"
$env:QT_PLUGIN_PATH = "F:\GitHub_Repository\video_cmp\6.8.3\msvc2022_64\plugins"
if ($Unified) { $env:VCS_UNIFIED_GRID = '1' } else { Remove-Item Env:\VCS_UNIFIED_GRID -ErrorAction SilentlyContinue }

Get-Process -Name VideoCompareStudio -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500

$arguments = @('--play') + $files
$process = Start-Process -FilePath $exe -ArgumentList $arguments -PassThru
Start-Sleep -Seconds 5
$process.Refresh()
$cpuStart = $process.TotalProcessorTime.TotalSeconds
$wsStart = $process.WorkingSet64
Start-Sleep -Seconds $Seconds
$process.Refresh()
$cpuSeconds = $process.TotalProcessorTime.TotalSeconds - $cpuStart
$wsEnd = $process.WorkingSet64
$alive = -not $process.HasExited
if ($process.HasExited) { throw "Application exited during measurement (code $($process.ExitCode))" }

$mode = if ($Unified) { 'unified' } else { 'per-tile' }
$path = if ($Label) { $Label } else { $mode }
[pscustomobject]@{
    Mode = $path
    Sources = $files.Count
    Seconds = $Seconds
    CpuPercentOfOneCore = [math]::Round($cpuSeconds / $Seconds * 100, 1)
    WorkingSetMb = [math]::Round($wsEnd / 1MB, 0)
    WorkingSetDeltaMb = [math]::Round(($wsEnd - $wsStart) / 1MB, 0)
    Alive = $alive
} | Format-List

if (-not $process.HasExited) { $process.CloseMainWindow() | Out-Null }
Remove-Item Env:\VCS_UNIFIED_GRID -ErrorAction SilentlyContinue
