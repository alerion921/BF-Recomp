$launcher = Join-Path (Split-Path -Parent $PSScriptRoot) "scripts\Start-GameplayTest.ps1"

Describe "Start-GameplayTest" {
    BeforeEach {
        $script:previousGuestTraceEnvironment =
            [Environment]::GetEnvironmentVariable("REX_GUEST_PHYSICAL_MEMORY_TRACE", "Process")
        Remove-Item -LiteralPath "Env:\REX_GUEST_PHYSICAL_MEMORY_TRACE" -ErrorAction SilentlyContinue
        $script:measurementEnvironmentNames = @(
            "REX_AUTO_SKIP_MISSION_INTRO",
            "REX_BFBC2_MEASUREMENT_DIGEST",
            "REX_BFBC2_MEASUREMENT_DIGEST_CHECKPOINTS",
            "REX_BFBC2_MEASUREMENT_REPORT_DURATION_SECONDS",
            "REX_BFBC2_MEASUREMENT_REPORT_PATH",
            "REX_BFBC2_MEASUREMENT_REPORT_START_SWAP",
            "REX_BFBC2_NATIVE_RENDER_MODE",
            "REX_BFBC2_REGPU_GUEST_VBLANK_HZ",
            "REX_CAMPAIGN_LEVEL",
            "REX_D3D12_GPU_TIMESTAMP_BUCKETS",
            "REX_D3D12_PRESENT_FRAME_LIMITER",
            "REX_D3D12_PRESENT_FRAME_LIMITER_FPS",
            "REX_DRAW_RESOLUTION_SCALE_X",
            "REX_DRAW_RESOLUTION_SCALE_Y",
            "REX_FULLSCREEN",
            "REX_GAMEPLAY_STICK_SCRIPT",
            "REX_GAMEPLAY_STICK_SCRIPT_AFTER_INTRO_MS",
            "REX_GPU_BACKEND",
            "REX_NATIVE_RENDER_FORCE_RESOLVE_READBACK_MAX_LENGTH",
            "REX_READBACK_RESOLVE",
            "REX_RESOLUTION_SCALE",
            "REX_TEXTURE_OVERRIDE_DIRECTORY",
            "REX_TEXTURE_OVERRIDES",
            "REX_VBLANK_HOST_CLOCK_PACING",
            "REX_VBLANK_NO_VSYNC_USE_PRESENT_LIMITER",
            "REX_VULKAN_GPU_TIMESTAMP_BUCKETS",
            "REX_VSYNC"
        )
        $script:previousMeasurementEnvironment = @{}
        foreach ($name in $script:measurementEnvironmentNames) {
            $script:previousMeasurementEnvironment[$name] =
                [Environment]::GetEnvironmentVariable($name, "Process")
            Remove-Item -LiteralPath "Env:\$name" -ErrorAction SilentlyContinue
        }
        $script:fixtureRoot = Join-Path $TestDrive ([guid]::NewGuid().ToString("N"))
        $script:gameRoot = Join-Path $script:fixtureRoot "game data"
        $script:executable = Join-Path $script:fixtureRoot "fake game.exe"
        $script:sourceSettings = Join-Path $script:gameRoot "XenonGameSettings.cfg"
        New-Item -ItemType Directory -Path $script:gameRoot -Force | Out-Null
        foreach ($path in @(
            (Join-Path $script:gameRoot "Default.xex"),
            (Join-Path $script:gameRoot "Game.xex"),
            $script:executable
        )) {
            [System.IO.File]::WriteAllBytes($path, [byte[]]@(1))
        }

        $latin1 = [System.Text.Encoding]::GetEncoding(28591)
        $bom = $latin1.GetString([byte[]](0xEF, 0xBB, 0xBF))
        $original = $bom + "Client.LoadMenu true`r`n" +
            "Server.Level Levels/SP_03`r`nClient.Level Levels/SP_03`r`n" +
            "# Keep unrelated settings`r`nTest.Value caf$([char]0xE9)`r`n"
        $script:originalBytes = $latin1.GetBytes($original)
        [System.IO.File]::WriteAllBytes($script:sourceSettings, $script:originalBytes)

        $global:bfbc2LauncherTest = [pscustomobject]@{
            LaunchArguments = @()
            SettingsDirectory = $null
            SnapshotBytes = $null
            LaunchFailure = $false
            Timeout = $false
            ProcessExitCode = 0
            AlterSnapshot = $false
            CompatLayerAtLaunch = $null
            MeasurementReportPath = $null
            CompletionLogPath = $null
            CompletionLogContent = $null
            RunLogContent = $null
            Process = $null
        }
        $global:bfbc2LauncherTest.Process = [pscustomobject]@{
            Id = 123456
            HasExited = $false
            ExitCode = 0
        }
        $global:bfbc2LauncherTest.Process | Add-Member -MemberType ScriptMethod -Name Refresh -Value {}
        $global:bfbc2LauncherTest.Process | Add-Member -MemberType ScriptMethod -Name WaitForExit -Value {
            param([int]$milliseconds = -1)
            if ($global:bfbc2LauncherTest.AlterSnapshot) {
                [System.IO.File]::AppendAllText(
                    (Join-Path $global:bfbc2LauncherTest.SettingsDirectory "XenonGameSettings.cfg"),
                    "changed by process"
                )
                $global:bfbc2LauncherTest.AlterSnapshot = $false
            }
            if ($milliseconds -ge 0 -and
                $null -ne $global:bfbc2LauncherTest.CompletionLogContent) {
                [System.IO.File]::WriteAllText(
                    $global:bfbc2LauncherTest.CompletionLogPath,
                    $global:bfbc2LauncherTest.CompletionLogContent
                )
                $global:bfbc2LauncherTest.CompletionLogContent = $null
            }
            if ($global:bfbc2LauncherTest.Timeout -and $milliseconds -ge 0) {
                return $false
            }
            $this.HasExited = $true
            $this.ExitCode = $global:bfbc2LauncherTest.ProcessExitCode
            return $true
        }

        Mock Start-Process {
            param($FilePath, $WorkingDirectory, $ArgumentList, $RedirectStandardOutput,
                  $RedirectStandardError, $PassThru)
            $global:bfbc2LauncherTest.LaunchArguments = @($ArgumentList)
            $global:bfbc2LauncherTest.CompatLayerAtLaunch =
                [Environment]::GetEnvironmentVariable("__COMPAT_LAYER", "Process")
            $settingsArgument = @($ArgumentList | Where-Object {
                $_ -like "--gameplay_test_settings_root=*"
            })[0]
            $global:bfbc2LauncherTest.SettingsDirectory = $settingsArgument.Substring(
                "--gameplay_test_settings_root=".Length
            ).Trim('"')
            $global:bfbc2LauncherTest.SnapshotBytes = [System.IO.File]::ReadAllBytes(
                (Join-Path $global:bfbc2LauncherTest.SettingsDirectory "XenonGameSettings.cfg")
            )
            $measurementReportArgument = @($ArgumentList | Where-Object {
                $_ -like "--bfbc2_measurement_report_path=*"
            })
            if ($measurementReportArgument.Count -gt 0) {
                $global:bfbc2LauncherTest.MeasurementReportPath =
                    $measurementReportArgument[0].Substring(
                        "--bfbc2_measurement_report_path=".Length
                    ).Trim('"')
                [System.IO.File]::WriteAllText(
                    $global:bfbc2LauncherTest.MeasurementReportPath,
                    '{"complete":true,"frame_count":9000}'
                )
            }
            $runLogArgument = @($ArgumentList | Where-Object {
                $_ -like "--log_file=*"
            })
            if ($runLogArgument.Count -gt 0 -and
                $null -ne $global:bfbc2LauncherTest.RunLogContent) {
                $runLogPath = $runLogArgument[0].Substring(
                    "--log_file=".Length
                ).Trim('"')
                [System.IO.File]::WriteAllText(
                    $runLogPath,
                    $global:bfbc2LauncherTest.RunLogContent
                )
            }
            if ($global:bfbc2LauncherTest.LaunchFailure) {
                throw "mock launch failure"
            }
            return $global:bfbc2LauncherTest.Process
        }
        Mock Stop-Process {
            param($Id)
            if ($Id -ne $global:bfbc2LauncherTest.Process.Id) {
                throw "Unexpected process ID: $Id"
            }
            $global:bfbc2LauncherTest.Process.HasExited = $true
        }
    }

    AfterEach {
        if ($global:bfbc2LauncherTest.SettingsDirectory) {
            $settingsPath = Join-Path $global:bfbc2LauncherTest.SettingsDirectory "XenonGameSettings.cfg"
            if (Test-Path -LiteralPath $settingsPath -PathType Leaf) {
                Remove-Item -LiteralPath $settingsPath -Force
            }
            if (Test-Path -LiteralPath $global:bfbc2LauncherTest.SettingsDirectory -PathType Container) {
                [System.IO.Directory]::Delete($global:bfbc2LauncherTest.SettingsDirectory)
            }
        }
        if ($global:bfbc2LauncherTest.MeasurementReportPath -and
            (Test-Path -LiteralPath $global:bfbc2LauncherTest.MeasurementReportPath -PathType Leaf)) {
            Remove-Item -LiteralPath $global:bfbc2LauncherTest.MeasurementReportPath -Force
        }
        Remove-Variable -Scope Global -Name bfbc2LauncherTest
        if ($null -eq $script:previousGuestTraceEnvironment) {
            Remove-Item -LiteralPath "Env:\REX_GUEST_PHYSICAL_MEMORY_TRACE" -ErrorAction SilentlyContinue
        } else {
            [Environment]::SetEnvironmentVariable(
                "REX_GUEST_PHYSICAL_MEMORY_TRACE", $script:previousGuestTraceEnvironment, "Process"
            )
        }
        foreach ($name in $script:measurementEnvironmentNames) {
            if ($null -eq $script:previousMeasurementEnvironment[$name]) {
                Remove-Item -LiteralPath "Env:\$name" -ErrorAction SilentlyContinue
            } else {
                [Environment]::SetEnvironmentVariable(
                    $name, $script:previousMeasurementEnvironment[$name], "Process"
                )
            }
        }
    }

    It "preserves user settings and launches windowed with one-shot intro skipping" {
        $previousCompatLayer = [Environment]::GetEnvironmentVariable("__COMPAT_LAYER", "Process")
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -DisableMnkMode -TraceIntro

        ($global:bfbc2LauncherTest.CompatLayerAtLaunch -eq $previousCompatLayer) | Should Be $true
        ([Environment]::GetEnvironmentVariable("__COMPAT_LAYER", "Process") -eq $previousCompatLayer) |
            Should Be $true
        [Convert]::ToBase64String([System.IO.File]::ReadAllBytes($script:sourceSettings)) |
            Should Be ([Convert]::ToBase64String($script:originalBytes))
        $snapshot = [System.Text.Encoding]::GetEncoding(28591).GetString($global:bfbc2LauncherTest.SnapshotBytes)
        $snapshot.StartsWith([System.Text.Encoding]::GetEncoding(28591).GetString(
            [byte[]](0xEF, 0xBB, 0xBF)
        )) | Should Be $true
        $snapshot | Should Match "Test\.Value caf$([char]0xE9)"
        $snapshot | Should Match "Client\.LoadMenu false"
        $snapshot | Should Match "Server\.Level Levels/SP_02"
        $snapshot | Should Match "Client\.Level Levels/SP_02"
        $snapshot | Should Not Match "Levels/SP_03"
        $snapshot | Should Not Match "DisableMovies|DisableCutscenes"
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-fullscreen") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--resolution_scale=1") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -match "^--draw_resolution_scale_[xy]=").Count |
            Should Be 0
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--readback_resolve=fast") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--d3d12_present_frame_limiter=true") |
            Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--vblank_no_vsync_use_present_limiter=true") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-vsync") | Should Be $false
        ($global:bfbc2LauncherTest.LaunchArguments -match "^--gpu_backend=").Count | Should Be 0
        ($global:bfbc2LauncherTest.LaunchArguments -match "^--bfbc2_native_render_mode=").Count |
            Should Be 0
        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--no-native_render_suppress_emulated_draws") | Should Be $false
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-d3d12_tiled_shared_memory") | Should Be $false
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-d3d12_bindless") | Should Be $false
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--use_fuzzy_alpha_epsilon=true") | Should Be $false
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--clear_memory_page_state=true") | Should Be $false
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--auto_skip_mission_intro=true") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--campaign_level=SP_02") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-mnk_mode") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-ppc_scalar_flush_denormals") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--gameplay_intro_trace=true") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-guest_physical_memory_trace") |
            Should Be $true
        Test-Path -LiteralPath $global:bfbc2LauncherTest.SettingsDirectory | Should Be $false
    }

    It "uses the fixed R0 measurement profile without changing normal defaults" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -MeasurementProfile -GpuBackend vulkan

        $route =
            "ly=32767@8000;@2000;rx=24000@300;@1500;rx=24000@300;@1500;" +
            "rx=24000@300;@1500;rx=24000@300;@1500;rx=24000@200;@1500;" +
            "ry=-24000@300;@1500;ry=-24000@300;@1500;ry=-24000@300;@1500;" +
            "ry=-24000@200;@1500"
        $arguments = $global:bfbc2LauncherTest.LaunchArguments
        ($arguments -contains "--campaign_level=SP_02") | Should Be $true
        ($arguments -contains "--gpu_backend=vulkan") | Should Be $true
        ($arguments -contains "--resolution_scale=1") | Should Be $true
        ($arguments -contains "--draw_resolution_scale_x=1") | Should Be $true
        ($arguments -contains "--draw_resolution_scale_y=1") | Should Be $true
        ($arguments -contains "--readback_resolve=fast") | Should Be $true
        ($arguments -contains "--no-vsync") | Should Be $true
        ($arguments -contains "--no-d3d12_present_frame_limiter") | Should Be $true
        ($arguments -contains "--no-vblank_no_vsync_use_present_limiter") | Should Be $true
        ($arguments -contains "--vblank_host_clock_pacing=true") | Should Be $true
        ($arguments -contains "--bfbc2_measurement_digest=true") | Should Be $true
        ($arguments -contains `
            "--bfbc2_measurement_digest_checkpoints=3000,6000,9000") | Should Be $true
        ($arguments -contains "--bfbc2_measurement_report_start_swap=0") | Should Be $true
        ($arguments -contains "--bfbc2_measurement_report_duration_seconds=0") | Should Be $true
        ($arguments -match '^--bfbc2_measurement_report_path=".+"$').Count |
            Should Be 1
        ($arguments -contains "--d3d12_gpu_timestamp_buckets=true") | Should Be $true
        ($arguments -contains "--vulkan_gpu_timestamp_buckets=true") | Should Be $true
        ($arguments -contains `
            "--native_render_force_resolve_readback_max_length=0") | Should Be $true
        ($arguments -contains "--no-texture_overrides") | Should Be $true
        ($arguments -contains "--no-mnk_mode") | Should Be $true
        ($arguments -contains "--no-mnk_capture_mouse") | Should Be $true
        ($arguments -contains "--bfbc2_native_render_mode=off") | Should Be $true
        ($arguments -contains "--gameplay_stick_script=$route") | Should Be $true
        ($arguments -contains "--gameplay_stick_script_after_intro_ms=3000") | Should Be $true
        ($arguments -contains "--d3d12_present_frame_limiter=true") | Should Be $false
        ($arguments -contains "--vblank_no_vsync_use_present_limiter=true") | Should Be $false
    }

    It "uses a 60-second steady-state performance profile at the requested scale" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -PerformanceProfile -GpuBackend d3d12 -ResolutionScale 4

        $arguments = $global:bfbc2LauncherTest.LaunchArguments
        ($arguments -contains "--campaign_level=SP_02") | Should Be $true
        ($arguments -contains "--gpu_backend=d3d12") | Should Be $true
        ($arguments -contains "--resolution_scale=4") | Should Be $true
        ($arguments -contains "--draw_resolution_scale_x=4") | Should Be $true
        ($arguments -contains "--draw_resolution_scale_y=4") | Should Be $true
        ($arguments -contains "--bfbc2_measurement_digest=true") | Should Be $true
        ($arguments -contains "--bfbc2_measurement_digest_checkpoints=9000") | Should Be $true
        ($arguments -contains "--bfbc2_measurement_report_start_swap=1800") | Should Be $true
        ($arguments -contains "--bfbc2_measurement_report_duration_seconds=60") | Should Be $true
        ($arguments -match '^--bfbc2_measurement_report_path=".+"$').Count |
            Should Be 1
        ($arguments -contains "--gameplay_stick_script_after_intro_ms=3000") | Should Be $true
        ($arguments -contains "--no-vsync") | Should Be $true
        ($arguments -contains "--no-texture_overrides") | Should Be $true
    }

    It "stops successfully when the final measurement report is complete" {
        $global:bfbc2LauncherTest.Timeout = $true

        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -MeasurementProfile -GpuBackend d3d12 -TimeoutSeconds 10

        $global:bfbc2LauncherTest.Process.HasExited | Should Be $true
        Assert-MockCalled Stop-Process -Times 1 -Exactly -Scope It -ParameterFilter {
            $Id -eq $global:bfbc2LauncherTest.Process.Id
        }
    }

    It "stops successfully when a required completion log condition is met" {
        $completionLog = Join-Path $script:fixtureRoot "regpu.log"
        $global:bfbc2LauncherTest.Timeout = $true
        $global:bfbc2LauncherTest.CompletionLogPath = $completionLog
        $global:bfbc2LauncherTest.CompletionLogContent =
            "[ 4.2] static shaders: 42 new, 0 to compile"
        $global:bfbc2LauncherTest.RunLogContent =
            "ReGPU shader precache found 42 unique shaders in 1 database(s)"

        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -CompletionLogPath $completionLog `
            -CompletionLogPattern "static shaders: [0-9]+ new, 0 to compile" `
            -RequiredRunLogPattern "shader precache found 42 unique shaders" `
            -CompletionDescription "shader prewarm" -TimeoutSeconds 10

        $global:bfbc2LauncherTest.Process.HasExited | Should Be $true
        Assert-MockCalled Stop-Process -Times 1 -Exactly -Scope It -ParameterFilter {
            $Id -eq $global:bfbc2LauncherTest.Process.Id
        }
    }

    It "rejects incomplete or unsupported completion configuration" {
        $completionLog = Join-Path $script:fixtureRoot "regpu.log"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -CompletionLogPath $completionLog } |
            Should Throw "must be supplied together"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -RequiredRunLogPattern "required" } |
            Should Throw "requires -CompletionLogPath"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -CompletionLogPath $completionLog -CompletionLogPattern "[" } |
            Should Throw "Invalid completion regular expression"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "rejects completion when required run-log evidence is absent" {
        $completionLog = Join-Path $script:fixtureRoot "regpu.log"
        $global:bfbc2LauncherTest.Timeout = $true
        $global:bfbc2LauncherTest.CompletionLogPath = $completionLog
        $global:bfbc2LauncherTest.CompletionLogContent = "prewarm complete"

        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -CompletionLogPath $completionLog -CompletionLogPattern "prewarm complete" `
              -RequiredRunLogPattern "scanner evidence" `
              -CompletionDescription "shader prewarm" -TimeoutSeconds 10 } |
            Should Throw "required run-log evidence is missing"
        $global:bfbc2LauncherTest.Process.HasExited | Should Be $true
    }

    It "supports a preparation-only package overlay without a campaign" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -PackageOverlayLevel "levels/mp_001" -SkipCampaignStart -KeepIntro

        $arguments = $global:bfbc2LauncherTest.LaunchArguments
        ($arguments -contains "--package_overlay_level=levels/mp_001") | Should Be $true
        ($arguments -contains "--auto_start_campaign=false") | Should Be $true
        ($arguments -match "^--campaign_level=").Count | Should Be 0
        ($arguments -contains "--no-auto_skip_mission_intro") | Should Be $true
    }

    It "rejects a package overlay that a campaign would override" {
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -PackageOverlayLevel "levels/mp_001" } |
            Should Throw "requires -SkipCampaignStart"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "rejects attempts to vary measurement-profile invariants" {
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -MeasurementProfile } |
            Should Throw "requires -GpuBackend d3d12 or vulkan"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -MeasurementProfile -GpuBackend d3d12 -Level SP_04 } |
            Should Throw "uses the fixed SP_02 route"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -MeasurementProfile -PerformanceProfile -GpuBackend d3d12 } |
            Should Throw "cannot be combined"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -PerformanceProfile -GpuBackend d3d12 -ResolutionScale 3 } |
            Should Throw "supports -ResolutionScale 1, 2, or 4"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -MeasurementProfile -GpuBackend d3d12 -ReadbackResolve full } |
            Should Throw "fixes -ReadbackResolve fast"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -MeasurementProfile -GpuBackend d3d12 -StickScript "ly=32767@1000" } |
            Should Throw "owns the fixed stick route"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -MeasurementProfile -GpuBackend d3d12 `
              -ExtraArguments "--d3d12_present_frame_limiter=true" } |
            Should Throw "owns --d3d12_present_frame_limiter"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -MeasurementProfile -GpuBackend d3d12 `
              -ExtraArguments "--bfbc2_measurement_digest_checkpoints=600" } |
            Should Throw "owns --bfbc2_measurement_digest_checkpoints"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -MeasurementProfile -GpuBackend d3d12 `
              -ExtraArguments "--bfbc2_measurement_report_path=custom.json" } |
            Should Throw "owns --bfbc2_measurement_report_path"
        [Environment]::SetEnvironmentVariable("REX_VSYNC", "true", "Process")
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -MeasurementProfile -GpuBackend d3d12 } |
            Should Throw "Unset: REX_VSYNC"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "copies an alternate settings file without changing either source" {
        $alternate = Join-Path $script:fixtureRoot "alternate settings.cfg"
        $alternateBytes = [System.Text.Encoding]::GetEncoding(28591).GetBytes(
            "Client.LoadMenu true`r`nServer.Level Levels/SP_03`r`n" +
            "VisualTerrain.GeometryLodScale 250`r`n"
        )
        [System.IO.File]::WriteAllBytes($alternate, $alternateBytes)

        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -GameSettingsPath $alternate -Level SP_02 -TraceGuestMemory

        $snapshot = [System.Text.Encoding]::GetEncoding(28591).GetString(
            $global:bfbc2LauncherTest.SnapshotBytes
        )
        $snapshot | Should Match "VisualTerrain\.GeometryLodScale 250"
        $snapshot | Should Match "Server\.Level Levels/SP_02"
        $snapshot | Should Not Match "Levels/SP_03|Test\.Value"
        [Convert]::ToBase64String([System.IO.File]::ReadAllBytes($alternate)) |
            Should Be ([Convert]::ToBase64String($alternateBytes))
        [Convert]::ToBase64String([System.IO.File]::ReadAllBytes($script:sourceSettings)) |
            Should Be ([Convert]::ToBase64String($script:originalBytes))
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--guest_physical_memory_trace=true") |
            Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-guest_physical_memory_trace") |
            Should Be $false
        Test-Path -LiteralPath $global:bfbc2LauncherTest.SettingsDirectory | Should Be $false
    }

    It "rejects invalid alternate settings paths before launching" {
        $missing = Join-Path $script:fixtureRoot "missing.cfg"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -GameSettingsPath $missing } | Should Throw "does not exist or is not a file"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -GameSettingsPath $script:gameRoot } | Should Throw "does not exist or is not a file"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -GameSettingsPath " " } | Should Throw "must name an existing settings file"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "rejects environment overrides that would disable requested guest-memory tracing" {
        foreach ($value in @("false", "0", "TRUE", "invalid")) {
            [Environment]::SetEnvironmentVariable("REX_GUEST_PHYSICAL_MEMORY_TRACE", $value, "Process")
            { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
                  -TraceGuestMemory } | Should Throw "takes precedence"
            $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
        }
        foreach ($value in @("true", "1", "yes")) {
            [Environment]::SetEnvironmentVariable("REX_GUEST_PHYSICAL_MEMORY_TRACE", $value, "Process")
            & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
                -TraceGuestMemory
            ($global:bfbc2LauncherTest.LaunchArguments -contains "--guest_physical_memory_trace=true") |
                Should Be $true
        }
    }

    It "sets both scale axes explicitly for every supported requested scale" {
        foreach ($scale in 1..7) {
            & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
                -Level SP_02 -ResolutionScale $scale

            ($global:bfbc2LauncherTest.LaunchArguments -contains "--resolution_scale=$scale") |
                Should Be $true
            ($global:bfbc2LauncherTest.LaunchArguments -contains "--draw_resolution_scale_x=$scale") |
                Should Be $true
            ($global:bfbc2LauncherTest.LaunchArguments -contains "--draw_resolution_scale_y=$scale") |
                Should Be $true
            ($global:bfbc2LauncherTest.LaunchArguments -match "^--resolution_scale=").Count |
                Should Be 1
            ($global:bfbc2LauncherTest.LaunchArguments -match "^--draw_resolution_scale_[xy]=").Count |
                Should Be 2
        }
    }

    It "rejects unsupported requested scales before launching" {
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ResolutionScale 0 -ErrorAction Stop } | Should Throw "Cannot validate argument on parameter 'ResolutionScale'"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -ResolutionScale 8 -ErrorAction Stop } | Should Throw "Cannot validate argument on parameter 'ResolutionScale'"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "rejects conflicting scale environment variables instead of silently overriding the request" {
        $names = @("REX_RESOLUTION_SCALE", "REX_DRAW_RESOLUTION_SCALE_X", "REX_DRAW_RESOLUTION_SCALE_Y")
        $previousValues = @{}
        foreach ($name in $names) {
            $previousValues[$name] = [Environment]::GetEnvironmentVariable($name, "Process")
            Remove-Item -LiteralPath "Env:\$name" -ErrorAction SilentlyContinue
        }
        try {
            foreach ($name in $names) {
                [Environment]::SetEnvironmentVariable($name, "4", "Process")
                { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
                      -Level SP_02 -ResolutionScale 3 } | Should Throw "take precedence"
                Remove-Item -LiteralPath "Env:\$name" -ErrorAction SilentlyContinue
            }
            [Environment]::SetEnvironmentVariable($names[0], "invalid", "Process")
            { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
                  -Level SP_02 -ResolutionScale 3 } | Should Throw "take precedence"
            $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
            Remove-Item -LiteralPath "Env:\$($names[0])" -ErrorAction SilentlyContinue

            [Environment]::SetEnvironmentVariable($names[1], "3", "Process")
            & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
                -Level SP_02 -ResolutionScale 3
            ($global:bfbc2LauncherTest.LaunchArguments -contains "--draw_resolution_scale_x=3") |
                Should Be $true
        } finally {
            foreach ($name in $names) {
                if ($null -eq $previousValues[$name]) {
                    Remove-Item -LiteralPath "Env:\$name" -ErrorAction SilentlyContinue
                } else {
                    [Environment]::SetEnvironmentVariable($name, $previousValues[$name], "Process")
                }
            }
        }
    }

    It "enables high-DPI awareness only for the launched process and restores prior layers" `
        -Skip:([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
        $name = "__COMPAT_LAYER"
        $previousValue = [Environment]::GetEnvironmentVariable($name, "Process")
        try {
            Remove-Item -LiteralPath "Env:\__COMPAT_LAYER" -ErrorAction SilentlyContinue
            & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
                -Level SP_02 -HighDpiAware
            $global:bfbc2LauncherTest.CompatLayerAtLaunch | Should Be "HIGHDPIAWARE"
            ($null -eq [Environment]::GetEnvironmentVariable($name, "Process")) | Should Be $true

            [Environment]::SetEnvironmentVariable($name, "RunAsInvoker", "Process")
            & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
                -Level SP_02 -HighDpiAware
            $global:bfbc2LauncherTest.CompatLayerAtLaunch | Should Be "RunAsInvoker HIGHDPIAWARE"
            [Environment]::GetEnvironmentVariable($name, "Process") | Should Be "RunAsInvoker"
        } finally {
            if ($null -eq $previousValue) {
                Remove-Item -LiteralPath "Env:\__COMPAT_LAYER" -ErrorAction SilentlyContinue
            } else {
                [Environment]::SetEnvironmentVariable($name, $previousValue, "Process")
            }
        }
    }

    It "restores an existing high-DPI layer when process creation fails" `
        -Skip:([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
        $name = "__COMPAT_LAYER"
        $previousValue = [Environment]::GetEnvironmentVariable($name, "Process")
        try {
            [Environment]::SetEnvironmentVariable($name, "RunAsInvoker HighDpiAware", "Process")
            $global:bfbc2LauncherTest.LaunchFailure = $true
            { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
                -Level SP_02 -HighDpiAware } | Should Throw "mock launch failure"
            $global:bfbc2LauncherTest.CompatLayerAtLaunch | Should Be "RunAsInvoker HighDpiAware"
            [Environment]::GetEnvironmentVariable($name, "Process") | Should Be "RunAsInvoker HighDpiAware"
        } finally {
            if ($null -eq $previousValue) {
                Remove-Item -LiteralPath "Env:\__COMPAT_LAYER" -ErrorAction SilentlyContinue
            } else {
                [Environment]::SetEnvironmentVariable($name, $previousValue, "Process")
            }
        }
    }

    It "rejects the Windows-only high-DPI option on other platforms" `
        -Skip:([Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT) {
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -HighDpiAware } | Should Throw "requires Windows"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "supports opt-in renderer comparisons without changing the display or intro behavior" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -GpuBackend d3d12 -ReadbackResolve full `
            -DisableTiledSharedMemory -DisableBindlessResources -UseFuzzyAlphaEpsilon

        ($global:bfbc2LauncherTest.LaunchArguments -contains "--gpu_backend=d3d12") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--readback_resolve=full") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-d3d12_tiled_shared_memory") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-d3d12_bindless") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--use_fuzzy_alpha_epsilon=true") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-fullscreen") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--auto_skip_mission_intro=true") | Should Be $true
        [Convert]::ToBase64String([System.IO.File]::ReadAllBytes($script:sourceSettings)) |
            Should Be ([Convert]::ToBase64String($script:originalBytes))
    }

    It "enables native diagnostics only when explicitly requested" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -GpuBackend d3d12 -NativeRenderMode diagnostic

        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--bfbc2_native_render_mode=diagnostic") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--no-native_render_suppress_emulated_draws") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--gpu_backend=d3d12") |
            Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--auto_skip_mission_intro=true") |
            Should Be $true
    }

    It "passes pass-census and constant-dump options only with native diagnostics" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -GpuBackend d3d12 -NativeRenderMode diagnostic `
            -NativeRenderPassCensusInterval 300

        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--bfbc2_native_render_pass_census_interval=300") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -match `
            "^--bfbc2_native_render_constant_dump_frame=").Count | Should Be 0

        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -GpuBackend d3d12 -NativeRenderMode diagnostic `
            -NativeRenderConstantDumpFrame 1500
        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--bfbc2_native_render_constant_dump_frame=1500") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -match `
            '^--bfbc2_native_render_constant_dump_path=".*constants-.*\.bin"$').Count |
            Should Be 1

        $global:bfbc2LauncherTest.LaunchArguments = @()
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -NativeRenderConstantDumpFrame 1500 -ErrorAction Stop } |
            Should Throw "-NativeRenderConstantDumpFrame requires a -NativeRenderMode other than off."
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0

        $global:bfbc2LauncherTest.LaunchArguments = @()
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -NativeRenderPassCensusInterval 300 -ErrorAction Stop } |
            Should Throw "-NativeRenderPassCensusInterval requires a -NativeRenderMode other than off."
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "passes the native overlay mode" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -GpuBackend d3d12 -NativeRenderMode overlay

        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--bfbc2_native_render_mode=overlay") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--no-native_render_suppress_emulated_draws") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -match `
            "^--bfbc2_native_render_coverage_filter").Count | Should Be 0
    }

    It "passes the strict static mode" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -GpuBackend d3d12 -NativeRenderMode static

        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--bfbc2_native_render_mode=static") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--no-native_render_suppress_emulated_draws") | Should Be $true
    }

    It "passes the coverage filter only with native rendering" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -GpuBackend d3d12 -NativeRenderMode overlay `
            -NativeRenderCoverageFilter

        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--bfbc2_native_render_coverage_filter=true") | Should Be $true

        $global:bfbc2LauncherTest.LaunchArguments = @()
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -NativeRenderCoverageFilter -ErrorAction Stop } |
            Should Throw "-NativeRenderCoverageFilter requires a -NativeRenderMode other than off."
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "passes the substitute-material relaxation only in static mode" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -GpuBackend d3d12 -NativeRenderMode static `
            -NativeRenderAllowSubstituteMaterials

        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--bfbc2_native_render_allow_substitute_materials=true") | Should Be $true

        $global:bfbc2LauncherTest.LaunchArguments = @()
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -Level SP_02 -GpuBackend d3d12 -NativeRenderMode overlay `
              -NativeRenderAllowSubstituteMaterials -ErrorAction Stop } |
            Should Throw "-NativeRenderAllowSubstituteMaterials requires -NativeRenderMode static."
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "rejects unsupported native renderer modes before launching" {
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -NativeRenderMode invalid -ErrorAction Stop } |
            Should Throw "Cannot validate argument on parameter 'NativeRenderMode'"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "passes explicit texture override controls and rejects conflicting options" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -DisableTextureOverrides
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-texture_overrides") |
            Should Be $true

        $script:textureDirectory = Join-Path $script:fixtureRoot "texture pack"
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -TextureOverrideDirectory $script:textureDirectory
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--texture_overrides=true") |
            Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--texture_override_directory=`"$script:textureDirectory`"") |
            Should Be $true

        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -DisableTextureOverrides -TextureOverrideDirectory $script:textureDirectory } |
            Should Throw "cannot be combined"
    }

    It "enables shared-memory refresh only when requested" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -GpuBackend vulkan -RefreshSharedMemoryEachFrame

        ($global:bfbc2LauncherTest.LaunchArguments -contains "--clear_memory_page_state=true") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-fullscreen") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--auto_skip_mission_intro=true") | Should Be $true
    }

    It "rejects D3D12-only comparisons when the backend is not explicitly D3D12" {
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -UseFuzzyAlphaEpsilon -GpuBackend vulkan } | Should Throw "require -GpuBackend d3d12"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -DisableTiledSharedMemory } | Should Throw "require -GpuBackend d3d12"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -DisableBindlessResources -GpuBackend vulkan } | Should Throw "require -GpuBackend d3d12"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "can request one local GPU trace after the confirmed mission-2 skip" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -TraceGpuFrameAfterIntroSeconds 12

        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--gameplay_gpu_trace_after_intro_ms=12000") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -match '^--trace_gpu_prefix=') |
            Should Not BeNullOrEmpty
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--auto_skip_mission_intro=true") |
            Should Be $true
    }

    It "rejects a post-intro GPU trace without the recognized skip" {
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -Level SP_01 -TraceGpuFrameAfterIntroSeconds 12 } |
            Should Throw "requires the automatic SP_02 or SP_04 intro skip"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -Level SP_02 -KeepIntro -TraceGpuFrameAfterIntroSeconds 12 } |
            Should Throw "requires the automatic SP_02 or SP_04 intro skip"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "can play a stick script after the confirmed mission-2 skip" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -StickScript "ly=32767@30000;rx=-9000,ry=-8000@500" `
            -StickScriptAfterIntroSeconds 5

        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--gameplay_stick_script=ly=32767@30000;rx=-9000,ry=-8000@500") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--gameplay_stick_script_after_intro_ms=5000") | Should Be $true
    }

    It "rejects a stick script without the recognized skip" {
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -Level SP_01 -StickScript "ly=32767@30000" } |
            Should Throw "requires the automatic SP_02 or SP_04 intro skip"
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -Level SP_02 -StickScriptAfterIntroSeconds 5 } |
            Should Throw "-StickScriptAfterIntroSeconds requires -StickScript."
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "appends extra settings lines and launch arguments" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_04 -ExtraSettings "Client.DebugMenuOnLThumb true" `
            -ExtraArguments "--gameplay_dump_game_image=x.bin"

        $snapshot = [System.Text.Encoding]::GetEncoding(28591).GetString($global:bfbc2LauncherTest.SnapshotBytes)
        $snapshot | Should Match "Client\.DebugMenuOnLThumb true"
        $snapshot | Should Match "Server\.Level Levels/SP_04"
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--gameplay_dump_game_image=x.bin") |
            Should Be $true
    }

    It "passes survey options with the native overlay" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_04 -GpuBackend d3d12 -NativeRenderMode overlay -Survey `
            -SurveyTarget "-175,508,476" -SurveyTargetLabel "walls"

        ($global:bfbc2LauncherTest.LaunchArguments -contains "--bfbc2_survey=true") |
            Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains `
            "--bfbc2_survey_target=-175,508,476") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -match '^--bfbc2_survey_output_dir=') |
            Should Not BeNullOrEmpty
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--auto_skip_mission_intro=true") |
            Should Be $true
    }

    It "rejects survey options without the overlay or without -Survey" {
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -Level SP_04 -Survey } |
            Should Throw "-Survey requires -NativeRenderMode overlay."
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -Level SP_04 -GpuBackend d3d12 -NativeRenderMode overlay -SurveyTarget "1,2,3" } |
            Should Throw "-SurveyTarget and -SurveyTargetLabel require -Survey."
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
    }

    It "warns when scalar denormal flushing is explicitly enabled" {
        Mock Write-Warning {}
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -FlushScalarDenormals

        ($global:bfbc2LauncherTest.LaunchArguments -contains "--ppc_scalar_flush_denormals=true") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-ppc_scalar_flush_denormals") | Should Be $false
        Assert-MockCalled Write-Warning -Times 1 -Exactly -ParameterFilter {
            $Message -match "known to break mission-2 squad navigation"
        }
    }

    It "can sample friendly positions without enabling the order probes" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -TraceFriendlyPositions

        ($global:bfbc2LauncherTest.LaunchArguments -contains "--friendly_position_trace=true") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--friendly_order_trace=true") | Should Be $false
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-friendly_order_trace") | Should Be $true
    }

    It "preserves full order tracing when both friendly trace switches are used" {
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_02 -TraceFriendlyOrders -TraceFriendlyPositions

        ($global:bfbc2LauncherTest.LaunchArguments -contains "--friendly_order_trace=true") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--friendly_position_trace=true") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-friendly_order_trace") | Should Be $false
    }

    It "can preserve the intro and create settings when none exist" {
        Remove-Item -LiteralPath $script:sourceSettings
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_01 -KeepIntro

        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-auto_skip_mission_intro") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--auto_skip_mission_intro=true") | Should Be $false
        Test-Path -LiteralPath $script:sourceSettings | Should Be $false
        Test-Path -LiteralPath $global:bfbc2LauncherTest.SettingsDirectory | Should Be $false
    }

    It "warns and preserves the intro for an unsupported level" {
        Mock Write-Warning {}
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
            -Level SP_01

        ($global:bfbc2LauncherTest.LaunchArguments -contains "--no-auto_skip_mission_intro") | Should Be $true
        ($global:bfbc2LauncherTest.LaunchArguments -contains "--auto_skip_mission_intro=true") | Should Be $false
        Assert-MockCalled Write-Warning -Times 1 -Exactly -ParameterFilter {
            $Message -match "only verified for SP_02"
        }
    }

    It "rejects a settings file containing null bytes before launching" {
        [System.IO.File]::WriteAllBytes($script:sourceSettings, [byte[]](65, 0, 66))
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable } |
            Should Throw "contains null bytes"
        $global:bfbc2LauncherTest.LaunchArguments.Count | Should Be 0
        [Convert]::ToBase64String([System.IO.File]::ReadAllBytes($script:sourceSettings)) |
            Should Be ([Convert]::ToBase64String([byte[]](65, 0, 66)))
    }

    It "cleans its settings snapshot when process creation fails" {
        $global:bfbc2LauncherTest.LaunchFailure = $true
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable } |
            Should Throw "mock launch failure"
        Test-Path -LiteralPath $global:bfbc2LauncherTest.SettingsDirectory | Should Be $false
        [Convert]::ToBase64String([System.IO.File]::ReadAllBytes($script:sourceSettings)) |
            Should Be ([Convert]::ToBase64String($script:originalBytes))
    }

    It "leaves a modified snapshot in place for inspection" {
        $global:bfbc2LauncherTest.AlterSnapshot = $true
        & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable
        Test-Path -LiteralPath (Join-Path $global:bfbc2LauncherTest.SettingsDirectory "XenonGameSettings.cfg") |
            Should Be $true
    }

    It "terminates only the launched process on timeout and cleans up" {
        $global:bfbc2LauncherTest.Timeout = $true
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable `
              -TimeoutSeconds 1 } | Should Throw "timed out"
        Assert-MockCalled Stop-Process -Times 1 -Exactly -Scope It
        Test-Path -LiteralPath $global:bfbc2LauncherTest.SettingsDirectory | Should Be $false
    }

    It "reports a nonzero process exit and cleans up" {
        $global:bfbc2LauncherTest.ProcessExitCode = 1
        { & $launcher -GameDataRoot $script:gameRoot -ExecutablePath $script:executable } |
            Should Throw "code 1"
        Test-Path -LiteralPath $global:bfbc2LauncherTest.SettingsDirectory | Should Be $false
    }
}
