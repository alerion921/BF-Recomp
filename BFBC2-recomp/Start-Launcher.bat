@echo off
setlocal
cd /d "%~dp0.."
if not exist "BFBC2Remastered.exe" (
    call Build-Launcher.bat run
    if errorlevel 1 exit /b 1
    exit /b 0
)
start "" "%CD%\BFBC2Remastered.exe"
