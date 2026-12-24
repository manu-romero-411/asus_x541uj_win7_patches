# ELAN1200 I²C-HID touchpad on Windows 7

A driver for the **ELAN1200** touchpad (`04F3:3045`, I²C HID v1.00) of the ASUS X541UJ /
F541UJ on **Windows 7 x64**, which has nothing of its own for HID over I²C.

One `.sys`, one INF. It installs on the Intel I²C controller the pad hangs from, declares
itself a mouse, and from there Windows starts it, suspends it and wakes it like any other.
It does the pointer, tap, double tap, tap and drag, two-finger scroll with inertia,
two-finger right click, the physical buttons by zone and palm rejection.

## Install

Download `x541uj_win7_touchpad_driver_<tag>.zip` from the releases, unzip it and run
`INSTALL.bat` as administrator. `README.txt`, inside, has the rest.

## State

| | |
|---|---|
| Installation, signing, start with Windows | working on the laptop since v67 |
| Suspend and resume | working on the laptop since v67 |
| Scroll, two-finger click, right button zone | working on the laptop |
| Pointer at low speed, one click per press | working on the laptop since v68 |
| Pressing with one finger and moving with another | since v69, passes its [tests](driver/BUILDING.md#tests), **pending on the laptop** |

## The hardware, in one table

| Item | Value |
|---|---|
| Touchpad | ELAN1200, `ACPI\ELAN1200`, compatible `PNP0C50`, HID `04F3:3045` |
| I²C controller | `PCI\VEN_8086&DEV_9D61` (00:15.1, I²C1), Sunrise Point-LP |
| Controller mode | native PCI function (BAR0, 4 KB) — not ACPI/`INT3443` mode |
| I²C address | `0x15`, 7-bit |
| Bus speed | 400 kHz, controller clock 120 MHz |
| Touchpad IRQ | **IO-APIC GSI 109, level, active low** — *not* a `GpioInt` |
| HID descriptor | 30 bytes at register `0x0001` — **confirmed** (input `0x0003`, command `0x0005`, data `0x0006`) |
| Report descriptor | 356 bytes at register `0x0002` — **confirmed byte-identical to the capture** |

## Documentation

| Document | Contents |
|---|---|
| [01 — Hardware inventory](docs/01-hardware-inventory.md) | every confirmed fact, with the command that produced it |
| [02 — ACPI analysis](docs/02-acpi-analysis.md) | the touchpad nodes of the DSDT |
| [03 — Report descriptor](docs/03-report-descriptor.md) | the 356 bytes, decoded |
| [04 — I²C-HID protocol](docs/04-i2c-hid-protocol.md) | framing, opcodes, init sequence |
| [05 — DesignWare I²C](docs/05-designware-i2c.md) | register map, init values, transfer algorithm |
| [06 — Driver architecture](docs/06-driver-architecture.md) | the stack, the files, the limits |
| [07 — Suspend and resume](docs/07-suspend-resume.md) | why it died after a sleep, and the fix |
| [08 — Original driver values](docs/08-original-driver-values.md) | what the ASUS driver does and what was taken |
| [Research notes](docs/research/README.md) | the reverse engineering behind 06–08 |
| [BUILDING.md](driver/BUILDING.md) | compiling, testing, signing |

## Layout

```
i2c-driver/
├── driver/       the driver, its INF and build.sh
├── tests/        the .sys on an emulated Windows kernel, and the INF
├── release/      what goes in the zip besides the binaries
├── docs/         see above
├── tools/        Linux scripts to talk to the pad and decode captures
├── captures/     descriptors and reports read from the pad
├── acpi/         DSDT and the touchpad nodes
└── include/      report descriptor as a C array
```
