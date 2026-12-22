@echo off
setlocal
net session >nul 2>&1
if errorlevel 1 (
    echo EJECUTA ESTE FICHERO COMO ADMINISTRADOR.
    pause
    exit /b 1
)
cd /d "%~dp0"

echo ==================================================================
echo   ELAN1200 v47 - firma y arranque automatico
echo ==================================================================
echo.
echo 1) Instalando el certificado de pruebas como de confianza ...
certutil -addstore -f Root elan1200-test.cer
certutil -addstore -f TrustedPublisher elan1200-test.cer
echo.

echo 2) Estado de la firma del driver ...
powershell -NoProfile -Command "$s = Get-AuthenticodeSignature '%~dp0elan1200.sys'; Write-Host ('   Estado: ' + $s.Status); Write-Host ('   Firmante: ' + $s.SignerCertificate.Subject)"
echo.

echo 3) Programando el arranque con Windows ...
echo    (una tarea del sistema que hace "sc start elan1200" al arrancar;
echo     asi no depende de que nadie ejecute un .bat al entrar)
schtasks /create /f /tn "ELAN1200" /tr "sc start elan1200" /sc onstart /ru SYSTEM /rl HIGHEST
echo.

echo 4) Arrancandolo ahora ...
sc start elan1200 >nul 2>&1
sc query elan1200 | findstr /i "STATE ESTADO"
echo.
echo ==================================================================
echo   PARA QUITARTE EL ARRANQUE RARO DE WINDOWS
echo ==================================================================
echo.
echo   Con el certificado en las tiendas de confianza, Windows 7 x64 deberia
echo   aceptar este driver sin modo de prueba y sin pulsar F8.
echo.
echo   Para probarlo, ejecuta esto y reinicia:
echo.
echo       bcdedit /set testsigning off
echo.
echo   Si al reiniciar el touchpad funciona, ya esta: se acabo el F8.
echo   Si no funciona (o Windows se queja de la firma), vuelve a activarlo:
echo.
echo       bcdedit /set testsigning on
echo.
echo   (o ejecuta 6-modo-prueba.bat, que hace eso mismo)
echo.
echo   Aviso honesto: un certificado de verdad para kernel en Windows 7
echo   exige uno de tipo EV y la firma cruzada de Microsoft, que como
echo   particular no esta al alcance. Lo de arriba es la via realista.
echo.
pause
exit /b 0
