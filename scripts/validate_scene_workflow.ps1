# End-to-end folder/scene workflow validation for the real test data sets.
#
# Covers the workflow requested by the user:
#   * single folder: videos are grouped automatically by their numeric prefix
#   * multiple folders: entering paths auto-loads the first complete scene
#   * deleting a model folder and adding another model auto-reloads
#   * next through the last scene, back through every scene, then back/forth
#   * playing, zooming while playing, pausing, resetting zoom, and switching
#     scenes while playback is running
#   * reloading the automatically generated .vcset.json and doing it again
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_scene_workflow.ps1

[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$SingleFolder = '',
    [string]$MultiRoot = '',
    [string[]]$ModelFolders = @(),
    [string]$OutDir = '',
    [int]$WheelNotches = 2
)

$ErrorActionPreference = 'Stop'
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $Exe) { $Exe = Join-Path $scriptDir '..\out\VideoCompareStudio-4K-HDR\VideoCompareStudio.exe' }
if (-not $OutDir) { $OutDir = Join-Path $scriptDir '..\out\verify-1219\scene-workflow' }
if (-not $ModelFolders -or $ModelFolders.Count -eq 0) {
    $ModelFolders = @('luna_ultra', 'pocket3', 'pocket4', 'pocket4p')
}

# Defaults are discovered without non-ASCII literals so Windows PowerShell 5
# can read this script even without a UTF-8 BOM. Pass the paths explicitly to
# use another data set.
if (-not $SingleFolder) {
    $found = @(Get-ChildItem -LiteralPath 'G:\tmp' -Directory -ErrorAction SilentlyContinue |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName '00_Luna_VID_20260627_154323_339.mp4') } |
        Select-Object -First 1)
    if ($found.Count -gt 0) { $SingleFolder = $found[0].FullName }
}
if (-not $MultiRoot) {
    $found = @(Get-ChildItem -LiteralPath 'G:\tmp' -Directory -ErrorAction SilentlyContinue |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'luna_ultra') } |
        Select-Object -First 1)
    if ($found.Count -gt 0) { $MultiRoot = $found[0].FullName }
}
if (-not $SingleFolder -or -not (Test-Path -LiteralPath $SingleFolder -PathType Container)) {
    throw 'SingleFolder was not found. Pass -SingleFolder with the real data folder.'
}
if (-not $MultiRoot -or -not (Test-Path -LiteralPath $MultiRoot -PathType Container)) {
    throw 'MultiRoot was not found. Pass -MultiRoot with the folder that contains the model folders.'
}
foreach ($model in $ModelFolders) {
    if (-not (Test-Path -LiteralPath (Join-Path $MultiRoot $model) -PathType Container)) {
        throw "Model folder not found: $model under $MultiRoot"
    }
}

$Exe = [System.IO.Path]::GetFullPath($Exe)
$OutDir = [System.IO.Path]::GetFullPath($OutDir)
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "Executable not found: $Exe" }
if (Get-Process VideoCompareStudio -ErrorAction SilentlyContinue) {
    throw 'VideoCompareStudio is already running; close it before running the workflow validator.'
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$manifestDir = Join-Path (Split-Path -Parent $Exe) 'video_cmp_json'
$logDir = Join-Path $env:LOCALAPPDATA 'VideoCompareStudio\logs'

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class VcsSceneUi {
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
    [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool flag);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, IntPtr extra);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, IntPtr extra);
}
'@
[VcsSceneUi]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

$script:checks = 0
$script:failures = 0
$script:uiRoot = $null
$script:hwnd = [IntPtr]::Zero
$script:logPath = ''
$script:process = $null
$script:shotSeq = 0

function Check([bool]$condition, [string]$message) {
    $script:checks++
    if ($condition) { Write-Host "PASS  $message" -ForegroundColor Green }
    else { $script:failures++; Write-Host "FAIL  $message" -ForegroundColor Red }
}

function Get-AllElements {
    return $script:uiRoot.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                                  [System.Windows.Automation.Condition]::TrueCondition)
}

function Find-BySuffix([string]$suffix) {
    foreach ($e in (Get-AllElements)) {
        if ($e.Current.AutomationId.EndsWith($suffix)) { return $e }
    }
    return $null
}

function Find-ButtonByName([string]$name) {
    foreach ($e in (Get-AllElements)) {
        if ($e.Current.ControlType -eq [System.Windows.Automation.ControlType]::Button -and
            $e.Current.Name -eq $name) { return $e }
    }
    return $null
}

