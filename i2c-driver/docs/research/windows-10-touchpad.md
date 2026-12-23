# The Windows 10 precision touchpad engine

Static analysis of build 19045.6456 (22H2): `ninput.dll` for gestures, `win32kbase.sys` and
`win32kfull.sys` for the pointer and the settings. Values are the compiled defaults.

## Pointer speed

`CursorSpeed` goes from 1 to 20, 10 by default, and becomes a factor in 8.8 fixed point
(`win32kbase` `0x1C000D2E4`), the same for a mouse:

| Setting | Factor |
|---|---|
| 1, 2 | 8 v / 256 |
| 3 to 10 | 32 (v − 2) / 256, so 10 is 1.0 |
| 11 to 20 | 64 (v − 6) / 256, so 20 is 3.5 |

### Acceleration

The curve behind "Enhance pointer precision", speed of the device in, speed of the pointer
out, in 16.16 fixed point. Identical in XP, 7 and 10:

| `SmoothMouseXCurve` | 0 | 0.43 | 1.25 | 3.86 | 40 |
|---|---|---|---|---|---|
| `SmoothMouseYCurve` | 0 | 1.37 | 5.30 | 24.3 | 568 |

Straight lines between points, extended past the last one. `win32kbase` carries the X points
at file offset `0x24DA00` and the Y points already scaled by 100/128 at `0x24D9E0`. Mouse
packets on Windows 7 go through this same curve when the option is on, so a driver must
not apply it again.

Two internal settings, `0x266` and `0x267`, let a device have curves of its own.
`HonorMouseAccelSetting` is 0: a precision touchpad ignores the mouse setting.

With the option off, the classic parameters apply: `MouseSpeed` 1, `MouseThreshold1` 6,
`MouseThreshold2` 10.

## Gestures

| | Default |
|---|---|
| Tap: largest movement | 270 himetric, 2.7 mm. `HKLM\Software\Microsoft\Wisp\Touch`, `TapThreshold`, 270 to 500 |
| Tap: longest | 500 ms |
| Double tap | 500 ms, about 5 mm |
| Drag delay | 450 ms |
| Press and hold: start and maximum delay | 96 ms, 96 ms |
| Right click zone | 50 % of the width, 25 % of the height |
| Scroll direction | 0, classic |
| Fling | speed × 0.9 per step, stops at 0.001 |
| Scroll inertia | 0.025, 0.8, 300, 0.5, 0.1, 250000 himetric |

Scrolling has no speed setting. Its step depends on the application: by pixel if its
manifest says `ultraHighResolutionScrollingAware`, otherwise in detents of 40 or 120.
`HKCU\Software\Microsoft\Windows\CurrentVersion\TouchPad\LegacyBehavior` overrides it per
executable.

## Palms

| Key, under `HKLM\Software\Microsoft\Windows NT\CurrentVersion\Windows\Input` | Value | Default |
|---|---|---|
| `DelayZonePalmRejection` | `RejectionEnabled` | 1 |
| | `DelayZonePalmRejectionThresholdMS` | 175 |
| | `DelayZonePalmRejectionExtensionSizeDips` | 250 |
| | `DisableTimeThreshold` | 60000 |
| `EdgePalmRejection` | `HorizEdgeThreshold`, `TopEdgeThreshold` | 1000 |
| | `VertEdgeThreshold` | 530 |

## Power

`hidi2c.sys` sends RESET (`0x01`) and SET_POWER (`0x08`) and needs the `_DSM` of the ACPI
node. `hidclass.sys` manages idle power through PoFx, which starts with Windows 8.
