ELAN1200 v76 - touchpad of the ASUS X541UJ / F541UJ on Windows 7 x64
=====================================================================

Install
-------
1. Right click INSTALL.bat, "Run as administrator".
2. Windows warns twice that it cannot verify the publisher: install anyway.
3. Restart if it asks for it.

That is all. There is no service to start and no scheduled task: the touchpad is
one more mouse in Device Manager, and Windows starts it, suspends it and wakes it
with the computer. The "touchpad node" under System devices is the same pad as the
BIOS declares it. It has no driver because it needs none.

The first install also turns off "Enhance pointer precision", because the driver
is tuned without it. It is a setting of your Windows user, so it affects any other
mouse too. To turn it back on: Control Panel, Mouse, Pointer Options. Updating the
driver does not touch it again.

Coming from v66 or earlier there is nothing to uninstall: INSTALL.bat removes the
service, the task and elanown, and keeps the settings.

Taps
----
    one, two, three taps                click, double click, triple click
    one tap, and drag with the next     drags, or selects by letters
    two taps, and drag with the next    selects by words
    three taps, and drag with the next  selects by paragraphs, where there is such a thing

The next touch has to come within 250 ms and 8 mm. If that is too fast, raise "Tap:
wait for the next touch" in CONFIGURE.bat. Links and buttons answer when that time is
over, so the price is a slower click.

Two fingers
-----------
    up and down, left and right         scrolls, in the direction they take first
    a tap                               right click

Not every program of the Windows 7 days knows about the horizontal wheel.

The other files
---------------
    CONFIGURE.bat           speed, scrolling, zones, taps, palm. Applies by itself
    windows10-profile.reg   the values of the original driver, to compare
    STATUS.bat              what Windows thinks of the device
    UNINSTALL.bat           removes everything except test mode and the setting above
    INSTALL.bat diag        (from a console) the build that writes a log

If it does not work
-------------------
STATUS.bat tells the code of the device and what it means.

If the code is 0 and the pointer does not move, install the diag build, open
DebugView as administrator with Capture Kernel, and disable and enable the device.
A good start prints this, in this order:

    ELAN1200: mouclass connected
    ELAN1200: ***** ELAN1200 v76 *****, BAR0 0x...
    ELAN1200: controller up after 0 ms
    ELAN1200: SET_POWER(on) -> 0x00000000
    ELAN1200: pad 04f3:3045 -> 0x00000000
    ELAN1200: feature 0x03 is 05 00 03 03 00 -> 0x00000000
    ELAN1200: v76: touchpad running after 1 attempt(s)

And coming back from sleep, the same from "controller up" on, preceded by:

    ELAN1200: the pad is asleep, letting the block go
    ELAN1200: back in D0

Without "back in D0", Windows has not given the block its power back. With it but
without "touchpad running", it is the pad that does not answer. They are different
problems, and that line tells them apart.

If Windows does not start
-------------------------
Blue screen while starting: F8, "Last Known Good Configuration". If that is not
enough, safe mode will not help either, because it loads mice too: start a Linux
from a USB drive and delete Windows\System32\drivers\elan1200.sys. Windows will
start without the touchpad.

Signature
---------
The certificate is a test one, new in every build, and its key is thrown away.
Windows 7 x64 only accepts it in test mode (the watermark in the corner). Getting
rid of that would take a signature from Microsoft.

In an ISO
---------
With the image mounted (dism /mount-wim), from this folder:

    dism /image:C:\mount /add-driver /driver:elan1200.inf /forceunsigned
    dism /image:C:\mount /add-driver /driver:elan1200-pad.inf /forceunsigned

and iso\setupcomplete.cmd and elan1200.cer in sources\$OEM$\$$\Setup\Scripts\.
The touchpad works from the first restart after the setup.

License
-------
GPL-3.0-or-later (LICENSE.txt). The source code is at
https://github.com/manu-romero-411/asus_x541uj_win7_patches
