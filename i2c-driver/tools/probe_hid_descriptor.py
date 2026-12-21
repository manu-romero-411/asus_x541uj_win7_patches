#!/usr/bin/env python3
"""Probe the ELAN1200 HID-over-I2C descriptor directly through /dev/i2c-*.

Why: reading register 0x0001 after unbinding i2c_hid_acpi returned
`91 00 ff ff ... ff` on this unit, which is not a HID descriptor. The likely
cause is that the pad is left powered down by the driver's suspend path, or
that it answers with a stale buffer. This tool scans the candidate registers
and prints everything it gets, so the real map can be identified.

Usage:
    sudo ./probe_hid_descriptor.py                 # scan, driver still bound
    sudo ./probe_hid_descriptor.py -b 1 -a 0x15
    sudo ./probe_hid_descriptor.py --reset         # send RESET first
    sudo ./probe_hid_descriptor.py --report 0x02 --length 356

Notes
-----
* Running with the kernel driver bound is usually fine: i2c-dev does not
  arbitrate, the extra transaction is just one more read on the bus and the
  worst case is one dropped input report.
* HID-over-I2C read protocol: write the 2-byte little-endian register index,
  then read N bytes. The device replies with a 2-byte length prefix followed
  by that many payload bytes.
* A valid 30-byte HID descriptor starts with 1e 00 00 01.
"""

import argparse
import ctypes
import fcntl
import os
import struct
import sys

I2C_RDWR = 0x0707
I2C_M_RD = 0x0001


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

    def _transfer(self, msgs_spec):
        msgs = (i2c_msg * len(msgs_spec))()
        keep = []
        for i, (flags, buf) in enumerate(msgs_spec):
            arr = (ctypes.c_uint8 * max(len(buf), 1)).from_buffer(bytearray(buf) if buf else bytearray(1))
            keep.append(arr)
            msgs[i].addr = self.addr
            msgs[i].flags = flags
            msgs[i].len = len(buf)
            msgs[i].buf = ctypes.cast(arr, ctypes.POINTER(ctypes.c_uint8))
        data = i2c_rdwr_ioctl_data(msgs=ctypes.cast(msgs, ctypes.POINTER(i2c_msg)),
                                   nmsgs=len(msgs_spec))
        fcntl.ioctl(self.fd, I2C_RDWR, data)
        return keep

    def read_reg(self, reg, length):
        """HID-over-I2C: write 2-byte register index, then read `length` bytes."""
        wbuf = struct.pack("<H", reg)
        keep = self._transfer([(0, wbuf), (I2C_M_RD, [0] * length)])
        return bytes(keep[1])

    def write_reg(self, reg, payload):
        wbuf = struct.pack("<H", reg) + bytes(payload)
        self._transfer([(0, wbuf)])

    def command(self, opcode, arg=None):
        """HID-over-I2C command: 2-byte opcode + 2-byte length + optional arg."""
        payload = [opcode & 0xFF, (opcode >> 8) & 0xFF]
        if arg is None:
            payload += [0x00, 0x00]
        else:
            arg = bytes(arg)
            payload += [len(arg) & 0xFF, (len(arg) >> 8) & 0xFF] + list(arg)
        # The command register defaults to 0x0004 when the descriptor is unknown.
        self.write_reg(self.cmd_reg, payload)


def hexdump(data):
    out = []
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        out.append(f"  {i:04x}: {' '.join(f'{b:02x}' for b in chunk)}")
    return "\n".join(out)


