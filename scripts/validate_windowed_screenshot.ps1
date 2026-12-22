# Automated check for the windowed-mode screenshot and the F12 shortcut.
#
# Launches the portable build in normal (non-fullscreen) windowed mode with a
# paused clip, invokes the top-bar screenshot button through UI Automation,
# verifies the new PNG is exactly the current video-grid rectangle, then checks
# the F12 shortcut in both windowed and fullscreen modes.

[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$Clip = '',
    [string]$OutDir = ''
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public class VcsShotApi {
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, IntPtr extra);
    public struct RECT { public int Left, Top, Right, Bottom; }
    public static double CompareCrop(string shotPath, string screenPath, int x, int y, int w, int h) {
        using (var shot = new Bitmap(shotPath))
        using (var full = new Bitmap(screenPath)) {
            if (shot.Width != w || shot.Height != h) return 1e9;
            var rect = new Rectangle(x, y, w, h);
            using (var crop = full.Clone(rect, PixelFormat.Format24bppRgb)) {
                var da = shot.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
                var db = crop.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
                try {
                    var ba = new byte[da.Stride * h];
                    var bb = new byte[db.Stride * h];
                    Marshal.Copy(da.Scan0, ba, 0, ba.Length);
                    Marshal.Copy(db.Scan0, bb, 0, bb.Length);
                    long sum = 0;
                    int max = 0;
                    for (int i = 0; i < ba.Length; ++i) {
                        int d = Math.Abs(ba[i] - bb[i]);
                        sum += d;
                        if (d > max) max = d;
                    }
                    return max == 0 ? 0.0 : (sum / (double)ba.Length);
                } finally {
                    shot.UnlockBits(da);
                    crop.UnlockBits(db);
                }
            }
        }
    }
}
'@
[VcsShotApi]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $Exe) { $Exe = Join-Path $scriptDir '..\out\VideoCompareStudio-4K-HDR\VideoCompareStudio.exe' }
if (-not $Clip) {
    $candidate = Get-ChildItem -Path 'E:\HuaWei\dji_pocket4p\*\02_Pocket4P_DJI_20260627165039_0013_D.MP4' -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($candidate) { $Clip = $candidate.FullName }
}
if (-not $OutDir) { $OutDir = Join-Path $scriptDir '..\out\verify-1219\windowed-screenshot' }
$OutDir = [System.IO.Path]::GetFullPath($OutDir)
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
if (-not (Test-Path -LiteralPath $Exe)) { throw "Executable not found: $Exe" }
if (-not (Test-Path -LiteralPath $Clip)) { throw "Clip not found: $Clip" }
if (Get-Process VideoCompareStudio -ErrorAction SilentlyContinue) { throw 'VideoCompareStudio is already running; close it first.' }

$script:failures = 0
function Check([bool]$condition, [string]$message) {
    if ($condition) { Write-Host "PASS  $message" -ForegroundColor Green }
    else { $script:failures++; Write-Host "FAIL  $message" -ForegroundColor Red }
}

