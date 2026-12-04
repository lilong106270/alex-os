#!/bin/sh
# O163 step 4 host test driver: generates the certificate set with
# openssl (EC CA + EC leaves incl. an ECDSA-SHA384 one, an RSA CA
# issuing an EC leaf, a second EC CA as the wrong issuer, and a
# P-384 CA chain), cross-checks coordinates / r,s / chain verdicts
# with python3 cryptography as an independent anchor, then compiles
# and runs tools/test_x509ec_host.c.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
V=/tmp/x509ecvec
rm -rf "$V"; mkdir -p "$V"
cd "$V"

printf 'subjectAltName=DNS:example.com,DNS:*.test.local\n' > ext.cnf

# EC CA (P-256, ecdsa-with-SHA256 self-signed) + a wrong EC CA
openssl ecparam -name prime256v1 -genkey -noout -out ecca.key 2>/dev/null
openssl req -x509 -new -key ecca.key -out ecca.crt -days 30 -nodes \
    -subj "/CN=LongOS EC Test CA" -sha256 2>/dev/null
openssl ecparam -name prime256v1 -genkey -noout -out wrongca.key 2>/dev/null
openssl req -x509 -new -key wrongca.key -out wrongca.crt -days 30 -nodes \
    -subj "/CN=LongOS Wrong CA" -sha256 2>/dev/null

# EC leaf (SAN example.com) issued by the EC CA, SHA256 and SHA384
openssl ecparam -name prime256v1 -genkey -noout -out leaf.key 2>/dev/null
openssl req -new -key leaf.key -out leaf.csr -subj "/CN=example.com" 2>/dev/null
openssl x509 -req -in leaf.csr -CA ecca.crt -CAkey ecca.key -CAcreateserial \
    -out leaf.crt -days 30 -extfile ext.cnf 2>/dev/null
openssl ecparam -name prime256v1 -genkey -noout -out leaf384.key 2>/dev/null
openssl req -new -key leaf384.key -out leaf384.csr -subj "/CN=example.com" 2>/dev/null
openssl x509 -req -in leaf384.csr -CA ecca.crt -CAkey ecca.key -CAcreateserial \
    -out leaf384.crt -days 30 -extfile ext.cnf -sha384 2>/dev/null

# RSA CA issuing an EC leaf (mixed chain: RSA signature, EC key)
openssl req -x509 -newkey rsa:2048 -keyout rsaca.key -out rsaca.crt -days 30 \
    -nodes -subj "/CN=LongOS RSA Test CA" 2>/dev/null
openssl ecparam -name prime256v1 -genkey -noout -out leaf_rs.key 2>/dev/null
openssl req -new -key leaf_rs.key -out leaf_rs.csr -subj "/CN=example.com" 2>/dev/null
openssl x509 -req -in leaf_rs.csr -CA rsaca.crt -CAkey rsaca.key -CAcreateserial \
    -out leaf_rs.crt -days 30 -extfile ext.cnf 2>/dev/null

# P-384 self-signed CA (unsupported curve) + a P-256 leaf it issues
openssl ecparam -name secp384r1 -genkey -noout -out p384.key 2>/dev/null
openssl req -x509 -new -key p384.key -out p384ss.crt -days 30 -nodes \
    -subj "/CN=LongOS P384 CA" -sha384 2>/dev/null
openssl x509 -req -in leaf.csr -CA p384ss.crt -CAkey p384.key -CAcreateserial \
    -out leaf_p384ca.crt -days 30 -extfile ext.cnf -sha384 2>/dev/null

for c in ecca wrongca leaf leaf384 rsaca leaf_rs p384ss leaf_p384ca; do
    openssl x509 -in "$c.crt" -outform DER -out "$c.der"
done

# python cryptography anchor: subject coordinates, decoded r/s,
# and independent chain-verification verdicts
PYTHONPATH="$ROOT/../../../.pylibs" python3 - "$V" <<'PYEOF'
import sys
from cryptography import x509
from cryptography.hazmat.primitives.asymmetric import ec, padding
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
V = sys.argv[1]
def load(name):
    return x509.load_der_x509_certificate(open(V + "/" + name + ".der", "rb").read())
def W(name, data):
    open(V + "/" + name, "wb").write(data)
def i32(x):
    return x.to_bytes(32, "big")
def coords(cert, tag):
    nums = cert.public_key().public_numbers()
    W(tag + "_x.bin", i32(nums.x)); W(tag + "_y.bin", i32(nums.y))
def sig_rs(cert, tag):
    r, s = decode_dss_signature(cert.signature)
    W(tag + "_r.bin", i32(r)); W(tag + "_s.bin", i32(s))
def verify(name, cert, issuer):
    pub = issuer.public_key()
    try:
        if isinstance(pub, ec.EllipticCurvePublicKey):
            pub.verify(cert.signature, cert.tbs_certificate_bytes,
                       ec.ECDSA(cert.signature_hash_algorithm))
        else:
            pub.verify(cert.signature, cert.tbs_certificate_bytes,
                       padding.PKCS1v15(), cert.signature_hash_algorithm)
        verdicts[name] = "OK"
    except Exception:
        verdicts[name] = "FAIL"

ecca = load("ecca"); leaf = load("leaf"); leaf384 = load("leaf384")
rsaca = load("rsaca"); leaf_rs = load("leaf_rs"); wrongca = load("wrongca")
p384ss = load("p384ss"); leaf_p384ca = load("leaf_p384ca")
coords(ecca, "ecca"); coords(leaf, "leaf"); coords(leaf_rs, "leaf_rs")
sig_rs(leaf, "leaf"); sig_rs(leaf384, "leaf384")
verdicts = {}
verify("ecca_self", ecca, ecca)
verify("leaf_by_ecca", leaf, ecca)
verify("leaf384_by_ecca", leaf384, ecca)
verify("leaf_rs_by_rsaca", leaf_rs, rsaca)
verify("leaf_by_wrongca", leaf, wrongca)
verify("leaf_p384ca_math", leaf_p384ca, p384ss)
with open(V + "/pyverdicts.txt", "w") as f:
    for k, v in verdicts.items():
        f.write(k + " " + v + "\n")
print("python anchor:", verdicts)
PYEOF

if command -v clang >/dev/null 2>&1; then CC=clang; else CC=cc; fi  # clang absent after a VM changeover; cc is equivalent here
"$CC" -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
    "$ROOT/tools/test_x509ec_host.c" "$ROOT/src/bignum.c" "$ROOT/src/rsa.c" \
    "$ROOT/src/x509.c" "$ROOT/src/sha256.c" "$ROOT/src/sha512.c" \
    "$ROOT/src/ec.c" "$ROOT/src/ec384.c" -o /tmp/test_x509ec_host
/tmp/test_x509ec_host
echo "X509EC HOST SUITE: PASS"
