# Windows UI Automation regression for independent source transport.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$build = Join-Path $PSScriptRoot '..\build'
$proc = Start-Process (Join-Path $build 'VideoCompareStudio.exe') -ArgumentList @(
    ('"' + (Join-Path $build 'testmedia\clipA_720p30.mp4') + '"'),
    ('"' + (Join-Path $build 'testmedia\clipB_1080p25.mp4') + '"')) -PassThru
try {
    function Element($name) {
        $element = [System.Windows.Automation.AutomationElement]
        $proc.Refresh()
        if ($proc.HasExited) { throw "Application exited ($($proc.ExitCode))" }
        if ($proc.MainWindowHandle -eq 0) { return $null }
        $window = $element::FromHandle($proc.MainWindowHandle)
        $filter = New-Object System.Windows.Automation.PropertyCondition($element::NameProperty, $name)
        $window.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $filter)
    }
    function Range($name) {
        (Element "Source $name position").GetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern)
    }
    function Invoke-Button($name) {
        (Element $name).GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    }
    function Wait-For([scriptblock]$condition, [string]$message) {
        $until = [DateTime]::UtcNow.AddSeconds(10)
        do {
            if (& $condition) { Write-Output "PASS  $message"; return }
            Start-Sleep -Milliseconds 100
        } while ([DateTime]::UtcNow -lt $until)
        throw "FAIL  $message"
    }
    Wait-For { (Element 'Source B position') -and (Element ('GPU decode ' + [char]0x00B7 + ' D3D11VA')) } 'Both source controls loaded'
    (Range A).SetValue(25000)
    Invoke-Button 'Next frame A'
    Wait-For {
        $positionA = (Range A).Current.Value
        $positionA -gt 25000 -and $positionA -lt 26000 -and (Range B).Current.Value -eq 0
    } 'Immediate step after seek uses the new A frame without moving B'
    (Range A).SetValue(50000)
    Wait-For { (Range A).Current.Value -ge 50000 -and (Range B).Current.Value -eq 0 -and (Element 'Rejoin master A').Current.IsEnabled } 'Seek A to midpoint without moving B'
    $a = (Range A).Current.Value
    Invoke-Button 'Next frame A'
    Wait-For { (Range A).Current.Value -gt $a -and (Range B).Current.Value -eq 0 } 'Step A forward without moving B'
    Invoke-Button 'Previous frame A'
    Wait-For { (Range A).Current.Value -eq $a } 'Step A back to the same frame'
    Invoke-Button 'Independent playback A'
    Wait-For { (Range A).Current.Value -gt ($a + 500) -and (Range B).Current.Value -eq 0 } 'Play A while B stays paused'
    Invoke-Button 'Independent playback A'
    Start-Sleep -Milliseconds 300
    $paused = (Range A).Current.Value
    Start-Sleep -Milliseconds 400
    if ((Range A).Current.Value -ne $paused) { throw 'FAIL  Pause A' }
    Write-Output 'PASS  Pause A'
    (Range A).SetValue(100000)
    Wait-For { (Range A).Current.Value -ge 99000 -and (Range B).Current.Value -eq 0 } 'End of A selects its last frame without moving B'
    Invoke-Button 'Rejoin master A'
    Wait-For { (Range A).Current.Value -eq 0 -and !(Element 'Rejoin master A').Current.IsEnabled } 'A rejoins the paused master at zero'
} finally {
    if (!$proc.HasExited) {
        $null = $proc.CloseMainWindow()
        if (!$proc.WaitForExit(5000)) { Stop-Process -Id $proc.Id -Force }
    }
}
