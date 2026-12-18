[CmdletBinding()]
param(
    [string]$BuildPreset = "win-amd64-debug",

    [string]$GameDataRoot,

    [string]$GameSettingsPath,

    [string]$ExecutablePath,

    [ValidateRange(1, 3600)]
    [int]$TimeoutSeconds = 300,

    [ValidateRange(0, 60000)]
    [int]$CampaignHoldMilliseconds = 0,

    [switch]$UseExistingMatchingOverride,

    [switch]$DisableMnkMode,

    [switch]$FlushScalarDenormals,

    [switch]$TraceUserProfile,

    [switch]$TraceSaveUi,

    [switch]$TraceFriendlyOrders,

    [switch]$TraceFriendlyPositions,

    [switch]$TraceIntro,

    [switch]$TraceGuestMemory,

    [switch]$KeepIntro,

    # R0's fixed SP_02 route and renderer-neutral measurement settings.
    # Defaults to RelWithDebInfo unless -BuildPreset or -ExecutablePath is set.
    [switch]$MeasurementProfile,

    # Fixed-route, steady-state performance profile. Metrics start after swap
    # 1800 and cover 60 wall-clock seconds at 1x, 2x, or 4x resolution.
    [switch]$PerformanceProfile,

    [ValidateSet("none", "fast", "some", "full", "auto")]
    [string]$ReadbackResolve = "fast",

    [ValidateSet("auto", "d3d12", "vulkan")]
    [string]$GpuBackend = "auto",

    [ValidateSet("off", "diagnostic", "overlay", "static")]
    [string]$NativeRenderMode = "off",

    [ValidateRange(0, 100000)]
    [int]$NativeRenderPassCensusInterval = 0,

    [ValidateRange(0, 1000000)]
    [int]$NativeRenderConstantDumpFrame = 0,

    [switch]$NativeRenderCoverageFilter,

    [switch]$NativeRenderAllowSubstituteMaterials,

    [ValidateRange(1, 7)]
    [int]$ResolutionScale = 1,

    [switch]$HighDpiAware,

    [switch]$DisableTiledSharedMemory,

    [switch]$DisableBindlessResources,

    [switch]$UseFuzzyAlphaEpsilon,

    [switch]$RefreshSharedMemoryEachFrame,

    [switch]$DisableTextureOverrides,

    [string]$TextureOverrideDirectory,

    [ValidateRange(0, 120)]
    [int]$TraceGpuFrameAfterIntroSeconds = 0,

    # Timed stick steps played -StickScriptAfterIntroSeconds after the
    # automatic SP_02 or SP_04 intro skip, e.g. "ly=32767@40000;ry=-8000@500".
    [ValidatePattern("^$|^(([lr][xy]|bt)=-?[0-9]+(,([lr][xy]|bt)=-?[0-9]+)*)?@[0-9]+(;(([lr][xy]|bt)=-?[0-9]+(,([lr][xy]|bt)=-?[0-9]+)*)?@[0-9]+)*$")]
    [string]$StickScript = "",

    [ValidateRange(0, 300)]
    [int]$StickScriptAfterIntroSeconds = 0,

    # Manual survey: show the survey panel (F7 cycles the native overlay view,
    # F8 captures). -SurveyTarget "x,y,z" adds directions to that point.
    [switch]$Survey,

    [ValidatePattern("^$|^-?[0-9.]+,-?[0-9.]+,-?[0-9.]+$")]
    [string]$SurveyTarget = "",

    [string]$SurveyTargetLabel = "",

    # Start another single-player level, e.g. SP_02. Adds the Server.Level and
    # Client.Level settings and selects the matching package overlay.
    [ValidatePattern("^SP_[0-9]{2}$")]
    [string]$Level = "SP_01",

    # Preparation-only launchers can select a package overlay without
    # scheduling the single-player campaign path.
    [ValidatePattern("^levels/[A-Za-z0-9_]+$")]
    [string]$PackageOverlayLevel = "",

    [switch]$SkipCampaignStart,

    # Extra "Category.Property value" lines for the isolated game settings
    # copy, e.g. "Client.DebugMenuOnLThumb true".
    [ValidatePattern("^[A-Za-z]+\.[A-Za-z0-9]+ [^\r\n]+$")]
    [string[]]$ExtraSettings = @(),

    # Extra --cvar=value arguments appended after the generated ones.
    [ValidatePattern("^--[a-z0-9_]+(=.*)?$")]
    [string[]]$ExtraArguments = @(),

    # Launcher automation hook: stop successfully once this file matches the
    # supplied regular expression. Both values must be supplied together.
    [string]$CompletionLogPath,

    [string]$CompletionLogPattern,

    # Optional evidence that must exist in the normal run log before the
    # completion condition is accepted.
    [string]$RequiredRunLogPattern,

    [string]$CompletionDescription = "requested completion condition"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Test-LogPattern {
    param(
        [Parameter(Mandatory)]
        [string]$Path,

        [Parameter(Mandatory)]
        [regex]$Pattern
    )

    if (-not [System.IO.File]::Exists($Path)) {
        return $false
    }

    $stream = $null
    $reader = $null
    try {
        $stream = [System.IO.File]::Open(
            $Path,
            [System.IO.FileMode]::Open,
            [System.IO.FileAccess]::Read,
            [System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete
        )
        $reader = [System.IO.StreamReader]::new($stream)
        $stream = $null
        return $Pattern.IsMatch($reader.ReadToEnd())
    } catch [System.IO.IOException] {
        return $false
    } finally {
        if ($null -ne $reader) {
            $reader.Dispose()
        } elseif ($null -ne $stream) {
            $stream.Dispose()
        }
    }
}

if ($MeasurementProfile -and $PerformanceProfile) {
    throw "-MeasurementProfile and -PerformanceProfile cannot be combined."
}
$profileEnabled = $MeasurementProfile -or $PerformanceProfile
$profileSwitchName = if ($PerformanceProfile) { "PerformanceProfile" } else { "MeasurementProfile" }
$hasCompletionPath = -not [string]::IsNullOrWhiteSpace($CompletionLogPath)
$hasCompletionPattern = -not [string]::IsNullOrWhiteSpace($CompletionLogPattern)
if ($hasCompletionPath -ne $hasCompletionPattern) {
    throw "-CompletionLogPath and -CompletionLogPattern must be supplied together."
}
$completionEnabled = $hasCompletionPath
if (-not [string]::IsNullOrWhiteSpace($RequiredRunLogPattern) -and -not $completionEnabled) {
    throw "-RequiredRunLogPattern requires -CompletionLogPath and -CompletionLogPattern."
}
if ($completionEnabled -and $profileEnabled) {
    throw "Log completion cannot be combined with a measurement or performance profile."
}
$completionRegex = $null
$requiredRunRegex = $null
try {
    if ($completionEnabled) {
        $completionRegex = [regex]::new(
            $CompletionLogPattern,
            [System.Text.RegularExpressions.RegexOptions]::CultureInvariant
        )
    }
    if (-not [string]::IsNullOrWhiteSpace($RequiredRunLogPattern)) {
        $requiredRunRegex = [regex]::new(
            $RequiredRunLogPattern,
            [System.Text.RegularExpressions.RegexOptions]::CultureInvariant
        )
    }
} catch [System.ArgumentException] {
    throw "Invalid completion regular expression: $($_.Exception.Message)"
}

if (($DisableTiledSharedMemory -or $DisableBindlessResources -or $UseFuzzyAlphaEpsilon) -and
    $GpuBackend -ne "d3d12") {
    throw "D3D12-specific comparison switches require -GpuBackend d3d12."
}
if ($NativeRenderPassCensusInterval -gt 0 -and $NativeRenderMode -eq "off") {
    throw "-NativeRenderPassCensusInterval requires a -NativeRenderMode other than off."
}
if ($NativeRenderConstantDumpFrame -gt 0 -and $NativeRenderMode -eq "off") {
    throw "-NativeRenderConstantDumpFrame requires a -NativeRenderMode other than off."
}
if ($NativeRenderCoverageFilter -and $NativeRenderMode -eq "off") {
    throw "-NativeRenderCoverageFilter requires a -NativeRenderMode other than off."
}
if ($NativeRenderAllowSubstituteMaterials -and $NativeRenderMode -ne "static") {
    throw "-NativeRenderAllowSubstituteMaterials requires -NativeRenderMode static."
}
if ($DisableTextureOverrides -and -not [string]::IsNullOrWhiteSpace($TextureOverrideDirectory)) {
    throw "-DisableTextureOverrides cannot be combined with -TextureOverrideDirectory."
}
$introSkipLevels = @("SP_02", "SP_04")
if (-not $profileEnabled -and $TraceGpuFrameAfterIntroSeconds -gt 0 -and
    ($Level -notin $introSkipLevels -or $KeepIntro)) {
    throw "-TraceGpuFrameAfterIntroSeconds requires the automatic SP_02 or SP_04 intro skip."
}
if (-not $profileEnabled -and $StickScript -and
    ($Level -notin $introSkipLevels -or $KeepIntro)) {
    throw "-StickScript requires the automatic SP_02 or SP_04 intro skip."
}
if (($SurveyTarget -or $SurveyTargetLabel) -and -not $Survey) {
    throw "-SurveyTarget and -SurveyTargetLabel require -Survey."
}
if ($Survey -and $NativeRenderMode -ne "overlay") {
    throw "-Survey requires -NativeRenderMode overlay."
}
if (-not $profileEnabled -and $StickScriptAfterIntroSeconds -gt 0 -and -not $StickScript) {
    throw "-StickScriptAfterIntroSeconds requires -StickScript."
}
if ($HighDpiAware -and [Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
    throw "-HighDpiAware requires Windows."
}
if (-not [string]::IsNullOrWhiteSpace($PackageOverlayLevel) -and -not $SkipCampaignStart) {
    throw "-PackageOverlayLevel requires -SkipCampaignStart so --campaign_level cannot override it."
}
if ($SkipCampaignStart -and ($profileEnabled -or $CampaignHoldMilliseconds -gt 0)) {
    throw "-SkipCampaignStart cannot be combined with profiles or -CampaignHoldMilliseconds."
}
$measurementStickScript =
    "ly=32767@8000;@2000;rx=24000@300;@1500;rx=24000@300;@1500;" +
    "rx=24000@300;@1500;rx=24000@300;@1500;rx=24000@200;@1500;" +
    "ry=-24000@300;@1500;ry=-24000@300;@1500;ry=-24000@300;@1500;" +
    "ry=-24000@200;@1500"
if ($profileEnabled) {
    if ($GpuBackend -eq "auto") {
        throw "-$profileSwitchName requires -GpuBackend d3d12 or vulkan."
    }
    if ($PSBoundParameters.ContainsKey("Level") -and $Level -ne "SP_02") {
        throw "-$profileSwitchName uses the fixed SP_02 route."
    }
    if ($KeepIntro) {
        throw "-$profileSwitchName requires the confirmed SP_02 intro skip."
    }
    if ($NativeRenderMode -ne "off") {
        throw "-$profileSwitchName requires -NativeRenderMode off."
    }
    if ($PSBoundParameters.ContainsKey("ResolutionScale") -and $ResolutionScale -ne 1) {
        if ($MeasurementProfile) {
            throw "-MeasurementProfile requires -ResolutionScale 1."
        }
        if ($ResolutionScale -notin @(2, 4)) {
            throw "-PerformanceProfile supports -ResolutionScale 1, 2, or 4."
        }
    }
    if ($ReadbackResolve -ne "fast") {
        throw "-$profileSwitchName fixes -ReadbackResolve fast."
    }
    if ($StickScript -or $StickScriptAfterIntroSeconds -gt 0) {
        throw "-$profileSwitchName owns the fixed stick route."
    }
    if (-not [string]::IsNullOrWhiteSpace($TextureOverrideDirectory)) {
        throw "-$profileSwitchName disables texture overrides."
    }
    if ($CampaignHoldMilliseconds -gt 0 -or $HighDpiAware -or
        $DisableTiledSharedMemory -or $DisableBindlessResources -or
        $UseFuzzyAlphaEpsilon -or $RefreshSharedMemoryEachFrame -or
        $TraceGpuFrameAfterIntroSeconds -gt 0 -or $Survey -or
        $ExtraSettings.Count -gt 0) {
        throw "-$profileSwitchName cannot be combined with rendering, route, or settings variations."
    }

    $managedArguments = @(
        "auto_skip_mission_intro",
        "bfbc2_measurement_digest",
        "bfbc2_measurement_digest_checkpoints",
        "bfbc2_measurement_report_duration_seconds",
        "bfbc2_measurement_report_path",
        "bfbc2_measurement_report_start_swap",
        "bfbc2_native_render_mode",
        "campaign_level",
        "d3d12_gpu_timestamp_buckets",
        "d3d12_present_frame_limiter",
        "d3d12_present_frame_limiter_fps",
        "draw_resolution_scale_x",
        "draw_resolution_scale_y",
        "fullscreen",
        "gameplay_stick_script",
        "gameplay_stick_script_after_intro_ms",
        "gpu_backend",
        "native_render_force_resolve_readback_max_length",
        "readback_resolve",
        "resolution_scale",
        "texture_override_directory",
        "texture_overrides",
        "vblank_host_clock_pacing",
        "vblank_no_vsync_use_present_limiter",
        "vulkan_gpu_timestamp_buckets",
        "vsync"
    )
    foreach ($argument in $ExtraArguments) {
        $name = $argument.Substring(2).Split("=", 2)[0]
        if ($name.StartsWith("no-")) {
            $name = $name.Substring(3)
        }
        if ($name -in $managedArguments) {
            throw "-$profileSwitchName owns --$name; use the profile parameter instead."
        }
    }
    $managedEnvironmentVariables = @(
        $managedArguments + "bfbc2_regpu_guest_vblank_hz" |
            ForEach-Object { "REX_$($_.ToUpperInvariant())" }
    )
    $environmentOverrides = @(
        $managedEnvironmentVariables | Where-Object {
            $null -ne [Environment]::GetEnvironmentVariable($_, "Process")
        }
    )
    if ($environmentOverrides.Count -gt 0) {
        throw (
            "-$profileSwitchName cannot override ambient runtime settings. Unset: " +
            ($environmentOverrides -join ", ")
        )
    }

    $Level = "SP_02"
    if ($MeasurementProfile) {
        $ResolutionScale = 1
    }
    $DisableTextureOverrides = $true
    $DisableMnkMode = $true
    $StickScript = $measurementStickScript
    $StickScriptAfterIntroSeconds = 3
    if (-not $PSBoundParameters.ContainsKey("BuildPreset")) {
        $BuildPreset = "win-amd64-relwithdebinfo"
    }
    if (-not $PSBoundParameters.ContainsKey("TimeoutSeconds")) {
        $TimeoutSeconds = 420
    }
}
$guestMemoryEnvironment = [Environment]::GetEnvironmentVariable(
    "REX_GUEST_PHYSICAL_MEMORY_TRACE", "Process"
)
if ($TraceGuestMemory -and $null -ne $guestMemoryEnvironment -and
    @("true", "1", "yes") -cnotcontains $guestMemoryEnvironment) {
    throw "REX_GUEST_PHYSICAL_MEMORY_TRACE takes precedence over -TraceGuestMemory. Unset it or use true, 1, or yes."
}
$explicitResolutionScale =
    $profileEnabled -or $PSBoundParameters.ContainsKey("ResolutionScale")
if ($explicitResolutionScale) {
    $conflictingScaleEnvironment = @(
        foreach ($name in @("REX_RESOLUTION_SCALE", "REX_DRAW_RESOLUTION_SCALE_X", "REX_DRAW_RESOLUTION_SCALE_Y")) {
            $value = [Environment]::GetEnvironmentVariable($name, "Process")
            $parsedValue = 0
            if ($null -ne $value -and
                (-not [int]::TryParse($value, [ref]$parsedValue) -or $parsedValue -ne $ResolutionScale)) {
                $name
            }
        }
    )
    if ($conflictingScaleEnvironment.Count -gt 0) {
        throw "Runtime environment overrides take precedence over -ResolutionScale. Unset or match: $($conflictingScaleEnvironment -join ', ')."
    }
}

$RepoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))
if ([string]::IsNullOrWhiteSpace($GameDataRoot)) {
    $GameDataRoot = Join-Path $RepoRoot "game"
}
if ([string]::IsNullOrWhiteSpace($ExecutablePath)) {
    $ExecutablePath = Join-Path $RepoRoot "out\build\$BuildPreset\bfbc2_recomp.exe"
}

$resolvedGameDataRoot = [System.IO.Path]::GetFullPath($GameDataRoot)
$resolvedExecutable = [System.IO.Path]::GetFullPath($ExecutablePath)

if (-not (Test-Path -LiteralPath $resolvedGameDataRoot -PathType Container)) {
    throw "Game data directory does not exist: $resolvedGameDataRoot"
}
foreach ($requiredFile in @("Default.xex", "Game.xex")) {
    $requiredPath = Join-Path $resolvedGameDataRoot $requiredFile
    if (-not (Test-Path -LiteralPath $requiredPath -PathType Leaf)) {
        throw "Required game file does not exist: $requiredPath"
    }
}
if (-not (Test-Path -LiteralPath $resolvedExecutable -PathType Leaf)) {
    throw "BFBC2 executable does not exist: $resolvedExecutable"
}

if ($PSBoundParameters.ContainsKey("GameSettingsPath")) {
    if ([string]::IsNullOrWhiteSpace($GameSettingsPath)) {
        throw "-GameSettingsPath must name an existing settings file."
    }
    $sourceOverridePath = [System.IO.Path]::GetFullPath($GameSettingsPath)
    if (-not (Test-Path -LiteralPath $sourceOverridePath -PathType Leaf)) {
        throw "Game settings file does not exist or is not a file: $sourceOverridePath"
    }
} else {
    $sourceOverridePath = Join-Path $resolvedGameDataRoot "XenonGameSettings.cfg"
}
$encoding = [System.Text.Encoding]::GetEncoding(28591)
$sourceText = ""
$byteOrderMark = ""
if (Test-Path -LiteralPath $sourceOverridePath) {
    if (-not (Test-Path -LiteralPath $sourceOverridePath -PathType Leaf)) {
        throw "The game settings override is not a file: $sourceOverridePath"
    }
    $sourceText = $encoding.GetString([System.IO.File]::ReadAllBytes($sourceOverridePath))
    if ($sourceText.Contains([char]0)) {
        throw "The game settings override contains null bytes and cannot be safely copied: $sourceOverridePath"
    }
    $utf8Bom = $encoding.GetString([byte[]](0xEF, 0xBB, 0xBF))
    if ($sourceText.StartsWith($utf8Bom)) {
        $byteOrderMark = $utf8Bom
        $sourceText = $sourceText.Substring($utf8Bom.Length)
    }
}
if ($UseExistingMatchingOverride) {
    Write-Warning "-UseExistingMatchingOverride is no longer needed; the original settings are always preserved."
}
if ($sourceText -match '(?im)^[ \t]*(Client\.DisableMovies|Server\.DisableCutscenes)[ \t]+true\b') {
    Write-Warning "The existing game settings disable movies or cutscenes; the test will preserve that setting."
}

$settingsText = [System.Text.RegularExpressions.Regex]::Replace(
    $sourceText,
    '(?im)^[ \t]*(?:Client\.(?:LoadMenu|Level)|Server\.Level)[ \t]+[^\r\n]*(?:\r?\n|$)',
    ''
)
if ($settingsText.Length -gt 0 -and -not $settingsText.EndsWith("`n")) {
    $settingsText += "`r`n"
}
$settingsText = $byteOrderMark + $settingsText +
    "Client.LoadMenu false`r`nServer.Level Levels/$Level`r`nClient.Level Levels/$Level`r`n"
foreach ($line in $ExtraSettings) {
    $settingsText += "$line`r`n"
}
$settingsBytes = $encoding.GetBytes($settingsText)

$runId = "$(Get-Date -Format 'yyyyMMdd-HHmmss')-$([guid]::NewGuid().ToString('N').Substring(0, 8))"
$logDir = Join-Path $RepoRoot "out\runs"
$measurementReportFile = Join-Path $logDir "measurement-$runId.json"
$settingsDirectory = Join-Path $logDir "settings-$runId"
$settingsPath = Join-Path $settingsDirectory "XenonGameSettings.cfg"
$createdSettingsDirectory = $false
$createdSettingsFile = $false

try {
    New-Item -ItemType Directory -Force -Path $logDir | Out-Null
    New-Item -ItemType Directory -Path $settingsDirectory | Out-Null
    $createdSettingsDirectory = $true
    $stream = [System.IO.File]::Open(
        $settingsPath,
        [System.IO.FileMode]::CreateNew,
        [System.IO.FileAccess]::Write,
        [System.IO.FileShare]::Read
    )
    $createdSettingsFile = $true
    try {
        $stream.Write($settingsBytes, 0, $settingsBytes.Length)
    } finally {
        $stream.Dispose()
    }

    $arguments = @(
        "--game_data_root=`"$resolvedGameDataRoot`""
        "--gameplay_test_settings_root=`"$settingsDirectory`""
        "--skip_splash=true"
        "--no-fullscreen"
        "--resolution_scale=$ResolutionScale"
        "--readback_resolve=$($ReadbackResolve.ToLowerInvariant())"
        "--presenter_present_cadence_log=true"
    )
    if ($SkipCampaignStart) {
        $arguments += "--auto_start_campaign=false"
        if (-not [string]::IsNullOrWhiteSpace($PackageOverlayLevel)) {
            $arguments += "--package_overlay_level=$PackageOverlayLevel"
        }
    } else {
        $arguments += @(
            "--auto_start_campaign=true"
            "--campaign_level=$Level"
            "--auto_start_campaign_hold_ms=$CampaignHoldMilliseconds"
        )
    }
    if ($profileEnabled) {
        $arguments += "--no-vsync"
        $arguments += "--no-d3d12_present_frame_limiter"
        $arguments += "--no-vblank_no_vsync_use_present_limiter"
        $arguments += "--vblank_host_clock_pacing=true"
        $arguments += "--bfbc2_measurement_digest=true"
        if ($MeasurementProfile) {
            $arguments += "--bfbc2_measurement_digest_checkpoints=3000,6000,9000"
            $arguments += "--bfbc2_measurement_report_start_swap=0"
            $arguments += "--bfbc2_measurement_report_duration_seconds=0"
        } else {
            $arguments += "--bfbc2_measurement_digest_checkpoints=9000"
            $arguments += "--bfbc2_measurement_report_start_swap=1800"
            $arguments += "--bfbc2_measurement_report_duration_seconds=60"
        }
        $arguments += "--bfbc2_measurement_report_path=`"$measurementReportFile`""
        $arguments += "--d3d12_gpu_timestamp_buckets=true"
        $arguments += "--vulkan_gpu_timestamp_buckets=true"
        $arguments += "--native_render_force_resolve_readback_max_length=0"
    } else {
        $arguments += "--d3d12_present_frame_limiter=true"
        $arguments += "--d3d12_present_frame_limiter_fps=30"
        $arguments += "--vblank_no_vsync_use_present_limiter=true"
        $arguments += "--vblank_host_clock_pacing=true"
    }
    if ($explicitResolutionScale) {
        $arguments += "--draw_resolution_scale_x=$ResolutionScale"
        $arguments += "--draw_resolution_scale_y=$ResolutionScale"
    }
    if ($GpuBackend -ne "auto") {
        $arguments += "--gpu_backend=$($GpuBackend.ToLowerInvariant())"
    }
    if ($NativeRenderMode -ne "off") {
        $arguments += "--bfbc2_native_render_mode=$($NativeRenderMode.ToLowerInvariant())"
        $arguments += "--no-native_render_suppress_emulated_draws"
        if ($NativeRenderPassCensusInterval -gt 0) {
            $arguments += "--bfbc2_native_render_pass_census_interval=$NativeRenderPassCensusInterval"
        }
        if ($NativeRenderConstantDumpFrame -gt 0) {
            $constantDumpFile = Join-Path $logDir "constants-$runId.bin"
            $arguments += "--bfbc2_native_render_constant_dump_frame=$NativeRenderConstantDumpFrame"
            $arguments += "--bfbc2_native_render_constant_dump_path=`"$constantDumpFile`""
        }
        if ($NativeRenderCoverageFilter) {
            $arguments += "--bfbc2_native_render_coverage_filter=true"
        }
        if ($Survey) {
            $surveyDirectory = Join-Path $logDir "survey-$runId"
            $arguments += "--bfbc2_survey=true"
            $arguments += "--bfbc2_survey_output_dir=`"$surveyDirectory`""
            if ($SurveyTarget) {
                $arguments += "--bfbc2_survey_target=$SurveyTarget"
            }
            if ($SurveyTargetLabel) {
                $arguments += "--bfbc2_survey_target_label=`"$SurveyTargetLabel`""
            }
        }
        if ($NativeRenderAllowSubstituteMaterials) {
            $arguments += "--bfbc2_native_render_allow_substitute_materials=true"
        }
    } elseif ($profileEnabled) {
        $arguments += "--bfbc2_native_render_mode=off"
    }
    if ($DisableTiledSharedMemory) {
        $arguments += "--no-d3d12_tiled_shared_memory"
    }
    if ($DisableBindlessResources) {
        $arguments += "--no-d3d12_bindless"
    }
    if ($UseFuzzyAlphaEpsilon) {
        $arguments += "--use_fuzzy_alpha_epsilon=true"
    }
    if ($RefreshSharedMemoryEachFrame) {
        $arguments += "--clear_memory_page_state=true"
    }
    if ($DisableTextureOverrides) {
        $arguments += "--no-texture_overrides"
    } elseif (-not [string]::IsNullOrWhiteSpace($TextureOverrideDirectory)) {
        $textureDirectory = [System.IO.Path]::GetFullPath($TextureOverrideDirectory)
        $arguments += "--texture_overrides=true"
        $arguments += "--texture_override_directory=`"$textureDirectory`""
    }
    if ($DisableMnkMode) {
        $arguments += "--no-mnk_mode"
        $arguments += "--no-mnk_capture_mouse"
    } else {
        $arguments += "--mnk_mode=true"
        $arguments += "--mnk_capture_mouse=true"
    }
    if ($FlushScalarDenormals) {
        $arguments += "--ppc_scalar_flush_denormals=true"
        Write-Warning "Flushing scalar denormals is known to break mission-2 squad navigation."
    } else {
        $arguments += "--no-ppc_scalar_flush_denormals"
    }
    if ($TraceUserProfile) {
        $arguments += "--xam_user_profile_trace=true"
    }
    if ($TraceSaveUi) {
        $arguments += "--gameplay_save_ui_trace=true"
        $arguments += "--gameplay_memcard_trace=true"
    }
    if ($TraceFriendlyOrders) {
        $arguments += "--friendly_order_trace=true"
    } elseif ($TraceFriendlyPositions) {
        $arguments += "--no-friendly_order_trace"
    }
    if ($TraceFriendlyPositions) {
        $arguments += "--friendly_position_trace=true"
    }
    if ($TraceIntro) {
        $arguments += "--gameplay_intro_trace=true"
    }
    if ($TraceGuestMemory) {
        $arguments += "--guest_physical_memory_trace=true"
    } else {
        $arguments += "--no-guest_physical_memory_trace"
    }
    if ($TraceGpuFrameAfterIntroSeconds -gt 0) {
        $traceDirectory = Join-Path $logDir "gpu-trace-$runId"
        $arguments += "--trace_gpu_prefix=`"$traceDirectory`""
        $arguments += "--gameplay_gpu_trace_after_intro_ms=$($TraceGpuFrameAfterIntroSeconds * 1000)"
    }
    if ($StickScript) {
        $arguments += "--gameplay_stick_script=$StickScript"
        $arguments += "--gameplay_stick_script_after_intro_ms=$($StickScriptAfterIntroSeconds * 1000)"
    }
    $skipRecognizedIntro = -not $KeepIntro -and $Level -in $introSkipLevels
    if ($skipRecognizedIntro) {
        $arguments += "--auto_skip_mission_intro=true"
    } else {
        $arguments += "--no-auto_skip_mission_intro"
        if (-not $KeepIntro) {
            Write-Warning (
                "Automatic intro skipping is only verified for SP_02 and SP_04; " +
                "the $Level opening will be preserved."
            )
        }
    }

    Write-Host "Starting deterministic campaign test..."
    Write-Host "  Executable: $resolvedExecutable"
    Write-Host "  Game data:  $resolvedGameDataRoot"
    if ($PSBoundParameters.ContainsKey("GameSettingsPath")) {
        Write-Host "  Settings:   isolated copy of $sourceOverridePath; source preserved"
    } else {
        Write-Host "  Settings:   isolated copy; original preserved"
    }
    Write-Host "  Display:    windowed"
    Write-Host "  GPU:        $GpuBackend, resolve readback $ReadbackResolve"
    if ($MeasurementProfile) {
        Write-Host "  Profile:    R0 measurement (vsync off, uncapped, 1000 Hz no-vsync guest cadence)"
        Write-Host "  Digests:    guest state and presented source at swaps 3000, 6000, and 9000"
        Write-Host "  Report:     $measurementReportFile"
    } elseif ($PerformanceProfile) {
        Write-Host "  Profile:    performance comparison (vsync off, uncapped, 1000 Hz no-vsync guest cadence)"
        Write-Host "  Window:     60 seconds after swap 1800; startup and the fixed route are excluded"
        Write-Host "  Report:     $measurementReportFile"
    }
    if ($NativeRenderMode -ne "off") {
        Write-Host "  Native:     $NativeRenderMode (full emulated stream preserved)"
        if ($NativeRenderPassCensusInterval -gt 0) {
            Write-Host "  Census:     every $NativeRenderPassCensusInterval command-processor frames"
        }
        if ($NativeRenderConstantDumpFrame -gt 0) {
            Write-Host "  Constants:  command frame $NativeRenderConstantDumpFrame to $constantDumpFile"
        }
        if ($NativeRenderCoverageFilter) {
            Write-Host "  Coverage:   draw only placements the guest draws in its main pass"
        }
        if ($NativeRenderAllowSubstituteMaterials) {
            Write-Host "  Materials:  render substitute materials instead of yielding (relaxed)"
        }
    }
    Write-Host "  Draw scale: ${ResolutionScale}x requested (check the log for the effective scale)"
    if ($HighDpiAware) {
        Write-Host "  DPI:        process-only high-DPI compatibility layer requested"
    }
    if ($DisableTiledSharedMemory) {
        Write-Host "  D3D12:      tiled shared memory disabled for comparison"
    }
    if ($DisableBindlessResources) {
        Write-Host "  D3D12:      bindless resources disabled for comparison"
    }
    if ($UseFuzzyAlphaEpsilon) {
        Write-Host "  Alpha:      fuzzy test comparisons enabled for comparison"
    }
    if ($RefreshSharedMemoryEachFrame) {
        Write-Host "  GPU memory: refresh CPU-backed pages each frame for comparison"
    }
    if ($DisableTextureOverrides) {
        Write-Host "  Textures:   local overrides disabled"
    } elseif (-not [string]::IsNullOrWhiteSpace($TextureOverrideDirectory)) {
        Write-Host "  Textures:   overrides from $textureDirectory"
    }
    Write-Host "  Intro:      $(if ($skipRecognizedIntro) { 'skip recognized opening once (Xbox Back)' } else { 'preserved' })"
    Write-Host "  Timeout:    $TimeoutSeconds seconds"
    Write-Host "  Input:      $(if ($DisableMnkMode) { 'controller only' } else { 'mouse and keyboard' })"
    Write-Host "  Scalar FP:  $(if ($FlushScalarDenormals) { 'flush denormals' } else { 'preserve denormals' })"
    if ($TraceUserProfile) {
        Write-Host "  Trace:      Xam user/profile calls"
    }
    if ($TraceSaveUi) {
        Write-Host "  Trace:      frontend save UI and memory-card setup"
    }
    if ($TraceFriendlyOrders) {
        Write-Host "  Trace:      friendly squad order selection and movement"
    }
    if ($TraceFriendlyPositions) {
        Write-Host "  Trace:      friendly squad positions"
    }
    if ($TraceIntro) {
        Write-Host "  Trace:      mission cutscene playback and input"
    }
    if ($TraceGuestMemory) {
        Write-Host "  Trace:      guest physical-memory reservations"
    }
    if ($TraceGpuFrameAfterIntroSeconds -gt 0) {
        Write-Host "  GPU trace:  one frame $TraceGpuFrameAfterIntroSeconds seconds after the intro skip"
        Write-Host "  Trace dir:  $traceDirectory"
    }
    if ($StickScript) {
        Write-Host "  Sticks:     '$StickScript', $StickScriptAfterIntroSeconds seconds after the intro skip"
    }
    if ($CampaignHoldMilliseconds -gt 0) {
        Write-Host "  Campaign debug hold: $CampaignHoldMilliseconds milliseconds"
    }
    if ($ExtraArguments.Count -gt 0) {
        $arguments += $ExtraArguments
        Write-Host "  Extra:      $($ExtraArguments -join ' ')"
    }
    $logFile = Join-Path $logDir "run-$runId.log"
    $stdoutFile = Join-Path $logDir "run-$runId.stdout.txt"
    $stderrFile = Join-Path $logDir "run-$runId.stderr.txt"
    # The runtime writes abort reports beside its --log_file.
    $abortReport = Join-Path $logDir "bfbc2_abort_report.txt"
    $arguments += "--log_file=`"$logFile`""
    Write-Host "  Log:        $logFile"
    if ($completionEnabled) {
        Write-Host "  Complete:   $CompletionDescription"
    }

    $processStartTime = [DateTime]::UtcNow
    $previousCompatLayer = [Environment]::GetEnvironmentVariable("__COMPAT_LAYER", "Process")
    try {
        if ($HighDpiAware -and $previousCompatLayer -notmatch '(?i)(^|\s)HIGHDPIAWARE(\s|$)') {
            $compatLayer = if ([string]::IsNullOrWhiteSpace($previousCompatLayer)) {
                "HIGHDPIAWARE"
            } else {
                "$previousCompatLayer HIGHDPIAWARE"
            }
            [Environment]::SetEnvironmentVariable("__COMPAT_LAYER", $compatLayer, "Process")
        }
        $process = Start-Process `
            -FilePath $resolvedExecutable `
            -WorkingDirectory $RepoRoot `
            -ArgumentList $arguments `
            -RedirectStandardOutput $stdoutFile `
            -RedirectStandardError $stderrFile `
            -PassThru
    } finally {
        if ($HighDpiAware) {
            if ($null -eq $previousCompatLayer) {
                Remove-Item -LiteralPath "Env:\__COMPAT_LAYER" -ErrorAction SilentlyContinue
            } else {
                [Environment]::SetEnvironmentVariable("__COMPAT_LAYER", $previousCompatLayer, "Process")
            }
        }
    }
    Write-Host "  Process:    $($process.Id)"
    $measurementCompleted = $false
    $completionMatched = $false
    if ($completionEnabled) {
        $waitTimer = [System.Diagnostics.Stopwatch]::StartNew()
        try {
            while ($true) {
                if (Test-LogPattern -Path $CompletionLogPath -Pattern $completionRegex) {
                    $completionMatched = $true
                    break
                }
                if ($process.WaitForExit(250)) {
                    break
                }
                if ($waitTimer.Elapsed.TotalSeconds -ge $TimeoutSeconds) {
                    break
                }
            }
            if (-not $completionMatched) {
                $completionMatched =
                    Test-LogPattern -Path $CompletionLogPath -Pattern $completionRegex
            }
            if ($completionMatched) {
                $process.Refresh()
                if (-not $process.HasExited) {
                    Stop-Process -Id $process.Id
                    $process.WaitForExit()
                }
            }
        } catch {
            $process.Refresh()
            if (-not $process.HasExited) {
                Stop-Process -Id $process.Id
                $process.WaitForExit()
            }
            throw
        } finally {
            $waitTimer.Stop()
        }
        $process.Refresh()
        $timedOut = -not $completionMatched -and -not $process.HasExited
    } elseif ($profileEnabled) {
        $waitTimer = [System.Diagnostics.Stopwatch]::StartNew()
        try {
            while (-not $process.WaitForExit(1000)) {
                if (Test-Path -LiteralPath $measurementReportFile -PathType Leaf) {
                    try {
                        $measurementReport =
                            Get-Content -LiteralPath $measurementReportFile -Raw |
                                ConvertFrom-Json
                    } catch {
                        throw "Measurement report is not valid JSON: $measurementReportFile ($_)"
                    }
                    if ($measurementReport.complete -eq $true) {
                        $measurementCompleted = $true
                        $process.Refresh()
                        if (-not $process.HasExited) {
                            Stop-Process -Id $process.Id
                            $process.WaitForExit()
                        }
                        break
                    }
                }
                if ($waitTimer.Elapsed.TotalSeconds -ge $TimeoutSeconds) {
                    break
                }
            }
            if (-not $measurementCompleted -and
                (Test-Path -LiteralPath $measurementReportFile -PathType Leaf)) {
                try {
                    $measurementReport =
                        Get-Content -LiteralPath $measurementReportFile -Raw |
                            ConvertFrom-Json
                } catch {
                    throw "Measurement report is not valid JSON: $measurementReportFile ($_)"
                }
                $measurementCompleted = $measurementReport.complete -eq $true
            }
        } catch {
            $process.Refresh()
            if (-not $process.HasExited) {
                Stop-Process -Id $process.Id
                $process.WaitForExit()
            }
            throw
        } finally {
            $waitTimer.Stop()
        }
        $process.Refresh()
        $timedOut = -not $process.HasExited
    } else {
        $timedOut = -not $process.WaitForExit($TimeoutSeconds * 1000)
    }
    if ($timedOut) {
        $process.Refresh()
        if (-not $process.HasExited) {
            Stop-Process -Id $process.Id
            $process.WaitForExit()
        }
    }

    $rotated = @(Get-ChildItem -Path $logDir -Filter "run-$runId*.log*" |
        Where-Object { $_.FullName -ne $logFile })
    if ($rotated.Count -gt 0) {
        Write-Warning "Log rotated; earlier content is in: $($rotated.Name -join ', ')"
    }
    foreach ($f in @($stdoutFile, $stderrFile)) {
        if ((Test-Path -LiteralPath $f) -and (Get-Item -LiteralPath $f).Length -gt 0) {
            Write-Host "  Non-empty: $f"
        }
    }
    if ((Test-Path -LiteralPath $abortReport -PathType Leaf) -and
        (Get-Item -LiteralPath $abortReport).LastWriteTimeUtc -ge $processStartTime) {
        Write-Host "Abort report:"
        Get-Content -LiteralPath $abortReport | Write-Host
    }

    if ($timedOut) {
        if ($completionEnabled) {
            throw "$CompletionDescription timed out after $TimeoutSeconds seconds " +
                "(completion log: $CompletionLogPath; run log: $logFile)."
        }
        throw "BFBC2 gameplay test timed out after $TimeoutSeconds seconds (log: $logFile)."
    }
    if ($completionMatched) {
        if ($null -ne $requiredRunRegex -and
            -not (Test-LogPattern -Path $logFile -Pattern $requiredRunRegex)) {
            throw "$CompletionDescription matched, but its required run-log evidence is missing " +
                "(completion log: $CompletionLogPath; run log: $logFile)."
        }
        Write-Host "  Complete:   $CompletionDescription"
        return
    }
    if ($profileEnabled -and -not $measurementCompleted) {
        throw "BFBC2 exited before completing the measurement report: $measurementReportFile"
    }
    if ($measurementCompleted) {
        Write-Host "  Complete:   $measurementReportFile"
        return
    }

    $process.Refresh()
    $code = $process.ExitCode
    if ($code -ne 0) {
        $kind = switch ($code) {
            3 { "abort (std::abort/assert/terminate)" }
            1 { "guest/runtime failure exit" }
            { $_ -eq -1073741819 } { "access violation" }
            default { "unclassified" }
        }
        throw "BFBC2 exited with code $code [$kind] (log: $logFile)."
    }
    if ($completionEnabled) {
        throw "BFBC2 exited before $CompletionDescription " +
            "(completion log: $CompletionLogPath; run log: $logFile)."
    }
} finally {
    if ($createdSettingsFile -and (Test-Path -LiteralPath $settingsPath -PathType Leaf)) {
        $currentBytes = [System.IO.File]::ReadAllBytes($settingsPath)
        $unchanged = $currentBytes.Length -eq $settingsBytes.Length
        for ($i = 0; $unchanged -and $i -lt $settingsBytes.Length; $i++) {
            $unchanged = $currentBytes[$i] -eq $settingsBytes[$i]
        }

        if ($unchanged) {
            Remove-Item -LiteralPath $settingsPath -Force
        } else {
            Write-Warning (
                "The isolated test settings changed while the test was running; " +
                "leaving them in place: $settingsPath"
            )
        }
    }
    if ($createdSettingsDirectory) {
        try {
            [System.IO.Directory]::Delete($settingsDirectory)
        } catch {
            Write-Warning "Could not remove the test settings directory; leaving it in place: $settingsDirectory ($_)"
        }
    }
}
