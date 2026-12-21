# 03 — Report descriptor and input reports

The pad reports **356 bytes** of report descriptor. The raw bytes are in
[`../captures/touchpad-rdesc.hex`](../captures/touchpad-rdesc.hex) and are also embedded
in [`../include/elan1200_rdesc.h`](../include/elan1200_rdesc.h).

```bash
cat /sys/kernel/debug/hid/0018:04F3:3045.0001/rdesc > captures/touchpad-rdesc.hex
python3 tools/parse_report_descriptor.py captures/touchpad-rdesc.hex --offsets
```

## Reports defined

| Type | ID | Payload | Content |
|---|---|---|---|
| **IN** | **0x01** | **8 B** | relative mouse (`GenericDesktop.Mouse`) |
| **IN** | **0x04** | **13 B** | absolute touchpad, one contact per report (`Digitizers.TouchPad`) |
| FEAT | 0x02 | 1 B | `ContactCountMax`, `ButtonType` |
| FEAT | 0x03 | 2 B | Digitizer `0x52` |
| FEAT | 0x05 | 2 B | Digitizer `0x57`, `0x58` |
| FEAT | 0x06 | 256 B | vendor buffer `0xC5` |
| FEAT | 0x07 | 2 B | Digitizer `0x60` |
| FEAT | 0x0B | 128 B | vendor buffer `0xC7` |
| FEAT | 0x0C | **650 B** | vendor buffer `0xC6` |
| FEAT | 0x0D | 4 B | vendor buffer `0xC5` |

The large feature reports are the firmware command channel used by the ASUS/ELAN
utilities. They are not needed for a working touchpad.

## Report 0x01 — relative mouse

```
byte 0 : bit0 Button1 (left)   bit1 Button2 (right)   bits2-7 padding
byte 1 : dX    (-127..127)
byte 2 : dY    (-127..127)
byte 3 : wheel (-127..127)
byte 4 : AC pan (Consumer page 0x0C, usage 0x0238)
bytes 5-7 : padding
```

## Report 0x04 — touchpad

```
byte 0     : bit0 TouchValid  bit1 TipSwitch  bits2-3 padding  bits4-7 ContactID (0..15)
bytes 1-2  : X  0..3200   little endian   (physical range 0..400 -> 8 units/mm)
bytes 3-4  : Y  0..2198   little endian   (physical range 0..275)
bytes 5-6  : ScanTime, 100 us units
byte 7     : ContactCount (0..127)
byte 8     : bit0 hardware button (clickpad); bits1-7 padding
bytes 9-12 : reserved / firmware scratch (declared constant in the descriptor)
```

Notes:

* There is a **single `Finger` collection**, so the firmware sends **one report per
  contact** and `ContactCount` tells how many contacts are down. This is the "hybrid"
  layout that the ASUS precision-touchpad filter expects.
* The **physical click travels in report 0x04**, byte 8 bit 0 — not in the mouse report.
* Bytes 9-12 are declared constant, but the firmware writes changing values there
  (looks like a frame counter). `hidclass` ignores them.

## What `hidclass` creates from this descriptor

| Node | Collection | Purpose |
|---|---|---|
| `HID\ELAN1200&COL01` | Mouse (report 0x01) | pointer, buttons, wheel |
| `HID\ELAN1200&COL02` | TouchPad (report 0x04) | where `AsusPTPFilter.sys` attaches |
| `HID\ELAN1200&COL03` | Configuration (vendor feature reports) | ASUS/ELAN utilities |

So a driver that simply delivers raw reports gets the ASUS filter for free on `COL02`.

## What the pad actually sends

Capture: [`../captures/touchpad-move.hidraw.txt`](../captures/touchpad-move.hidraw.txt)

```bash
sudo timeout 8 cat /dev/hidraw0 > move.bin
python3 tools/decode_hidraw.py captures/touchpad-move.hidraw.txt
```

Result of one finger moving:

```
report 0x04 : 45 touchpad frames
report 0x01 : 0 mouse frames

  #  valid tip con     X     Y  scan   cnt btn  reserved
  0     1    1    0  1751  1488 29868     1   0   0e 34 00 00
  6     1    1    0  1733  1483 30228     1   0   13 54 00 00
 23     1    1    0  1473  1400 31418     1   0   19 44 00 00
 44     1    1    0  1446  1173 32888     1   0   1c 45 00 00

X range  : 1413..1751   (sensor 0..3200)
Y range  : 1173..1488   (sensor 0..2198)
contacts : [0]
count    : [1]
tip      : [1]
ScanTime step: min 10 median 70 max 80 x100us -> ~143 Hz median report rate
```

### Three consequences

1. **The pad emits only report 0x04** while `hid-multitouch` is bound. There is no
   fallback mouse stream to be had by just reading the device.
2. **Report rate is ~143 Hz** (7 ms), which is plenty for a mouse and for PTP.
3. **Contact ID is always 0** in single-finger use; multi-finger use will produce
   `ContactCount` > 1 with several reports per frame.

Because report 0x01 never appears, a Windows 7 driver has two options
(see [06-windows7-driver-design.md](06-windows7-driver-design.md)):

* **A** — synthesise relative mouse reports from the absolute 0x04 stream (pointer works
  immediately, no precision touchpad);
* **B** — pass 0x04 through to `COL02` and let `AsusPTPFilter.sys` implement gestures.

Both are compatible: the descriptor defines both report IDs, so the driver may emit both
kinds of report. Ship them as separate modes to avoid moving the pointer twice.

## Verification helper

```bash
python3 tools/parse_report_descriptor.py captures/touchpad-rdesc.hex --offsets | tail -12
```

Expected tail (exact bit/byte map used by the driver code):

```
report 0x04 layout
  bit   0 ..   1  byte  0  2b Digitizer.0x47,Digitizer.0x42 (0..1)
  bit   2 ..   3  byte  0  2b padding
  bit   4 ..   7  byte  0  4b Digitizer.0x51 (0..15)
  bit   8 ..  23  byte  1  16b GenericDesktop.0x30 (0..3200)
  bit  24 ..  39  byte  3  16b GenericDesktop.0x31 (0..2198)
  bit  40 ..  55  byte  5  16b Digitizer.0x56 (0..65535)
  bit  56 ..  63  byte  7  8b Digitizer.0x54 (0..127)
  bit  64 ..  64  byte  8  1b Button1 (0..1)
  bit  65 ..  71  byte  8  7b padding
  bit  72 .. 103  byte  9  32b padding
```
