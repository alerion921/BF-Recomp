[CmdletBinding()]
param(
    [ValidateSet("SP_02", "SP_04")]
    [string]$Level = "SP_04",

    # World position to steer to, "x,y,z". The panel shows the distance and
    # how far to turn and look.
    [string]$Target = "",

    [string]$TargetLabel = "",

    [string]$BuildPreset = "win-amd64-debug",

    [ValidateRange(60, 3600)]
    [int]$TimeoutSeconds = 3600,

    # Keep the drawing of every native placement, not only those the game
    # draws in its main pass this frame.
    [switch]$NoCoverageFilter,

    # Log Xam profile and XContent (save) calls, e.g. while passing a
    # checkpoint.
    [switch]$TraceSaves,

    # Game settings lines, e.g. "Client.DebugMenuOnLThumb true".
    [string[]]$ExtraSettings = @()
)

# A manual survey: you play to a spot, then press F8 to capture it. The run
# uses the native overlay, skips the opening, and a watcher saves one
# screenshot per view next to the run log. Close the game window when done.

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$watcher = Join-Path $PSScriptRoot "Watch-SurveyCaptures.ps1"
$launcher = Join-Path $PSScriptRoot "Start-GameplayTest.ps1"
$logDirectory = Join-Path (Split-Path $PSScriptRoot -Parent) "out\runs"
New-Item -ItemType Directory -Force -Path $logDirectory | Out-Null

$arguments = @{
    BuildPreset = $BuildPreset
    TimeoutSeconds = $TimeoutSeconds
    GpuBackend = "d3d12"
    Level = $Level
    NativeRenderMode = "overlay"
    NativeRenderPassCensusInterval = 300
    DisableTextureOverrides = $true
    Survey = $true
}
if (-not $NoCoverageFilter) {
    $arguments.NativeRenderCoverageFilter = $true
}
if ($TraceSaves) {
    $arguments.TraceUserProfile = $true
}
if ($ExtraSettings.Count -gt 0) {
    $arguments.ExtraSettings = $ExtraSettings
}
if ($Target) {
    $arguments.SurveyTarget = $Target
}
if ($TargetLabel) {
    $arguments.SurveyTargetLabel = $TargetLabel
}

Write-Host "Survey session for $Level"
Write-Host "  In game:  the panel at the top left shows your position"
if ($Target) {
    Write-Host "            and the distance, turn, and look to $Target"
}
Write-Host "  F7:       cycle the native layer: 50% overlay, game only, native opaque"
Write-Host "  F8:       capture this viewpoint (hold still about 8 seconds)"
Write-Host "  Finish:   close the game window"
Write-Host ""

$job = Start-Job -FilePath $watcher -ArgumentList $null, $logDirectory
try {
    & $launcher @arguments
} finally {
    $job | Wait-Job -Timeout 15 | Out-Null
    Receive-Job $job
    Remove-Job $job -Force
}
