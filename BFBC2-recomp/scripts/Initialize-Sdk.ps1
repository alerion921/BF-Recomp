[CmdletBinding()]
param(
    [ValidateRange(1, 64)]
    [int]$Jobs = 8
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$RepoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))
$SdkPath = Join-Path $RepoRoot "third_party\rexglue-sdk"
$ImGuiRelativePath = "thirdparty/imgui"
$ImGuiPath = Join-Path $SdkPath "thirdparty\imgui"
$SdlPath = Join-Path $SdkPath "thirdparty\sdl3"
$ImGuiFallbackCommit = "93bd4f0adb7bb9c18c397cdc3e7abbf5c4744dc1"
$ImGuiPatch = Join-Path $RepoRoot "patches\rexglue-imgui-rasterizer-gamma.patch"
$SdlMinizPatch = Join-Path $RepoRoot "patches\rexglue-sdl-miniz-apis.patch"
$SdkMigrationPatch = Join-Path $RepoRoot "patches\rexglue-migration-scan-exclusions.patch"
$SdkOverlappingModulesPatch = Join-Path $RepoRoot "patches\rexglue-overlapping-module-codegen.patch"
$SdkConditionalCtrPatch = Join-Path $RepoRoot "patches\rexglue-conditional-ctr-and-code-sections.patch"
$SdkDynamicModuleUnloadPatch = Join-Path $RepoRoot "patches\rexglue-dynamic-module-unload.patch"
$SdkGuestThreadCallbackPatch = Join-Path $RepoRoot "patches\rexglue-guest-thread-callback.patch"
$SdkGameplayDiagnosticsPatch = Join-Path $RepoRoot "patches\rexglue-gameplay-diagnostics.patch"
$SdkUserProfileTracePatch = Join-Path $RepoRoot "patches\rexglue-user-profile-trace.patch"
$SdkOwnedSyntheticInputPatch = Join-Path $RepoRoot "patches\rexglue-owned-synthetic-input.patch"
$SdkScalarFpuPatch = Join-Path $RepoRoot "patches\rexglue-precise-scalar-fpu.patch"
$SdkGraphicsPatch = Join-Path $RepoRoot "patches\rexglue-graphics-memory-and-readback.patch"
$SdkProtectRangePatch = Join-Path $RepoRoot "patches\rexglue-physical-protect-range-validation.patch"
$SdkPrimaryRingBufferPatch = Join-Path $RepoRoot "patches\rexglue-primary-ringbuffer-handoff.patch"
$SdkTextureOverridePatch = Join-Path $RepoRoot "patches\rexglue-texture-overrides.patch"
$SdkHandleTablePatch = Join-Path $RepoRoot "patches\rexglue-handle-table-and-io-diagnostics.patch"
$SdkVfsStatusCodesPatch = Join-Path $RepoRoot "patches\rexglue-vfs-status-codes.patch"
$SdkVfsLongestSymbolicLinkPatch = Join-Path $RepoRoot "patches\rexglue-vfs-longest-symbolic-link.patch"
$SdkVfsFullPathSymbolicLinkPatch = Join-Path $RepoRoot "patches\rexglue-vfs-full-path-symbolic-link.patch"
$SdkNativeRenderObserversPatch = Join-Path $RepoRoot "patches\rexglue-native-render-observers.patch"
$SdkVulkanMeasurementCountersPatch = Join-Path $RepoRoot "patches\rexglue-vulkan-measurement-counters.patch"
$SdkSyntheticStickInputPatch = Join-Path $RepoRoot "patches\rexglue-synthetic-stick-input.patch"
$SdkImmediateDrawerPatch = Join-Path $RepoRoot "patches\rexglue-immediate-drawer-texture-release.patch"
$SdkRelativeMousePatch = Join-Path $RepoRoot "patches\rexglue-relative-mouse-input.patch"
$SdkRuntimeSettingsPatch = Join-Path $RepoRoot "patches\rexglue-runtime-settings-lifecycle.patch"
$SdkXContentTracePatch = Join-Path $RepoRoot "patches\rexglue-xcontent-trace.patch"
$SdkSilentAudioPacingPatch = Join-Path $RepoRoot "patches\rexglue-silent-audio-pacing.patch"
$SdkSyntheticInputPacketNumbersPatch = Join-Path $RepoRoot "patches\rexglue-synthetic-input-packet-numbers.patch"
$SdkGraphicsSystemAbstractionPatch = Join-Path $RepoRoot "patches\rexglue-graphics-system-abstraction.patch"
$SdkMemExportCensusPatch = Join-Path $RepoRoot "patches\rexglue-memexport-census.patch"
$SdkDlcModuleVariantPatch = Join-Path $RepoRoot "patches\rexglue-dlc-module-variant.patch"
$SdkXboxLiveEmulationPatch = Join-Path $RepoRoot "patches\rexglue-xbox-live-emulation.patch"
$SdkSocketByteOrderPatch = Join-Path $RepoRoot "patches\rexglue-socket-byte-order.patch"
$SdkMnkPcControlsPatch = Join-Path $RepoRoot "patches\rexglue-mnk-pc-controls.patch"
$SdkMnkRawLookPatch = Join-Path $RepoRoot "patches\rexglue-mnk-raw-look.patch"
$SdkResolvePacingPatch = Join-Path $RepoRoot "patches\rexglue-bc2-resolve-pacing.patch"
$SdkLevelPipelinesPatch = Join-Path $RepoRoot "patches\rexglue-bc2-level-pipelines.patch"
$SdkVertexFetchPatch = Join-Path $RepoRoot "patches\rexglue-bc2-vulkan-vertex-fetch.patch"
$SdkVertexConstantsPatch = Join-Path $RepoRoot "patches\rexglue-bc2-vulkan-vertex-constants.patch"
$SdkVulkanBaselinePatch = Join-Path $RepoRoot "patches\rexglue-bc2-vulkan-baseline.patch"
$SdkVulkanUpscalersPatch = Join-Path $RepoRoot "patches\rexglue-bc2-vulkan-upscalers.patch"
$SdkFrameGenerationPatch = Join-Path $RepoRoot "patches\rexglue-bc2-frame-generation.patch"
$SdkVulkanPresentationPatch = Join-Path $RepoRoot "patches\rexglue-bc2-vulkan-presentation.patch"
$SdkDx12DlssPatch = Join-Path $RepoRoot "patches\rexglue-bc2-dx12-dlss.patch"
$SdkFrameCadencePatch = Join-Path $RepoRoot "patches\rexglue-bc2-frame-cadence.patch"
$SdkDx12StallsPatch = Join-Path $RepoRoot "patches\rexglue-bc2-dx12-stalls.patch"
$SdkDx12PrewarmPatch = Join-Path $RepoRoot "patches\rexglue-bc2-dx12-prewarm.patch"

