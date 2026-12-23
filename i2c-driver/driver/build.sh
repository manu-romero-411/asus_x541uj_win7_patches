#!/usr/bin/env bash
# build.sh -- cross-compile elan1200.sys (Windows 7 x64) on Linux.
#
# Needs python3 and `pip install ziglang`, nothing else: zig carries clang,
# lld-link, and the mingw-w64 driver headers and ntoskrnl/hal export lists, so
# there is no WDK to download.
#
# Usage: ./build.sh [outdir]
#        EXTRA_CFLAGS=-DELAN_QUIET ./build.sh out/quiet     (no log inside)
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
out="${1:-$here/build}"

zig="${ZIG:-$(python3 -c 'import os, ziglang; print(os.path.join(os.path.dirname(ziglang.__file__), "zig"))')}"
libc="$(dirname "$zig")/lib/libc"

mkdir -p "$out"

cflags=(
    -target x86_64-windows.win7-gnu -DNTDDI_VERSION=0x06010000
    -isystem "$libc/include/any-windows-any/ddk"
    -std=gnu11 -O2 -ffreestanding -fno-stack-protector -mno-red-zone
    -Wall -Wextra -Werror
)
read -r -a extra <<<"${EXTRA_CFLAGS:-}"

objects=()
for source in elan1200 dwi2c settings touch; do
    echo "[cc] $source.c"
    "$zig" cc "${cflags[@]}" "${extra[@]}" -c -o "$out/$source.obj" "$here/$source.c"
    objects+=("$out/$source.obj")
done

libraries=()
for library in ntoskrnl hal; do
    "$zig" dlltool -m i386:x86-64 -d "$libc/mingw/lib64/$library.def" -l "$out/$library.lib"
    libraries+=("$out/$library.lib")
done

# /DLL is not optional: the kernel loader refuses a native image without it
# (error 193). /RELEASE fills in the checksum, which it also insists on.
echo "[link] elan1200.sys"
"$zig" lld-link /NOLOGO /NODEFAULTLIB /DLL /DRIVER /SUBSYSTEM:NATIVE,6.01 \
    /ENTRY:DriverEntry /MACHINE:X64 /OPT:REF /RELEASE \
    /OUT:"$out/elan1200.sys" "${objects[@]}" "${libraries[@]}"

python3 "$here/../../tools/pe_checksum.py" --check "$out/elan1200.sys"
