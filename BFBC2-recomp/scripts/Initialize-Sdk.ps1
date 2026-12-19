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
$PatchDir = Join-Path $RepoRoot "patches"
$SdkSpec = Get-Content -LiteralPath (Join-Path $PatchDir "rexglue-sdk.json") -Raw | ConvertFrom-Json
$SdkPatches = @($SdkSpec.patches | ForEach-Object { Join-Path $PatchDir $_ })
$ImGuiPatch = Join-Path $PatchDir $SdkSpec.imgui.patch
$SdlMinizPatch = Join-Path $PatchDir $SdkSpec.sdlPatch
foreach ($patch in ($SdkPatches + @($ImGuiPatch, $SdlMinizPatch))) {
    if (-not (Test-Path -LiteralPath $patch -PathType Leaf)) {
        throw "Missing SDK patch: $patch"
    }
}

# The portable launcher owns SDK\rexglue-sdk and reads the same ordered manifest.
if ((Test-Path -LiteralPath (Join-Path $RepoRoot "..\Launcher\lib\games.js")) -and
    -not (Test-Path -LiteralPath (Join-Path $RepoRoot ".gitmodules"))) {
    Write-Host "ReXGlue $($SdkSpec.commit) patch files found. Install & Build will initialize and patch SDK\rexglue-sdk."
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

foreach ($patch in $SdkPatches) {
    Apply-GitPatch -Repository $SdkPath -PatchPath $patch -Description ([System.IO.Path]::GetFileName($patch))
}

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
        $SdkSpec.imgui.repo,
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
    "fetch", "origin", $SdkSpec.imgui.branch
)
Invoke-Git @(
    "-C", $ImGuiPath,
    "checkout", "--detach",
    $SdkSpec.imgui.commit
)

Apply-GitPatch `
    -Repository $ImGuiPath `
    -PatchPath $ImGuiPatch `
    -Description "ReXGlue ImGui compatibility"

Write-Host "ReXGlue SDK dependencies are initialized."
