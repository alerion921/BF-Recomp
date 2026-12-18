$RepoRoot = Split-Path -Parent $PSScriptRoot
$TestExecutable = Join-Path $RepoRoot 'out\build\win-amd64-debug\bfbc2_shared_memory_test.exe'
$IsWindowsHost = [Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT

Describe 'Physical memory watch failures' {
    It 'terminates with an explicit error if host page protection fails' -Skip:(-not $IsWindowsHost) {
        if (-not (Test-Path -LiteralPath $TestExecutable -PathType Leaf)) {
            throw "Build bfbc2_shared_memory_test before running this test: $TestExecutable"
        }

        $stdout = Join-Path $TestDrive 'watch-failure.stdout.txt'
        $stderr = Join-Path $TestDrive 'watch-failure.stderr.txt'
        $process = Start-Process -FilePath $TestExecutable `
            -ArgumentList '--exercise-watch-protection-failure' `
            -NoNewWindow -PassThru `
            -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        try {
            if (-not $process.WaitForExit(20000)) {
                throw 'The physical memory watch failure test timed out.'
            }
            $process.ExitCode | Should Be 3
            Get-Content -LiteralPath $stdout -Raw |
                Should Match '\[FATAL\] PhysicalHeap: failed to change watch protection'
        } finally {
            $process.Refresh()
            if (-not $process.HasExited) {
                Stop-Process -Id $process.Id
                $process.WaitForExit()
            }
        }
    }
}
