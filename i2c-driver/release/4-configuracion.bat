@echo off
setlocal enabledelayedexpansion
net session >nul 2>&1
if errorlevel 1 (
    echo EJECUTA ESTE FICHERO COMO ADMINISTRADOR.
    pause
    exit /b 1
)
set KEY=HKLM\SYSTEM\CurrentControlSet\Services\elan1200\Parameters

:menu
cls
echo ==================================================================
echo   ELAN1200 v51 - configuracion del touchpad
echo ==================================================================
echo.
call :leer Sensitivity 65 V_1
call :leer NaturalScroll 1 V_2
call :leer RightZone 50 V_3
call :leer ButtonBand 85 V_4
call :leer TapMinMs 45 V_5
call :leer TapMaxMs 320 V_6
call :leer TapMaxMove 35 V_7
call :leer DoubleTapMs 600 V_8
call :leer DoubleTapArea 300 V_9
call :leer DragWindowMs 450 V_d
call :leer DragStartMove 46 V_m
call :leer ButtonSlop 60 V_b
call :leer Smooth 40 V_s
call :leer MaxStep 400 V_v
call :leer PalmSize 110 V_p
call :leer PalmHoldMs 1200 V_h
call :leer TopGuard 15 V_t
call :leer TypingGuardMs 200 V_g
call :leer Inertia 1 V_i
echo.
echo   Sensibilidad del puntero               %V_1%
echo   Desplazamiento natural                 %V_2%
echo   Corte horizontal del boton             %V_3%
echo   Banda inferior del boton               %V_4%
echo   Toque: duracion minima                 %V_5%
echo   Toque: duracion maxima                 %V_6%
echo   Toque: tolerancia de movimiento        %V_7%
echo   Doble toque: ventana de tiempo (ms)    %V_8%
echo   Doble toque: area (unidades)           %V_9%
echo   Arrastre: ventana para agarrar (ms)    %V_d%
echo   Arrastre: distancia para agarrar       %V_m%
echo   Boton fisico: deriva ignorada          %V_b%
echo   Suavizado del puntero (0-90)           %V_s%
echo   Tope de movimiento por informe         %V_v%
echo   Tamano de palma (0 = apagado)          %V_p%
echo   Palma: tiempo de pestillo (ms)         %V_h%
echo   Banda superior ignorada (%)            %V_t%
echo   Guardia de tecleo (ms)                 %V_g%
echo   Inercia del scroll                     %V_i%
echo.
echo   Todo se aplica solo en un par de segundos, sin reiniciar.
echo.
echo   1) Sensibilidad del puntero
echo   2) Desplazamiento natural
echo   3) Corte horizontal del boton
echo   4) Banda inferior del boton
echo   5) Toque: duracion minima
echo   6) Toque: duracion maxima
echo   7) Toque: tolerancia de movimiento
echo   8) Doble toque: ventana de tiempo (ms)
echo   9) Doble toque: area (unidades)
echo   d) Arrastre: ventana para agarrar (ms)
echo   m) Arrastre: distancia para agarrar
echo   b) Boton fisico: deriva ignorada
echo   s) Suavizado del puntero (0-90)
echo   v) Tope de movimiento por informe
echo   p) Tamano de palma (0 = apagado)
echo   h) Palma: tiempo de pestillo (ms)
echo   t) Banda superior ignorada (%)
echo   g) Guardia de tecleo (ms)
echo   i) Inercia del scroll
echo   0) Salir
echo.
set OP=
set /p OP=Opcion: 
if /i "%OP%"=="1" goto set_Sensitivity
if /i "%OP%"=="2" goto set_NaturalScroll
if /i "%OP%"=="3" goto set_RightZone
if /i "%OP%"=="4" goto set_ButtonBand
if /i "%OP%"=="5" goto set_TapMinMs
if /i "%OP%"=="6" goto set_TapMaxMs
if /i "%OP%"=="7" goto set_TapMaxMove
if /i "%OP%"=="8" goto set_DoubleTapMs
if /i "%OP%"=="9" goto set_DoubleTapArea
if /i "%OP%"=="d" goto set_DragWindowMs
if /i "%OP%"=="m" goto set_DragStartMove
if /i "%OP%"=="b" goto set_ButtonSlop
if /i "%OP%"=="s" goto set_Smooth
if /i "%OP%"=="v" goto set_MaxStep
if /i "%OP%"=="p" goto set_PalmSize
if /i "%OP%"=="h" goto set_PalmHoldMs
if /i "%OP%"=="t" goto set_TopGuard
if /i "%OP%"=="g" goto set_TypingGuardMs
if /i "%OP%"=="i" goto set_Inertia
if "%OP%"=="0" goto fin
goto menu

