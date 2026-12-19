# Windows PowerShell 5.1 / PowerShell 7. The interactive player must remain visible.
param(
    [string]$Player = (Join-Path $PSScriptRoot 'VideoCompareStudio.exe'),
    [string]$Hdr = 'G:\tmp\dji_export_20260712_105316_1783824796171_compose_0.MOV',
    [string]$Sdr = 'G:\tmp\DJI_20260823151323_0041_D.MP4',
    [string]$Output = (Join-Path $PSScriptRoot ('profile-' + (Get-Date -Format yyyyMMdd-HHmmss))),
    [ValidateSet('Quick','Matrix','Control','Buffers','Vivid')][string]$Mode = 'Quick',
    [switch]$Windowed,
    [ValidateRange(3,51)][int]$Seconds = 15
)
$ErrorActionPreference = 'Stop'
$Player = (Resolve-Path -LiteralPath $Player).Path
$Hdr = (Resolve-Path -LiteralPath $Hdr).Path
if ($Mode -eq 'Matrix') { $Sdr = (Resolve-Path -LiteralPath $Sdr).Path }
$Output = (New-Item -ItemType Directory -Path $Output -Force).FullName
trap {
    if (Test-Path -LiteralPath $Output -PathType Container) {
        ($_ | Out-String) | Set-Content -LiteralPath (Join-Path $Output 'error.txt') -Encoding UTF8
    }
    break
}
$version = Get-FileHash -Algorithm SHA256 -LiteralPath $Player
$version.Hash | Set-Content "$Output\sha256.txt"
Get-CimInstance Win32_VideoController | Select-Object Name,DriverVersion,CurrentHorizontalResolution,CurrentVerticalResolution,CurrentRefreshRate |
    Export-Csv "$Output\display.csv" -NoTypeInformation -Encoding UTF8

