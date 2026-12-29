@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Launcher\Package.ps1" -UpdateTest
set "result=%ERRORLEVEL%"
if /i not "%~1"=="nopause" pause
exit /b %result%
