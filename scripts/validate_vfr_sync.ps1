# VFR / mixed-frame-rate validation for VideoCompare Studio.
# Loads a 30 fps clip together with a variable-frame-rate clip, seeks with a real
# slider drag, plays and steps. Verifies the VFR flag, timestamp-based seeking and
# that mixed frame rates do not break the master clock.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_vfr_sync.ps1

[CmdletBinding()]
param(
    [string]$Exe,
    [string]$ClipA,
    [string]$ClipVfr,
    [int]$LaunchTimeoutSec = 25
)

$ErrorActionPreference = 'Stop'
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\VideoCompareStudio.exe' }
if (-not $ClipA) { $ClipA = Join-Path $PSScriptRoot '..\build\testmedia\clipA_720p30.mp4' }
if (-not $ClipVfr) { $ClipVfr = Join-Path $PSScriptRoot '..\build\testmedia\clipE_vfr.mp4' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class VcsVfr {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, IntPtr extra);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint attach, uint attachTo, bool attachFlag);
}
'@ -ErrorAction SilentlyContinue
[VcsVfr]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes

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
        return ((([int]$Matches[1] * 3600) + ([int]$Matches[2] * 60) + [int]$Matches[3]) * 1000) + [int]$Matches[4]
    }
    return -1
}

function Current-TimeMs {
    if (-not $script:timeElement) { return -1 }
    return (ConvertTo-Milliseconds $script:timeElement.Current.Name)
}

function Current-TotalMs {
    if (-not $script:timeElement) { return -1 }
    $parts = $script:timeElement.Current.Name -split ' / '
    if ($parts.Count -eq 2) { return (ConvertTo-Milliseconds $parts[1]) }
    return -1
}

function Invoke-Element($element) {
    $element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Milliseconds 150
}

function Wait-Until([scriptblock]$condition, [int]$timeoutMs) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        if (& $condition) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return [bool](& $condition)
}

function Ensure-Foreground([IntPtr]$handle) {
    for ($attempt = 0; $attempt -lt 3; $attempt++) {
        $foreground = [VcsVfr]::GetForegroundWindow()
        $foregroundThread = [VcsVfr]::GetWindowThreadProcessId($foreground, [IntPtr]::Zero)
        $currentThread = [VcsVfr]::GetCurrentThreadId()
        [VcsVfr]::AttachThreadInput($currentThread, $foregroundThread, $true) | Out-Null
        [VcsVfr]::SetWindowPos($handle, [IntPtr](-1), 0, 0, 0, 0, 0x0043) | Out-Null
        [VcsVfr]::SetForegroundWindow($handle) | Out-Null
        [VcsVfr]::AttachThreadInput($currentThread, $foregroundThread, $false) | Out-Null
        Start-Sleep -Milliseconds 300
        if ([VcsVfr]::GetForegroundWindow() -eq $handle) { return $true }
    }
    return $false
}

function Drag-Slider([System.Windows.Rect]$rect, [int]$fromX, [int]$toX) {
    $y = [int]($rect.Y + $rect.Height / 2)
    [VcsVfr]::SetCursorPos($fromX, $y) | Out-Null
    Start-Sleep -Milliseconds 150
    [VcsVfr]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 150
    $steps = 12
    for ($i = 1; $i -le $steps; $i++) {
        $x = [int]($fromX + ($toX - $fromX) * $i / $steps)
        [VcsVfr]::SetCursorPos($x, $y) | Out-Null
        Start-Sleep -Milliseconds 35
    }
    [VcsVfr]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero)
}

if (-not (Test-Path -LiteralPath $Exe)) { throw "Executable not found: $Exe" }
if (-not (Test-Path -LiteralPath $ClipA)) { throw "Clip A not found: $ClipA" }
if (-not (Test-Path -LiteralPath $ClipVfr)) { throw "VFR clip not found: $ClipVfr" }

$process = Start-Process -FilePath $Exe -ArgumentList @($ClipA, $ClipVfr) -PassThru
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
    Start-Sleep -Milliseconds 250
}
if (-not $script:timeElement) { throw 'Timeline label did not appear within the timeout.' }
Write-Host "Timeline at launch: $($script:timeElement.Current.Name)"

Check (Ensure-Foreground $process.MainWindowHandle) 'Application window is in the foreground'

$vfrLabel = Wait-Until {
    $current = Get-Elements $process.Id
    ($current | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text -and
        $_.Current.Name -like '*VFR*'
    }).Count -ge 1
} 20000
Check $vfrLabel 'VFR clip is detected and reported in the tile metadata'

$totalMs = Current-TotalMs
Check (($totalMs -ge 19000) -and ($totalMs -le 20000)) "Playback duration uses the shorter source (${totalMs} ms)"

# Seek from the current handle position (value 0, far left) to the middle.
$elements = Get-Elements $process.Id
$slider = $elements | Where-Object {
    $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Slider
} | Sort-Object { $_.Current.BoundingRectangle.Width } -Descending | Select-Object -First 1
if (-not $slider) { throw 'Timeline slider was not found.' }
$rect = $slider.Current.BoundingRectangle
$fromX = [int]($rect.X + 10)
$toX = [int]($rect.X + $rect.Width / 2)
Drag-Slider $rect $fromX $toX
$seekDone = Wait-Until { (Current-TimeMs) -ge 5000 } 4000
Check $seekDone "Timeline drag seeks into the VFR clip (time=$(Current-TimeMs) ms)"

$elements = Get-Elements $process.Id
$playElement = Find-Button $elements 'Play'
if (-not $playElement) { throw 'Play button was not found.' }
Invoke-Element $playElement
Start-Sleep -Milliseconds 800
$playTime1 = Current-TimeMs
Start-Sleep -Milliseconds 700
$playTime2 = Current-TimeMs
Check ($playTime2 -gt $playTime1) "Mixed-FPS/VFR playback advances (${playTime1} -> ${playTime2} ms)"

Invoke-Element $playElement
Wait-Until { $playElement.Current.Name -eq 'Play' } 3000 | Out-Null
Start-Sleep -Milliseconds 500
$beforeStep = Current-TimeMs
$step = Find-Button (Get-Elements $process.Id) ('|' + [char]0x25B6)
if (-not $step) { throw 'Step-forward button was not found.' }
Invoke-Element $step
$stepped = Wait-Until { (Current-TimeMs) -gt $beforeStep } 1500
if (-not $stepped) {
    # The first step after a pause can race with the pause transition, and a VFR
    # source may land on a frame whose PTS is slightly earlier than the displayed
    # master time. Retry once from the new position.
    Invoke-Element $step
    $stepped = Wait-Until { (Current-TimeMs) -gt $beforeStep } 2500
}
$afterStep = Current-TimeMs
Check ($stepped -and (($afterStep - $beforeStep) -le 600)) "Frame step works on the combined timeline (${beforeStep} -> ${afterStep} ms)"

$process.CloseMainWindow() | Out-Null
$exitDeadline = (Get-Date).AddSeconds(8)
while (-not $process.HasExited -and (Get-Date) -lt $exitDeadline) { Start-Sleep -Milliseconds 200 }
Check ($process.HasExited) 'VFR session closes without hanging'
if (-not $process.HasExited) { $process.Kill() }

Write-Host ''
Write-Host "VFR/mixed-FPS checks: $($script:checks - $script:failures)/$($script:checks) passed" -ForegroundColor Cyan
if ($script:failures -gt 0) { exit 1 }
exit 0
