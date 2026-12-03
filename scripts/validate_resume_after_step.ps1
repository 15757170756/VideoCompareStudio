# Both sources stepped independently, then the timeline Play button must resume.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, Microsoft.VisualBasic
$build = (Resolve-Path (Join-Path $PSScriptRoot '..\build')).Path
$clipA = Join-Path $build 'testmedia\clipA_720p30.mp4'
$clipB = Join-Path $build 'testmedia\clipB_1080p25.mp4'
$p = Start-Process (Join-Path $build 'VideoCompareStudio.exe') -ArgumentList @(('"' + $clipA + '"'), ('"' + $clipB + '"')) -PassThru
try {
    $until = [DateTime]::UtcNow.AddSeconds(12)
    do {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 100
    } until ([DateTime]::UtcNow -gt $until)
    $script:window = [Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
    function Element([string]$name) {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
            $script:window = [Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
        }
        $script:window.FindFirst([Windows.Automation.TreeScope]::Descendants,
            (New-Object Windows.Automation.PropertyCondition(
                [Windows.Automation.AutomationElement]::NameProperty, $name)))
    }
    function Invoke-Element([string]$name) {
        $element = Element $name
        if (!$element) { throw "Control not found: $name" }
        $element.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        Start-Sleep -Milliseconds 350
    }
    function Frame-Of([string]$positionName) {
        $slider = Element $positionName
        if (!$slider) { throw "Position control not found: $positionName" }
        $range = $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern).Current.Value
        return [int]$range
    }
    $untilReady = [DateTime]::UtcNow.AddSeconds(15)
    do {
        $ready = (Element 'Source B position') -and (Element 'Previous frame B')
        if (!$ready) { Start-Sleep -Milliseconds 200 }
    } until ($ready -or [DateTime]::UtcNow -gt $untilReady)
    if (!$ready) { throw 'Two-source transport did not appear' }

    Invoke-Element 'Next frame A'
    Invoke-Element 'Next frame A'
    Invoke-Element 'Next frame B'
    $afterStepA = Frame-Of 'Source A position'
    $afterStepB = Frame-Of 'Source B position'

    $null = [Microsoft.VisualBasic.Interaction]::AppActivate($p.Id)
    Invoke-Element 'Play'
    Start-Sleep -Milliseconds 1200
    $resumedA = Frame-Of 'Source A position'
    $resumedB = Frame-Of 'Source B position'
    if ($resumedA -le $afterStepA -and $resumedB -le $afterStepB) {
        throw "Play did not resume either independent source (A $afterStepA->$resumedA, B $afterStepB->$resumedB)"
    }
    Write-Output "PASS: timeline Play resumes stepped sources (A $afterStepA->$resumedA, B $afterStepB->$resumedB)"
} finally {
    if (!$p.HasExited) {
        $null = $p.CloseMainWindow()
        if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() }
    }
}
