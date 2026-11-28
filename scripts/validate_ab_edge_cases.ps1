# A/B Flicker edge-case validation for VideoCompare Studio.
# Covers the P0.5 cases that the basic smoke test does not:
#   1. Shift while playing (candidate frame stays live, release restores reference)
#   2. Alt+Tab / application deactivation while Shift is still physically held
#   3. Shift while frame stepping
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_ab_edge_cases.ps1

[CmdletBinding()]
param(
    [string]$Exe,
    [string]$ClipA,
    [string]$ClipB,
    [int]$LaunchTimeoutSec = 25
)

$ErrorActionPreference = 'Stop'
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\VideoCompareStudio.exe' }
if (-not $ClipA) { $ClipA = Join-Path $PSScriptRoot '..\build\testmedia\clipA_720p30.mp4' }
if (-not $ClipB) { $ClipB = Join-Path $PSScriptRoot '..\build\testmedia\clipB_1080p25.mp4' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class VcsAb {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, IntPtr extra);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint attach, uint attachTo, bool attachFlag);
}
'@ -ErrorAction SilentlyContinue
[VcsAb]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing

$script:failures = 0
$script:checks = 0
$script:timeElement = $null
$script:tempDir = Join-Path $env:TEMP 'vcs_ab_edges'
New-Item -ItemType Directory -Force $script:tempDir | Out-Null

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

function Save-Region([System.Windows.Rect]$rect, [string]$name) {
    $path = Join-Path $script:tempDir $name
    $bitmap = New-Object System.Drawing.Bitmap ([int]$rect.Width), ([int]$rect.Height)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen([int]$rect.X, [int]$rect.Y, 0, 0, $bitmap.Size)
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $graphics.Dispose()
    $bitmap.Dispose()
    return $path
}

function Hash-Of([string]$path) { (Get-FileHash $path -Algorithm SHA256).Hash }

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

function Ensure-Foreground([IntPtr]$handle) {
    for ($attempt = 0; $attempt -lt 3; $attempt++) {
        $foreground = [VcsAb]::GetForegroundWindow()
        $foregroundThread = [VcsAb]::GetWindowThreadProcessId($foreground, [IntPtr]::Zero)
        $currentThread = [VcsAb]::GetCurrentThreadId()
        [VcsAb]::AttachThreadInput($currentThread, $foregroundThread, $true) | Out-Null
        [VcsAb]::SetWindowPos($handle, [IntPtr](-1), 0, 0, 0, 0, 0x0043) | Out-Null
        [VcsAb]::SetForegroundWindow($handle) | Out-Null
        [VcsAb]::AttachThreadInput($currentThread, $foregroundThread, $false) | Out-Null
        Start-Sleep -Milliseconds 300
        if ([VcsAb]::GetForegroundWindow() -eq $handle) { return $true }
    }
    return $false
}

function Shift-Down { [VcsAb]::keybd_event(0x10, 0, 0, [IntPtr]::Zero) }
function Shift-Up { [VcsAb]::keybd_event(0x10, 0, 2, [IntPtr]::Zero) }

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

$playElement = Find-Button $elements 'Play'
$stepForwardElement = Find-Button $elements ('|' + [char]0x25B6)
if (-not $playElement -or -not $stepForwardElement) { throw 'Timeline controls were not found through UI Automation.' }
$previewRect = Get-FramePreviewRect $elements 'A'
if (-not $previewRect) { throw 'Reference tile A preview region was not found.' }

