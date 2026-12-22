@echo off
setlocal
net session >nul 2>&1
if errorlevel 1 (
    echo EJECUTA ESTE FICHERO COMO ADMINISTRADOR.
    pause
    exit /b 1
)
echo Quitando el arranque automatico ...
schtasks /delete /f /tn "ELAN1200" >nul 2>&1
echo Parando y quitando el servicio elan1200 ...
sc stop elan1200 >nul 2>&1
sc delete elan1200 >nul 2>&1
reg delete "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /f >nul 2>&1
del /f "%SystemRoot%\System32\drivers\elan1200.sys" 2>nul
echo.
echo Hecho. El certificado se queda instalado, que no molesta:
echo si quieres quitarlo, en certlm.msc esta como "ELAN1200 Test".
echo.
pause
