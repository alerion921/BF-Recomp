@echo off
setlocal
rem Make-Release.bat: collects what others need into Ship\Release and packs it into a zip. Build the game in the
rem launcher first. What the others start is BFBC2Remastered.exe, not the bfbc2_recomp.exe of the built game: that one and its DLLs
rem (Games\...\app) are translated from the game's own programs and stay here, as do the disc, DLC, updates, saves and
rem keys. Theirs is the starter (BFBC2-recomp\src\bfbc2_starter.cpp). It has nothing of the game in it, opens on the Game
rem files page and makes the game on their PC from their own disc, with the project's source in the folder "data".
rem "Make-Release nopause" does not wait for a key at the end.
cd /d "%~dp0"
set "RELEASE_FILE=%~f0"
powershell.exe -NoLogo -NoProfile -Command "$lines = Get-Content -LiteralPath $env:RELEASE_FILE; $marker = [Array]::IndexOf($lines, ':__POWERSHELL__'); if ($marker -lt 0) { exit 1 }; & ([scriptblock]::Create(($lines[($marker + 1)..($lines.Length - 1)] -join [Environment]::NewLine)))"
set "RELEASE_EXIT=%ERRORLEVEL%"
if /i not "%~1"=="nopause" pause
exit /b %RELEASE_EXIT%
:__POWERSHELL__
$ErrorActionPreference = 'Stop'
$root = (Get-Location).Path
$ship = Join-Path $root 'Ship'
$out = Join-Path $ship 'Release'
$data = Join-Path $out 'data'
$starter = 'BFBC2-recomp/out/build/win-amd64-release/starter/BFBC2Remastered.exe'
$zip = Join-Path $ship 'BFBC2-Remastered.zip'
$utf8 = New-Object Text.UTF8Encoding($false)

# Original menu artwork embedded by bfbc2.rc.in. Only these two reviewed
# files are allowed through the picture checks, including after copying.
$portraits = @{
    'BFBC2-recomp/src/kit_1943.png' = 'B26B47B577E39A784678C809D1410F0483B71F769125AB9EF9B833ECE1B8EE15'
    'BFBC2-recomp/src/kit_bc1.png' = 'D7A8D87AA3FAC4AE661DE11EA5BD68851DA833FBBFB744099AF93B13BACED0F2'
}

# What goes along: files (from, to), then folders. Everything else stays; a new folder is added here on purpose.
$files = @(
    @('Launcher/setup.js', 'Setup/setup.js'),
    @('Launcher/toolchain.json', 'Setup/toolchain.json'),
    @('Launcher/lib/dlc.js', 'Setup/lib/dlc.js'),
    @('Launcher/lib/games.js', 'Setup/lib/games.js'),
    @('Launcher/lib/identify.js', 'Setup/lib/identify.js'),
    @('Launcher/lib/toolchain.js', 'Setup/lib/toolchain.js'),
    @('Launcher/lib/util.js', 'Setup/lib/util.js'),
    @('Launcher/lib/xiso.js', 'Setup/lib/xiso.js'),
    # The program's icon: the project's own, not the box art.
    @('Launcher/icon.ico', 'BFBC2-recomp/src/bfbc2.ico'),
    @('BFBC2-recomp/CMakeLists.txt', ''), @('BFBC2-recomp/CMakePresets.json', ''),
    @('BFBC2-recomp/recomplauncher.json', ''), @('BFBC2-recomp/bfbc2_recomp_manifest.toml', ''),
    @('BFBC2-recomp/THIRD_PARTY_NOTICES.txt', ''),
    # AMD's FSR files, which may be passed on (license.md). The build downloads NVIDIA's DLSS and FSR's frame
    # generation from their makers.
    @('BFBC2-recomp/third_party/fidelityfx/license.md', ''), @('BFBC2-recomp/third_party/fidelityfx/3rdpartynotice.md', ''),
    @('BFBC2-recomp/third_party/fidelityfx/bin/amd_fidelityfx_loader_vk.dll', ''),
    @('BFBC2-recomp/third_party/fidelityfx/bin/amd_fidelityfx_loader_vk.lib', ''),
    @('BFBC2-recomp/third_party/fidelityfx/bin/amd_fidelityfx_upscaler_vk.dll', ''))