:leer
set VAL=%~2
for /f "tokens=3" %%A in ('reg query "%KEY%" /v %~1 2^>nul ^| findstr /i "%~1"') do set VAL=%%A
set %~3=!VAL!
goto :eof

:set_Sensitivity
echo.
echo   Sensibilidad del puntero. Ahora: %V_1%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v Sensitivity /t REG_DWORD /d %VAL% /f
goto :hecho

:set_NaturalScroll
echo.
echo   Desplazamiento natural. Ahora: %V_2%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v NaturalScroll /t REG_DWORD /d %VAL% /f
goto :hecho

:set_RightZone
echo.
echo   Corte horizontal del boton. Ahora: %V_3%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v RightZone /t REG_DWORD /d %VAL% /f
goto :hecho

:set_ButtonBand
echo.
echo   Banda inferior del boton. Ahora: %V_4%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v ButtonBand /t REG_DWORD /d %VAL% /f
goto :hecho

:set_TapMinMs
echo.
echo   Toque: duracion minima. Ahora: %V_5%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v TapMinMs /t REG_DWORD /d %VAL% /f
goto :hecho

:set_TapMaxMs
echo.
echo   Toque: duracion maxima. Ahora: %V_6%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v TapMaxMs /t REG_DWORD /d %VAL% /f
goto :hecho

:set_TapMaxMove
echo.
echo   Toque: tolerancia de movimiento. Ahora: %V_7%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v TapMaxMove /t REG_DWORD /d %VAL% /f
goto :hecho

:set_DoubleTapMs
echo.
echo   Doble toque: ventana de tiempo (ms). Ahora: %V_8%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v DoubleTapMs /t REG_DWORD /d %VAL% /f
goto :hecho

:set_DoubleTapArea
echo.
echo   Doble toque: area (unidades). Ahora: %V_9%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v DoubleTapArea /t REG_DWORD /d %VAL% /f
goto :hecho

:set_DragWindowMs
echo.
echo   Arrastre: ventana para agarrar (ms). Ahora: %V_d%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v DragWindowMs /t REG_DWORD /d %VAL% /f
goto :hecho

:set_DragStartMove
echo.
echo   Arrastre: distancia para agarrar. Ahora: %V_m%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v DragStartMove /t REG_DWORD /d %VAL% /f
goto :hecho

:set_ButtonSlop
echo.
echo   Boton fisico: deriva ignorada. Ahora: %V_b%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v ButtonSlop /t REG_DWORD /d %VAL% /f
goto :hecho

:set_Smooth
echo.
echo   Suavizado del puntero (0-90). Ahora: %V_s%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v Smooth /t REG_DWORD /d %VAL% /f
goto :hecho

:set_MaxStep
echo.
echo   Tope de movimiento por informe. Ahora: %V_v%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v MaxStep /t REG_DWORD /d %VAL% /f
goto :hecho

:set_PalmSize
echo.
echo   Tamano de palma (0 = apagado). Ahora: %V_p%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v PalmSize /t REG_DWORD /d %VAL% /f
goto :hecho

:set_PalmHoldMs
echo.
echo   Palma: tiempo de pestillo (ms). Ahora: %V_h%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v PalmHoldMs /t REG_DWORD /d %VAL% /f
goto :hecho

:set_TopGuard
echo.
echo   Banda superior ignorada (%). Ahora: %V_t%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v TopGuard /t REG_DWORD /d %VAL% /f
goto :hecho

:set_TypingGuardMs
echo.
echo   Guardia de tecleo (ms). Ahora: %V_g%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v TypingGuardMs /t REG_DWORD /d %VAL% /f
goto :hecho

:set_Inertia
echo.
echo   Inercia del scroll. Ahora: %V_i%
set VAL=
set /p VAL=Valor: 
if "%VAL%"=="" goto menu
reg add "%KEY%" /v Inertia /t REG_DWORD /d %VAL% /f
goto :hecho

:hecho
echo.
echo   Aplicado en un par de segundos.
timeout /t 2 /nobreak >nul
pause
goto menu

:fin
endlocal
