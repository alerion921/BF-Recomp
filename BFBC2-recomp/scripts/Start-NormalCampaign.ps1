[CmdletBinding()]
param(
    [string]$BuildPreset = "win-amd64-debug",

    [string]$GameDataRoot,

    [string]$GameSettingsPath,

    [string]$ExecutablePath,

    [string]$ProfileRoot,

    [string]$UserDataRoot,

    [ValidatePattern("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")]
    [string]$ProfileId = "player",

    [ValidatePattern("^[A-Za-z0-9][A-Za-z0-9 ]{0,14}$")]
    [string]$ProfileName = "Player",

    [ValidatePattern("^(?:0[xX])?[0-9A-Fa-f]{16}$")]
    [string]$ProfileXuid = "B13E07DFF9AB6772",

    [ValidateSet("manual", "new_game", "continue")]
    [string]$Flow = "new_game",

    [ValidateRange(1, 3600)]
    [int]$TimeoutSeconds = 600,

    [switch]$KeepSkippableVideos,

    [switch]$DriveToFirstCheckpoint,

    [switch]$DisableMnkMode,

    [switch]$TraceUserProfile,

    [switch]$TraceSaveUi,

    [ValidatePattern("^--[a-z0-9_]+(=.*)?$")]
    [string[]]$ExtraArguments = @()
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($DriveToFirstCheckpoint -and $Flow -ne "new_game") {
    throw "-DriveToFirstCheckpoint requires -Flow new_game."
}

function Get-NormalizedXuid {
    param([Parameter(Mandatory = $true)][string]$Value)

    $text = if ($Value.StartsWith("0x", [System.StringComparison]::OrdinalIgnoreCase)) {
        $Value.Substring(2)
    } else {
        $Value
    }
    $parsed = [UInt64]::Parse(
        $text,
        [System.Globalization.NumberStyles]::HexNumber,
        [System.Globalization.CultureInfo]::InvariantCulture
    )
    if ($parsed -eq 0) {
        throw "Profile XUID must be nonzero."
    }
    if (($parsed -band [UInt64]0x00C0000000000000) -ne 0) {
        throw "Profile XUID uses a reserved local-profile bit pattern."
    }
    return $parsed.ToString("X16", [System.Globalization.CultureInfo]::InvariantCulture)
}

function Read-ProfileDescriptor {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$ExpectedId
    )

    try {
        $profile = Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
    } catch {
        throw "Persistent profile descriptor is not valid JSON: $Path ($_)"
    }
    foreach ($property in @("schema", "id", "gamertag", "xuid")) {
        if ($null -eq $profile.PSObject.Properties[$property]) {
            throw "Persistent profile descriptor is missing '$property': $Path"
        }
    }
    if ([int]$profile.schema -ne 1) {
        throw "Persistent profile descriptor has unsupported schema '$($profile.schema)': $Path"
    }
    if ([string]$profile.id -cne $ExpectedId) {
        throw "Persistent profile descriptor id '$($profile.id)' does not match '$ExpectedId': $Path"
    }
    $name = [string]$profile.gamertag
    if ($name -notmatch '^[A-Za-z0-9][A-Za-z0-9 ]{0,14}$') {
        throw "Persistent profile gamertag must be a 1-15 character local Xbox name: $Path"
    }
    $xuid = Get-NormalizedXuid ([string]$profile.xuid)
    return [pscustomobject]@{
        Schema = 1
        Id = [string]$profile.id
        Gamertag = $name
        Xuid = $xuid
    }
}

if ([string]::IsNullOrWhiteSpace($ProfileName) -or $ProfileName.Length -gt 15) {
    throw "-ProfileName must contain 1-15 characters."
}
$normalizedRequestedXuid = Get-NormalizedXuid $ProfileXuid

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
foreach ($requiredFile in @("Default.xex", "Splash.xex", "Game.xex")) {
    $requiredPath = Join-Path $resolvedGameDataRoot $requiredFile
    if (-not (Test-Path -LiteralPath $requiredPath -PathType Leaf)) {
        throw "Required game file does not exist: $requiredPath"
    }
}
if (-not (Test-Path -LiteralPath $resolvedExecutable -PathType Leaf)) {
    throw "BFBC2 executable does not exist: $resolvedExecutable"
}

