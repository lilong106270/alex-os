#!/bin/sh
# O33a host test driver: generates independent vectors with openssl +
# python3, compiles and runs tools/test_tls_host.c, then has openssl
# decrypt the RSA ciphertext the C code produced.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
V=/tmp/tlsvec
rm -rf "$V"; mkdir -p "$V"

# RSA key + signature over the fixed message
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out "$V/key.pem" 2>/dev/null
printf 'LongOS TLS test message' > "$V/msg.txt"
openssl dgst -sha256 -sign "$V/key.pem" -out "$V/sig.bin" "$V/msg.txt"
# modulus as raw bytes via python DER walk of the public key
openssl rsa -in "$V/key.pem" -pubout -out "$V/pub.pem" 2>/dev/null
python3 - "$V" <<'PYEOF'
import sys, hashlib, hmac as hmac_mod, base64, subprocess
V = sys.argv[1]
der = subprocess.check_output(["openssl", "rsa", "-in", V + "/key.pem", "-modulus", "-noout"]).decode().strip()
mod = bytes.fromhex(der.split("=", 1)[1])
open(V + "/mod.bin", "wb").write(mod)
mx = bytes(range(1, 200))
open(V + "/mx.bin", "wb").write(mx.rjust(len(mod), b"\0")[-len(mod):] if len(mx) >= len(mod) else mx)
base = int.from_bytes(mx, "big") % int.from_bytes(mod, "big")
open(V + "/mx.bin", "wb").write(base.to_bytes(len(mod), "big"))
open(V + "/mx_expect.bin", "wb").write(pow(base, 65537, int.from_bytes(mod, "big")).to_bytes(len(mod), "big"))
# PRF P_hash(SHA-256) cross-check
secret, seed = bytes(range(1, 9)), b"test label" + bytes([9, 10, 11, 12])
out, a = b"", hmac_mod.new(secret, seed, hashlib.sha256).digest()
while len(out) < 64:
    out += hmac_mod.new(secret, a + seed, hashlib.sha256).digest()
    a = hmac_mod.new(secret, a, hashlib.sha256).digest()
open(V + "/prf.hex", "w").write(out[:64].hex())
PYEOF

# CA + leaf (SAN: example.com, *.test.local) + a self-signed cert
openssl req -x509 -newkey rsa:2048 -keyout "$V/ca.key" -out "$V/ca.crt" -days 30 -nodes \
    -subj "/CN=LongOS Test CA" 2>/dev/null
openssl req -newkey rsa:2048 -keyout "$V/leaf.key" -out "$V/leaf.csr" -nodes \
    -subj "/CN=example.com" 2>/dev/null
printf 'subjectAltName=DNS:example.com,DNS:*.test.local\n' > "$V/ext.cnf"
openssl x509 -req -in "$V/leaf.csr" -CA "$V/ca.crt" -CAkey "$V/ca.key" -CAcreateserial \
    -out "$V/leaf.crt" -days 30 -extfile "$V/ext.cnf" 2>/dev/null
openssl req -x509 -newkey rsa:2048 -keyout "$V/ss.key" -out "$V/ss.crt" -days 30 -nodes \
    -subj "/CN=self.test" 2>/dev/null
openssl x509 -in "$V/ca.crt" -outform DER -out "$V/ca.der"
openssl x509 -in "$V/leaf.crt" -outform DER -out "$V/leaf.der"
openssl x509 -in "$V/ss.crt" -outform DER -out "$V/ss.der"

clang -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
    "$ROOT/tools/test_tls_host.c" "$ROOT/src/bignum.c" "$ROOT/src/rsa.c" \
    "$ROOT/src/aes.c" "$ROOT/src/hmac.c" "$ROOT/src/x509.c" \
    "$ROOT/src/sha256.c" "$ROOT/src/sha512.c" "$ROOT/src/ec.c" -o /tmp/test_tls_host
/tmp/test_tls_host

# the C-produced RSA ciphertext must decrypt back to the premaster blob
openssl pkeyutl -decrypt -inkey "$V/key.pem" -in "$V/enc.bin" -out "$V/pm_dec.bin" -pkeyopt rsa_padding_mode:pkcs1
cmp "$V/pm.bin" "$V/pm_dec.bin"
echo "RSA DECRYPT CROSS-CHECK: ok"
echo "TLS HOST SUITE: PASS"
