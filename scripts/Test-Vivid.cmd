@echo off
setlocal
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
set "clip=%~f1"
if not defined clip (
  set "clip=%~dp0VID_20250101_095359.MP4"
  if not exist "%~dp0VID_20250101_095359.MP4" set "clip=%~dp0..\VID_20250101_095359.MP4"
)
if not exist "%clip%" (
  echo Drag VID_20250101_095359.MP4 onto this launcher.
  pause
  exit /b 1
)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0profile_gpu.ps1" -Mode Vivid -Hdr "%clip%"
if errorlevel 1 (
  pause
  exit /b 1
)
