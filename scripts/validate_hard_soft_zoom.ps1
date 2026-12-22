# Fully automated hardware-vs-software zoom / Shift A/B comparison.
#
# Loads the same clip into both slots, forces slot 1 to D3D11VA and slot 2 to
# software decode, zooms with the real mouse-wheel path (linked views), clicks
# the two tiles, holds Shift and captures the before/zoom/Shift/release states.
# Pixel statistics are computed from the actual on-screen tiles.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\validate_hard_soft_zoom.ps1

[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$Clip = '',
    [string]$OutDir = '',
    [int]$WheelSteps = 5
)

$ErrorActionPreference = 'Stop'
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $Exe) { $Exe = Join-Path $scriptDir '..\out\VideoCompareStudio-4K-HDR\VideoCompareStudio.exe' }
if (-not $Clip) {
    # Avoid a non-ASCII literal in this Windows PowerShell 5 script; the file
    # name is ASCII and the containing directory is found by wildcard.
    $candidate = Get-ChildItem -Path 'E:\HuaWei\dji_pocket4p\*\02_Pocket4P_DJI_20260627165039_0013_D.MP4' -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($candidate) { $Clip = $candidate.FullName }
}
if (-not $OutDir) { $OutDir = Join-Path $scriptDir '..\out\verify-1219\hard-soft-auto' }
$OutDir = [System.IO.Path]::GetFullPath($OutDir)
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Globalization;

public class VcsHs {
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, IntPtr extra);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, IntPtr extra);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
    [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint attach, uint attachTo, bool attachFlag);
}

public static class VcsPixelStats {
    // Returns: [mean absolute channel difference, max channel difference,
    //           95th percentile channel difference, fraction of pixels > 8].
    public static double[] Compare(string path, int ax, int ay, int bx, int by, int w, int h) {
        using (var src = new Bitmap(path)) {
            var rectA = new Rectangle(ax, ay, w, h);
            var rectB = new Rectangle(bx, by, w, h);
            using (var a = src.Clone(rectA, PixelFormat.Format24bppRgb))
            using (var b = src.Clone(rectB, PixelFormat.Format24bppRgb)) {
                var da = a.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
                var db = b.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
                try {
                    var ba = new byte[da.Stride * h];
                    var bb = new byte[db.Stride * h];
                    Marshal.Copy(da.Scan0, ba, 0, ba.Length);
                    Marshal.Copy(db.Scan0, bb, 0, bb.Length);
                    long sum = 0, over8 = 0;
                    int max = 0;
                    var hist = new int[256];
                    for (int y = 0; y < h; ++y) {
                        int row = y * da.Stride;
                        for (int x = 0; x < w; ++x) {
                            int pixelMax = 0;
                            for (int c = 0; c < 3; ++c) {
                                int d = Math.Abs(ba[row + x * 3 + c] - bb[row + x * 3 + c]);
                                sum += d;
                                hist[d]++;
                                if (d > max) max = d;
                                if (d > pixelMax) pixelMax = d;
                            }
                            if (pixelMax > 8) over8++;
                        }
                    }
                    long total = (long)w * h * 3;
                    long need = (long)Math.Ceiling(total * 0.95);
                    long acc = 0;
                    int p95 = 0;
                    for (int i = 0; i < 256; ++i) {
                        acc += hist[i];
                        if (acc >= need) { p95 = i; break; }
                    }
                    return new double[] { sum / (double)total, max, p95, over8 / (double)((long)w * h) };
                } finally {
                    a.UnlockBits(da);
                    b.UnlockBits(db);
                }
            }
        }
    }
}
'@
[VcsHs]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

$script:failures = 0
$script:checks = 0
function Check([bool]$condition, [string]$message) {
    $script:checks++
    if ($condition) { Write-Host "PASS  $message" -ForegroundColor Green }
    else { $script:failures++; Write-Host "FAIL  $message" -ForegroundColor Red }
}

function Snap([string]$name) {
    $w = [VcsHs]::GetSystemMetrics(0); $h = [VcsHs]::GetSystemMetrics(1)
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen(0, 0, 0, 0, $bmp.Size)
    $g.Dispose()
    $path = Join-Path $OutDir $name
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return $path
}

