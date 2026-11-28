param(
    [Parameter(Mandatory = $true)]
    [string]$InputPath,
    [string]$OutputPath = "",
    [switch]$AssumeSdr
)

$ErrorActionPreference = "Stop"

$resolvedInput = (Resolve-Path $InputPath).Path
if (-not $OutputPath) {
    $OutputPath = "$resolvedInput.vcsproxy.mp4"
}
$localFfmpeg = Join-Path $PSScriptRoot "ffmpeg.exe"
if (Test-Path $localFfmpeg) {
    $ffmpegPath = $localFfmpeg
} else {
    $ffmpegCommand = Get-Command "ffmpeg.exe" -ErrorAction SilentlyContinue
    if (-not $ffmpegCommand) {
        $ffmpegCommand = Get-Command "ffmpeg" -ErrorAction SilentlyContinue
    }
    $ffmpegPath = if ($ffmpegCommand) { $ffmpegCommand.Source } else { $null }
}
if (-not $ffmpegPath) {
    throw "ffmpeg.exe was not found beside this script or on PATH. Install an FFmpeg build with the required encoder."
}

# Proxies are preview-only. They must never be used for pixel-exact metrics.
# Preserve PQ/HLG transfer and 10-bit precision for HDR sources by using HEVC Main10 4:2:0.
$localProbe = Join-Path $PSScriptRoot "ffprobe.exe"
if (Test-Path $localProbe) {
    $probePath = $localProbe
} else {
    $probeCommand = Get-Command "ffprobe.exe" -ErrorAction SilentlyContinue
    if (-not $probeCommand) {
        $probeCommand = Get-Command "ffprobe" -ErrorAction SilentlyContinue
    }
    $probePath = if ($probeCommand) { $probeCommand.Source } else { $null }
}
if (-not $probePath) {
    throw "ffprobe.exe is required to classify HDR/SDR safely. Refusing to create an assumed 8-bit SDR proxy."
}
$isHdr = $false
$transfer = (& $probePath -v error -select_streams v:0 -show_entries stream=color_transfer -of default=noprint_wrappers=1:nokey=1 $resolvedInput | Out-String).Trim()
$isHdr = ($transfer -eq "smpte2084" -or $transfer -eq "arib-std-b67")
$knownSdrTransfers = @("bt709", "smpte170m", "iec61966-2-1", "gamma22", "gamma28", "smpte240m")
if (-not $isHdr -and $transfer -notin $knownSdrTransfers -and -not $AssumeSdr) {
    throw "Unrecognized or untagged transfer '$transfer'. Refusing an implicit 8-bit SDR proxy; use -AssumeSdr only if you have verified the source is SDR."
}

if ($isHdr) {
    $encoders = & $ffmpegPath -hide_banner -encoders 2>&1 | Out-String
    if ($encoders -notmatch "libx265") {
        throw "HDR proxy requested, but this FFmpeg build has no libx265 encoder. Refusing an implicit 8-bit SDR proxy."
    }
    $hdrTransfer = if ($transfer -eq "arib-std-b67") { "arib-std-b67" } else { "smpte2084" }
    & $ffmpegPath -y -i $resolvedInput -map 0:v:0 -an `
        -vf "scale='min(1920,iw)':-2:flags=lanczos,format=yuv420p10le" `
        -c:v libx265 -preset fast -crf 23 -profile:v main10 `
        -color_primaries bt2020 -color_trc $hdrTransfer -colorspace bt2020nc `
        -movflags +faststart $OutputPath
} else {
    & $ffmpegPath -y -i $resolvedInput -map 0:v:0 -an `
        -vf "scale='min(1920,iw)':-2:flags=lanczos,format=yuv420p" `
        -c:v libx264 -preset fast -crf 19 -pix_fmt yuv420p `
        -movflags +faststart $OutputPath
}

if ($LASTEXITCODE -ne 0) {
    throw "Proxy generation failed with exit code $LASTEXITCODE."
}
Write-Host "Preview proxy created: $OutputPath"
Write-Host "The proxy is for playback preview only, not PSNR/SSIM/Difference analysis."
