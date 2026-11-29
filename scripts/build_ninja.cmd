@echo off
rem Local MSVC 2022 x64 build using the Ninja generator.
rem Used when the Visual Studio instance is not registered as "complete" for
rem CMake's VS generator, but the MSVC toolchain and Windows SDK are usable.
setlocal

set "VCS_ROOT=%~dp0.."
set "VCS_CMAKE=C:\Program Files\CMake\bin\cmake.exe"
set "VCS_VS=C:\Program Files\Microsoft Visual Studio\2022\Community"
set "VCS_NINJA=%VCS_VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
set "VCS_QT=F:\GitHub_Repository\video_cmp\6.8.3\msvc2022_64\lib\cmake\Qt6"
set "VCS_FFMPEG=F:\GitHub_Repository\video_cmp\ffmpeg-9.1-full_build-shared"

call "%VCS_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

set "PATH=%VCS_NINJA%;%PATH%"
if not exist "%VCS_NINJA%\ninja.exe" (
  rem The VS "CMake tools" component may be absent; use the locally downloaded ninja.
  set "VCS_NINJA=%VCS_ROOT%\build\tools"
  set "PATH=%VCS_NINJA%;%PATH%"
)

rem Use UTF-8 for compiler output, including localized /showIncludes prefixes.
chcp 65001 >nul
set "VSLANG=1033"
if /I "%~1"=="build" goto :build
set "VCS_FRESH="
if /I "%~1"=="fresh" set "VCS_FRESH=--fresh"

"%VCS_CMAKE%" %VCS_FRESH% -S "%VCS_ROOT%" -B "%VCS_ROOT%\build" -G Ninja ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_MAKE_PROGRAM="%VCS_NINJA%\ninja.exe" ^
  -DQt6_DIR="%VCS_QT%" ^
  -DFFMPEG_ROOT="%VCS_FFMPEG%" ^
  -DBUILD_TESTING=ON
exit /b %ERRORLEVEL%

:build
"%VCS_CMAKE%" --build "%VCS_ROOT%\build" --parallel
exit /b %ERRORLEVEL%