# The portable BF-Recomp tree vendors BC2 without a third_party SDK gitlink.
# Its launcher reads the patch declarations above and owns the pinned checkout.
if ((Test-Path -LiteralPath (Join-Path $RepoRoot "..\Launcher\lib\games.js")) -and
    -not (Test-Path -LiteralPath (Join-Path $RepoRoot ".gitmodules"))) {
    foreach ($patch in (Get-Variable -Scope Script -Name "Sdk*Patch", "ImGuiPatch", "SdlMinizPatch")) {
        if (-not (Test-Path -LiteralPath $patch.Value -PathType Leaf)) {
            throw "Missing SDK patch: $($patch.Value)"
        }
    }
    Write-Host "Portable BF-Recomp patch files found. Install & Build will initialize and patch SDK\rexglue-sdk."
    return
}

function Invoke-Git {
    param([string[]]$Arguments)

    & git @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "git $($Arguments -join ' ') failed with exit code $LASTEXITCODE."
    }
}

function Test-GitPatch {
    param(
        [string]$Repository,
        [string]$PatchPath,
        [switch]$Reverse
    )

    $arguments = @(
        "-C", $Repository,
        "apply", "--ignore-space-change", "--check"
    )
    if ($Reverse) {
        $arguments += "--reverse"
    }
    $arguments += $PatchPath

    $previousErrorActionPreference = $ErrorActionPreference
    try {
        $ErrorActionPreference = "SilentlyContinue"
        & git @arguments 2>$null
        return $LASTEXITCODE -eq 0
    } finally {
        $ErrorActionPreference = $previousErrorActionPreference
    }
}

