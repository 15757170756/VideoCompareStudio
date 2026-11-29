# Offline comparison-export validation for VideoCompare Studio.
# Runs the real executable through its --export-* command line, then checks the
# produced MP4 files with ffprobe. One Wipe export and one Difference export are
# verified against the generated test clips.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_export.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_export.ps1 `
#       -Exe build\VideoCompareStudio.exe -TestMedia build\testmedia

[CmdletBinding()]
param(
    [string]$Exe,
    [string]$TestMedia,
    [string]$OutputDir,
    [string]$QtBin = 'F:\GitHub_Repository\video_cmp\6.8.3\msvc2022_64\bin',
    [string]$QtPluginPath = 'F:\GitHub_Repository\video_cmp\6.8.3\msvc2022_64\plugins',
    [string]$FfmpegBin = 'F:\GitHub_Repository\video_cmp\ffmpeg-9.1-full_build-shared\bin',
    [double]$ExportSeconds = 2.0
)

$ErrorActionPreference = 'Stop'

# Resolve defaults inside the body: Windows PowerShell 5.1 does not populate
# $PSScriptRoot while binding param() defaults.
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\VideoCompareStudio.exe' }
if (-not $TestMedia) { $TestMedia = Join-Path $PSScriptRoot '..\build\testmedia' }
if (-not $OutputDir) { $OutputDir = Join-Path $TestMedia 'export_validation' }

$Exe = (Resolve-Path -LiteralPath $Exe).Path
$TestMedia = (Resolve-Path -LiteralPath $TestMedia).Path
if (-not (Test-Path -LiteralPath $OutputDir)) {
    New-Item -ItemType Directory -Path $OutputDir | Out-Null
}
$OutputDir = (Resolve-Path -LiteralPath $OutputDir).Path

$ffprobe = Join-Path $FfmpegBin 'ffprobe.exe'
if (-not (Test-Path -LiteralPath $ffprobe)) {
    $ffprobeCommand = Get-Command ffprobe -ErrorAction SilentlyContinue
    if ($ffprobeCommand) {
        $ffprobe = $ffprobeCommand.Source
    } else {
        throw "ffprobe was not found. Pass -FfmpegBin <ffmpeg bin folder>."
    }
}

# The application needs Qt and FFmpeg runtime DLLs on PATH.
if (Test-Path -LiteralPath $QtBin) {
    $env:PATH = "$QtBin;$env:PATH"
}
if (Test-Path -LiteralPath $FfmpegBin) {
    $env:PATH = "$FfmpegBin;$env:PATH"
}
if (Test-Path -LiteralPath $QtPluginPath) {
    $env:QT_PLUGIN_PATH = $QtPluginPath
}

$clipA = Join-Path $TestMedia 'clipA_720p30.mp4'
$clipB = Join-Path $TestMedia 'clipB_1080p25.mp4'
if (-not (Test-Path -LiteralPath $clipA)) { throw "Clip A not found: $clipA" }
if (-not (Test-Path -LiteralPath $clipB)) { throw "Clip B not found: $clipB" }

$script:checks = 0
$script:failures = 0

function Check([bool]$condition, [string]$message) {
    $script:checks++
    if ($condition) {
        Write-Host "PASS  $message" -ForegroundColor Green
    } else {
        $script:failures++
        Write-Host "FAIL  $message" -ForegroundColor Red
    }
}

function Invoke-Export([string]$name, [int]$mode, [string]$outputPath, [int]$maxDimension = 0) {
    $stdoutPath = Join-Path $OutputDir "$name.stdout.txt"
    $stderrPath = Join-Path $OutputDir "$name.stderr.txt"
    Remove-Item -LiteralPath $stdoutPath, $stderrPath, $outputPath -ErrorAction SilentlyContinue

    $arguments = @(
        '--export-out', $outputPath,
        '--export-start', '0',
        '--export-end', $ExportSeconds.ToString([System.Globalization.CultureInfo]::InvariantCulture),
        '--export-mode', "$mode",
        '--export-ref', $clipA,
        '--export-cand', $clipB
    )
    if ($maxDimension -gt 0) {
        $arguments += @('--export-max-dimension', "$maxDimension")
    }
    Write-Host ''
    Write-Host "Running: $Exe $($arguments -join ' ')" -ForegroundColor Cyan
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    & $Exe @arguments 1> $stdoutPath 2> $stderrPath
    $exitCode = $LASTEXITCODE
    $watch.Stop()
    $stdout = ''
    if (Test-Path -LiteralPath $stdoutPath) {
        $stdoutText = Get-Content -LiteralPath $stdoutPath -Raw -ErrorAction SilentlyContinue
        if ($null -ne $stdoutText) { $stdout = $stdoutText.Trim() }
    }
    $stderr = ''
    if (Test-Path -LiteralPath $stderrPath) {
        $stderrText = Get-Content -LiteralPath $stderrPath -Raw -ErrorAction SilentlyContinue
        if ($null -ne $stderrText) { $stderr = $stderrText.Trim() }
    }
    Write-Host "  exit=$exitCode elapsed=$([math]::Round($watch.Elapsed.TotalSeconds, 1))s"
    if ($stdout) { Write-Host "  stdout: $stdout" }
    if ($stderr) { Write-Host "  stderr: $stderr" }
    return [pscustomobject]@{
        ExitCode = $exitCode
        Stdout = $stdout
        Stderr = $stderr
        Path = $outputPath
    }
}

