#!/usr/bin/env bash
# build-own.sh -- cross-compile the tiny owner driver (elanown.sys) on Linux.
#
# Same toolchain and same WDK 7.1 tree as build-linux.sh, one source file, no
# HAL, no port I/O, no threading: this image only exists so that 8086:9d61 has
# a function driver and Windows keeps it in D0.
#
# Usage:
#   WDK_INC=/path/to/wdk/inc WDK_LIB=/path/to/wdk/lib ./build-own.sh [outdir]
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
outdir="${1:-$here/build-own}"
: "${WDK_INC:?set WDK_INC to the extracted WDK 7.1 inc directory}"
: "${WDK_LIB:?set WDK_LIB to the extracted WDK 7.1 lib directory}"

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
if [[ -n "${EXTRA_CFLAGS:-}" ]]; then
    # shellcheck disable=SC2206
    CFLAGS+=(${EXTRA_CFLAGS})
fi

echo "[cc] elanown.c"
"$ZIG" clang "${CFLAGS[@]}" -c -o elanown.obj "$here/elanown.c"

echo "[link] elanown.sys"
"$ZIG" lld-link \
    /NODEFAULTLIB /DLL /DRIVER /SUBSYSTEM:NATIVE /ENTRY:DriverEntry /MACHINE:X64 \
    /OPT:REF /RELEASE \
    /OUT:elanown.sys elanown.obj \
    "$WDK_LIB/ntoskrnl.lib" "$WDK_LIB/BufferOverflowK.lib"

python3 - elanown.sys <<'PY'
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

python3 "$here/../../tools/pe_checksum.py" --check elanown.sys

echo "done: $outdir/elanown.sys"
