@echo off
rem SPDX-License-Identifier: GPL-3.0-only
rem Patch Lab in the browser: double-click this. It starts tools/lab/serve.py in WSL (Ubuntu) with the Patch Lab venv,
rem from the M-vance folder, and opens http://localhost:8766. Close this window (or Ctrl+C) to stop it.
rem Once, in WSL: the venv setup at the top of tools/lab/embed.py.
cd /d "%~dp0..\.."
wsl.exe --cd "%CD%" bash -lc "~/venvs/patchlab/bin/python tools/lab/serve.py"
pause
