@echo off
setlocal
title ELAN1200 v62 - instalador
net session >nul 2>&1
if errorlevel 1 (
    echo.
    echo   EJECUTA ESTE FICHERO COMO ADMINISTRADOR ^(boton derecho^).
    echo.
    pause
    exit /b 1
)
cd /d "%~dp0"
set SRC=elan1200.sys
set DEST=%SystemRoot%\System32\drivers\elan1200.sys
set DIAG=
if /i "%~1"=="diag" (
    set SRC=elan1200-diag.sys
    set DIAG=1
)

echo ==================================================================
echo   ELAN1200 v62 - instalacion
echo ==================================================================
echo.
echo   Sin comprobaciones de hash: copiar, arrancar y mirar el log.
echo.

if exist "%SRC%" goto fichero_ok
echo   No encuentro %SRC% al lado de este .bat. Descomprime el zip entero.
pause
exit /b 1
:fichero_ok

echo 1) Certificado de pruebas ...
certutil -addstore -f Root elan1200-test.cer >nul 2>&1
certutil -addstore -f TrustedPublisher elan1200-test.cer >nul 2>&1
echo    hecho.
echo.

echo 2) Modo de prueba de Windows ...
bcdedit /set testsigning on >nul 2>&1
if errorlevel 1 (
    echo    no he podido activarlo; si el driver no carga al reiniciar,
    echo    mira el arranque seguro de la BIOS.
) else (
    echo    activado.
)
echo.

echo 3) Parando el driver anterior ...
sc stop elan1200 >nul 2>&1
timeout /t 2 /nobreak >nul
sc delete elan1200 >nul 2>&1
timeout /t 2 /nobreak >nul
echo    hecho.
echo.

echo 4) Copiando %SRC% ...
copy /y "%SRC%" "%DEST%" >nul
if errorlevel 1 (
    echo    no he podido copiar. Reinicia y vuelve a ejecutar esto.
    pause
    exit /b 1
)
echo    hecho.
echo.

echo 5) Creando el servicio y arrancandolo ...
sc create elan1200 type= kernel start= demand error= normal binPath= "\SystemRoot\System32\drivers\elan1200.sys" DisplayName= "ELAN1200 I2C Touchpad" >nul
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v Start /t REG_DWORD /d 3 /f >nul
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v LegacyMode /t REG_DWORD /d 1 /f >nul
sc start elan1200 >nul 2>&1
echo    codigo: %errorlevel%  ^(0 bien, 1058 arranco y se descargo, 577 firma^)
echo.

echo 6) Arranque automatico con Windows ...
schtasks /create /f /tn "ELAN1200" /tr "sc start elan1200" /sc onstart /ru SYSTEM /rl HIGHEST >nul
echo    hecho.
echo.

echo 7) Dandole dueno al bloque 8086:9d61, si se deja ...
if exist elanown.inf (
    pnputil -i -a elanown.inf >nul 2>&1
    powershell -NoProfile -Command "Get-WmiObject Win32_PnPEntity | Where-Object { $_.DeviceID -like '*9D61*' } | Select-Object ConfigManagerErrorCode,Service | Format-List"
    echo    ^(0 con driver, 28 sin el; si sale 28 no pasa nada, el driver
    echo     del touchpad se defiende solo desde la v62^)
) else (
    echo    no esta elanown.inf: me lo salto.
)
echo.

echo ==================================================================
echo   Hecho. Reinicia y prueba el touchpad.
echo ==================================================================
echo.
if defined DIAG (
    echo   Esta es la version CON LOG: abre DebugView como administrador,
    echo   Capture -^> Capture Kernel, y busca "***** ELAN1200 v62".
    echo.
)
echo   Lo que tiene que salir en el log, cada seis segundos:
echo       restart: pci has N device objects, looking for 000f1
echo       restart: telling PnP that device ... is not well
echo       fast: the controller answered after N ms, writing the mode at once
echo       el bloque volvio y el panel acepto el modo.
echo.
pause
exit /b 0
