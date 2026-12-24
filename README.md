# ASUS X541UJ / F541UJ — Windows 7 patches

Unofficial work-in-progress patches and documentation to run **Windows 7 x64** on the
**ASUS X541UJ / F541UJ** (Kaby Lake, Sunrise Point-LP) laptop.

Everything here is experimental. Back up your system and your firmware before trying
any of it.

## Contents

| Folder | What it covers |
|---|---|
| [`acpi_driver/`](acpi_driver/README.md) | Windows 7 SP1 `acpi.sys` DDB patch and embedded test-signing tool for x86/x64; x64 boot was reported working, x86 is not hardware-tested. |
| [`i2c-driver/`](i2c-driver/README.md) | Driver for the **ELAN1200** I²C-HID touchpad on Windows 7, with its tests, hardware documentation and reverse engineering notes. |
| [`clock_sync/`](clock_sync/README.md) | Sets the clock when a network connects, for a PC without a CMOS battery. |

## Releases

Every tag publishes a release with a zip of each one:

| Zip | From |
|---|---|
| `x541uj_win7_touchpad_driver_<tag>.zip` | `i2c-driver/`, compiled and test-signed |
| `x541uj_win7_acpi_driver_<tag>.zip` | `acpi_driver/`, without `acpi.sys`: you patch your own copy |
| `x541uj_win7_clock_sync_<tag>.zip` | `clock_sync/` |

`scripts/package.sh <version>` makes the same three locally.

## Status

| Component | State |
|---|---|
| `acpi.sys` patch to boot Windows 7 | x64 works; x86 tooling included but not hardware-tested ([details](acpi_driver/README.md)) |
| Graphics / chipset / USB | works with vendor drivers |
| **ELAN1200 touchpad** | working with its own driver, suspend and resume included ([details](i2c-driver/README.md)) |

## Why the touchpad needs its own driver

Windows 8 introduced the HID-over-I²C stack:

```
I²C controller driver -> SpbCx.sys -> hidi2c.sys -> hidclass.sys
```

None of the middle layers exist in Windows 7, and there is no Windows 7 driver for the
controller itself. `elan1200.sys` replaces all of it: it owns the controller, talks to the
pad and presents it as a mouse.

## License

The touchpad driver is GPL-3.0-or-later; documentation and tools are MIT. No vendor
binaries are redistributed here.
