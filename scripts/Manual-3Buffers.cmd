@echo off
setlocal
set "VCS_PROFILE_BUFFERS=3"
set "VCS_PROFILE_GPU=0"
call "%~dp0profile_gpu.cmd" manual
