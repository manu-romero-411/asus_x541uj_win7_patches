# 01 — Hardware inventory

Every value below was read from this exact unit (ASUS X541UJ, Kaby Lake, Sunrise
Point-LP). The "source" column says how to reproduce it.

## Touchpad

| Property | Value | Source |
|---|---|---|
| ACPI node | `\_SB.PCI0.I2C1.ETPD` | DSDT |
| Hardware ID | `ACPI\ELAN1200` | DSDT `_HID` method |
| Compatible ID | `PNP0C50` (HID Protocol Device, I²C bus) | DSDT `_CID` |
| HID vendor/product | `04F3:3045` | `dmesg`, sysfs |
| HID bus | `0x18` (I²C), *I2C HID v1.00* | `dmesg` |
| HID driver in Linux | `hid-multitouch` (after `hid-generic` probes) | `dmesg` |
| I²C address | `0x15` (7-bit) | DSDT `_CRS` |
| Bus speed | 400 kHz (`0x00061A80`) | DSDT `_CRS` |
| Interrupt | `Interrupt(Level, ActiveLow, Exclusive)` -> **GSI 109** | DSDT `_CRS` + `/proc/interrupts` |
| HID descriptor register | `0x0001`, 30 bytes | DSDT `_DSM` |
| Report descriptor | 356 bytes, register `0x0002` | debugfs + direct read, byte-identical |
| Input reports | register `0x0003`, 16-byte reads (2-byte length + report ID + payload) | HID descriptor |
| Command / data registers | `0x0005` / `0x0006` | HID descriptor |
| Firmware version | `0x0011` | HID descriptor `wVersionID` |

```
$ grep -i ELAN /proc/interrupts
109:          0       6661          0          0 IR-IO-APIC  109-fasteoi   ELAN1200:00
```

`fasteoi` means the line is **level triggered**, consistent with the ACPI descriptor.
This is the reason no GPIO controller driver is needed on Windows 7.

## I²C controller

| Property | Value |
|---|---|
| PCI ID | `8086:9D61` rev `0x21`, class `0x118000` (signal processing controller) |
| Location | `00:15.1` — I²C **#1** (I²C0 is `9D60` at `00:15.0`) |
| Subsystem | `1043:18D0` |
| BAR0 | `0xEF336000`, **4 KB**, 64-bit, non-prefetchable |
| IRQ (controller itself) | pin B -> IRQ 17, shared with `idma64.1` and `snd_hda_intel` |
| Mode | **native PCI function** (Linux `intel-lpss` binds directly) |
| DesignWare block | BAR0 + `0x000` |
| LPSS private block | BAR0 + `0x200`, size `0x100` |
| Controller input clock | 120 MHz (`spt_i2c_info.clk_rate`) |
| `sda-hold-time` | 230 ns (`spt_i2c_properties`) |

```
$ sudo lspci -nnvv -s 00:15.1
00:15.1 Signal processing controller [1180]: Intel Corporation Sunrise Point-LP
        Serial IO I2C Controller #1 [8086:9d61] (rev 21)
        Subsystem: ASUSTeK Computer Inc. Device [1043:18d0]
        Control: I/O- Mem+ BusMaster+ ... DisINTx-
        Interrupt: pin B routed to IRQ 17
        Region 0: Memory at ef336000 (64-bit, non-prefetchable) [size=4K]
        Kernel driver in use: intel-lpss
```

## What this means for Windows 7

1. The pad's interrupt is a normal IO-APIC GSI. `GpioClx`, `SpbCx` and Intel's GPIO
   driver are **not** in the picture.
2. The I²C controller is a PCI function, so a driver can map BAR0 with
   `MmMapIoSpace` and talk to the DesignWare registers directly.
3. The ACPI node `ACPI\ELAN1200` already exists in Windows 7 (device manager shows it
   with Code 12/39), so there is a PDO to attach to and a translated interrupt resource.

## Limitations encountered

Reading the MMIO registers from user space failed:

```
$ sudo busybox devmem 0xef3360fc
devmem: mmap: Operation not permitted
```

The kernel has `CONFIG_STRICT_DEVMEM` enabled, so `/dev/mem` will not map device memory.
The register values in [05-designware-i2c.md](05-designware-i2c.md) are therefore
computed from the documented formulas with a 120 MHz clock; they can be verified later
from inside the Windows driver itself (`IC_COMP_TYPE` must read `0x44570140`).

## Reproducing the inventory

```bash
# ACPI
sudo acpidump > acpi.txt
# (acpixtract + iasl, see 02-acpi-analysis.md)

# Linux view
sudo dmesg | grep -iE "i2c_hid|elan|04F3"
grep -i ELAN /proc/interrupts
sudo lspci -nnvv -s 00:15.1
sudo lspci -xxx -s 00:15.1
cat /sys/bus/pci/devices/0000:00:15.1/resource

# HID report descriptor
sudo mount -t debugfs none /sys/kernel/debug
sudo cat /sys/kernel/debug/hid/0018:04F3:3045.0001/rdesc
```
