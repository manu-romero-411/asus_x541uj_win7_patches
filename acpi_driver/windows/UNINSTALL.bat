@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0acpi-install.ps1" uninstall
pause
