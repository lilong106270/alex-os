#!/bin/sh
# O213 host test driver: OCSP stapling verification on the o213 test
# assets (~/workspace/.scratch-o61/o213-tls/). Copies the DERs,
# anchors each response's status/serial with python3 cryptography,
# then compiles and runs tools/test_ocsp_host.c.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
V=/tmp/ocspvec
rm -rf "$V"; mkdir -p "$V"
TLS=~/workspace/.scratch-o61/o213-tls
cp "$TLS/root384.der" "$TLS/leaf384.der" "$TLS/leaf384_sha256.der" "$TLS/responder384.der" \
   "$TLS/ocsp_good.der" "$TLS/ocsp_expired.der" "$TLS/ocsp_revoked.der" \
   "$TLS/ocsp_wrong_serial.der" "$TLS/ocsp_good_bykey.der" "$TLS/ocsp_delegated.der" "$V/"

PYTHONPATH="$ROOT/../../../.pylibs" python3 - "$V" <<'PYEOF'
import sys
from cryptography.x509 import ocsp
V = sys.argv[1]
for name in ("ocsp_good", "ocsp_expired", "ocsp_revoked",
             "ocsp_wrong_serial", "ocsp_good_bykey", "ocsp_delegated"):
    r = ocsp.load_der_ocsp_response(open(V + "/" + name + ".der", "rb").read())
    print(f"{name}: status={r.response_status.name} "
          f"serial={r.serial_number:#x} cert_status={r.certificate_status.name} "
          f"this={r.this_update} next={r.next_update}")
PYEOF

if command -v clang >/dev/null 2>&1; then CC=clang; else CC=cc; fi  # clang absent after a VM changeover; cc is equivalent here
"$CC" -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
    "$ROOT/tools/test_ocsp_host.c" "$ROOT/src/bignum.c" "$ROOT/src/rsa.c" \
    "$ROOT/src/x509.c" "$ROOT/src/sha1.c" "$ROOT/src/sha256.c" "$ROOT/src/sha512.c" \
    "$ROOT/src/ec.c" "$ROOT/src/ec384.c" "$ROOT/src/ocsp.c" -o /tmp/test_ocsp_host
/tmp/test_ocsp_host
echo "OCSP HOST SUITE: PASS"
