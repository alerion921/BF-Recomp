@echo off
setlocal
cd /d "%~dp0"

where node >nul 2>nul
if errorlevel 1 (
    if exist "%~dp0..\Tools\node\node.exe" (
        set "PATH=%~dp0..\Tools\node;%PATH%"
    ) else (
        echo Node.js was not found. Install Node.js or restore ..\Tools\node.
        if /i not "%~1"=="nopause" pause
        exit /b 1
    )
)

set "BUILDER="
if exist "%~dp0node_modules\.bin\electron-builder.cmd" set "BUILDER=%~dp0node_modules\.bin\electron-builder.cmd"
if not defined BUILDER if exist "%~dp0..\Launcher\node_modules\.bin\electron-builder.cmd" set "BUILDER=%~dp0..\Launcher\node_modules\.bin\electron-builder.cmd"
if not defined BUILDER (
    echo electron-builder was not found.
    echo Run "npm install" in this folder, or keep ..\Launcher\node_modules.
    if /i not "%~1"=="nopause" pause
    exit /b 1
)

set "ELECTRON_PKG="
if exist "%~dp0node_modules\electron\package.json" set "ELECTRON_PKG=%~dp0node_modules\electron\package.json"
if not defined ELECTRON_PKG if exist "%~dp0..\Launcher\node_modules\electron\package.json" set "ELECTRON_PKG=%~dp0..\Launcher\node_modules\electron\package.json"
if not defined ELECTRON_PKG (
    echo Electron runtime was not found.
    echo Run "npm install" in this folder, or keep ..\Launcher\node_modules.
    if /i not "%~1"=="nopause" pause
    exit /b 1
)

for %%I in ("%ELECTRON_PKG%") do set "ELECTRON_DIR=%%~dpI"
set "ELECTRON_DIST=%ELECTRON_DIR%dist"
if not exist "%ELECTRON_DIST%\electron.exe" (
    echo Electron runtime files were not found in %ELECTRON_DIST%.
    if /i not "%~1"=="nopause" pause
    exit /b 1
)

set "VERFILE=%TEMP%\bfdedicated-electron-version.txt"
node -e "console.log(require(process.env.ELECTRON_PKG).version)" > "%VERFILE%" 2>nul
set "ELECTRON_VERSION="
if exist "%VERFILE%" set /p "ELECTRON_VERSION="<"%VERFILE%"
del "%VERFILE%" >nul 2>nul
if not defined ELECTRON_VERSION (
    echo Could not read the Electron version from %ELECTRON_PKG%.
    if /i not "%~1"=="nopause" pause
    exit /b 1
)

echo Building BF Remastered Dedicated Server...
echo Using Electron %ELECTRON_VERSION%.
call "%BUILDER%" --win portable --x64 --publish never --config.electronVersion="%ELECTRON_VERSION%" --config.electronDist="%ELECTRON_DIST%"
set "result=%ERRORLEVEL%"
if not "%result%"=="0" (
    echo.
    echo Build failed with exit code %result%.
    if /i not "%~1"=="nopause" pause
    exit /b %result%
)

echo.
echo Build finished. The portable exe is in:
echo   %~dp0dist
dir /b "%~dp0dist\*.exe" 2>nul
if /i not "%~1"=="nopause" pause
exit /b 0
