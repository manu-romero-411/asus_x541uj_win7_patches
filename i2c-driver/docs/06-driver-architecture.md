# 06 — Driver architecture

One driver, `elan1200.sys`, installed on the I²C controller and declared as a mouse:

```
win32k (raw input)
   |
mouclass.sys        upper filter of every device of class Mouse
   |                - hands over MouseClassServiceCallback
   |                - power policy owner: asks for D3 and D0
elan1200.sys        function driver of PCI\VEN_8086&DEV_9D61&SUBSYS_18D01043
   |                - DesignWare master, HID over I2C, gestures
acpi.sys            runs _PS0 / _PS3 of \_SB.PCI0.I2C1
   |
pci.sys             BAR, config space
```

## Why on the controller and not on the pad

Windows 7 has no I²C bus driver for this chip, so a driver on the ACPI node of the pad
would have no way to reach it. The PCI function is there, it has resources, and nothing
else claims it.

The node does appear, as `ACPI\ELAN1200\1`, but only since `elan1200.sys` starts the
controller: `acpi.sys` announces the children of a device once it is running. It needs no
driver, and `elan1200-pad.inf` says so to Windows with a
[null driver](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/installing-a-null-driver).
Without it the node stays in Device Manager as "drivers not installed", code 28.

## Why class Mouse

Everything the driver needs from Windows comes with that one line of the INF:

| Needed | Up to v66 | Now |
|---|---|---|
| A way into the pointer | sweep every driver in memory, or a hard-coded offset into one build of `mouclass.sys` | `IOCTL_INTERNAL_MOUSE_CONNECT`, the documented contract |
| Starting with Windows | a scheduled task running `sc start` | Plug and Play |
| The BAR | ports `0xCF8`/`0xCFC`, racing with `pci.sys` | `IRP_MN_START_DEVICE` |
| Power after a sleep | clock jumps, D3hot cycles, a second driver | `mouclass.sys` asks for D0, see [07](07-suspend-resume.md) |

A HID minidriver would be the textbook answer, but Windows 7 has no precision touchpad
support: `hidclass.sys` would expose a digitizer that nothing consumes, and gestures
would still have to be turned into mouse packets here.

## Files

| File | Contents |
|---|---|
| `elan1200.c` | PnP, power, mouclass connection, worker thread, polling |
| `dwi2c.c` | DesignWare master, HID over I²C commands |
| `touch.c` | touch reports in, mouse packets out. No hardware |
| `settings.c` | the registry values, in one table |
| `elan1200.inf` | installation |
| `elan1200-pad.inf` | a name for the ACPI node of the pad, without a driver |

## Who touches the hardware

The poll DPC, every 10 ms, and the worker thread. Never both: the worker takes `HwLock`
and stops the DPC before it does anything. v66 did not, and wrote the touchpad mode in
the middle of the DPC's reads; the "1358 byte" data register of log 45 was most likely
that.

`ElanBringUp` is the only way up. Cold start, resume and a pad that stopped answering
all go through it, and it is retried for as long as it takes.

## Polling and not the interrupt

The pad's interrupt is GSI 109, a line of the ACPI node, not of the PCI function. Windows
7 does not assign it to this device, so the pad is read every 10 ms, which is also its
report rate. Each read is 16 bytes at 107 kHz: about 1.4 ms of a DPC.

The rhythm matters as much as the rate. The pad keeps only its newest scan, and kernel
timers expire on clock ticks, 15.6 ms apart unless somebody asks for more. Up to v67 a
10 ms timer therefore read the pad at 64 Hz: some polls got one scan of movement and some
two, and a steady finger moved the pointer in steps of 8, 11, 8, 11. Since v68 the driver
asks for a 5 ms tick while it is polling, and counts each poll from the start of the
previous one.

## From the finger to the pointer

```
position -> tremor (2 units) -> gain -> backlog -> smoothing -> whole pixels -> mouse
```

Nothing is dropped on the way: what a stage does not pass on now, it keeps. Up to v67
steps of one or two units were thrown away and the smoothing rounded each report down, so
the pointer covered half the distance at 6 mm/s and none below 3 mm/s.

A press of the button ends the clicking of that touch. What is left of it after the button
is released looks exactly like a tap, and used to add a second click.

While the button is down one finger presses and any other points, however far apart they
are and however flat the thumb is. The rules against resting hands (second finger more
than half a pad away, palm size) come back when the finger that pressed has lifted.

## Tap and drag

A tap presses the button as soon as the finger lifts, and lets go `TapHoldMs` later, 200
ms. What a touch does if it lands in that time, within 5 mm of the tap:

| The next touch | Windows gets |
|---|---|
| lifts before 450 ms and 2 mm | the button up, and down again: one more click in the same place |
| moves 2 mm, or stays down 450 ms | nothing: the button is already down, and now it is a drag |

Windows and its programs count the presses, so this is enough for triple clicks, and for a
drag that selects by letters, words or paragraphs after one, two or three taps.

Any other touch lets go of the button and moves the pointer. So does the one after a tap
that slid 1 mm: two short strokes in a row are not a tap and a drag. Up to v72 the limits
were 600 ms and 1 cm, and clicking something and moving on dragged it.

The pointer starts from where it was. Those 2 mm are dropped: up to v74 they were 3.5, and
came out all at once.

## Scrolling

Two fingers turn a wheel one notch every 60 units, the vertical one (`MOUSE_WHEEL`) or the
horizontal one (`MOUSE_HWHEEL`, since Vista). The first notch decides which, and it does
not change until the fingers lift.

## Known limits

* One report per poll. With two fingers the pad sends two reports per scan, so scrolling
  is sampled at 50 Hz.
* No precision touchpad: three-finger gestures and per-pixel scrolling need Windows 8.
* There is no "ignore the pad while typing" any more. v66 had the code, but it compared
  `DEVICE_OBJECT.Size` with the size of the bare structure, so it could never match and
  the hook was never installed. A proper one is a keyboard filter driver.
