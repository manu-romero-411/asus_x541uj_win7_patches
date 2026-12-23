@echo off
rem INSTALL.bat          normal build
rem INSTALL.bat diag     build with a log (DebugView)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0elan1200.ps1" install %1
pause
