# Measures distinct presented frames per tile and optionally process memory.
param(
    [Parameter(Mandatory)][string[]]$Clip,
    [ValidateRange(1, 8)][int]$Tiles = 1,
    [ValidateRange(5, 3600)][int]$Seconds = 20,
    [string]$Executable,
    [string]$LogDirectory,
    [switch]$Unified,
    [switch]$Automatic,
    [switch]$Maximized,
    [switch]$Portable,
    [switch]$Resources,
    [switch]$TraceContention,
    [switch]$TraceStages,
    [ValidateRange(0, 240)][double]$MinimumFps = 0,
    [ValidateRange(0, 60000)][double]$MaximumGapMs = 0,
    [switch]$RequireNativeHdr,
    [ValidateCount(2, 2)][ValidateRange(1, 8)][int[]]$CompareTiles
)
$ErrorActionPreference = 'Stop'
if ($Clip.Count -ne 1 -and $Clip.Count -ne $Tiles) {
    throw "Pass one clip to repeat, or $Tiles clips for the individual tiles"
}
$clipPaths = @($Clip | ForEach-Object { (Resolve-Path -LiteralPath $_).Path })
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
$env:VCS_TRACE_STAGES = if ($TraceStages) { '1' } else { $null }
$env:VCS_NATIVE_PLACEBO_D3D11 = if ($Portable) { $null } else { '1' }
$env:VCS_UNIFIED_GRID = if ($Automatic) { $null } elseif ($Unified) { '1' } else { '0' }
$build = Join-Path $root 'build'
if (!$Executable) { $Executable = Join-Path $build 'interop-clang\VideoCompareStudio.exe' }
$Executable = (Resolve-Path -LiteralPath $Executable).Path
if (!$LogDirectory) { $LogDirectory = Split-Path $Executable }
$LogDirectory = (Resolve-Path -LiteralPath $LogDirectory).Path
$log = Join-Path $LogDirectory ('tiles-' + [guid]::NewGuid().ToString() + '.log')
$launchArgs = @('--play')
if ($Maximized) { $launchArgs += '--maximized' }
if ($CompareTiles) {
    if ($CompareTiles[0] -eq $CompareTiles[1] -or ($CompareTiles | Where-Object { $_ -gt $Tiles })) {
        throw 'Choose two different slots within the loaded tiles.'
    }
    $launchArgs += @('--compare-tiles', "$($CompareTiles[0])", "$($CompareTiles[1])")
}
for ($i = 0; $i -lt $Tiles; ++$i) {
    $path = $clipPaths[$i % $clipPaths.Count]
    $launchArgs += @('--slot', "$($i + 1)", ('"' + $path + '"'))
}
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
$firstGridTime = $null
$firstSecond = @{}
$motion = @{}
$allocations = 0
$stageSamples = @{}
$lastPresent = $null
$hasUnifiedPresents = Select-String -LiteralPath $log -Pattern 'VCS_UNIFIED_PRESENT |VCS_BUFFERED_PRESENT ' -Quiet
function Add-StageSample($stage, $microseconds) {
    if (!$stageSamples.ContainsKey($stage)) {
        $stageSamples[$stage] = [Collections.Generic.List[double]]::new()
    }
    $stageSamples[$stage].Add($microseconds / 1000)
}
function Add-Sample($slot, $pts, $time, $route) {
    if ($time -lt 2.0) { return }
    if (!$slots.ContainsKey($slot)) {
        $slots[$slot] = @{
            First = $time; Last = $time; Pts = $pts; Fallback = 0; OtherRoute = 0
            Gaps = [Collections.Generic.List[double]]::new()
        }
    }
    $row = $slots[$slot]
    if ($route -eq 'fallback') { $row.Fallback++ }
    if ($route -ne 'native') { $row.OtherRoute++ }
    if ($pts -ne $row.Pts) {
        $row.Gaps.Add(($time - $row.Last) * 1000)
        $row.Last = $time
        $row.Pts = $pts
    }
}
foreach ($line in [IO.File]::ReadLines($log)) {
    if ($line -match '(?:^| )VCS_BUFFERED_PRESENT (\d+) \d+(.*)$') {
        $time = [double]$Matches[1] / 1e6
        $samples = [regex]::Matches($Matches[2], '(\d+):(\d+)(?::(native|d3d11|fallback))?')
        if ($null -eq $firstGridTime -and $samples.Count -eq $Tiles) { $firstGridTime = $time }
        foreach ($sample in $samples) {
            if ($null -ne $firstGridTime -and $time -lt $firstGridTime + 1.0) {
                $id = [int]$sample.Groups[1].Value
                if (!$firstSecond.ContainsKey($id)) { $firstSecond[$id] = [Collections.Generic.HashSet[long]]::new() }
                [void]$firstSecond[$id].Add([long]$sample.Groups[2].Value)
            }
            if ($null -ne $firstGridTime -and $time -lt $firstGridTime + 2.0) {
                $id = [int]$sample.Groups[1].Value
                $pts = [long]$sample.Groups[2].Value
                if (!$motion.ContainsKey($id)) {
                    $motion[$id] = @{ Initial = $pts; Start = $null; Frames = [Collections.Generic.HashSet[long]]::new() }
                }
                $metric = $motion[$id]
                if ($null -eq $metric.Start -and $pts -ne $metric.Initial) { $metric.Start = $time }
                if ($null -ne $metric.Start -and $time -lt $metric.Start + 1.0) { [void]$metric.Frames.Add($pts) }
            }
            Add-Sample ([int]$sample.Groups[1].Value) ([long]$sample.Groups[2].Value) $time $sample.Groups[3].Value
        }
    } elseif ($line -match '^\s*(\d+\.\d+) VCS_UNIFIED_PRESENT (\d+)(.*)$') {
        $time = [double]$Matches[1]
        if ($TraceStages -and $time -ge 2.0) {
            Add-StageSample 'DXGI Present call' ([double]$Matches[2])
            if ($null -ne $lastPresent) {
                Add-StageSample 'Accepted DXGI present gap (includes repeats)' (($time - $lastPresent) * 1e6)
            }
            $lastPresent = $time
        }
        foreach ($sample in [regex]::Matches($Matches[3], '(\d+):(\d+)(?::(native|d3d11|fallback))?')) {
            Add-Sample ([int]$sample.Groups[1].Value) ([long]$sample.Groups[2].Value) $time $sample.Groups[3].Value
        }
    } elseif (!$hasUnifiedPresents -and !$Unified -and $line -match '^\s*(\d+\.\d+) VCS_GRID_TILE ([A-H]) (native|fallback|other) (\d+)') {
        Add-Sample (([int][char]$Matches[2]) - [int][char]'A') ([long]$Matches[4]) ([double]$Matches[1]) $Matches[3]
    } elseif ($line -match 'VCS_NATIVE_TARGET_ALLOC ') {
        $allocations++
    } elseif ($line -match '^\s*(\d+\.\d+) VCS_PLACEBO_SLOW lock_us=(\d+) call_us=(\d+)') {
        $lockMax = [math]::Max($lockMax, [double]$Matches[2] / 1000)
        if ($TraceStages -and [double]$Matches[1] -ge 2.0) {
            if ([double]$Matches[2] -ge 3000) { Add-StageSample 'HDR mapper context wait >=3 ms' ([double]$Matches[2]) }
            if ([double]$Matches[3] -ge 5000) { Add-StageSample 'HDR mapper CPU submission >=5 ms' ([double]$Matches[3]) }
        }
    } elseif ($TraceStages -and $line -match '^\s*(\d+\.\d+) VCS_STAGE (\w+) (.*)$' -and [double]$Matches[1] -ge 2.0) {
        $fields = $Matches[3] -split ' '
        switch ($Matches[2]) {
            'decode_lock' { Add-StageSample 'FFmpeg shared context wait >=3 ms' ([double]$fields[0]) }
            'decode_delivery' {
                if ([double]$fields[1] -ge 12000) { Add-StageSample 'Decoder generation >=12 ms' ([double]$fields[1]) }
                if ([double]$fields[2] -ge 28000) { Add-StageSample 'Decoder queue wait >=28 ms' ([double]$fields[2]) }
            }
            'compose' {
                if ([double]$fields[0] -ge 3000) { Add-StageSample 'Compositor context retry span >=3 ms' ([double]$fields[0]) }
                if ([double]$fields[1] -ge 5000) { Add-StageSample 'Compositor submission >=5 ms' ([double]$fields[1]) }
            }
            'ui_gap' { Add-StageSample 'UI timer gap >=18 ms' ([double]$fields[0]) }
        }
    }
}
Write-Output "Log: $log"
if ($CompareTiles -and !(Select-String -LiteralPath $log -SimpleMatch "VCS_COMPARE_SELECTED $($CompareTiles[0]) $($CompareTiles[1])" -Quiet)) {
    throw 'The requested compare borders were not selected.'
}
Get-Content -LiteralPath $log | Select-String -Pattern 'VCS_DECODER_POOL ' | Select-Object -ExpandProperty Line
"Native preview texture allocations: $allocations"
$violations = @()
for ($slot = 0; $slot -lt $Tiles; ++$slot) {
    $row = $slots[$slot]
    if (!$row -or !$row.Gaps.Count -or $row.Last - $row.First -lt ($Seconds - 2) * 0.7) {
        throw "Tile $($slot + 1) did not sustain presentations through the sample window"
    }
    $fps = $row.Gaps.Count / ($row.Last - $row.First)
    $gaps = @($row.Gaps | Sort-Object)
    $p95 = $gaps[[math]::Ceiling($gaps.Count * 0.95) - 1]
    if ($firstSecond.ContainsKey($slot)) {
        'Startup tile {0}: {1} distinct PTS in first second after all tiles appeared' -f ($slot + 1), $firstSecond[$slot].Count
        $metric = $motion[$slot]
        if ($null -ne $metric.Start -and $metric.Start -lt $firstGridTime + 1.0) {
            'Motion tile {0}: first PTS change after {1:N1} ms, then {2} distinct PTS in one second' -f ($slot + 1), (($metric.Start - $firstGridTime) * 1000), $metric.Frames.Count
        }
    }
    'Tile {0}: {1:N2} distinct frames/s, P95 gap {2:N1} ms, longest gap {3:N1} ms, fallback presents {4}' -f ($slot + 1), $fps, $p95, $gaps[-1], $row.Fallback
    if ($fps -lt $MinimumFps) { $violations += "Tile $($slot + 1) missed $MinimumFps fps" }
    if ($MaximumGapMs -gt 0 -and $gaps[-1] -gt $MaximumGapMs) {
        $violations += "Tile $($slot + 1) exceeded the $MaximumGapMs ms gap limit"
    }
    if ($RequireNativeHdr -and $row.OtherRoute -gt 0) {
        $violations += "Tile $($slot + 1) presented frames outside the native HDR preview path"
    }
}
foreach ($stage in ($stageSamples.Keys | Sort-Object)) {
    $samples = @($stageSamples[$stage] | Sort-Object)
    $p95 = $samples[[math]::Ceiling($samples.Count * 0.95) - 1]
    '{0} | {1} samples | P95 {2:N1} ms | max {3:N1} ms' -f $stage, $samples.Count, $p95, $samples[-1]
}
if ($TraceContention) {
    'Max logged libplacebo lock wait: {0:N1} ms' -f $lockMax
}
if ($violations.Count -gt 0) { throw ($violations -join [Environment]::NewLine) }
