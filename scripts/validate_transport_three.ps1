# Three sources: drag, play, pause, and per-source step must stay consistent.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, Microsoft.VisualBasic
$build = (Resolve-Path (Join-Path $PSScriptRoot '..\build')).Path
$clips = @('clipA_720p30.mp4', 'clipB_1080p25.mp4', 'clipA_720p30.mp4') |
    ForEach-Object { '"' + (Join-Path $build "testmedia\$_") + '"' }
$p = Start-Process (Join-Path $build 'VideoCompareStudio.exe') -ArgumentList $clips -PassThru
$checks = 0
try {
    $until = [DateTime]::UtcNow.AddSeconds(12)
    do {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 100
    } until ([DateTime]::UtcNow -gt $until)
    function Element([string]$name) {
        $p.Refresh()
        $window = [Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
        $window.FindFirst([Windows.Automation.TreeScope]::Descendants,
            (New-Object Windows.Automation.PropertyCondition(
                [Windows.Automation.AutomationElement]::NameProperty, $name)))
    }
    function Invoke-Element([string]$name) {
        $element = Element $name
        if (!$element) { throw "Control not found: $name" }
        $element.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        Start-Sleep -Milliseconds 250
    }
    function Position([string]$name) {
        $slider = Element $name
        if (!$slider) { throw "Position control not found: $name" }
        return [int]$slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern).Current.Value
    }
    function Set-Position([string]$name, [int]$value) {
        $slider = Element $name
        if (!$slider) { throw "Position control not found: $name" }
        $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern).SetValue($value)
        Start-Sleep -Milliseconds 450
    }
    function Check([bool]$condition, [string]$message) {
        if (!$condition) { throw "FAIL: $message" }
        $script:checks++
        Write-Output "PASS  $message"
    }

    $untilReady = [DateTime]::UtcNow.AddSeconds(18)
    do {
        $ready = (Element 'Source C position') -and (Element 'Next frame C')
        if (!$ready) { Start-Sleep -Milliseconds 250 }
    } until ($ready -or [DateTime]::UtcNow -gt $untilReady)
    Check $ready 'Three-source transport available'
    $null = [Microsoft.VisualBasic.Interaction]::AppActivate($p.Id)

    Set-Position 'Source A position' 30000
    Set-Position 'Source B position' 50000
    Set-Position 'Source C position' 70000
    Check ((Position 'Source A position') -ge 29500 -and (Position 'Source B position') -ge 49500 -and
           (Position 'Source C position') -ge 69500) 'All three sliders seek independently'

    Invoke-Element 'Next frame C'
    $stepC = Position 'Source C position'
    Check ($stepC -ge 70000) 'Stepping source C keeps its position'

    Invoke-Element 'Play'
    Start-Sleep -Milliseconds 900
    $a = Position 'Source A position'
    $b = Position 'Source B position'
    $c = Position 'Source C position'
    Check ($a -gt 30000 -and $b -gt 50000 -and $c -ge $stepC) 'Play advances all three sources'

    Invoke-Element 'Pause'
    Start-Sleep -Milliseconds 400
    $fa = Position 'Source A position'
    $fb = Position 'Source B position'
    $fc = Position 'Source C position'
    Start-Sleep -Milliseconds 600
    Check ((Position 'Source A position') -eq $fa -and (Position 'Source B position') -eq $fb -and
           (Position 'Source C position') -eq $fc) 'Pause freezes all three sources'

    Invoke-Element 'Play'
    Start-Sleep -Milliseconds 800
    Check ((Position 'Source A position') -gt $fa) 'Second play resumes again after a pause'
    Write-Output "Three-source transport checks: $script:checks passed"
} finally {
    if (!$p.HasExited) {
        $null = $p.CloseMainWindow()
        if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() }
    }
}
