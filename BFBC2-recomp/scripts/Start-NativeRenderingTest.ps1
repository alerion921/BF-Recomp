[CmdletBinding()]
param(
    [string]$BuildPreset = "win-amd64-debug",

    [string]$GameDataRoot,

    [string]$GameSettingsPath,

    [string]$ExecutablePath,

    [ValidateRange(1, 3600)]
    [int]$TimeoutSeconds = 300,

    [ValidateSet("d3d12", "vulkan")]
    [string]$GpuBackend = "d3d12",

    [ValidateRange(1, 7)]
    [int]$ResolutionScale = 1,

    [ValidateRange(0, 120)]
    [int]$TraceGpuFrameAfterIntroSeconds = 0,

    [ValidateSet("SP_02", "SP_04")]
    [string]$Level = "SP_02",

    [ValidateSet("diagnostic", "overlay", "static")]
    [string]$Mode = "diagnostic",

    [ValidateRange(0, 100000)]
    [int]$PassCensusInterval = 0,

    [ValidateRange(0, 1000000)]
    [int]$ConstantDumpFrame = 0,

    [switch]$CoverageFilter,

    [switch]$AllowSubstituteMaterials,

    [string]$StickScript = "",

    [ValidateRange(0, 300)]
    [int]$StickScriptAfterIntroSeconds = 0
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$launcher = Join-Path $PSScriptRoot "Start-GameplayTest.ps1"
$arguments = @{
    BuildPreset = $BuildPreset
    TimeoutSeconds = $TimeoutSeconds
    GpuBackend = $GpuBackend
    ResolutionScale = $ResolutionScale
    Level = $Level
    NativeRenderMode = $Mode
    DisableTextureOverrides = $true
}

if (-not [string]::IsNullOrWhiteSpace($GameDataRoot)) {
    $arguments.GameDataRoot = $GameDataRoot
}
if (-not [string]::IsNullOrWhiteSpace($GameSettingsPath)) {
    $arguments.GameSettingsPath = $GameSettingsPath
}
if (-not [string]::IsNullOrWhiteSpace($ExecutablePath)) {
    $arguments.ExecutablePath = $ExecutablePath
}
if ($TraceGpuFrameAfterIntroSeconds -gt 0) {
    $arguments.TraceGpuFrameAfterIntroSeconds = $TraceGpuFrameAfterIntroSeconds
}
if ($PassCensusInterval -gt 0) {
    $arguments.NativeRenderPassCensusInterval = $PassCensusInterval
}
if ($ConstantDumpFrame -gt 0) {
    $arguments.NativeRenderConstantDumpFrame = $ConstantDumpFrame
}
if ($CoverageFilter) {
    $arguments.NativeRenderCoverageFilter = $true
}
if ($AllowSubstituteMaterials) {
    $arguments.NativeRenderAllowSubstituteMaterials = $true
}
if ($StickScript) {
    $arguments.StickScript = $StickScript
    $arguments.StickScriptAfterIntroSeconds = $StickScriptAfterIntroSeconds
}

& $launcher @arguments
