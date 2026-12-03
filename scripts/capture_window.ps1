param([string]$Clip, [string]$Out = 'build\window_capture.png', [int]$Wait = 4, [switch]$Fullscreen)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing
$build = (Resolve-Path (Join-Path $PSScriptRoot '..\build')).Path
# Clear stale modal dialogs from earlier failed launches.
$root = [Windows.Automation.AutomationElement]::RootElement
$okCondition = New-Object Windows.Automation.PropertyCondition(
    [Windows.Automation.AutomationElement]::NameProperty, '确定')
$okCondition2 = New-Object Windows.Automation.PropertyCondition(
    [Windows.Automation.AutomationElement]::NameProperty, 'OK')
foreach ($condition in @($okCondition, $okCondition2)) {
    foreach ($button in @($root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition))) {
        try { $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() } catch {}
    }
}
$p = Start-Process (Join-Path $build 'VideoCompareStudio.exe') -ArgumentList @('--play', ('"' + (Resolve-Path -LiteralPath $Clip).Path + '"')) -PassThru
try {
    Start-Sleep -Seconds $Wait
    $p.Refresh()
    $window = [Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
    if ($Fullscreen) {
        $button = $window.FindFirst([Windows.Automation.TreeScope]::Descendants,
            (New-Object Windows.Automation.PropertyCondition(
                [Windows.Automation.AutomationElement]::NameProperty, 'Fullscreen (F11)')))
        $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        Start-Sleep -Seconds 2
        $p.Refresh()
        $window = [Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
    }
    $bounds = $window.Current.BoundingRectangle
    $bitmap = New-Object System.Drawing.Bitmap([int]$bounds.Width, [int]$bounds.Height)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen([int]$bounds.X, [int]$bounds.Y, 0, 0, $bitmap.Size)
    $graphics.Dispose()
    $path = Join-Path (Split-Path $PSScriptRoot -Parent) $Out
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
    Write-Output $path
} finally {
    if (!$p.HasExited) { $null = $p.CloseMainWindow(); if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() } }
}
