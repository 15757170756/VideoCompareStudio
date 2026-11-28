# UI smoke test for VideoCompare Studio.
# Drives the real Qt widgets through UI Automation (cached element references, so
# the test is fast and does not spend seconds re-enumerating the accessibility
# tree) and validates master-clock playback, pause, frame stepping, timeline seek
# and Shift A/B flicker.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_ui_smoke.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_ui_smoke.ps1 `
#       -Exe build\VideoCompareStudio.exe -ClipA C:\media\a.mp4 -ClipB C:\media\b.mp4

[CmdletBinding()]
param(
    [string]$Exe,
    [string]$ClipA,
    [string]$ClipB,
    [int]$LaunchTimeoutSec = 25
)

$ErrorActionPreference = 'Stop'

# Resolve defaults inside the body: Windows PowerShell 5.1 does not populate
# $PSScriptRoot while it is binding param() defaults.
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\VideoCompareStudio.exe' }
if (-not $ClipA) { $ClipA = Join-Path $PSScriptRoot '..\build\testmedia\clipA_720p30.mp4' }
if (-not $ClipB) { $ClipB = Join-Path $PSScriptRoot '..\build\testmedia\clipB_1080p25.mp4' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class VcsUi {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, IntPtr extra);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, IntPtr extra);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint attach, uint attachTo, bool attachFlag);
}
'@ -ErrorAction SilentlyContinue
[VcsUi]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing

$script:failures = 0
$script:checks = 0
$script:timeElement = $null

function Check([bool]$condition, [string]$message) {
    $script:checks++
    if ($condition) {
        Write-Host "PASS  $message" -ForegroundColor Green
    } else {
        $script:failures++
        Write-Host "FAIL  $message" -ForegroundColor Red
    }
}

function Get-Elements([int]$processId) {
    $root = [System.Windows.Automation.AutomationElement]::RootElement
    $condition = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::ProcessIdProperty, $processId)
    $root.FindAll([System.Windows.Automation.TreeScope]::Descendants, $condition)
}

function Find-Button($elements, [string]$name) {
    $elements | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Button -and
        $_.Current.Name -eq $name
    } | Select-Object -First 1
}

function ConvertTo-Milliseconds([string]$text) {
    if ($text -match '^(\d{2}):(\d{2}):(\d{2})\.(\d{3})') {
        $hours = [int]$Matches[1]; $minutes = [int]$Matches[2]
        $seconds = [int]$Matches[3]; $millis = [int]$Matches[4]
        return (($hours * 3600 + $minutes * 60 + $seconds) * 1000) + $millis
    }
    return -1
}

function Current-TimeMs {
    if (-not $script:timeElement) { return -1 }
    return (ConvertTo-Milliseconds $script:timeElement.Current.Name)
}

function Invoke-Element($element) {
    $element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Milliseconds 120
}

function Wait-Until([scriptblock]$condition, [int]$timeoutMs) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        if (& $condition) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return [bool](& $condition)
}

function Save-Region([System.Windows.Rect]$rect, [string]$path) {
    $bitmap = New-Object System.Drawing.Bitmap ([int]$rect.Width), ([int]$rect.Height)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen([int]$rect.X, [int]$rect.Y, 0, 0, $bitmap.Size)
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $graphics.Dispose()
    $bitmap.Dispose()
}

function Get-FramePreviewRect($elements, [string]$slotLabel) {
    $textCondition = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
        [System.Windows.Automation.ControlType]::Text)
    $groupCondition = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
        [System.Windows.Automation.ControlType]::Group)
    $frames = $elements | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Custom -and
        $_.Current.ClassName -eq 'QFrame'
    }
    foreach ($frame in $frames) {
        $texts = $frame.FindAll([System.Windows.Automation.TreeScope]::Descendants, $textCondition)
        $match = $texts | Where-Object {
            $_.Current.Name -match ('^' + [regex]::Escape($slotLabel) + '\s\s')
        } | Select-Object -First 1
        if ($match) {
            $group = $frame.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $groupCondition)
            if ($group) { return $group.Current.BoundingRectangle }
        }
    }
    return $null
}

