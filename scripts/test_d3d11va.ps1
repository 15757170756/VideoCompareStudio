[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$InputFile,
    [ValidateSet('D3D11VA', 'Software')]
    [string]$Mode = 'D3D11VA',
    [string]$FfmpegPath = 'ffmpeg'
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $InputFile)) {
    throw "Input file not found: $InputFile"
}

$resolved = Get-Command $FfmpegPath -ErrorAction SilentlyContinue
if (-not $resolved) {
    throw "FFmpeg executable not found: $FfmpegPath"
}
$ffmpeg = $resolved.Source

$ffArgs = @('-hide_banner', '-benchmark', '-stats', '-loglevel', 'verbose')
if ($Mode -eq 'D3D11VA') {
    $ffArgs += @('-hwaccel', 'd3d11va')
} else {
    $ffArgs += @('-hwaccel', 'none')
}
$ffArgs += @('-i', $InputFile, '-map', '0:v:0', '-an', '-sn', '-dn', '-f', 'null', 'NUL')

Write-Host "Mode: $Mode"
Write-Host "Input: $InputFile"
Write-Host 'This smoke test validates FFmpeg decode. It does not validate the application zero-copy renderer.'
& $ffmpeg @ffArgs
$exitCode = $LASTEXITCODE
if ($exitCode -ne 0) {
    throw "FFmpeg decode smoke test failed (exit code $exitCode)."
}
Write-Host "Decode smoke test passed for mode $Mode." -ForegroundColor Green
