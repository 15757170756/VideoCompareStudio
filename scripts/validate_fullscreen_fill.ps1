# Captures a four-tile fullscreen window and checks the video content reaches
# the window edges instead of leaving an off-centre band.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing
$build = (Resolve-Path (Join-Path $PSScriptRoot '..\build')).Path
$clip = Join-Path $build 'testmedia\clipA_720p30.mp4'
$args = @()
for ($i = 1; $i -le 4; ++$i) { $args += @('--slot', "$i", ('"' + $clip + '"')) }
$p = Start-Process (Join-Path $build 'VideoCompareStudio.exe') -ArgumentList $args -PassThru
try {
    $until = [DateTime]::UtcNow.AddSeconds(15)
    do {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
            $script:window = [Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
        }
        Start-Sleep -Milliseconds 200
    } until ($window -or [DateTime]::UtcNow -gt $until)
    Start-Sleep -Seconds 2
    $p.Refresh()
    $window = [Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
    $button = $window.FindFirst([Windows.Automation.TreeScope]::Descendants,
        (New-Object Windows.Automation.PropertyCondition(
            [Windows.Automation.AutomationElement]::NameProperty, 'Fullscreen (F11)')))| Select-Object -First 1
    if (!$button) { throw 'Fullscreen button not found' }
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Seconds 3
    $bounds = $window.Current.BoundingRectangle
    $bitmap = New-Object System.Drawing.Bitmap([int]$bounds.Width, [int]$bounds.Height)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen([int]$bounds.X, [int]$bounds.Y, 0, 0, $bitmap.Size)
    $graphics.Dispose()
    $bottom = $bitmap.Height - 3
    $dark = 0
    for ($x = 0; $x -lt $bitmap.Width; $x += 32) {
        $c = $bitmap.GetPixel($x, $bottom)
        if ($c.R + $c.G + $c.B -lt 30) { $dark++ }
    }
    $samples = [math]::Ceiling($bitmap.Width / 32)
    $bitmap.Save((Join-Path $build 'fullscreen_fill.png'), [System.Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
    Write-Output "Bottom-row dark samples: $dark / $samples"
    if ($dark -gt ($samples * 0.5)) { throw 'Fullscreen leaves a band below the video grid' }
    Write-Output 'PASS: four tiles reach the bottom edge in fullscreen'
} finally {
    if (!$p.HasExited) {
        $null = $p.CloseMainWindow()
        if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() }
    }
}
