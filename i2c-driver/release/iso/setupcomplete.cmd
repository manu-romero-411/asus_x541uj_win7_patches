@echo off
rem setupcomplete.cmd - what a driver already added to the image with DISM still
rem needs before it can load. See "In an ISO" in README.txt.
rem
rem   sources\$OEM$\$$\Setup\Scripts\setupcomplete.cmd    <- this file
rem   sources\$OEM$\$$\Setup\Scripts\elan1200.cer

certutil -addstore -f Root "%~dp0elan1200.cer" >nul 2>&1
certutil -addstore -f TrustedPublisher "%~dp0elan1200.cer" >nul 2>&1
bcdedit /set testsigning on >nul 2>&1
