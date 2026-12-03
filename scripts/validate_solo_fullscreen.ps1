$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$build = (Resolve-Path (Join-Path $PSScriptRoot '..\build')).Path
$clip = Join-Path $build 'testmedia\clipA_720p30.mp4'
$p = Start-Process (Join-Path $build 'VideoCompareStudio.exe') -ArgumentList ('"' + $clip + '"') -PassThru
try {
    function Get-Ui {
        $p.Refresh()
        $handle = $p.MainWindowHandle
        if ($handle -eq [IntPtr]::Zero) { return }
        $script:window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        $window.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
    }
    function Find-Tile($elements) {
        $elements | Where-Object { $_.Current.ClassName -eq 'QFrame' -and $_.Current.Name -match '^A\s\s.*clipA' } | Select-Object -First 1
    }
    $until = [DateTime]::UtcNow.AddSeconds(12)
    do {
        $ui = Get-Ui
        $tile = Find-Tile $ui
        if (!$tile) { Start-Sleep -Milliseconds 100 }
    } until ($tile -or [DateTime]::UtcNow -gt $until)
    if (!$tile) { throw 'Source A was not loaded' }
    $button = $ui | Where-Object { $_.Current.Name -eq 'Fullscreen (F11)' } | Select-Object -First 1
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Milliseconds 600
    $tile = Find-Tile (Get-Ui)
    $cell = $tile.Current.BoundingRectangle
    $bounds = $window.Current.BoundingRectangle
    if ($cell.Width -lt $bounds.Width * 0.98 -or $cell.Height -lt $bounds.Height * 0.98) {
        throw "Single tile $($cell.Width)x$($cell.Height) did not fill window $($bounds.Width)x$($bounds.Height)"
    }
    Write-Output "PASS: single source fills fullscreen window ($($cell.Width)x$($cell.Height))"
} finally {
    if (!$p.HasExited) {
        $null = $p.CloseMainWindow()
        if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() }
    }
}
