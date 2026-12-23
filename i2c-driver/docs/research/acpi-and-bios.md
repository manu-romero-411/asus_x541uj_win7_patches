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

The node hangs from an I²C controller that Windows 7 has no driver for, and `acpi.sys`
only announces the children of a device that has started. An inventory made before this
driver worked agrees: 158 devices, `8086:9D61` without a driver, and no trace of the pad.
With `elan1200.sys` running on the controller, `ACPI\ELAN1200\1` shows up.

So `_STA` of `ETPD` does say "present" on Windows 7. The first report blamed `OSYS`, which
`\_SB.PCI0._INI` sets to `0x07D9` there: several methods compare it with `0x07DC`, Windows
8, but they belong to the other touchpads of the table.

## The patch that was not needed

A DSDT of the same length was prepared: `_STA` of `ETPD` and `TPL0` always present, and four
of the `0x07DC` constants lowered to `0x07D0`. It was never flashed or loaded. Owning the
PCI function made it unnecessary.
