# HDR SDR-tonemap validation for VideoCompare Studio.
#
# Loads a real HDR (HLG/PQ) source, verifies that the decoder reports the
# libplacebo SDR tone map, that playback/seek/frame-step still advance the
# master clock, and captures a screenshot of the window for visual review.
# Runs the whole sequence several times to catch startup/shutdown instability.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_hdr_tonemap.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_hdr_tonemap.ps1 `
#       -Clip "E:\path\to\hdr.mov" -Runs 3
#
# The default clip is the Dolby Vision Profile 8 (HLG base) DJI sample used for
# the 2026 HDR milestone. Splitting the preview into SDR BT.709 is the only
# colour transform the application performs; Dolby Vision RPUs are not parsed.

[CmdletBinding()]
param(
    [string]$Exe,
    [string]$Clip,
    [int]$Runs = 3,
    [int]$LaunchTimeoutSec = 40,
    [string]$ScreenshotDir,
    [string]$ExpectedDecoderStatus,
    [ValidateSet('sdr','hdr10','scrgb')][string]$HdrOutput,
    [switch]$ExpectSdrDisplayFallback
)

$ErrorActionPreference = 'Stop'

if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\VideoCompareStudio.exe' }
if (-not $Clip) {
    $Clip = 'E:\HuaWei\dji_pocket4p\dji_export_20260712_105316_1783824796171_compose_0.MOV'
}
if (-not $ScreenshotDir) { $ScreenshotDir = Join-Path $PSScriptRoot '..\build' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class VcsHdr {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, IntPtr extra);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint attach, uint attachTo, bool attachFlag);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT rect);
  public struct RECT { public int Left, Top, Right, Bottom; }
}
'@ -ErrorAction SilentlyContinue
[VcsHdr]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing

$script:failures = 0
$script:checks = 0
$arrow = [string][char]0x2192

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

function Invoke-Element($element) {
    $element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Milliseconds 150
}

function Wait-Until([scriptblock]$condition, [int]$timeoutMs) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        if (& $condition) { return $true }
        Start-Sleep -Milliseconds 120
    }
    return [bool](& $condition)
}

function Ensure-Foreground([IntPtr]$handle) {
    for ($attempt = 0; $attempt -lt 3; $attempt++) {
        $foreground = [VcsHdr]::GetForegroundWindow()
        $foregroundThread = [VcsHdr]::GetWindowThreadProcessId($foreground, [IntPtr]::Zero)
        $currentThread = [VcsHdr]::GetCurrentThreadId()
        [VcsHdr]::AttachThreadInput($currentThread, $foregroundThread, $true) | Out-Null
        [VcsHdr]::SetWindowPos($handle, [IntPtr](-1), 0, 0, 0, 0, 0x0043) | Out-Null
        [VcsHdr]::SetForegroundWindow($handle) | Out-Null
        [VcsHdr]::AttachThreadInput($currentThread, $foregroundThread, $false) | Out-Null
        Start-Sleep -Milliseconds 250
        if ([VcsHdr]::GetForegroundWindow() -eq $handle) { return $true }
    }
    return $false
}

function Drag-FromTo([int]$fromX, [int]$fromY, [int]$toX, [int]$toY) {
    [VcsHdr]::SetCursorPos($fromX, $fromY) | Out-Null
    Start-Sleep -Milliseconds 120
    [VcsHdr]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 120
    $steps = 10
    for ($i = 1; $i -le $steps; $i++) {
        [VcsHdr]::SetCursorPos([int]($fromX + ($toX - $fromX) * $i / $steps),
                               [int]($fromY + ($toY - $fromY) * $i / $steps)) | Out-Null
        Start-Sleep -Milliseconds 30
    }
    [VcsHdr]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero)
}

function Save-Window([IntPtr]$handle, [string]$path) {
    $rect = New-Object VcsHdr+RECT
    [VcsHdr]::GetWindowRect($handle, [ref]$rect) | Out-Null
    $bitmap = New-Object System.Drawing.Bitmap ($rect.Right - $rect.Left), ($rect.Bottom - $rect.Top)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($rect.Left, $rect.Top, 0, 0, $bitmap.Size)
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $graphics.Dispose()
    $bitmap.Dispose()
}

