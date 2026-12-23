# Research notes

What is known about the software this driver replaces, from reverse engineering done by a
friend of the project between 21 and 23 December 2026. It is the evidence behind documents
06 to 08.

| Document | About |
|---|---|
| [asus-ptp-filter.md](asus-ptp-filter.md) | the ASUS filter for this pad on Windows 10 |
| [windows-10-touchpad.md](windows-10-touchpad.md) | the Microsoft precision touchpad engine |
| [acpi-and-bios.md](acpi-and-bios.md) | the ACPI tables, and why Windows 7 does not see the pad |
| [linux-measurements.md](linux-measurements.md) | the reports of the pad, measured |
| [routes-considered.md](routes-considered.md) | what was tried or discarded before |

These are condensed from the original reports, which were working notes in Spanish that
corrected each other as they went. Only the final version of each finding is here. The
originals are in the history of this repository, in commit `cce4904`.

Checked again in the disassembly while writing the driver: the power callback. The rest is
as reported.

The binaries belong to ASUS, ELAN, Intel and Microsoft and are not in this repository.
