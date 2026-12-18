[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$IsoPath,

    [string]$ExtractXisoPath = "extract-xiso",

    [string]$Destination = (Join-Path $PSScriptRoot "..\game")
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$ExpectedIsoSize = 7838695424
$ExpectedIsoSha256 = "A35879C8EB1AAEB3AB30EA9EDDB2966287DB7BD264F93E33C667093346A99FA2"
$RequiredFiles = @("Default.xex", "Game.xex", "Splash.xex")

$resolvedIso = (Resolve-Path -LiteralPath $IsoPath).Path
$iso = Get-Item -LiteralPath $resolvedIso
if ($iso.Length -ne $ExpectedIsoSize) {
    throw "Unsupported image size: $($iso.Length) bytes. Expected $ExpectedIsoSize bytes."
}

Write-Host "Hashing $resolvedIso..."
$actualHash = (Get-FileHash -LiteralPath $resolvedIso -Algorithm SHA256).Hash
if ($actualHash -ne $ExpectedIsoSha256) {
    throw "Unsupported image SHA-256: $actualHash. Expected $ExpectedIsoSha256."
}

if (Test-Path -LiteralPath $ExtractXisoPath -PathType Leaf) {
    $extractor = (Resolve-Path -LiteralPath $ExtractXisoPath).Path
} else {
    $extractorCommand = Get-Command $ExtractXisoPath -CommandType Application -ErrorAction Stop
    $extractor = $extractorCommand.Source
}

$resolvedDestination = [System.IO.Path]::GetFullPath($Destination)
if (Test-Path -LiteralPath $resolvedDestination) {
    $existingEntries = @(Get-ChildItem -LiteralPath $resolvedDestination -Force)
    if ($existingEntries.Count -ne 0) {
        throw "Extraction destination is not empty: $resolvedDestination"
    }
} else {
    New-Item -ItemType Directory -Path $resolvedDestination | Out-Null
}

Write-Host "Extracting game data to $resolvedDestination..."
& $extractor -d $resolvedDestination -s $resolvedIso
if ($LASTEXITCODE -ne 0) {
    throw "extract-xiso failed with exit code $LASTEXITCODE."
}

$missingFiles = @(
    $RequiredFiles | Where-Object {
        -not (Test-Path -LiteralPath (Join-Path $resolvedDestination $_) -PathType Leaf)
    }
)
if ($missingFiles.Count -ne 0) {
    throw "Extraction completed without required files: $($missingFiles -join ', ')."
}

Write-Host "Validated executable images:"
Get-FileHash -Algorithm SHA256 -LiteralPath (
    $RequiredFiles | ForEach-Object { Join-Path $resolvedDestination $_ }
) | Format-Table Path, Hash -AutoSize