function Apply-GitPatch {
    param(
        [string]$Repository,
        [string]$PatchPath,
        [string]$Description
    )

    if (Test-GitPatch -Repository $Repository -PatchPath $PatchPath) {
        Invoke-Git @("-C", $Repository, "apply", "--ignore-space-change", $PatchPath)
        return
    }

    if (-not (Test-GitPatch -Repository $Repository -PatchPath $PatchPath -Reverse)) {
        throw "$Description patch does not apply cleanly."
    }
}

Invoke-Git @(
    "-C", $RepoRoot,
    "submodule", "update", "--init", "--",
    "third_party/rexglue-sdk"
)

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkMigrationPatch `
    -Description "ReXGlue migration scanner"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkOverlappingModulesPatch `
    -Description "ReXGlue overlapping module codegen"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkConditionalCtrPatch `
    -Description "ReXGlue conditional CTR and executable section handling"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkDynamicModuleUnloadPatch `
    -Description "ReXGlue dynamic module unload"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkGuestThreadCallbackPatch `
    -Description "ReXGlue guest-thread callback"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkGameplayDiagnosticsPatch `
    -Description "ReXGlue gameplay diagnostics"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkUserProfileTracePatch `
    -Description "ReXGlue user-profile trace"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkOwnedSyntheticInputPatch `
    -Description "ReXGlue owned synthetic input"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkScalarFpuPatch `
    -Description "ReXGlue precise scalar floating point"

# The Vulkan follow-up extends RequestVertexBuffers in the memory patch.
# On a repeated setup the original hunk no longer reverse-applies.
$hasCadence = Test-GitPatch -Repository $SdkPath -PatchPath $SdkFrameCadencePatch -Reverse
$hasPresentation = $hasCadence -or (Test-GitPatch -Repository $SdkPath -PatchPath $SdkVulkanPresentationPatch -Reverse)
if (-not $hasPresentation -and -not (Test-GitPatch -Repository $SdkPath -PatchPath $SdkVertexFetchPatch -Reverse)) {
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkGraphicsPatch `
        -Description "ReXGlue graphics memory and readback synchronization"
}

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkProtectRangePatch `
    -Description "ReXGlue physical protection range validation"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkPrimaryRingBufferPatch `
    -Description "ReXGlue primary ring-buffer module handoff"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkTextureOverridePatch `
    -Description "ReXGlue local texture overrides"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkHandleTablePatch `
    -Description "ReXGlue handle-table round-robin allocation and I/O diagnostics"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkVfsStatusCodesPatch `
    -Description "ReXGlue VFS status codes"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkVfsLongestSymbolicLinkPatch `
    -Description "ReXGlue longest symbolic-link matching"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkVfsFullPathSymbolicLinkPatch `
    -Description "ReXGlue full-path symbolic-link fallback"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkNativeRenderObserversPatch `
    -Description "ReXGlue native-render frame and draw observers"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkVulkanMeasurementCountersPatch `
    -Description "ReXGlue Vulkan measurement counters"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkSyntheticStickInputPatch `
    -Description "ReXGlue synthetic stick input"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkImmediateDrawerPatch `
    -Description "ReXGlue immediate drawer texture release"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkRelativeMousePatch `
    -Description "ReXGlue relative mouse input"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkRuntimeSettingsPatch `
    -Description "ReXGlue runtime settings lifecycle and persistence"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkXContentTracePatch `
    -Description "ReXGlue XContent and storage-device trace"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkSilentAudioPacingPatch `
    -Description "ReXGlue silent audio driver frame pacing"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkSyntheticInputPacketNumbersPatch `
    -Description "ReXGlue synthetic input packet numbers"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkGraphicsSystemAbstractionPatch `
    -Description "ReXGlue graphics-system abstraction"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkMemExportCensusPatch `
    -Description "ReXGlue memory-export census"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkDlcModuleVariantPatch `
    -Description "ReXGlue DLC module variants"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkXboxLiveEmulationPatch `
    -Description "ReXGlue Xbox Live emulation (privileges, XNet, DNS)"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkSocketByteOrderPatch `
    -Description "ReXGlue socket address byte order (sendto, recvfrom)"

# Raw look extends the stick fallback in the PC controls patch.
if (-not (Test-GitPatch -Repository $SdkPath -PatchPath $SdkMnkRawLookPatch -Reverse)) {
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkMnkPcControlsPatch `
        -Description "ReXGlue keyboard/mouse aim, wheel binds and invert"
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkMnkRawLookPatch `
        -Description "ReXGlue direct mouse look"
}

# Stage 3 extends the existing FPS overlay and Vulkan upscaler hunks.
$hasFrameGeneration = $hasPresentation -or (Test-GitPatch -Repository $SdkPath -PatchPath $SdkFrameGenerationPatch -Reverse)
if (-not $hasFrameGeneration) {
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkResolvePacingPatch `
        -Description "BFBC2 fast D3D12 resolve pacing"
}

