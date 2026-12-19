@echo off
setlocal
rem Use inbox Windows PowerShell modules even when invoked from PowerShell 7.
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
rem Run from the unpacked diagnostic folder. Optionally drag a P8.4 clip here.
pushd "%~dp0" || exit /b 1
if not exist VideoCompareStudio.exe (
  echo Keep this launcher beside VideoCompareStudio.exe.
  popd
  pause
  exit /b 1
)
if /i "%~1"=="matrix" goto matrix
if /i "%~1"=="manual" goto manual
if "%~1"=="" goto quick
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0profile_gpu.ps1" -Mode Quick -Hdr "%~f1" -Seconds 29
goto finish
:quick
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0profile_gpu.ps1" -Mode Quick -Seconds 29
goto finish
:matrix
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0profile_gpu.ps1" -Mode Matrix -Seconds 9
goto finish
:manual
set "VCS_PROFILE_DIR=%~dp0profile-manual"
if "%VCS_PROFILE_BUFFERS%"=="3" set "VCS_PROFILE_DIR=%~dp0profile-manual-3buffers"
set "VCS_TRACE_STAGES="
set "VCS_TRACE_PRESENT="
set "VCS_TRACE_HDR_DECISION="
start "" "%~dp0VideoCompareStudio.exe"
popd
exit /b 0
:finish
set "rc=%errorlevel%"
popd
if not "%rc%"=="0" pause
exit /b %rc%
