@echo off
setlocal
title ELAN1200 - estado del dueno del bloque
net session >nul 2>&1
if errorlevel 1 (
    echo EJECUTA ESTE FICHERO COMO ADMINISTRADOR.
    pause
    exit /b 1
)
cd /d "%~dp0"
set OUT=%USERPROFILE%\Desktop\estado-elanown.txt

echo ELAN1200 v61 - estado del dueno del bloque > "%OUT%"
echo fecha: %DATE% %TIME% >> "%OUT%"
echo. >> "%OUT%"

echo --- 1. el fichero del dueno --- >> "%OUT%"
if exist "%SystemRoot%\System32\drivers\elanown.sys" (
    echo esta en System32\drivers\elanown.sys >> "%OUT%"
) else (
    echo NO esta en System32\drivers\elanown.sys >> "%OUT%"
)
dir "%SystemRoot%\System32\drivers\elanown.sys" >> "%OUT%" 2>&1
echo. >> "%OUT%"

echo --- 2. firma del elanown.sys de esta carpeta --- >> "%OUT%"
powershell -NoProfile -Command "$s=Get-AuthenticodeSignature '%~dp0elanown.sys'; Write-Output ('Status: ' + $s.Status); Write-Output ('Signer: ' + $s.SignerCertificate.Subject)" >> "%OUT%" 2>&1
echo. >> "%OUT%"

echo --- 3. arranque y firma de Windows --- >> "%OUT%"
bcdedit /enum {current} >> "%OUT%" 2>&1
echo. >> "%OUT%"

echo --- 4. el dispositivo 8086:9d61 --- >> "%OUT%"
wmic path Win32_PnPEntity where "DeviceID like '%%9D61%%'" get DeviceID,Name,Status,ConfigManagerErrorCode,Service /format:list >> "%OUT%" 2>&1
echo. >> "%OUT%"
echo   (ConfigManagerErrorCode: 0 = bien, 28 = sin driver instalado, 39 = el driver no arranca, 52 = firma) >> "%OUT%"
echo. >> "%OUT%"

echo --- 5. paquetes de driver en la tienda --- >> "%OUT%"
pnputil -e >> "%OUT%" 2>&1
echo. >> "%OUT%"

echo --- 6. servicio del dueno --- >> "%OUT%"
sc query elanown >> "%OUT%" 2>&1
sc qc elanown >> "%OUT%" 2>&1
echo. >> "%OUT%"

echo --- 7. setupapi, ultimas lineas de 9d61 / elanown / firma --- >> "%OUT%"
findstr /i /c:"9d61" /c:"elanown" "%SystemRoot%\INF\setupapi.dev.log" > "%TEMP%\sa.txt" 2>&1
powershell -NoProfile -Command "Get-Content '%TEMP%\sa.txt' -Tail 150" >> "%OUT%" 2>&1
del "%TEMP%\sa.txt" >nul 2>&1
echo. >> "%OUT%"

echo --- 8. instalacion de drivers: ultimos errores --- >> "%OUT%"
findstr /i /c:"error" /c:"no signed" /c:"unsigned" "%SystemRoot%\INF\setupapi.dev.log" > "%TEMP%\se.txt" 2>&1
powershell -NoProfile -Command "Get-Content '%TEMP%\se.txt' -Tail 40" >> "%OUT%" 2>&1
del "%TEMP%\se.txt" >nul 2>&1

echo.
echo   Listo. El informe esta en:
echo       %OUT%
echo.
echo   Abrelo, copia todo y mandalo. No lleva nada personal: rutas, el
echo   dispositivo y el registro de instalacion de Windows.
echo.
pause
exit /b 0
