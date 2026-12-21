# ACPI artifacts

Source: `acpidump` from this machine, split with `acpixtract` and disassembled with
`iasl` (ACPICA 20261217). All 33 tables match their header length field.

| File | Contents |
|---|---|
| `DSDT_ASUS_F541UJ.dsl` | full DSDT, 174,735 bytes of AML -> 42,498 lines of ASL |
| `ETPD_ELAN1200.asl.txt` | the ELAN1200 device block (`\_SB.PCI0.I2C1.ETPD`) |
| `TPD0_SYNAPTICS_ALT.asl.txt` | the alternative Synaptics touchpad (`\_SB.PCI0.I2C0.TPD0`) |

Reproduce:

```bash
sudo acpidump > acpi.txt
acpixtract -a acpi.txt
iasl -da -dl *.aml
```

Analysis: [../docs/02-acpi-analysis.md](../docs/02-acpi-analysis.md)
