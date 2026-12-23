@echo off
setlocal
rem Usage: build_libplacebo_d3d11.cmd <python.exe> <vcvars64.bat> <LLVM bin directory>
if not exist "%~3\clang.exe" (
    echo LLVM bin directory with clang.exe is required. 1>&2
    exit /b 2
)
set "python=%~f1"
call "%~f2" >nul || exit /b 1
for %%I in ("%~dp0..\..") do set "root=%%~fI"
for %%I in ("%~dp0..") do set "repo=%%~fI"
set "deps=%root%\third_party"
set "src=%repo%\3rdparty\libplacebo"
if not exist "%src%\meson.build" set "src=%root%\libplacebo"
set "out=%deps%\build-libplacebo-d3d11-clang"
set "CC=clang"
set "CXX=clang++"
if exist "%src%\.pydeps" set "PYTHONPATH=%src%\.pydeps;%PYTHONPATH%"
set "PATH=%~f3;%~dp0..\build\tools;%deps%\install\bin;%PATH%"
set "PKG_CONFIG=%deps%\build-pkgconf\pkgconf.exe"
set "PKG_CONFIG_PATH=%deps%\install\lib\pkgconfig"
if not exist "%out%\build.ninja" (
    "%python%" -m mesonbuild.mesonmain setup "%out%" "%src%" --buildtype=release -Dc_std=c11 -Dvulkan=disabled -Dopengl=disabled -Dglslang=disabled -Dshaderc=enabled -Dd3d11=enabled -Ddemos=false -Dtests=true || exit /b 1
)
"%python%" -m mesonbuild.mesonmain compile -C "%out%" || exit /b 1
"%python%" -m mesonbuild.mesonmain test -C "%out%" --print-errorlogs d3d11.c
exit /b %errorlevel%
