@echo off
setlocal
rem Incremental build lives in scripts\build-incremental.ps1.
set "ARGS="
if /I "%~1"=="app-only" set "ARGS=-AppOnly"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build-incremental.ps1" %ARGS%
if errorlevel 1 exit /b 1
exit /b 0
