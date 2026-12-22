@echo off
rem ==================================================================
rem  setupcomplete.cmd - para integrar el driver en una ISO de Windows 7
rem
rem  Se ejecuta solo, al final de la instalacion de Windows, antes del
rem  primer inicio de sesion. Con esto el touchpad funciona desde el
rem  primer arranque del sistema ya instalado.
rem
rem  Donde va cada cosa dentro de la ISO (carpeta sources de la ISO):
rem
rem     sources\$OEM$\$$\Setup\Scripts\setupcomplete.cmd   <- este fichero
rem     sources\$OEM$\$$\Setup\Scripts\elan1200\elan1200.sys
rem     sources\$OEM$\$$\Setup\Scripts\elan1200\elan1200-test.cer
rem     sources\$OEM$\$$\Setup\Scripts\elan1200\elanown.sys
rem     sources\$OEM$\$$\Setup\Scripts\elan1200\elanown.inf
rem
rem  Windows copia $$ sobre %SystemRoot%, asi que en el equipo queda en
rem  %SystemRoot%\Setup\Scripts\ y lo ejecuta el mismo.
rem ==================================================================
setlocal
set HERE=%~dp0elan1200

echo [ELAN1200] instalando el touchpad ...

certutil -addstore -f Root "%HERE%\elan1200-test.cer" >nul 2>&1
certutil -addstore -f TrustedPublisher "%HERE%\elan1200-test.cer" >nul 2>&1

rem el modo de prueba tiene que estar activo ANTES del reinicio
bcdedit /set testsigning on >nul 2>&1

copy /y "%HERE%\elan1200.sys" "%SystemRoot%\System32\drivers\elan1200.sys" >nul

sc create elan1200 type= kernel start= demand error= normal binPath= "\SystemRoot\System32\drivers\elan1200.sys" DisplayName= "ELAN1200 I2C Touchpad" >nul
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v Start /t REG_DWORD /d 3 /f >nul
reg add "HKLM\SYSTEM\CurrentControlSet\Services\elan1200" /v LegacyMode /t REG_DWORD /d 1 /f >nul

rem el dueno del bloque 8086:9d61: sin el, Windows lo apaga y no hay panel
if exist "%HERE%\elanown.inf" pnputil -i -a "%HERE%\elanown.inf" >nul 2>&1

schtasks /create /f /tn "ELAN1200" /tr "sc start elan1200" /sc onstart /ru SYSTEM /rl HIGHEST >nul

echo [ELAN1200] hecho. El touchpad arranca en el proximo inicio.
endlocal
