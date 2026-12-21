# 04 — HID over I²C protocol

Reference: *HID over I²C Protocol Specification v1.0* (Microsoft). The pad reports
`I2C HID v1.00` in `dmesg`, and its descriptor confirms `bcdVersion = 0x0100`.

**Status: the register map below is confirmed on hardware** (see
[Confirmed HID descriptor](#confirmed-hid-descriptor)). Nothing here is a guess any more.

## Framing

```
host -> device, register write : [reg_lo][reg_hi] [payload...]
host -> device, register read  : [reg_lo][reg_hi]  then read N bytes
```

Two different read shapes are used by this part:

| Register | Read returns |
|---|---|
| `0x0001` HID descriptor | **raw payload**, 30 bytes, starting with `1e 00` (= `wHIDDescLength`) |
| `0x0002` report descriptor | **raw payload**, 356 bytes, starting with `05 01` |
| `0x0003` input | **2-byte length prefix + payload** (see below) |

There is **no length prefix on descriptor reads**. Chasing one is what made the first
manual probe look like garbage.

## Confirmed HID descriptor

Read with `tools/probe_hid_descriptor.py` while `i2c_hid_acpi` was attached, so the pad was
powered and initialised:

```
register 0x0001:
  0000: 1e 00 00 01 64 01 02 00 03 00 10 00 04 00 00 00
  0010: 05 00 06 00 f3 04 45 30 11 00 00 00 00 00 ff ff
```

| Offset | Field | Value | Meaning |
|---|---|---|---|
| 0x00 | `wHIDDescLength` | `0x001E` (30) | correct length |
| 0x02 | `bcdVersion` | `0x0100` | HID over I²C v1.00 |
| 0x04 | `wReportDescLength` | `0x0164` (**356**) | matches the captured descriptor |
| 0x06 | `wReportDescRegister` | **`0x0002`** | where the report descriptor lives |
| 0x08 | `wInputRegister` | **`0x0003`** | input reports are read here |
| 0x0A | `wMaxInputLength` | **`0x0010`** (16) | 2-byte prefix + report ID + 13 bytes |
| 0x0C | `wOutputRegister` | `0x0004` | output reports (none used: `wMaxOutputLength` = 0) |
| 0x0E | `wMaxOutputLength` | `0x0000` | no output reports |
| 0x10 | `wCommandRegister` | **`0x0005`** | commands are written here |
| 0x12 | `wDataRegister` | **`0x0006`** | command parameters / bulk data |
| 0x14 | `wVendorID` | `0x04F3` | ELAN |
| 0x16 | `wProductID` | `0x3045` | ELAN1200 |
| 0x18 | `wVersionID` | `0x0011` | firmware 17 |
| 0x1A | reserved | `0x0000`, `0xFFFF` | last two bytes read as `ff ff` |

⚠️ Note the deviation from the "usual" I²C-HID map, which is
output `0x0004`, command `0x0005`, data `0x0006` on *most* parts but is frequently
assumed to be command `0x0004`, data `0x0005`. Here the **output register is 0x0004**,
so a driver that hardcodes the common layout would send `RESET` and `SET_POWER` to the
wrong register. Always read the descriptor first.

## Command opcodes

Written to `wCommandRegister` (`0x0005`). If the command takes a parameter, the 2-byte
parameter goes to `wDataRegister` (`0x0006`) immediately after the opcode:

```
SET_POWER(ON)  : write 0x0008 to 0x0005, then write 0x0000 to 0x0006
RESET          : write 0x0001 to 0x0005
```

| Opcode | Command |
|---|---|
| `0x0001` | RESET |
| `0x0002` | GET_REPORT |
| `0x0003` | GET_IDLE |
| `0x0004` | GET_PROTOCOL |
| `0x0005` | SET_REPORT |
| `0x0006` | SET_IDLE |
| `0x0007` | SET_PROTOCOL |
| `0x0008` | SET_POWER (`0x00` = ON, `0x01` = SLEEP) |
| `0x000A` | GET_HID_DESCRIPTOR |
| `0x000B` | SET_OUTPUT_REPORT |
| `0x000C` | GET_INPUT_REPORT |

## Input reports

Read `wMaxInputLength` = **16 bytes** from register `0x0003`. The first two bytes are a
little-endian length that **counts the whole transfer, including itself**:

```
14 bytes: 10 00 | 04 | 03 d7 06 d0 05 ac 74 01 00 0e 34 00 00
          ^^^^^   ^^   ^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^
          len=16  ID   report 0x04 payload (13 bytes)
```

`16 = 2 + 1 + 13`, exactly `wMaxInputLength`, which confirms both the prefix semantics
and the size. A stray read of `0x0003` during probing returned
`07 00 | 0d 10 03 00 02`, i.e. length 7 = 2 + 5 bytes of a report `0x0D` frame, same
arithmetic.

So the ISR/DPC buffer is 16 bytes: skip the first 2 bytes, hand the rest (report ID +
payload) to `HidInputReport()`.

## Init sequence (final, hardware-confirmed values)

1. Read 30 bytes from `0x0001`; verify `wHIDDescLength == 0x001E`.
2. Read 356 bytes from `0x0002`; compare against `captures/touchpad-rdesc.hex`
   (verified: byte-identical to the debugfs capture).
3. `SET_POWER(ON)` → `0x0008` to `0x0005`, `0x0000` to `0x0006`.
4. `RESET` → `0x0001` to `0x0005`, then wait 100–200 ms.
5. Register the HID minidriver and return the 356-byte descriptor.
6. Per interrupt: read 16 bytes from `0x0003`, strip 2, submit.

Feature reports (the 128/256/650-byte vendor buffers) travel through `SET_REPORT`
(`0x0005`) with the payload handed over through the data register `0x0006`. They are only
needed by the ASUS/ELAN tuning utilities and can be ignored by the driver.

## Resolved question: why the first manual probe failed

```bash
echo i2c-ELAN1200:00 | sudo tee /sys/bus/i2c/drivers/i2c_hid_acpi/unbind
sudo i2ctransfer -y 1 w2@0x15 0x00 0x01 r30
0x91 0x00 0xff 0xff ... ff
```

Unbinding `i2c_hid_acpi` runs its suspend path, which sends `SET_POWER(SLEEP)`; the pad
then answers `0xff`. Hence two lessons now baked into the tooling:

* probe the descriptor **with the driver still attached** (device powered), and
* assume **no length prefix** on descriptor reads.

`tools/probe_hid_descriptor.py` does both and is what produced the table above.

### Repro

```bash
cd i2c-driver
sudo modprobe i2c-dev
sudo python3 tools/probe_hid_descriptor.py                 # full scan + descriptor decode
sudo python3 tools/probe_hid_descriptor.py --regs 0x0001 -r # descriptor only
sudo python3 tools/probe_hid_descriptor.py --report          # + report descriptor
```

### Fallback: record what the Linux driver itself reads

If a manual probe ever fails again, let `i2c_hid_acpi` do the work and trace the bus:

```bash
sudo mount -t debugfs none /sys/kernel/debug
cd /sys/kernel/debug/tracing
sudo sh -c 'echo 1 > events/i2c/enable; echo > trace'
echo i2c-ELAN1200:00 | sudo tee /sys/bus/i2c/drivers/i2c_hid_acpi/unbind
echo i2c-ELAN1200:00 | sudo tee /sys/bus/i2c/drivers/i2c_hid_acpi/bind
sudo cat trace | grep -iE "a015|i2c-1" | head -40
```

## Timing notes

* Report rate measured on this unit: ~143 Hz (ScanTime step of 70 units of 100 µs).
* After `RESET`, allow at least 100–200 ms before the next command.
* A command that returns zeros or `0xff` usually means the device is asleep: send
  `SET_POWER(ON)` and retry once.
