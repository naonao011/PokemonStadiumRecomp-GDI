@echo off
rem Run from an "x64 Native Tools Command Prompt for VS 2022".
cd /d "%~dp0"
cl /nologo /std:c++20 /O2 /EHsc /utf-8 gdi_demo.cpp ..\..\src\main\soft\soft_rdp.cpp user32.lib gdi32.lib /Fe:gdi_demo.exe
if errorlevel 1 exit /b 1
gdi_demo.exe