function Ensure-Foreground([IntPtr]$handle) {
    for ($i = 0; $i -lt 4; ++$i) {
        $fg = [VcsHs]::GetForegroundWindow()
        $ft = [VcsHs]::GetWindowThreadProcessId($fg, [IntPtr]::Zero)
        $ct = [VcsHs]::GetCurrentThreadId()
        [VcsHs]::AttachThreadInput($ct, $ft, $true) | Out-Null
        [VcsHs]::SetWindowPos($handle, [IntPtr](-1), 0, 0, 0, 0, 0x0043) | Out-Null
        [VcsHs]::SetForegroundWindow($handle) | Out-Null
        [VcsHs]::AttachThreadInput($ct, $ft, $false) | Out-Null
        Start-Sleep -Milliseconds 200
        if ([VcsHs]::GetForegroundWindow() -eq $handle) { return $true }
    }
    return $false
}

function Move-To([int]$x, [int]$y) {
    [VcsHs]::SetCursorPos($x, $y) | Out-Null
    Start-Sleep -Milliseconds 120
}

function Click-At([int]$x, [int]$y) {
    Move-To $x $y
    [VcsHs]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [VcsHs]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 250
}

function Wheel-At([int]$x, [int]$y, [int]$steps) {
    Move-To $x $y
    for ($i = 0; $i -lt $steps; ++$i) {
        [VcsHs]::mouse_event(0x0800, 0, 0, 120, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 120
    }
    Start-Sleep -Milliseconds 500
}

function Key-Down([byte]$vk) { [VcsHs]::keybd_event($vk, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 80 }
function Key-Up([byte]$vk) { [VcsHs]::keybd_event($vk, 0, 2, [IntPtr]::Zero); Start-Sleep -Milliseconds 80 }

function Get-All($root) {
    $root.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                  [System.Windows.Automation.Condition]::TrueCondition)
}

function Find-TileRect($root, [string]$slot) {
    $all = Get-All $root
    $frames = @($all | Where-Object {
        $c = $_.Current
        $c.ControlType -eq [System.Windows.Automation.ControlType]::Custom -and
        $c.ClassName -eq 'QFrame' -and $c.Name -match ('^' + $slot + '\s\s')
    })
    foreach ($frame in $frames) {
        $groups = @(Get-All $frame | Where-Object {
            $c = $_.Current
            $c.ControlType -eq [System.Windows.Automation.ControlType]::Group -and
            $c.ClassName -eq 'QWidget' -and
            $c.BoundingRectangle.Width -gt 800 -and $c.BoundingRectangle.Height -gt 800
        })
        if ($groups.Count -gt 0) { return $groups[0].Current.BoundingRectangle }
    }
    return $null
}

function Get-ZoomReadouts($root) {
    @(Get-All $root | Where-Object {
        $_.Current.Name -match 'visible'
    } | ForEach-Object { $_.Current.Name })
}

function Format-Stats([double[]]$s) {
    return ('meanAbs={0:F3}/255 max={1} p95={2} >8={3:P1}' -f $s[0], $s[1], $s[2], $s[3])
}

function Compare-Region([string]$path, $rectA, $rectB, [int]$w, [int]$h) {
    $ax = [int]($rectA.X + ($rectA.Width - $w) / 2)
    $ay = [int]($rectA.Y + ($rectA.Height - $h) / 2)
    $bx = [int]($rectB.X + ($rectB.Width - $w) / 2)
    $by = [int]($rectB.Y + ($rectB.Height - $h) / 2)
    return [VcsPixelStats]::Compare($path, $ax, $ay, $bx, $by, $w, $h)
}

if (-not (Test-Path -LiteralPath $Exe)) { throw "Executable not found: $Exe" }
if (-not (Test-Path -LiteralPath $Clip)) { throw "Clip not found: $Clip" }
if (Get-Process VideoCompareStudio -ErrorAction SilentlyContinue) { throw 'VideoCompareStudio is already running; close it first.' }
$Exe = [System.IO.Path]::GetFullPath($Exe)
$logDir = Join-Path $env:LOCALAPPDATA 'VideoCompareStudio\logs'
$oldLogs = @{}
if (Test-Path $logDir) { Get-ChildItem $logDir -File | ForEach-Object { $oldLogs[$_.FullName] = $true } }

$env:VCS_FORCE_DECODE = '1=hardware,2=software'
$env:VCS_TRACE_VIEW = '1'
$env:VCS_PROFILE_DIR = $OutDir
$env:VCS_PROFILE_GPU = '1'
$env:VCS_PROFILE_TILES = '2'
$env:VCS_PROFILE_HUD = '1'
$env:VCS_TRACE_HDR_DECISION = '1'
$process = $null
$exitCode = 0

try {
    $arguments = @('--maximized', '--diagnostics', '--slot', '1', ('"' + $Clip + '"'),
                   '--slot', '2', ('"' + $Clip + '"'))
    $process = Start-Process -FilePath $Exe -ArgumentList $arguments -WorkingDirectory (Split-Path $Exe) -PassThru
    $deadline = (Get-Date).AddSeconds(40)
    while ((Get-Date) -lt $deadline) {
        if ($process.HasExited) { throw "Application exited during launch (code $($process.ExitCode))." }
        $process.Refresh()
        if ($process.MainWindowHandle -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 200
    }
    if ($process.MainWindowHandle -eq [IntPtr]::Zero) { throw 'No main window within 40 s.' }
    if (-not (Ensure-Foreground $process.MainWindowHandle)) { throw 'Could not bring the test window to the foreground.' }

    # Wait until both decoders proved their forced mode and both tile frames exist.
    $rectA = $null; $rectB = $null
    $deadline = (Get-Date).AddSeconds(40)
    while ((Get-Date) -lt $deadline) {
        $root = [System.Windows.Automation.AutomationElement]::FromHandle($process.MainWindowHandle)
        $all = Get-All $root
        $names = @($all | ForEach-Object { $_.Current.Name })
        $hasGpu = @($names | Where-Object { $_ -match '^GPU .*D3D11VA' }).Count -gt 0
        $hasCpu = @($names | Where-Object { $_ -match '^CPU ' }).Count -gt 0
        if ($hasGpu -and $hasCpu) {
            $rectA = Find-TileRect $root 'A'
            $rectB = Find-TileRect $root 'B'
            if ($rectA -and $rectB) { break }
        }
        Start-Sleep -Milliseconds 300
    }
    Check ($null -ne $rectA -and $null -ne $rectB) 'both tiles loaded (GPU D3D11VA + CPU software) and tile rectangles were found'
    if (-not $rectA -or -not $rectB) { throw 'Tiles did not become ready.' }

    Move-To 100 700
    Start-Sleep -Milliseconds 500
    $shot0 = Snap 'step0_1x.png'
    $w = 1600; $h = 900
    $base = Compare-Region $shot0 $rectA $rectB $w $h
    Write-Host ("1.00x baseline: " + (Format-Stats $base))

    # Program-controlled zoom: five real wheel notches over the left tile with linked views on.
    $acx = [int]($rectA.X + $rectA.Width / 2); $acy = [int]($rectA.Y + $rectA.Height / 2)
    $bcx = [int]($rectB.X + $rectB.Width / 2); $bcy = [int]($rectB.Y + $rectB.Height / 2)
    Wheel-At $acx $acy $WheelSteps
    Move-To 100 700
    Start-Sleep -Milliseconds 1200
    $shot1 = Snap 'step1_zoom.png'
    $expected = [math]::Pow(1.15, $WheelSteps)
    $root = [System.Windows.Automation.AutomationElement]::FromHandle($process.MainWindowHandle)
    $readouts = Get-ZoomReadouts $root
    $scales = @($readouts | ForEach-Object { if ($_ -match '([0-9]+\.[0-9]+)\D*visible') { [double]$Matches[1] } })
    Write-Host ("zoom readouts: " + (($readouts | Select-Object -Unique) -join ' | '))
    Check ($scales.Count -ge 2 -and (($scales | Select-Object -Unique).Count -eq 1)) 'both tiles report the same zoom factor after linked wheel'
    Check ($scales.Count -ge 1 -and [math]::Abs($scales[0] - [math]::Round($expected, 2)) -lt 0.006) ("wheel zoom equals 1.15^{0} = {1:F2}" -f $WheelSteps, $expected)
    $visible = @($readouts | ForEach-Object { if ($_ -match 'visible\s+(\d+)\D+(\d+)') { $Matches[1] + 'x' + $Matches[2] } } | Select-Object -Unique)
    Check ($visible.Count -eq 1) 'both zoom readouts report the same visible source area'
    Write-Host ("zoom bitmaps: compare 1600x900 center of both video widgets")

    $zoomed = Compare-Region $shot1 $rectA $rectB $w $h
    Write-Host ("2.01x hardware-vs-software: " + (Format-Stats $zoomed))
    Check ($zoomed[0] -lt 5.0) 'zoomed tiles show the same ROI (pixel diff is filter-level, not a double-crop)'

    # Select the compare pair by clicking both tiles, then compare with Shift A/B.
    Click-At $acx $acy
    Start-Sleep -Milliseconds 500
    Click-At $bcx $bcy
    Start-Sleep -Milliseconds 600
    Move-To 100 700
    Start-Sleep -Milliseconds 500
    $shot2 = Snap 'step2_selected.png'
    $selected = Compare-Region $shot2 $rectA $rectB $w $h
    Write-Host ("after clicking the pair: " + (Format-Stats $selected))

    Ensure-Foreground $process.MainWindowHandle | Out-Null
    Key-Down 0xA0
    Start-Sleep -Milliseconds 900
    $shot3 = Snap 'step3_shift_held.png'
    $held = Compare-Region $shot3 $rectA $rectB $w $h
    Write-Host ("Shift held (reference tile = candidate frame): " + (Format-Stats $held))
    Check ($held[1] -eq 0) 'Shift A/B shows identical pixels in both tiles'
    Key-Up 0xA0
    Start-Sleep -Milliseconds 900
    $shot4 = Snap 'step4_shift_released.png'
    $released = Compare-Region $shot4 $rectA $rectB $w $h
    Write-Host ("Shift released: " + (Format-Stats $released))
    Check ([math]::Abs($released[0] - $selected[0]) -lt 0.5) 'Shift release restores the hardware tile to its prior view'

    # The visual checks cannot name per-tile transforms; VCS_TRACE_VIEW logs the
    # exact normalized ViewTransform from every D3D11VideoWidget.
    $diag = Get-ChildItem $logDir -File -Filter ("playback-*-" + $process.Id + ".log") |
        Where-Object { -not $oldLogs.ContainsKey($_.FullName) } | Select-Object -First 1
    if ($diag) {
        $viewLines = @(Get-Content -LiteralPath $diag.FullName | Where-Object {
            $_ -match 'VCS_VIEW ([A-H]) ([0-9.]+) ([0-9.]+) ([0-9.]+)'
        })
        if ($viewLines.Count -gt 0) {
            $scaleA = $null; $scaleB = $null
            $lastA = $viewLines | Where-Object { $_ -match 'VCS_VIEW A ' } | Select-Object -Last 1
            $lastB = $viewLines | Where-Object { $_ -match 'VCS_VIEW B ' } | Select-Object -Last 1
            if ($lastA -match 'VCS_VIEW A ([0-9.]+)' ) { $scaleA = [double]$Matches[1] }
            if ($lastB -match 'VCS_VIEW B ([0-9.]+)' ) { $scaleB = [double]$Matches[1] }
            Write-Host ("VCS_VIEW last transforms: A={0} B={1}" -f $scaleA, $scaleB)
            Check ($null -ne $scaleA -and $null -ne $scaleB -and
                   [math]::Abs($scaleA - $scaleB) -lt 0.000001 -and
                   [math]::Abs($scaleA - $expected) -lt 0.001) 'VCS_VIEW trace: hardware and software tiles have the same exact zoom'
        }
    }

    Write-Host ("RESULT: {0}/{1} checks passed" -f ($script:checks - $script:failures), $script:checks)
    if ($script:failures -gt 0) { $exitCode = 1 }
} finally {
    if ($process) {
        if (-not $process.HasExited) {
            $null = $process.CloseMainWindow()
            if (-not $process.WaitForExit(6000)) { $process.Kill(); $process.WaitForExit(2000) | Out-Null }
        }
        if (Test-Path $logDir) {
            $newLog = Get-ChildItem $logDir -File -Filter ("playback-*-" + $process.Id + ".log") |
                Where-Object { -not $oldLogs.ContainsKey($_.FullName) } | Select-Object -First 1
            if ($newLog) { Copy-Item -Force $newLog.FullName (Join-Path $OutDir 'diagnostics.log') }
        }
    }
    foreach ($key in 'VCS_FORCE_DECODE','VCS_TRACE_VIEW','VCS_PROFILE_DIR','VCS_PROFILE_GPU',
                     'VCS_PROFILE_TILES','VCS_PROFILE_HUD','VCS_TRACE_HDR_DECISION') {
        Remove-Item ("Env:" + $key) -ErrorAction SilentlyContinue
    }
}
exit $exitCode