function Invoke-BySuffix([string]$suffix) {
    $el = Find-BySuffix $suffix
    if (-not $el) { throw "UIA element not found: $suffix" }
    if (-not $el.Current.IsEnabled) { throw "UIA element is disabled: $suffix" }
    $el.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Invoke-ButtonByName([string]$name) {
    $el = Find-ButtonByName $name
    if (-not $el) { throw "UIA button not found by name: $name" }
    if (-not $el.Current.IsEnabled) { throw "UIA button is disabled: $name" }
    $el.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Select-Tab([string]$name) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt 60000) {
        # During startup the process's main-window handle can change while Qt
        # finishes creating the shell. Re-resolve it here so a pre-layout
        # handle cannot pin us to an empty automation tree forever.
        $script:process.Refresh()
        $currentHandle = $script:process.MainWindowHandle
        if ($currentHandle -ne [IntPtr]::Zero) {
            $script:hwnd = $currentHandle
            $script:uiRoot = [System.Windows.Automation.AutomationElement]::FromHandle($currentHandle)
        }
        $tab = $null
        foreach ($e in (Get-AllElements)) {
            if ($e.Current.ControlType -eq [System.Windows.Automation.ControlType]::TabItem -and
                $e.Current.Name -eq $name) { $tab = $e; break }
        }
        if ($tab) {
            $tab.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
            Start-Sleep -Milliseconds 400
            return
        }
        Start-Sleep -Milliseconds 400
    }
    throw "Tab not found: $name"
}

function Set-SceneMode([string]$name) {
    $combo = Find-BySuffix 'sceneMode'
    if (-not $combo) { throw 'sceneMode combo not found' }
    if ($combo.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).Current.Value -eq $name) {
        return
    }
    # Qt's QComboBox exposes its popup as another top-level window. Selecting a
    # list item through UI Automation alone does not commit it, so use the real
    # mouse path (click the combo, click the popup item) just like a user.
    Ensure-Foreground | Out-Null
    $r = $combo.Current.BoundingRectangle
    $cx = [int]($r.X + $r.Width / 2)
    $cy = [int]($r.Y + $r.Height / 2)
    [VcsSceneUi]::SetCursorPos($cx, $cy) | Out-Null
    Start-Sleep -Milliseconds 120
    [VcsSceneUi]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [VcsSceneUi]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 500
    $item = $null
    $tops = [System.Windows.Automation.AutomationElement]::RootElement.FindAll(
        [System.Windows.Automation.TreeScope]::Children,
        [System.Windows.Automation.Condition]::TrueCondition)
    foreach ($top in $tops) {
        if ($top.Current.ProcessId -ne $script:process.Id) { continue }
        $listItems = $top.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                                  [System.Windows.Automation.Condition]::TrueCondition)
        foreach ($li in $listItems) {
            if ($li.Current.ControlType -eq [System.Windows.Automation.ControlType]::ListItem -and
                $li.Current.Name -eq $name) { $item = $li; break }
        }
        if ($item) { break }
    }
    if (-not $item) { throw "Scene mode popup item not found: $name" }
    $ir = $item.Current.BoundingRectangle
    [VcsSceneUi]::SetCursorPos([int]($ir.X + $ir.Width / 2), [int]($ir.Y + $ir.Height / 2)) | Out-Null
    Start-Sleep -Milliseconds 120
    [VcsSceneUi]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [VcsSceneUi]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 600
    $now = $combo.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).Current.Value
    if ($now -ne $name) { throw "Scene mode did not switch to $name (current: $now)." }

    Move-PointerAway
}

function Ensure-Foreground {
    $h = $script:hwnd
    if ([VcsSceneUi]::GetForegroundWindow() -eq $h) { return $true }
    for ($i = 0; $i -lt 4; ++$i) {
        $fg = [VcsSceneUi]::GetForegroundWindow()
        $ft = [VcsSceneUi]::GetWindowThreadProcessId($fg, [IntPtr]::Zero)
        $ct = [VcsSceneUi]::GetCurrentThreadId()
        [VcsSceneUi]::AttachThreadInput($ct, $ft, $true) | Out-Null
        [VcsSceneUi]::SetWindowPos($h, [IntPtr](-1), 0, 0, 0, 0, 0x43) | Out-Null
        [VcsSceneUi]::SetForegroundWindow($h) | Out-Null
        [VcsSceneUi]::AttachThreadInput($ct, $ft, $false) | Out-Null
        Start-Sleep -Milliseconds 200
        if ([VcsSceneUi]::GetForegroundWindow() -eq $h) { return $true }
    }
    throw 'Could not bring VideoCompareStudio to the foreground.'
}