try {
    # --- 1. Shift while playing -------------------------------------------
    if ($playElement.Current.Name -eq 'Play') { Invoke-Element $playElement }
    $playing = Wait-Until { (Current-TimeMs) -ge 1000 } 5000
    Check $playing 'Playback started for the live A/B test'

    $ref1 = Save-Region $previewRect 'play_ref1.png'
    Shift-Down
    Start-Sleep -Milliseconds 500
    $cand1 = Save-Region $previewRect 'play_cand1.png'
    Start-Sleep -Milliseconds 500
    $cand2 = Save-Region $previewRect 'play_cand2.png'
    $timeDuringShift = Current-TimeMs
    Shift-Up
    Start-Sleep -Milliseconds 500
    $restored1 = Save-Region $previewRect 'play_restored.png'

    Check ((Hash-Of $ref1) -ne (Hash-Of $cand1)) 'Shift while playing replaces the Reference tile image'
    Check ((Hash-Of $cand1) -ne (Hash-Of $cand2)) 'Candidate frame in the Reference tile keeps updating during playback'
    Check ($timeDuringShift -gt 0) "Master clock keeps advancing during Shift (${timeDuringShift} ms)"
    Check ((Hash-Of $restored1) -ne (Hash-Of $cand2)) 'Releasing Shift restores the Reference view during playback'

    # --- 2. Alt+Tab while Shift is still physically held -------------------
    if ($playElement.Current.Name -eq 'Pause') { Invoke-Element $playElement }
    Wait-Until { $playElement.Current.Name -eq 'Play' } 3000 | Out-Null
    Start-Sleep -Milliseconds 400

    $tabBase = Save-Region $previewRect 'tab_base.png'
    Shift-Down
    Start-Sleep -Milliseconds 500
    $tabShift = Save-Region $previewRect 'tab_shift.png'
    Check ((Hash-Of $tabBase) -ne (Hash-Of $tabShift)) 'Shift active before Alt+Tab'

    # Launching another foreground application deactivates the main window while
    # the physical Shift key is still held. No Shift-up is sent before this point.
    $notepad = Start-Process -FilePath 'notepad.exe' -PassThru
    Start-Sleep -Milliseconds 1200
    Stop-Process -Id $notepad.Id -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 400
    Ensure-Foreground $process.MainWindowHandle | Out-Null
    Start-Sleep -Milliseconds 700
    $tabAfter = Save-Region $previewRect 'tab_after.png'
    Shift-Up
    Start-Sleep -Milliseconds 300
    Check ((Hash-Of $tabAfter) -eq (Hash-Of $tabBase)) 'Application deactivation resets Shift state and restores the Reference tile'

    # --- 3. Shift while frame stepping ------------------------------------
    $stepBase = Save-Region $previewRect 'step_base.png'
    $stepTimeBefore = Current-TimeMs
    Shift-Down
    Invoke-Element $stepForwardElement
    Start-Sleep -Milliseconds 700
    $stepShift = Save-Region $previewRect 'step_shift.png'
    $stepTimeAfter = Current-TimeMs
    Shift-Up
    Start-Sleep -Milliseconds 600
    $stepAfter = Save-Region $previewRect 'step_after.png'

    Check ($stepTimeAfter -gt $stepTimeBefore) "Frame step advances while Shift is held (${stepTimeBefore} -> ${stepTimeAfter} ms)"
    Check ((Hash-Of $stepBase) -ne (Hash-Of $stepShift)) 'Shift during stepping shows the Candidate image'
    Check ((Hash-Of $stepBase) -ne (Hash-Of $stepAfter)) 'Release after stepping restores the new Reference frame'
} finally {
    # Never leave a synthetic Shift key stuck down.
    Shift-Up
    if (-not $process.HasExited) {
        $process.CloseMainWindow() | Out-Null
        $exitDeadline = (Get-Date).AddSeconds(8)
        while (-not $process.HasExited -and (Get-Date) -lt $exitDeadline) { Start-Sleep -Milliseconds 200 }
        if (-not $process.HasExited) { $process.Kill() }
    }
}

Write-Host "Screenshots: $script:tempDir"
Write-Host ''
Write-Host "A/B edge-case checks: $($script:checks - $script:failures)/$($script:checks) passed" -ForegroundColor Cyan
if ($script:failures -gt 0) { exit 1 }
exit 0
