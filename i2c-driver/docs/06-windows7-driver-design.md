# 06 — Windows 7 driver design

## Why a driver is needed at all

Windows 7 has none of the HID-over-I²C stack:

```
Windows 8+ : hidi2c.sys -> SpbCx.sys -> GPIO (GpioClx) -> I²C controller driver
Windows 7  : (nothing)
```

`hidi2c.sys` cannot be copied over: it is a KMDF driver that requires `SpbCx.sys`,
`GpioClx.sys`, the resource hub and a newer KMDF. The `ACPI\ELAN1200` node enumerates in
Windows 7 with no HID child, so `AsusPTPFilter.sys` and the ASUS gesture software have
nothing to attach to.

Two facts make the replacement much smaller than expected:

1. The touchpad interrupt is a **plain IO-APIC GSI (109, level, active low)** — no GPIO
   driver, no `GpioClx`.
2. The I²C controller is a **normal PCI function** (`8086:9D61`) with a 4 KB BAR.

So the whole job is: one WDM driver that owns a DesignWare I²C master and speaks
HID-over-I²C to address `0x15`, then registers a HID minidriver.

## Architecture

```
PCI 8086:9D61  (00:15.1)                          ACPI\ELAN1200
      |                                                 |
      |  BAR0 -> DesignWare registers                   |  IRQ 109 (level, active low)
      |                                                 |
      +---------------- elan1200.sys -------------------+
                          |
                          | HidRegisterMinidriver + 356-byte report descriptor
                          v
                     hidclass.sys
                          |
          +---------------+---------------+
          v               v               v
      COL01 Mouse    COL02 TouchPad   COL03 Config
                          |
                  AsusPTPFilter.sys  (precision gestures)
```

Single `.sys` is the simplest layout:

* binds to `ACPI\ELAN1200` (the node already exists in Windows 7);
* obtains the translated interrupt resource from its PnP resources;
* finds the I²C controller by enumerating the `GUID_DEVINTERFACE_...` of
  `PCI\VEN_8086&DEV_9D61`, or by walking up the device tree with
  `IoGetDeviceProperty(DevicePropertyParent...)`, and maps BAR0.

Alternative (two drivers) is cleaner in principle — a "bus" FDO on the PCI function and a
child PDO for the pad — but it doubles the PnP boilerplate. Start with one.

## Components

| Component | Responsibility |
|---|---|
| `DwI2c` | register access, polled write/read/combined transfer, abort handling |
| `HidI2c` | register read/write framing, HID descriptor fetch, `SET_POWER`, `RESET`, input report reads |
| `HidMinidriver` | `HidRegisterMinidriver`, `HidInputReport`, `IOCTL_HID_GET_DEVICE_DESCRIPTOR`, `IOCTL_HID_GET_REPORT_DESCRIPTOR` |
| `Isr/Dpc` | on GSI 109: read the input register, submit the report |
| `Power` | D0 -> power on + reset + re-register; D3 -> `SET_POWER(SLEEP)` |

A HID **minidriver** (the `hidusb.sys` model) is the right choice, not a HID class
driver: `hidclass.sys` then handles collections, `IOCTL_HID_*` and child device creation
(`COL01`, `COL02`, ...), which is exactly what the ASUS filter needs.

## Interrupt strategy

Preferred: `IoConnectInterrupt` with the `CmResourceTypeInterrupt` resource translated
from the ACPI `_CRS`. Level-sensitive, active-low is encoded in the resource flags. The
ISR should acknowledge nothing (there is nothing to ack in the pad) and simply queue a
DPC; the DPC reads the input register and calls `HidInputReport`.

Fallback: if Windows 7 refuses to assign GSI 109 (possible cause of the "Code 12" seen
with unknown devices), use a kernel timer at 100 Hz and read the input register on each
tick. At 400 kHz and 14 bytes per read that is negligible, and 100 Hz is enough for a
pointer. Make it a registry switch.

## Report handling: two modes

The capture shows the pad only sends report **0x04** (absolute, one contact per report);
report 0x01 is never emitted by the firmware. The descriptor nevertheless defines both,
so the driver may synthesise 0x01 as well.

| Mode | Behaviour | Result on Windows 7 |
|---|---|---|
| `Passthrough` (default) | submit 0x04 reports unchanged | `COL02` exists, `AsusPTPFilter.sys` provides precision gestures |
| `MouseEmulation` | convert 0x04 to relative 0x01 reports (delta X/Y, taps, two-finger scroll -> wheel) | `COL01` alone drives the pointer, no PTP, no ASUS software |

`MouseEmulation` is the fast path to a usable touchpad: it needs no ASUS filter and
proves the whole stack (I²C, interrupt, HID registration). Enabling both at once makes the
pointer move twice, so make it a registry value (`EmulateMouse`, default `0` after PTP
works, `1` while developing).

## Milestones

| # | Goal | Pass criterion |
|---|---|---|
| M0 | map BAR0 | `IC_COMP_TYPE` reads `0x44570140` |
| M1 | read the HID descriptor | 30 bytes start with `1e 00 00 01`, `wHIDDescLength == 0x1E` |
| M2 | read the report descriptor | 356 bytes identical to `captures/touchpad-rdesc.hex` |
| M3 | get input reports | interrupt (or polling) counter increases while a finger is on the pad |
| M4 | HID node appears | `HID\ELAN1200&COL01` in device manager, pointer moves |
| M5 | precision touchpad | `COL02` + `AsusPTPFilter.sys` -> gestures |
| M6 | power management | S3 suspend/resume without losing the pad |

M0 is a few lines. M2 is the point where the protocol is proven. M4 is the point where
the laptop becomes usable.

## Risks

| Risk | Mitigation |
|---|---|
| GSI 109 not delivered to a driver | timer polling fallback |
| pad answers garbage to descriptor reads | probe first (see [04](04-i2c-hid-protocol.md#open-question-the-hid-descriptor)); power-cycle with `RESET` |
| firmware needs a vendor command before streaming | compare with `hid-multitouch` behaviour under Linux, capture an ftrace of `i2c_transfer` |
| Windows 7 KMDF version constraints | write a plain WDM driver, or KMDF 1.9 (in-box on Windows 7) |
| bugchecks while developing | test-signing on, kernel debugging over USB/serial, snapshot before each boot |

## Testing environment

* Windows 7 x64 SP1 + KB3033929 + KB3125574, `bcdedit /set testsigning on`
* the patched `acpi.sys` builds already used to boot Windows 7 on this machine
* WDK 7.1 (or WDK 10 targeting Windows 7) and WinDbg over USB
* keep a Linux USB stick around: the same machine is the reference implementation

## References

* HID over I²C Protocol Specification v1.0 — Microsoft
* `drivers/hid/i2c-hid/` and `drivers/i2c/busses/i2c-designware-*` in the Linux kernel
* `drivers/hid/hidusb.c` in the Windows Driver Samples for the minidriver model
