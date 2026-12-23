# AsusPTPFilter 11.0.0.14

Static analysis of `AsusPTPFilter_x64.sys`, the filter ASUS ships for this pad on Windows
10. Addresses are virtual, image base `0x140000000`. One millimetre is 31 pad units
(3200 units over about 103 mm).

## What it is

A WDM filter on top of the HID stack, without KMDF. It receives the reports of the pad,
rewrites some of them and hands them back to the Windows 10 precision touchpad engine
through a callback of the lower stack (`0x14000E568`). **It never sends mouse events and
never talks to the pad about gestures.**

| Injected report | Tag | Size | Built at |
|---|---|---|---|
| normal contacts | `0x109` | 544 bytes, 34 per contact | `0x1400081C4` |
| two-finger gesture | `0x102` | 34 bytes | `0x1400072BC` |
| state, on power changes | `0x10B` | 20 bytes | `0x14000EB28` |

## Pointer speed

Not its business. With one finger, X and Y are copied unchanged from the report of the pad
to the injected one (`0x1400082F1`): no gain, no smoothing, no limit. The speed on Windows
10 is raw position × the engine × the acceleration curve, see
[windows-10-touchpad.md](windows-10-touchpad.md). The ×7 gain of `RATIO_1` belongs to the
three-finger gesture alone.

## Settings

`HKLM\SYSTEM\CurrentControlSet\Services\AsusPTPDrv\Parameters\AlgoParameters`, REG_DWORD,
in four families read by index until the first one missing: `FLAG_%d`, `RATIO_%d`,
`MINIMETER_%d` (tenths of a millimetre) and `PHYSICAL_%d`. A value of 999999 means "not
set". Reader at `0x14000D100`, mapping at `0x140007EE4`.

| Value | Factory | If missing | Meaning |
|---|---|---|---|
| `FLAG_0` | 1 | 0 | three-finger gesture |
| `FLAG_1`, `FLAG_4` | 1 | 0 | two-finger branches |
| `FLAG_2` | 1 | 0 | movement in the pre-processing step |
| `FLAG_5` | 0 | 0 | palm rejection by size, with `MINIMETER_8` |
| `RATIO_0` | 4 | 4 | speed-up ratio; nothing reads it |
| `RATIO_1` | 7 | 2 | three-finger gain |
| `RATIO_2..5` | 5, 5, 12, 0 | 5, 5, 12, 0 | speed-up area, % of each side |
| `RATIO_6..9` | 10, 10, 10, 0 | 10, 10, 5, 0 | borders without taps, % of each side |
| `RATIO_10..13` | 10, 10, 16, 0 | same | second area, % of each side |
| `RATIO_14..16` | 300, 100, 450 | 100 each | tap, short delay and drag windows, ms |
| `MINIMETER_0` | 15 | 6 | movement threshold, 1.5 mm |
| `MINIMETER_1` | 100 | 100 | speed-up limit, 10 mm |
| `MINIMETER_2` | 6 | 6 | tap threshold |
| `MINIMETER_3` | 50 | 40 | border of the square area, 5 mm |
| `MINIMETER_4..9` | 4, 4, 6, 28, 10, 4 | 6, 4, 6, 6, 10, 3 | size and speed bands |
| `MINIMETER_10..13` | 10, 15, 20, 24 | 10, 15, 20, 25 | bands that pick the time window |

## Contacts

* A contact is released by the data of the report: tip switch clear, or a jump in position
  larger than a limit taken from the pad information (`0x140009E80`). There is no timeout.
  It can afford that because `hidi2c.sys` reads on interrupt and misses nothing.
* Its last position is kept until then. The precision touchpad specification asks for it: a
  report with the tip clear repeats the last position.
* Movement below 1.5 mm is noise **for the gesture logic**. The pointer does not wait for it.
* The direction of a gesture is an integer `atan2` in 16 slices of 22.5°; most gesture code
  only accepts the vertical ones.

## Taps

Decided when the contact lifts (`0x140009CDA`), always as the left button. The right button
is the job of Windows.

1. Near the borders, if the squared distance from landing is below 6 × 31 = 186, that is,
   13.6 units or 0.44 mm.
2. Depending on the pad mode, if less than 500 ms have passed since its last event.

## Two fingers

Valid if the contacts span less than 35 % of the width and 25 % of the height
(`0x140008973`). The filter then replaces them with two synthetic fingers, 200 units apart
around the centre, and moves them 20 units per report in the direction of the gesture,
starting over 100 units from the border when they reach it (`0x14000746E`). Windows sees a
clean two-finger pan and turns it into scrolling.

## Three fingers

For vertical movement and during the first 50 reports of it, the reported position advances
seven times as fast as the finger, within the pad (`0x140008572`).

## Power

`ExRegisterCallback` on `\Callback\PowerState`, handler at `0x14000F768`. It only acts when
the first argument is 4, `PO_CB_LID_SWITCH_STATE`: event 14 with the lid closed, 15 with it
open, followed by `KeStallExecutionProcessor(50)`, 50 microseconds. It forwards power
requests untouched. Suspend and resume are the business of the Intel Serial IO driver
below it, which owns the controller. See [07](../07-suspend-resume.md).

## Package

* The installer refuses Windows 7 (`check_os.exe`), the binary does not: every import exists
  there and it checks for version 6.1.
* It would have nothing to attach to: it filters `HID\ELAN1200&COL02`, which `hidi2c.sys`
  creates.