function Get-VideoInfo([string]$path) {
    $json = & $ffprobe -v error `
        -show_entries 'format=format_name,duration' `
        -show_entries 'stream=codec_type,codec_name,width,height,nb_frames,avg_frame_rate' `
        -of json $path | Out-String
    if ($LASTEXITCODE -ne 0) {
        return $null
    }
    return ($json | ConvertFrom-Json)
}

function Get-PacketCount([string]$path) {
    $text = & $ffprobe -v error -select_streams v:0 -count_packets `
        -show_entries 'stream=nb_read_packets' -of default=nw=1:nk=1 $path | Out-String
    if ($LASTEXITCODE -ne 0) { return -1 }
    $trimmed = $text.Trim()
    if (-not $trimmed) { return -1 }
    return [int]$trimmed
}

function Get-FirstPtsSeconds([string]$path) {
    $text = & $ffprobe -v error -select_streams v:0 -read_intervals '%+#1' `
        -show_entries 'frame=pts_time' -of default=nw=1:nk=1 $path | Out-String
    if ($LASTEXITCODE -ne 0) { return -999.0 }
    $trimmed = $text.Trim()
    if (-not $trimmed) { return -999.0 }
    return [double]$trimmed
}

function Validate-Export([string]$label, [object]$run, [int]$expectedWidth, [int]$expectedHeight) {
    Write-Host ''
    Write-Host "Validating $label" -ForegroundColor Cyan
    Check ($run.ExitCode -eq 0) "$label export process exits with code 0"
    $stdoutNormalized = $run.Stdout.Replace('\', '/')
    $pathNormalized = $run.Path.Replace('\', '/')
    Check ($stdoutNormalized -match [regex]::Escape($pathNormalized)) "$label stdout contains the output path"

    $exists = Test-Path -LiteralPath $run.Path
    $length = 0
    if ($exists) { $length = (Get-Item -LiteralPath $run.Path).Length }
    Check ($exists -and $length -gt 0) "$label output file exists and is not empty ($length bytes)"
    if (-not $exists) {
        return
    }

    $info = Get-VideoInfo $run.Path
    Check ($null -ne $info) "$label ffprobe reads the output file"
    if ($null -eq $info) { return }

    Check ($info.format.format_name -match 'mp4') "$label container is MP4 ($($info.format.format_name))"
    $video = @($info.streams | Where-Object { $_.codec_type -eq 'video' }) | Select-Object -First 1
    Check ($null -ne $video) "$label has a video stream"
    if ($null -eq $video) { return }

    $duration = [double]$info.format.duration
    Check ($duration -ge 1.5 -and $duration -le 2.5) "$label duration is 1.5-2.5 s ($duration s)"

    $frames = 0
    if ($video.nb_frames) { $frames = [int]$video.nb_frames }
    if ($frames -le 0) { $frames = Get-PacketCount $run.Path }
    Check ($frames -gt 20) "$label frame count is greater than 20 ($frames frames)"

    Check ([int]$video.width -eq $expectedWidth -and [int]$video.height -eq $expectedHeight) `
        "$label resolution is ${expectedWidth}x${expectedHeight} (got $($video.width)x$($video.height))"

    $firstPts = Get-FirstPtsSeconds $run.Path
    Check ([math]::Abs($firstPts) -le 0.001) "$label output starts at PTS 0 ($firstPts s)"
}

# Expected output resolution: the reference clip scaled to the exporter's
# 1280-pixel preview limit, rounded down to even dimensions. The two generated
# clips share a 16:9 aspect ratio, so both decode to the same preview size.
$referenceInfo = Get-VideoInfo $clipA
if ($null -eq $referenceInfo) { throw "ffprobe could not read the reference clip." }
$referenceVideo = @($referenceInfo.streams | Where-Object { $_.codec_type -eq 'video' }) | Select-Object -First 1
$scale = [math]::Min(1.0, 1280.0 / [math]::Max([int]$referenceVideo.width, [int]$referenceVideo.height))
$expectedWidth = [int][math]::Floor([math]::Round([int]$referenceVideo.width * $scale) / 2) * 2
$expectedHeight = [int][math]::Floor([math]::Round([int]$referenceVideo.height * $scale) / 2) * 2
Write-Host "Reference clip: $($referenceVideo.width)x$($referenceVideo.height); expected export: ${expectedWidth}x${expectedHeight}" -ForegroundColor Cyan

# 1. Wipe (CompareMode = 2).
$wipePath = Join-Path $OutputDir 'export_wipe.mp4'
$wipeRun = Invoke-Export 'wipe' 2 $wipePath
Validate-Export 'Wipe' $wipeRun $expectedWidth $expectedHeight

# 2. Difference (CompareMode = 5).
$differencePath = Join-Path $OutputDir 'export_difference.mp4'
$differenceRun = Invoke-Export 'difference' 5 $differencePath
Validate-Export 'Difference' $differenceRun $expectedWidth $expectedHeight

# 3. Custom export dimension (640-pixel longest edge).
$smallPath = Join-Path $OutputDir 'export_640.mp4'
$smallRun = Invoke-Export 'small' 2 $smallPath 640
$smallScale = [math]::Min(1.0, 640.0 / [math]::Max([int]$referenceVideo.width, [int]$referenceVideo.height))
$smallWidth = [int][math]::Floor([math]::Round([int]$referenceVideo.width * $smallScale) / 2) * 2
$smallHeight = [int][math]::Floor([math]::Round([int]$referenceVideo.height * $smallScale) / 2) * 2
Validate-Export '640px' $smallRun $smallWidth $smallHeight

Write-Host ''
Write-Host "Export validation checks: $($script:checks - $script:failures)/$($script:checks) passed" -ForegroundColor Cyan
if ($script:failures -gt 0) { exit 1 }
exit 0
