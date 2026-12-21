#!/usr/bin/env python3
"""Probe the ELAN1200 HID-over-I2C registers directly through /dev/i2c-*.

Confirmed register map for this part (read from the pad itself, see
docs/04-i2c-hid-protocol.md):

    0x0001  HID descriptor      (30 bytes, raw payload, starts 1e 00 00 01)
    0x0002  report descriptor   (356 bytes, raw payload, starts 05 01 09 02)
    0x0003  input reports       (16 bytes: 2-byte length + report ID + payload)
    0x0004  output              (unused, wMaxOutputLength = 0)
    0x0005  command register
    0x0006  data register

Descriptor reads have **no length prefix**. Only input reports do.

Usage:
    sudo ./probe_hid_descriptor.py                # descriptor + report descriptor
    sudo ./probe_hid_descriptor.py --scan         # hexdump registers 0x0001..0x0006
    sudo ./probe_hid_descriptor.py --input 8      # read 8 input report frames
    sudo ./probe_hid_descriptor.py --power        # SET_POWER(ON), then probe
    sudo ./probe_hid_descriptor.py --reset        # RESET, then probe

Notes
-----
* Run it with the kernel driver still attached. Unbinding i2c_hid_acpi makes it
  send SET_POWER(SLEEP), and a sleeping pad answers 0xff to everything.
* i2c-dev does not arbitrate, so the extra transaction is just one more read on
  the bus; the worst case is a dropped input report.
"""

import argparse
import ctypes
import fcntl
import os
import struct
import sys
import time

I2C_RDWR = 0x0707
I2C_M_RD = 0x0001

# Registers for this part, from its own HID descriptor
REG_HID_DESC = 0x0001
REG_RPT_DESC = 0x0002
REG_INPUT = 0x0003
REG_OUTPUT = 0x0004
REG_COMMAND = 0x0005
REG_DATA = 0x0006

HID_DESC_LEN = 30
RPT_DESC_LEN = 356
MAX_INPUT_LEN = 16

CMD_RESET = 0x0001
CMD_SET_POWER = 0x0008
POWER_ON = 0x0000


class i2c_msg(ctypes.Structure):
    _fields_ = [
        ("addr", ctypes.c_uint16),
        ("flags", ctypes.c_uint16),
        ("len", ctypes.c_uint16),
        ("buf", ctypes.POINTER(ctypes.c_uint8)),
    ]


class i2c_rdwr_ioctl_data(ctypes.Structure):
    _fields_ = [("msgs", ctypes.POINTER(i2c_msg)), ("nmsgs", ctypes.c_uint32)]


class I2CDev:
    def __init__(self, bus, addr):
        self.addr = addr
        self.fd = os.open(f"/dev/i2c-{bus}", os.O_RDWR)

    def close(self):
        os.close(self.fd)

    def _transfer(self, specs):
        msgs = (i2c_msg * len(specs))()
        keep = []
        for i, (flags, buf) in enumerate(specs):
            arr = (ctypes.c_uint8 * max(len(buf), 1))()
            for j, b in enumerate(buf):
                arr[j] = b
            keep.append(arr)
            msgs[i].addr = self.addr
            msgs[i].flags = flags
            msgs[i].len = len(buf)
            msgs[i].buf = ctypes.cast(arr, ctypes.POINTER(ctypes.c_uint8))
        data = i2c_rdwr_ioctl_data(msgs=ctypes.cast(msgs, ctypes.POINTER(i2c_msg)),
                                   nmsgs=len(specs))
        fcntl.ioctl(self.fd, I2C_RDWR, data)
        return keep

    def read_reg(self, reg, length):
        """Write the 2-byte register index, then read `length` bytes."""
        keep = self._transfer([(0, struct.pack("<H", reg)), (I2C_M_RD, [0] * length)])
        return bytes(keep[1])

    def write_reg(self, reg, payload):
        self._transfer([(0, struct.pack("<H", reg) + bytes(payload))])

    def command(self, opcode, arg=None):
        """Opcode to the command register; optional parameter to the data register."""
        self.write_reg(REG_COMMAND, struct.pack("<H", opcode))
        if arg is not None:
            self.write_reg(REG_DATA, struct.pack("<H", arg & 0xFFFF))


