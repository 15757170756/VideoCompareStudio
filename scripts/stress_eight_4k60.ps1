# Eight 4K60 sources stress test for VideoCompare Studio.
# Loads eight 3840x2160@60 H.264 clips, plays them together and samples GPU
# decoder utilization, GPU memory, power, process working set and timeline
# progress once per second. Also checks which tiles keep updating.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\stress_eight_4k60.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\stress_eight_4k60.ps1 -DurationSec 20

[CmdletBinding()]
param(
    [string]$Exe,
    [string]$ClipDir,
    [int]$DurationSec = 10,
    [int]$LaunchTimeoutSec = 30,
    [int]$ReadyTimeoutSec = 45
)

$ErrorActionPreference = 'Stop'
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\VideoCompareStudio.exe' }
if (-not $ClipDir) { $ClipDir = Join-Path $PSScriptRoot '..\build\stress4k' }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class VcsStress {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint attach, uint attachTo, bool attachFlag);
}
'@ -ErrorAction SilentlyContinue
[VcsStress]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

$script:failures = 0
$script:checks = 0
$script:timeElement = $null
$script:smiPath = $null
$script:tempDir = Join-Path $env:TEMP 'vcs_stress_4k60'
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
    Start-Sleep -Milliseconds 150
}

function Wait-Until([scriptblock]$condition, [int]$timeoutMs) {
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        if (& $condition) { return $true }
        Start-Sleep -Milliseconds 250
    }
    return [bool](& $condition)
}

