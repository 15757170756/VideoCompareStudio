# Regression: a one-code-value SDR difference lost to 8-bit input conversion
# must remain visible in the exported Difference image.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$ffmpeg = Join-Path $root '..\ffmpeg-9.1-full_build-shared\bin\ffmpeg.exe'
$exe = Join-Path $root 'build\VideoCompareStudio.exe'
$out = Join-Path $root 'build\difference_precision'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$hashes = @()
foreach ($red in 512, 513) {
    $fixture = Join-Path $out "input-$red.mkv"
    & $ffmpeg -v error -f lavfi -i "color=s=96x64:r=24:d=1,format=gbrp10le,geq=r=${red}:g=512:b=512" -an -c:v ffv1 -y $fixture
    if ($LASTEXITCODE) { throw 'Could not generate the lossless 10-bit fixture' }
    $hashes += & $ffmpeg -v error -i $fixture -frames:v 1 -pix_fmt bgra -f md5 -
    if ($LASTEXITCODE) { throw 'Could not hash the 8-bit preview' }
}
if ($hashes.Count -ne 2 -or $hashes[0] -ne $hashes[1]) { throw '8-bit fixtures are not identical' }
$ref = Join-Path $out 'input-512.mkv'
$deps = Split-Path $root
$env:PATH = "$(Split-Path $ffmpeg);$deps\6.8.3\msvc2022_64\bin;$env:PATH"
$live = & (Join-Path $root 'build\test_native_roi.exe') --difference-rgb16 $ref (Join-Path $out 'input-513.mkv')
if ($LASTEXITCODE -or "$live" -notmatch 'Live Difference RGB (\d+),0,0') { throw "Live Difference failed: $live" }
$liveRed = [int]$Matches[1]
Write-Output $live
foreach ($red in 512, 513) {
    $mp4 = Join-Path $out "difference-$red.mp4"
    $rgb = Join-Path $out "difference-$red.rgb"
    & $exe --export-out $mp4 --export-start 0 --export-end 0.5 --export-mode difference --export-ref $ref --export-cand (Join-Path $out "input-$red.mkv") | Out-Host
    if ($LASTEXITCODE) { throw 'Difference export failed' }
    & $ffmpeg -v error -i $mp4 -frames:v 1 -pix_fmt rgb24 -f rawvideo -y $rgb
    if ($LASTEXITCODE) { throw 'Could not decode the exported frame' }
    $pixels = [IO.File]::ReadAllBytes($rgb)
    $center = (32 * 96 + 48) * 3
    $r = $pixels[$center]
    $g = $pixels[$center + 1]
    $b = $pixels[$center + 2]
    if (($red -eq 512 -and ($r -gt 1 -or $g -gt 1 -or $b -gt 1)) -or
        ($red -eq 513 -and ($r -lt 4 -or [Math]::Abs($r - $liveRed) -gt 3 -or $g -gt 3 -or $b -gt 3))) { throw "Unexpected center pixel: $r,$g,$b" }
    Write-Output "PASS: candidate $red produced center RGB $r,$g,$b"
}
