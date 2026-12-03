# Compare a same-source P5 overlay export with RPU-enabled and disabled SDR references.
param([Parameter(Mandatory)][string]$Clip)
$ErrorActionPreference = 'Stop'
$Clip = (Resolve-Path -LiteralPath $Clip).Path
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = Join-Path $root 'build'
$ffmpeg = Join-Path $root '..\ffmpeg-9.1-full_build-shared\bin\ffmpeg.exe'
$ffprobe = Join-Path (Split-Path $ffmpeg) 'ffprobe.exe'
$profile = & $ffprobe -v error -select_streams v:0 -show_streams -of json $Clip
if ($LASTEXITCODE) { throw 'Could not probe the source' }
$stream = ($profile | ConvertFrom-Json).streams[0]
if (-not ($stream.side_data_list | Where-Object { $_.dv_profile -eq 5 })) { throw 'Expected a Profile 5 clip' }
if ($stream.width -gt 4096 -or $stream.height -gt 4096 -or $stream.width % 2 -or $stream.height % 2) { throw 'Expected even source dimensions within the export limit' }
$out = Join-Path $build 'dv_export_validation'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$mp4 = Join-Path $out 'overlay.mp4'
& (Join-Path $build 'VideoCompareStudio.exe') --export-out $mp4 --export-ref $Clip --export-cand $Clip --export-mode overlay --export-start 0 --export-end 0.15 --export-max-dimension 4096 | Out-Host
if ($LASTEXITCODE) { throw 'Overlay export failed' }
$exported = Join-Path $out 'export.rgb'
& $ffmpeg -v error -i $mp4 -frames:v 1 -pix_fmt rgb24 -f rawvideo -y $exported
if ($LASTEXITCODE) { throw 'Could not decode export' }
$pixels = [IO.File]::ReadAllBytes($exported)
$errors = @()
foreach ($rpu in 0,1) {
    $reference = Join-Path $out "reference-$rpu.rgb"
    $filter = "libplacebo=tonemapping=bt.2390:range=tv:apply_dolbyvision=${rpu}:colorspace=bt709:color_primaries=bt709:color_trc=bt709:format=bgra,format=rgb24"
    & $ffmpeg -v error -i $Clip -frames:v 1 -vf $filter -f rawvideo -y $reference
    if ($LASTEXITCODE) { throw "Could not generate reference (RPU=$rpu)" }
    $expected = [IO.File]::ReadAllBytes($reference)
    if ($pixels.Length -ne $expected.Length -or $pixels.Length -lt 3000) { throw 'Invalid RGB frame size' }
    $sum = 0.0
    $count = 0
    for ($i = 0; $i -lt $pixels.Length; $i += 997) {
        $sum += [Math]::Abs([int]$pixels[$i] - [int]$expected[$i])
        $count++
    }
    $errors += $sum / $count
}
Write-Output ('P5 export MAE: RPU enabled {0:F2}, disabled {1:F2}' -f $errors[1],$errors[0])
if ($errors[1] -ge 12 -or $errors[0] - $errors[1] -lt 5) { throw 'Export does not match the RPU-enabled SDR reference closely enough' }
Write-Output 'PASS: P5 overlay export uses RPU tone mapping'

$stripped = Join-Path $out 'p5-without-rpu.mp4'
& $ffmpeg -v error -i $Clip -map 0:v:0 -c copy -bsf:v filter_units=remove_types=62 -strict unofficial -y $stripped
if ($LASTEXITCODE) { throw 'Could not strip RPU NAL units' }
$profileWithoutRpu = & $ffprobe -v error -select_streams v:0 -show_streams -of json $stripped
if ($LASTEXITCODE -or -not (($profileWithoutRpu | ConvertFrom-Json).streams[0].side_data_list | Where-Object { $_.dv_profile -eq 5 })) {
    throw 'The stripped fixture no longer signals Profile 5'
}
$rejected = Join-Path $out ([guid]::NewGuid().ToString() + '.mp4')
$stderr = Join-Path $out 'missing-rpu.stderr'
$exe = Join-Path $build 'VideoCompareStudio.exe'
$arguments = '--export-out "{0}" --export-ref "{1}" --export-cand "{2}" --export-mode overlay --export-start 0 --export-end 0.15' -f $rejected,$stripped,$Clip
$process = Start-Process -FilePath $exe -ArgumentList $arguments -Wait -PassThru -RedirectStandardError $stderr
if ($process.ExitCode -eq 0 -or (Test-Path -LiteralPath $rejected) -or
    -not (Select-String -Quiet -LiteralPath $stderr -SimpleMatch 'missing parsed RPU metadata')) {
    throw 'Expected rejection without an output file when a P5 frame has no RPU'
}
Write-Output 'PASS: P5 without RPU is rejected without producing an export'

# Reuse the same broken bitstream to exercise the independent playback guard.
$deps = Split-Path $root
$env:PATH = "$(Split-Path $ffmpeg);$deps\6.8.3\msvc2022_64\bin;$env:PATH"
& (Join-Path $build 'test_native_roi.exe') --reject-p5-without-rpu $stripped
if ($LASTEXITCODE) { throw 'Playback did not reject the P5 base layer' }
