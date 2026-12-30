@echo off
setlocal
cd /d "%~dp0"

set "ELECTRON="
if exist "%~dp0node_modules\electron\dist\electron.exe" set "ELECTRON=%~dp0node_modules\electron\dist\electron.exe"
if not defined ELECTRON if exist "%~dp0..\Launcher\node_modules\electron\dist\electron.exe" set "ELECTRON=%~dp0..\Launcher\node_modules\electron\dist\electron.exe"

if not defined ELECTRON (
    echo Electron was not found.
    echo Run "npm install" here, or keep the Launcher folder beside this one so its Electron can be used.
    pause
    exit /b 1
)

start "" "%ELECTRON%" "%~dp0."
exit /b 0
