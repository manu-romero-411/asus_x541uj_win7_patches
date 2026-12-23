# 08 — What the original driver does, and what was taken from it

Source: static analysis of `AsusPTPFilter_x64.sys` 11.0.0.14 and of the Windows 10 input
stack, in [`research/`](research/README.md). Section numbers refer to
[VALORES_ORIGINALES_COMPLETOS.md](research/VALORES_ORIGINALES_COMPLETOS.md). One
millimetre is 31 pad units.

| | Original | Here | |
|---|---|---|---|
| Final report missing | contact released by its own state machine (§34) | lifted after 120 ms of silence, dated at the last report | **taken in v67** |
| Right button zone | position of the contact kept until it lifts (§7, §24) | position in the report itself; with two fingers, the lower one | **taken in v67** |
| Grab window | 450 ms (§6) | 450 ms | same |
| Pointer gain | 1.0, left to Windows (§37) | 0.65 | profile |
| Smoothing | none (§37) | 40 % | profile (25 %) |
| Scroll direction | classic (§3.10 of MOTOR_PTP) | natural | profile |
| Tap, longest | 500 ms (§8) | 320 ms | profile |
| Double tap | 500 ms, 5 mm (§8) | 600 ms, 9.7 mm | profile |
| Tap hold | 96 ms (§17) | 150 ms | profile |
| Grab starts at | 1.5 mm (§27) | 3.5 mm | profile |
| Palm delay | 175 ms (§18) | 1200 ms | profile (250 ms) |
| Scroll step | 20 units per report (§27) | 60 units per notch | not comparable: Windows 7 scrolls in notches |
| Dead zone | 1.5 mm, for its gesture logic (§7); the pointer gets the raw position (§37) | 2 units, only against tremor | not taken |
| Acceleration curve | that of Windows (§15, §22) | that of Windows | nothing to do: relative packets already go through it |

"Profile" means `release/perfil-win10.reg`. The defaults stay where they were because
they came from logs of this pad and this user: 1.5 mm is what a soft click slides, and
palms reappeared up to 1.8 s apart.

The dead zone of the `parche-v43` was left out on purpose. It is applied to every
movement and not only to the first one, so at a gain of 0.65 the pointer would advance in
jumps of 30 pixels.
