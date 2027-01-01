@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
set "publish=-Publish"
set "wait=1"
:options
if "%1"=="" goto package
if /i "%~1"=="local" (
    set "publish="
) else if /i "%~1"=="nopause" (
    set "wait="
) else (
    echo Usage: Make-Release.bat [local] [nopause]
    exit /b 2
)
shift /1
goto options
:package
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Launcher\Package.ps1" %publish%
set "result=%ERRORLEVEL%"
if defined wait pause
exit /b %result%
