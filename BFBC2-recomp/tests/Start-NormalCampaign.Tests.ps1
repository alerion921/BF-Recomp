$launcher = Join-Path (Split-Path -Parent $PSScriptRoot) "scripts\Start-NormalCampaign.ps1"

Describe "Start-NormalCampaign" {
    BeforeEach {
        $script:fixtureRoot = Join-Path $TestDrive ([guid]::NewGuid().ToString("N"))
        $script:gameRoot = Join-Path $script:fixtureRoot "game data"
        $script:profileRoot = Join-Path $script:fixtureRoot "profile"
        $script:userDataRoot = Join-Path $script:fixtureRoot "user data"
        $script:executable = Join-Path $script:fixtureRoot "fake game.exe"
        $script:sourceSettings = Join-Path $script:gameRoot "XenonGameSettings.cfg"
        New-Item -ItemType Directory -Path $script:gameRoot -Force | Out-Null
        foreach ($path in @(
            (Join-Path $script:gameRoot "Default.xex"),
            (Join-Path $script:gameRoot "Splash.xex"),
            (Join-Path $script:gameRoot "Game.xex"),
            $script:executable
        )) {
            [System.IO.File]::WriteAllBytes($path, [byte[]]@(1))
        }

        $latin1 = [System.Text.Encoding]::GetEncoding(28591)
        $bom = $latin1.GetString([byte[]](0xEF, 0xBB, 0xBF))
        $original = $bom + "Client.LoadMenu false`r`n" +
            "Server.Level Levels/SP_02`r`nClient.Level Levels/SP_02`r`n" +
            "Test.Value caf$([char]0xE9)`r`n"
        $script:originalBytes = $latin1.GetBytes($original)
        [System.IO.File]::WriteAllBytes($script:sourceSettings, $script:originalBytes)

        $global:bfbc2NormalLauncherTest = [pscustomobject]@{
            LaunchArguments = @()
            SettingsDirectory = $null
            SnapshotBytes = $null
            Timeout = $false
            ProcessExitCode = 0
            Process = $null
            StatusPath = $null
            CheckpointStatusPhase = $null
            CheckpointStatusFailure = ""
        }
        $global:bfbc2NormalLauncherTest.Process = [pscustomobject]@{
            Id = 654321
            HasExited = $false
            ExitCode = 0
        }
        $global:bfbc2NormalLauncherTest.Process | Add-Member -MemberType ScriptMethod -Name Refresh -Value {}
        $global:bfbc2NormalLauncherTest.Process | Add-Member -MemberType ScriptMethod -Name WaitForExit -Value {
            param([int]$milliseconds = -1)
            if ($milliseconds -ge 0 -and
                $global:bfbc2NormalLauncherTest.CheckpointStatusPhase) {
                $status = [ordered]@{
                    schema = 1
                    phase = $global:bfbc2NormalLauncherTest.CheckpointStatusPhase
                    failure = $global:bfbc2NormalLauncherTest.CheckpointStatusFailure
                }
                [System.IO.File]::WriteAllText(
                    $global:bfbc2NormalLauncherTest.StatusPath,
                    (($status | ConvertTo-Json) + [Environment]::NewLine)
                )
                $global:bfbc2NormalLauncherTest.CheckpointStatusPhase = $null
                return $false
            }
            if ($global:bfbc2NormalLauncherTest.Timeout -and $milliseconds -ge 0) {
                return $false
            }
            $this.HasExited = $true
            $this.ExitCode = $global:bfbc2NormalLauncherTest.ProcessExitCode
            return $true
        }

        Mock Start-Process {
            param($FilePath, $WorkingDirectory, $ArgumentList, $RedirectStandardOutput,
                  $RedirectStandardError, $PassThru)
            $global:bfbc2NormalLauncherTest.LaunchArguments = @($ArgumentList)
            $statusArgument = @($ArgumentList | Where-Object {
                $_ -like "--normal_campaign_status_path=*"
            })[0]
            $global:bfbc2NormalLauncherTest.StatusPath = $statusArgument.Substring(
                "--normal_campaign_status_path=".Length
            ).Trim('"')
            $settingsArgument = @($ArgumentList | Where-Object {
                $_ -like "--gameplay_test_settings_root=*"
            })[0]
            $global:bfbc2NormalLauncherTest.SettingsDirectory = $settingsArgument.Substring(
                "--gameplay_test_settings_root=".Length
            ).Trim('"')
            $global:bfbc2NormalLauncherTest.SnapshotBytes = [System.IO.File]::ReadAllBytes(
                (Join-Path $global:bfbc2NormalLauncherTest.SettingsDirectory "XenonGameSettings.cfg")
            )
            return $global:bfbc2NormalLauncherTest.Process
        }
        Mock Stop-Process {
            param($Id)
            if ($Id -ne $global:bfbc2NormalLauncherTest.Process.Id) {
                throw "Unexpected process ID: $Id"
            }
            $global:bfbc2NormalLauncherTest.Process.HasExited = $true
        }
    }

    AfterEach {
        if ($global:bfbc2NormalLauncherTest.SettingsDirectory -and
            (Test-Path -LiteralPath $global:bfbc2NormalLauncherTest.SettingsDirectory)) {
            [System.IO.Directory]::Delete(
                $global:bfbc2NormalLauncherTest.SettingsDirectory,
                $true
            )
        }
        if ($global:bfbc2NormalLauncherTest.StatusPath -and
            (Test-Path -LiteralPath $global:bfbc2NormalLauncherTest.StatusPath -PathType Leaf)) {
            Remove-Item -LiteralPath $global:bfbc2NormalLauncherTest.StatusPath -Force
        }
        Remove-Variable -Scope Global -Name bfbc2NormalLauncherTest
    }

    It "creates a persistent profile and launches the real menu flow" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot `
            -Flow new_game -TraceUserProfile -TraceSaveUi

        $profilePath = Join-Path $script:profileRoot "profile.json"
        Test-Path -LiteralPath $profilePath -PathType Leaf | Should Be $true
        $profile = Get-Content -LiteralPath $profilePath -Raw | ConvertFrom-Json
        $profile.schema | Should Be 1
        $profile.id | Should Be "player"
        $profile.gamertag | Should Be "Player"
        $profile.xuid | Should Be "B13E07DFF9AB6772"

        $snapshot = [System.Text.Encoding]::GetEncoding(28591).GetString(
            $global:bfbc2NormalLauncherTest.SnapshotBytes
        )
        $snapshot.StartsWith([System.Text.Encoding]::GetEncoding(28591).GetString(
            [byte[]](0xEF, 0xBB, 0xBF)
        )) | Should Be $true
        $snapshot | Should Match "Test\.Value caf$([char]0xE9)"
        $snapshot | Should Match "(?m)^Client\.LoadMenu true\r?$"
        $snapshot | Should Not Match "Server\.Level|Client\.Level|LoadMenu false"
        [Convert]::ToBase64String([System.IO.File]::ReadAllBytes($script:sourceSettings)) |
            Should Be ([Convert]::ToBase64String($script:originalBytes))

        $args = $global:bfbc2NormalLauncherTest.LaunchArguments
        ($args -contains "--normal_campaign_flow=new_game") | Should Be $true
        ($args -contains "--normal_campaign_skip_skippable_videos=true") | Should Be $true
        ($args -contains "--normal_campaign_drive_to_checkpoint=false") | Should Be $true
        ($args -contains "--readback_resolve=fast") | Should Be $true
        ($args -match "^--normal_campaign_status_path=").Count | Should Be 1
        ($args -contains "--selected_user_profile=player") | Should Be $true
        ($args -contains "--user_profile_name=`"Player`"") | Should Be $true
        ($args -contains "--user_profile_xuid=B13E07DFF9AB6772") | Should Be $true
        ($args -contains "--user_profile_signed_in=true") | Should Be $true
        ($args -contains "--no-user_live_signed_in") | Should Be $true
        ($args -contains "--xam_user_profile_trace=true") | Should Be $true
        ($args -contains "--gameplay_save_ui_trace=true") | Should Be $true
        ($args -contains "--gameplay_memcard_trace=true") | Should Be $true
        ($args -match "^--skip_splash").Count | Should Be 0
        ($args -match "^--auto_start_campaign").Count | Should Be 0
        ($args -match "^--campaign_level").Count | Should Be 0
        Test-Path -LiteralPath $global:bfbc2NormalLauncherTest.SettingsDirectory | Should Be $false
        Test-Path -LiteralPath $script:profileRoot -PathType Container | Should Be $true
        Test-Path -LiteralPath $script:userDataRoot -PathType Container | Should Be $true
    }

    It "reuses the stored identity and rejects explicit conflicts" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot -Flow manual

        $profilePath = Join-Path $script:profileRoot "profile.json"
        $profile = Get-Content -LiteralPath $profilePath -Raw | ConvertFrom-Json
        $profile.gamertag = "SavedPlayer"
        $profile | ConvertTo-Json | Set-Content -LiteralPath $profilePath -Encoding UTF8

        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot -Flow continue
        ($global:bfbc2NormalLauncherTest.LaunchArguments -contains `
            "--user_profile_name=`"SavedPlayer`"") | Should Be $true

        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot `
              -ProfileName Different } | Should Throw "does not match -ProfileName"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot `
              -ProfileXuid 0000000000000001 } | Should Throw "does not match -ProfileXuid"
    }

    It "fails closed for malformed profiles and missing Splash" {
        New-Item -ItemType Directory -Path $script:profileRoot -Force | Out-Null
        [System.IO.File]::WriteAllText(
            (Join-Path $script:profileRoot "profile.json"),
            '{"schema":2,"id":"player","gamertag":"Player","xuid":"B13E07DFF9AB6772"}'
        )
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot } |
            Should Throw "unsupported schema"

        Remove-Item -LiteralPath (Join-Path $script:gameRoot "Splash.xex") -Force
        Remove-Item -LiteralPath (Join-Path $script:profileRoot "profile.json") -Force
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot } |
            Should Throw "Required game file does not exist"
    }

    It "stops only its process on timeout and preserves the profile" {
        $global:bfbc2NormalLauncherTest.Timeout = $true
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot `
              -TimeoutSeconds 1 } | Should Throw "timed out"
        $global:bfbc2NormalLauncherTest.Process.HasExited | Should Be $true
        Test-Path -LiteralPath (Join-Path $script:profileRoot "profile.json") -PathType Leaf |
            Should Be $true
    }

    It "stops its process successfully after the first checkpoint is saved" {
        $global:bfbc2NormalLauncherTest.CheckpointStatusPhase = "checkpoint_saved"

        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot `
            -Flow new_game -DriveToFirstCheckpoint -TimeoutSeconds 10

        ($global:bfbc2NormalLauncherTest.LaunchArguments -contains `
            "--normal_campaign_drive_to_checkpoint=true") | Should Be $true
        $global:bfbc2NormalLauncherTest.Process.HasExited | Should Be $true
        Assert-MockCalled Stop-Process 1 -Exactly -Scope It -ParameterFilter {
            $Id -eq $global:bfbc2NormalLauncherTest.Process.Id
        }
    }

    It "stops and reports a failed checkpoint status" {
        $global:bfbc2NormalLauncherTest.CheckpointStatusPhase = "failed"
        $global:bfbc2NormalLauncherTest.CheckpointStatusFailure = "checkpoint_save_timeout"

        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot `
              -Flow new_game -DriveToFirstCheckpoint -TimeoutSeconds 10 } |
            Should Throw "checkpoint_save_timeout"
        $global:bfbc2NormalLauncherTest.Process.HasExited | Should Be $true
    }

    It "times out and rejects invalid first-checkpoint flows" {
        $global:bfbc2NormalLauncherTest.Timeout = $true
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot `
              -Flow new_game -DriveToFirstCheckpoint -TimeoutSeconds 1 } |
            Should Throw "before the first checkpoint was saved"
        $global:bfbc2NormalLauncherTest.Process.HasExited | Should Be $true

        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ProfileRoot $script:profileRoot -UserDataRoot $script:userDataRoot `
              -Flow continue -DriveToFirstCheckpoint } |
            Should Throw "requires -Flow new_game"
    }
}
