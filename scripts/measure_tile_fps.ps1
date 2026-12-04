# Measures distinct presented frames per tile and optionally process memory.
param(
    [Parameter(Mandatory)][string]$Clip,
    [ValidateRange(1, 8)][int]$Tiles = 1,
    [ValidateRange(5, 3600)][int]$Seconds = 20,
    [string]$Executable,
    [switch]$Unified,
    [switch]$Automatic,
    [switch]$Maximized,
    [switch]$Portable,
    [switch]$Resources,
    [switch]$TraceContention,
    [ValidateRange(0, 240)][double]$MinimumFps = 0
)
$ErrorActionPreference = 'Stop'
$Clip = (Resolve-Path -LiteralPath $Clip).Path
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$deps = Split-Path $root
$t = Join-Path $deps 'third_party'
if ($Portable) {
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    $env:QT_PLUGIN_PATH = ''
} else {
    $env:PATH = "$t\build-libplacebo-d3d11-clang\src;$t\install\bin;$deps\ffmpeg-9.1-full_build-shared\bin;$deps\6.8.3\msvc2022_64\bin;$env:PATH"
    $env:QT_PLUGIN_PATH = "$deps\6.8.3\msvc2022_64\plugins"
}
$env:QT_FORCE_STDERR_LOGGING = '1'
$env:QT_MESSAGE_PATTERN = '%{time process} %{message}'
# Mode 2 records grid submissions and pool allocations without logging waits
# from all four decoder workers during the timed run.
$env:VCS_TRACE_PRESENT = if ($TraceContention) { '1' } else { '2' }
$env:VCS_NATIVE_PLACEBO_D3D11 = if ($Portable) { $null } else { '1' }
$env:VCS_UNIFIED_GRID = if ($Automatic) { $null } elseif ($Unified) { '1' } else { '0' }
$build = Join-Path $root 'build'
if (!$Executable) { $Executable = Join-Path $build 'interop-clang\VideoCompareStudio.exe' }
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$log = Join-Path (Split-Path $Executable) ('tiles-' + [guid]::NewGuid().ToString() + '.log')
$launchArgs = @('--play')
if ($Maximized) { $launchArgs += '--maximized' }
for ($i = 0; $i -lt $Tiles; ++$i) { $launchArgs += @('--slot', "$($i + 1)", ('"' + $Clip + '"')) }
$p = Start-Process $Executable -ArgumentList $launchArgs -RedirectStandardError $log -PassThru
try {
    $elapsed = [Diagnostics.Stopwatch]::StartNew()
    do {
        $waitMs = [math]::Max(1, [int]($Seconds * 1000 - $elapsed.ElapsedMilliseconds))
        if ($Resources) { $waitMs = [math]::Min($waitMs, 5000) }
        if ($p.WaitForExit($waitMs)) { throw "Player exited early ($($p.ExitCode)); log: $log" }
        if ($Resources) {
            $p.Refresh()
            $gpu = Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory |
                Where-Object { $_.Name -like "pid_$($p.Id)_*" }
            $dedicated = ($gpu | Measure-Object DedicatedUsage -Sum).Sum
            $shared = ($gpu | Measure-Object SharedUsage -Sum).Sum
            't={0:N1}s | resident RAM {1:N0} MiB | private commit {2:N0} MiB | dedicated {3:N0} MiB | shared GPU {4:N0} MiB' -f
                $elapsed.Elapsed.TotalSeconds, ($p.WorkingSet64 / 1MB), ($p.PrivateMemorySize64 / 1MB),
                ($dedicated / 1MB), ($shared / 1MB)
        }
    } while ($elapsed.Elapsed.TotalSeconds -lt $Seconds)
} finally {
    if (!$p.HasExited) { $null = $p.CloseMainWindow(); if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() } }
}
$lockMax = 0.0
$slots = @{}
$allocations = 0
function Add-Sample($slot, $pts, $time, $route) {
    if ($time -lt 2.0) { return }
    if (!$slots.ContainsKey($slot)) {
        $slots[$slot] = @{
            First = $time; Last = $time; Pts = $pts; Fallback = 0
            Gaps = [Collections.Generic.List[double]]::new()
        }
    }
    $row = $slots[$slot]
    if ($route -eq 'fallback') { $row.Fallback++ }
    if ($pts -ne $row.Pts) {
        $row.Gaps.Add(($time - $row.Last) * 1000)
        $row.Last = $time
        $row.Pts = $pts
    }
}
foreach ($line in [IO.File]::ReadLines($log)) {
    if ($line -match '^\s*(\d+\.\d+) VCS_UNIFIED_PRESENT \d+(.*)$') {
        $time = [double]$Matches[1]
        foreach ($sample in [regex]::Matches($Matches[2], '(\d+):(\d+)(?::(native|d3d11|fallback))?')) {
            Add-Sample ([int]$sample.Groups[1].Value) ([long]$sample.Groups[2].Value) $time $sample.Groups[3].Value
        }
    } elseif (!$Unified -and $line -match '^\s*(\d+\.\d+) VCS_GRID_TILE ([A-H]) (native|fallback|other) (\d+)') {
        Add-Sample (([int][char]$Matches[2]) - [int][char]'A') ([long]$Matches[4]) ([double]$Matches[1]) $Matches[3]
    } elseif ($line -match 'VCS_NATIVE_TARGET_ALLOC ') {
        $allocations++
    } elseif ($line -match '^\s*(\d+\.\d+) VCS_PLACEBO_SLOW lock_us=(\d+)') {
        $lockMax = [math]::Max($lockMax, [double]$Matches[2] / 1000)
    }
}
Write-Output "Log: $log"
Get-Content -LiteralPath $log | Select-String -Pattern 'VCS_DECODER_POOL ' | Select-Object -ExpandProperty Line
"Native preview texture allocations: $allocations"
$belowMinimum = $false
for ($slot = 0; $slot -lt $Tiles; ++$slot) {
    $row = $slots[$slot]
    if (!$row -or !$row.Gaps.Count -or $row.Last - $row.First -lt ($Seconds - 2) * 0.7) {
        throw "Tile $($slot + 1) did not sustain presentations through the sample window"
    }
    $fps = $row.Gaps.Count / ($row.Last - $row.First)
    $gaps = @($row.Gaps | Sort-Object)
    $p95 = $gaps[[math]::Ceiling($gaps.Count * 0.95) - 1]
    'Tile {0}: {1:N2} distinct frames/s, P95 gap {2:N1} ms, longest gap {3:N1} ms, fallback presents {4}' -f ($slot + 1), $fps, $p95, $gaps[-1], $row.Fallback
    if ($fps -lt $MinimumFps) { $belowMinimum = $true }
}
if ($belowMinimum) { throw "A tile missed the $MinimumFps fps target" }
if ($TraceContention) {
    'Max logged libplacebo lock wait: {0:N1} ms' -f $lockMax
}
