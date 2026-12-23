@echo off
setlocal
rem Usage: probe_placebo_d3d11.cmd <vcvars64.bat> <LLVM bin directory> <HLG/PQ video> [frame count; default 32]
if not exist "%~1" exit /b 2
if not exist "%~2\clang.exe" exit /b 2
if not exist "%~3" exit /b 2
call "%~f1" >nul || exit /b 1
for %%I in ("%~dp0..\..") do set "root=%%~fI"
for %%I in ("%~dp0..") do set "repo=%%~fI"
set "lp=%repo%\3rdparty\libplacebo"
if not exist "%lp%\src\include\libplacebo\d3d11.h" set "lp=%root%\libplacebo"
set "deps=%root%\third_party"
set "lpbuild=%deps%\build-libplacebo-d3d11-clang"
set "ff=%root%\ffmpeg-9.1-full_build-shared"
set "PATH=%lpbuild%\src;%deps%\install\bin;%ff%\bin;%PATH%"
set "out=%lpbuild%\probe_placebo_d3d11.exe"
"%~f2\clang.exe" -std=c11 -I"%lp%\src\include" -I"%lpbuild%\src\include" -I"%ff%\include" -I"%~dp0..\src" "%~dp0..\tests\probe_placebo_d3d11.c" "%~dp0..\src\render\placebo_d3d11_input.c" -L"%lpbuild%\src" -L"%ff%\lib" -llibplacebo -lavcodec -lavformat -lavutil -o "%out%" || exit /b 1
"%out%" "%~f3" %4
exit /b %errorlevel%
