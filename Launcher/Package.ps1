# Shared source allowlist, launcher build, validation and versioning for both BAT files.
param([switch]$UpdateTest, [switch]$Publish)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$destination = 'G:\Recomps\BFBC2-Remastered'
$stage = $null
$ship = Join-Path $root 'Ship'
$prefix = if ($UpdateTest) { 'Test-' } else { 'Pack-' }
$out = Join-Path $ship ($prefix + [guid]::NewGuid().ToString('N'))
$data = Join-Path $out 'data'
$starter = 'out/launcher/starter/BFBC2Remastered.exe'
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
    if ($Publish -and !$tracked.Contains($from)) { throw "Refusing to publish an untracked file: $from" }
    if (-not $to) { $to = $from }
    $target = Join-Path $data $to
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
    Copy-Item -LiteralPath (Join-Path $root $from) -Destination $target
}

function Get-ReleaseHead {
    $revision = git.exe -C $root rev-parse --verify HEAD
    if ($LASTEXITCODE -ne 0 -or $revision -notmatch '^[a-f0-9]{40}$') { throw 'Cannot identify the checkout to publish.' }
    $changes = git.exe -C $root status --porcelain --untracked-files=normal
    if ($LASTEXITCODE -ne 0 -or $changes) { throw 'Publishing requires a clean checkout. For a local ZIP use Make-Release.bat local.' }
    $revision
}

