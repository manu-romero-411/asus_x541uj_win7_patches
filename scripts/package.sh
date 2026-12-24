#!/usr/bin/env bash
# package.sh -- builds, tests, signs and zips everything a release carries. The
# release workflow runs this, so what it publishes can be reproduced here.
#
#   pip install -r i2c-driver/requirements.txt
#   ./scripts/package.sh [version]
#
#   build/x541uj_win7_touchpad_driver_<version>.zip
#   build/x541uj_win7_acpi_driver_<version>.zip      without acpi.sys: it is Microsoft's
#   build/x541uj_win7_clock_sync_<version>.zip
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
driver="$repo/i2c-driver/driver"
build="$repo/build"
version="${1:-dev}"
package="$build/x541uj_win7_touchpad_driver_$version"
acpi="$build/x541uj_win7_acpi_driver_$version"
clock="$build/x541uj_win7_clock_sync_$version"

rm -rf "$build"
mkdir -p "$package/diag" "$acpi" "$clock"

"$driver/build.sh" "$build/diag"
EXTRA_CFLAGS=-DELAN_QUIET "$driver/build.sh" "$build/quiet"

ELAN_SYS="$build/diag/elan1200.sys" python3 -m unittest discover -s "$repo/i2c-driver/tests"
python3 -m unittest discover -s "$repo/acpi_driver/tests"

# A key per build, thrown away at the end: whoever installs the certificate as
# trusted trusts these two files, and nobody can sign a third one with it. SHA-1
# all the way: a Windows 7 without KB3033929 does not understand anything newer.
key="$(mktemp)"
trap 'rm -f "$key"' EXIT
openssl req -x509 -newkey rsa:2048 -nodes -sha1 -days 3650 \
    -subj "/CN=ELAN1200 Test Signing/O=asus_x541uj_win7_patches" \
    -addext "keyUsage=critical,digitalSignature,keyCertSign" \
    -addext "extendedKeyUsage=codeSigning" \
    -keyout "$key" -out "$build/elan1200.pem" 2>/dev/null
openssl x509 -in "$build/elan1200.pem" -outform DER -out "$package/elan1200.cer"

for kind in quiet diag; do
    python3 "$repo/tools/authenticode_sign.py" "$build/$kind/elan1200.sys" "$key" "$build/elan1200.pem"
    python3 "$repo/tools/pe_checksum.py" --check "$build/$kind/elan1200.sys"
    if command -v osslsigncode >/dev/null; then
        osslsigncode verify -CAfile "$build/elan1200.pem" "$build/$kind/elan1200.sys" >/dev/null
    fi
done

cp -r "$repo/i2c-driver/release/." "$package/"
cp "$build/quiet/elan1200.sys" "$package/"
cp "$build/diag/elan1200.sys" "$package/diag/"
for folder in "$package" "$package/diag"; do
    sed 's/$/\r/' "$driver/elan1200.inf" >"$folder/elan1200.inf"
done
sed 's/$/\r/' "$driver/elan1200-pad.inf" >"$package/elan1200-pad.inf"

cp -r "$repo/acpi_driver/"{README.md,LICENSE,acpi_patch.py,docs,windows} "$acpi/"
cp "$repo/clock_sync/"* "$repo/LICENSE" "$clock/"
# The Notepad of Windows 7 does not understand Unix line ends.
find "$acpi" "$clock" \( -name '*.md' -o -name LICENSE \) -exec sed -i 's/$/\r/' {} +

for folder in "$package" "$acpi" "$clock"; do
    (cd "$folder" && find . -type f -print0 | sort -z |
        xargs -0 sha256sum >"$build/SHA256SUMS.txt" && mv "$build/SHA256SUMS.txt" .)
    (cd "$build" && python3 -m zipfile -c "$folder.zip" "${folder##*/}")
    echo "$folder.zip"
done
