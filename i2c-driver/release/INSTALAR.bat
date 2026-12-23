@echo off
rem INSTALAR.bat          version normal
rem INSTALAR.bat diag     version con log (DebugView)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0elan1200.ps1" instalar %1
pause
