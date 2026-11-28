@echo off
rem WWHD setup: double-click this, or run it from a terminal with options (see tools\setup\setup.ps1).
rem It runs tools\setup\setup.ps1 with PowerShell, which Windows otherwise blocks for downloaded scripts.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\setup\setup.ps1" %*
exit /b %errorlevel%
