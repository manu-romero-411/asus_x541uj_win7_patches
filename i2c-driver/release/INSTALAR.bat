@echo off
setlocal enabledelayedexpansion
title ELAN1200 - instalador
net session >nul 2>&1
if errorlevel 1 (
    echo.
    echo   EJECUTA ESTE FICHERO COMO ADMINISTRADOR ^(boton derecho^).
    echo.
    pause
    exit /b 1
)
cd /d "%~dp0"
set DEST=%SystemRoot%\System32\drivers\elan1200.sys
set EXPECTED=DF2851E7B93AE1AB976E942F40D888D06C78EF288D3C27AF7CCF982AD8A6FC2D
set SOURCE=elan1200.sys

if /i "%~1"=="diag" (
    set SOURCE=elan1200-diag.sys
    set EXPECTED=230FD160567DF51EEB1FBB3DFAD52A4DCCDA56079FF8B79A163AD11A72E2664C
)

echo ==================================================================
echo   ELAN1200 v61 - instalacion
echo ==================================================================
echo.
echo   Este instalador hace seis cosas:
echo     1. mete el certificado de pruebas en las tiendas de confianza
echo     2. activa el modo de prueba de Windows ^(hace falta reiniciar^)
echo     3. copia el driver y comprueba que es este, por hash
echo     4. le da dueno al bloque 8086:9d61, para que Windows no lo apague
echo     5. crea el servicio del touchpad y lo arranca
echo     6. programa el arranque automatico con Windows
echo.

if /i "%PROCESSOR_ARCHITECTURE%"=="AMD64" goto arquitectura_ok
echo   OJO: este Windows no es de 64 bits. Windows 7 x86 no esta soportado.
pause
exit /b 1
:arquitectura_ok

if exist "%SOURCE%" goto fichero_ok
echo   No encuentro %SOURCE% al lado de este .bat. Descomprime el zip entero.
pause
exit /b 1
:fichero_ok

ver | findstr /i "6\.1\." >nul
if errorlevel 1 (
    echo   Aviso: esto esta pensado para Windows 7. Si es otro Windows,
    echo   puede funcionar igual, pero no lo he probado.
    echo.
)

echo 1) Certificado ...
certutil -addstore -f Root elan1200-test.cer >nul
certutil -addstore -f TrustedPublisher elan1200-test.cer >nul
echo    hecho.
echo.

echo 2) Modo de prueba de Windows ...
bcdedit /set testsigning on >nul
if errorlevel 1 (
    echo    No he podido activarlo. Si el equipo tiene arranque seguro, hay
    echo    que desactivarlo en la BIOS. Puedes seguir, pero el driver no
    echo    cargara al reiniciar.
) else (
    echo    activado. Hara falta reiniciar al final.
)
echo.

echo 3) Parando cualquier version anterior ...
sc stop elan1200 >nul 2>&1
timeout /t 2 /nobreak >nul
sc delete elan1200 >nul 2>&1
timeout /t 1 /nobreak >nul
echo    hecho.
echo.

echo 4) Copiando el driver ...
copy /y "%SOURCE%" "%DEST%" >nul
if errorlevel 1 (
    echo    La copia ha fallado. Reintento en 5 segundos ...
    timeout /t 5 /nobreak >nul
    copy /y "%SOURCE%" "%DEST%" >nul
    if errorlevel 1 goto fallo_copia
)

echo 5) Comprobando el hash del fichero copiado ...
set H=
certutil -hashfile "%DEST%" SHA256 > "%TEMP%\elan1200hash.txt" 2>nul
for /f "skip=1 delims=" %%H in ('type "%TEMP%\elan1200hash.txt"') do (
    if not defined H set H=%%H
)
set H=!H: =!
del "%TEMP%\elan1200hash.txt" >nul 2>&1
if /i "!H!"=="%EXPECTED%" goto hash_ok
echo.
echo    OJO: el hash NO coincide.
echo    Esperado: %EXPECTED%
echo    Copiado : !H!
echo    Algo ha tocado el fichero: antivirus, o un driver viejo que sigue
echo    cargado y no dejo sobrescribir. No sigas hasta arreglarlo.
pause
exit /b 1
:hash_ok
echo    correcto.
echo.

