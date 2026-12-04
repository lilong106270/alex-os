#!/bin/sh
# O213 host test driver: P-384 chain verification on the o213 test
# assets (~/workspace/.scratch-o61/o213-tls/). Copies the DERs, anchors
# coordinates / r,s / serials with python3 cryptography, then compiles
# and runs tools/test_x509p384_host.c.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
V=/tmp/x509p384vec
rm -rf "$V"; mkdir -p "$V"
TLS=~/workspace/.scratch-o61/o213-tls
cp "$TLS/root384.der" "$TLS/leaf384.der" "$TLS/leaf384_sha256.der" "$TLS/responder384.der" "$V/"

PYTHONPATH="$ROOT/../../../.pylibs" python3 - "$V" <<'PYEOF'
import sys
from cryptography import x509
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
V = sys.argv[1]
def load(name):
    return x509.load_der_x509_certificate(open(V + "/" + name + ".der", "rb").read())
def W(name, data):
    open(V + "/" + name, "wb").write(data)
def i48(x):
    return x.to_bytes(48, "big")
root = load("root384"); leaf = load("leaf384"); leaf256 = load("leaf384_sha256"); resp = load("responder384")
for cert, tag in ((root, "root"), (leaf, "leaf"), (resp, "resp")):
    nums = cert.public_key().public_numbers()
    W(tag + "_x.bin", i48(nums.x)); W(tag + "_y.bin", i48(nums.y))
r, s = decode_dss_signature(leaf.signature)
W("leaf_r.bin", i48(r)); W("leaf_s.bin", i48(s))
W("root_serial.txt", ("%x" % root.serial_number).encode())
W("leaf_serial.txt", ("%x" % leaf.serial_number).encode())
# spki_pub: BIT STRING value bytes of the subjectPublicKey (0x04||X||Y)
W("leaf_spki.bin", leaf.public_key().public_bytes(
    __import__("cryptography.hazmat.primitives.serialization", fromlist=["Encoding"]).Encoding.X962,
    __import__("cryptography.hazmat.primitives.serialization", fromlist=["PublicFormat"]).PublicFormat.UncompressedPoint))
print("python anchor: root/leaf/resp coords + leaf r/s + serials written")
PYEOF

if command -v clang >/dev/null 2>&1; then CC=clang; else CC=cc; fi  # clang absent after a VM changeover; cc is equivalent here
"$CC" -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
    "$ROOT/tools/test_x509p384_host.c" "$ROOT/src/bignum.c" "$ROOT/src/rsa.c" \
    "$ROOT/src/x509.c" "$ROOT/src/sha256.c" "$ROOT/src/sha512.c" \
    "$ROOT/src/ec.c" "$ROOT/src/ec384.c" -o /tmp/test_x509p384_host
/tmp/test_x509p384_host
echo "X509P384 HOST SUITE: PASS"