$explicitProfileRoot = $PSBoundParameters.ContainsKey("ProfileRoot")
if ($explicitProfileRoot -and [string]::IsNullOrWhiteSpace($ProfileRoot)) {
    throw "-ProfileRoot must name a directory."
}
if ($PSBoundParameters.ContainsKey("UserDataRoot") -and
    [string]::IsNullOrWhiteSpace($UserDataRoot)) {
    throw "-UserDataRoot must name a directory."
}
$documents = [Environment]::GetFolderPath([Environment+SpecialFolder]::MyDocuments)
if ([string]::IsNullOrWhiteSpace($documents)) {
    $documents = Join-Path $HOME "Documents"
}
$defaultUserDataRoot = Join-Path $documents "bfbc2_recomp"
if ([string]::IsNullOrWhiteSpace($ProfileRoot)) {
    $ProfileRoot = Join-Path (Join-Path $defaultUserDataRoot "profiles") $ProfileId
}
$resolvedProfileRoot = [System.IO.Path]::GetFullPath($ProfileRoot)
if ([string]::IsNullOrWhiteSpace($UserDataRoot)) {
    $UserDataRoot = if ($explicitProfileRoot) {
        Join-Path $resolvedProfileRoot "user-data"
    } else {
        $defaultUserDataRoot
    }
}
$resolvedUserDataRoot = [System.IO.Path]::GetFullPath($UserDataRoot)

New-Item -ItemType Directory -Force -Path $resolvedProfileRoot | Out-Null
New-Item -ItemType Directory -Force -Path $resolvedUserDataRoot | Out-Null
$profilePath = Join-Path $resolvedProfileRoot "profile.json"
if (Test-Path -LiteralPath $profilePath) {
    if (-not (Test-Path -LiteralPath $profilePath -PathType Leaf)) {
        throw "Persistent profile descriptor path is not a file: $profilePath"
    }
    $profile = Read-ProfileDescriptor -Path $profilePath -ExpectedId $ProfileId
    if ($PSBoundParameters.ContainsKey("ProfileName") -and
        $profile.Gamertag -cne $ProfileName) {
        throw "Existing profile gamertag '$($profile.Gamertag)' does not match -ProfileName '$ProfileName'."
    }
    if ($PSBoundParameters.ContainsKey("ProfileXuid") -and
        $profile.Xuid -cne $normalizedRequestedXuid) {
        throw "Existing profile XUID '$($profile.Xuid)' does not match -ProfileXuid '$normalizedRequestedXuid'."
    }
} else {
    $descriptor = [ordered]@{
        schema = 1
        id = $ProfileId
        gamertag = $ProfileName
        xuid = $normalizedRequestedXuid
    }
    $profileJson = ($descriptor | ConvertTo-Json) + [Environment]::NewLine
    $temporaryProfilePath = "$profilePath.$([guid]::NewGuid().ToString('N')).tmp"
    try {
        [System.IO.File]::WriteAllText(
            $temporaryProfilePath,
            $profileJson,
            [System.Text.UTF8Encoding]::new($false)
        )
        try {
            [System.IO.File]::Move($temporaryProfilePath, $profilePath)
        } catch [System.IO.IOException] {
            if (-not (Test-Path -LiteralPath $profilePath -PathType Leaf)) {
                throw
            }
        }
    } finally {
        if (Test-Path -LiteralPath $temporaryProfilePath -PathType Leaf) {
            Remove-Item -LiteralPath $temporaryProfilePath -Force
        }
    }
    $profile = Read-ProfileDescriptor -Path $profilePath -ExpectedId $ProfileId
}

if ($PSBoundParameters.ContainsKey("GameSettingsPath")) {
    if ([string]::IsNullOrWhiteSpace($GameSettingsPath)) {
        throw "-GameSettingsPath must name an existing settings file."
    }
    $sourceSettingsPath = [System.IO.Path]::GetFullPath($GameSettingsPath)
    if (-not (Test-Path -LiteralPath $sourceSettingsPath -PathType Leaf)) {
        throw "Game settings file does not exist or is not a file: $sourceSettingsPath"
    }
} else {
    $sourceSettingsPath = Join-Path $resolvedGameDataRoot "XenonGameSettings.cfg"
}

