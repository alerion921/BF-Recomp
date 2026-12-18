[CmdletBinding()]
param(
    # A build directory configured with -DBFBC2_ENABLE_REGPU=ON.
    [string]$BuildDirectory = "out\build\regpu-debug",

    [string]$GameDataRoot = "game",

    [ValidatePattern("^SP_[0-9]{2}$")]
    [string]$Level = "SP_02",

    # Internal entry point used by Start-ReGPUPrewarm.ps1. The selected package
    # overlay is scanned without starting a campaign, then the process stops.
    [ValidatePattern("^[A-Za-z0-9_]+$")]
    [string]$PrewarmLevel = "",

    [ValidateRange(1, 3600)]
    [int]$TimeoutSeconds = 300,

    [switch]$KeepIntro,

    # Use Start-GameplayTest.ps1's fixed R0 route and measurement profile.
    # Defaults to the ReGPU RelWithDebInfo build unless -BuildDirectory is set.
    [switch]$MeasurementProfile,

    # Use Start-GameplayTest.ps1's 60-second steady-state performance profile.
    [switch]$PerformanceProfile,

    [ValidateRange(1, 7)]
    [int]$ResolutionScale = 1,

    # Run Default.xex -> Splash.xex -> Game.xex through
    # Start-NormalCampaign.ps1 -Flow new_game instead of loading Game.xex
    # directly. Start is tapped only while Splash.xex is active, and the
    # frontend is driven into a new SP_01 campaign (-Level is ignored). Saves
    # go to a throwaway profile in the run's regpu folder.
    [switch]$NormalSequence,

    # With -NormalSequence, stop once SP_01's first checkpoint is saved.
    [switch]$DriveToFirstCheckpoint,

    # Sets REGPU_DEBUG=1 (ReGPU's debug server, tools/regpuctl.py).
    [switch]$ReGPUDebug,

    # Other ReGPU environment switches, e.g. "REGPU_RING_MB=128". Every other
    # REGPU_* variable is cleared for the launch.
    [ValidatePattern("^REGPU_[A-Z0-9_]+=.*$")]
    [string[]]$ReGPUSwitch = @(),

    # Calls std::terminate after this many presented frames, to check that the
    # abort report is still written under ReGPU.
    [ValidateRange(0, 1000000)]
    [int]$ForceTerminateAfterFrames = 0,

    [ValidatePattern("^--[a-z0-9_]+(=.*)?$")]
    [string[]]$ExtraArguments = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($MeasurementProfile -and $PerformanceProfile) {
    throw "-MeasurementProfile and -PerformanceProfile cannot be combined."
}
$profileEnabled = $MeasurementProfile -or $PerformanceProfile
$prewarmEnabled = -not [string]::IsNullOrWhiteSpace($PrewarmLevel)
if ($prewarmEnabled -and
    ($profileEnabled -or $NormalSequence -or $DriveToFirstCheckpoint -or
     $KeepIntro -or $ReGPUDebug -or $ForceTerminateAfterFrames -gt 0 -or
     $ExtraArguments.Count -gt 0)) {
    throw "-PrewarmLevel cannot be combined with profiles, gameplay flows, debug mode, " +
        "forced termination, intro changes, or extra runtime arguments."
}

$RepoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))
if ($profileEnabled -and -not $PSBoundParameters.ContainsKey("BuildDirectory")) {
    $BuildDirectory = "out\build\regpu-relwithdebinfo"
}
$buildRoot = if ([System.IO.Path]::IsPathRooted($BuildDirectory)) {
    $BuildDirectory
} else {
    Join-Path $RepoRoot $BuildDirectory
}
$executable = [System.IO.Path]::GetFullPath((Join-Path $buildRoot "bfbc2_recomp.exe"))
$cache = Join-Path $buildRoot "CMakeCache.txt"
if (-not (Test-Path -LiteralPath $cache -PathType Leaf) -or
    -not (Select-String -LiteralPath $cache -Pattern '^BFBC2_ENABLE_REGPU:BOOL=ON$' -Quiet)) {
    throw "$buildRoot is not configured with -DBFBC2_ENABLE_REGPU=ON."
}

