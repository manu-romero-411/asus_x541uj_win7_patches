@echo off
setlocal
net session >nul 2>&1
if errorlevel 1 (
    echo EJECUTA ESTE FICHERO COMO ADMINISTRADOR.
    pause
    exit /b 1
)
echo Parando y volviendo a arrancar ...
sc stop elan1200 >nul 2>&1
timeout /t 2 /nobreak >nul
sc start elan1200
echo Codigo: %errorlevel%
sc query elan1200 | findstr /i "ESTADO STATE"
echo.
echo Mueve el dedo por el touchpad unos segundos.
timeout /t 8 /nobreak
echo.
pause
