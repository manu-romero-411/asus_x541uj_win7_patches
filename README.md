# ASUS X541UJ / F541UJ — Windows 7 patches

Unofficial work-in-progress patches and documentation to run **Windows 7 x64** on the
**ASUS X541UJ / F541UJ** (Kaby Lake, Sunrise Point-LP) laptop.

Everything here is experimental. Back up your system and your firmware before trying
any of it.

## Contents

| Folder | What it covers |
|---|---|
| [`acpi_driver/`](acpi_driver/README.md) | Windows 7 SP1 `acpi.sys` DDB patch and embedded test-signing tool for x86/x64; x64 boot was reported working, x86 is not hardware-tested. |
| [`i2c-driver/`](i2c-driver/README.md) | Intel Sunrise Point-LP I²C and the **ELAN1200** I²C-HID touchpad on Windows 7: hardware inventory, ACPI analysis, reverse engineering notes and a driver design. |

## Status

| Component | State |
|---|---|
| `acpi.sys` patch to boot Windows 7 | x64 works; x86 tooling included but not hardware-tested ([details](acpi_driver/README.md)) |
| Graphics / chipset / USB | works with vendor drivers |
| **ELAN1200 touchpad** | **not working**: Windows 7 has no I²C-HID stack (SpbCx / GpioClx / `hidi2c.sys` are Windows 8+) |

The touchpad is the only remaining blocker. See
[`i2c-driver/README.md`](i2c-driver/README.md) for the plan and the current findings.

## Why the touchpad needs its own driver

Windows 8 introduced the HID-over-I²C stack:

```
I²C controller driver -> SpbCx.sys -> hidi2c.sys -> hidclass.sys -> filters
```

None of the middle layers exist in Windows 7, so the `ACPI\ELAN1200` node enumerates
with no HID child, and the ASUS precision-touchpad filter has nothing to attach to.
Copying `hidi2c.sys` from Windows 8.1/10 does not work: it needs `SpbCx.sys`,
`GpioClx.sys` and a newer KMDF.

The research in `i2c-driver/` shows the port is feasible: this unit declares the
touchpad interrupt as a plain IO-APIC GSI (**no GPIO controller driver required**) and
the I²C controller is exposed as a normal PCI function. See
[`i2c-driver/docs/06-windows7-driver-design.md`](i2c-driver/docs/06-windows7-driver-design.md).

## License

Documentation and tools: MIT. No vendor binaries are redistributed here.