function Drag-FromTo([int]$fromX, [int]$fromY, [int]$toX, [int]$toY) {
    [VcsUi]::SetCursorPos($fromX, $fromY) | Out-Null
    Start-Sleep -Milliseconds 120
    [VcsUi]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 120
    $steps = 12
    for ($i = 1; $i -le $steps; $i++) {
        $x = [int]($fromX + ($toX - $fromX) * $i / $steps)
        $y = [int]($fromY + ($toY - $fromY) * $i / $steps)
        [VcsUi]::SetCursorPos($x, $y) | Out-Null
        Start-Sleep -Milliseconds 35
    }
    [VcsUi]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero)
}

function Ensure-Foreground([IntPtr]$handle) {
    for ($attempt = 0; $attempt -lt 3; $attempt++) {
        $foreground = [VcsUi]::GetForegroundWindow()
        $foregroundThread = [VcsUi]::GetWindowThreadProcessId($foreground, [IntPtr]::Zero)
        $currentThread = [VcsUi]::GetCurrentThreadId()
        [VcsUi]::AttachThreadInput($currentThread, $foregroundThread, $true) | Out-Null
        [VcsUi]::SetWindowPos($handle, [IntPtr](-1), 0, 0, 0, 0, 0x0043) | Out-Null
        [VcsUi]::SetForegroundWindow($handle) | Out-Null
        [VcsUi]::AttachThreadInput($currentThread, $foregroundThread, $false) | Out-Null
        Start-Sleep -Milliseconds 300
        if ([VcsUi]::GetForegroundWindow() -eq $handle) { return $true }
    }
    return $false
}

if (-not (Test-Path -LiteralPath $Exe)) { throw "Executable not found: $Exe" }
if (-not (Test-Path -LiteralPath $ClipA)) { throw "Clip A not found: $ClipA" }
if (-not (Test-Path -LiteralPath $ClipB)) { throw "Clip B not found: $ClipB" }

$process = Start-Process -FilePath $Exe -ArgumentList @($ClipA, $ClipB) -PassThru
$elements = $null
$deadline = (Get-Date).AddSeconds($LaunchTimeoutSec)
while ((Get-Date) -lt $deadline) {
    if ($process.HasExited) { throw "Application exited during launch (code $($process.ExitCode))." }
    if ($process.MainWindowHandle -ne [IntPtr]::Zero) {
        try {
            $elements = Get-Elements $process.Id
            $label = $elements | Where-Object {
                $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text -and
                $_.Current.Name -match '^\d{2}:\d{2}:\d{2}\.\d{3} / '
            } | Select-Object -First 1
            if ($label) { $script:timeElement = $label; break }
        } catch { }
    }
    Start-Sleep -Milliseconds 200
}
if (-not $script:timeElement) { throw 'Timeline label did not appear within the timeout.' }
Write-Host "Timeline at launch: $($script:timeElement.Current.Name)"

Check (Ensure-Foreground $process.MainWindowHandle) 'Application window is in the foreground'

# Cache the controls once. UIA element objects stay live, so their Current.Name
# tracks Qt button text and label updates without re-walking the whole tree.
$playElement = Find-Button $elements 'Play'
# Button captions use Unicode arrows; build the names with char codes so this
# file stays pure ASCII and Windows PowerShell 5.1 parses it correctly.
$stepForwardElement = Find-Button $elements ('|' + [char]0x25B6)
$stepBackElement = Find-Button $elements ([char]0x25C0 + '|')
if (-not $playElement -or -not $stepForwardElement -or -not $stepBackElement) {
    throw 'Timeline controls were not found through UI Automation.'
}
$timelineSlider = $elements | Where-Object {
    $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Slider
} | Sort-Object { $_.Current.BoundingRectangle.Width } -Descending | Select-Object -First 1
if (-not $timelineSlider) { throw 'Timeline slider was not found through UI Automation.' }

# 1. Play, then pause and confirm the clock stops.
$startTime = Current-TimeMs
Invoke-Element $playElement
$reachedPlayback = Wait-Until { (Current-TimeMs) -ge ($startTime + 500) } 8000
Check $reachedPlayback "Play advances the master clock (from ${startTime} ms to $(Current-TimeMs) ms)"
Invoke-Element $playElement
$paused = Wait-Until { $playElement.Current.Name -eq 'Play' } 3000
Check $paused 'Pause button returns to the Play state'
$pause1 = Current-TimeMs
Start-Sleep -Milliseconds 900
$pause2 = Current-TimeMs
Check ($pause1 -eq $pause2) "Pause freezes the master clock (${pause1} ms)"