if (-not (Test-Path -LiteralPath $Exe)) { throw "Executable not found: $Exe" }
if (-not (Test-Path -LiteralPath $Clip)) { throw "HDR clip not found: $Clip" }
if (-not (Test-Path -LiteralPath $ScreenshotDir)) { New-Item -ItemType Directory -Path $ScreenshotDir | Out-Null }

for ($run = 1; $run -le $Runs; $run++) {
    Write-Host ''
    Write-Host "=== HDR run $run of $Runs ===" -ForegroundColor Cyan
    $launchArgs = @('"' + $Clip + '"')
    if ($HdrOutput) { $launchArgs = @('--hdr-output', $HdrOutput) + $launchArgs }
    $process = Start-Process -FilePath $Exe -ArgumentList $launchArgs -PassThru
    $elements = $null
    $timeElement = $null
    $deadline = (Get-Date).AddSeconds($LaunchTimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if ($process.HasExited) { throw "Application exited during launch (code $($process.ExitCode))." }
        if ($process.MainWindowHandle -ne [IntPtr]::Zero) {
            try {
                $elements = Get-Elements $process.Id
                $timeElement = $elements | Where-Object {
                    $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text -and
                    $_.Current.Name -match '^\d{2}:\d{2}:\d{2}\.\d{3} / '
                } | Select-Object -First 1
                if ($timeElement) { break }
            } catch { }
        }
        Start-Sleep -Milliseconds 250
    }
    if (-not $timeElement) {
        if (-not $process.HasExited) { $process.Kill() }
        throw 'Timeline label did not appear within the timeout.'
    }

    Ensure-Foreground $process.MainWindowHandle | Out-Null

    # Wait for the decoder status to include the tone-map marker.
    $toneMapLabel = $null
    $foundLabel = Wait-Until {
        $script:currentElements = Get-Elements $process.Id
        $script:toneMapLabel = $script:currentElements | Where-Object {
            $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text -and
            ($_.Current.Name -like "*HDR${arrow}SDR*" -or $_.Current.Name -like '*HDR unmapped*')
        } | Select-Object -First 1
        return [bool]$script:toneMapLabel
    } 30
    $elements = $script:currentElements
    Check $foundLabel "Decoder reports an HDR tone-map state"
    if ($script:toneMapLabel) {
        Write-Host "Decoder status: $($script:toneMapLabel.Current.Name)"
        Check ($script:toneMapLabel.Current.Name -like "*HDR${arrow}SDR*") 'HDR source is SDR tone-mapped'
        Check ($script:toneMapLabel.Current.Name -notlike '*HDR unmapped*') 'Tone mapper did not fall back to unmapped HDR'
    } else {
        Check $false 'HDR tone-map status label present'
    }
    if ($ExpectedDecoderStatus) {
        Check ($script:toneMapLabel -and $script:toneMapLabel.Current.Name.Contains($ExpectedDecoderStatus)) `
            "Decoder reports expected path: $ExpectedDecoderStatus"
    }
    if ($ExpectSdrDisplayFallback) {
        $fallback = Wait-Until {
            @(Get-Elements $process.Id | Where-Object { $_.Current.Name -like '*SDR fallback*Windows HDR not active*' }).Count -gt 0
        } 5000
        Check ([bool]$fallback) 'Requested HDR output falls back to SDR on this display'
    }
    $hdrInfo = $elements | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text -and
        $_.Current.Name -match '^\d+\D\d+.*\bfps\b.*\bHDR\b'
    } | Select-Object -First 1
    Check ([bool]$hdrInfo) 'Source tile reports HDR metadata'

    # Play, pause, ensure the clock advances and freezes.
    $startMs = ConvertTo-Milliseconds $timeElement.Current.Name
    $playElement = Find-Button $elements 'Play'
    if (-not $playElement) { throw 'Play button not found.' }
    Invoke-Element $playElement
    $advanced = Wait-Until { (ConvertTo-Milliseconds $timeElement.Current.Name) -ge ($startMs + 800) } 12000
    Check $advanced "HDR playback advances the master clock (start ${startMs} ms, now $(ConvertTo-Milliseconds $timeElement.Current.Name) ms)"
    Invoke-Element $playElement
    $paused = Wait-Until { $playElement.Current.Name -eq 'Play' } 4000
    Check $paused 'HDR playback pauses'
    $pause1 = ConvertTo-Milliseconds $timeElement.Current.Name
    Start-Sleep -Milliseconds 700
    $pause2 = ConvertTo-Milliseconds $timeElement.Current.Name
    Check ($pause1 -eq $pause2) "HDR clock is frozen while paused (${pause1} ms)"

    # Seek to the middle of the timeline (slider SetValue followed by a real
    # click/release, matching the application's sliderReleased seek).
    $slider = $elements | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Slider
    } | Sort-Object { $_.Current.BoundingRectangle.Width } -Descending | Select-Object -First 1
    if (-not $slider) { throw 'Timeline slider not found.' }
    $range = $slider.GetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern)
    $middle = ($range.Current.Minimum + $range.Current.Maximum) / 2
    $range.SetValue($middle)
    Start-Sleep -Milliseconds 300
    $sliderRect = $slider.Current.BoundingRectangle
    $centerX = [int]($sliderRect.X + $sliderRect.Width / 2)
    $centerY = [int]($sliderRect.Y + $sliderRect.Height / 2)
    Drag-FromTo $centerX $centerY $centerX $centerY
    $seekReached = Wait-Until { (ConvertTo-Milliseconds $timeElement.Current.Name) -gt ($pause2 + 500) } 15000
    Check $seekReached "HDR timeline seek advances the clock (${pause2} -> $(ConvertTo-Milliseconds $timeElement.Current.Name) ms)"
    # A 4K HDR software decode restarts from the previous keyframe, so give the
    # seek and the following frame step room before judging them.
    Start-Sleep -Milliseconds 2000

    # Frame stepping must not hang or crash with the tone-map graph active.
    $stepForward = Find-Button $elements 'Next frame'
    $stepBack = Find-Button $elements 'Previous frame'
    if ($stepForward -and $stepBack) {
        $before = ConvertTo-Milliseconds $timeElement.Current.Name
        Invoke-Element $stepForward
        $stepped = Wait-Until { (ConvertTo-Milliseconds $timeElement.Current.Name) -gt $before } 20000
        if (-not $stepped) {
            Invoke-Element $stepForward
            $stepped = Wait-Until { (ConvertTo-Milliseconds $timeElement.Current.Name) -gt $before } 20000
        }
        Check $stepped "HDR frame step forward works (${before} -> $(ConvertTo-Milliseconds $timeElement.Current.Name) ms)"
        $afterForward = ConvertTo-Milliseconds $timeElement.Current.Name
        Invoke-Element $stepBack
        $back = Wait-Until { (ConvertTo-Milliseconds $timeElement.Current.Name) -lt $afterForward } 20000
        Check $back "HDR frame step backward works (${afterForward} -> $(ConvertTo-Milliseconds $timeElement.Current.Name) ms)"
    } else {
        Check $false 'Frame step controls found'
    }

    $screenshot = Join-Path $ScreenshotDir ("hdr_tonemap_run{0}.png" -f $run)
    Save-Window $process.MainWindowHandle $screenshot
    Write-Host "Screenshot: $screenshot"

    $process.Refresh()
    $workingSetMb = [int]($process.WorkingSet64 / 1MB)
    Write-Host "Working set: $workingSetMb MB"
    Check ($workingSetMb -lt 8192) "HDR working set stays bounded (${workingSetMb} MB)"

    $process.CloseMainWindow() | Out-Null
    $exitDeadline = (Get-Date).AddSeconds(12)
    while (-not $process.HasExited -and (Get-Date) -lt $exitDeadline) { Start-Sleep -Milliseconds 250 }
    Check ($process.HasExited) 'HDR session closes without hanging'
    if (-not $process.HasExited) { $process.Kill() }
}

Write-Host ''
Write-Host "HDR checks: $($script:checks - $script:failures)/$($script:checks) passed" -ForegroundColor Cyan
if ($script:failures -gt 0) { exit 1 }
exit 0
