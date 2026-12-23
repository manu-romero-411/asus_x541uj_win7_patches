# Clock sync

Sets the clock of Windows 7 from the Internet as soon as a network connects. For a PC
without a CMOS battery, which goes back to 2019 every time it is unplugged.

Run `INSTALL.bat` as administrator. `UNINSTALL.bat` removes it.

## How it works

A scheduled task runs `clock-sync.ps1` as SYSTEM at boot and on event 10000 of
`Microsoft-Windows-NetworkProfile/Operational`, "network connected". The script asks an
NTP server for the time and calls `SetSystemTime`. The result of the last run is in
`C:\Program Files\clock-sync\last-sync.txt`.

If the clock was off by more than a day it also restarts Explorer, because some tray icons
are not drawn right after such a jump. Open folder windows close.

## Why not the Windows Time service

* It refuses corrections of more than 15 hours (`MaxPosPhaseCorrection`, 54000 seconds).
* With the hardware clock in UTC (`RealTimeIsUniversal`, for a dual boot with Linux) the
  usual advice is to leave it off, because it has been reported to write local time to
  the hardware clock.

## A detail that matters

The triggers of the task have no start date. The Task Scheduler ignores a trigger until
its start date, and the wizard fills in today's: on a PC that wakes up in 2019 such a task
would never run.
