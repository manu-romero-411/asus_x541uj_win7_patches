#!/usr/bin/env bash
# package.sh -- compila el driver y deja lista la carpeta que publica la accion.
#
#   ./scripts/package.sh                    (usa WDK_INC/WDK_LIB del entorno)
#   WDK_INC=... WDK_LIB=... ./scripts/package.sh
#
# Hace dos compilaciones del mismo codigo: la de distribucion, sin log, y la de
# diagnostico, con log. Despues las copia a i2c-driver/release/, genera
# SHA256SUMS.txt y te dice que falta por hacer (commit y push).
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
driver="$repo/i2c-driver/driver"
release="$repo/i2c-driver/release"
build="${BUILD_DIR:-$repo/build}"

: "${WDK_INC:?set WDK_INC to the extracted WDK 7.1 inc directory}"
: "${WDK_LIB:?set WDK_LIB to the extracted WDK 7.1 lib directory}"

sign_args=()
if [[ -n "${SIGN_KEY:-}" && -n "${SIGN_CERT:-}" ]]; then
    sign_args=(--sign "$SIGN_KEY" "$SIGN_CERT")
fi

mkdir -p "$build"

echo "== distribucion (sin log) =="
EXTRA_CFLAGS="-DELAN_QUIET" "$driver/build-linux.sh" "$build/quiet" "${sign_args[@]}"

echo "== diagnostico (con log) =="
"$driver/build-linux.sh" "$build/diag" "${sign_args[@]}"

install -m 0755 "$build/quiet/elan1200.sys"     "$release/elan1200.sys"
install -m 0755 "$build/diag/elan1200.sys"      "$release/elan1200-diag.sys"

# los .bat llevan dentro el hash del binario que instalan: hay que refrescarlo
echo "== actualizando los hashes de los .bat =="
python3 - "$release" <<'PY'
import hashlib, re, sys, os
rel = sys.argv[1]
h = {n: hashlib.sha256(open(os.path.join(rel, n), 'rb').read()).hexdigest().upper()
     for n in ("elan1200.sys", "elan1200-diag.sys")}
for name, key in (("INSTALAR.bat", "elan1200.sys"),
                  ("1-instalar-y-arrancar.bat", "elan1200-diag.sys")):
    path = os.path.join(rel, name)
    if not os.path.exists(path):
        continue
    data = open(path, 'rb').read().decode('ascii')
    data = re.sub(r'set EXPECTED=[0-9A-F]+', 'set EXPECTED=' + h[key], data)
    open(path, 'wb').write(data.encode('ascii'))
    print(f"  {name}: {h[key]}")
PY

echo "== SHA256SUMS.txt =="
(
    cd "$release"
    : > SHA256SUMS.txt
    for f in $(find . -type f ! -name SHA256SUMS.txt | sed 's#^\./##' | sort); do
        if [ "$f" = "SHA256SUMS.txt" ]; then continue; fi
        sha256sum "$f" >> SHA256SUMS.txt
    done
    cat SHA256SUMS.txt
)

echo
echo "Listo. Ahora:"
echo "    git add -A && git commit -m 'i2c-driver: ...' && git push"
echo "y la accion publica la release con fecha y hora, borrando la anterior."
