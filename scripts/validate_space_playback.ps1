# Space must toggle playback without touching any transport control.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms
$build = (Resolve-Path (Join-Path $PSScriptRoot '..\build')).Path
$clip = Join-Path $build 'testmedia\clipA_720p30.mp4'
$p = Start-Process (Join-Path $build 'VideoCompareStudio.exe') -ArgumentList ('"' + $clip + '"') -PassThru
try {
    $untilWindow = [DateTime]::UtcNow.AddSeconds(10)
    do {
        $p.Refresh()
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 100
    } until ([DateTime]::UtcNow -gt $untilWindow)
    if ($p.MainWindowHandle -eq [IntPtr]::Zero) { throw 'Application window did not appear' }
    $window = [Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
    function Get-Frame {
        $p.Refresh()
        $script:window = [Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
        $all = $window.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
        foreach ($element in $all) {
            if ($element.Current.Name -match 'frame (\d+)') { return [int]$Matches[1] }
        }
        return -1
    }
    $until = [DateTime]::UtcNow.AddSeconds(15)
    do {
        $first = Get-Frame
        if ($first -ge 0) { break }
        Start-Sleep -Milliseconds 200
    } until ([DateTime]::UtcNow -gt $until)
    if ($first -lt 0) { throw 'Timeline frame readout was not found' }
    function Send-ToPlayer([string]$keys) {
        # SendKeys targets the foreground window; keep the player activated.
        Add-Type -AssemblyName Microsoft.VisualBasic
        $null = [Microsoft.VisualBasic.Interaction]::AppActivate($p.Id)
        $script:window.SetFocus()
        Start-Sleep -Milliseconds 200
        [System.Windows.Forms.SendKeys]::SendWait($keys)
    }
    Send-ToPlayer ' '
    Start-Sleep -Milliseconds 1200
    $playing = Get-Frame
    if ($playing -le $first) { throw "Space did not start playback ($first -> $playing)" }
    Send-ToPlayer ' '
    Start-Sleep -Milliseconds 700
    $paused = Get-Frame
    Start-Sleep -Milliseconds 700
    $stillPaused = Get-Frame
    if ($paused -ne $stillPaused) { throw "Second Space did not pause ($paused -> $stillPaused)" }
    Write-Output "PASS: Space starts and stops playback (frame $first -> $playing, held at $paused)"

    Send-ToPlayer '{RIGHT}'
    Start-Sleep -Milliseconds 500
    $forward = Get-Frame
    Send-ToPlayer '{LEFT}'
    Start-Sleep -Milliseconds 500
    $back = Get-Frame
    if ($forward -ne ($paused + 1) -or $back -ne $paused) {
        throw "Arrow frame stepping failed ($paused -> $forward -> $back)"
    }
    Write-Output "PASS: Right/Left step exactly one frame ($paused -> $forward -> $back)"
} finally {
    if (!$p.HasExited) {
        $null = $p.CloseMainWindow()
        if (!$p.WaitForExit(3000)) { $p.Kill(); $p.WaitForExit() }
    }
}
