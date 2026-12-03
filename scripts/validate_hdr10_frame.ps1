# Numeric check: the application's HDR10 PQ frame must match the ffmpeg
# libplacebo CLI reference rendered with identical filter arguments.
param(
    [string]$Clip = 'E:\HuaWei\dji_pocket4p\dji_export_20260712_105316_1783824796171_compose_0.MOV',
    [switch]$HardwareOnly
)
$ErrorActionPreference = 'Stop'
$Clip = (Resolve-Path -LiteralPath $Clip).Path
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = Join-Path $root 'build'
$exe = Join-Path $build 'test_native_roi.exe'
$second = Join-Path $build 'testmedia\clipB_1080p25.mp4'
$dumpDir = Join-Path $build 'testmedia\hdr10_validation'
$ffmpeg = 'F:\GitHub_Repository\video_cmp\ffmpeg-9.1-full_build-shared\bin\ffmpeg.exe'
$requiredFiles = @($exe, $Clip, $ffmpeg)
if (-not $HardwareOnly) { $requiredFiles += $second }
foreach ($required in $requiredFiles) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing: $required" }
}
New-Item -ItemType Directory -Force -Path $dumpDir | Out-Null
$appRaw = Join-Path $dumpDir 'app_pq.raw'
$refRaw = Join-Path $dumpDir 'ffmpeg_pq.raw'
Remove-Item -LiteralPath $appRaw, $refRaw -ErrorAction SilentlyContinue

$env:PATH = "F:\GitHub_Repository\video_cmp\6.8.3\msvc2022_64\bin;$env:PATH"
$hardwareRaw = Join-Path $dumpDir 'app_pq_d3d11va.raw'
$appDumps = @($hardwareRaw)
if ($HardwareOnly) {
    & $exe --hdr-hardware $Clip $hardwareRaw | Out-Host
} else {
    $appDumps = @($appRaw, $hardwareRaw)
    & $exe $Clip $second $appRaw $hardwareRaw | Out-Host
}
if ($LASTEXITCODE -ne 0) { throw "Application HDR10 dump failed (exit $LASTEXITCODE)" }

$filter = 'libplacebo=tonemapping=bt.2390:range=tv:apply_dolbyvision=1:colorspace=bt2020nc:color_primaries=bt2020:color_trc=smpte2084:format=x2rgb10le'
& $ffmpeg -hide_banner -loglevel error -i $clip -frames:v 1 -vf $filter -f rawvideo -pix_fmt x2rgb10le -y $refRaw
if ($LASTEXITCODE -ne 0) { throw "ffmpeg reference render failed (exit $LASTEXITCODE)" }

$refWithoutRpu = Join-Path $dumpDir 'ffmpeg_pq_without_rpu.raw'
$filterWithoutRpu = $filter.Replace('apply_dolbyvision=1', 'apply_dolbyvision=0')
& $ffmpeg -hide_banner -loglevel error -i $clip -frames:v 1 -vf $filterWithoutRpu -f rawvideo -pix_fmt x2rgb10le -y $refWithoutRpu
if ($LASTEXITCODE -ne 0) { throw "ffmpeg RPU-disabled reference render failed (exit $LASTEXITCODE)" }

$refBytes = [System.IO.File]::ReadAllBytes($refRaw)
$refWithoutRpuBytes = [System.IO.File]::ReadAllBytes($refWithoutRpu)
if ($refBytes.Length -ne $refWithoutRpuBytes.Length) { throw 'Reference sizes differ' }
$checks = 0
$failures = 0
function Check([bool]$condition, [string]$message) {
    $script:checks++
    if ($condition) { Write-Host "PASS  $message" -ForegroundColor Green }
    else { $script:failures++; Write-Host "FAIL  $message" -ForegroundColor Red }
}

foreach ($appDump in $appDumps) {
    Write-Host "Comparing $(Split-Path -Leaf $appDump) to the FFmpeg reference"
    $appBytes = [System.IO.File]::ReadAllBytes($appDump)
    Check ($appBytes.Length -eq $refBytes.Length) "Raw sizes match ($($appBytes.Length) vs $($refBytes.Length) bytes)"
    Check ($appBytes.Length -gt 0) "Raw dumps are non-empty"
    if ($appBytes.Length -ne $refBytes.Length) { exit 1 }

    $pixels = [int]($appBytes.Length / 4)
    $step = [Math]::Max(1, [int][Math]::Floor($pixels / 2000))
    $sumDiff = 0.0
    $sumWithRpuDisabled = 0.0
    $samples = 0
    $maxDiff = 0
    for ($p = 0; $p -lt $pixels; $p += $step) {
        $offset = $p * 4
        $va = [BitConverter]::ToUInt32($appBytes, $offset)
        $vb = [BitConverter]::ToUInt32($refBytes, $offset)
        $vc = [BitConverter]::ToUInt32($refWithoutRpuBytes, $offset)
        foreach ($shift in 20, 10, 0) {
            $da = (($va -shr $shift) -band 0x3FF)
            $db = (($vb -shr $shift) -band 0x3FF)
            $d = [math]::Abs($da - $db)
            $sumDiff += $d
            $sumWithRpuDisabled += [math]::Abs($da - (($vc -shr $shift) -band 0x3FF))
            if ($d -gt $maxDiff) { $maxDiff = $d }
            $samples++
        }
    }
    $mae = $sumDiff / [math]::Max(1, $samples)
    Check ($samples -gt 1000) "Sampled enough channels ($samples)"
    Check ($mae -lt 12.0) ("10-bit channel MAE {0:N2} is below 12 code values" -f $mae)
    Check ($maxDiff -le 64) ("Worst sampled channel delta {0} is within 64 code values" -f $maxDiff)
    $maeRpuDisabled = $sumWithRpuDisabled / [math]::Max(1, $samples)
    Check ($maeRpuDisabled -gt $mae + 1.0) ("RPU-enabled reference matches more closely ({0:N2} vs {1:N2})" -f $mae, $maeRpuDisabled)
}

Write-Host ''
Write-Host ("HDR10 frame checks: {0}/{1} passed" -f ($checks - $failures), $checks) -ForegroundColor Cyan
if ($failures -gt 0) { exit 1 }
exit 0
