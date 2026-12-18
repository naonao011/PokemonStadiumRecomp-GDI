@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_gdi.ps1" %*
pause