function Get-Elements($root) {
    $root.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                  [System.Windows.Automation.Condition]::TrueCondition)
}
function Find-Button($root, [string]$namePattern) {
    @(Get-Elements $root | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Button -and
        $_.Current.Name -match $namePattern
    }) | Select-Object -First 1
}
function Find-GridRect($root) {
    $g = Get-Elements $root | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Group -and
        $_.Current.ClassName -eq 'vcs::VideoGrid'
    } | Select-Object -First 1
    if ($g) { return $g.Current.BoundingRectangle }
    return $null
}
function ShotList {
    $pict = Join-Path ([Environment]::GetFolderPath('MyPictures')) 'VideoCompareStudio'
    if (Test-Path $pict) { @(Get-ChildItem $pict -File -Filter 'VideoCompare-*.png') }
    else { @() }
}
function Wait-NewShot($before, [int]$timeoutMs) {
    $beforeSet = @{}
    foreach ($f in $before) { $beforeSet[$f.FullName] = $true }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    while ($watch.ElapsedMilliseconds -lt $timeoutMs) {
        $now = ShotList
        $new = @($now | Where-Object { -not $beforeSet.ContainsKey($_.FullName) })
        if ($new.Count -gt 0) { return $new | Sort-Object LastWriteTime | Select-Object -Last 1 }
        Start-Sleep -Milliseconds 100
    }
    return $null
}
function Save-Screen([string]$name) {
    $w = 3840; $h = 2160
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen(0, 0, 0, 0, $bmp.Size)
    $g.Dispose()
    $p = Join-Path $OutDir $name
    $bmp.Save($p, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return $p
}
function Image-Size([string]$path) {
    $im = [System.Drawing.Image]::FromFile($path)
    $s = "$($im.Width)x$($im.Height)"
    $im.Dispose()
    return $s
}
function Invoke-Button($button) {
    $button.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
}

$before = ShotList
$arguments = @('--diagnostics', '--slot', '1', ('"' + $Clip + '"'), '--slot', '2', ('"' + $Clip + '"'))
$process = Start-Process -FilePath ([System.IO.Path]::GetFullPath($Exe)) -ArgumentList $arguments -PassThru
try {
    $deadline = (Get-Date).AddSeconds(35)
    while ((Get-Date) -lt $deadline) {
        if ($process.HasExited) { throw "Application exited during launch ($($process.ExitCode))." }
        $process.Refresh(); if ($process.MainWindowHandle -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 200
    }
    if ($process.MainWindowHandle -eq [IntPtr]::Zero) { throw 'No main window.' }
    $root = [System.Windows.Automation.AutomationElement]::FromHandle($process.MainWindowHandle)
    $shotButton = $null
    $deadline = (Get-Date).AddSeconds(25)
    while ((Get-Date) -lt $deadline) {
        # Re-fetch the root: UIA can cache an early/pre-layout tree snapshot.
        $root = [System.Windows.Automation.AutomationElement]::FromHandle($process.MainWindowHandle)
        $shotButton = Find-Button $root 'F12'
        if ($shotButton) { break }
        Start-Sleep -Milliseconds 250
    }
    Check ($null -ne $shotButton) 'windowed top bar exposes a screenshot button (F12)'
    if (-not $shotButton) { throw 'screenshot button not found' }
    $grid = Find-GridRect $root
    Check ($null -ne $grid) 'video grid rectangle found via UI Automation'
    if ($grid) {
        Write-Host ("grid rect: x={0} y={1} w={2} h={3}" -f [int]$grid.X, [int]$grid.Y, [int]$grid.Width, [int]$grid.Height)
        Set-Content -LiteralPath (Join-Path $OutDir 'grid_rect.txt') -Value ("{0} {1} {2} {3}" -f [int]$grid.X, [int]$grid.Y, [int]$grid.Width, [int]$grid.Height)
    }

    # Move the pointer out of the video (no pixel-probe tooltip in the capture).
    [VcsShotApi]::SetCursorPos(10, 10) | Out-Null
    Start-Sleep -Milliseconds 700
    $beforeClickScreen = Save-Screen 'before_click_screen.png'
    Invoke-Button $shotButton
    $shot1 = Wait-NewShot $before 15000
    Check ($null -ne $shot1) 'top-bar screenshot button saved a new PNG'
    if ($shot1) {
        Add-Type -AssemblyName System.Drawing
        $copy1 = Join-Path $OutDir 'windowed_button.png'
        Copy-Item -Force $shot1.FullName $copy1
        $size = Image-Size $copy1
        $expected = ("{0}x{1}" -f [int]$grid.Width, [int]$grid.Height)
        Check ($size -eq $expected) "windowed screenshot is the video grid only ($size == $expected)"
        $pixelDiff = [VcsShotApi]::CompareCrop($copy1, $beforeClickScreen, [int]$grid.X, [int]$grid.Y, [int]$grid.Width, [int]$grid.Height)
        Check ($pixelDiff -eq 0) ("windowed screenshot matches the real-time screen crop pixel-for-pixel (diff={0})" -f $pixelDiff)
        Write-Host ("saved: " + $shot1.FullName)
    }

    # F12 should work in windowed mode as well.
    $before = ShotList
    [VcsShotApi]::SetForegroundWindow($process.MainWindowHandle) | Out-Null
    Start-Sleep -Milliseconds 200
    [VcsShotApi]::keybd_event(0x7B, 0, 0, [IntPtr]::Zero)
    [VcsShotApi]::keybd_event(0x7B, 0, 2, [IntPtr]::Zero)
    $shot2 = Wait-NewShot $before 15000
    Check ($null -ne $shot2) 'F12 saves a screenshot in windowed mode'
    if ($shot2) { Copy-Item -Force $shot2.FullName (Join-Path $OutDir 'windowed_f12.png') }

    # Existing fullscreen behavior must be unchanged (whole 3840x2160 screen).
    $root = [System.Windows.Automation.AutomationElement]::FromHandle($process.MainWindowHandle)
    $fullButton = Find-Button $root 'F11'
    if ($fullButton) {
        Invoke-Button $fullButton
        Start-Sleep -Milliseconds 1200
        $before = ShotList
        [VcsShotApi]::SetForegroundWindow($process.MainWindowHandle) | Out-Null
        [VcsShotApi]::keybd_event(0x7B, 0, 0, [IntPtr]::Zero)
        [VcsShotApi]::keybd_event(0x7B, 0, 2, [IntPtr]::Zero)
        $shot3 = Wait-NewShot $before 15000
        Check ($null -ne $shot3) 'F12 still saves a screenshot in fullscreen mode'
        if ($shot3) {
            $copy3 = Join-Path $OutDir 'fullscreen_f12.png'
            Copy-Item -Force $shot3.FullName $copy3
            Check ((Image-Size $copy3) -eq '3840x2160') 'fullscreen screenshot is still the full 3840x2160 screen'
        }
        [VcsShotApi]::keybd_event(0x1B, 0, 0, [IntPtr]::Zero)
        [VcsShotApi]::keybd_event(0x1B, 0, 2, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 700
    }
    Write-Host ("RESULT: {0} failures" -f $script:failures)
} finally {
    if (-not $process.HasExited) {
        $null = $process.CloseMainWindow()
        if (-not $process.WaitForExit(5000)) { $process.Kill(); $process.WaitForExit(2000) | Out-Null }
    }
}
exit $script:failures
