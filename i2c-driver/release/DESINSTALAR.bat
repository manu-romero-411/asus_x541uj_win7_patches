@echo off
setlocal
title ELAN1200 - desinstalador
net session >nul 2>&1
if errorlevel 1 (
    echo EJECUTA ESTE FICHERO COMO ADMINISTRADOR.
    pause
    exit /b 1
)
echo ==================================================================
echo   ELAN1200 - desinstalar
echo ==================================================================
echo.
echo 1) Quitando el arranque automatico ...
schtasks /delete /f /tn "ELAN1200" >nul 2>&1
echo 2) Parando y quitando el servicio ...
sc stop elan1200 >nul 2>&1
timeout /t 2 /nobreak >nul
sc delete elan1200 >nul 2>&1
reg delete "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /f >nul 2>&1
echo 3) Borrando el driver ...
del /f "%SystemRoot%\System32\drivers\elan1200.sys" 2>nul
echo 4) Quitando el dueno del bloque 8086:9d61 ...
set OWN_FOUND=
for %%F in ("%SystemRoot%\INF\oem*.inf") do (
    findstr /i /c:"elanown" "%%~fF" >nul 2>&1 && (
        set OWN_FOUND=1
        pnputil -f -d "%%~nxF" >nul 2>&1
        echo    paquete %%~nxF quitado.
    )
)
if not defined OWN_FOUND echo    no habia ninguno instalado.
del /f "%SystemRoot%\System32\drivers\elanown.sys" 2>nul
echo.
echo    hecho. Reinicia para que el bloque se quede otra vez sin dueno.
echo    El touchpad vuelve a estar como estaba: Windows 7 no tiene
echo    driver para el, asi que no habra touchpad hasta que lo reinstales.
echo.
choice /c SN /m "Quieres quitar tambien el certificado de confianza"
if errorlevel 2 goto sin_cert
certutil -delstore Root "ELAN1200 Test" >nul 2>&1
certutil -delstore TrustedPublisher "ELAN1200 Test" >nul 2>&1
echo    certificado quitado.
:sin_cert
echo.
choice /c SN /m "Quieres desactivar el modo de prueba de Windows"
if errorlevel 2 goto sin_modo
bcdedit /set testsigning off >nul 2>&1
echo    modo de prueba desactivado. Se aplica al reiniciar.
:sin_modo
echo.
echo Listo.
pause
