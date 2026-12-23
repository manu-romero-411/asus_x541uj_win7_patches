# 08 — What the original driver does, and what was taken from it

Source: static analysis of `AsusPTPFilter_x64.sys` 11.0.0.14 and of the Windows 10 input
stack, in [asus-ptp-filter.md](research/asus-ptp-filter.md) and
[windows-10-touchpad.md](research/windows-10-touchpad.md). One millimetre is 31 pad
units.

| | Original | Here | |
|---|---|---|---|
| Final report missing | contact released by its own state machine | lifted after 120 ms of silence, dated at the last report | **taken in v67** |
| Right button zone | position of the contact kept until it lifts | position in the report itself; with two fingers, the lower one | **taken in v67** |
| Grab window | 450 ms | 450 ms | same |
| Pointer gain | 1.0, left to Windows | 0.65 | profile |
| Smoothing | none | 40 % | profile (25 %) |
| Scroll direction | classic | natural | profile |
| Tap, longest | 500 ms | 320 ms | profile |
| Double tap | 500 ms, 5 mm | 600 ms, 9.7 mm | profile |
| Tap hold | 96 ms | 150 ms | profile |
| Grab starts at | 1.5 mm | 3.5 mm | profile |
| Palm delay | 175 ms | 1200 ms | profile (250 ms) |
| Scroll step | 20 units per report | 60 units per notch | not comparable: Windows 7 scrolls in notches |
| Dead zone | 1.5 mm, for its gesture logic; the pointer gets the raw position | 2 units, only against tremor | not taken |
| Acceleration curve | that of Windows | that of Windows | nothing to do: relative packets already go through it |

"Profile" means `release/windows10-profile.reg`. The defaults come from logs of this
pad and from using it: 1.5 mm is what a soft click slides, and palms reappeared up to
1.8 s apart.

The dead zone that an early patch took from the original was left out on purpose. It was
applied to every movement and not only to the first one, so the pointer would have advanced
in jumps of more than 20 pixels.
