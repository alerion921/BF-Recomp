@echo off
setlocal
rem Build-Launcher.bat: builds "BF Recomp Launcher.exe" into this folder.
rem "Build-Launcher run" starts it afterwards. Only Node.js is needed here: the launcher
rem downloads the compilers, SDKs and other tools the games need by itself, into Tools and SDK.
cd /d "%~dp0"
set "LAUNCHER_BUILD_FILE=%~f0"
set "LAUNCHER_BUILD_MODE=%~1"
powershell.exe -NoLogo -NoProfile -Command "$lines = Get-Content -LiteralPath $env:LAUNCHER_BUILD_FILE; $marker = [Array]::IndexOf($lines, ':__POWERSHELL__'); if ($marker -lt 0) { exit 1 }; & ([scriptblock]::Create(($lines[($marker + 1)..($lines.Length - 1)] -join [Environment]::NewLine)))"
set "BUILD_EXIT=%ERRORLEVEL%"
if not "%BUILD_EXIT%"=="0" goto :finish
if /i "%~1"=="run" exit /b 0
:finish
echo.
pause
exit /b %BUILD_EXIT%
:__POWERSHELL__
$ErrorActionPreference = 'Stop'
$root = (Get-Location).Path
$launcher = Join-Path $root 'Launcher'
$exeName = 'BF Recomp Launcher.exe'
$runAfter = $env:LAUNCHER_BUILD_MODE -ieq 'run'
$programFiles = if ($env:ProgramW6432) { $env:ProgramW6432 } else { $env:ProgramFiles }