$encoding = [System.Text.Encoding]::GetEncoding(28591)
$sourceText = ""
$byteOrderMark = ""
if (Test-Path -LiteralPath $sourceSettingsPath) {
    if (-not (Test-Path -LiteralPath $sourceSettingsPath -PathType Leaf)) {
        throw "The game settings override is not a file: $sourceSettingsPath"
    }
    $sourceText = $encoding.GetString([System.IO.File]::ReadAllBytes($sourceSettingsPath))
    if ($sourceText.Contains([char]0)) {
        throw "The game settings override contains null bytes and cannot be safely copied: $sourceSettingsPath"
    }
    $utf8Bom = $encoding.GetString([byte[]](0xEF, 0xBB, 0xBF))
    if ($sourceText.StartsWith($utf8Bom)) {
        $byteOrderMark = $utf8Bom
        $sourceText = $sourceText.Substring($utf8Bom.Length)
    }
}
if ($sourceText -match '(?im)^[ \t]*(Client\.DisableMovies|Server\.DisableCutscenes)[ \t]+true\b') {
    Write-Warning "The existing game settings disable movies or cutscenes; the normal launch preserves that setting."
}
$settingsText = [System.Text.RegularExpressions.Regex]::Replace(
    $sourceText,
    '(?im)^[ \t]*(?:Client\.(?:LoadMenu|Level)|Server\.Level)[ \t]+[^\r\n]*(?:\r?\n|$)',
    ''
)
if ($settingsText.Length -gt 0 -and -not $settingsText.EndsWith("`n")) {
    $settingsText += "`r`n"
}
$settingsText = $byteOrderMark + $settingsText + "Client.LoadMenu true`r`n"
$settingsBytes = $encoding.GetBytes($settingsText)

$runId = "$(Get-Date -Format 'yyyyMMdd-HHmmss')-$([guid]::NewGuid().ToString('N').Substring(0, 8))"
$runRoot = Join-Path $RepoRoot "out\runs"
$settingsDirectory = Join-Path $runRoot "normal-settings-$runId"
$settingsPath = Join-Path $settingsDirectory "XenonGameSettings.cfg"
$createdSettingsDirectory = $false
$createdSettingsFile = $false

