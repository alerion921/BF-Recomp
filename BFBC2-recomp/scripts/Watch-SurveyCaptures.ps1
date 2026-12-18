[CmdletBinding()]
param(
    # The run log to follow. Without it, waits for the first run-*.log in
    # -LogDirectory created after this script starts.
    [string]$LogPath,

    [string]$LogDirectory = (Join-Path (Split-Path $PSScriptRoot -Parent) "out\runs"),

    # Stop after the bfbc2_recomp process has been gone this long.
    [ValidateRange(1, 600)]
    [int]$ExitGraceSeconds = 5
)

# Follows a survey session log and saves a client-area screenshot of the
# bfbc2_recomp window for every "[Survey] shot capture=N view=V" line, as
# survey-<run>\capture-N-V.png next to the log. The game holds each view on
# screen for about 1.3 seconds after logging it.

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Add-Type -AssemblyName System.Drawing
if (-not ("Bfbc2SurveyWindow" -as [type])) {
    Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Bfbc2SurveyWindow {
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr window, out RECT rect);
  public struct RECT { public int Left, Top, Right, Bottom; }
}
"@
}

function Save-WindowClient {
    param([IntPtr]$Window, [string]$Path)
    $rect = New-Object Bfbc2SurveyWindow+RECT
    if (-not [Bfbc2SurveyWindow]::GetClientRect($Window, [ref]$rect)) {
        return $false
    }
    $width = $rect.Right - $rect.Left
    $height = $rect.Bottom - $rect.Top
    if ($width -le 0 -or $height -le 0) {
        return $false
    }
    $bitmap = New-Object System.Drawing.Bitmap $width, $height
    try {
        $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
        $dc = $graphics.GetHdc()
        # PW_CLIENTONLY | PW_RENDERFULLCONTENT, needed for D3D12 output.
        $ok = [Bfbc2SurveyWindow]::PrintWindow($Window, $dc, 3)
        $graphics.ReleaseHdc($dc)
        $graphics.Dispose()
        if ($ok) {
            $bitmap.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
        }
        return $ok
    } finally {
        $bitmap.Dispose()
    }
}

$started = Get-Date
if (-not $LogPath) {
    Write-Host "Waiting for a new run log in $LogDirectory..."
    while (-not $LogPath) {
        $LogPath = Get-ChildItem -Path $LogDirectory -Filter "run-*.log" -ErrorAction SilentlyContinue |
            Where-Object { $_.CreationTime -ge $started.AddSeconds(-2) } |
            Sort-Object CreationTime | Select-Object -First 1 -ExpandProperty FullName
        if (-not $LogPath) {
            Start-Sleep -Milliseconds 250
        }
    }
}
$runName = [IO.Path]::GetFileNameWithoutExtension($LogPath) -replace "^run-", ""
$outputDirectory = Join-Path (Split-Path $LogPath -Parent) "survey-$runName"
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null
Write-Host "Following $LogPath"
Write-Host "Screenshots go to $outputDirectory"

$pattern = [regex]'\[Survey\] shot capture=(\d+) view=(\w+)'
$stream = [IO.File]::Open($LogPath, [IO.FileMode]::Open, [IO.FileAccess]::Read,
    [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
$reader = New-Object IO.StreamReader($stream)
$goneSince = $null
try {
    while ($true) {
        $line = $reader.ReadLine()
        if ($null -ne $line) {
            $match = $pattern.Match($line)
            if ($match.Success) {
                $process = Get-Process bfbc2_recomp -ErrorAction SilentlyContinue |
                    Where-Object { $_.MainWindowHandle -ne [IntPtr]::Zero } | Select-Object -First 1
                $file = Join-Path $outputDirectory "capture-$($match.Groups[1].Value)-$($match.Groups[2].Value).png"
                if ($process -and (Save-WindowClient -Window $process.MainWindowHandle -Path $file)) {
                    Write-Host "Saved $file"
                } else {
                    Write-Warning "Could not capture the game window for '$line'"
                }
            }
            continue
        }
        if (Get-Process bfbc2_recomp -ErrorAction SilentlyContinue) {
            $goneSince = $null
        } elseif (-not $goneSince) {
            $goneSince = Get-Date
        } elseif (((Get-Date) - $goneSince).TotalSeconds -ge $ExitGraceSeconds) {
            break
        }
        Start-Sleep -Milliseconds 100
    }
} finally {
    $reader.Dispose()
}
