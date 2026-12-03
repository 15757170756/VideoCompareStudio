# Repeated drag/step/play/pause cycles across two independent sources.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, Microsoft.VisualBasic
$build = (Resolve-Path (Join-Path $PSScriptRoot '..\build')).Path
$clipA = Join-Path $build 'testmedia\clipA_720p30.mp4'
$clipB = Join-Path $build 'testmedia\clipB_1080p25.mp4'
$p = Start-Process (Join-Path $build 'VideoCompareStudio.exe') -ArgumentList @(('"' + $clipA + '"'), ('"' + $clipB + '"')) -PassThru
$checks = 0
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
        Start-Sleep -Milliseconds 250
    }
    function Position([string]$name) {
        $slider = Element $name
        if (!$slider) { throw "Position control not found: $name" }
        $range = $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
        return [pscustomobject]@{ Slider = $range; Value = [int]$range.Current.Value }
    }
    function Set-Position([string]$name, [int]$value) {
        $slider = Element $name
        if (!$slider) { throw "Position control not found: $name" }
        $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern).SetValue($value)
        Start-Sleep -Milliseconds 500
    }
    function Check([bool]$condition, [string]$message) {
        if (!$condition) { throw "FAIL: $message" }
        $script:checks++
        Write-Output "PASS  $message"
    }
    function Play([string]$name) {
        Invoke-Element $name
        Start-Sleep -Milliseconds 900
    }

    $untilReady = [DateTime]::UtcNow.AddSeconds(15)
    do {
        $ready = (Element 'Source B position') -and (Element 'Previous frame B')
        if (!$ready) { Start-Sleep -Milliseconds 200 }
    } until ($ready -or [DateTime]::UtcNow -gt $untilReady)
    Check $ready 'Two-source transport available'
    $null = [Microsoft.VisualBasic.Interaction]::AppActivate($p.Id)

    # Cycle 1: drag both sliders, play, pause.
    Set-Position 'Source A position' 40000
    Set-Position 'Source B position' 20000
    $a = (Position 'Source A position').Value
    $b = (Position 'Source B position').Value
    Check ($a -ge 39500 -and $b -ge 19500) 'Both sliders seek independently'
    Play 'Play'
    $aAfter = (Position 'Source A position').Value
    $bAfter = (Position 'Source B position').Value
    Check ($aAfter -gt $a -and $bAfter -gt $b) 'Play advances both dragged sources'
    Invoke-Element 'Pause'
    Start-Sleep -Milliseconds 350
    $pausedA = (Position 'Source A position').Value
    $pausedB = (Position 'Source B position').Value
    Start-Sleep -Milliseconds 600
    Check ((Position 'Source A position').Value -eq $pausedA -and
           (Position 'Source B position').Value -eq $pausedB) 'Pause freezes both sources'

    # Cycle 2: step both, then play from the stepped frames.
    Invoke-Element 'Next frame A'
    Invoke-Element 'Next frame B'
    Invoke-Element 'Previous frame A'
    Play 'Play'
    Start-Sleep -Milliseconds 700
    $stepA = (Position 'Source A position').Value
    $stepB = (Position 'Source B position').Value
    Check ($stepA -gt $pausedA -and $stepB -gt $pausedB) 'Play after stepping advances both'
    Invoke-Element 'Pause'
    Start-Sleep -Milliseconds 450
    $freezeA = (Position 'Source A position').Value
    Start-Sleep -Milliseconds 600
    Check ((Position 'Source A position').Value -eq $freezeA) 'Pause after stepping freezes again'

    # Cycle 3: alternate drag one source then the other while paused, then play.
    for ($round = 0; $round -lt 3; ++$round) {
        Set-Position 'Source A position' (10000 + 8000 * $round)
        Set-Position 'Source B position' (60000 - 8000 * $round)
    }
    $a = (Position 'Source A position').Value
    $b = (Position 'Source B position').Value
    Check ($a -ge 25000 -and $a -lt 30000 -and $b -ge 43000 -and $b -lt 47000) 'Repeated alternating drags keep both positions'
    Play 'Play'
    Start-Sleep -Milliseconds 700
    $aAfter = (Position 'Source A position').Value
    $bAfter = (Position 'Source B position').Value
    Check ($aAfter -gt $a -and $bAfter -gt $b) 'Play advances after alternating drags'
    Invoke-Element 'Pause'
    Start-Sleep -Milliseconds 400
    $frozen = (Position 'Source B position').Value
    Start-Sleep -Milliseconds 600
    Check ((Position 'Source B position').Value -eq $frozen) 'Source B stays frozen after the third pause'

    # Rapid alternating clicks must keep play/pause state in sync.
    $expectPlaying = $false
    for ($i = 0; $i -lt 4; ++$i) {
        $expectPlaying = !$expectPlaying
        if ($expectPlaying) { Invoke-Element 'Play' } else { Invoke-Element 'Pause' }
        Start-Sleep -Milliseconds 700
        $before = (Position 'Source A position').Value
        Start-Sleep -Milliseconds 500
        $after = (Position 'Source A position').Value
        $advanced = $after -gt $before
        $state = if ($advanced) { 'playing' } else { 'paused' }
        Check ($advanced -eq $expectPlaying) ("Rapid toggle {0}: {1} as expected" -f ($i + 1), $state)
    }

    Write-Output "Transport cycle checks: $script:checks passed"
} finally {
    if (!$p.HasExited) {
        $null = $p.CloseMainWindow()
        if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() }
    }
}