try {
    New-Item -ItemType Directory -Force -Path $runRoot | Out-Null
    New-Item -ItemType Directory -Path $settingsDirectory | Out-Null
    $createdSettingsDirectory = $true
    [System.IO.File]::WriteAllBytes($settingsPath, $settingsBytes)
    $createdSettingsFile = $true

    $arguments = @(
        "--game_data_root=`"$resolvedGameDataRoot`""
        "--user_data_root=`"$resolvedUserDataRoot`""
        "--gameplay_test_settings_root=`"$settingsDirectory`""
        "--selected_user_profile=$($profile.Id)"
        "--user_profile_name=`"$($profile.Gamertag)`""
        "--user_profile_xuid=$($profile.Xuid)"
        "--user_profile_signed_in=true"
        "--no-user_live_signed_in"
        "--normal_campaign_flow=$($Flow.ToLowerInvariant())"
        "--normal_campaign_skip_skippable_videos=$((!$KeepSkippableVideos).ToString().ToLowerInvariant())"
        "--normal_campaign_drive_to_checkpoint=$($DriveToFirstCheckpoint.IsPresent.ToString().ToLowerInvariant())"
        "--readback_resolve=fast"
        "--no-fullscreen"
        "--no-ppc_scalar_flush_denormals"
    )
    if ($DisableMnkMode) {
        $arguments += "--no-mnk_mode"
        $arguments += "--no-mnk_capture_mouse"
    } else {
        $arguments += "--mnk_mode=true"
        $arguments += "--mnk_capture_mouse=true"
    }
    if ($TraceUserProfile) {
        $arguments += "--xam_user_profile_trace=true"
    }
    if ($TraceSaveUi) {
        $arguments += "--gameplay_save_ui_trace=true"
        $arguments += "--gameplay_memcard_trace=true"
    }
    if ($ExtraArguments.Count -gt 0) {
        $arguments += $ExtraArguments
    }

    $logFile = Join-Path $runRoot "normal-$runId.log"
    $statusFile = Join-Path $runRoot "normal-$runId.status.json"
    $stdoutFile = Join-Path $runRoot "normal-$runId.stdout.txt"
    $stderrFile = Join-Path $runRoot "normal-$runId.stderr.txt"
    $arguments += "--log_file=`"$logFile`""
    $arguments += "--normal_campaign_status_path=`"$statusFile`""

    Write-Host "Starting normal BFBC2 campaign flow..."
    Write-Host "  Executable: $resolvedExecutable"
    Write-Host "  Game data:  $resolvedGameDataRoot"
    Write-Host "  Startup:    Default -> Splash -> Game"
    Write-Host "  Settings:   isolated menu-enabled copy; source preserved"
    Write-Host "  Profile:    $($profile.Id) / $($profile.Gamertag) / $($profile.Xuid)"
    Write-Host "  User data:  $resolvedUserDataRoot"
    Write-Host "  Flow:       $Flow"
    Write-Host "  Videos:     $(if ($KeepSkippableVideos) { 'preserve all' } else { 'skip only observed skippable videos' })"
    Write-Host "  Timeout:    $TimeoutSeconds seconds"
    Write-Host "  Log:        $logFile"
    Write-Host "  Status:     $statusFile"

    $process = Start-Process `
        -FilePath $resolvedExecutable `
        -WorkingDirectory $RepoRoot `
        -ArgumentList $arguments `
        -RedirectStandardOutput $stdoutFile `
        -RedirectStandardError $stderrFile `
        -PassThru
    Write-Host "  Process:    $($process.Id)"

    $checkpointStop = $false
    if ($DriveToFirstCheckpoint) {
        $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
        while ($true) {
            if (Test-Path -LiteralPath $statusFile -PathType Leaf) {
                try {
                    $status = Get-Content -LiteralPath $statusFile -Raw | ConvertFrom-Json
                } catch {
                    $process.Refresh()
                    if (-not $process.HasExited) {
                        Stop-Process -Id $process.Id
                        $process.WaitForExit()
                    }
                    throw "BFBC2 normal campaign status is not valid JSON: $statusFile ($_)"
                }
                if ($null -eq $status.PSObject.Properties["schema"] -or
                    [int]$status.schema -ne 1 -or
                    $null -eq $status.PSObject.Properties["phase"]) {
                    $process.Refresh()
                    if (-not $process.HasExited) {
                        Stop-Process -Id $process.Id
                        $process.WaitForExit()
                    }
                    throw "BFBC2 normal campaign status has an unsupported schema: $statusFile"
                }
                if ([string]$status.phase -eq "failed") {
                    $failure = if ($null -ne $status.PSObject.Properties["failure"]) {
                        [string]$status.failure
                    } else {
                        "unspecified"
                    }
                    $process.Refresh()
                    if (-not $process.HasExited) {
                        Stop-Process -Id $process.Id
                        $process.WaitForExit()
                    }
                    throw "BFBC2 normal campaign flow failed before the first checkpoint: $failure (log: $logFile)."
                }
                if ([string]$status.phase -eq "checkpoint_saved") {
                    $process.Refresh()
                    if (-not $process.HasExited) {
                        Stop-Process -Id $process.Id
                        $process.WaitForExit()
                    }
                    $checkpointStop = $true
                    Write-Host "  Result:     first checkpoint saved; process stopped"
                    break
                }
            }

            if ($process.WaitForExit(100)) {
                break
            }
            if ([DateTime]::UtcNow -ge $deadline) {
                $process.Refresh()
                if (-not $process.HasExited) {
                    Stop-Process -Id $process.Id
                    $process.WaitForExit()
                }
                throw "BFBC2 normal campaign flow timed out after $TimeoutSeconds seconds before the first checkpoint was saved (log: $logFile)."
            }
        }
        if (-not $checkpointStop) {
            $process.Refresh()
            throw "BFBC2 normal campaign flow exited with code $($process.ExitCode) before the first checkpoint was saved (log: $logFile)."
        }
    } else {
        $timedOut = -not $process.WaitForExit($TimeoutSeconds * 1000)
        if ($timedOut) {
            $process.Refresh()
            if (-not $process.HasExited) {
                Stop-Process -Id $process.Id
                $process.WaitForExit()
            }
            throw "BFBC2 normal campaign flow timed out after $TimeoutSeconds seconds (log: $logFile)."
        }

        $process.Refresh()
        if ($process.ExitCode -ne 0) {
            throw "BFBC2 normal campaign flow exited with code $($process.ExitCode) (log: $logFile)."
        }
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
            Write-Warning "The isolated normal settings changed; leaving them in place: $settingsPath"
        }
    }
    if ($createdSettingsDirectory -and
        (Test-Path -LiteralPath $settingsDirectory -PathType Container)) {
        try {
            [System.IO.Directory]::Delete($settingsDirectory)
        } catch {
            Write-Warning "Could not remove the normal settings directory; leaving it in place: $settingsDirectory ($_)"
        }
    }
}
