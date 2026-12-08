@echo off
rem SPDX-License-Identifier: GPL-3.0-only
rem factory_wt.bat - make the JT-80x0 factory wavetables from a LOCAL list (Kris 8 Dec 2026, wavetables A2).
rem
rem   factory_wt.bat               tools\wt\local\wt_kept.txt (the editor's Wavetables "Export") is the factory set
rem   factory_wt.bat mylist.txt    another list, kept in tools\wt\local\ (its paths are relative to that folder)
rem   factory_wt.bat off           back to the published defaults, tools\wt\wt.txt
rem
rem The list is copied to tools\wt\local\factory.txt (git-ignored). While that file exists, tools/gen_wt.py and
rem tools/gen_params.py use it instead of tools\wt\wt.txt, so the unit tests and every build make the same set.
rem Then (WSL) firmware\gen\mv_wt.h and mv_params.h are regenerated, and you choose: build + flash, + simulator, or not now.
setlocal
cd /d "%~dp0"
set "LOCAL=tools\wt\local"
set "LIST=%~1"
set "MODE=on"
if /i "%LIST%"=="off" goto off
if "%LIST%"=="" set "LIST=wt_kept.txt"
if not exist "%LOCAL%\%LIST%" (
    echo factory_wt: %LOCAL%\%LIST% not found. Put the list in %LOCAL% - its paths are relative to that folder.
    exit /b 1
)
if /i not "%LIST%"=="factory.txt" copy /y "%LOCAL%\%LIST%" "%LOCAL%\factory.txt" >nul || exit /b 1
echo factory_wt: %LOCAL%\%LIST% is now the factory list.
goto gen

:off
set "MODE=off"
if exist "%LOCAL%\factory.txt" del "%LOCAL%\factory.txt"
echo factory_wt: off - the published defaults, tools\wt\wt.txt, again.

:gen
wsl --cd "%~dp0." bash -lc "python3 tools/gen_wt.py && python3 tools/gen_params.py"
if errorlevel 1 (
    echo factory_wt: generating the tables failed - see above. Nothing was built.
    exit /b 1
)

echo.
echo Build now?   F = firmware: tests, build, flash   A = firmware, then the simulator   N = not now
choice /c FAN /n /m "[F/A/N] "
if errorlevel 3 goto done
if errorlevel 2 (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0flash.ps1" -Build all
    goto done
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0flash.ps1"

:done
echo.
if "%MODE%"=="on" (
    echo Reminder: firmware\gen\mv_wt.h and mv_params.h now hold your local set ^(and docs\sim\mvance.wasm after a
    echo simulator build^). Untick them in GitHub Desktop until the set's licence allows publishing.
    echo factory_wt.bat off puts the published defaults back.
) else (
    echo firmware\gen\mv_wt.h and mv_params.h are the published defaults again.
)
endlocal