$switches = [ordered]@{}
foreach ($entry in $ReGPUSwitch) {
    $name, $value = $entry.Split("=", 2)
    if ($name -eq "REGPU_DEBUG") {
        throw "Use -ReGPUDebug to set REGPU_DEBUG."
    }
    if ($name -eq "REGPU_LOG_DIR") {
        throw "REGPU_LOG_DIR is set by this script (the run's regpu folder)."
    }
    if ($prewarmEnabled -and $name -in @(
        "REGPU_NO_PRECOMPILE",
        "REGPU_NO_STATIC_SHADERS",
        "REGPU_OPTIMIZE_SHADERS"
    )) {
        throw "$name cannot be used with -PrewarmLevel."
    }
    $switches[$name] = $value
}
if ($ReGPUDebug) {
    $switches["REGPU_DEBUG"] = "1"
}
$stamp = "$(Get-Date -Format 'yyyyMMdd-HHmmss')-$([guid]::NewGuid().ToString('N').Substring(0, 8))"
$regpuLogDirectory = Join-Path $RepoRoot "out\runs\regpu-$stamp"
$switches["REGPU_LOG_DIR"] = $regpuLogDirectory

if ($DriveToFirstCheckpoint -and -not $NormalSequence) {
    throw "-DriveToFirstCheckpoint requires -NormalSequence."
}
if ($profileEnabled -and $NormalSequence) {
    throw "Measurement and performance profiles use the fixed direct SP_02 route, not -NormalSequence."
}
$arguments = @("--bfbc2_gpu_system=regpu")
if ($prewarmEnabled) {
    $arguments += "--bfbc2_shader_scope=1"
    $prewarmOverlay = "levels/$($PrewarmLevel.ToLowerInvariant())"
}
if ($profileEnabled) {
    $arguments += "--bfbc2_regpu_guest_vblank_hz=1000"
}
if ($ForceTerminateAfterFrames -gt 0) {
    $arguments += "--bfbc2_regpu_force_terminate_after_swaps=$ForceTerminateAfterFrames"
}
$arguments += $ExtraArguments

