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
$SdkDlcVariantPatch = Join-Path $RepoRoot "patches\rexglue-v015-bc2-dlc-variant.patch"
$SdkLocalProfilePatch = Join-Path $RepoRoot "patches\rexglue-v015-bc2-local-profile.patch"
$SdkMenuTimingPatch = Join-Path $RepoRoot "patches\rexglue-v015-bc2-menu-timing.patch"
$SdkPackageLinksPatch = Join-Path $RepoRoot "patches\rexglue-v015-bc2-package-links.patch"
$SdkRingHandoffPatch = Join-Path $RepoRoot "patches\rexglue-v015-bc2-ring-handoff.patch"
$SdkPromptWidthPatch = Join-Path $RepoRoot "patches\rexglue-v015-bc2-prompt-width.patch"
$ImGuiPatch = Join-Path $RepoRoot "patches\rexglue-imgui-rasterizer-gamma.patch"
$SdlMinizPatch = Join-Path $RepoRoot "patches\rexglue-sdl-miniz-apis.patch"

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
    -PatchPath $SdkDlcVariantPatch `
    -Description "BC2 0.15 DLC executable selection"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkLocalProfilePatch `
    -Description "BC2 0.15 local multiplayer profile"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkMenuTimingPatch `
    -Description "BC2 0.15 startup and menu pacing"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkPackageLinksPatch `
    -Description "BC2 0.15 full-path package aliases"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkRingHandoffPatch `
    -Description "BC2 0.15 splash to game GPU ring handoff"

Apply-GitPatch `
    -Repository $SdkPath `
    -PatchPath $SdkPromptWidthPatch `
    -Description "BC2 0.15 readable error dialogs"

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
