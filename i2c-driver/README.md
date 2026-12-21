# ELAN1200 I²C-HID touchpad on Windows 7

Research and driver work for the **ELAN1200** (`04F3:3045`, I²C HID v1.00) touchpad of the
ASUS X541UJ / F541UJ, with the goal of making it work on **Windows 7 x64**.

Short version: Windows 7 has no HID-over-I²C stack, no SPB framework and no GPIO
framework. Neither the ASUS precision-touchpad filter nor any vendor driver can bring the
pad up on their own. This folder documents what the hardware actually is and how to write
the missing driver.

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

The interrupt being a plain GSI is the single most important finding: Windows 7 can hook
it with `IoConnectInterrupt` and does **not** need `GpioClx` or an Intel GPIO driver.

## Documentation

| Document | Contents |
|---|---|
| [01 — Hardware inventory](docs/01-hardware-inventory.md) | every confirmed fact, with the command that produced it |
| [02 — ACPI analysis](docs/02-acpi-analysis.md) | DSDT disassembly, `ETPD`/`TPD0`/`TPL0`, `_DSM`, `_CRS`, why "ELAN1200" is ambiguous |
| [03 — Report descriptor](docs/03-report-descriptor.md) | the 356-byte descriptor, byte maps, what `hidclass` will create |
| [04 — I²C-HID protocol](docs/04-i2c-hid-protocol.md) | framing, opcodes, init sequence, open questions |
| [05 — DesignWare I²C](docs/05-designware-i2c.md) | register map, init values, transfer algorithm |
| [06 — Windows 7 driver design](docs/06-windows7-driver-design.md) | architecture, milestones, fallbacks |
| [driver/README.md](driver/README.md) | the M0 skeleton: what it does, how to build and test it |

## Repository layout

```
i2c-driver/
├── README.md                  <- you are here
├── docs/                      analysis and design documents
├── include/
│   └── elan1200_rdesc.h       report descriptor + constants, ready to #include
├── driver/                    WDM driver skeleton (M0-M3), WDK 7.1
├── tools/
│   ├── probe_hid_descriptor.py    talk to the pad over /dev/i2c-* and dump descriptors
│   ├── decode_hidraw.py           decode /dev/hidraw captures into X/Y/contact fields
│   └── parse_report_descriptor.py HID report descriptor parser
├── captures/
│   ├── touchpad-rdesc.hex     356-byte report descriptor (from debugfs)
│   ├── hid-descriptor.txt     30-byte HID descriptor, read from the pad
│   └── touchpad-move.hidraw.txt   xxd dump of one finger moving
└── acpi/
    ├── DSDT_ASUS_F541UJ.dsl   full DSDT, disassembled with iasl
    ├── ETPD_ELAN1200.asl.txt  the touchpad device block
    └── TPD0_SYNAPTICS_ALT.asl.txt  the alternative Synaptics device
```

## Quick start

```bash
# 1. what the pad reports as input
python3 tools/parse_report_descriptor.py captures/touchpad-rdesc.hex --offsets

# 2. decode a capture taken with:  sudo cat /dev/hidraw0 > move.bin
python3 tools/decode_hidraw.py captures/touchpad-move.hidraw.txt

# 3. probe the live pad (HID descriptor + report descriptor + input frames)
sudo modprobe i2c-dev
sudo python3 tools/probe_hid_descriptor.py
sudo python3 tools/probe_hid_descriptor.py --input 8    # move a finger
```

## Roadmap

| Milestone | Goal | State |
|---|---|---|
| M0 | map BAR0, read `IC_COMP_TYPE` = `0x44570140` | **skeleton written**, not compiled yet |
| M1 | read the 30-byte HID descriptor from the pad | **done** (from Linux, `tools/probe_hid_descriptor.py`) |
| M2 | read the 356-byte report descriptor and match the capture | **done** (byte-identical) |
| M3 | receive input reports on the GSI 109 interrupt | pending |
| M4 | `hidclass` creates `HID\ELAN1200&COL01` and the pointer moves | pending |
| M5 | `COL02` + `AsusPTPFilter.sys` -> precision gestures | pending |
| M6 | S3 suspend/resume | pending |

The protocol is fully mapped; what remains is Windows kernel code. The skeleton in
[`driver/`](driver/README.md) covers M0 to M3 and needs its first compile.

## Contributing / testing notes

* All raw transfers were done from Linux on the same machine (the pad is internal, so it
  cannot be passed to a VM).
* Test-signing must be enabled on the Windows 7 side; every iteration is a kernel change.
* Do not distribute vendor `.sys` binaries. They are used as reference only.