# The tests are named in CMakeLists.txt.
$folders = @('BFBC2-recomp/cmake', 'BFBC2-recomp/config', 'BFBC2-recomp/patches', 'BFBC2-recomp/src',
    'BFBC2-recomp/tests', 'BFBC2-recomp/tools', 'BFBC2-recomp/third_party/native_x_renderer',
    'BFBC2-recomp/third_party/fidelityfx/include', 'BFBC2-recomp/third_party/phoenix')
# Kinds of files that are source. Another kind in these folders is left out and named.
$kinds = @('.c', '.cpp', '.h', '.hpp', '.inc', '.inl', '.in', '.cmake', '.toml', '.json', '.patch', '.md', '.txt',
    '.py', '.hlsl', '.hlsli', '.glsl', '.ps1')
$named = @('LICENSE', '.gitattributes', '.gitignore', '.gitmodules', '454108A8.pipelines.list')
# Downloaded by the recipe, made by a build, put in above, or notes.
$skip = '(^|/)(__pycache__|diligent-core|\.git|\.github)(/|$)|/bfbc2\.ico$|^BFBC2-recomp/third_party/native_x_renderer/docs(/|$)|^BFBC2-recomp/third_party/phoenix/routes(/|$)'

function Under([string]$folder) {
    foreach ($item in Get-ChildItem -LiteralPath (Join-Path $root $folder) -Force) {
        $path = "$folder/$($item.Name)"
        if ($path -match $skip) { continue }
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }  # a link to somewhere else
        if ($item.PSIsContainer) { Under $path } else { $path }
    }
}
function Copy-One([string]$from, [string]$to) {
    if (-not $to) { $to = $from }
    $target = Join-Path $data $to
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
    Copy-Item -LiteralPath (Join-Path $root $from) -Destination $target
}

