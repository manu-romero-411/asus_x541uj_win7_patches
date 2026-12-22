import sys

def load(path):
    txt = open(path).read().split()
    out = bytearray()
    for tok in txt:
        tok = tok.strip()
        if len(tok) == 2:
            try:
                out.append(int(tok, 16))
            except ValueError:
                pass
    return bytes(out)

USAGE_PAGES = {0x01: "GenericDesktop", 0x0D: "Digitizer", 0xFF00: "Vendor"}
DG = {0x22: "Finger", 0x42: "TipSwitch", 0x47: "Confidence", 0x48: "Width", 0x49: "Height",
      0x51: "ContactId", 0x52: "InputMode", 0x55: "ContactCountMax", 0x56: "ScanTime",
      0x57: "SurfaceWidth", 0x58: "SurfaceHeight", 0x59: "PadType", 0x60: "ButtonType",
      0x30: "X", 0x31: "Y", 0x32: "InRange", 0x33: "Touch", 0x38: "Wheel"}

def name(page, usage):
    p = USAGE_PAGES.get(page, hex(page))
    if page == 0x0D:
        return "%s.%s" % (p, DG.get(usage, hex(usage)))
    if page == 0x01:
        return "%s.%s" % (p, {0x30: "X", 0x31: "Y", 0x38: "Wheel", 0x39: "Hat"}.get(usage, hex(usage)))
    return "%s.%s" % (p, hex(usage))

b = load(sys.argv[1] if len(sys.argv) > 1 else "captures/touchpad-rdesc.hex")
i = 0
globals_ = {}
page = None
report_id = 0
size = count = 0
logmin = logmax = None
usages = []
usemin = usemax = None
reports = {}
stack = []
while i < len(b):
    pre = b[i]
    if pre == 0xFE:
        break
    dsize = [0, 1, 2, 4][pre & 3]
    typ = (pre >> 2) & 3
    tag = pre >> 4
    data = b[i + 1:i + 1 + dsize]
    i += 1 + dsize
    val = int.from_bytes(data, "little") if dsize else 0
    sval = int.from_bytes(data, "little", signed=True) if dsize else 0
    if typ == 0:            # main
        if tag == 8:        # Input
            reports.setdefault((report_id, "IN"), []).append(
                (usages[:] or ["?"], size, count, globals_.get("lmin"), globals_.get("lmax"), "const" if (val & 1) else ""))
            usages = []
        elif tag == 9:      # Output
            reports.setdefault((report_id, "OUT"), []).append(
                (usages[:] or ["?"], size, count, globals_.get("lmin"), globals_.get("lmax"), "const" if (val & 1) else ""))
            usages = []
        elif tag == 0x0B:   # Feature
            reports.setdefault((report_id, "FEAT"), []).append(
                (usages[:] or ["?"], size, count, globals_.get("lmin"), globals_.get("lmax"), "const" if (val & 1) else ""))
            usages = []
        elif tag == 0x0A:   # Collection
            stack.append({"usages": usages[:], "rid": report_id})
            usages = []
        elif tag == 0x0C:   # End collection
            if stack:
                stack.pop()
            usages = []
    elif typ == 1:          # global
        if tag == 0:        # usage page
            page = val
        elif tag == 1:
            globals_["lmin"] = sval
        elif tag == 2:
            globals_["lmax"] = sval
        elif tag == 7:
            size = val
        elif tag == 8:
            report_id = val
        elif tag == 9:
            count = val
    elif typ == 2:          # local
        if tag == 0:        # usage
            usages.append(name(page, val))
        elif tag == 1:      # usage minimum
            usemin = val
        elif tag == 2:      # usage maximum
            usemax = val
            if usemin is not None and usemax is not None and usemax - usemin < 32:
                for u in range(usemin, usemax + 1):
                    usages.append(name(page, u))
            usemin = usemax = None

for (rid, kind) in sorted(reports, key=lambda k: (k[1], k[0])):
    fields = reports[(rid, kind)]
    total = sum(f[1] * f[2] for f in fields)
    print("%-4s report 0x%02x  %3d bits / %d bytes" % (kind, rid, total, (total + 7) // 8))
    for (us, sz, cnt, lmin, lmax, extra) in fields:
        print("     %3d x %d bit  %-28s logical %s..%s %s"
              % (cnt, sz, ",".join(us)[:28] or "padding", lmin, lmax, extra))