function Measure-Playback([string]$kind, [int]$n, [int]$grid, [int]$hud, [int]$gpu=1, [bool]$copy=$false, [int]$buffers=0, [int]$iteration=0, [int]$handoff=1, [int]$waitable=1) {
    $name = "$kind-$n-grid$grid-hud$hud-gpu$gpu-copy$([int]$copy)"
    if ($iteration) { $name = "r$iteration-b$buffers-$name" }
    $dir = (New-Item -ItemType Directory -Path (Join-Path $Output $name)).FullName
    if ($kind -eq 'Vivid') { $name = "$name-handoff$handoff-wait$waitable" }
    Write-Host $name
    $clip = if ($kind -eq 'SDR') { $Sdr } else { $Hdr }
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = $Player
    $start.WorkingDirectory = Split-Path $Player
    $start.UseShellExecute = $false
    $start.Arguments = '--play --maximized --hdr-output sdr'
    for ($i=1; $i -le $n; $i++) { $start.Arguments += " --slot $i ""$clip""" }
    foreach ($key in @($start.EnvironmentVariables.Keys)) {
        if ($key -like 'VCS_*') { $start.EnvironmentVariables.Remove($key) }
    }
    $start.EnvironmentVariables['VCS_PROFILE_DIR'] = $dir
    $start.EnvironmentVariables['VCS_GRID_HANDOFF'] = "$handoff"
    $start.EnvironmentVariables['VCS_GRID_WAITABLE'] = "$waitable"
    if ($buffers) { $start.EnvironmentVariables['VCS_PROFILE_BUFFERS'] = "$buffers" }
    $start.EnvironmentVariables['VCS_PROFILE_TILES'] = "$n"
    if (!$Windowed) { $start.EnvironmentVariables['VCS_PROFILE_FULLSCREEN'] = '1' }
    $start.EnvironmentVariables['VCS_PROFILE_GPU'] = "$gpu"
    $start.EnvironmentVariables['VCS_PROFILE_HUD'] = "$hud"
    $start.EnvironmentVariables['VCS_UNIFIED_GRID'] = "$grid"
    if ($copy) { $start.EnvironmentVariables['VCS_D3D11_SHADER_SURFACES'] = '0' }
    $p = [Diagnostics.Process]::Start($start)
    $path = Join-Path $dir "gpu-$($p.Id).jsonl"
    try {
        # Use the last complete periodic report before close. Exclude teardown.
        if ($p.WaitForExit(($Seconds+3)*1000+700)) { throw "Unexpected exit $($p.ExitCode)" }
        $lines = @(Get-Content -LiteralPath $path -Encoding UTF8)
        if (!$lines[-1].EndsWith('}')) { $lines = $lines[0..($lines.Count-2)] }
        $sample = $lines[-1] | ConvertFrom-Json
        $t = $sample.steady
        if (!$t -or $t.seconds -lt $Seconds-1.5) { throw "Missing steady samples in $path" }
        $p.Refresh()
        $ram = [math]::Round($p.WorkingSet64/1MB,1)
        $dedicated = $shared = $null
        try {
            $mem = @(Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory -ErrorAction Stop |
                Where-Object { $_.Name -like "pid_$($p.Id)_*" })
            if ($mem.Count) {
                $dedicated = [math]::Round(($mem | Measure-Object DedicatedUsage -Sum).Sum/1MB,1)
                $shared = [math]::Round(($mem | Measure-Object SharedUsage -Sum).Sum/1MB,1)
            }
        } catch { Write-Warning "GPU memory counters unavailable: $_" }
    } finally {
        if (!$p.HasExited) {
            $null = $p.CloseMainWindow()
            if (!$p.WaitForExit(8000)) { throw "Player did not close. Keep $path for investigation." }
        }
    }
    if ($p.ExitCode -ne 0) { throw "Exit $($p.ExitCode) in $dir" }
    $all = $t.all
    for ($i=1; $i -le $n; $i++) {
        $r = $t."$i"
        $draw = if ($grid) { $all } else { $r }
        $valid = $r.hwFrames -gt 0 -and !$r.swFrames -and !$r.transferAttempts -and !$r.fallback -and
            $r.presented -gt 0 -and !$r.synthesized -and (!$grid -or $all.gridOk) -and ($grid -or $r.tileOk) -and
            (($kind -eq 'SDR' -and !$r.mapped) -or
             ($kind -eq 'Vivid' -and $r.vividUsed -gt 0 -and $r.vividUsed -eq $r.mapped) -or
             ($kind -eq 'HDR' -and $r.rpu -gt 0 -and $r.rpu -eq $r.mapped)) -and
            (!$copy -or ($r.copyCommands -gt 0 -and $r.copyCommands -eq $r.mapped)) -and
            ([bool]$draw.hudDraw -eq [bool]$hud)
        [pscustomobject]@{
            Case=$name; GridBuffers=$(if ($grid -and $buffers) { $buffers } elseif ($grid) { 'auto' }); LogLine=$lines.Count; Adapter=$sample.adapter; Valid=$valid; Slot=$i; Seconds=$t.seconds
            Source=[IO.Path]::GetFileName($clip); Handoff=$handoff; Waitable=$waitable; Vivid=[int]$r.vividUsed
            Requests=[int]$all.gridRequests; Claims=[int]$all.gridClaims; Yields=[int]$r.workerYields
            Deferred=[int]$all.gridDeferred; PacingFallback=[int]$all.pacingFallback
            Retries=[int]$all.gridRetries; GridOk=[int]$all.gridOk; MapFPS=[math]::Round($r.mapped/$t.seconds,2)
            FPS=[math]::Round($r.fps,2); GapMaxUs=$r.ptsGap.max; PTS=$r.presented; Taken=$r.taken
            Bind=$r.bindFlags; Pool=$r.pool; Slices=$r.slices; Viewport=$draw.viewport; Target=$r.target
            Transfer=[int]$r.transferAttempts; Software=[int]$r.swFrames; Mapped=[int]$r.mapped; RPU=[int]$r.rpu
            Copies=[int]$r.copyCommands; CopyGpuP50=$r.copyGpu.p50; HdrGpuP50=$r.hdrGpu.p50; HdrCpuP50=$r.hdrCpu.p50
            HdrWait95=$r.hdrWait.p95; HdrHold95=$r.hdrHold.p95; DecodeWait95=$r.decodeWait.p95; DecodeHold95=$r.decodeHold.p95
            TileWait95=$r.tileWait.p95; TileHold95=$r.tileHold.p95; GridRetry95=$all.gridRetryDelay.p95; GridHold95=$all.gridHold.p95
            Busy=[int]$draw.presentBusy; Present95=$draw.presentCpu.p95; Drops=[int]$r.queueDrops; DropPct=$r.queueDropPct
            Ui50=$all.uiGap.p50; Ui95=$all.uiGap.p95; Ui99=$all.uiGap.p99; UiMax=$all.uiGap.max
            WorkingMiB=$ram; DedicatedMiB=$dedicated; SharedMiB=$shared
        } | Export-Csv "$Output\summary.csv" -Encoding UTF8 -NoTypeInformation -Append
    }
}
if ($Mode -eq 'Vivid') {
    # The 4K30 sample is only 13.48 s long. Collect the 10 s report (3 s cold).
    $Seconds = 7
    $index = 0
    foreach ($handoff in 0,1,1,0) {
        $index++
        Measure-Playback Vivid 4 1 1 0 $false 2 $index $handoff $handoff
    }
    # Isolate scheduling, then measure query overhead and single-source throughput.
    Measure-Playback Vivid 4 1 1 0 $false 2 5 1 0
    Measure-Playback Vivid 4 1 1 1 $false 2 6 1 1
    Measure-Playback Vivid 1 1 1 0 $false 2 7 1 1
} elseif ($Mode -eq 'Matrix') {
    foreach ($n in 4,2,1) {
        foreach ($grid in 1,0) {
            foreach ($hud in 1,0) {
                foreach ($kind in 'HDR','SDR') { Measure-Playback $kind $n $grid $hud }
            }
        }
    }
} elseif ($Mode -eq 'Buffers') {
    $index = 0
    foreach ($buffers in 2,3,3,2,2,3,3,2) {
        $index++
        Measure-Playback HDR 4 1 1 0 $false $buffers $index
    }
} elseif ($Mode -eq 'Control') {
    Measure-Playback HDR 4 1 1 0
    Measure-Playback HDR 4 1 1 1
    Measure-Playback HDR 4 1 1 1 $true
    Measure-Playback HDR 4 1 0 0
} else {
    Measure-Playback HDR 4 1 1
}
Write-Host "Results in $Output"
if (Import-Csv "$Output\summary.csv" | Where-Object Valid -ne 'True') {
    Write-Warning 'Some runs failed route checks. Inspect Valid and the per-case logs.'
}