# Refuse to traverse links, including the installed BFBC2-recomp\game junction.
function Assert-OrdinaryPath([string]$path) {
    if (([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Refusing to update through a link: $path"
    }
}

function Assert-TestInstall {
    foreach ($dir in 'G:\Recomps', $destination, "$destination\data", "$destination\data\Setup", "$destination\data\BFBC2-recomp") {
        if (-not [IO.Directory]::Exists($dir)) { throw "Existing test installation required. Missing $dir" }
        Assert-OrdinaryPath $dir
    }
    foreach ($name in 'BFBC2Remastered.exe', 'data\Setup\setup.js', 'data\Setup\version.txt', 'data\BFBC2-recomp\CMakeLists.txt') {
        $file = Join-Path $destination $name
        if (-not [IO.File]::Exists($file)) { throw "Incomplete test installation. Missing $file" }
        Assert-OrdinaryPath $file
    }
    foreach ($process in Get-Process -Name BFBC2Remastered,bfbc2_recomp,bfbc2_launcher,node -ErrorAction SilentlyContinue) {
        if ($process.Path -and $process.Path.StartsWith("$destination\", [StringComparison]::OrdinalIgnoreCase)) {
            throw "Close $($process.ProcessName) in the test folder before updating."
        }
    }
}

function Get-SourceManifest([string]$path) {
    $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    [regex]::Replace($text, '(?s)\n?# BEGIN launcher .*?# END launcher [^\n]*\n?', "`n").TrimEnd() + "`n"
}

function Update-TestInstall {
    Assert-TestInstall
    $marker = 'data\Setup\version.txt'
    $updated = 0
    # Enumerate only the freshly staged package. Never mirror or prune the installation.
    $entries = @(Get-ChildItem -LiteralPath $out -Recurse -File -Force | ForEach-Object {
        $_.FullName.Substring($out.Length + 1)
    } | Where-Object { $_ -ne $marker -and $_ -ne 'READ ME FIRST.txt' })
    foreach ($relative in ($entries + $marker)) {
        if ($relative -ne 'BFBC2Remastered.exe' -and $relative -notmatch '^data\\(Setup|BFBC2-recomp)\\') {
            throw "Unexpected update path: $relative"
        }
        $source = Join-Path $out $relative
        $target = $destination
        foreach ($part in $relative.Split('\')) {
            if (!$part -or $part -eq '.' -or $part -eq '..') { throw "Invalid update path: $relative" }
            $target = Join-Path $target $part
            if (Test-Path -LiteralPath $target) { Assert-OrdinaryPath $target }
        }
        $hash = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
        if ([IO.File]::Exists($target)) {
            # Leave the locally generated DLC and plugin sections alone on a source-only update.
            if ($relative -eq 'data\BFBC2-recomp\bfbc2_recomp_manifest.toml' -and
                (Get-SourceManifest $target) -ceq (Get-SourceManifest $source)) { continue }
            if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -eq $hash) { continue }
        }
        $parent = [IO.Path]::GetDirectoryName($target)
        [void][IO.Directory]::CreateDirectory($parent)
        $temp = Join-Path $parent ([IO.Path]::GetRandomFileName())
        [IO.File]::Copy($source, $temp)
        try {
            if ((Get-FileHash -LiteralPath $temp -Algorithm SHA256).Hash -ne $hash) { throw "Copy failed verification: $relative" }
            if ([IO.File]::Exists($target)) {
                [IO.File]::Replace($temp, $target, [System.Management.Automation.Language.NullString]::Value)
            } else {
                [IO.File]::Move($temp, $target)
            }
            $updated++
        } finally {
            if ([IO.File]::Exists($temp)) { [IO.File]::Delete($temp) }
        }
    }
    Write-Host "`n  Updated $updated files in $destination" -ForegroundColor Green
    Write-Host "  Open $destination\BFBC2Remastered.exe and choose Update game if offered."
}

try {
    $ProgressPreference = 'SilentlyContinue'
    if ($Publish) {
        if ($UpdateTest) { throw 'A test update cannot publish a release.' }
        if (!(Get-Command git.exe -ErrorAction SilentlyContinue)) {
            throw 'Install Git for Windows to publish, or use Make-Release.bat local.'
        }
        if (!(Get-Command gh.exe -ErrorAction SilentlyContinue)) {
            throw 'Install GitHub CLI and run gh auth login, or use Make-Release.bat local.'
        }
        $origin = git.exe -C $root remote get-url origin
        if ($LASTEXITCODE -ne 0 -or $origin -notmatch '^(https://github\.com/|git@github\.com:|ssh://git@github\.com/)alerion921/BF-Recomp(\.git)?/?$') {
            throw 'Publishing requires the official alerion921/BF-Recomp origin. For a local ZIP use Make-Release.bat local.'
        }
        $revision = Get-ReleaseHead
        $canPublish = gh.exe api --hostname github.com repos/alerion921/BF-Recomp --jq .permissions.push
        if ($LASTEXITCODE -ne 0 -or $canPublish -ne 'true') {
            throw 'GitHub CLI needs write access to alerion921/BF-Recomp. Check gh auth status or use Make-Release.bat local.'
        }
        $paths = git.exe -C $root ls-files
        if ($LASTEXITCODE -ne 0) { throw 'Could not list tracked files.' }
        $tracked = [Collections.Generic.HashSet[string]]::new([string[]]$paths, [StringComparer]::OrdinalIgnoreCase)
    }
    if ($UpdateTest) {
        Write-Host "  BFBC2 Remastered - update $destination"
        Assert-TestInstall
    } else {
        Write-Host '  BFBC2 Remastered - release for others'
    }
    if (-not (Test-Path -LiteralPath (Join-Path $root 'BFBC2-recomp/CMakeLists.txt'))) { throw 'Start this from the BF-Recomp folder.' }
    & (Join-Path $root 'Launcher/Build-Starter.ps1')
    $exe = Join-Path $root $starter
    foreach ($asset in $portraits.Keys) {
        $source = Join-Path $root $asset
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing menu portrait sheet: $asset" }
        if (((Get-Item -LiteralPath $source).Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $portraits[$asset]) {
            throw "Unexpected menu artwork: $asset. Check the file before releasing."
        }
    }
    [void][IO.Directory]::CreateDirectory($ship)
    Assert-OrdinaryPath $ship
    # Only clean up a staging directory created by this run.
    $stage = New-Item -ItemType Directory -Path $out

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
    $node = Join-Path $root 'Tools\node'
    Copy-Item -LiteralPath (Join-Path $node 'node.exe') -Destination (Join-Path $data 'Setup/node.exe')
    Copy-Item -LiteralPath (Join-Path $node 'LICENSE') -Destination (Join-Path $data 'Setup/node-LICENSE.txt')

    # All SDK patches are needed on a fresh machine, including ones that
    # can be skipped when the developer already has a patched SDK.
    $patches = Join-Path $data 'BFBC2-recomp/patches'
    $spec = Get-Content -LiteralPath (Join-Path $patches 'rexglue-sdk.json') -Raw | ConvertFrom-Json
    foreach ($name in (@($spec.patches) + @($spec.imgui.patch, $spec.sdlPatch))) {
        if ($name -notmatch '^rexglue-[\w.-]+\.patch$' -or ![IO.File]::Exists((Join-Path $patches $name))) {
            throw "Release is missing an SDK patch: $name"
        }
    }
    Write-Host '  [2/4] Writing the instructions...'

    # The recipe adds these parts again for the updates and the plugin that the player installs.
    $manifest = Join-Path $data 'BFBC2-recomp/bfbc2_recomp_manifest.toml'
    [IO.File]::WriteAllText($manifest, (Get-SourceManifest $manifest), $utf8)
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
        '  1. Extract the entire ZIP to its own folder. Keep the folder "data" beside the program.',
        '  2. Choose the ISO. Use Add files for updates and DLC, then Add folders for optional map packs.',
        '     Select pack_loose or pack_dlc. Maps need Multiplayer Update 3, which can be in the same queue.',
        '  3. Review the queue and press Install game. Allow 1 to 2 hours or more for the first build.',
        '  4. Press Play or create a desktop shortcut. You can add more maps here later with Install maps.',
        '',
        'BFBC2Remastered.exe always opens on this page, which shows what is installed. The desktop shortcut goes straight',
        'into the game. For a newer version unpack it over this one and start it: only what changed is built again.',
        '',
        'Only install a release from a source you trust. Setup needs internet access.',
        'Setup shows the working folder on the Game files page. Keep it for updates and saves.',
        'If the tools need a shorter or writable path, setup uses \BFR\<id> on the drive or your local AppData folder.',
        '',
        'Older versions may have saved your installation in BFBC2-Remastered at the root of the drive.',
        'If setup shows a different folder, keep the old one and back up your saves and console.key before continuing.',
        '',
        'In that working folder, see Games\bfbc2\logs\build.log or the newest file in Games\bfbc2\app\logs.',
        'Never send anyone console.key (under Games\bfbc2\userdata): it is your identity on PS Restored.',
        'Do not pass on the folder Games: it is your copy of the game and what was made from it.',
        '',
        "Made on $([DateTime]::Now.ToString('yyyy-MM-dd HH:mm'))"
    )
    [IO.File]::WriteAllText((Join-Path $out 'READ ME FIRST.txt'), ($readme -join "`r`n") + "`r`n", $utf8)

    # What the starter and the recipe compare: which files are new, and which version the game was made from.
    $lines = foreach ($file in Get-ChildItem -LiteralPath $data -Recurse -File -Force) {
        $short = $file.FullName.Substring($data.Length + 1).Replace('\', '/')
        (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant() + '  ' + $short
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
    if ($bad.Count) { throw ("These must not go along:`n    " + ($bad -join "`n    ") + "`n  Nothing was packed. Any existing ZIP is from a previous run.") }
    if ($left.Count) { Write-Host ("       Left out, of a kind this script does not know:`n         " + ($left -join "`n         ")) -ForegroundColor Yellow }
    Write-Host ('       {0} files, {1:N1} MB.' -f $count, ($size / 1MB))

    if ($UpdateTest) {
        Write-Host '  [4/4] Updating changed launcher and source files...'
        Update-TestInstall
    } else {
        Write-Host '  [4/4] Packing the zip...'
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $tempZip = Join-Path $ship ([IO.Path]::GetRandomFileName() + '.zip')
        try {
            [IO.Compression.ZipFile]::CreateFromDirectory($out, $tempZip)
            $archive = [IO.Compression.ZipFile]::OpenRead($tempZip)
            try {
                $expected = @{}
                foreach ($file in Get-ChildItem -LiteralPath $out -Recurse -File -Force) {
                    $expected[$file.FullName.Substring($out.Length + 1).Replace('\','/')] = $file.FullName
                }
                foreach ($entry in $archive.Entries) {
                    $name = $entry.FullName.Replace('\','/')
                    if (!$expected.ContainsKey($name)) { throw "Unexpected ZIP entry: $name" }
                    $stream = $entry.Open()
                    try { $hash = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
                    finally { $stream.Dispose() }
                    if ($hash -ne (Get-FileHash -LiteralPath $expected[$name] -Algorithm SHA256).Hash) {
                        throw "ZIP verification failed: $name"
                    }
                    $expected.Remove($name)
                }
                if ($expected.Count) { throw "Incomplete ZIP: $($expected.Keys -join ', ')" }
            } finally { $archive.Dispose() }
            if ($Publish) {
                # Stage this exact verified archive, never a leftover ZIP from an earlier run.
                $upload = Join-Path $out ('BFBC2-Remastered-' + [guid]::NewGuid().ToString('N') + '.zip')
                [IO.File]::Copy($tempZip, $upload)
            }
            if ([IO.File]::Exists($zip)) {
                Assert-OrdinaryPath $zip
                [IO.File]::Replace($tempZip, $zip, [System.Management.Automation.Language.NullString]::Value)
            } else { [IO.File]::Move($tempZip, $zip) }
        } finally {
            if ([IO.File]::Exists($tempZip)) { [IO.File]::Delete($tempZip) }
        }
        Write-Host "`n  Packaged $zip" -ForegroundColor Green
        if ($Publish) {
            if ((Get-ReleaseHead) -ne $revision) { throw 'Checkout changed while packaging. Nothing was published.' }
            & (Join-Path $node 'node.exe') (Join-Path $PSScriptRoot 'publish-release.js') $revision $upload
            if ($LASTEXITCODE -ne 0) { throw 'GitHub publication did not finish. Check the error above and the Release page.' }
        }
    }
    exit 0
} catch {
    Write-Host "`n  $($_.Exception.Message)" -ForegroundColor Red
    exit 1
} finally {
    if ($stage -and $stage.Parent.FullName -eq $ship -and $stage.Name -match '^(Test|Pack)-[0-9a-f]{32}$' -and
        $stage.FullName -eq $out -and [IO.Directory]::Exists($out)) {
        Assert-OrdinaryPath $out
        Remove-Item -LiteralPath $out -Recurse -Force
    }
}