def hexdump(data):
    return "\n".join(
        f"  {i:04x}: {' '.join(f'{b:02x}' for b in data[i:i + 16])}"
        for i in range(0, len(data), 16)
    )


def decode_hid_descriptor(d):
    if len(d) < 30 or not d.startswith(b"\x1e\x00\x00\x01"):
        return None
    names = ["wHIDDescLength", "bcdVersion", "wReportDescLength", "wReportDescRegister",
             "wInputRegister", "wMaxInputLength", "wOutputRegister", "wMaxOutputLength",
             "wCommandRegister", "wDataRegister", "wVendorID", "wProductID",
             "wVersionID", "reserved0"]
    values = struct.unpack_from("<14H", d, 0)
    return "\n".join(f"    {n:22} = 0x{v:04X} ({v})" for n, v in zip(names, values))


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-b", "--bus", type=int, default=1, help="I2C bus (default 1)")
    ap.add_argument("-a", "--addr", type=lambda s: int(s, 0), default=0x15,
                    help="7-bit address (default 0x15)")
    ap.add_argument("--scan", action="store_true", help="hexdump registers 0x0001..0x0006")
    ap.add_argument("--power", action="store_true", help="send SET_POWER(ON) first")
    ap.add_argument("--reset", action="store_true", help="send RESET first")
    ap.add_argument("--input", type=int, default=0, metavar="N",
                    help="read N input frames from register 0x0003")
    ap.add_argument("--report-only", action="store_true",
                    help="only dump the report descriptor payload")
    args = ap.parse_args()

    try:
        dev = I2CDev(args.bus, args.addr)
    except FileNotFoundError:
        print(f"error: /dev/i2c-{args.bus} not found. Try: sudo modprobe i2c-dev",
              file=sys.stderr)
        return 1
    except PermissionError:
        print("error: permission denied, run as root", file=sys.stderr)
        return 1

    try:
        if args.power:
            print("SET_POWER(ON)")
            dev.command(CMD_SET_POWER, POWER_ON)
            time.sleep(0.05)
        if args.reset:
            print("RESET")
            dev.command(CMD_RESET)
            time.sleep(0.2)

        desc = dev.read_reg(REG_HID_DESC, HID_DESC_LEN)
        print(f"HID descriptor (register 0x{REG_HID_DESC:04X}, {HID_DESC_LEN} bytes)")
        print(hexdump(desc))
        decoded = decode_hid_descriptor(desc)
        if decoded:
            print(decoded)
            fields = struct.unpack_from("<14H", desc, 0)
            rpt_len, rpt_reg = fields[2], fields[3]
        else:
            print("  !! not a valid HID descriptor (pad probably asleep; try --power)")
            rpt_len, rpt_reg = RPT_DESC_LEN, REG_RPT_DESC

        print(f"\nreport descriptor (register 0x{rpt_reg:04X}, {rpt_len} bytes)")
        rpt = dev.read_reg(rpt_reg, rpt_len)
        if args.report_only:
            print("  " + rpt.hex(" "))
        else:
            print(hexdump(rpt[:64]))
            print(f"  ... {len(rpt)} bytes total, first bytes {rpt[:8].hex(' ')}")
            if len(rpt) >= 4 and rpt[:4] == b"\x05\x01\x09\x02":
                print("  looks like a valid GenericDesktop.Mouse report descriptor")
        open("rdesc-from-pad.hex", "w").write(" ".join(f"{b:02x}" for b in rpt) + "\n")
        print("  saved to rdesc-from-pad.hex")

        if args.scan:
            print("\nregister scan")
            for reg in range(REG_HID_DESC, REG_DATA + 1):
                try:
                    data = dev.read_reg(reg, 32)
                except OSError as e:
                    print(f"  0x{reg:04X}: read failed ({e})")
                    continue
                print(f"  0x{reg:04X}:")
                print(hexdump(data))

        if args.input:
            print(f"\nreading {args.input} input frames, move a finger now")
            for i in range(args.input):
                data = dev.read_reg(REG_INPUT, MAX_INPUT_LEN)
                length = struct.unpack_from("<H", data, 0)[0] if len(data) >= 2 else 0
                print(f"  #{i:<2} len={length:<3} {data[2:].hex(' ')}")
                time.sleep(0.05)
    finally:
        dev.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