function Refresh-ToolPath {
    $paths = @($env:Path, [Environment]::GetEnvironmentVariable('Path','Machine'),
        [Environment]::GetEnvironmentVariable('Path','User'), (Join-Path $programFiles 'nodejs'))
    $env:Path = [Environment]::ExpandEnvironmentVariables((($paths -join ';') -split ';' | Where-Object { $_ } | Select-Object -Unique) -join ';')
}
function Has-Tool([string]$name) { [bool](Get-Command $name -CommandType Application -ErrorAction SilentlyContinue) }
function Run-Logged([string]$command, [string]$log, [string]$activity) {
    $full = Join-Path $root $log
    $p = New-Object Diagnostics.Process
    $p.StartInfo.FileName = $env:ComSpec
    $p.StartInfo.Arguments = "/d /c $command >`"$full`" 2>&1"
    $p.StartInfo.WorkingDirectory = $launcher
    $p.StartInfo.UseShellExecute = $false
    $p.StartInfo.CreateNoWindow = $true
    [void]$p.Start()
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $next = 30
    while (-not $p.WaitForExit(1000)) {
        if ($clock.Elapsed.TotalSeconds -ge $next) { Write-Host ('       {0}... ({1:mm\:ss})' -f $activity, $clock.Elapsed); $next += 30 }
    }
    $p.Refresh(); $code = $p.ExitCode; $p.Dispose()
    if ($code -ne 0) {
        if (Test-Path -LiteralPath $full) { Get-Content -LiteralPath $full -Tail 40 | Write-Host }
        throw "$activity failed (exit code $code). Full output: $log"
    }
    Write-Host ('       Done ({0:mm\:ss})' -f $clock.Elapsed)
}

try {
    $Host.UI.RawUI.WindowTitle = 'BF Recomp - building the launcher'
    Write-Host "`n  BF Recomp launcher - build`n  ================================================`n"
    if (-not (Test-Path -LiteralPath (Join-Path $launcher 'package.json'))) { throw 'Launcher\package.json is missing.' }
    if (-not [Environment]::Is64BitOperatingSystem) { throw 'BF Recomp needs 64-bit Windows.' }
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

    Write-Host '  [1/4] Checking Node.js...'
    Refresh-ToolPath
    if (-not ((Has-Tool 'node.exe') -and (Has-Tool 'npm.cmd'))) {
        Write-Host '       Node.js is missing; installing the current LTS from nodejs.org.'
        $release = (Invoke-RestMethod -Uri 'https://nodejs.org/dist/index.json') | Where-Object { $_.lts -and $_.files -contains 'win-x64-msi' } | Select-Object -First 1
        if (-not $release -or $release.version -notmatch '^v\d+\.\d+\.\d+$') { throw 'Could not find the Node.js LTS installer.' }
        $msi = Join-Path ([IO.Path]::GetTempPath()) "node-$($release.version)-x64.msi"
        Invoke-WebRequest -UseBasicParsing -Uri "https://nodejs.org/dist/$($release.version)/node-$($release.version)-x64.msi" -OutFile $msi
        if ((Get-AuthenticodeSignature -FilePath $msi).Status -ne 'Valid') { throw 'The Node.js installer signature is not valid.' }
        Write-Host '       Installing (Windows may ask for administrator approval)...'
        $p = Start-Process -FilePath 'msiexec.exe' -ArgumentList "/i `"$msi`" /passive /norestart" -Wait -PassThru
        Remove-Item -LiteralPath $msi -Force -ErrorAction SilentlyContinue
        if ($p.ExitCode -in 1641,3010) { throw 'Node.js needs a Windows restart. Restart and run this again.' }
        if ($p.ExitCode -ne 0) { throw "Node.js installer failed (exit code $($p.ExitCode))." }
        Refresh-ToolPath
    }
    if (-not (Has-Tool 'node.exe')) { throw 'Node.js is still unavailable. Open a new window and try again.' }
    Write-Host "       Node.js $(& node.exe --version) available."
    while (Get-Process -Name 'BF Recomp Launcher' -ErrorAction SilentlyContinue) {
        [void](Read-Host '  The launcher is running. Close it, then press Enter')
    }
    New-Item -ItemType Directory -Path (Join-Path $root 'Launcher\logs') -Force | Out-Null

    Write-Host "`n  [2/4] Getting the launcher's npm packages..."
    Run-Logged 'call npm install --no-audit --no-fund --loglevel=error' 'Launcher\logs\npm.log' 'Installing npm packages'
    # Some Node versions stop Electron's own unzip half way without an error; finish it from the download cache.
    $electron = Join-Path $launcher 'node_modules\electron'
    if (-not (Test-Path -LiteralPath (Join-Path $electron 'dist\electron.exe'))) {
        $version = (Get-Content -Raw (Join-Path $electron 'package.json') | ConvertFrom-Json).version
        $zip = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'electron\Cache') -Recurse -File -Filter "electron-v$version-win32-x64.zip" -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $zip) { Run-Logged 'call node node_modules\electron\install.js' 'Launcher\logs\electron.log' 'Downloading Electron'
            $zip = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'electron\Cache') -Recurse -File -Filter "electron-v$version-win32-x64.zip" -ErrorAction SilentlyContinue | Select-Object -First 1 }
        if (-not (Test-Path -LiteralPath (Join-Path $electron 'dist\electron.exe'))) {
            if (-not $zip) { throw 'Electron could not be downloaded.' }
            Remove-Item -LiteralPath (Join-Path $electron 'dist') -Recurse -Force -ErrorAction SilentlyContinue
            New-Item -ItemType Directory -Path (Join-Path $electron 'dist') | Out-Null
            & tar.exe -xf $zip.FullName -C (Join-Path $electron 'dist')
            if ($LASTEXITCODE -ne 0) { throw 'Electron could not be unpacked.' }
            Set-Content -LiteralPath (Join-Path $electron 'path.txt') -Value 'electron.exe' -NoNewline
        }
    }

    Write-Host "`n  [3/4] Making $exeName..."
    Run-Logged 'call npm run dist' 'Launcher\logs\packaging.log' 'Packaging the launcher'

    Write-Host "`n  [4/4] Putting the launcher in this folder..."
    $artifact = Join-Path $launcher "dist\$exeName"
    if (-not (Test-Path -LiteralPath $artifact -PathType Leaf)) { throw "The build did not produce Launcher\dist\$exeName. See Launcher\logs\packaging.log." }
    Copy-Item -LiteralPath $artifact -Destination (Join-Path $root $exeName) -Force
    Write-Host "`n  Done: $root\$exeName"
    Write-Host '  Tools, SDKs and installed games are kept in Tools, SDK and Games next to it.'
    try {
        & choice.exe /c YN /n /m '  Create a desktop shortcut? [Y/N] '
        if ($LASTEXITCODE -eq 1) {
            $desktop = [Environment]::GetFolderPath('DesktopDirectory')
            $exe = Join-Path $root $exeName
            $link = Join-Path $desktop 'BF Recomp.lnk'
            $shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut($link)
            if ((Test-Path -LiteralPath $link) -and $shortcut.TargetPath -ine $exe) { throw "A different shortcut already exists at $link; it was not changed." }
            $shortcut.TargetPath = $exe
            $shortcut.WorkingDirectory = $root
            $shortcut.IconLocation = "$exe,0"
            $shortcut.Description = 'BF Recomp launcher'
            $shortcut.Save()
            Write-Host "  Desktop shortcut created: $link"
        }
    } catch {
        Write-Host "  Shortcut not created: $($_.Exception.Message)" -ForegroundColor Yellow
    }
    if ($runAfter) { Start-Process -FilePath (Join-Path $root $exeName) -WorkingDirectory $root }
    exit 0
} catch {
    Write-Host "`n  LAUNCHER BUILD FAILED: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
