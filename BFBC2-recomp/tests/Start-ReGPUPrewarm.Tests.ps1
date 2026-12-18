$launcher = Join-Path (Split-Path -Parent $PSScriptRoot) "scripts\Start-ReGPUPrewarm.ps1"

Describe "Start-ReGPUPrewarm" {
    BeforeEach {
        $script:gameRoot = Join-Path $TestDrive ([guid]::NewGuid().ToString("N"))
        $script:levelsRoot = Join-Path $script:gameRoot "dist\xenon\levels"
        foreach ($level in @("sp_02", "mp_001", "sp_common", "without_database")) {
            $directory = Join-Path $script:levelsRoot $level
            New-Item -ItemType Directory -Path $directory -Force | Out-Null
            if ($level -ne "without_database") {
                [System.IO.File]::WriteAllBytes(
                    (Join-Path $directory "level-00.fbrb"),
                    [byte[]]@(1)
                )
            }
        }
    }

    It "defaults to the requested SP_02 package" {
        $levels = @(& $launcher -GameDataRoot $script:gameRoot -ListOnly)
        $levels.Count | Should Be 1
        $levels[0] | Should Be "sp_02"
    }

    It "lists every playable package and excludes shared packages" {
        $levels = @(& $launcher -GameDataRoot $script:gameRoot -AllLevels -ListOnly)
        $levels.Count | Should Be 2
        $levels[0] | Should Be "mp_001"
        $levels[1] | Should Be "sp_02"
        ($levels -contains "sp_common") | Should Be $false
        ($levels -contains "without_database") | Should Be $false
    }

    It "accepts case-insensitive single-level selection" {
        $levels = @(
            & $launcher -GameDataRoot $script:gameRoot -Level MP_001 -ListOnly
        )
        $levels.Count | Should Be 1
        $levels[0] | Should Be "mp_001"
    }

    It "enables balanced shader cache optimization by default" {
        $output = & $launcher -GameDataRoot $script:gameRoot -ListOnly -Verbose 4>&1 |
            Out-String
        $output | Should Match "ReGPU shader cache profile: balanced"
    }

    It "supports maximum optimization and an explicit opt-out" {
        $maximum = & $launcher -GameDataRoot $script:gameRoot -ListOnly `
            -ShaderCacheOptimization Maximum -Verbose 4>&1 | Out-String
        $maximum | Should Match "ReGPU shader cache profile: maximum"

        $off = & $launcher -GameDataRoot $script:gameRoot -ListOnly `
            -OptimizeShaderCache:$false -Verbose 4>&1 | Out-String
        $off | Should Match "ReGPU shader cache profile: off"
    }

    It "reserves cache profile, group, and prune switches for the launcher" {
        foreach ($entry in @(
            "REGPU_SHADER_CACHE_PROFILE=off",
            "REGPU_SHADER_CACHE_GROUP=other",
            "REGPU_SHADER_CACHE_PRUNE=1"
        )) {
            {
                & $launcher -GameDataRoot $script:gameRoot -ListOnly `
                    -ReGPUSwitch $entry
            } | Should Throw "cannot be used for shader prewarm"
        }
    }

    It "rejects maximum mode when cache optimization is disabled" {
        {
            & $launcher -GameDataRoot $script:gameRoot -ListOnly `
                -OptimizeShaderCache:$false -ShaderCacheOptimization Maximum
        } | Should Throw "cannot be used when -OptimizeShaderCache is false"
    }

    It "rejects missing and shared level packages" {
        { & $launcher -GameDataRoot $script:gameRoot -Level SP_09 -ListOnly } |
            Should Throw "does not have a unique level-00.fbrb"
        { & $launcher -GameDataRoot $script:gameRoot -Level SP_COMMON -ListOnly } |
            Should Throw "shared package"
    }

    It "rejects a game root without level packages" {
        $emptyRoot = Join-Path $TestDrive "empty"
        New-Item -ItemType Directory -Path $emptyRoot -Force | Out-Null
        { & $launcher -GameDataRoot $emptyRoot -ListOnly } |
            Should Throw "level packages were not found"
    }
}
