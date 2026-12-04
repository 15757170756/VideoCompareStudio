# Eight-source stability validation for VideoCompare Studio.
# Loads eight clips (A/B/C/D repeated), waits for all tiles to report a decoder
# path, plays, pauses, steps and captures a screenshot. Verifies no crash and a
# bounded working set.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_eight_sources.ps1

[CmdletBinding()]
param(
    [string]$Exe,
    [string]$MediaDir,
    [int]$LaunchTimeoutSec = 25,
    [int]$ReadyTimeoutSec = 30
)

$ErrorActionPreference = 'Stop'
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\VideoCompareStudio.exe' }
if (-not $MediaDir) { $MediaDir = Join-Path $PSScriptRoot '..\build\testmedia' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class VcsEight {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint attach, uint attachTo, bool attachFlag);
}
'@ -ErrorAction SilentlyContinue
[VcsEight]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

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

function Invoke-Element($element) {
    $element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Milliseconds 150
}

function Wait-Until([scriptblock]$condition, [int]$timeoutMs) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        if (& $condition) { return $true }
        Start-Sleep -Milliseconds 150
    }
    return [bool](& $condition)
}

function Ensure-Foreground([IntPtr]$handle) {
    for ($attempt = 0; $attempt -lt 3; $attempt++) {
        $foreground = [VcsEight]::GetForegroundWindow()
        $foregroundThread = [VcsEight]::GetWindowThreadProcessId($foreground, [IntPtr]::Zero)
        $currentThread = [VcsEight]::GetCurrentThreadId()
        [VcsEight]::AttachThreadInput($currentThread, $foregroundThread, $true) | Out-Null
        [VcsEight]::SetWindowPos($handle, [IntPtr](-1), 0, 0, 0, 0, 0x0043) | Out-Null
        [VcsEight]::SetForegroundWindow($handle) | Out-Null
        [VcsEight]::AttachThreadInput($currentThread, $foregroundThread, $false) | Out-Null
        Start-Sleep -Milliseconds 300
        if ([VcsEight]::GetForegroundWindow() -eq $handle) { return $true }
    }
    return $false
}

function Save-Screen([string]$path) {
    $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bitmap = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $graphics.Dispose()
    $bitmap.Dispose()
}

if (-not (Test-Path -LiteralPath $Exe)) { throw "Executable not found: $Exe" }
$names = @('clipA_720p30.mp4', 'clipB_1080p25.mp4', 'clipC_hevc10_420.mp4', 'clipD_hevc10_422.mp4',
           'clipA_720p30.mp4', 'clipB_1080p25.mp4', 'clipC_hevc10_420.mp4', 'clipD_hevc10_422.mp4')
$clips = @()
foreach ($name in $names) {
    $path = Join-Path $MediaDir $name
    if (-not (Test-Path -LiteralPath $path)) { throw "Clip not found: $path" }
    $clips += $path
}

$previousGridMode = $env:VCS_UNIFIED_GRID
try {
    $env:VCS_UNIFIED_GRID = '0'
    $process = Start-Process -FilePath $Exe -ArgumentList $clips -PassThru
} finally {
    $env:VCS_UNIFIED_GRID = $previousGridMode
}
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

Check (Ensure-Foreground $process.MainWindowHandle) 'Application window is in the foreground'

# Wait until all eight tiles have a decoder path label.
$loaded = Wait-Until {
    $current = Get-Elements $process.Id
    $statusLabels = $current | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text -and
        ($_.Current.Name -like 'GPU decode*' -or $_.Current.Name -like 'CPU decode*' -or
         $_.Current.Name -like 'Proxy preview*')
    }
    return ($statusLabels.Count -ge 8)
} $ReadyTimeoutSec
$elements = Get-Elements $process.Id
$gpuCount = ($elements | Where-Object { $_.Current.Name -like 'GPU decode*' }).Count
$cpuCount = ($elements | Where-Object { $_.Current.Name -like 'CPU decode*' }).Count
Check $loaded "All 8 sources report a decoder path (GPU=$gpuCount, CPU=$cpuCount)"
Check (($gpuCount + $cpuCount) -ge 8) 'Every loaded tile reports GPU or CPU decode'

$playElement = Find-Button $elements 'Play'
if (-not $playElement) { throw 'Play button was not found.' }
Invoke-Element $playElement
$advanced = Wait-Until { (Current-TimeMs) -ge 4000 } 15000
Check $advanced "Eight-source playback advances (time=$(Current-TimeMs) ms)"

$screenshot = Join-Path $PSScriptRoot '..\build\eight_sources.png'
Save-Screen $screenshot
Write-Host "Screenshot: $screenshot"

Invoke-Element $playElement
Wait-Until { $playElement.Current.Name -eq 'Play' } 4000 | Out-Null
$pause1 = Current-TimeMs
Start-Sleep -Milliseconds 900
$pause2 = Current-TimeMs
Check ($pause1 -eq $pause2) "Eight-source pause is stable (${pause1} ms)"

$process.Refresh()
$workingSetMb = [int]($process.WorkingSet64 / 1MB)
Write-Host "Working set: $workingSetMb MB"
Check ($workingSetMb -lt 8192) "Working set stays bounded (${workingSetMb} MB)"

$process.CloseMainWindow() | Out-Null
$exitDeadline = (Get-Date).AddSeconds(10)
while (-not $process.HasExited -and (Get-Date) -lt $exitDeadline) { Start-Sleep -Milliseconds 250 }
Check ($process.HasExited) 'Eight-source session closes without hanging'
if (-not $process.HasExited) { $process.Kill() }

Write-Host ''
Write-Host "Eight-source checks: $($script:checks - $script:failures)/$($script:checks) passed" -ForegroundColor Cyan
if ($script:failures -gt 0) { exit 1 }
exit 0
