# Counts native preview presentations per tile for 1..N simultaneous HDR sources.
param([Parameter(Mandatory)][string]$Clip, [int]$Tiles = 1, [int]$Seconds = 20)
$ErrorActionPreference = 'Stop'
$Clip = (Resolve-Path -LiteralPath $Clip).Path
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$deps = Split-Path $root
$t = Join-Path $deps 'third_party'
$env:PATH = "$t\build-libplacebo-d3d11-clang\src;$t\install\bin;$deps\ffmpeg-9.1-full_build-shared\bin;$deps\6.8.3\msvc2022_64\bin;$env:PATH"
$env:QT_PLUGIN_PATH = "$deps\6.8.3\msvc2022_64\plugins"
$env:QT_FORCE_STDERR_LOGGING = '1'
$env:QT_MESSAGE_PATTERN = '%{time process} %{message}'
$env:VCS_TRACE_PRESENT = '1'
$env:VCS_NATIVE_PLACEBO_D3D11 = '1'
$build = Join-Path $root 'build'
$log = Join-Path $build ('tiles-' + [guid]::NewGuid().ToString() + '.log')
$args = @('--play')
for ($i = 0; $i -lt $Tiles; ++$i) { $args += @('--slot', "$($i + 1)", ('"' + $Clip + '"')) }
$p = Start-Process (Join-Path $build 'interop-clang\VideoCompareStudio.exe') -ArgumentList $args -RedirectStandardError $log -PassThru
try {
    if ($p.WaitForExit($Seconds * 1000)) { throw "Player exited early ($($p.ExitCode))" }
} finally {
    if (!$p.HasExited) { $null = $p.CloseMainWindow(); if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() } }
}
$present = 0
$lastT = 0.0
$slow = 0
$lockMax = 0.0
foreach ($line in [IO.File]::ReadLines($log)) {
    if ($line -match '^\s*(\d+\.\d+) VCS_PRESENT native ') {
        $t2 = [double]$Matches[1]
        if ($t2 -ge 1.0) { $present++; $lastT = [math]::Max($lastT, $t2) }
    } elseif ($line -match '^\s*(\d+\.\d+) VCS_PLACEBO_SLOW lock_us=(\d+)') {
        $lockMax = [math]::Max($lockMax, [double]$Matches[2] / 1000)
    }
}
$span = [math]::Max(1.0, $lastT - 1.0)
'{0} tile(s): {1:N1} present/s per tile, {2:N1} total/s, max placebo lock wait {3:N1} ms' -f $Tiles, ($present / $span / $Tiles), ($present / $span), $lockMax
Write-Output "Log: $log"