def describe_hid_descriptor(d):
    if len(d) < 30:
        return None
    f = struct.unpack_from("<7H", d, 0)
    names = ["wHIDDescLength", "bcdVersion", "wReportDescLength", "wReportDescRegister",
             "wInputRegister", "wMaxInputLength", "wOutputRegister"]
    lines = []
    for n, v in zip(names, f):
        lines.append(f"    {n:22} = 0x{v:04X} ({v})")
    rest = struct.unpack_from("<7H", d, 14)
    names2 = ["wMaxOutputLength", "wCommandRegister", "wDataRegister", "wVendorID",
              "wProductID", "wVersionID", "reserved0"]
    for n, v in zip(names2, rest):
        lines.append(f"    {n:22} = 0x{v:04X} ({v})")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-b", "--bus", type=int, default=1, help="I2C bus number (default 1)")
    ap.add_argument("-a", "--addr", type=lambda s: int(s, 0), default=0x15,
                    help="7-bit I2C address (default 0x15)")
    ap.add_argument("--reset", action="store_true", help="send RESET before probing")
    ap.add_argument("--power-on", action="store_true", help="send SET_POWER(ON) first")
    ap.add_argument("--cmd-reg", type=lambda s: int(s, 0), default=0x0004,
                    help="register used for commands (default 0x0004)")
    ap.add_argument("--regs", default="0x0001-0x0006", help="registers to scan")
    ap.add_argument("--length", type=int, default=32, help="bytes per read (default 32)")
    ap.add_argument("--report", type=lambda s: int(s, 0), default=None,
                    help="read a report descriptor from this register")
    ap.add_argument("--report-length", type=int, default=356)
    args = ap.parse_args()

    try:
        dev = I2CDev(args.bus, args.addr)
    except FileNotFoundError:
        print(f"error: /dev/i2c-{args.bus} not found. Try: sudo modprobe i2c-dev",
              file=sys.stderr)
        return 1
    except PermissionError:
        print("error: permission denied on the i2c device, run as root", file=sys.stderr)
        return 1

    dev.cmd_reg = args.cmd_reg
    try:
        if args.reset:
            print("sending RESET (opcode 0x0001)")
            dev.command(0x0001)
            import time
            time.sleep(0.2)
        if args.power_on:
            print("sending SET_POWER(ON) (opcode 0x0008, arg 0)")
            dev.command(0x0008, [0x00, 0x00])
            import time
            time.sleep(0.1)

        found = {}
        lo, _, hi = args.regs.partition("-")
        r0, r1 = int(lo, 0), int(hi or lo, 0)
        print(f"\nscanning registers 0x{r0:04X}..0x{r1:04X} on "
              f"/dev/i2c-{args.bus} @ 0x{args.addr:02X}\n")
        for reg in range(r0, r1 + 1):
            try:
                data = dev.read_reg(reg, args.length)
            except OSError as e:
                print(f"register 0x{reg:04X}: read failed ({e})")
                continue
            payload_len = struct.unpack_from("<H", data, 0)[0] if len(data) >= 2 else -1
            print(f"register 0x{reg:04X}: length prefix {payload_len}")
            print(hexdump(data))
            if data[:4] == b"\x1e\x00\x00\x01":
                found["hid"] = (reg, data)
                print("  -> 30-byte HID descriptor detected")
                print(describe_hid_descriptor(data))
            print()

        if "hid" in found:
            reg, data = found["hid"]
            rd_len, rd_reg = struct.unpack_from("<HH", data, 4)
            print(f"HID descriptor found at 0x{reg:04X}")
            print(f"  report descriptor: {rd_len} bytes at register 0x{rd_reg:04X}")
            print(f"  input  register : 0x{struct.unpack_from('<H', data, 8)[0]:04X}"
                  f"  max input length {struct.unpack_from('<H', data, 10)[0]}")
            print(f"  output register : 0x{struct.unpack_from('<H', data, 12)[0]:04X}"
                  f"  max output length {struct.unpack_from('<H', data, 14)[0]}")
            print(f"  command register: 0x{struct.unpack_from('<H', data, 16)[0]:04X}")
            print(f"  data    register: 0x{struct.unpack_from('<H', data, 18)[0]:04X}")
            print(f"  VID/PID/VER     : 0x{struct.unpack_from('<H', data, 20)[0]:04X}"
                  f" / 0x{struct.unpack_from('<H', data, 22)[0]:04X}"
                  f" / 0x{struct.unpack_from('<H', data, 24)[0]:04X}")
            if args.report is None:
                args.report = rd_reg
                args.report_length = rd_len

        if args.report is not None:
            print(f"\nreading report descriptor: {args.report_length} bytes "
                  f"from register 0x{args.report:04X}")
            data = dev.read_reg(args.report, args.report_length)
            print(hexdump(data[:64]))
            print("  complete payload:")
            print("  " + data.hex(" "))
    finally:
        dev.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
