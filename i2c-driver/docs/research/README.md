# Research notes

Reports from the reverse engineering of the ASUS / ELAN driver, the Windows 10 input
stack and the BIOS, contributed by a friend of the project. They are kept as they were
written, in Spanish, as the evidence behind docs 06 to 08.

| Report | About |
|---|---|
| [RE_INFORME_SUSPENSION.md](RE_INFORME_SUSPENSION.md) | why the pad did not come back from S3 |
| [VALORES_ORIGINALES_COMPLETOS.md](VALORES_ORIGINALES_COMPLETOS.md) | every timing and distance of `AsusPTPFilter.sys` |
| [RE_INFORME_MOTOR_PTP.md](RE_INFORME_MOTOR_PTP.md) | the precision touchpad engine of Windows 10 |
| [AJUSTES_DRIVER_ORIGINAL.md](AJUSTES_DRIVER_ORIGINAL.md) | registry settings of the original |
| [TABLA_IMPLEMENTACION_V66.md](TABLA_IMPLEMENTACION_V66.md) | how they mapped to v66. Line numbers are of that version |
| [INFORME_BIOS.md](INFORME_BIOS.md) | ACPI tables of BIOS 310, and why Windows 7 does not see the pad |
| [MEDICION_ANALISIS.md](MEDICION_ANALISIS.md) | the pad working under Linux |
| [ESTUDIO_VIABILIDAD_I2C_WIN7.md](ESTUDIO_VIABILIDAD_I2C_WIN7.md) | the routes that were considered, before this driver worked |

## Errata

* `RE_INFORME_SUSPENSION.md` §3, §5.3, §6 and `VALORES_ORIGINALES_COMPLETOS.md` §21: the
  `\Callback\PowerState` handler reacts to the lid, not to S3, and it waits 50 µs, not
  50 ms. See [07](../07-suspend-resume.md#two-corrections-to-the-report).
* `RE_INFORME_SUSPENSION.md` §7: `PnPCapabilities` would not have helped `elanown.sys`; it
  controls idle power management, and nobody was powering the device down.
* `TABLA_IMPLEMENTACION_V66.md` §B, §I: the 1.5 mm dead zone of `parche-v43` applies to all
  movement and would make the pointer jump. See [08](../08-original-driver-values.md).

The binaries they were made from belong to ASUS, ELAN, Intel and Microsoft and are not in
this repository.
