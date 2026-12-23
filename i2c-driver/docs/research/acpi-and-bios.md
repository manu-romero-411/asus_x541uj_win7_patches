# ACPI tables of BIOS 310

From the image `X541UJ-AS.310` (2019-04-18): the DSDT and 45 SSDTs. The DSDT of the image is
the one the running machine shows.

## Touchpad nodes

| Node | Bus | Identifier | Present when |
|---|---|---|---|
| `ETPD` | I2C1 | picked by the firmware, ELAN1200 here | `TPIF == 1 && !(DSYN & 1)` |
| `TPL0` | I2C1 | touch screens | `TPLP != 0` |
| `TPL1` | I2C1 | touch screens | `SDS1 != 0` |
| `TPD0` | I2C0 | Synaptics pads | `SDS0` is 1, 2 or 5 |

The variables live in the global NVS area and no AML writes them: the firmware does, before
the operating system starts.

`I2Cn` is a PCI function when `SMDn == 2`, which is how this laptop comes, and the ACPI
device `INT3443` otherwise. In that second case `LSTA` hides it from anything older than
Windows 8.

## Why Windows 7 does not see the pad

* `\_SB.PCI0._INI` sets `OSYS` to `0x07D9` for Windows 7. Several methods of these nodes
  compare it with `0x07DC`, Windows 8, and skip the interrupt routing below it.
* Even without that, the node hangs from an I²C controller for which Windows 7 has no bus
  driver, so nothing enumerates it.

An inventory of the installed Windows 7 agrees: 158 devices, `8086:9D61` without a driver,
and no trace of the pad.

## The patch that was not needed

A DSDT of the same length was prepared: `_STA` of `ETPD` and `TPL0` always present, and four
of the `0x07DC` constants lowered to `0x07D0`. It was never flashed or loaded. Owning the
PCI function made it unnecessary.
