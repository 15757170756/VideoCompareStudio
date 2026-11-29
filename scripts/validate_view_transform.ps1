# Independent view-transform validation for VideoCompare Studio.
# Verifies the P0.5 case where "Link zoom and pan" is off: the Reference tile
# keeps its own normalized view, temporarily adopts the Candidate view while
# Shift is held, and restores its exact previous image on release.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_view_transform.ps1

[CmdletBinding()]
param(
    [string]$Exe,
    [string]$ClipA,
    [string]$ClipB,
    [int]$LaunchTimeoutSec = 25,
    [switch]$NativeRoi   # ClipA must be >720p and decoded in software.
)

$ErrorActionPreference = 'Stop'
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\VideoCompareStudio.exe' }
if (-not $ClipA) { $ClipA = Join-Path $PSScriptRoot '..\build\testmedia\clipA_720p30.mp4' }
if (-not $ClipB) { $ClipB = Join-Path $PSScriptRoot '..\build\testmedia\clipB_1080p25.mp4' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class VcsView {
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
[VcsView]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing

$script:failures = 0
$script:checks = 0
$script:timeElement = $null
$script:tempDir = Join-Path $env:TEMP 'vcs_view_transform'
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
        $foreground = [VcsView]::GetForegroundWindow()
        $foregroundThread = [VcsView]::GetWindowThreadProcessId($foreground, [IntPtr]::Zero)
        $currentThread = [VcsView]::GetCurrentThreadId()
        [VcsView]::AttachThreadInput($currentThread, $foregroundThread, $true) | Out-Null
        [VcsView]::SetWindowPos($handle, [IntPtr](-1), 0, 0, 0, 0, 0x0043) | Out-Null
        [VcsView]::SetForegroundWindow($handle) | Out-Null
        [VcsView]::AttachThreadInput($currentThread, $foregroundThread, $false) | Out-Null
        Start-Sleep -Milliseconds 300
        if ([VcsView]::GetForegroundWindow() -eq $handle) { return $true }
    }
    return $false
}