function Enter-Path([string]$path) {
    $edit = Find-BySuffix 'sceneLocation'
    if (-not $edit) { throw 'sceneLocation edit not found' }
    $edit.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue($path)
    Ensure-Foreground | Out-Null
    $edit.SetFocus()
    Start-Sleep -Milliseconds 120
    [VcsSceneUi]::keybd_event(0x0D, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [VcsSceneUi]::keybd_event(0x0D, 0, 2, [IntPtr]::Zero)
}

function Move-PointerAway {
    [VcsSceneUi]::SetCursorPos(5, 5) | Out-Null
    Start-Sleep -Milliseconds 150
}

function Save-Screenshot([string]$name) {
    $w = [VcsSceneUi]::GetSystemMetrics(0)
    $h = [VcsSceneUi]::GetSystemMetrics(1)
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen(0, 0, 0, 0, $bmp.Size)
    $g.Dispose()
    $p = Join-Path $OutDir $name
    $bmp.Save($p, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    $script:shotSeq++
    return $p
}

function Get-LogSize {
    if (-not $script:logPath -or -not (Test-Path -LiteralPath $script:logPath)) { return 0 }
    return (Get-Item -LiteralPath $script:logPath).Length
}

function Read-LogSince([long]$offset) {
    if (-not $script:logPath -or -not (Test-Path -LiteralPath $script:logPath)) { return '' }
    $fs = [System.IO.File]::Open($script:logPath, [System.IO.FileMode]::Open,
                                 [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
    try {
        if ($offset -ge $fs.Length) { return '' }
        [void]$fs.Seek($offset, [System.IO.SeekOrigin]::Begin)
        $count = [int]($fs.Length - $offset)
        $buffer = New-Object byte[] $count
        $read = 0
        while ($read -lt $count) {
            $n = $fs.Read($buffer, $read, $count - $read)
            if ($n -le 0) { break }
            $read += $n
        }
        return [System.Text.Encoding]::UTF8.GetString($buffer, 0, $read)
    } finally {
        $fs.Dispose()
    }
}

function Wait-LogScene([long]$offset, [int]$timeoutMs = 60000) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        $text = Read-LogSince $offset
        if ($text -match 'VCS_SCENE_READY ([^\s]+) total=([0-9]+)') {
            return [pscustomobject]@{ Name = $Matches[1]; TotalMs = [int]$Matches[2] }
        }
        if ($script:process.HasExited) { throw 'VideoCompareStudio exited while waiting for a scene.' }
        Start-Sleep -Milliseconds 200
    }
    throw 'Timed out waiting for VCS_SCENE_READY in the diagnostics log.'
}

function Get-SceneInfo {
    foreach ($e in (Get-AllElements)) {
        if ($e.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text) {
            $name = $e.Current.Name
            if ($name -match '(?m)^Scene (\d+)/(\d+) ') {
                return [pscustomobject]@{ Index = [int]$Matches[1]; Total = [int]$Matches[2]; Text = $name }
            }
        }
    }
    return $null
}

function Wait-SceneInfo([int]$index, [int]$total, [int]$timeoutMs = 45000) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    $last = ''
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        $info = Get-SceneInfo
        if ($info) {
            $last = $info.Text
            if ($info.Index -eq $index -and $info.Total -eq $total) { return $info }
        }
        if ($script:process.HasExited) { throw 'VideoCompareStudio exited while waiting for scene info.' }
        Start-Sleep -Milliseconds 150
    }
    throw "Timed out waiting for Scene $index/$total. Last info: $last"
}

function Wait-UiIdle([int]$timeoutMs = 12000) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        $open = Find-BySuffix 'openScene'
        if ($open -and $open.Current.IsEnabled -and -not $script:process.HasExited) { return }
        Start-Sleep -Milliseconds 120
    }
    throw 'Scene browser did not return to idle.'
}

function Get-TileSlots {
    $seen = @{}
    foreach ($e in (Get-AllElements)) {
        if ($e.Current.ControlType -eq [System.Windows.Automation.ControlType]::Button -and
            $e.Current.Name -match '^Previous frame ([A-H])$') { $seen[$Matches[1]] = $true }
    }
    return @($seen.Keys | Sort-Object)
}

function Get-SceneListNames {
    $list = Find-BySuffix 'sceneList'
    if (-not $list) { return @() }
    $names = @()
    $items = $list.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                           [System.Windows.Automation.Condition]::TrueCondition)
    foreach ($it in $items) {
        if ($it.Current.ControlType -eq [System.Windows.Automation.ControlType]::ListItem -and
            $it.Current.Name -match '^\s*\d+\s+(.+)$') {
            $names += $Matches[1].Trim()
        }
    }
    return $names
}

function Get-CompleteSceneNames($document) {
    $names = @()
    foreach ($scene in @($document.scenes)) {
        $files = @($scene.files)
        $missing = $false
        foreach ($file in $files) { if ([string]::IsNullOrEmpty([string]$file)) { $missing = $true } }
        if (-not $missing -and [string]$scene.issue -eq '') { $names += [string]$scene.name }
    }
    return $names
}

