#!/usr/bin/env python3
"""Decode ELAN1200 HID input reports captured from /dev/hidrawX.

Usage:
    # from an `xxd`/hexdump-style text dump
    decode_hidraw.py captures/touchpad-move.hidraw.txt
    # from a binary capture
    sudo cat /dev/hidraw0 > move.bin && decode_hidraw.py move.bin

The byte layout comes from the report descriptor in
captures/touchpad-rdesc.hex (356 bytes). See docs/03-report-descriptor.md.

Report 0x04 (13-byte payload, touchpad, one contact per report):
    byte 0      bit0 TouchValid, bit1 TipSwitch, bits4-7 ContactID
    bytes 1-2   X   (0..3200, little endian)
    bytes 3-4   Y   (0..2198, little endian)
    bytes 5-6   ScanTime in 100 us units
    byte 7      ContactCount
    byte 8      bit0 hardware button (clickpad)
    bytes 9-12  reserved, firmware scratch (not part of the HID usage)

Report 0x01 (8-byte payload, relative mouse):
    byte 0      bit0 Button1, bit1 Button2
    byte 1      dX (-127..127)
    byte 2      dY (-127..127)
    byte 3      wheel
    byte 4      AC pan (horizontal scroll)
    bytes 5-7   padding
"""

import sys
import struct


def load_frames(path):
    data = open(path, "rb").read()
    # Detect an xxd/hexdump-style text dump: printable ASCII with "0000....:"
    sample = data[:200]
    textual = b":" in sample and all(32 <= c < 127 or c in (9, 10, 13) for c in sample)
    if not textual:
        return data
    out = bytearray()
    for line in data.decode("ascii", "replace").splitlines():
        if not line.strip():
            continue
        if ":" in line:
            line = line.split(":", 1)[1]
        else:
            continue
        line = line.replace(".", " ")  # xxd ascii column, if present
        for tok in line.split():
            if len(tok) == 4 and all(c in "0123456789abcdefABCDEF" for c in tok):
                out += bytes.fromhex(tok)
            elif len(tok) == 2 and all(c in "0123456789abcdefABCDEF" for c in tok):
                out += bytes.fromhex(tok)
    return bytes(out)


def decode(buf):
    """Split the stream into reports. Returns list of dicts."""
    frames, i = [], 0
    while i < len(buf):
        rid = buf[i]
        if rid == 0x04 and i + 14 <= len(buf):
            p = buf[i + 1:i + 14]
            frames.append({
                "id": 4,
                "valid": p[0] & 1,
                "tip": (p[0] >> 1) & 1,
                "contact": (p[0] >> 4) & 0xF,
                "x": struct.unpack_from("<H", p, 1)[0],
                "y": struct.unpack_from("<H", p, 3)[0],
                "scan": struct.unpack_from("<H", p, 5)[0],
                "count": p[7],
                "button": p[8] & 1,
                "reserved": p[9:13].hex(" "),
                "new": True,
            })
            i += 14
        elif rid == 0x01 and i + 9 <= len(buf):
            p = buf[i + 1:i + 9]
            frames.append({
                "id": 1,
                "b1": p[0] & 1,
                "b2": (p[0] >> 1) & 1,
                "dx": struct.unpack_from("<b", p, 1)[0],
                "dy": struct.unpack_from("<b", p, 2)[0],
                "wheel": struct.unpack_from("<b", p, 3)[0],
                "pan": struct.unpack_from("<b", p, 4)[0],
                "new": True,
            })
            i += 9
        else:
            frames.append({"id": rid, "new": False})
            i += 1
    return frames


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    buf = load_frames(sys.argv[1])
    frames = decode(buf)
    touch = [f for f in frames if f["id"] == 4 and f["new"]]
    mouse = [f for f in frames if f["id"] == 1 and f["new"]]
    lost = sum(1 for f in frames if not f["new"])

    print(f"bytes       : {len(buf)}")
    print(f"report 0x04 : {len(touch)} touchpad frames")
    print(f"report 0x01 : {len(mouse)} mouse frames")
    print(f"unparsed    : {lost} byte(s)")
    if not touch:
        return 0

    print("\n  #  valid tip con     X     Y  scan   cnt btn  reserved")
    prev = None
    dts = []
    for n, f in enumerate(touch):
        if prev is not None:
            dt = (f["scan"] - prev["scan"]) & 0xFFFF
            if 0 < dt < 1000:
                dts.append(dt)
        prev = f
        if n < 24 or n >= len(touch) - 3:
            print(f"{n:3d}   {f['valid']:^5} {f['tip']:^3} {f['contact']:3d}"
                  f" {f['x']:5d} {f['y']:5d} {f['scan']:5d} {f['count']:5d}"
                  f"  {f['button']:^3}  {f['reserved']}")
        elif n == 24:
            print(" ...")

    xs = [f["x"] for f in touch]
    ys = [f["y"] for f in touch]
    print(f"\nX range  : {min(xs)}..{max(xs)}   (sensor 0..3200)")
    print(f"Y range  : {min(ys)}..{max(ys)}   (sensor 0..2198)")
    print(f"contacts : {sorted(set(f['contact'] for f in touch))}")
    print(f"count    : {sorted(set(f['count'] for f in touch))}")
    print(f"tip      : {sorted(set(f['tip'] for f in touch))}")
    if dts:
        dts_sorted = sorted(dts)
        med = dts_sorted[len(dts_sorted) // 2]
        print(f"\nScanTime step: min {min(dts)} median {med} max {max(dts)} x100us"
              f"  -> ~{10000 / med:.0f} Hz median report rate" if med else "")
    return 0


if __name__ == "__main__":
    sys.exit(main())
