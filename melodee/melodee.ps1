<#
SPDX-License-Identifier: GPL-3.0-only
JT-80x0 as a Melodee synth module (claude/jt80x0-melodee-module-proposal-2026-11-30.md): test, build and install in one go.
  .\melodee.ps1             host tests, build, install on the FM-1
  .\melodee.ps1 -NoInstall  host tests and build only
  -NoTest: no host tests. -NoPause: no "Enter to close" at the end. Everything printed also goes to melodee.log here.
WSL runs melodee/build.sh in place (/mnt/c/...) through a login shell, as flash.ps1 does (JIELI_TOOLCHAIN default
~/.jieli/toolchain; the SDK at ..\..\melodee-module-sdk). The install runs in Windows Python (WSL has no USB MIDI)
through fm1_modules_win.py in Melodee's 2.0.0-beta.1 tools folder. Close the Melodee editor tab and stop playback first;
a timeout on command 84: power-cycle the FM-1 and run this again.
#>
param(
    [switch]$NoInstall,
    [switch]$NoTest,
    [switch]$NoPause,
    [string]$Tools = "C:\GitHub\melodee-2.0.0-beta.1\tools"
)
$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$root = Split-Path $here -Parent
Start-Transcript -Path (Join-Path $here "melodee.log") -Force | Out-Null

function Finish([int]$code, [string]$msg) {
    if ($code) { Write-Host "`n$msg" -ForegroundColor Red } else { Write-Host "`n$msg" -ForegroundColor Green }
    Stop-Transcript | Out-Null
    if (-not $NoPause) { Read-Host "Enter to close" | Out-Null }   # (Run with PowerShell closes the window at exit)
    exit $code
}
function Invoke-Wsl([string]$what, [string]$cmd) {
    Write-Host "`n== $what (WSL: $cmd)" -ForegroundColor Cyan
    & wsl.exe --cd "$root" -e bash -lc "$cmd" | Out-Host
    return $LASTEXITCODE
}

if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { Finish 1 "wsl.exe not found: install WSL first." }
$test = if ($NoTest) { "TEST=0 " } else { "" }
$rc = Invoke-Wsl "test and build" ($test + "sh melodee/build.sh")
if ($rc) { Finish $rc "test or build failed: nothing installed." }
if ($NoInstall) { Finish 0 "built: $here\jt80x0.mmod (not installed: -NoInstall)." }

$wrapper = Join-Path $Tools "fm1_modules_win.py"
if (-not (Test-Path $wrapper)) { Finish 1 "not found: $wrapper" }
Write-Host "`n== install (Windows: py $wrapper)" -ForegroundColor Cyan
& py $wrapper (Join-Path $here "jt80x0.mmod") | Out-Host
if ($LASTEXITCODE) { Finish $LASTEXITCODE "install failed. A timeout on command 84: power-cycle the FM-1 and run .\melodee.ps1 again." }
Finish 0 "JT-80x0 installed. On the FM-1: a track > PRESETS > KNOB 4 ENGINE = JT-80x0."
