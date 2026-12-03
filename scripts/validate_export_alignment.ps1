# Verifies signed source offsets using decoded pixels and output duration.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$bin = Join-Path $root '..\ffmpeg-9.1-full_build-shared\bin'
$ffmpeg = Join-Path $bin 'ffmpeg.exe'
$ffprobe = Join-Path $bin 'ffprobe.exe'
$exe = Join-Path $root 'build\VideoCompareStudio.exe'
$out = Join-Path $root 'build\export_alignment'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$clip = Join-Path $out 'red-green-blue.mkv'
& $ffmpeg -v error -f lavfi -i 'color=red:s=96x64:r=24:d=1' -f lavfi -i 'color=green:s=96x64:r=24:d=1' -f lavfi -i 'color=blue:s=96x64:r=24:d=1' -filter_complex 'concat=n=3:v=1:a=0' -an -c:v ffv1 -y $clip
if ($LASTEXITCODE) { throw 'Could not generate alignment fixture' }
$mp4 = Join-Path $out 'aligned.mp4'
& $exe --export-out $mp4 --export-ref $clip --export-cand $clip --export-mode wipe --export-start 0 --export-end 3 --export-ref-offset -1 --export-cand-offset 1 | Out-Host
if ($LASTEXITCODE) { throw 'Aligned Wipe export failed' }
$raw = Join-Path $out 'aligned.rgb'
& $ffmpeg -v error -i $mp4 -frames:v 1 -pix_fmt rgb24 -f rawvideo -y $raw
if ($LASTEXITCODE) { throw 'Could not decode the exported frame' }
$pixels = [IO.File]::ReadAllBytes($raw)
$left = (32 * 96 + 24) * 3
$right = (32 * 96 + 72) * 3
if ($pixels[$left] -lt 200 -or $pixels[$left+2] -gt 50 -or $pixels[$right+2] -lt 200 -or $pixels[$right] -gt 50) {
    throw 'Expected red reference at 0 s and blue candidate at 2 s'
}
$duration = & $ffprobe -v error -show_entries format=duration -of csv=p=0 $mp4
if ($LASTEXITCODE -or [Math]::Abs([double]$duration - 1.0) -gt 0.05) { throw "Expected 1 s overlap; got $duration" }
Write-Output 'PASS: signed source offsets produce red/blue Wipe over exactly 1 s of overlap'

$rejected = Join-Path $out ([guid]::NewGuid().ToString() + '.mp4')
$stderr = Join-Path $out 'no-overlap.stderr'
$argsLine = '--export-out "{0}" --export-ref "{1}" --export-cand "{1}" --export-mode wipe --export-start 0 --export-end 3 --export-cand-offset 3' -f $rejected,$clip
$process = Start-Process -FilePath $exe -ArgumentList $argsLine -Wait -PassThru -RedirectStandardError $stderr
if ($process.ExitCode -eq 0 -or (Test-Path -LiteralPath $rejected) -or
    -not (Select-String -LiteralPath $stderr -SimpleMatch 'outside the available media duration' -Quiet)) {
    throw 'Expected a clear error and no output when the overlap is empty'
}
Write-Output 'PASS: touching source ranges are rejected without creating an MP4'
