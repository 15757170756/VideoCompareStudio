# Counts distinct source PTS at successful D3D11 Present returns, not scan-out.
param([Parameter(Mandatory)][string]$Clip, [int]$Seconds = 75, [double]$SourceFps = 60, [switch]$RequireLoop, [string]$PortableDir)
$ErrorActionPreference = 'Stop'
$Clip = (Resolve-Path -LiteralPath $Clip).Path
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$deps = Split-Path $root
$third = Join-Path $deps 'third_party'
if ($PortableDir) {
    $exe = Join-Path (Resolve-Path -LiteralPath $PortableDir).Path 'VideoCompareStudio.exe'
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    $env:QT_PLUGIN_PATH = ''
} else {
    $exe = Join-Path $root 'build\interop-clang\VideoCompareStudio.exe'
    $env:PATH = "$third\build-libplacebo-d3d11-clang\src;$third\install\bin;$deps\ffmpeg-9.1-full_build-shared\bin;$deps\6.8.3\msvc2022_64\bin;$env:PATH"
    $env:QT_PLUGIN_PATH = "$deps\6.8.3\msvc2022_64\plugins"
}
$env:QT_FORCE_STDERR_LOGGING = '1'
$env:QT_MESSAGE_PATTERN = '%{time process} %{message}'
$env:VCS_TRACE_PRESENT = '1'
$env:VCS_NATIVE_PLACEBO_D3D11 = '1'
$env:VCS_UNIFIED_GRID = '0'
$build = Join-Path $root 'build'
$log = Join-Path $build ('dv-present-' + [guid]::NewGuid().ToString() + '.log')
$p = Start-Process $exe -ArgumentList @('--play', ('"' + $Clip + '"')) -RedirectStandardError $log -PassThru
try {
    if ($p.WaitForExit($Seconds * 1000)) { throw "Player exited early ($($p.ExitCode)); log: $log" }
} finally {
    if (!$p.HasExited) {
        $null = $p.CloseMainWindow()
        if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() }
    }
}
$dt = [Collections.Generic.List[double]]::new()
$prevT = 0.0
$prevPts = -1L
$skips = 0
$loops = 0
$uploads = 0
$loopGapMs = 0.0
$queueDrops = 0
$waits = [Collections.Generic.List[double]]::new()
$contextWaits = [Collections.Generic.List[double]]::new()
$dxgiSamples = 0
$firstDxgi = $null
$lastDxgi = $null
foreach ($line in [IO.File]::ReadLines($log)) {
    if ($line -match '^\s*(\d+\.\d+) VCS_DXGI_STATS (\d+) (\d+) (\d+)') {
        if ([double]$Matches[1] -ge 0.5) {
            $dxgiSamples++
            $lastDxgi = @([long]$Matches[2], [long]$Matches[3], [long]$Matches[4])
            if (!$firstDxgi) { $firstDxgi = $lastDxgi }
        }
        continue
    }
    if ($line -match '^\s*(\d+\.\d+) VCS_CONTEXT_WAIT (\d+)') {
        if ([double]$Matches[1] -ge 0.5) { $contextWaits.Add([double]$Matches[2] / 1000) }
        continue
    }
    if ($line -match '^\s*(\d+\.\d+) VCS_QUEUE_DROP ') {
        if ([double]$Matches[1] -ge 0.5) { $queueDrops++ }
        continue
    }
    if ($line -notmatch '^\s*(\d+\.\d+) VCS_PRESENT (native|upload) (\d+)(?: (\d+))?') { continue }
    if ($Matches[4] -and [double]$Matches[1] -ge 0.5) { $waits.Add([double]$Matches[4] / 1000) }
    $t = [double]$Matches[1]
    $pts = [long]$Matches[3]
    if ($Matches[2] -eq 'upload') { $uploads++ }
    if ($t -lt 0.5 -or $pts -eq $prevPts) { continue }
    if ($prevPts -ge 0) {
        $gap = ($t - $prevT) * 1000
        if ($pts -lt $prevPts) { $loops++; $loopGapMs = [math]::Max($loopGapMs, $gap) }
        else {
            $dt.Add($gap)
            $skips += [math]::Max(0, [math]::Round(($pts - $prevPts) * $SourceFps / 1e6) - 1)
        }
    }
    $prevT = $t
    $prevPts = $pts
}
if ($dt.Count -eq 0) { throw "No frame intervals recorded; log: $log" }
$ordered = @($dt | Sort-Object)
$m = $dt | Measure-Object -Average -Maximum
[pscustomobject]@{ Fps = [math]::Round(1000 / $m.Average, 2); Intervals = $dt.Count; Skipped = $skips; P95ms = [math]::Round($ordered[[math]::Ceiling($dt.Count * 0.95) - 1], 2); MaxMs = [math]::Round($m.Maximum, 2); Loops = $loops; LoopGapMs = [math]::Round($loopGapMs, 2); CpuUploads = $uploads; Log = $log } | Format-List
$sortedWaits = @($waits | Sort-Object)
if ($sortedWaits.Count) {
    'Queue drops: {0}; Present wait P95: {1:F2} ms; max: {2:F2} ms' -f $queueDrops, $sortedWaits[[math]::Ceiling($sortedWaits.Count * 0.95)-1], $sortedWaits[-1]
}
$sortedContextWaits = @($contextWaits | Sort-Object)
if ($sortedContextWaits.Count) {
    'Render context lock wait P95: {0:F2} ms; max: {1:F2} ms' -f $sortedContextWaits[[math]::Ceiling($sortedContextWaits.Count * 0.95)-1], $sortedContextWaits[-1]
}
if ($dxgiSamples -gt 1) {
    'DXGI samples: {0}; submitted index delta: {1}; reported present index delta: {2}; refresh index delta: {3} (not a displayed-frame count)' -f $dxgiSamples, ($lastDxgi[0] - $firstDxgi[0]), ($lastDxgi[1] - $firstDxgi[1]), ($lastDxgi[2] - $firstDxgi[2])
}
if ($uploads -gt 0 -or ($RequireLoop -and $loops -eq 0)) { throw 'Unexpected CPU upload or no loop observed' }
