@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Launcher\Build-Starter.ps1"
set "result=%ERRORLEVEL%"
if "%result%"=="0" if /i "%~1"=="run" start "" "%~dp0BFBC2Remastered.exe"
if /i not "%~1"=="nopause" if /i not "%~1"=="run" pause
exit /b %result%
