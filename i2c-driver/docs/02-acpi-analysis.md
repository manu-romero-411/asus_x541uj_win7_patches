# 02 — ACPI analysis

The DSDT of this machine defines **three different touchpads** on the two I²C buses. Only
one of them is present on any given unit; the others are disabled by `_STA`. This is the
root cause of the "other manufacturers have a Windows 7 driver" confusion: on this laptop
model, `ELAN1200` can mean different hardware.

## Extracting and disassembling the tables

```bash
sudo acpidump > acpi.txt
acpixtract -a acpi.txt          # or the split.py helper used here
iasl -da -dl *.aml              # disassemble everything
iasl -d DSDT.aml                # DSDT alone: 174,735 bytes -> 42,498 lines
```

All 33 tables in the dump match their header `Length`, so the dump is complete.

Artifacts in [`../acpi/`](../acpi):

* `DSDT_ASUS_F541UJ.dsl` — full DSDT
* `ETPD_ELAN1200.asl.txt` — the ELAN device block
* `TPD0_SYNAPTICS_ALT.asl.txt` — the alternative Synaptics device

## The three touchpads

| Node | Bus | Vendor identity | Present on this unit |
|---|---|---|---|
| `\_SB.PCI0.I2C0.TPD0` | I²C0 (`00:15.0`, `9D60`) | `SYNA2393` / `06CB2846` / `CUST0001` | **no** (`_STA` = 0) |
| `\_SB.PCI0.I2C1.ETPD` | I²C1 (`00:15.1`, `9D61`) | `ELAN1200` / `ELAN1201` / `ELAN1300` / `FTE1200` / `ELAN1010` | **yes** |
| `\_SB.PCI0.I2C1.TPL0` | I²C1 | `FTSC1000` / `04F35501` / `ATML1000` | no |

`TPD0` uses `GpioInt` and is the Synaptics variant. This is why driver databases list a
"Synaptics I²C Miniport" matching `ACPI\ELAN1200` for the X541U family — the same BIOS
ships with Synaptics pads on other units.

`ETPD` (ours) and `TPL0` both use a plain `Interrupt()` descriptor.

## The ELAN1200 node, as declared

```asl
Scope (_SB.PCI0.I2C1)
{
    Device (ETPD)
    {
        Name (_ADR, One)
        Name (ETPH, Package (0x0A)
        {
            "ELAN1200", "ELAN1201", "ELAN1203", "ELAN1200", "ELAN1201",
            "ELAN1300", "ELAN1301", "ELAN1300", "ELAN1301", "ELAN1000"
        })
        Method (_HID, 0, NotSerialized)
        {
            If ((TPDI & 0x04)) { Return (DerefOf (ETPH [TPHI])) }
            If ((TPDI & 0x10)) { Return ("FTE1200") }
            Return ("ELAN1010")
        }
        Name (_CID, "PNP0C50")
        Name (_UID, One)
        Name (_S0W, 0x03)

        Method (_DSM, 4, NotSerialized)
        {
            If ((Arg0 == ToUUID ("3cdff6f7-4267-4555-ad05-b30a3d8938de")))
            {
                If ((Arg2 == Zero))                      // function 0: supported
                { ... Return (Buffer (One) { 0x03 }) }
                If ((Arg2 == One))                       // function 1: HID descriptor address
                { Return (One) }
            }
            Return (Buffer (One) { 0x00 })
        }

        Method (_STA, 0, NotSerialized)
        {
            If (((TPIF != One) || (DSYN && One))) { Return (Zero) }
            Return (0x0F)
        }

        Method (_CRS, 0, Serialized)
        {
            Name (SBFI, ResourceTemplate ()
            {
                I2cSerialBusV2 (0x0015, ControllerInitiated, 0x00061A80,
                    AddressingMode7Bit, "\\_SB.PCI0.I2C1", 0x00, ResourceConsumer, , Exclusive)
                Interrupt (ResourceConsumer, Level, ActiveLow, Exclusive, ,, )
                { 0x0000006D }
            })
            Return (SBFI)
        }
    }
}
```

### Points that matter for a driver

| Item | Consequence |
|---|---|
| `_HID` is a **method**, not a static object | the hardware ID is decided at run time by EC variables `TPDI`/`TPHI` |
| `_STA` depends on `TPIF` (EC) | firmware decides whether the pad is exposed at all |
| `_DSM` function 1 returns `1` | the HID descriptor lives at I²C-HID register **0x0001** |
| `_CRS` is a **method** returning a local template | Windows 7 evaluates it fine; it will ignore the `I2cSerialBusV2` descriptor but honour the `Interrupt()` |
| `Interrupt(Level, ActiveLow, Exclusive)` on **0x6D** | GSI 109, level triggered — **no GPIO driver needed** |
| no `_PR0` / `_PRW` / `_PS0` / `_PS3` | power is handled through the I²C-HID power command, not ACPI power resources |
| `_S0W = 3` | the device can wake the system; not needed for a first driver |

### Bus mode: PCI vs ACPI

Each Serial IO controller is declared twice:

```asl
If ((SMD1 != 0x02))        // ACPI mode: INT3443 with Memory32Fixed + IRQ from LCRS
If ((SMD1 == 0x02))        // PCI mode: _ADR 0x00150001, native PCI function
```

On this unit the controller shows up as `PCI\VEN_8086&DEV_9D61` in Windows 7 and Linux
binds `intel-lpss` directly, so `SMD1 == 0x02` — **PCI mode**. BAR0 comes from PCI
config space, not from ACPI.

## Other devices on the same bus (for reference)

* `\_SB.PCI0.I2C0.HDAC` — Intel Smart Sound audio codec (`INT343A`)
* `\_SB.PCI0.GPI0` — GPIO controller (`INT344B` / `INT345D`), referenced only by the
  Synaptics variant's `GpioInt`
* `\_SB.PCI0.I2C1.TPL0` — the FocalTech/Atmel touchpad variant

None of these are needed for the ELAN pad on Windows 7.
