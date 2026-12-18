[CmdletBinding(DefaultParameterSetName = "Level")]
param(
    # A RelWithDebInfo ReGPU build is the normal prewarm target.
    [string]$BuildDirectory = "out\build\regpu-relwithdebinfo",

    [string]$GameDataRoot = "game",

    [Parameter(ParameterSetName = "Level")]
    [ValidatePattern("^[A-Za-z0-9_]+$")]
    [string]$Level = "SP_02",

    [Parameter(Mandatory, ParameterSetName = "All")]
    [switch]$AllLevels,

    # Per-level timeout. A cold shader database can take several minutes.
    [ValidateRange(1, 3600)]
    [int]$TimeoutSeconds = 900,

    # Lossless cache compaction is enabled by default. Use
    # -OptimizeShaderCache:$false to retain legacy uncompressed storage.
    [bool]$OptimizeShaderCache = $true,

    [ValidateSet("Balanced", "Maximum")]
    [string]$ShaderCacheOptimization = "Balanced",

    [ValidatePattern("^REGPU_[A-Z0-9_]+=.*$")]
    [string[]]$ReGPUSwitch = @(),

    # Resolve and print the selected package levels without launching ReGPU.
    [switch]$ListOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))
$resolvedGameDataRoot = if ([System.IO.Path]::IsPathRooted($GameDataRoot)) {
    [System.IO.Path]::GetFullPath($GameDataRoot)
} else {
    [System.IO.Path]::GetFullPath((Join-Path $repoRoot $GameDataRoot))
}
$levelsRoot = Join-Path $resolvedGameDataRoot "dist\xenon\levels"
if (-not (Test-Path -LiteralPath $levelsRoot -PathType Container)) {
    throw "BFBC2 level packages were not found: $levelsRoot"
}

$levelDirectories = @(
    Get-ChildItem -LiteralPath $levelsRoot -Directory |
        Where-Object {
            Test-Path -LiteralPath (Join-Path $_.FullName "level-00.fbrb") -PathType Leaf
        }
)

if ($AllLevels) {
    $selectedLevels = @(
        $levelDirectories |
            Where-Object { $_.Name -notin @("mp_common", "sp_common") } |
            Sort-Object Name |
            ForEach-Object Name
    )
    if ($selectedLevels.Count -eq 0) {
        throw "No playable BFBC2 level packages were found under $levelsRoot"
    }
} else {
    $selected = @(
        $levelDirectories | Where-Object { $_.Name -ieq $Level }
    )
    if ($selected.Count -ne 1) {
        throw "Level '$Level' does not have a unique level-00.fbrb package under $levelsRoot"
    }
    if ($selected[0].Name -in @("mp_common", "sp_common")) {
        throw "Level '$Level' is a shared package, not a prewarmable playable level."
    }
    $selectedLevels = @($selected[0].Name)
}

if (-not $OptimizeShaderCache -and
    $PSBoundParameters.ContainsKey("ShaderCacheOptimization") -and
    $ShaderCacheOptimization -ne "Balanced") {
    throw "-ShaderCacheOptimization cannot be used when -OptimizeShaderCache is false."
}

foreach ($entry in $ReGPUSwitch) {
    $name = $entry.Split("=", 2)[0]
    if ($name -in @(
        "REGPU_LOG_DIR",
        "REGPU_NO_PRECOMPILE",
        "REGPU_NO_STATIC_SHADERS",
        "REGPU_OPTIMIZE_SHADERS",
        "REGPU_SHADER_CACHE_GROUP",
        "REGPU_SHADER_CACHE_PROFILE",
        "REGPU_SHADER_CACHE_PRUNE"
    )) {
        throw "$name cannot be used for shader prewarm."
    }
}

$cacheProfile = if (-not $OptimizeShaderCache) {
    "off"
} else {
    $ShaderCacheOptimization.ToLowerInvariant()
}
Write-Verbose "ReGPU shader cache profile: $cacheProfile"

if ($ListOnly) {
    $selectedLevels
    return
}

Write-Host "ReGPU shader prewarm"
Write-Host "  Build:      $BuildDirectory"
Write-Host "  Game data:  $resolvedGameDataRoot"
Write-Host "  Levels:     $($selectedLevels.Count)"
Write-Host "  Timeout:    $TimeoutSeconds seconds per level"
Write-Host "  Cache:      $cacheProfile"
if ($AllLevels) {
    Write-Warning (
        "All-level prewarm launches $($selectedLevels.Count) package scans. " +
        "A cold cache can take hours."
    )
}
if ($cacheProfile -eq "maximum") {
    Write-Warning (
        "Maximum cache optimization recompiles shaders with the D3D optimizer " +
        "and disables the persistent pipeline library. It can take hours and " +
        "makes later launches rebuild pipeline states."
    )
}

$launcher = Join-Path $PSScriptRoot "Start-ReGPUTest.ps1"
for ($index = 0; $index -lt $selectedLevels.Count; ++$index) {
    $selectedLevel = $selectedLevels[$index]
    $levelSwitches = @($ReGPUSwitch)
    $levelSwitches += "REGPU_SHADER_CACHE_PROFILE=$cacheProfile"
    if ($OptimizeShaderCache) {
        $levelSwitches += "REGPU_SHADER_CACHE_GROUP=$($selectedLevel.ToLowerInvariant())"
        if ($index -eq $selectedLevels.Count - 1) {
            $levelSwitches += "REGPU_SHADER_CACHE_PRUNE=1"
        }
    }
    Write-Host ""
    Write-Host "[$($index + 1)/$($selectedLevels.Count)] Prewarming $selectedLevel"
    & $launcher `
        -BuildDirectory $BuildDirectory `
        -GameDataRoot $resolvedGameDataRoot `
        -PrewarmLevel $selectedLevel `
        -TimeoutSeconds $TimeoutSeconds `
        -ReGPUSwitch $levelSwitches
}

Write-Host ""
Write-Host "ReGPU shader prewarm complete for $($selectedLevels.Count) level(s)."