echo 6) Dandole dueno al bloque 8086:9d61 ...
echo    Sin dueno, Windows apaga ese bloque a los cien milisegundos y no hay
echo    manera de hablar con el panel. Este paquete es un driver que no hace
echo    nada: solo existir, para que el bloque siga en D0.
if exist elanown.inf goto tiene_own
echo    aviso: no encuentro elanown.inf al lado de este .bat. Me lo salto; el
echo    touchpad funcionara como hasta ahora, sin esta mejora.
goto tras_own
:tiene_own
pnputil -i -a elanown.inf > "%TEMP%\elanown.txt" 2>&1
if errorlevel 1 (
    echo    OJO: Windows no ha aceptado el paquete del dueno. Esto es lo que
    echo    ha dicho:
    type "%TEMP%\elanown.txt"
    echo.
    echo    El driver del touchpad funciona igual, pero el bloque se apagara
    echo    como hasta ahora. Si pasa, manda esta pantalla.
) else (
    echo    hecho. El bloque tiene dueno y Windows ya no lo apaga solo.
)
echo    estado del dispositivo ahora mismo:
wmic path Win32_PnPEntity where "DeviceID like '%%9D61%%'" get ConfigManagerErrorCode,Service /format:list > "%TEMP%\elanownest.txt" 2>&1
findstr /i /c:"ConfigManagerErrorCode" /c:"Service" "%TEMP%\elanownest.txt"
del "%TEMP%\elanownest.txt" >nul 2>&1
echo       0 = con driver y arrancado; 28 = Windows no lo ha instalado;
echo       39 o 52 = instalado pero no deja cargarlo (firma)
del "%TEMP%\elanown.txt" >nul 2>&1
:tras_own
echo.

echo 7) Creando el servicio ...
sc create elan1200 type= kernel start= demand error= normal binPath= "\SystemRoot\System32\drivers\elan1200.sys" DisplayName= "ELAN1200 I2C Touchpad"
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v Start /t REG_DWORD /d 3 /f >nul
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v LegacyMode /t REG_DWORD /d 1 /f >nul
echo    hecho.
echo.

echo 8) Arranque automatico con Windows ...
schtasks /create /f /tn "ELAN1200" /tr "sc start elan1200" /sc onstart /ru SYSTEM /rl HIGHEST >nul
echo    hecho ^(tarea programada ELAN1200^).
echo.

echo 9) Arrancandolo ahora ...
sc start elan1200 >nul 2>&1
set CODE=%errorlevel%
echo    Codigo devuelto: %CODE%
echo      0    = arrancado y sigue vivo
echo      1058 = arranco y se descargo solo
echo      1275 = fallo dentro del driver
echo      577  = Windows no acepta la firma ^(reinicia: el modo de prueba
echo             todavia no esta activo^)
echo.
sc query elan1200 | findstr /i "STATE ESTADO"
echo.
echo ==================================================================
echo   Reinicia el equipo y prueba el touchpad.
echo ==================================================================
echo.
echo   Tras reiniciar, el driver arranca solo. Para ajustar sensibilidad,
echo   desplazamiento o zonas, ejecuta 4-configuracion.bat.
echo.
echo   Si quieres la version que escribe el log de depuracion ^(para
echo   fallos^), ejecuta:  INSTALAR.bat diag
echo.
pause
exit /b 0

:fallo_copia
echo.
echo   NO se ha podido copiar el driver. Comprueba que el servicio esta
echo   parado ^(sc query elan1200^) y vuelve a intentarlo.
pause
exit /b 1
