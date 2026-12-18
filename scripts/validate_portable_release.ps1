param(
    [Parameter(Mandatory)][string]$DolbyVision4k60Clip,
    [string]$Executable = 'out/VideoCompareStudio-4K-HDR/VideoCompareStudio.exe',
    [string]$BuildDirectory = 'out/hdr-gpu',
    [string]$LogDirectory = 'out/release-validation',
    [ValidateRange(10, 3600)][int]$Seconds = 30
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$build = (Resolve-Path (Join-Path $root $BuildDirectory)).Path
$exe = (Resolve-Path (Join-Path $root $Executable)).Path
$builtExe = Join-Path $build 'VideoCompareStudio.exe'
if ((Get-FileHash $exe).Hash -ne (Get-FileHash $builtExe).Hash) {
    throw 'The portable executable differs from the build being tested.'
}
$logs = New-Item -ItemType Directory -Path (Join-Path $root $LogDirectory) -Force
$clip = (Resolve-Path -LiteralPath $DolbyVision4k60Clip).Path
$params = @{
    Clip = $clip; Tiles = 4; Seconds = $Seconds; Executable = $exe
    LogDirectory = $logs.FullName; Portable = $true; Automatic = $true
    Maximized = $true; MinimumFps = 59; MaximumGapMs = 100; RequireNativeHdr = $true
}
ctest --test-dir $build -C Release --output-on-failure
if ($LASTEXITCODE) { throw 'Functional regression tests failed.' }

$environmentNames = 'PATH', 'QT_PLUGIN_PATH', 'QT_FORCE_STDERR_LOGGING', 'QT_MESSAGE_PATTERN',
    'VCS_TRACE_PRESENT', 'VCS_TRACE_STAGES', 'VCS_NATIVE_PLACEBO_D3D11', 'VCS_UNIFIED_GRID'
$originalEnvironment = @{}
foreach ($name in $environmentNames) { $originalEnvironment[$name] = [Environment]::GetEnvironmentVariable($name) }
$failures = @()
try {
    foreach ($run in 1..4) {
        if ($run % 2 -eq 0) { $params.CompareTiles = @(1, 3) }
        else { $params.Remove('CompareTiles') }
        $pair = if ($params.CompareTiles) { 'tiles 1 and 3 selected' } else { 'no selected tiles' }
        Write-Output "Four-stream Dolby Vision 4K60, run $run of 4 ($pair)"
        try {
            & (Join-Path $PSScriptRoot 'measure_tile_fps.ps1') @params
        } catch {
            $failures += "Run $($run): $($_.Exception.Message)"
        }
    }
} finally {
    foreach ($name in $environmentNames) {
        [Environment]::SetEnvironmentVariable($name, $originalEnvironment[$name])
    }
}
if ($failures) { throw ($failures -join [Environment]::NewLine) }
