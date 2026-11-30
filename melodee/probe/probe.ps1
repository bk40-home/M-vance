<#
SPDX-License-Identifier: GPL-3.0-only
M1 probe (claude/jt80x0-melodee-m1-probe-delivery-2026-11-30.md): host test, build and install PROBE in one go.
  .\probe.ps1            test, build, install on the FM-1
  .\probe.ps1 -NoInstall test and build only
  -NoPause: no "Enter to close" at the end. Everything printed also goes to probe.log beside this script.
WSL builds this folder in place (/mnt/c/...) through a login shell, as flash.ps1 does, with the toolchain at
JIELI_TOOLCHAIN (default ~/.jieli/toolchain). The install runs in Windows Python (WSL has no USB MIDI) through
fm1_modules_win.py in Melodee's 2.0.0-beta.1 tools folder. Close the Melodee editor tab and stop playback first.
#>
param(
    [switch]$NoInstall,
    [string]$Sdk = "C:\GitHub\melodee-module-sdk",
    [string]$Tools = "C:\GitHub\melodee-2.0.0-beta.1\tools",
    [switch]$NoPause
)
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
Start-Transcript -Path (Join-Path $root "probe.log") -Force | Out-Null   # (what it printed, for the delivery notes)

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
$sdkW = "/mnt/" + $Sdk.Substring(0, 1).ToLower() + ($Sdk.Substring(2) -replace '\\', '/')

$rc = Invoke-Wsl "host test" ("cc -std=c11 -O1 -Wall -Wextra -Werror -Wdouble-promotion -DMOD_HOSTED " +
    "-isystem $sdkW test_mprobe.c -o /tmp/test_mprobe && /tmp/test_mprobe")
if ($rc) { Finish $rc "host test failed: nothing built." }

$rc = Invoke-Wsl "build" ('export JIELI_TOOLCHAIN=${JIELI_TOOLCHAIN:-$HOME/.jieli/toolchain}; ' +
    "python3 $sdkW/mod_build.py mprobe.c -o mprobe.mmod && python3 $sdkW/mod_build.py --check mprobe.mmod")
if ($rc) { Finish $rc "build failed." }

if ($NoInstall) { Finish 0 "built: $root\mprobe.mmod (not installed: -NoInstall)." }

$wrapper = Join-Path $Tools "fm1_modules_win.py"
if (-not (Test-Path $wrapper)) { Finish 1 "not found: $wrapper" }
Write-Host "`n== install (Windows: py $wrapper)" -ForegroundColor Cyan
& py $wrapper (Join-Path $root "mprobe.mmod") | Out-Host
if ($LASTEXITCODE) {
    Finish $LASTEXITCODE ("install failed. A timeout on command 84: power-cycle the FM-1 and run .\probe.ps1 again " +
        "(the build is quick).")
}
Finish 0 "PROBE installed. On the FM-1: track 1 > PRESETS > KNOB 4 ENGINE = PROBE; E2 ROOM shows the KB."
