#!/usr/bin/env bash
# build-linux.sh -- cross-compile the ELAN1200 driver on Linux, no Windows, no WDK setup.
#
# Requirements:
#   * zig (any recent release; it bundles clang and lld-link)
#       pip install ziglang        # or: https://ziglang.org/download/
#   * a WDK 7.1 header+library tree extracted from the ISO (see BUILDING.md, Path C)
#   * python3 (only for the optional header-case fixup and the PE sanity check)
#
# Usage:
#   WDK_INC=/path/to/wdk/inc WDK_LIB=/path/to/wdk/lib ./build-linux.sh [outdir] [--sign key.pem cert.pem]
#
# Output: <outdir>/elan1200.sys  (PE32+ native, x64, imports only ntoskrnl/HAL)
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
outdir="$here/build"
sign_key=""
sign_cert=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --sign)  sign_key="${2:?--sign needs key.pem cert.pem}"; sign_cert="${3:?--sign needs key.pem cert.pem}"; shift 3 ;;
        --help|-h) sed -n '2,20p' "$0"; exit 0 ;;
        *) outdir="$1"; shift ;;
    esac
done
: "${WDK_INC:?set WDK_INC to the extracted WDK 7.1 inc directory}"
: "${WDK_LIB:?set WDK_LIB to the extracted WDK 7.1 lib directory (taken from libs_x64fre)}"

ZIG="${ZIG:-}"
if [[ -z "$ZIG" ]]; then
    if command -v zig >/dev/null 2>&1; then
        ZIG="$(command -v zig)"
    else
        ZIG="$(python3 -c 'import ziglang, os; print(os.path.join(os.path.dirname(ziglang.__file__), "zig"))' 2>/dev/null || true)"
    fi
fi
[[ -x "$ZIG" ]] || { echo "error: zig not found (set ZIG=/path/to/zig or pip install ziglang)" >&2; exit 1; }

mkdir -p "$outdir"
cd "$outdir"

# --- 1. Windows headers are case-insensitive, Linux is not ------------------
# Every #include whose spelling differs in case from the real file gets a
# lowercase symlink next to the original.
python3 - "$WDK_INC" <<'PY'
import os, re, sys
inc = sys.argv[1]
pat = re.compile(rb'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.M)
names = set()
for root, _dirs, files in os.walk(inc):
    for f in files:
        if f.lower().endswith((".h", ".inc")):
            try:
                with open(os.path.join(root, f), "rb") as fh:
                    names.update(m.decode("latin-1") for m in pat.findall(fh.read()))
            except OSError:
                pass
made = 0
for name in names:
    path = os.path.join(inc, name.replace("\\", "/"))
    if os.path.exists(path):
        continue
    real = None
    parent = os.path.dirname(path)
    base = os.path.basename(path).lower()
    try:
        for cand in os.listdir(parent):
            if cand.lower() == base:
                real = cand
                break
    except OSError:
        continue
    if real:
        os.symlink(real, path)
        made += 1
print(f"[case] {made} include alias(es) created under {inc}")
PY

# --- 2. compile -------------------------------------------------------------
CFLAGS=(
    -target x86_64-pc-windows-msvc
    -ffreestanding -fno-builtin -fno-stack-protector -mno-red-zone
    -fms-extensions -fms-compatibility
    -Wno-nonportable-include-path -Wno-invalid-token-paste -Wno-unused-parameter
    -Wno-gnu-folding-constant -Wno-ignored-pragma-intrinsic -Wno-pragma-pack
    -Wno-visibility -Wno-microsoft-enum-forward-reference -Wno-microsoft-anon-tag
    -D_AMD64_ -DAMD64 -D_WIN64 -D_M_AMD64=100 -D_WIN32 -D_NT_TARGET_VERSION=0x0601
    -I "$WDK_INC" -I "$here"
)
# ELAN_QUIET turns every DbgPrint into nothing (see elan1200.h). The release
# build is the same source with EXTRA_CFLAGS=-DELAN_QUIET.
if [[ -n "${EXTRA_CFLAGS:-}" ]]; then
    # shellcheck disable=SC2206
    CFLAGS+=(${EXTRA_CFLAGS})
fi

echo "[cc] elan1200.c"
"$ZIG" clang "${CFLAGS[@]}" -c -o elan1200.obj "$here/elan1200.c"
echo "[cc] dwi2c.c"
"$ZIG" clang "${CFLAGS[@]}" -c -o dwi2c.obj "$here/dwi2c.c"
echo "[as] pio_x64.s"
"$ZIG" clang -target x86_64-pc-windows-msvc -c -o pio.obj "$here/pio_x64.s"

# --- 3. link ----------------------------------------------------------------
# /DRIVER + /SUBSYSTEM:NATIVE => PE32+ image with subsystem 1 (native/driver).
# /DLL is NOT optional: the Windows loader (MiVerifyImageHeader) rejects native
# images that do not carry IMAGE_FILE_DLL, and "sc start" then fails with
# error 193 (STATUS_INVALID_IMAGE_FORMAT) before a single line of the driver
# runs. Real WDK-built x64 drivers show characteristics 0x2022 and image base
# 0x180000000; the same flags here produce exactly that.
echo "[link] elan1200.sys"
"$ZIG" lld-link \
    /NODEFAULTLIB /DLL /DRIVER /SUBSYSTEM:NATIVE /ENTRY:DriverEntry /MACHINE:X64 \
    /OPT:REF /RELEASE \
    /OUT:elan1200.sys elan1200.obj dwi2c.obj pio.obj \
    "$WDK_LIB/ntoskrnl.lib" "$WDK_LIB/hal.lib" "$WDK_LIB/BufferOverflowK.lib"

# --- 4. sanity check --------------------------------------------------------
python3 - elan1200.sys <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read()
pe = struct.unpack_from("<I", d, 0x3C)[0]
machine, nsec = struct.unpack_from("<HH", d, pe + 4)
opt = pe + 24
magic = struct.unpack_from("<H", d, opt)[0]
subsys = struct.unpack_from("<H", d, opt + 68)[0]
assert machine == 0x8664, "not x64"
assert magic == 0x20B, "not PE32+"
assert subsys == 1, f"subsystem {subsys} != NATIVE"
print(f"[ok] {sys.argv[1]}: {len(d)} bytes, machine 0x{machine:04x}, PE32+ native, {nsec} sections")
PY

# --- 5. optional signing ----------------------------------------------------
if [[ -n "$sign_key" ]]; then
    python3 "$here/../../tools/authenticode_sign.py" elan1200.sys "$sign_key" "$sign_cert"
fi

echo "done: $outdir/elan1200.sys"

# --- 6. the PE checksum must be valid -----------------------------------------
# The kernel validates OptionalHeader.CheckSum of every image loaded through
# NtLoadDriver and fails with STATUS_IMAGE_CHECKSUM_MISMATCH (0xC0000221 ->
# "error 193") when it does not match. Signing appends to the file, so the
# checksum has to be recomputed afterwards; this is a hard gate, not advice.
python3 "$here/../../tools/pe_checksum.py" --check elan1200.sys
