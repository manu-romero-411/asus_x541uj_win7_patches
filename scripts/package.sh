#!/usr/bin/env bash
# package.sh -- builds, tests, signs and zips the driver. The same thing the
# release workflow does, so what it publishes can be reproduced here.
#
#   pip install -r i2c-driver/requirements.txt
#   ./scripts/package.sh [name]          -> build/<name>.zip
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
driver="$repo/i2c-driver/driver"
build="$repo/build"
name="${1:-elan1200}"
package="$build/$name"

rm -rf "$build"
mkdir -p "$package/diag"

"$driver/build.sh" "$build/diag"
EXTRA_CFLAGS=-DELAN_QUIET "$driver/build.sh" "$build/quiet"

ELAN_SYS="$build/diag/elan1200.sys" python3 -m unittest discover -s "$repo/i2c-driver/tests"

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

(cd "$package" && find . -type f ! -name SHA256SUMS.txt -print0 | sort -z |
    xargs -0 sha256sum >"$build/SHA256SUMS.txt" && mv "$build/SHA256SUMS.txt" .)
(cd "$build" && python3 -m zipfile -c "$name.zip" "$name")
echo "$build/$name.zip"