function Ensure-Foreground([IntPtr]$handle) {
    for ($attempt = 0; $attempt -lt 3; $attempt++) {
        $foreground = [VcsStress]::GetForegroundWindow()
        $foregroundThread = [VcsStress]::GetWindowThreadProcessId($foreground, [IntPtr]::Zero)
        $currentThread = [VcsStress]::GetCurrentThreadId()
        [VcsStress]::AttachThreadInput($currentThread, $foregroundThread, $true) | Out-Null
        [VcsStress]::SetWindowPos($handle, [IntPtr](-1), 0, 0, 0, 0, 0x0043) | Out-Null
        [VcsStress]::SetForegroundWindow($handle) | Out-Null
        [VcsStress]::AttachThreadInput($currentThread, $foregroundThread, $false) | Out-Null
        Start-Sleep -Milliseconds 300
        if ([VcsStress]::GetForegroundWindow() -eq $handle) { return $true }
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

function Get-SmiSample {
    if (-not $script:smiPath) { return $null }
    try {
        $raw = & $script:smiPath --query-gpu=utilization.gpu,utilization.decoder,memory.used,power.draw --format=csv,noheader,nounits 2>$null
        $parts = ($raw -join '') -split ','
        if ($parts.Count -ge 4) {
            return [pscustomobject]@{
                Gpu = [double]$parts[0].Trim()
                Decoder = [double]$parts[1].Trim()
                Memory = [double]$parts[2].Trim()
                Power = [double]$parts[3].Trim()
            }
        }
    } catch { }
    return $null
}

$smiCandidate = 'C:\Windows\System32\nvidia-smi.exe'
if (Test-Path -LiteralPath $smiCandidate) { $script:smiPath = $smiCandidate }
else {
    $command = Get-Command nvidia-smi -ErrorAction SilentlyContinue
    if ($command) { $script:smiPath = $command.Source }
}

if (-not (Test-Path -LiteralPath $Exe)) { throw "Executable not found: $Exe" }
$clips = @()
for ($i = 1; $i -le 8; $i++) {
    $path = Join-Path $ClipDir ("clip4k60_{0}.mp4" -f $i)
    if (-not (Test-Path -LiteralPath $path)) { throw "Missing 4K60 clip: $path" }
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
    Start-Sleep -Milliseconds 300
}
if (-not $script:timeElement) { throw 'Timeline label did not appear within the timeout.' }

Check (Ensure-Foreground $process.MainWindowHandle) 'Application window is in the foreground'

$ready = Wait-Until {
    $current = Get-Elements $process.Id
    $labels = $current | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text -and
        ($_.Current.Name -like 'GPU decode*' -or $_.Current.Name -like 'CPU decode*' -or
         $_.Current.Name -like 'Proxy preview*' -or $_.Current.Name -like 'Decoder error*')
    }
    return ($labels.Count -ge 8)
} $ReadyTimeoutSec

$elements = Get-Elements $process.Id
$gpuCount = ($elements | Where-Object { $_.Current.Name -like 'GPU decode*' }).Count
$cpuCount = ($elements | Where-Object { $_.Current.Name -like 'CPU decode*' }).Count
$errorCount = ($elements | Where-Object { $_.Current.Name -like 'Decoder error*' }).Count
Check $ready "All 8 4K60 sources finished decoder negotiation (GPU=$gpuCount, CPU=$cpuCount, errors=$errorCount)"
Write-Host "Duration label: $($script:timeElement.Current.Name)"

$playElement = Find-Button $elements 'Play'
if (-not $playElement) { throw 'Play button was not found.' }

$frameRects = @{}
foreach ($slot in @('A', 'B', 'C', 'D', 'E', 'F', 'G', 'H')) {
    $rect = Get-FramePreviewRect $elements $slot
    if ($rect) { $frameRects[$slot] = $rect }
}
Write-Host "Tile preview regions: $($frameRects.Count)/8"

$beforeSample = Get-SmiSample
$watch = [System.Diagnostics.Stopwatch]::StartNew()
Invoke-Element $playElement

# Early real-time checkpoint: the master clock is wall based, so after roughly
# two seconds of playback the timeline must be within about one second of wall.
Start-Sleep -Milliseconds 2000
$earlyWall = [int]$watch.ElapsedMilliseconds
$earlyApp = Current-TimeMs
$earlyDelta = [math]::Abs($earlyApp - $earlyWall)
Write-Host ("2 s checkpoint: app {0} ms, wall {1} ms, delta {2} ms" -f $earlyApp, $earlyWall, $earlyDelta)
Check ($earlyDelta -le 1200) 'Master clock tracks wall time at the 2 s checkpoint'

# Fixed 10 s wall-clock checkpoint with no screenshot work in between: under
# eight 4K60 streams, PNG encoding and accessibility queries can themselves take
# seconds, so they must not contaminate the real-time measurement.
$remaining = 10000 - [int]$watch.ElapsedMilliseconds
if ($remaining -gt 0) { Start-Sleep -Milliseconds $remaining }
$tenWall = [int]$watch.ElapsedMilliseconds
$tenApp = Current-TimeMs
$tenDelta = [math]::Abs($tenApp - $tenWall)
Write-Host ("10 s checkpoint: app {0} ms, wall {1} ms, delta {2} ms" -f $tenApp, $tenWall, $tenDelta)
Check ($tenDelta -le 1500) 'Master clock stays within 1.5 s of wall time after 10 s'

# Tile-update check next, while the clip has plenty of time left. Capturing
# sixteen 4K regions is expensive, so it must not distort the timing checks.
Start-Sleep -Milliseconds 800
$tileUpdateCount = -1
if ($frameRects.Count -eq 8) {
    Save-Screen (Join-Path $PSScriptRoot '..\build\stress_4k60.png')
    $beforeHashes = @{}
    foreach ($slot in $frameRects.Keys) {
        $beforeHashes[$slot] = (Get-FileHash (Save-Region $frameRects[$slot] ("before_$slot.png")) -Algorithm SHA256).Hash
    }
    Start-Sleep -Milliseconds 500
    $tileUpdateCount = 0
    foreach ($slot in $frameRects.Keys) {
        $after = (Get-FileHash (Save-Region $frameRects[$slot] ("after_$slot.png")) -Algorithm SHA256).Hash
        if ($after -ne $beforeHashes[$slot]) { $tileUpdateCount++ }
    }
}

$samples = @()
for ($second = 1; $second -le $DurationSec; $second++) {
    Start-Sleep -Milliseconds 900
    $smi = Get-SmiSample
    $process.Refresh()
    $gpuPct = -1; $decoderPct = -1; $gpuMemMb = -1; $powerW = -1
    if ($smi) {
        $gpuPct = $smi.Gpu
        $decoderPct = $smi.Decoder
        $gpuMemMb = $smi.Memory
        $powerW = $smi.Power
    }
    $sample = [pscustomobject]@{
        Second = $second
        WallMs = [int]$watch.ElapsedMilliseconds
        AppMs = (Current-TimeMs)
        WsMb = [int]($process.WorkingSet64 / 1MB)
        GpuPct = $gpuPct
        DecoderPct = $decoderPct
        GpuMemMb = $gpuMemMb
        PowerW = $powerW
    }
    $samples += $sample
}

$pauseElement = Find-Button (Get-Elements $process.Id) 'Pause'
if ($pauseElement) { Invoke-Element $pauseElement }

$alive = -not $process.HasExited
Check $alive 'Application stays alive during eight 4K60 playback'
Check ($samples.Count -ge 2) 'Collected playback samples'
if ($samples.Count -ge 2) {
    Write-Host ("Timeline at end of sampling: {0}" -f $script:timeElement.Current.Name)
}

if ($tileUpdateCount -ge 0) {
    Write-Host "Tiles updating between two captures: $tileUpdateCount/8"
}

if ($samples.Count -gt 0) {
    $gpuSamples = $samples | Where-Object { $_.GpuPct -ge 0 }
    if ($gpuSamples.Count -gt 0) {
        $gpuAvg = ($gpuSamples | Measure-Object GpuPct -Average).Average
        $decAvg = ($gpuSamples | Measure-Object DecoderPct -Average).Average
        $decMax = ($gpuSamples | Measure-Object DecoderPct -Maximum).Maximum
        $memMax = ($gpuSamples | Measure-Object GpuMemMb -Maximum).Maximum
        $powerAvg = ($gpuSamples | Measure-Object PowerW -Average).Average
        Write-Host ("GPU: avg {0:N0}%  decoder avg {1:N0}% max {2:N0}%  VRAM max {3:N0} MB  power avg {4:N1} W" -f $gpuAvg, $decAvg, $decMax, $memMax, $powerAvg)
    }
    $wsMax = ($samples | Measure-Object WsMb -Maximum).Maximum
    Write-Host "Working set max: $wsMax MB"
    if ($beforeSample) {
        Write-Host ("GPU baseline before playback: {0:N0}% decoder, {1:N0} MB VRAM" -f $beforeSample.Decoder, $beforeSample.Memory)
    }
}

$csvPath = Join-Path $PSScriptRoot '..\build\stress_4k60_samples.csv'
$samples | Export-Csv -Path $csvPath -NoTypeInformation -Encoding UTF8
Write-Host "Samples: $csvPath"

if (-not $process.HasExited) {
    $process.CloseMainWindow() | Out-Null
    $exitDeadline = (Get-Date).AddSeconds(12)
    while (-not $process.HasExited -and (Get-Date) -lt $exitDeadline) { Start-Sleep -Milliseconds 250 }
}
Check ($process.HasExited) 'Application closes after the 4K60 stress run'
if (-not $process.HasExited) { $process.Kill() }

Write-Host ''
Write-Host "4K60 stress checks: $($script:checks - $script:failures)/$($script:checks) passed" -ForegroundColor Cyan
if ($script:failures -gt 0) { exit 1 }
exit 0
