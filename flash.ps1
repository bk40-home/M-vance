# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Kris (bk40-home)
<#
.SYNOPSIS
  JT-80x0 (formerly M-vance): build the firmware and flash the FM-1, build the web simulator, rebuild the factory bank, or serve the
  sim - from one script (Windows). Run with no arguments for an interactive menu; pass switches to skip it.

.DESCRIPTION
  Run  .\flash.ps1  with no arguments and pick from a menu. Or drive it directly:
    -Build firmware (default)  WSL unit tests (only the groups whose files changed since they last passed:
                               tests/run_unit_changed.sh), WSL `sh build-base.sh` (on fm1-base, the open compiler) ->
                               app\build\jt80x0.fwsc, install over USB-MIDI.
    -Build sim                 WSL `sh sim/build.sh` -> docs\sim (WebAssembly). Needs Emscripten (emsdk) in WSL.
    -Build all                 the firmware flow, then the simulator.
    -Build dock                the fm1-dock module (dock/): build\JT80X0.dock, to deploy from fm1-dock's console.
                               Needs an fm1-dock checkout in WSL (FM1_DOCK, default ~/fm1-dock: cloned the first time)
                               and the same JieLi toolchain (JIELI_TOOLCHAIN) as the firmware.
    -Serve                     after a sim build (or on its own), serve docs\ on http://localhost:<ServePort>.
    -Bank <file.syx>           rebuild the factory bank first (make_bank --from-device); the path is repo-relative,
                               or a full Windows path (quotes from Explorer's "Copy as path" are fine).
    -SkipTests / -NoInstall    as before.
    -ForceTests                run every unit test even when nothing changed since they last passed (menu T).
    -Defs "<-D...>"            build the firmware with these defines, e.g. a trial of the build switches
                               in firmware/src/mv_build.h. The unit tests run as normal; the next build without -Defs
                               is the normal firmware again.
    -Jieli                     the same firmware with JieLi's compiler, to compare.
    -Dinghy                    the build on Dinghy instead (`sh build.sh`: what v4.9 and before were, and the SMK-37 is).
    -InstallOnly               no build: install the package already built (it also finishes an interrupted install).
    -Trial                     the fm1-dock module's cuts on the standalone firmware, on Dinghy (menu 8):
                               -Defs "-DMV_DEBUG=0 -DMV_XFER=0 -DMV_DLY_MS=900u"

  WSL builds this folder in place (/mnt/c/...) through a login shell, so JIELI_TOOLCHAIN / AC79_SDK (firmware)
  and the emsdk env (sim) set in your WSL profile are used.
  Once, on Windows:   py -m pip install mido python-rtmidi
  Once, in WSL (sim): install emsdk, then add  source ~/emsdk/emsdk_env.sh  to your ~/.bashrc

.EXAMPLE
  .\flash.ps1                                   menu
  .\flash.ps1 -Build sim -Serve                 build the simulator and serve it
  .\flash.ps1 -Build all -Serve                 firmware (tests+build+flash), then sim, then serve
  .\flash.ps1 -Bank mvance-bank-renamed.syx     rebuild the factory bank first, then build + flash
  .\flash.ps1 -InstallOnly                      flash what is built already
  .\flash.ps1 -Trial                            the dock module's cuts: build + flash (.\flash.ps1 puts it back)
  .\flash.ps1 -Build dock                       the fm1-dock module -> build\JT80X0.dock
  .\flash.ps1 -Defs "-DMV_DLY_MS=900u" -SkipTests   any defines: build + flash
  .\flash.ps1 -Board smk37 -Model elite        SMK-37 Elite: test, build, flash (-Model pro or mke too)
#>
param(
    [ValidateSet('firmware','sim','all','dock')]
    [string]$Build = 'firmware',
    [switch]$SkipTests,
    [switch]$ForceTests,
    [switch]$NoInstall,
    [string]$Bank = "",
    [switch]$Serve,
    [int]$ServePort = 8001,   # 8001 = M-vance, 8000 = M-Vsynth2 (as C:\GitHub\serve-sime.ps1), so both can run at once
    [string]$Port = "",
    [switch]$NoPause,
    [string]$Defs = "",
    [switch]$Trial,
    [switch]$Jieli,
    [switch]$Dinghy,
    [switch]$InstallOnly,
    [ValidateSet('fm1','smk37')]
    [string]$Board = 'fm1',
    [ValidateSet('pro','elite','mke')]
    [string]$Model = 'pro'
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot

function Finish([int]$code, [string]$msg) {
    if ($code -eq 0) { Write-Host "`n$msg" -ForegroundColor Green } else { Write-Host "`n$msg" -ForegroundColor Red }
    if (-not $NoPause) { Read-Host "Press Enter to close" | Out-Null }
    exit $code
}

function Invoke-Wsl([string]$what, [string]$cmd) {
    Write-Host "`n== $what (WSL: $cmd)" -ForegroundColor Cyan
    & wsl.exe --cd "$root" -e bash -lc "$cmd" | Out-Host
    return $LASTEXITCODE
}

if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { Finish 1 "wsl.exe not found: install WSL first." }

# the dock module's cuts on the standalone firmware (firmware/src/mv_build.h; Kris 12 Nov): no DEBUG page, no SysEx
# transfer, the delay lines 900 ms
$TrialDefs = "-DMV_DEBUG=0 -DMV_XFER=0 -DMV_DLY_MS=900u"
if ($Trial) { $Defs = $TrialDefs; $Dinghy = $true }

# what to run, as plain flags (set from the menu, or from the switches above)
$doTests = $false; $doFirmware = $false; $doInstall = $false; $doSim = $false; $doServe = $false; $bankFile = $Bank
$doDock = $false; $doBuild = $true

if ($PSBoundParameters.Count -eq 0) {
    # ---- interactive menu (no arguments were given) ----
    Write-Host ""
    Write-Host "  JT-80x0" -ForegroundColor Yellow
    Write-Host "  1  Firmware: test (if changed), build, flash the FM-1   (default)"
    Write-Host "  T  Firmware: ALL tests (even unchanged), build, flash the FM-1"
    Write-Host "  F  Firmware: build, flash the FM-1, no tests (quick)"
    Write-Host "  2  Firmware: test and build only (no flash)"
    Write-Host "  3  Simulator: build (docs\sim)"
    Write-Host "  4  Simulator: build and serve"
    Write-Host "  5  Everything: firmware flash + simulator + serve"
    Write-Host "  6  Rebuild factory bank from a .syx, then firmware flash"
    Write-Host "  7  Serve docs only (no build)"
    Write-Host "  8  Firmware TRIAL: the dock module's cuts ($TrialDefs), flash"
    Write-Host "  S  SMK-37 Elite: test, build, flash the SMK-37 (build\jt80x0-smk37-elite.fwsc)"
    Write-Host "  I  Install only: the firmware already built (also after an interrupted install)"
    Write-Host "  9  fm1-dock module: test, build build\JT80X0.dock (deploy it from fm1-dock's console)"
    Write-Host "  Q  Quit"
    $choice = Read-Host "Choose [1]"
    if ([string]::IsNullOrWhiteSpace($choice)) { $choice = "1" }
    switch ($choice.ToUpper()) {
        "1" { $doTests = $true; $doFirmware = $true; $doInstall = $true }
        "F" { $doFirmware = $true; $doInstall = $true }   # (as -SkipTests: Kris 21 Nov)
        "T" { $ForceTests = $true; $doTests = $true; $doFirmware = $true; $doInstall = $true }   # (as -ForceTests: Kris 13 Dec)
        "2" { $doTests = $true; $doFirmware = $true }
        "3" { $doSim = $true }
        "4" { $doSim = $true; $doServe = $true }
        "5" { $doTests = $true; $doFirmware = $true; $doInstall = $true; $doSim = $true; $doServe = $true }
        "6" { $bankFile = Read-Host "Factory bank .syx (full path, or relative to the repo)"
              if ([string]::IsNullOrWhiteSpace($bankFile)) { Finish 1 "No bank file given." }
              $doTests = $true; $doFirmware = $true; $doInstall = $true }
        "7" { $doServe = $true }
        "8" { $Defs = $TrialDefs; $Dinghy = $true; $doTests = $true; $doFirmware = $true; $doInstall = $true }
        "9" { $doTests = $true; $doDock = $true }
        "I" { $doFirmware = $true; $doInstall = $true; $doBuild = $false }
        "S" { $Board = 'smk37'; $Model = 'elite'; $doTests = $true; $doFirmware = $true; $doInstall = $true }
        "Q" { Finish 0 "Nothing to do." }
        default { Finish 1 "Unknown choice '$choice'." }
    }
} else {
    # ---- driven by switches ----
    $doFirmware = $Build -in @('firmware','all')
    $doSim      = $Build -in @('sim','all')
    $doDock     = $Build -eq 'dock'
    $doBuild    = -not $InstallOnly
    $doTests    = ($doFirmware -or $doDock) -and $doBuild -and -not $SkipTests   # (the dock's tests: the next line used to undo them)
    $doInstall  = $doFirmware -and -not $NoInstall
    $doServe    = [bool]$Serve
}

# the package name follows the board (build.py: jt80x0-smk37.fwsc, jt80x0-smk37-elite.fwsc for model elite)
$pkgName = if ($Board -eq 'smk37') { if ($Model -eq 'pro') { "jt80x0-smk37.fwsc" } else { "jt80x0-smk37-$Model.fwsc" } } else { "jt80x0.fwsc" }
if ($Jieli -and ($Dinghy -or $Board -eq 'smk37')) { Finish 1 "-Jieli is for the fm1-base build: the one on Dinghy always has JieLi's compiler." }
if ($Board -eq 'smk37') { $Dinghy = $true }      # (the SMK-37 stays on Dinghy)
$pkg = Join-Path $root $(if ($Dinghy) { "build\$pkgName" } else { "app\build\$pkgName" })
$installer = if ($Dinghy) { "tools\fm1_install.py" } else { "base\tools\fm1_install.py" }

# ---- the defines for the firmware build (-Defs / -Trial / menu 8). Only what a -D list needs is allowed, so the line
# reaches bash as typed: it goes in single quotes, which Windows PowerShell passes to wsl.exe unchanged (the double
# quotes of a typed  bash -lc '...DINGHY_DEFS="..."...'  are what it strips, so the defines never arrived)
$Defs = $Defs.Trim()
if ($Defs -and $Defs -notmatch '^[-A-Za-z0-9_=. ]+$') { Finish 1 "-Defs: only -D options (letters, digits, _ = . - and spaces): '$Defs'" }
$boardArgs = if ($Board -eq 'smk37') { "--board smk37 --model $Model " } else { "" }
$buildCmd = if ($Dinghy) { "sh build.sh $boardArgs" } elseif ($Jieli) { "FM1B_TOOLCHAIN=jieli sh build-base.sh" } else { "sh build-base.sh" }
if ($Defs) { $buildCmd = $(if ($Dinghy) { "DINGHY_DEFS" } else { "MV_DEFS" }) + "='$Defs' " + $buildCmd }
if ($Defs -and $doFirmware) { Write-Host "`nFirmware build with: $Defs   (run .\flash.ps1 again without it for the normal firmware)" -ForegroundColor Yellow }

# ---- the bank file (-Bank / menu 6; Kris 21 Nov): repo-relative, or a full Windows path (typed, pasted, or dragged in
# from Explorer, quotes and all). Checked here, then handed to WSL as a path it can read: repo-relative when the file is
# inside the repo, else /mnt/<drive>/... A ' in the path is refused (the WSL command puts the path in single quotes).
function Resolve-BankFile([string]$p) {
    $p = $p.Trim().Trim('"').Trim("'").Trim()
    if (-not $p) { Finish 1 "No bank file given." }
    $full = if ([System.IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $root $p }
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) { Finish 1 "Bank file not found: $full" }
    $full = (Resolve-Path -LiteralPath $full).ProviderPath
    if ($full.Contains("'")) { Finish 1 "Bank file: a path with ' in it can't be passed to WSL. Rename it: $full" }
    $rootFull = (Resolve-Path -LiteralPath $root).ProviderPath.TrimEnd('\') + '\'
    if ($full.StartsWith($rootFull, [System.StringComparison]::OrdinalIgnoreCase)) {
        return $full.Substring($rootFull.Length).Replace('\', '/')
    }
    if ($full -match '^([A-Za-z]):\\(.*)$') { return "/mnt/$($Matches[1].ToLower())/$($Matches[2].Replace('\', '/'))" }
    Finish 1 "Bank file: only a file on a drive letter can be passed to WSL: $full"
}

# ---- 0. rebuild the factory bank first (optional): make_bank --from-device <file.syx>
if ($bankFile) {
    $bankFile = Resolve-BankFile $bankFile
    $rc = Invoke-Wsl "bank" "python3 tools/make_bank.py --from-device '$bankFile'"
    if ($rc -ne 0) { Finish $rc "Bank rebuild FAILED (exit $rc): nothing else built." }
}

# ---- 1. unit tests (the host C compiler is needed for them; the device build is not)
if ($doTests) {
    $rc = Invoke-Wsl "unit tests" "command -v cc >/dev/null || { echo 'no cc in WSL: sudo apt install build-essential (or skip tests)'; exit 1; }; $(if ($ForceTests) { 'FORCE=1 ' })sh tests/run_unit_changed.sh"
    if ($rc -ne 0) { Finish $rc "Unit tests FAILED (exit $rc): nothing built or installed." }
}

# ---- 2. firmware build (+ flash over USB-MIDI)
if ($doFirmware) {
    if ($doBuild) {
        $before = if (Test-Path $pkg) { (Get-Item $pkg).LastWriteTime } else { [datetime]::MinValue }
        $rc = Invoke-Wsl "build" $buildCmd
        if ($rc -ne 0) { Finish $rc "Build FAILED (exit $rc): nothing installed." }
        if (-not (Test-Path $pkg) -or (Get-Item $pkg).LastWriteTime -le $before) {
            Finish 1 "Build reported success but $pkg was not rewritten: not installing an old package."
        }
    } elseif (-not (Test-Path $pkg)) { Finish 1 "No package at ${pkg}: build it first." }
    Write-Host ("Package: {0} ({1:N0} bytes, {2})" -f $pkg, (Get-Item $pkg).Length, (Get-Item $pkg).LastWriteTime)

    if ($doInstall) {
        # install with Windows Python (USB-MIDI: WSL cannot see the FM-1's MIDI port, so this runs on Windows)
        $py = Get-Command py.exe -ErrorAction SilentlyContinue
        if ($py) { $pyArgs = @("-3") } else { $py = Get-Command python.exe -ErrorAction SilentlyContinue; $pyArgs = @() }
        if (-not $py) { Finish 1 "No Windows Python found. Install it, then: py -m pip install mido python-rtmidi" }
        $inst = @((Join-Path $root $installer), $pkg, "--yes")
        if ($Port) { $inst += @("--port", $Port) }
        Write-Host "`n== install (Windows: $($py.Name) $installer)" -ForegroundColor Cyan
        & $py.Source @pyArgs @inst
        $rc = $LASTEXITCODE
        $hint = @{
            0   = "Installed and identity checked: JT-80x0 is running."
            1   = "Install cancelled or failed."
            2   = "Bad arguments or package, or mido / python-rtmidi missing: py -m pip install mido python-rtmidi"
            3   = "FM-1 not found. Is it plugged in and on? Close anything holding its MIDI port (bank.html in Chrome, a DAW): Windows MIDI ports are exclusive."
            4   = "Connection lost during the install. Run again (option I / -InstallOnly): an interrupted install is finished by the next one."
            5   = "Timeout: the loader or the restart never came. Run again; if the FM-1 stays black, hold OCT- at power-on (USB rescue)."
            6   = "Wrong model or another identity after the install (or the FM-1 is in another firmware's update mode)."
            130 = "Interrupted. If the FM-1 is in update mode, run the install again to finish it."
        }
        $msg = $hint[$rc]; if (-not $msg) { $msg = "Install ended with exit $rc." }
        if ($rc -ne 0) { Finish $rc $msg }        # firmware flash failed: stop (don't go on to the sim)
        Write-Host "`n$msg" -ForegroundColor Green
        if ($Dinghy -and $Board -ne 'smk37') { Write-Host "This is the build on Dinghy. .\flash.ps1 (menu 1) puts the normal firmware back." -ForegroundColor Yellow }
        if ($Defs) { Write-Host "This is a TRIAL build ($Defs). .\flash.ps1 (menu 1) puts the normal firmware back." -ForegroundColor Yellow }
    } else {
        Write-Host "`nFirmware built: $pkg" -ForegroundColor Green
    }
}

# ---- 2b. the fm1-dock module (dock/): fm1-dock's tools/hbmod.py builds it from this folder in place. No double
# quotes in the WSL line (Windows PowerShell would strip them): the paths have no spaces
if ($doDock) {
    $dockPkg = Join-Path $root "build\JT80X0.dock"
    $before = if (Test-Path $dockPkg) { (Get-Item $dockPkg).LastWriteTime } else { [datetime]::MinValue }
    # (JIELI_TOOLCHAIN: build.sh's default, ~/.jieli/toolchain, when the profile does not set it: fm1-dock's
    # build.py has none of its own)
    $rc = Invoke-Wsl "fm1-dock module" ('export JIELI_TOOLCHAIN=${JIELI_TOOLCHAIN:-$HOME/.jieli/toolchain}; ' +
        'R=$PWD; D=${FM1_DOCK:-$HOME/fm1-dock}; ' +
        '[ -d $D/tools ] || git clone --depth 1 https://github.com/joakimeriksson/fm1-dock $D || exit 1; ' +
        'cd $D && python3 tools/hbmod.py $R/dock && mkdir -p $R/build && cp build/modules/dock.dock $R/build/JT80X0.dock')
    if ($rc -ne 0) { Finish $rc "fm1-dock module build FAILED (exit $rc)." }
    if (-not (Test-Path $dockPkg) -or (Get-Item $dockPkg).LastWriteTime -le $before) {
        Finish 1 "The module build reported success but $dockPkg was not rewritten."
    }
    Write-Host ("`nModule: {0} ({1:N0} bytes). Deploy it from https://joakimeriksson.github.io/fm1-dock/#console (Chrome / Edge)" -f $dockPkg, (Get-Item $dockPkg).Length) -ForegroundColor Green
}

# ---- 3. simulator build (WebAssembly into docs\sim)
if ($doSim) {
    $rc = Invoke-Wsl "simulator" "[ -f ~/emsdk/emsdk_env.sh ] && . ~/emsdk/emsdk_env.sh >/dev/null 2>&1; command -v emcc >/dev/null || { echo 'no emcc in WSL: install emsdk and source ~/emsdk/emsdk_env.sh'; exit 1; }; sh sim/build.sh"
    if ($rc -ne 0) { Finish $rc "Simulator build FAILED (exit $rc)." }
    Write-Host "`nSimulator built -> docs\sim" -ForegroundColor Green
}

# ---- 4. serve docs\ for the simulator / bank editor (blocks until Ctrl-C)
if ($doServe) {
    Write-Host "`n== serve  http://localhost:$ServePort/sim/   (bank editor: /sim/bank/editor.html)   Ctrl-C to stop" -ForegroundColor Cyan
    Invoke-Wsl "serve" "python3 -m http.server --directory docs $ServePort" | Out-Null
    Finish 0 "Server stopped."
}

Finish 0 "Done."
