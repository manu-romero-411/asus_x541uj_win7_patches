@echo off
setlocal
title ELAN1200 v64 - la version con log
net session >nul 2>&1
if errorlevel 1 (
    echo EJECUTA ESTE FICHERO COMO ADMINISTRADOR.
    pause
    exit /b 1
)
cd /d "%~dp0"

echo ==================================================================
echo   ELAN1200 v64 - version CON LOG ^(elan1200-diag.sys^)
echo ==================================================================
echo.
echo   Abre DebugView como administrador, Capture -^> Capture Kernel,
echo   y comprueba que esta capturando. Luego vuelve aqui.
echo.
echo   En el log tiene que salir:  restart: pci has ...  y  ***** v64
echo.
pause
echo.
echo 1) Parando el anterior ...
sc stop elan1200 >nul 2>&1
timeout /t 2 /nobreak >nul
sc delete elan1200 >nul 2>&1
timeout /t 2 /nobreak >nul
echo 2) Copiando el .sys con log ...
copy /y elan1200-diag.sys "%SystemRoot%\System32\drivers\elan1200.sys" >nul
if errorlevel 1 (
    echo    no he podido copiar: reinicia y repite.
    pause
    exit /b 1
)
echo    hecho.
echo 3) Servicio de arranque del sistema ...
sc create elan1200 type= kernel start= system error= normal binPath= "\SystemRoot\System32\drivers\elan1200.sys" DisplayName= "ELAN1200 I2C Touchpad" >nul
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v Start /t REG_DWORD /d 1 /f >nul
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v LegacyMode /t REG_DWORD /d 1 /f >nul
sc start elan1200 >nul 2>&1
echo    hecho.
echo 4) Paquete del dueno ...
if exist elanown.inf pnputil -i -a elanown.inf >nul 2>&1
echo    hecho.
echo.
echo ==================================================================
echo   REINICIA AHORA. Es la unica forma de que el dueno se ate al
echo   8086:9d61 y de que el driver llegue antes al bloque.
echo ==================================================================
echo.
echo   Tras reiniciar: abre DebugView y no toques el touchpad 30 s.
echo.
sc query elan1200 | findstr /i "STATE ESTADO"
echo.
pause
exit /b 0
