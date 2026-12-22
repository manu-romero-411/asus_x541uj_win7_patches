@echo off
setlocal enabledelayedexpansion
net session >nul 2>&1
if errorlevel 1 (
    echo EJECUTA ESTE FICHERO COMO ADMINISTRADOR.
    pause
    exit /b 1
)
cd /d "%~dp0"
set DEST=%SystemRoot%\System32\drivers\elan1200.sys
set EXPECTED=E61E2D925B2F7C372878C3469CCF1E44E1D22B01700E45C911163B7B532BCDB0

echo ==================================================================
echo   ELAN1200 v60 - arranque
echo ==================================================================
echo.
echo   ESTA es la version CON LOG (elan1200-diag.sys), la de las pruebas.
echo   La de distribucion, sin log, se instala con INSTALAR.bat.
echo.
echo   Abre DebugView como administrador, Capture -^> Capture Kernel,
echo   y comprueba que ya esta capturando. Luego vuelve aqui.
echo.
echo   En el log TIENE que salir esta linea:
echo       ELAN1200: ***** ELAN1200 v60, built ...
echo   Si no sale, el driver que se ha cargado no es este.
echo.
pause

echo.
echo 1) Parando el driver anterior. Se para ANTES de copiar, que era el
echo    fallo de las rondas anteriores: con el driver cargado Windows no deja
echo    sobrescribir el .sys, la copia fallaba y seguia el driver viejo.
sc stop elan1200 >nul 2>&1
timeout /t 2 /nobreak >nul
sc delete elan1200 >nul 2>&1
timeout /t 1 /nobreak >nul

echo 2) Copiando el driver ...
copy /y elan1200-diag.sys "%DEST%" >nul
if errorlevel 1 (
    echo    No he podido copiar el fichero. Reintento en 5 segundos ...
    timeout /t 5 /nobreak >nul
    copy /y elan1200-diag.sys "%DEST%" >nul
    if errorlevel 1 goto fallo
)

echo 3) Comprobando que el fichero copiado es esta version ...
set H=
certutil -hashfile "%DEST%" SHA256 > "%TEMP%\elan1200hash.txt" 2>nul
for /f "skip=1 delims=" %%H in ('type "%TEMP%\elan1200hash.txt"') do (
    if not defined H set H=%%H
)
set H=!H: =!
if /i "!H!"=="%EXPECTED%" (
    echo    Hash correcto. Es la v60.
) else (
    echo    OJO: el hash NO coincide con el de esta carpeta.
    echo    Esperado: %EXPECTED%
    echo    Copiado : !H!
    echo    El driver que se cargue NO sera este. Revisa el antivirus.
    pause
)

echo.
echo 4) Recreando el servicio ...
sc create elan1200 type= kernel start= demand error= normal binPath= "\SystemRoot\System32\drivers\elan1200.sys" DisplayName= "ELAN1200 I2C"
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v Start /t REG_DWORD /d 3 /f >nul
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v LegacyMode /t REG_DWORD /d 1 /f >nul
sc qc elan1200

echo.
echo 5) Dandole dueno al bloque 8086:9d61 ...
if exist elanown.inf goto own_aqui
echo    no esta elanown.inf en esta carpeta: me lo salto.
goto own_hecho
:own_aqui
pnputil -i -a elanown.inf > "%TEMP%\elanown.txt" 2>&1
if errorlevel 1 (
    echo    OJO: Windows no ha aceptado el paquete del dueno:
    type "%TEMP%\elanown.txt"
    echo    El touchpad funcionara como hasta ahora.
) else (
    echo    hecho: el bloque tiene dueno.
)
del "%TEMP%\elanown.txt" >nul 2>&1
:own_hecho
echo.

echo 6) Arrancando ...
sc start elan1200
echo.
echo    Codigo devuelto: %errorlevel%
echo      0     = arrancado y sigue vivo
echo      1058  = arranco y se descargo
echo      1167  = no encontro el controlador
echo      1275  = fallo dentro de DriverEntry
echo.
sc query elan1200 | findstr /i "STATE ESTADO"
echo.
echo ==================================================================
echo   MUEVE EL DEDO POR EL TOUCHPAD 10 SEGUNDOS
echo ==================================================================
timeout /t 10 /nobreak >nul
sc query elan1200 | findstr /i "STATE ESTADO"
echo.
echo   Mira en DebugView la linea "***** ELAN1200 v60".
echo   Si esta, guarda el log (File -^> Save As) y mandalo.
echo.
pause
exit /b 0

:fallo
echo.
echo NO se ha podido copiar el .sys ni al segundo intento.
echo Comprueba que el servicio esta parado:
echo     sc stop elan1200
echo     sc query elan1200
pause
exit /b 1
