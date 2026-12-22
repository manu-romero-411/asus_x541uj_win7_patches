#!/usr/bin/env python3
"""Check or fix the PE header checksum of an image.

The Windows kernel validates the CheckSum field of every image it loads via
NtLoadDriver; a stale value (or 0) makes the load fail with
STATUS_IMAGE_CHECKSUM_MISMATCH (0xC0000221), which the service manager reports
as error 193 - exactly like a corrupt or wrong-architecture image, and nothing
of the driver ever runs.

The algorithm is the one imagehlp!CheckSumMappedFile uses: a 16-bit one's
complement sum over the whole file (the 4 check-sum bytes treated as zero),
plus the file length. The certificate table IS part of the sum, so signing a
file invalidates it: the checksum has to be recomputed after signing.

Command syntax:
  python3 pe_checksum.py --check file.sys [file.sys ...]
  python3 pe_checksum.py --fix   file.sys [file.sys ...]
  python3 pe_checksum.py --dump  file.sys
"""

import struct
import sys


def _checksum_off(data):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    return pe + 24 + 64


def compute(data):
    """Sum over `data` with the CheckSum field taken as zero."""
    off = _checksum_off(data)
    buf = bytearray(data)
    buf[off:off + 4] = b"\0\0\0\0"
    n = len(buf)
    if n % 2:
        buf += b"\0"
    s = 0
    for off_i in range(0, len(buf), 2):
        s += buf[off_i] | (buf[off_i + 1] << 8)
        s = (s & 0xFFFF) + (s >> 16)
    s = (s & 0xFFFF) + (s >> 16)
    return (s + n) & 0xFFFFFFFF


def stored(data):
    return struct.unpack_from("<I", data, _checksum_off(data))[0]


def fix(path):
    with open(path, "rb") as f:
        data = bytearray(f.read())
    before = stored(data)
    good = compute(data)
    struct.pack_into("<I", data, _checksum_off(data), good)
    with open(path, "wb") as f:
        f.write(data)
    return before, good


def check(path):
    with open(path, "rb") as f:
        data = f.read()
    return stored(data), compute(data)


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    mode, paths = argv[1], argv[2:]
    rc = 0
    for p in paths:
        st, good = check(p)
        if mode == "--fix":
            before, after = fix(p)
            print(f"{p}: 0x{before:08x} -> 0x{after:08x}  (calc 0x{good:08x})")
        elif mode == "--check":
            ok = st == good
            print(f"{p}: stored 0x{st:08x} calc 0x{good:08x}  {'OK' if ok else 'MISMATCH'}")
            if not ok:
                rc = 1
        elif mode == "--dump":
            print(f"{p}: stored 0x{st:08x} calc 0x{good:08x}")
        else:
            print(__doc__)
            return 2
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
