[CmdletBinding()]
param(
    [Parameter(Mandatory = $false)]
    [string]$InputFile
)

$ErrorActionPreference = 'Continue'

function Write-Section([string]$Title) {
    Write-Host "`n=== $Title ===" -ForegroundColor Cyan
}

function Get-CommandPath([string]$Name) {
    $command = Get-Command $Name -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    return $null
}

Write-Section 'Operating system'
Get-CimInstance Win32_OperatingSystem | Select-Object Caption, Version, OSArchitecture | Format-List

Write-Section 'NVIDIA GPU / driver'
$nvidiaSmi = Get-CommandPath 'nvidia-smi'
if ($nvidiaSmi) {
    & $nvidiaSmi --query-gpu=name,driver_version,memory.total,pci.device_id --format=csv,noheader
} else {
    Write-Warning 'nvidia-smi was not found. Install/update the NVIDIA driver or add its folder to PATH.'
}

Write-Section 'FFmpeg tools'
$ffmpeg = Get-CommandPath 'ffmpeg'
$ffprobe = Get-CommandPath 'ffprobe'
if (-not $ffmpeg) {
    Write-Warning 'ffmpeg was not found on PATH. Set FFMPEG_ROOT and add its bin folder to PATH.'
} else {
    & $ffmpeg -hide_banner -version | Select-Object -First 3
    Write-Host "`nHardware acceleration methods:"
    $hwaccels = & $ffmpeg -hide_banner -hwaccels 2>&1
    $hwaccels | ForEach-Object { Write-Host $_ }
    if (($hwaccels -join "`n") -match '(?i)d3d11va') {
        Write-Host 'D3D11VA is present in this FFmpeg build.' -ForegroundColor Green
    } else {
        Write-Warning 'This FFmpeg build does not list D3D11VA. The application cannot use FFmpeg D3D11VA until a compatible build is installed.'
    }

    Write-Host "`nRelevant decoders:"
    & $ffmpeg -hide_banner -decoders 2>&1 | Select-String -Pattern 'h264|hevc|av1'
    Write-Host "`nNVENC encoders:"
    & $ffmpeg -hide_banner -encoders 2>&1 | Select-String -Pattern 'nvenc'
}

if ($InputFile) {
    Write-Section 'Input stream metadata'
    if (-not (Test-Path -LiteralPath $InputFile)) {
        Write-Warning "Input file not found: $InputFile"
    } elseif (-not $ffprobe) {
        Write-Warning 'ffprobe was not found; cannot inspect input stream metadata.'
    } else {
        $entries = 'stream=codec_name,profile,width,height,pix_fmt,bits_per_raw_sample,avg_frame_rate,r_frame_rate,color_primaries,color_transfer,color_space,color_range'
        $json = & $ffprobe -v error -select_streams v:0 -show_entries $entries -of json $InputFile
        if ($LASTEXITCODE -eq 0) {
            try {
                ($json | ConvertFrom-Json).streams | Format-List
            } catch {
                Write-Warning 'ffprobe returned output that could not be parsed as JSON.'
                $json
            }
        } else {
            Write-Warning 'ffprobe failed to inspect the selected file.'
            $json
        }
    }
}

Write-Section 'Interpretation'
Write-Host 'D3D11VA listed by ffmpeg means the FFmpeg build has the API path; it does not guarantee every codec profile is supported by the GPU.'
Write-Host 'The application performs per-stream decoder negotiation and software fallback. Verify the actual mode in each video tile after opening a source.'
