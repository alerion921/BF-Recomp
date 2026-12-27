$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path -Parent $PSScriptRoot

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

$node = Get-Node
& (Join-Path $node 'node.exe') (Join-Path $PSScriptRoot 'build-starter.js')
if ($LASTEXITCODE -ne 0) { throw 'Could not build BFBC2Remastered.exe. Close the launcher and retry.' }