function Wait-SceneLoaded([long]$offset, [int]$index, [string]$expectedName,
                          [int]$total, [int]$expectedSlots) {
    $ready = Wait-LogScene $offset
    Check ($ready.Name -eq $expectedName) ("scene $index/$total loaded: $expectedName (log says $($ready.Name), $($ready.TotalMs) ms)")
    if ($ready.Name -ne $expectedName) { throw "Expected scene $expectedName, the log says $($ready.Name)." }
    $info = Wait-SceneInfo $index $total
    Wait-UiIdle
    $slots = @(Get-TileSlots)
    Check ($slots.Count -eq $expectedSlots) ("scene $expectedName has $expectedSlots participating tiles (UIA: $($slots -join ','))")
    if ($slots.Count -ne $expectedSlots) { throw "Scene $expectedName expected $expectedSlots tiles, got $($slots.Count)." }
}

function Get-ManifestSnapshot {
    $map = @{}
    if (Test-Path -LiteralPath $manifestDir) {
        foreach ($f in (Get-ChildItem -LiteralPath $manifestDir -File -Filter '*.vcset.json')) {
            $map[$f.FullName] = $f.LastWriteTimeUtc.Ticks
        }
    }
    return $map
}

function Get-ChangedManifests($snapshot) {
    $changed = @()
    if (Test-Path -LiteralPath $manifestDir) {
        foreach ($f in (Get-ChildItem -LiteralPath $manifestDir -File -Filter '*.vcset.json')) {
            if (-not $snapshot.ContainsKey($f.FullName) -or
                $snapshot[$f.FullName] -ne $f.LastWriteTimeUtc.Ticks) { $changed += $f }
        }
    }
    return @($changed | Sort-Object LastWriteTimeUtc -Descending)
}

function Wait-InfoContains([string]$needle, [int]$timeoutMs = 12000) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        foreach ($e in (Get-AllElements)) {
            if ($e.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text -and
                $e.Current.Name.Contains($needle)) { return $true }
        }
        Start-Sleep -Milliseconds 150
    }
    throw "Timed out waiting for info text containing: $needle"
}

function Get-TimelineSeconds {
    foreach ($e in (Get-AllElements)) {
        if ($e.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text) {
            if ($e.Current.Name -match '^(\d\d):(\d\d):(\d\d)\.(\d\d\d) / ') {
                return ([int]$Matches[1]) * 3600 + ([int]$Matches[2]) * 60 +
                    ([int]$Matches[3]) + ([int]$Matches[4]) / 1000.0
            }
        }
    }
    return -1
}

function Wait-ButtonName([string]$name, [int]$timeoutMs = 8000) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        if (Find-ButtonByName $name) { return $true }
        Start-Sleep -Milliseconds 120
    }
    return $false
}

function Get-VideoArea {
    $candidates = @()
    foreach ($e in (Get-AllElements)) {
        if ($e.Current.ControlType -ne [System.Windows.Automation.ControlType]::Group) { continue }
        $r = $e.Current.BoundingRectangle
        if ($r.Width -gt 900 -and $r.Height -gt 400 -and
            $r.X -gt ($script:uiRoot.Current.BoundingRectangle.X + 100)) { $candidates += $e }
    }
    if ($candidates.Count -eq 0) { throw 'Could not locate the video area in UI Automation.' }
    $smallest = $candidates | Sort-Object { $_.Current.BoundingRectangle.Width * $_.Current.BoundingRectangle.Height } |
        Select-Object -First 1
    return $smallest.Current.BoundingRectangle
}

function Get-ViewScales([string]$text) {
    $last = @{}
    foreach ($line in ($text -split "`r?`n")) {
        if ($line -match 'VCS_VIEW ([A-H]) ([0-9.]+) ([0-9.]+) ([0-9.]+)') {
            $last[$Matches[1]] = [double]$Matches[2]
        }
    }
    return @($last.Values | Sort-Object -Unique)
}

