# 04 — HID over I²C protocol

Reference: *HID over I²C Protocol Specification v1.0* (Microsoft). The pad reports
`I2C HID v1.00` in `dmesg`, so it implements revision 1.0.

## Framing

```
host -> device, register write : [reg_lo][reg_hi]
host -> device, register read  : [reg_lo][reg_hi]  then read N bytes
device -> host                 : [len_lo][len_hi][payload...]
```

Payload for commands and reports carries a 2-byte little-endian report ID or opcode
prefix:

```
command with argument : [op_lo][op_hi][arglen_lo][arglen_hi][arg...]
report with ID        : [op_lo][op_hi][len_lo][len_hi][report_id_lo][report_id_hi][data]
```

## Command opcodes

| Opcode | Command |
|---|---|
| `0x0001` | RESET |
| `0x0002` | GET_REPORT |
| `0x0003` | GET_IDLE |
| `0x0004` | GET_PROTOCOL |
| `0x0005` | SET_REPORT |
| `0x0006` | SET_IDLE |
| `0x0007` | SET_PROTOCOL |
| `0x0008` | SET_POWER |
| `0x000A` | GET_HID_DESCRIPTOR |
| `0x000B` | SET_OUTPUT_REPORT |
| `0x000C` | GET_INPUT_REPORT |

`SET_POWER` argument: `0x00` = ON, `0x01` = SLEEP.

## The 30-byte HID descriptor

Layout (`<H` = little endian 16 bit):

| Offset | Field | Expected here |
|---|---|---|
| 0x00 | `wHIDDescLength` | `0x001E` (30) |
| 0x02 | `bcdVersion` | `0x0100` |
| 0x04 | `wReportDescLength` | `0x0164` (356) |
| 0x06 | `wReportDescRegister` | unknown, likely `0x0002` |
| 0x08 | `wInputRegister` | unknown, likely `0x0003` |
| 0x0A | `wMaxInputLength` | unknown, likely `0x000E` (14 = 13 + report ID) |
| 0x0C | `wOutputRegister` | likely `0x0000` |
| 0x0E | `wMaxOutputLength` | likely `0x0000` |
| 0x10 | `wCommandRegister` | likely `0x0004` |
| 0x12 | `wDataRegister` | likely `0x0005` |
| 0x14 | `wVendorID` | `0x04F3` |
| 0x16 | `wProductID` | `0x3045` |
| 0x18 | `wVersionID` | `0x0100` |
| 0x1A | reserved | 4 bytes |

The values marked *likely* follow the common I²C-HID register map used by essentially all
ELAN/Atmel/Synaptics parts. **They must be confirmed by reading the real descriptor** —
see the open question below.

## Initialisation sequence (what the driver must do)

1. **Read the HID descriptor**: write register `0x0001` (value from ACPI `_DSM`),
   read 30 bytes. Verify `wHIDDescLength == 0x001E` and `bcdVersion == 0x0100`.
2. **Read the report descriptor**: write `wReportDescRegister`, read
   `wReportDescLength` bytes. It must match `captures/touchpad-rdesc.hex`.
3. `SET_POWER(ON)` to `wCommandRegister` (argument `0x0000`).
4. `RESET` (`0x0001`) and wait a few hundred milliseconds.
5. Register the HID minidriver and hand it the report descriptor.
6. On every interrupt, read `wMaxInputLength` bytes from `wInputRegister` and submit the
   payload (first byte = report ID) with `HidInputReport()`.

Note: the 2-byte length prefix returned by the device gives the *actual* size of each
input report, so a fixed `wMaxInputLength` buffer is enough even if the field turns out
to be larger than 14.

## Open question: the HID descriptor

Reading register `0x0001` from user space on this unit did **not** return a valid
descriptor:

```bash
echo i2c-ELAN1200:00 | sudo tee /sys/bus/i2c/drivers/i2c_hid_acpi/unbind
sudo i2ctransfer -y 1 w2@0x15 0x00 0x01 r30
0x91 0x00 0xff 0xff ... (28 more 0xff)
```

`0x91 0x00` is not a plausible length prefix and the payload is all `0xff`, which looks
like an unpowered or uninitialised device. Two hypotheses:

1. **The pad was asleep.** Unbinding `i2c_hid_acpi` runs its suspend path, which sends
   `SET_POWER(SLEEP)`; the descriptor is only readable in the powered state. Fix: send
   `RESET` (or `SET_POWER(ON)`) to the command register first, or probe **with the driver
   still bound** so the device stays powered.
2. **`0x0001` is not the descriptor register for this part.** Fix: scan the low registers
   and look for the signature `1e 00 00 01`.

`tools/probe_hid_descriptor.py` covers both:

```bash
sudo modprobe i2c-dev
sudo python3 tools/probe_hid_descriptor.py                 # scan 0x0001..0x0006, driver bound
sudo python3 tools/probe_hid_descriptor.py --reset         # send RESET first
sudo python3 tools/probe_hid_descriptor.py --regs 0x0000-0x0010 --length 40
```

The tool prints a hexdump of every register, recognises a valid 30-byte descriptor, and
then reads the report descriptor from the register it discovers.

### Alternative: record what the Linux driver itself reads

If raw reads keep failing, let `i2c_hid_acpi` do the work and trace the bus. The `i2c`
tracepoints dump the message buffers:

```bash
sudo mount -t debugfs none /sys/kernel/debug
cd /sys/kernel/debug/tracing
sudo sh -c 'echo 1 > events/i2c/enable; echo > trace'

# force a fresh probe of the pad
echo i2c-ELAN1200:00 | sudo tee /sys/bus/i2c/drivers/i2c_hid_acpi/unbind
echo i2c-ELAN1200:00 | sudo tee /sys/bus/i2c/drivers/i2c_hid_acpi/bind

sudo cat trace | grep -iE "a015|i2c-1" | head -40
```

Every transfer appears with its hex payload, including the HID descriptor and the report
descriptor as read during probe. This gives the values regardless of whether the pad
answers a manual probe.

Until this is resolved, milestone M1 stays open. Everything else (report layout, I²C
address, speed, interrupt) is already known.

## Timing notes

* Report rate measured on this unit: ~143 Hz (ScanTime step of 70 units of 100 µs).
* After `RESET`, allow at least 100–200 ms before the next command.
* A command that returns `0` bytes or a stale buffer usually means the device is in
  sleep: send `SET_POWER(ON)` and retry once.