function Scroll-At([int]$x, [int]$y, [int]$steps) {
    [VcsView]::SetCursorPos($x, $y) | Out-Null
    Start-Sleep -Milliseconds 120
    for ($i = 0; $i -lt $steps; $i++) {
        [VcsView]::mouse_event(0x0800, 0, 0, 120, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 120
    }
    Start-Sleep -Milliseconds 300
}

function Center-Of([System.Windows.Rect]$rect) {
    return @([int]($rect.X + $rect.Width / 2), [int]($rect.Y + $rect.Height / 2))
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

Check (Ensure-Foreground $process.MainWindowHandle) 'Application window is in the foreground'

$playElement = Find-Button $elements 'Play'
if (-not $playElement) { throw 'Play button was not found through UI Automation.' }
$previewA = Get-FramePreviewRect $elements 'A'
$previewB = Get-FramePreviewRect $elements 'B'
if (-not $previewA -or -not $previewB) { throw 'Video tile preview regions were not found.' }

try {
    # Pause at ~1.2 s so both decoders have frames and the image is static.
    Invoke-Element $playElement
    Wait-Until { (Current-TimeMs) -ge 1200 } 5000 | Out-Null
    Invoke-Element $playElement
    Wait-Until { $playElement.Current.Name -eq 'Play' } 3000 | Out-Null
    Start-Sleep -Milliseconds 400

    # Switch the Inspector to the View tab and unlink zoom/pan.
    $viewTab = $elements | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::TabItem -and
        $_.Current.Name -eq 'View'
    } | Select-Object -First 1
    if (-not $viewTab) { throw 'View tab was not found.' }
    $viewTab.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Start-Sleep -Milliseconds 400

    $elements = Get-Elements $process.Id
    $linkCheck = $elements | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::CheckBox -and
        $_.Current.Name -like 'Link zoom and pan*'
    } | Select-Object -First 1
    if (-not $linkCheck) { throw 'Link zoom and pan checkbox was not found.' }
    $toggle = $linkCheck.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
    $initialToggle = $toggle.Current.ToggleState
    if ($initialToggle -eq [System.Windows.Automation.ToggleState]::On) {
        $toggle.Toggle()
        Start-Sleep -Milliseconds 300
    }
    Check ($toggle.Current.ToggleState -eq [System.Windows.Automation.ToggleState]::Off) 'Zoom/pan link disabled for the independent-view test'

    $beforeA = Save-Region $previewA 'view_before_zoom_A.png'
    $centerA = Center-Of $previewA
    $centerB = Center-Of $previewB
    Scroll-At $centerA[0] $centerA[1] 3
    Scroll-At $centerB[0] $centerB[1] 1
    Start-Sleep -Milliseconds 400

    $zoomedA = Save-Region $previewA 'view_zoomed_A.png'
    $zoomedB = Save-Region $previewB 'view_zoomed_B.png'
    Check ((Hash-Of $beforeA) -ne (Hash-Of $zoomedA)) 'Mouse wheel zooms the Reference tile'
    Check ((Hash-Of $zoomedA) -ne (Hash-Of $zoomedB)) 'Independent tiles keep different view transforms'

    [VcsView]::keybd_event(0x10, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 700
    $shiftA = Save-Region $previewA 'view_shift_A.png'
    [VcsView]::keybd_event(0x10, 0, 2, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 700
    $afterA = Save-Region $previewA 'view_after_A.png'
    $afterB = Save-Region $previewB 'view_after_B.png'

    Check ((Hash-Of $shiftA) -ne (Hash-Of $zoomedA)) 'Shift shows the Candidate image with the Candidate view'
    Check ((Hash-Of $afterA) -eq (Hash-Of $zoomedA)) 'Releasing Shift restores the Reference tile own ROI exactly'
    Check ((Hash-Of $afterB) -eq (Hash-Of $zoomedB)) 'Candidate tile keeps its independent view'

    if ($NativeRoi) {
        [VcsView]::SetCursorPos(0, 0) | Out-Null
        Start-Sleep -Milliseconds 200
        $position = Current-TimeMs
        $baseA = Hash-Of (Save-Region $previewA 'view_roi_standard_A.png')
        $baseB = Hash-Of (Save-Region $previewB 'view_roi_standard_B.png')
        $nativeToggle = Get-Elements $process.Id | Where-Object {
            $_.Current.Name -eq 'Full-resolution ROI preview'
        } | Select-Object -First 1
        if (-not $nativeToggle) { throw 'Full-resolution ROI checkbox not found.' }
        $nativeToggle.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle()
        Check (Wait-Until { $baseA -ne (Hash-Of (Save-Region $previewA 'view_roi_native_A.png')) } 10000) 'Full-resolution ROI refreshes the paused software tile'
        Check ((Current-TimeMs) -eq $position) 'Native ROI does not move the master clock'
        Check ((Hash-Of (Save-Region $previewB 'view_roi_native_B.png')) -eq $baseB) 'Native ROI does not change the direct GPU tile'
    }

    if ($initialToggle -eq [System.Windows.Automation.ToggleState]::On) {
        $toggle.Toggle()
        Start-Sleep -Milliseconds 200
    }
} finally {
    [VcsView]::keybd_event(0x10, 0, 2, [IntPtr]::Zero)
    if (-not $process.HasExited) {
        $process.CloseMainWindow() | Out-Null
        $exitDeadline = (Get-Date).AddSeconds(8)
        while (-not $process.HasExited -and (Get-Date) -lt $exitDeadline) { Start-Sleep -Milliseconds 200 }
        if (-not $process.HasExited) { $process.Kill() }
    }
}

Write-Host "Screenshots: $script:tempDir"
Write-Host ''
Write-Host "Independent-view checks: $($script:checks - $script:failures)/$($script:checks) passed" -ForegroundColor Cyan
if ($script:failures -gt 0) { exit 1 }
exit 0
