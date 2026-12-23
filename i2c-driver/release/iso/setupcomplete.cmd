@echo off
rem setupcomplete.cmd - lo que falta para que el driver, ya metido en la imagen
rem con DISM, pueda cargar. Ver "En una ISO" en LEEME.txt.
rem
rem   sources\$OEM$\$$\Setup\Scripts\setupcomplete.cmd    <- este fichero
rem   sources\$OEM$\$$\Setup\Scripts\elan1200.cer

certutil -addstore -f Root "%~dp0elan1200.cer" >nul 2>&1
certutil -addstore -f TrustedPublisher "%~dp0elan1200.cer" >nul 2>&1
bcdedit /set testsigning on >nul 2>&1
