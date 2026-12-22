@echo off
setlocal
net session >nul 2>&1
if errorlevel 1 (
    echo EJECUTA ESTE FICHERO COMO ADMINISTRADOR.
    pause
    exit /b 1
)
echo Activando el modo de prueba de Windows (queda activado hasta que lo
echo quites, no hace falta pulsar F8 en cada arranque).
echo.
bcdedit /set testsigning on
echo.
echo Hecho. Reinicia para que surta efecto.
echo Para desactivarlo:  bcdedit /set testsigning off
echo.
pause
