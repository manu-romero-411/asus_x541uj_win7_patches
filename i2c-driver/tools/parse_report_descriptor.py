#!/usr/bin/env python3
"""Minimal HID report descriptor parser.

Prints report IDs, payload sizes and usages, and byte offsets for each input
report. Enough to reason about the ELAN1200 descriptor without a full HID
stack.

Usage:
    parse_report_descriptor.py captures/touchpad-rdesc.hex
    parse_report_descriptor.py --binary captures/rdesc.bin

The input file may be a single line of hex bytes (as produced by
`cat /sys/kernel/debug/hid/.../rdesc`) or raw binary with --binary.
"""

import argparse
import sys

USAGE_PAGES = {
    0x01: "GenericDesktop", 0x05: "GameControls", 0x06: "GenericDevice",
    0x07: "Keyboard", 0x09: "Button", 0x0B: "Telephony", 0x0C: "Consumer",
    0x0D: "Digitizer", 0x0E: "Haptics", 0xFF00: "Vendor",
}

MAIN_INPUT, MAIN_OUTPUT, MAIN_FEATURE = 0x08, 0x09, 0x0B


def parse(data):
    g = {"up": 0, "rid": 0, "rsz": 0, "rcnt": 0, "lmin": 0, "lmax": 0, "uidx": 0}
    locals_ = []
    reports = {}
    i, n = 0, len(data)
    while i < n:
        item = data[i]
        i += 1
        if item == 0xFE:  # long item
            size = data[i]
            i += 2 + size
            continue
        size = [0, 1, 2, 4][item & 3]
        itype = (item >> 2) & 3
        tag = item >> 4
        payload = data[i:i + size]
        i += size
        val = int.from_bytes(payload, "little") if size else 0
        sval = int.from_bytes(payload, "little", signed=True) if size else 0

        if itype == 1:  # global
            if tag == 0:
                g["up"] = val
            elif tag == 7:
                g["rsz"] = val
            elif tag == 8:
                g["rid"] = val
            elif tag == 9:
                g["rcnt"] = val
            elif tag == 1:
                g["lmin"] = sval
            elif tag == 2:
                g["lmax"] = sval
        elif itype == 2:  # local
            if tag == 0:
                locals_.append(val)
        else:  # main
            if tag in (MAIN_INPUT, MAIN_OUTPUT, MAIN_FEATURE):
                kind = {MAIN_INPUT: "IN", MAIN_OUTPUT: "OUT", MAIN_FEATURE: "FEAT"}[tag]
                reports.setdefault((kind, g["rid"]), []).append({
                    "size": g["rsz"], "count": g["rcnt"],
                    "const": bool(val & 1), "var": bool(val & 2),
                    "lmin": g["lmin"], "lmax": g["lmax"],
                    "usages": list(locals_), "up": g["up"],
                })
                locals_ = []
            elif tag == 10:  # collection
                locals_ = []
            elif tag == 12:  # end collection
                locals_ = []
    return reports


def fmt_usage(up, usage):
    page = USAGE_PAGES.get(up, f"0x{up:04X}")
    if up == 0x09:
        return f"Button{usage}"
    return f"{page}.0x{usage:02X}"


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("path")
    ap.add_argument("--binary", action="store_true", help="file holds raw bytes")
    ap.add_argument("--offsets", action="store_true",
                    help="also print byte offsets of each input field")
    args = ap.parse_args()

    raw = open(args.path, "rb").read()
    data = raw if args.binary else bytes.fromhex(raw.decode().strip())
    reports = parse(data)

    print(f"report descriptor: {len(data)} bytes, "
          f"{sum(1 for k in reports)} reports\n")
    print(f"{'type':5} {'id':>4} {'bits':>5} {'bytes':>6}  usages")
    for key in sorted(reports):
        fields = reports[key]
        total = sum(f["size"] * f["count"] for f in fields)
        usages = []
        for f in fields:
            if f["const"]:
                usages.append(f"[{f['size'] * f['count']}b pad]")
            else:
                u = ",".join(fmt_usage(f["up"], x) for x in f["usages"][:3]) or "?"
                usages.append(f"{u}x{f['count']}@{f['size']}b")
        print(f"{key[0]:5} 0x{key[1]:02X} {total:5d} {total / 8:6.1f}  "
              f"{' '.join(usages)[:110]}")

    if args.offsets:
        for key in sorted(reports):
            if key[0] != "IN":
                continue
            print(f"\nreport 0x{key[1]:02X} layout")
            bit = 0
            for f in reports[key]:
                label = f"{f['size'] * f['count']}b"
                if f["const"]:
                    label += " padding"
                else:
                    names = ",".join(fmt_usage(f["up"], x) for x in f["usages"])
                    label += f" {names} ({f['lmin']}..{f['lmax']})"
                print(f"  bit {bit:3d} .. {bit + f['size'] * f['count'] - 1:3d}"
                      f"  byte {bit // 8:2d}  {label}")
                bit += f["size"] * f["count"]
    return 0


if __name__ == "__main__":
    sys.exit(main())
