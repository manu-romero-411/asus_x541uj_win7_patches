# The pad under Linux, and the 2012 ELAN guide

Debian 13, `i2c_hid_acpi` and `hid-multitouch`, the pad working.

## Feature reports

| Report | Value | Meaning |
|---|---|---|
| `0x02` | 05 | largest number of contacts |
| `0x03` | 03 | input mode: 3 touchpad, 0 mouse |
| `0x05` | 03 | surface and button switches, both on |
| `0x07` | 00 | button type: clickpad |
| `0x06`, `0x0B`, `0x0C` | 64, 128 and 256 bytes and up | vendor data |

Reading a feature takes its exact length; anything else fails or returns `ff`.

## Touch report

16 bytes on the bus, one report per contact:

| Bytes | Contents |
|---|---|
| 0–1 | length, 16 |
| 2 | report id, `0x04` |
| 3 | bit 1 tip switch, top nibble contact id |
| 4–5, 6–7 | X, Y |
| 8–9 | scan time, in units of 100 µs |
| 10 | contacts in this scan; 0 in its second and later reports |
| 11 | button |
| 12, 13 | width and height of the contact. A fingertip reads about 28 × 53 |

Scans are 10 ms apart. The pad keeps only the newest one: read at 21 ms intervals, it
returns scan times 20 ms apart and the ones in between are lost. That includes the last
report of a finger, the one with the tip switch clear.

Right after a mode change or a reload it sends a few frames that start with `52 40`, an
impossible length. They mean nothing.

## ELAN I2C Touch Pad Programming Guide, 2012

For an older protocol, but the family is the same. Address `0x15`, 400 kbit/s; wake
`0x0800`, sleep `0x0801`, reset `0x0100` on the command register. It also says that a last
packet is always sent when every finger has lifted, which fits the above: it is sent, and
lost if nobody reads in time.
