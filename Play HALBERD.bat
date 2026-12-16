@echo off
rem HALBERD one-click for Windows: double-click this file.
rem The first time it installs what building needs (it asks first), builds
rem HALBERD and starts it; after that it just starts it. See
rem recomp\tools\oneclick\windows.ps1.
title HALBERD
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0recomp\tools\oneclick\windows.ps1"
if errorlevel 1 pause