# The upscaler patch extends both pipeline patches in place.
$hasUpscalers = $hasFrameGeneration -or (Test-GitPatch -Repository $SdkPath -PatchPath $SdkVulkanUpscalersPatch -Reverse)
if (-not $hasUpscalers) {
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkLevelPipelinesPatch `
        -Description "BFBC2 level notifications and Vulkan pipeline streaming"
}

if (-not $hasPresentation) {
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkVertexFetchPatch `
        -Description "BFBC2 Vulkan vertex address aliases and bounded vertex fetches"

    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkVertexConstantsPatch `
        -Description "BFBC2 Vulkan scalar vertex addressing and bounded palette reads"
}

if (-not $hasUpscalers) {
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkVulkanBaselinePatch `
        -Description "BFBC2 Vulkan default and synchronous shader compilation"
}

if (-not $hasFrameGeneration) {
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkVulkanUpscalersPatch `
        -Description "BFBC2 Vulkan DLSS, FSR 3, scene capture and NVIDIA frame generation"
}

if (-not $hasPresentation) {
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkFrameGenerationPatch `
        -Description "BFBC2 FSR 3 frame generation and F2 presentation counters"
}

if (-not $hasCadence) {
    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkVulkanPresentationPatch `
        -Description "BFBC2 Vulkan pacing, live graphics settings, overlays and vertex streams"

    Apply-GitPatch `
        -Repository $SdkPath `
        -PatchPath $SdkDx12DlssPatch `
        -Description "BC2 DX12 DLSS, frame generation and timing"
}

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkFrameCadencePatch `
    -Description "BC2 fresh frame timing, UI wakeups and Vulkan readback pacing"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkDx12StallsPatch `
    -Description "BC2 DX12 device warmup, pipeline creation and repeated resolve pacing"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkDx12PrewarmPatch `
    -Description "BC2 DX12 map pipeline warmup and adaptive DLSS frame generation"

$moduleLines = & git -C $SdkPath config -f .gitmodules --get-regexp "^submodule\..*\.path$"
if ($LASTEXITCODE -ne 0) {
    throw "Unable to read ReXGlue submodule paths."
}

$otherModules = @(
    $moduleLines |
        ForEach-Object { ($_ -split "\s+", 2)[1] } |
        Where-Object { $_ -ne $ImGuiRelativePath }
)

$updateArguments = @(
    "-C", $SdkPath,
    "submodule", "update", "--init", "--recursive",
    "--jobs", $Jobs.ToString(), "--"
) + $otherModules
Invoke-Git $updateArguments

Apply-GitPatch `
    -Repository $SdlPath `
    -PatchPath $SdlMinizPatch `
    -Description "ReXGlue SDL miniz API opt-in"

if (-not (Test-Path -LiteralPath (Join-Path $ImGuiPath ".git"))) {
    if (Test-Path -LiteralPath $ImGuiPath) {
        $entries = @(Get-ChildItem -LiteralPath $ImGuiPath -Force)
        if ($entries.Count -ne 0) {
            throw "Cannot initialize ImGui in non-empty directory: $ImGuiPath"
        }
    }

    Invoke-Git @(
        "clone",
        "https://github.com/ocornut/imgui.git",
        $ImGuiPath
    )
    Invoke-Git @(
        "-C", $SdkPath,
        "submodule", "absorbgitdirs", "--",
        $ImGuiRelativePath
    )
}

Invoke-Git @(
    "-C", $ImGuiPath,
    "fetch", "origin", "docking"
)
Invoke-Git @(
    "-C", $ImGuiPath,
    "checkout", "--detach",
    $ImGuiFallbackCommit
)

Apply-GitPatch `
    -Repository $ImGuiPath `
    -PatchPath $ImGuiPatch `
    -Description "ReXGlue ImGui compatibility"

Write-Host "ReXGlue SDK dependencies are initialized."