function Test-PlayZoomPause([int]$expectedSlots, [string]$label) {
    Write-Host "--- playback + zoom + pause: $label"
    Invoke-ButtonByName 'Play'
    if (-not (Wait-ButtonName 'Pause' 8000)) { throw 'Play did not switch the timeline button to Pause.' }
    $t0 = Get-TimelineSeconds
    Start-Sleep -Milliseconds 900
    $t1 = Get-TimelineSeconds
    Check ($t0 -ge 0 -and $t1 -gt $t0) ("playback advances while playing (timeline $t0 -> $t1 s)")

    $area = Get-VideoArea
    $x = [int]($area.X + $area.Width / 4)
    $y = [int]($area.Y + $area.Height / 4)
    Write-Host ("video area: {0},{1} {2}x{3}; wheel point: {4},{5}" -f [int]$area.X, [int]$area.Y, [int]$area.Width, [int]$area.Height, $x, $y)
    Ensure-Foreground | Out-Null
    [VcsSceneUi]::SetCursorPos($x, $y) | Out-Null
    Start-Sleep -Milliseconds 200
    $offset = Get-LogSize
    for ($i = 0; $i -lt $WheelNotches; ++$i) {
        [VcsSceneUi]::mouse_event(0x0800, 0, 0, 120, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 150
    }
    Start-Sleep -Milliseconds 600
    $scales = @(Get-ViewScales (Read-LogSince $offset))
    Check ($scales.Count -eq 1 -and $scales[0] -gt 1.01) ("wheel zoomed all linked tiles while playing (scale: $($scales -join ',') )")
    $zoomed = $false
    if ($scales.Count -eq 1) {
        $zoomed = [math]::Abs($scales[0] - [math]::Pow(1.2, $WheelNotches)) -lt 0.005 -or
                  [math]::Abs($scales[0] - [math]::Pow(1.15, $WheelNotches)) -lt 0.005
    }
    Check $zoomed ("wheel scale equals 1.2^{0} or 1.15^{0}" -f $WheelNotches)
    Check ($null -ne (Find-ButtonByName 'Pause')) 'still playing after wheel zoom'
    $shot = Save-Screenshot ("{0}_playing_zoom.png" -f $label)

    Start-Sleep -Milliseconds 700
    Invoke-ButtonByName 'Pause'
    if (-not (Wait-ButtonName 'Play' 8000)) { throw 'Pause did not switch the timeline button to Play.' }
    $p0 = Get-TimelineSeconds
    Start-Sleep -Milliseconds 500
    $p1 = Get-TimelineSeconds
    Check ($p0 -ge 0 -and [math]::Abs($p1 - $p0) -lt 0.05) 'playback is stopped after Pause'

    # Right-click resets linked zoom in the current grid.
    $offset = Get-LogSize
    [VcsSceneUi]::SetCursorPos($x, $y) | Out-Null
    Start-Sleep -Milliseconds 120
    [VcsSceneUi]::mouse_event(0x0008, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [VcsSceneUi]::mouse_event(0x0010, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 700
    $resetScales = @(Get-ViewScales (Read-LogSince $offset))
    Check ($resetScales.Count -ge 1 -and ($resetScales | Where-Object { $_ -gt 1.001 }).Count -eq 0) 'right-click reset zoom to 1.0x'
    Move-PointerAway
    Check ($null -ne (Find-ButtonByName 'Play')) 'paused state retained after zoom reset'
    Write-Host ("screenshot: $shot")
}

function Invoke-NextLoaded([int]$newIndex, [string]$name, [int]$total, [int]$slots) {
    $offset = Get-LogSize
    Invoke-BySuffix 'nextScene'
    Wait-SceneLoaded $offset ($newIndex + 1) $name $total $slots
}

function Invoke-PreviousLoaded([int]$newIndex, [string]$name, [int]$total, [int]$slots) {
    $offset = Get-LogSize
    Invoke-BySuffix 'previousScene'
    Wait-SceneLoaded $offset ($newIndex + 1) $name $total $slots
}

function Invoke-NextLoadedWhilePlaying([int]$newIndex, [string]$name, [int]$total, [int]$slots) {
    Invoke-ButtonByName 'Play'
    if (-not (Wait-ButtonName 'Pause' 8000)) { throw 'Play did not start before switching scenes.' }
    $offset = Get-LogSize
    Invoke-BySuffix 'nextScene'
    Wait-SceneLoaded $offset ($newIndex + 1) $name $total $slots
    $resumed = Wait-ButtonName 'Pause' 8000
    Check $resumed 'playback resumed automatically after switching to the next scene'
    if (-not $resumed) { throw 'Playback did not resume after the scene switch.' }
    $t0 = Get-TimelineSeconds
    Start-Sleep -Milliseconds 700
    $t1 = Get-TimelineSeconds
    Check ($t0 -ge 0 -and $t1 -gt $t0) 'resumed playback is advancing frames'
    Invoke-ButtonByName 'Pause'
    if (-not (Wait-ButtonName 'Play' 8000)) { throw 'Could not pause after resumed playback.' }
}

function Run-NavigationCycle([string]$label, [int]$startIndex, [string[]]$names, [int[]]$counts,
                             [int]$playIndex = -1, [bool]$juggle = $true) {
    Write-Host ("=== navigation cycle: {0} ({1} scenes, start {2})" -f $label, $names.Count, ($startIndex + 1))
    $total = $names.Count
    $idx = $startIndex
    $didPlay = $false
    $playingSwitch = $false
    while ($idx -lt $total - 1) {
        if (-not $didPlay -and $playIndex -eq $idx) {
            Test-PlayZoomPause $counts[$idx] $label
            $didPlay = $true
            # Also switch to the next scene while playback is running. The main
            # window captures sceneResumePlayback_ before pausing/decoding.
            Invoke-NextLoadedWhilePlaying ($idx + 1) $names[$idx + 1] $total $counts[$idx + 1]
            $idx++
            $playingSwitch = $true
            continue
        }
        $next = $idx + 1
        Invoke-NextLoaded $next $names[$next] $total $counts[$next]
        $idx = $next
    }
    $nextButton = Find-BySuffix 'nextScene'
    $prevButton = Find-BySuffix 'previousScene'
    Check (-not $nextButton.Current.IsEnabled) 'Next is disabled at the last scene'
    Check $prevButton.Current.IsEnabled 'Previous is enabled at the last scene'
    while ($idx -gt 0) {
        $prev = $idx - 1
        Invoke-PreviousLoaded $prev $names[$prev] $total $counts[$prev]
        $idx = $prev
    }
    $prevButton = Find-BySuffix 'previousScene'
    $nextButton = Find-BySuffix 'nextScene'
    Check (-not $prevButton.Current.IsEnabled) 'Previous is disabled at the first scene'
    Check $nextButton.Current.IsEnabled 'Next is enabled at the first scene'
    if ($juggle -and $total -gt 1) {
        Invoke-NextLoaded 1 $names[1] $total $counts[1]
        Invoke-PreviousLoaded 0 $names[0] $total $counts[0]
    }
    Write-Host ("{0}: forward to last, backward to first, repeated first<->second; playback switch tested={1}" -f $label, $playingSwitch)
}

$videoExtensions = @('.mp4','.mov','.mkv','.avi','.mxf','.webm','.m4v','.ts','.mts','.m2ts','.mpg','.mpeg','.wmv','.y4m','.h264','.h265','.hevc','.av1','.flv','.3gp')
function Get-PrefixMap([string]$folder) {
    $map = @{}
    foreach ($f in (Get-ChildItem -LiteralPath $folder -File)) {
        if ($videoExtensions -notcontains $f.Extension.ToLowerInvariant()) { continue }
        if ($f.Name.EndsWith('.vcsproxy.mp4', [System.StringComparison]::OrdinalIgnoreCase)) { continue }
        if ($f.BaseName -match '^(\d+)_') {
            $key = $Matches[1]
            if (-not $map.ContainsKey($key)) { $map[$key] = 0 }
            $map[$key]++
        }
    }
    return $map
}

$singleMap = Get-PrefixMap $SingleFolder
$singleNames = @($singleMap.Keys | Sort-Object { [long]$_ })
$singleCounts = @($singleNames | ForEach-Object { [int]$singleMap[$_] })
$multiMaps = @()
foreach ($model in $ModelFolders) { $multiMaps += (Get-PrefixMap (Join-Path $MultiRoot $model)) }
$multiNames = @()
foreach ($key in $multiMaps[0].Keys) {
    $common = $true
    foreach ($m in $multiMaps) { if (-not $m.ContainsKey($key)) { $common = $false; break } }
    if ($common) { $multiNames += $key }
}
$multiNames = @($multiNames | Sort-Object { [long]$_ })
$multiCounts = @($multiNames | ForEach-Object { [int]$multiMaps.Count })
Check ($singleNames.Count -gt 2) "single-folder data has $($singleNames.Count) numbered scenes (expected >2)"
Check ($multiNames.Count -gt 1) "multi-folder data has $($multiNames.Count) complete scenes (expected >1)"
$singleSummary = @()
for ($i = 0; $i -lt $singleNames.Count; ++$i) {
    $singleSummary += ("{0}({1})" -f $singleNames[$i], $singleCounts[$i])
}
Write-Host ("single scenes: " + ($singleSummary -join ' '))
Write-Host ("multi scenes: " + ($multiNames -join ' '))
if ($singleNames.Count -le 2 -or $multiNames.Count -le 1) { throw 'The chosen data sets do not contain enough complete scenes.' }

$priorManifests = Get-ManifestSnapshot
$env:VCS_UI_LANGUAGE = 'en'
$env:VCS_TRACE_VIEW = '1'
Remove-Item Env:VCS_FORCE_DECODE -ErrorAction SilentlyContinue
$process = Start-Process -FilePath $Exe -ArgumentList @('--diagnostics') -PassThru
$script:process = $process
$exitCode = 0
try {
    $deadline = (Get-Date).AddSeconds(35)
    while ((Get-Date) -lt $deadline) {
        if ($process.HasExited) { throw "VideoCompareStudio exited during startup ($($process.ExitCode))." }
        $process.Refresh()
        if ($process.MainWindowHandle -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 200
    }
    if ($process.MainWindowHandle -eq [IntPtr]::Zero) { throw 'No main window within 35 s.' }
    $script:hwnd = $process.MainWindowHandle
    $script:uiRoot = [System.Windows.Automation.AutomationElement]::FromHandle($script:hwnd)
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline -and -not $script:logPath) {
        $log = Get-ChildItem $logDir -File -Filter ("*" + $process.Id + "*.log") -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($log) { $script:logPath = $log.FullName }
        else { Start-Sleep -Milliseconds 200 }
    }
    if (-not $script:logPath) { throw 'Diagnostic log for the launched process was not found.' }
    Write-Host "pid=$($process.Id) log=$($script:logPath)"
    # Let Qt finish showing the window before the first UI Automation query;
    # querying during the very first layout pass on this machine can leave the
    # client pinned to an empty early tree.
    Start-Sleep -Seconds 20
    Select-Tab 'Folders'
    Set-SceneMode 'Single folder'
    Start-Sleep -Milliseconds 400
    Move-PointerAway

    Write-Host '=== TEST 1: one folder, auto group by leading scene number'
    $offset = Get-LogSize
    Enter-Path $SingleFolder
    Wait-SceneLoaded $offset 1 $singleNames[0] $singleNames.Count $singleCounts[0]
    $actualNames = @(Get-SceneListNames)
    Check ($actualNames.Count -gt 0 -and $actualNames[0] -eq $singleNames[0]) 'single-folder scene list starts with the first numbered group'
    $singleInitialShot = Save-Screenshot 'single_initial_scene.png'
    $after = Get-ChangedManifests $priorManifests
    Check ($after.Count -ge 1) 'first single-folder comparison automatically wrote a .vcset.json manifest'
    if ($after.Count -lt 1) { throw 'No automatically saved single-folder manifest.' }
    $singleManifest = $after[0].FullName
    Write-Host "single manifest: $singleManifest"
    $singleDoc = Get-Content -LiteralPath $singleManifest -Raw -Encoding UTF8 | ConvertFrom-Json
    Check ($singleDoc.mode -eq 1 -and @($singleDoc.scenes).Count -eq $singleNames.Count -and @($singleDoc.folders).Count -eq 1) 'single-folder manifest has mode 1, one root and all scenes'
    Run-NavigationCycle 'single' 0 $singleNames $singleCounts 2 $true

    Write-Host '=== TEST 2: reopen the generated single-folder JSON'
    $jsonOffset = Get-LogSize
    Move-PointerAway
    Enter-Path $singleManifest
    $singleStart = [int]$singleDoc.startScene
    Wait-SceneLoaded $jsonOffset ($singleStart + 1) $singleDoc.scenes[$singleStart].name $singleDoc.scenes.Count @($singleDoc.scenes[$singleStart].files).Count
    $reloadedNames = @(Get-SceneListNames)
    Check ($reloadedNames.Count -gt 0 -and $reloadedNames[0] -eq $singleNames[0]) 'reopened single-folder JSON starts with the same scene list'
    $singleJsonShot = Save-Screenshot 'single_json_reload.png'
    Run-NavigationCycle 'single-json' $singleStart $singleNames $singleCounts 2 $true

    Write-Host '=== TEST 3: multiple model folders, auto-load on path entry'
    Set-SceneMode 'Compare folders'
    Start-Sleep -Milliseconds 500
    $modelA = Join-Path $MultiRoot $ModelFolders[0]
    $modelB = Join-Path $MultiRoot $ModelFolders[1]
    $modelC = Join-Path $MultiRoot $ModelFolders[2]
    $modelD = Join-Path $MultiRoot $ModelFolders[3]
    Enter-Path $modelA
    [void](Wait-InfoContains 'Add another model folder to compare')
    Check ((Get-SceneInfo) -eq $null) 'one model folder does not load a comparison yet'

    $prior = Get-ManifestSnapshot
    $offset = Get-LogSize
    Enter-Path $modelB
    Wait-SceneLoaded $offset 1 $multiNames[0] $multiNames.Count 2
    $actualNames = @(Get-SceneListNames)
    Check ($actualNames.Count -gt 0 -and $actualNames[0] -eq $multiNames[0]) 'two-folder scene list starts with the first complete intersection'
    $multiTwoShot = Save-Screenshot 'multi_two_models.png'
    $changed = Get-ChangedManifests $prior
    Check ($changed.Count -ge 1) 'automatic two-folder comparison wrote a manifest'
    $twoDoc = Get-Content -LiteralPath $changed[0].FullName -Raw -Encoding UTF8 | ConvertFrom-Json
    Check (@($twoDoc.folders).Count -eq 2) 'two-folder manifest records both model folders'

    Write-Host '=== TEST 4: delete model B, add replacement model C'
    $foldersList = Find-BySuffix 'sceneFolders'
    $removeTarget = $null
    foreach ($it in $foldersList.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                                         [System.Windows.Automation.Condition]::TrueCondition)) {
        if ($it.Current.ControlType -eq [System.Windows.Automation.ControlType]::ListItem -and
            $it.Current.Name.Contains($ModelFolders[1])) { $removeTarget = $it; break }
    }
    Check ($null -ne $removeTarget) 'the model B folder row was found in the list'
    if (-not $removeTarget) { throw 'Model B folder row not found.' }
    $removeTarget.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Start-Sleep -Milliseconds 200
    Invoke-BySuffix 'removeSceneFolder'
    [void](Wait-InfoContains 'Add another model folder to compare')
    Check ((Get-SceneInfo) -eq $null) 'removing model B drops the comparison until another model is added'
    $afterRemoveShot = Save-Screenshot 'multi_after_remove.png'

    $prior = Get-ManifestSnapshot
    $offset = Get-LogSize
    Enter-Path $modelC
    Wait-SceneLoaded $offset 1 $multiNames[0] $multiNames.Count 2
    Check (@(Get-SceneListNames).Count -eq $multiNames.Count) 'replacement model C auto-loads the complete scene list'
    $changed = Get-ChangedManifests $prior
    Check ($changed.Count -ge 1) 'model B -> model C comparison wrote a manifest'

    $prior = Get-ManifestSnapshot
    $offset = Get-LogSize
    Enter-Path $modelD
    Wait-SceneLoaded $offset 1 $multiNames[0] $multiNames.Count 3
    Check (@(Get-SceneListNames).Count -eq $multiNames.Count) 'three model folders auto-load three-participant scenes'

    $prior = Get-ManifestSnapshot
    $priorShot = Save-Screenshot 'multi_three_models.png'
    $offset = Get-LogSize
    Enter-Path $modelB
    Wait-SceneLoaded $offset 1 $multiNames[0] $multiNames.Count 4
    $actualNames = @(Get-SceneListNames)
    Check ($actualNames.Count -gt 0 -and $actualNames[0] -eq $multiNames[0]) 'four-folder scene list starts with the first complete intersection'
    $changed = Get-ChangedManifests $prior
    Check ($changed.Count -ge 1) 'four-folder comparison wrote its manifest'
    $multiManifest = $changed[0].FullName
    Write-Host "multi manifest: $multiManifest"
    $multiDoc = Get-Content -LiteralPath $multiManifest -Raw -Encoding UTF8 | ConvertFrom-Json
    $multiCompleteNames = @(Get-CompleteSceneNames $multiDoc)
    Check ($multiDoc.mode -eq 0 -and @($multiDoc.folders).Count -eq 4 -and
           ($multiCompleteNames -join ',') -eq ($multiNames -join ',')) 'multi-folder manifest has mode 0, four roots and all four complete scenes'
    $multiFourShot = Save-Screenshot 'multi_four_models.png'
    Run-NavigationCycle 'multi' 0 $multiNames $multiCounts 0 $true

    Write-Host '=== TEST 5: reopen the generated multi-folder JSON and repeat'
    $jsonOffset = Get-LogSize
    Move-PointerAway
    Enter-Path $multiManifest
    $multiStart = [int]$multiDoc.startScene
    $multiStartVisible = [Array]::IndexOf($multiCompleteNames, [string]$multiDoc.scenes[$multiStart].name)
    if ($multiStartVisible -lt 0) { throw 'The saved multi-folder start scene is not a complete scene.' }
    Wait-SceneLoaded $jsonOffset ($multiStartVisible + 1) $multiDoc.scenes[$multiStart].name $multiCompleteNames.Count @($multiDoc.scenes[$multiStart].files).Count
    $reloadedNames = @(Get-SceneListNames)
    Check ($reloadedNames.Count -gt 0 -and $reloadedNames[0] -eq $multiNames[0]) 'reopened multi-folder JSON starts with the same scene list'
    $foldersAfterJson = Find-BySuffix 'sceneFolders'
    Check ($null -ne $foldersAfterJson) 'multi-folder list is available after JSON reload'
    if ($foldersAfterJson) {
        $folderItems = $foldersAfterJson.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                                                  [System.Windows.Automation.Condition]::TrueCondition)
        $folderItemCount = @($folderItems | Where-Object { $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::ListItem }).Count
        Check ($folderItemCount -eq 4) 'reopened multi-folder JSON restores the four model folder rows'
    }
    $multiJsonShot = Save-Screenshot 'multi_json_reload.png'
    Run-NavigationCycle 'multi-json' $multiStartVisible $multiNames $multiCounts 0 $true

    $process.Refresh()
    Check (-not $process.HasExited) 'process is still alive after the complete workflow'
    Write-Host ("RESULT: {0} checks, {1} failures" -f $script:checks, $script:failures)
    if ($script:failures -gt 0) { $exitCode = 1 }
} catch {
    Write-Host ("FATAL: " + $_.Exception.Message) -ForegroundColor Red
    $script:failures++
    $exitCode = 1
} finally {
    if ($script:process) {
        if (-not $script:process.HasExited) {
            $null = $script:process.CloseMainWindow()
            if (-not $script:process.WaitForExit(6000)) { $script:process.Kill(); $script:process.WaitForExit(2000) | Out-Null }
        }
        if ($script:logPath) {
            try { Copy-Item -Force -LiteralPath $script:logPath -Destination (Join-Path $OutDir 'diagnostics.log') } catch {}
        }
    }
    foreach ($key in 'VCS_UI_LANGUAGE','VCS_TRACE_VIEW') { Remove-Item ("Env:" + $key) -ErrorAction SilentlyContinue }
}
exit $exitCode