# 2. Frame stepping: two forward steps then one backward step. The first step
#    after a pause can race with the pause transition, so retry it once.
Start-Sleep -Milliseconds 400
Invoke-Element $stepForwardElement
$stepReached = Wait-Until { (Current-TimeMs) -gt $pause2 } 1500
if (-not $stepReached) {
    Invoke-Element $stepForwardElement
    $stepReached = Wait-Until { (Current-TimeMs) -gt $pause2 } 2000
}
$step1 = Current-TimeMs
Check ($stepReached -and (($step1 - $pause2) -le 200)) "Step forward advances one frame (${pause2} -> ${step1} ms)"
Invoke-Element $stepForwardElement
$stepReached2 = Wait-Until { (Current-TimeMs) -gt $step1 } 3000
$step2 = Current-TimeMs
Check ($stepReached2 -and (($step2 - $step1) -le 200)) "Second step forward advances one frame (${step1} -> ${step2} ms)"
Invoke-Element $stepBackElement
$backReached = Wait-Until { (Current-TimeMs) -lt $step2 } 3000
$stepBack = Current-TimeMs
Check $backReached "Step backward moves one frame earlier (${step2} -> ${stepBack} ms)"

# 3. Timeline seek: move the slider value to the middle through UI Automation,
#    then press/release the handle with a real mouse click. The application seeks
#    on sliderReleased, so a plain groove click (page step only) is not enough.
$sliderRange = $timelineSlider.GetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern)
$middle = ($sliderRange.Current.Minimum + $sliderRange.Current.Maximum) / 2
$sliderRange.SetValue($middle)
Start-Sleep -Milliseconds 400
$sliderRect = $timelineSlider.Current.BoundingRectangle
$centerX = [int]($sliderRect.X + $sliderRect.Width / 2)
$centerY = [int]($sliderRect.Y + $sliderRect.Height / 2)
Drag-FromTo $centerX $centerY $centerX $centerY
$seekReached = Wait-Until { (Current-TimeMs) -gt ($stepBack + 500) } 4000
Check $seekReached "Timeline drag seeks forward (${stepBack} -> $(Current-TimeMs) ms)"

# 4. Shift A/B flicker: the paused Reference tile must change while Shift is
#    held and return to the exact same pixels when Shift is released.
if ($playElement.Current.Name -eq 'Pause') {
    Invoke-Element $playElement
    Start-Sleep -Milliseconds 300
}
$previewRect = Get-FramePreviewRect $elements 'A'
if (-not $previewRect) {
    Check $false 'Reference tile A preview region found'
} else {
    $before = Join-Path $env:TEMP 'vcs_ab_before.png'
    $shift = Join-Path $env:TEMP 'vcs_ab_shift.png'
    $after = Join-Path $env:TEMP 'vcs_ab_after.png'
    Save-Region $previewRect $before
    [VcsUi]::keybd_event(0x10, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 600
    Save-Region $previewRect $shift
    [VcsUi]::keybd_event(0x10, 0, 2, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 600
    Save-Region $previewRect $after
    $hashBefore = (Get-FileHash $before -Algorithm SHA256).Hash
    $hashShift = (Get-FileHash $shift -Algorithm SHA256).Hash
    $hashAfter = (Get-FileHash $after -Algorithm SHA256).Hash
    Check ($hashBefore -ne $hashShift) 'Holding Shift replaces the Reference tile image'
    Check ($hashBefore -eq $hashAfter) 'Releasing Shift restores the exact Reference frame'
    Write-Host "A/B screenshots: $before , $shift , $after"
}

# 5. Close cleanly.
$process.CloseMainWindow() | Out-Null
$exitDeadline = (Get-Date).AddSeconds(8)
while (-not $process.HasExited -and (Get-Date) -lt $exitDeadline) { Start-Sleep -Milliseconds 200 }
Check ($process.HasExited) 'Application closes without hanging'
if (-not $process.HasExited) { $process.Kill() }

Write-Host ''
Write-Host "UI smoke checks: $($script:checks - $script:failures)/$($script:checks) passed" -ForegroundColor Cyan
if ($script:failures -gt 0) { exit 1 }
exit 0
