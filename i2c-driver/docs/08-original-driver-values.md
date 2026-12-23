# 08 — What the original driver does, and what was taken from it

Source: static analysis of `AsusPTPFilter_x64.sys` 11.0.0.14 and of the Windows 10 input
stack, in [asus-ptp-filter.md](research/asus-ptp-filter.md) and
[windows-10-touchpad.md](research/windows-10-touchpad.md). One millimetre is 31 pad
units.

| | Original | Here | |
|---|---|---|---|
| Final report missing | contact released by its own state machine | lifted after 120 ms of silence, dated at the last report | **taken in v67** |
| Right button zone | position of the contact kept until it lifts | position in the report itself; with two fingers, the lower one | **taken in v67** |
| Holding still grabs after | 450 ms | 450 ms | same, since v72 |
| Pointer gain | 1.0, left to Windows | 0.5 | profile |
| Smoothing | none | 10 % | profile |
| Scroll direction | classic | natural | profile |
| Tap, longest | 500 ms | 320 ms | profile |
| Second touch may drag within | 500 ms, 5 mm | 250 ms, 5 mm | profile |
| Tap hold | 96 ms | 150 ms | profile |
| Grab starts at | 1.5 mm | 3.5 mm | profile |
| Palm delay | 175 ms | 1200 ms | profile (250 ms) |
| Scroll step | 20 units per report | 60 units per notch | not comparable: Windows 7 scrolls in notches |
| Dead zone | 1.5 mm, for its gesture logic; the pointer gets the raw position | 2 units, only against tremor | not taken |
| Acceleration curve | that of Windows | none: the installer turns it off | see below |

"Profile" means `release/windows10-profile.reg`. The defaults come from logs of this
pad and from using it: 1.5 mm is what a soft click slides, and palms reappeared up to
1.8 s apart.

The pointer is at half a pixel per unit, 10 % smoothing and no acceleration since v70.
With 40 % the pointer kept gliding after the finger had stopped. Relative packets go
through the acceleration curve of Windows if "Enhance pointer precision" is on, so the
driver must never add one of its own.

The dead zone that an early patch took from the original was left out on purpose. It was
applied to every movement and not only to the first one, so the pointer would have advanced
in jumps of more than 20 pixels.
