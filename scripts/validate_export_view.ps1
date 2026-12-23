# Native multi-source "current grid view" export validation.
#
# Exports the real 2/3/4-source 4K grid through the application's
# --export-view command line, then verifies with ffprobe/ffmpeg:
#   * 2, 3 and 4 sources are all present (not only the selected pair)
#   * output stays at the 3840x2160 source raster
#   * HEVC Main10 4:2:0 10-bit / 29.97 fps encoding, GPU NVENC or CPU x265
#   * 2/3-source fit layout and 4-source 2x2 layout match the preview grid
#   * the 1.44x zoom is exported and differs from the unzoomed view
#   * Crop-to-fill produces a full-frame layout
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_export_view.ps1

[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$ClipFolder = '',
    [string]$OutDir = '',
    [string]$FfmpegBin = '',
    [double]$Seconds = 0.3
)

$ErrorActionPreference = 'Stop'
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = Split-Path -Parent $scriptDir
if (-not $Exe) { $Exe = Join-Path $repo 'out\VideoCompareStudio-4K-HDR\VideoCompareStudio.exe' }
if (-not $OutDir) { $OutDir = Join-Path $repo 'out\verify-1219\export-view' }

# Discover the real 4K test folder without non-ASCII literals so Windows
# PowerShell 5 can read this file without a UTF-8 BOM. Pass -ClipFolder to
# use another data set.
if (-not $ClipFolder) {
    $found = @(Get-ChildItem -LiteralPath 'G:\tmp' -Directory -ErrorAction SilentlyContinue |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName '00_Luna_VID_20260627_154323_339.mp4') } |
        Select-Object -First 1)
    if ($found.Count -gt 0) { $ClipFolder = $found[0].FullName }
}
if (-not $ClipFolder -or -not (Test-Path -LiteralPath $ClipFolder -PathType Container)) {
    throw 'ClipFolder was not found. Pass -ClipFolder with the real 4K clip folder.'
}
if (-not $FfmpegBin) {
    $candidate = Join-Path (Split-Path -Parent $repo) 'ffmpeg-9.1-full_build-shared\bin'
    if (Test-Path -LiteralPath (Join-Path $candidate 'ffmpeg.exe')) { $FfmpegBin = $candidate }
    else {
        $foundFfmpeg = @(Get-ChildItem -Path (Join-Path $repo 'out\retired-player-executables') -Recurse -Filter ffmpeg.exe -ErrorAction SilentlyContinue |
            Select-Object -First 1)
        if ($foundFfmpeg.Count -gt 0) { $FfmpegBin = $foundFfmpeg[0].DirectoryName }
    }
}
if (-not $FfmpegBin) { throw 'FFmpeg was not found. Pass -FfmpegBin with the folder containing ffmpeg.exe.' }
$FfmpegBin = (Resolve-Path -LiteralPath $FfmpegBin).Path
$ffmpeg = Join-Path $FfmpegBin 'ffmpeg.exe'
$ffprobe = Join-Path $FfmpegBin 'ffprobe.exe'
if (-not (Test-Path -LiteralPath $ffmpeg) -or -not (Test-Path -LiteralPath $ffprobe)) {
    throw "ffmpeg.exe and ffprobe.exe are required in $FfmpegBin"
}
$Exe = [System.IO.Path]::GetFullPath($Exe)
$ClipFolder = (Resolve-Path -LiteralPath $ClipFolder).Path
$OutDir = [System.IO.Path]::GetFullPath($OutDir)
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "Executable not found: $Exe" }
if (Get-Process VideoCompareStudio -ErrorAction SilentlyContinue) {
    throw 'VideoCompareStudio is already running; close it before running the validator.'
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$clips = @(Get-ChildItem -LiteralPath $ClipFolder -File -Filter '00_*' |
    Sort-Object Name | Select-Object -First 4 | ForEach-Object { $_.FullName })
if ($clips.Count -lt 4) { throw "Need at least four 00_* clips in $ClipFolder" }

$script:checks = 0
$script:failures = 0
function Check([bool]$condition, [string]$message) {
    $script:checks++
    if ($condition) { Write-Host "PASS  $message" -ForegroundColor Green }
    else { $script:failures++; Write-Host "FAIL  $message" -ForegroundColor Red }
}

function Invoke-Captured([string]$FilePath, [string[]]$Arguments,
                         [string]$StdoutPath, [string]$StderrPath) {
    foreach ($p in @($StdoutPath, $StderrPath)) {
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force }
    }
    $process = Start-Process -FilePath $FilePath -ArgumentList $Arguments -PassThru -Wait `
        -RedirectStandardOutput $StdoutPath -RedirectStandardError $StderrPath
    $stdout = ''
    $stderr = ''
    if (Test-Path -LiteralPath $StdoutPath) {
        $text = Get-Content -LiteralPath $StdoutPath -Raw -ErrorAction SilentlyContinue
        if ($null -ne $text) { $stdout = $text.Trim() }
    }
    if (Test-Path -LiteralPath $StderrPath) {
        $text = Get-Content -LiteralPath $StderrPath -Raw -ErrorAction SilentlyContinue
        if ($null -ne $text) { $stderr = $text.Trim() }
    }
    return [pscustomobject]@{ ExitCode = $process.ExitCode; Stdout = $stdout; Stderr = $stderr }
}

function Get-FfprobeInfo([string]$path, [string]$tag) {
    $r = Invoke-Captured -FilePath $ffprobe -Arguments @(
        '-v', 'error', '-select_streams', 'v:0', '-count_frames',
        '-show_entries', 'stream=codec_name,profile,width,height,pix_fmt,avg_frame_rate,nb_read_frames,color_space,color_transfer,color_primaries',
        '-of', 'json', $path) `
        -StdoutPath (Join-Path $OutDir "$tag.ffprobe.json") `
        -StderrPath (Join-Path $OutDir "$tag.ffprobe.err.txt")
    if ($r.ExitCode -ne 0) { throw "ffprobe failed for $path ($($r.Stderr))" }
    return ($r.Stdout | ConvertFrom-Json)
}

function Get-CropRect([string]$path, [string]$tag) {
    $r = Invoke-Captured -FilePath $ffmpeg -Arguments @(
        '-hide_banner', '-loglevel', 'info', '-i', $path,
        '-vf', 'cropdetect=limit=64:round=16:skip=0', '-frames:v', '1', '-f', 'null', '-') `
        -StdoutPath (Join-Path $OutDir "$tag.crop.stdout.txt") `
        -StderrPath (Join-Path $OutDir "$tag.crop.stderr.txt")
    if ($r.ExitCode -ne 0) { throw "ffmpeg cropdetect failed for $path ($($r.Stderr))" }
    $m = [regex]::Match($r.Stderr, 'crop=(\d+):(\d+):(\d+):(\d+)')
    if (-not $m.Success) { throw "No cropdetect rectangle for $path" }
    return [pscustomobject]@{
        Width = [int]$m.Groups[1].Value
        Height = [int]$m.Groups[2].Value
        X = [int]$m.Groups[3].Value
        Y = [int]$m.Groups[4].Value
    }
}

function Get-TileHash([string]$path, [string]$tag, [int]$columns, [int]$rows,
                      [int]$slot, [int]$width, [int]$height) {
    $cellWidth = [int]($width / $columns)
    $cellHeight = [int]($height / $rows)
    $x = ($slot % $columns) * $cellWidth
    $y = [int][math]::Floor($slot / $columns) * $cellHeight
    $filter = "crop=${cellWidth}:${cellHeight}:${x}:${y},scale=320:180"
    $r = Invoke-Captured -FilePath $ffmpeg -Arguments @(
        '-hide_banner', '-loglevel', 'error', '-i', $path, '-vf', $filter,
        '-frames:v', '1', '-f', 'hash', '-hash', 'md5', '-') `
        -StdoutPath (Join-Path $OutDir "$tag.tile$slot.md5.txt") `
        -StderrPath (Join-Path $OutDir "$tag.tile$slot.md5.err.txt")
    if ($r.ExitCode -ne 0) { throw "ffmpeg tile hash failed for $path tile $slot" }
    $m = [regex]::Match($r.Stdout, 'MD5=([0-9a-fA-F]+)')
    if (-not $m.Success) { throw "No tile MD5 for $path tile $slot" }
    return $m.Groups[1].Value
}

function Get-PsnrAverage([string]$first, [string]$second, [string]$tag) {
    $r = Invoke-Captured -FilePath $ffmpeg -Arguments @(
        '-hide_banner', '-i', $first, '-i', $second, '-lavfi', 'psnr', '-f', 'null', '-') `
        -StdoutPath (Join-Path $OutDir "$tag.psnr.stdout.txt") `
        -StderrPath (Join-Path $OutDir "$tag.psnr.stderr.txt")
    if ($r.ExitCode -ne 0) { throw "ffmpeg PSNR failed for $tag ($($r.Stderr))" }
    $m = [regex]::Match($r.Stderr, 'average:([0-9.]+)')
    if (-not $m.Success) { throw "No PSNR average for $tag" }
    return [double]$m.Groups[1].Value
}

function Invoke-ViewExport([string]$name, [int]$count, [double]$scale,
                           [bool]$fill = $false) {
    $path = Join-Path $OutDir "$name.mp4"
    if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Force }
    $arguments = @(
        '--export-out', $path, '--export-view',
        '--export-start', '0',
        '--export-end', $Seconds.ToString('0.0###', [System.Globalization.CultureInfo]::InvariantCulture),
        '--export-view-scale', $scale.ToString('0.0###', [System.Globalization.CultureInfo]::InvariantCulture)
    )
    if ($fill) { $arguments += '--export-view-fill' }
    foreach ($clip in $clips[0..($count - 1)]) {
        $arguments += @('--export-input', $clip)
    }
    $r = Invoke-Captured -FilePath $Exe -Arguments $arguments `
        -StdoutPath (Join-Path $OutDir "$name.stdout.txt") `
        -StderrPath (Join-Path $OutDir "$name.stderr.txt")
    Check ($r.ExitCode -eq 0) "$name export exits with code 0 (got $($r.ExitCode))"
    if ($r.ExitCode -ne 0) { throw "$name export failed: $($r.Stderr)" }
    Check (Test-Path -LiteralPath $path) "$name output exists"
    if (-not (Test-Path -LiteralPath $path)) { throw "$name output missing" }

    $lines = @($r.Stdout -split "`r?`n" | Where-Object { $_ -ne '' })
    $metaLine = @($lines | Where-Object { $_ -match "`t" } | Select-Object -First 1)
    $fields = @()
    if ($metaLine.Count -gt 0) { $fields = $metaLine[0] -split "`t" }
    Check ($fields.Count -ge 5) "$name reports encoder, bit depth, size, fps and GPU/CPU"
    if ($fields.Count -ge 5) {
        Check ($fields[0] -eq 'hevc_nvenc' -or $fields[0] -eq 'libx265') `
            "$name uses an HEVC Main10-capable encoder ($($fields[0]))"
        Check ([int]$fields[1] -eq 10) "$name reports 10-bit encoding ($($fields[1]))"
        Check ($fields[2] -eq '3840x2160') "$name reports native 3840x2160 output ($($fields[2]))"
        Check ([math]::Abs([double]$fields[3] - 29.97) -lt 0.05) `
            "$name reports the highest source frame rate ($($fields[3]))"
        Check (($fields[4] -eq 'GPU' -and $fields[0] -eq 'hevc_nvenc') -or
               ($fields[4] -eq 'CPU' -and $fields[0] -eq 'libx265')) `
            "$name reports the matching execution unit ($($fields[4]))"
    }

    $info = Get-FfprobeInfo -path $path -tag $name
    $v = @($info.streams | Select-Object -First 1)
    if ($v.Count -eq 0) { throw "$name has no video stream" }
    $v = $v[0]
    Check ($v.codec_name -eq 'hevc') "$name output codec is HEVC ($($v.codec_name))"
    Check ($v.profile -eq 'Main 10') "$name output profile is Main 10 ($($v.profile))"
    Check ($v.pix_fmt -eq 'yuv420p10le') "$name output pixel format is 4:2:0 10-bit ($($v.pix_fmt))"
    Check ([int]$v.width -eq 3840 -and [int]$v.height -eq 2160) `
        "$name output is native 3840x2160 ($($v.width)x$($v.height))"
    $rate = $v.avg_frame_rate -split '/'
    $actualFps = [double]$rate[0] / [double]$rate[1]
    Check ([math]::Abs($actualFps - 29.97) -lt 0.05) "$name output is 29.97 fps ($actualFps)"
    $expectedFrames = [int][math]::Floor($Seconds * $actualFps + 0.5)
    Check ([int]$v.nb_read_frames -eq $expectedFrames) `
        "$name decoded frame count matches the requested range ($($v.nb_read_frames) vs $expectedFrames)"
    Check ($v.color_space -eq 'bt709' -and $v.color_transfer -eq 'bt709' -and $v.color_primaries -eq 'bt709') `
        "$name tags BT.709 color metadata"

    return [pscustomobject]@{
        Name = $name; Path = $path; Width = [int]$v.width; Height = [int]$v.height
        Fps = $actualFps; Frames = [int]$v.nb_read_frames
        Encoder = if ($fields.Count -ge 1) { $fields[0] } else { '' }
        Unit = if ($fields.Count -ge 5) { $fields[4] } else { '' }
    }
}

Write-Host "Exe: $Exe"
Write-Host "Clips: $ClipFolder (4K, first four 00_* files)"
Write-Host "Output: $OutDir"

$two = Invoke-ViewExport 'grid-2src' 2 1.0
$three = Invoke-ViewExport 'grid-3src' 3 1.0
$four = Invoke-ViewExport 'grid-4src' 4 1.0
$zoom = Invoke-ViewExport 'grid-4src-zoom144' 4 1.44
$fill = Invoke-ViewExport 'grid-2src-fill' 2 1.0 $true

# The preview grid uses 1x2 for two sources, 1x3 for three, and 2x2 for four.
# With Fit, the source-aspect content is centered: 1080 rows for two sources
# and 720 rows for three; four sources fill all 2160 rows. cropdetect rounds to
# a 16-pixel grid and the encoder adds a little noise, so allow 16 pixels.
$cropTwo = Get-CropRect -path $two.Path -tag 'grid-2src'
Check ($cropTwo.Width -eq 3840 -and [math]::Abs($cropTwo.Height - 1080) -le 16 -and
       [math]::Abs($cropTwo.Y - 540) -le 16) `
    "2-source Fit layout matches the preview (crop $($cropTwo.Width)x$($cropTwo.Height)+$($cropTwo.X)+$($cropTwo.Y))"
$cropThree = Get-CropRect -path $three.Path -tag 'grid-3src'
Check ($cropThree.Width -eq 3840 -and [math]::Abs($cropThree.Height - 720) -le 16 -and
       [math]::Abs($cropThree.Y - 720) -le 16) `
    "3-source Fit layout matches the preview (crop $($cropThree.Width)x$($cropThree.Height)+$($cropThree.X)+$($cropThree.Y))"
$cropFour = Get-CropRect -path $four.Path -tag 'grid-4src'
Check ($cropFour.Width -eq 3840 -and [math]::Abs($cropFour.Height - 2160) -le 16 -and
       $cropFour.Y -le 16) `
    "4-source 2x2 layout fills the native raster (crop $($cropFour.Width)x$($cropFour.Height)+$($cropFour.X)+$($cropFour.Y))"
$cropFill = Get-CropRect -path $fill.Path -tag 'grid-2src-fill'
Check ($cropFill.Width -eq 3840 -and [math]::Abs($cropFill.Height - 2160) -le 16) `
    "Crop-to-fill exports a full-frame 2-source layout (crop $($cropFill.Width)x$($cropFill.Height))"

foreach ($case in @(@{ Result = $two; Cols = 2; Rows = 1 },
                    @{ Result = $three; Cols = 3; Rows = 1 },
                    @{ Result = $four; Cols = 2; Rows = 2 })) {
    $r = $case.Result
    $hashes = @()
    $count = if ($r.Name -eq 'grid-2src') { 2 } elseif ($r.Name -eq 'grid-3src') { 3 } else { 4 }
    for ($slot = 0; $slot -lt $count; $slot++) {
        $hashes += Get-TileHash -path $r.Path -tag $r.Name -columns $case.Cols -rows $case.Rows `
            -slot $slot -width $r.Width -height $r.Height
    }
    Check (($hashes | Select-Object -Unique).Count -eq $count) `
        "$($r.Name) contains $count distinct source tiles"
}

# 1.44x zoom verification: the exported top-left tile must match the centered
# 1/1.44 crop of the original source, scaled with Lanczos, and differ from the
# unzoomed export. The real window uses linked views, so all four tiles use the
# same 1.44x view; checking the top-left tile covers the view math.
$tileWidth = [int]($four.Width / 2)
$tileHeight = [int]($four.Height / 2)
$actualZoomTile = Join-Path $OutDir 'zoom-actual-topleft.png'
$r = Invoke-Captured -FilePath $ffmpeg -Arguments @(
    '-hide_banner', '-loglevel', 'error', '-y', '-i', $zoom.Path,
    '-vf', "crop=${tileWidth}:${tileHeight}:0:0", '-frames:v', '1', $actualZoomTile) `
    -StdoutPath (Join-Path $OutDir 'zoom-actual.stdout.txt') `
    -StderrPath (Join-Path $OutDir 'zoom-actual.stderr.txt')
if ($r.ExitCode -ne 0) { throw "Could not extract the zoom tile: $($r.Stderr)" }

$cropWidth = [int][math]::Floor($four.Width / 1.44 + 0.5)
$cropHeight = [int][math]::Floor($four.Height / 1.44 + 0.5)
$cropLeft = [int][math]::Floor(($four.Width - $cropWidth) / 2.0 + 0.5)
$cropTop = [int][math]::Floor(($four.Height - $cropHeight) / 2.0 + 0.5)
$expectedZoomTile = Join-Path $OutDir 'zoom-expected-topleft.png'
$r = Invoke-Captured -FilePath $ffmpeg -Arguments @(
    '-hide_banner', '-loglevel', 'error', '-y', '-i', $clips[0],
    '-frames:v', '1', '-vf',
    "format=rgb24,crop=${cropWidth}:${cropHeight}:${cropLeft}:${cropTop},scale=${tileWidth}:${tileHeight}:flags=lanczos",
    $expectedZoomTile) `
    -StdoutPath (Join-Path $OutDir 'zoom-expected.stdout.txt') `
    -StderrPath (Join-Path $OutDir 'zoom-expected.stderr.txt')
if ($r.ExitCode -ne 0) { throw "Could not extract the zoom reference tile: $($r.Stderr)" }
$zoomPsnr = Get-PsnrAverage -first $actualZoomTile -second $expectedZoomTile -tag 'zoom144'
Check ($zoomPsnr -ge 32.0) "1.44x zoom export matches the centered source crop (PSNR $([math]::Round($zoomPsnr, 2)) dB)"
$unzoomHash = Get-TileHash -path $four.Path -tag 'grid-4src' -columns 2 -rows 2 -slot 0 `
    -width $four.Width -height $four.Height
$zoomHash = Get-TileHash -path $zoom.Path -tag 'grid-4src-zoom144' -columns 2 -rows 2 -slot 0 `
    -width $zoom.Width -height $zoom.Height
Check ($zoomHash -ne $unzoomHash) '1.44x zoom changes the exported picture'

Write-Host ''
$passed = $script:checks - $script:failures
Write-Host "Export view validation checks: $passed/$($script:checks) passed" -ForegroundColor Cyan
if ($script:failures -gt 0) { exit 1 }