# Node.js runs the recipe on the others' PC (MIT licence, may be passed on). From nodejs.org, signature checked, kept
# in Tools\node.
function Get-Node {
    $folder = Join-Path $root 'Tools\node'
    $exe = Join-Path $folder 'node.exe'
    if (-not ((Test-Path -LiteralPath $exe) -and (Test-Path -LiteralPath (Join-Path $folder 'LICENSE')))) {
        Write-Host '       Getting Node.js from nodejs.org (once)...'
        [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
        $release = (Invoke-RestMethod -Uri 'https://nodejs.org/dist/index.json') | Where-Object { $_.lts -and $_.files -contains 'win-x64-zip' } | Select-Object -First 1
        if (-not $release -or $release.version -notmatch '^v\d+\.\d+\.\d+$') { throw 'Could not find Node.js.' }
        $name = "node-$($release.version)-win-x64"
        $temp = Join-Path ([IO.Path]::GetTempPath()) "bfbc2-$name"
        [void][IO.Directory]::CreateDirectory($temp)
        Invoke-WebRequest -UseBasicParsing -Uri "https://nodejs.org/dist/$($release.version)/$name.zip" -OutFile (Join-Path $temp "$name.zip")
        Expand-Archive -LiteralPath (Join-Path $temp "$name.zip") -DestinationPath $temp -Force
        [void][IO.Directory]::CreateDirectory($folder)
        Copy-Item -LiteralPath (Join-Path $temp "$name\LICENSE") -Destination (Join-Path $folder 'LICENSE') -Force
        Copy-Item -LiteralPath (Join-Path $temp "$name\node.exe") -Destination $exe -Force
        Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
    }
    if ((Get-AuthenticodeSignature -LiteralPath $exe).Status -ne 'Valid') { throw 'The signature of Tools\node\node.exe is not valid. Delete Tools\node and try again.' }
    $folder
}

try {
    $ProgressPreference = 'SilentlyContinue'
    Write-Host "`n  BFBC2 Remastered - release for others`n  ================================================`n"
    if (-not (Test-Path -LiteralPath (Join-Path $root 'BFBC2-recomp/CMakeLists.txt'))) { throw 'Start this from the BF-Recomp folder.' }
    $exe = Join-Path $root $starter
    if (-not (Test-Path -LiteralPath $exe)) { throw 'Build Bad Company 2 in the launcher first: that makes the BFBC2Remastered.exe to send as well.' }
    foreach ($asset in $portraits.Keys) {
        $source = Join-Path $root $asset
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing menu portrait sheet: $asset" }
        if (((Get-Item -LiteralPath $source).Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $portraits[$asset]) {
            throw "Unexpected menu artwork: $asset. Check the file before releasing."
        }
    }
    foreach ($part in 'bfbc2_starter.cpp', 'bfbc2_form.cpp', 'bfbc2_menu_stage.cpp') {
        if ((Get-Item -LiteralPath (Join-Path $root "BFBC2-recomp/src/$part")).LastWriteTimeUtc -gt (Get-Item -LiteralPath $exe).LastWriteTimeUtc) {
            throw "$part is newer than the last build. Build Bad Company 2 in the launcher first."
        }
    }
    foreach ($made in 'Games', 'Tools', 'SDK') {
        if (Test-Path -LiteralPath (Join-Path $data $made)) { throw "Ship\Release\data\$made is there: the game was made in that folder. Move or delete Ship\Release yourself first." }
    }
    if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out -Recurse -Force }
    [void][IO.Directory]::CreateDirectory($out)

    Write-Host '  [1/4] Copying the source...'
    $left = @()
    foreach ($folder in $folders) {
        foreach ($f in @(Under $folder)) {
            $name = [IO.Path]::GetFileName($f)
            if ($portraits.ContainsKey($f) -or ($named -ccontains $name) -or ($kinds -contains [IO.Path]::GetExtension($f))) { Copy-One $f '' } else { $left += $f }
        }
    }
    foreach ($f in $files) { Copy-One $f[0] $f[1] }
    Copy-Item -LiteralPath $exe -Destination (Join-Path $out 'BFBC2Remastered.exe')
    $node = Get-Node
    Copy-Item -LiteralPath (Join-Path $node 'node.exe') -Destination (Join-Path $data 'Setup/node.exe')
    Copy-Item -LiteralPath (Join-Path $node 'LICENSE') -Destination (Join-Path $data 'Setup/node-LICENSE.txt')

    Write-Host '  [2/4] Writing the instructions...'
    # The recipe adds these parts again for the updates and the plugin that the player installs.
    $manifest = Join-Path $data 'BFBC2-recomp/bfbc2_recomp_manifest.toml'
    $text = [IO.File]::ReadAllText($manifest).Replace("`r`n", "`n")
    $text = [regex]::Replace($text, '(?s)\n?# BEGIN launcher .*?# END launcher [^\n]*\n?', "`n").TrimEnd() + "`n"
    [IO.File]::WriteAllText($manifest, $text, $utf8)
    $readme = @(
        'BFBC2 Remastered',
        '================',
        '',
        'There are no game files in here. You need your own copy of the Xbox 360 game:',
        '  - Battlefield: Bad Company 2, the European Limited Edition disc, as an image (.iso)',
        '    The USA and Korea discs do not work.',
        '  - for multiplayer: the Update 3 package and Title Update 6',
        '  - for the online servers: the plugin from PS Restored, from their own site',
        '',
        'Start BFBC2Remastered.exe (64-bit Windows 10 or 11, about 30 GB free):',
        '  1. Unpack everything first, best to a short path such as C:\BFBC2. Keep the folder "data" beside the program.',
        '  2. Choose the ISO. Use Add files for updates and DLC, then Add folders for optional map packs.',
        '     Select pack_loose or pack_dlc. Maps need Multiplayer Update 3, which can be in the same queue.',
        '  3. Review the queue and press Install game. Allow 1 to 2 hours or more for the first build.',
        '  4. Press Play or create a desktop shortcut. You can add more maps here later with Install maps.',
        '',
        'BFBC2Remastered.exe always opens on this page, which shows what is installed. The desktop shortcut goes straight',
        'into the game. For a newer version unpack it over this one and start it: only what changed is built again.',
        '',
        'Windows may warn about an unknown program the first time: More info, Run anyway.',
        'With a long path, or in OneDrive, the game is made in \BFBC2-Remastered on the same drive instead of "data".',
        '',
        'If something fails: data\Games\bfbc2\logs\build.log, or the newest file in data\Games\bfbc2\app\logs.',
        'Never send anyone console.key (under data\Games\bfbc2\userdata): it is your identity on PS Restored.',
        'Do not pass on the folder data\Games: it is your copy of the game and what was made from it.',
        '',
        "Made on $([DateTime]::Now.ToString('yyyy-MM-dd HH:mm'))"
    )
    [IO.File]::WriteAllText((Join-Path $out 'READ ME FIRST.txt'), ($readme -join "`r`n") + "`r`n", $utf8)

    # What the starter and the recipe compare: which files are new, and which version the game was made from.
    $lines = foreach ($file in Get-ChildItem -LiteralPath $data -Recurse -File -Force) {
        $short = $file.FullName.Substring($data.Length + 1).Replace('\', '/')
        if ($short -notlike 'Setup/node*') { (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant() + '  ' + $short }
    }
    $list = Join-Path $data 'Setup/files.txt'
    [IO.File]::WriteAllText($list, (($lines | Sort-Object { $_.Substring(66) }) -join "`n") + "`n", $utf8)
    [IO.File]::WriteAllText((Join-Path $data 'Setup/version.txt'), (Get-FileHash -LiteralPath $list -Algorithm SHA256).Hash.ToLowerInvariant() + "`n", $utf8)

    Write-Host '  [3/4] Checking that nothing of the game is in it...'
    foreach ($asset in $portraits.Keys) {
        if ((Get-FileHash -LiteralPath (Join-Path $data $asset) -Algorithm SHA256).Hash -ne $portraits[$asset]) {
            throw "Missing or changed menu artwork in the release: $asset"
        }
    }
    $bad = @(); $size = 0; $count = 0
    foreach ($file in Get-ChildItem -LiteralPath $out -Recurse -File -Force) {
        $count++; $size += $file.Length
        $short = $file.FullName.Substring($out.Length + 1)
        if ($short.StartsWith('data\') -and $portraits.ContainsKey($short.Substring(5).Replace('\', '/'))) { continue }
        if ($short -eq 'data\Setup\node.exe') { continue }  # signed, from nodejs.org
        if ($short -eq 'BFBC2Remastered.exe') {
            # The starter, not the game: small, and with none of the game's or the SDK's libraries.
            $text = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($file.FullName))
            if ($file.Length -gt 8MB -or $text -match 'rexruntime|bfbc2_recomp_(Game|Splash|PsRestored)') { $bad += "$short (the built game, not the starter)" }
            if ($env:USERNAME -and ($text -match ('[\\/]Users[\\/]+' + [regex]::Escape($env:USERNAME) + '\b'))) { $bad += "$short (a path of this PC)" }
            continue
        }
        if ($short -match '^data[\\/]BFBC2-recomp[\\/]third_party[\\/]fidelityfx[\\/]bin[\\/]amd_fidelityfx_(loader|upscaler)_vk\.(dll|lib)$') { continue }  # AMD's
        if ($file.Extension -match '^\.(xex|iso|exe|dll|lib|obj|pdb|fbrb|res|dbx|bik|god|stfs|xcp|key|log|raw|ppm|zip|7z|rar|jpg|png)$') { $bad += "$short (kind of file)" }
        if ($file.Name -match 'recomp_recomp\.|recomp_funcs\.|recomp_register\.|recomp_init\.') { $bad += "$short (translated game code)" }
        if ($file.Length -gt 3MB) { $bad += "$short (larger than any source file)" }
        $bytes = [IO.File]::ReadAllBytes($file.FullName)
        $head = [Text.Encoding]::GetEncoding(28591).GetString($bytes, 0, [Math]::Min(4, $bytes.Length))
        if ($head -cmatch '^(XEX[0-9]|LIVE|PIRS|CON |FbRB|MZ|RIFF|OggS|BIK|DDS |\x89PNG|\xFF\xD8\xFF)') { $bad += "$short (a game file, program or picture by its contents)" }
        if ($env:USERNAME -and ([Text.Encoding]::UTF8.GetString($bytes) -match ('[\\/]Users[\\/]+' + [regex]::Escape($env:USERNAME) + '\b'))) { $bad += "$short (a path of this PC)" }
    }
    if ($bad.Count) { throw ("These must not go along:`n    " + ($bad -join "`n    ") + "`n  Nothing was packed. Do not send Ship\Release.") }
    if ($left.Count) { Write-Host ("       Left out, of a kind this script does not know:`n         " + ($left -join "`n         ")) -ForegroundColor Yellow }
    Write-Host ('       {0} files, {1:N1} MB.' -f $count, ($size / 1MB))

    Write-Host '  [4/4] Packing the zip...'
    if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::CreateFromDirectory($out, $zip)
    Write-Host "`n  Done. Send this file:`n  $zip" -ForegroundColor Green
    exit 0
} catch {
    Write-Host "`n  $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