# Ambient REGPU_* variables would change ReGPU's behavior without a record.
$ambient = @(Get-ChildItem Env: | Where-Object { $_.Name -like "REGPU_*" })
$saved = @{}
foreach ($variable in $ambient) {
    $saved[$variable.Name] = $variable.Value
}
try {
    foreach ($variable in $ambient) {
        Remove-Item -LiteralPath "Env:\$($variable.Name)"
    }
    if ($ambient.Count -gt 0) {
        Write-Host "Cleared ambient: $(($ambient | ForEach-Object Name) -join ', ')"
    }
    New-Item -ItemType Directory -Force -Path $regpuLogDirectory | Out-Null
    foreach ($name in $switches.Keys) {
        [Environment]::SetEnvironmentVariable($name, $switches[$name], "Process")
    }
    Write-Host "ReGPU test (experimental graphics system; saved player settings untouched)"
    Write-Host "  Build:      $buildRoot"
    Write-Host "  Sequence:   $(if ($prewarmEnabled) { "shader prewarm for $prewarmOverlay" } elseif ($NormalSequence) { 'Default -> Splash -> Game (new SP_01 campaign)' } else { 'Default -> Game' })"
    Write-Host "  Switches:   $(($switches.Keys | ForEach-Object { "$_=$($switches[$_])" }) -join ' ')"
    Write-Host "  ReGPU log:  $(Join-Path $regpuLogDirectory 'regpu.log')"
    if ($ForceTerminateAfterFrames -gt 0) {
        Write-Host "  Terminate:  std::terminate after $ForceTerminateAfterFrames frames"
    }

    if ($NormalSequence) {
        $normalArguments = @{
            ExecutablePath         = $executable
            Flow                   = "new_game"
            ProfileRoot            = Join-Path $regpuLogDirectory "profile"
            TimeoutSeconds         = $TimeoutSeconds
            DriveToFirstCheckpoint = $DriveToFirstCheckpoint
            ExtraArguments         = $arguments + @(
                "--bfbc2_native_render_mode=off"
                "--gpu_backend=d3d12"
            )
        }
        & (Join-Path $PSScriptRoot "Start-NormalCampaign.ps1") @normalArguments
        return
    }

    $gameplayArguments = @{
        ExecutablePath           = $executable
        GameDataRoot             = $GameDataRoot
        Level                    = $Level
        TimeoutSeconds           = $TimeoutSeconds
        GpuBackend               = "d3d12"
        NativeRenderMode         = "off"
        DisableTextureOverrides  = $true
        KeepIntro                = $KeepIntro
        MeasurementProfile       = $MeasurementProfile
        PerformanceProfile       = $PerformanceProfile
        ExtraArguments           = $arguments
    }
    if ($prewarmEnabled) {
        $escapedOverlay = [regex]::Escape($prewarmOverlay)
        $gameplayArguments["DisableMnkMode"] = $true
        $gameplayArguments["KeepIntro"] = $true
        $gameplayArguments["PackageOverlayLevel"] = $prewarmOverlay
        $gameplayArguments["SkipCampaignStart"] = $true
        $gameplayArguments["CompletionLogPath"] =
            Join-Path $regpuLogDirectory "regpu.log"
        $gameplayArguments["CompletionLogPattern"] =
            "static shaders: (?:[0-9]+ new, 0 to compile|[0-9]+ compiled in [0-9.]+ s)"
        $gameplayArguments["RequiredRunLogPattern"] =
            "ReGPU shader precache found [1-9][0-9]* unique shaders in " +
            "[1-9][0-9]* database\(s\) \([1-9][0-9]* containers, 0 malformed\) " +
            "for '$escapedOverlay'"
        $gameplayArguments["CompletionDescription"] =
            "ReGPU shader prewarm for '$prewarmOverlay'"
    }
    if ($PSBoundParameters.ContainsKey("ResolutionScale")) {
        $gameplayArguments["ResolutionScale"] = $ResolutionScale
    }
    & (Join-Path $PSScriptRoot "Start-GameplayTest.ps1") @gameplayArguments
    if ($prewarmEnabled) {
        $regpuLog = Join-Path $regpuLogDirectory "regpu.log"
        $failure = Select-String -LiteralPath $regpuLog -Pattern (
            "failed to compile|cannot write shader cache file|" +
            "cannot publish shader cache file|shader cache optimization failed|" +
            "pipeline cache optimization failed|shader cache inventory write failed|" +
            "cache pruning aborted|invalid REGPU_SHADER_CACHE"
        ) | Select-Object -First 1
        if ($null -ne $failure) {
            throw "ReGPU shader prewarm failed: $($failure.Line) (log: $regpuLog)."
        }
        $result = Select-String -LiteralPath $regpuLog -Pattern (
            "static shaders: (?:[0-9]+ new, 0 to compile|" +
            "[0-9]+ compiled in [0-9.]+ s)"
        ) | Select-Object -Last 1
        if ($null -eq $result) {
            throw "ReGPU shader prewarm completed without a terminal result (log: $regpuLog)."
        }
        if ($switches.Contains("REGPU_SHADER_CACHE_PROFILE")) {
            $profile = [regex]::Escape($switches["REGPU_SHADER_CACHE_PROFILE"])
            if (-not (Select-String -LiteralPath $regpuLog -Pattern (
                "shader cache optimization profile $profile"
            ) -Quiet)) {
                throw "ReGPU shader prewarm did not confirm cache profile " +
                    "'$($switches["REGPU_SHADER_CACHE_PROFILE"])' (log: $regpuLog)."
            }
        }
        if ($switches.Contains("REGPU_SHADER_CACHE_GROUP")) {
            $group = [regex]::Escape($switches["REGPU_SHADER_CACHE_GROUP"])
            if (-not (Select-String -LiteralPath $regpuLog -Pattern (
                "shader cache inventory $group contains [1-9][0-9]* entries"
            ) -Quiet)) {
                throw "ReGPU shader prewarm did not write the '$($switches["REGPU_SHADER_CACHE_GROUP"])' " +
                    "cache inventory (log: $regpuLog)."
            }
        }
        if ($switches.Contains("REGPU_SHADER_CACHE_PRUNE") -and
            -not (Select-String -LiteralPath $regpuLog -Pattern (
                "shader cache pruned [0-9]+ orphan file\(s\)"
            ) -Quiet)) {
            throw "ReGPU shader prewarm did not complete cache pruning (log: $regpuLog)."
        }
        Write-Host "  Result:     $($result.Line)"
    }
} finally {
    foreach ($name in $switches.Keys) {
        Remove-Item -LiteralPath "Env:\$name" -ErrorAction SilentlyContinue
    }
    foreach ($name in $saved.Keys) {
        [Environment]::SetEnvironmentVariable($name, $saved[$name], "Process")
    }
}
