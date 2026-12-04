#!/bin/sh
# O163 step 1 host test driver: generates independent vectors with
# openssl (P-256 key + ECDSA signature) and python3 (pure-python
# integer EC arithmetic for base_mul / ECDH expectations), compiles
# and runs tools/test_ec_host.c.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
V=/tmp/ecvec
rm -rf "$V"; mkdir -p "$V"

# openssl P-256 key + ECDSA/SHA-256 signature over the fixed message
openssl ecparam -name prime256v1 -genkey -noout -out "$V/ec_key.pem" 2>/dev/null
printf 'LongOS EC test message' > "$V/msg.txt"
openssl dgst -sha256 -sign "$V/ec_key.pem" -out "$V/sig.der" "$V/msg.txt"

python3 - "$V" <<'PYEOF'
import sys, hashlib, subprocess, secrets
V = sys.argv[1]
p  = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
a  = p - 3
Gx = 0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296
Gy = 0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5
n  = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
G  = (Gx, Gy)

def add(P, Q):
    if P is None: return Q
    if Q is None: return P
    x1, y1 = P; x2, y2 = Q
    if x1 == x2 and y1 != y2: return None
    if P == Q:
        if y1 == 0: return None
        lam = (3 * x1 * x1 + a) * pow(2 * y1, -1, p) % p
    else:
        lam = (y2 - y1) * pow(x2 - x1, -1, p) % p
    x3 = (lam * lam - x1 - x2) % p
    return (x3, (lam * (x1 - x3) - y1) % p)

def mul(k, P):
    R = None
    while k:
        if k & 1: R = add(R, P)
        P = add(P, P); k >>= 1
    return R

def W(name, data):
    open(V + "/" + name, "wb").write(data)
def i32(x): return x.to_bytes(32, "big")

W("gx.bin", i32(Gx)); W("gy.bin", i32(Gy)); W("n.bin", i32(n))

# 1. base_mul expectations: k = 1, 2, random
for tag, k in (("1", 1), ("2", 2)):
    x, y = mul(k, G)
    W("k%s.bin" % tag, i32(k)); W("k%s_x.bin" % tag, i32(x)); W("k%s_y.bin" % tag, i32(y))
while True:
    kr = int.from_bytes(secrets.token_bytes(32), "big")
    if 1 <= kr < n: break
x, y = mul(kr, G)
W("kr.bin", i32(kr)); W("kr_x.bin", i32(x)); W("kr_y.bin", i32(y))

# 2. openssl public key coordinates from the text dump (pub: block)
txt = subprocess.check_output(["openssl", "ec", "-in", V + "/ec_key.pem",
                               "-text", "-noout"]).decode()
hexbytes = []
in_pub = False
for line in txt.splitlines():
    if line.startswith("pub:"):
        in_pub = True; continue
    if in_pub:
        if not line.startswith("    "): break
        hexbytes += [t for t in line.strip().split(":") if t]
raw = bytes(int(t, 16) for t in hexbytes)
assert len(raw) == 65 and raw[0] == 4, "unexpected pub key encoding"
W("pub_x.bin", raw[1:33]); W("pub_y.bin", raw[33:65])

# DER ECDSA signature -> fixed 32-byte r, s
der = open(V + "/sig.der", "rb").read()
assert der[0] == 0x30
i = 2
if der[1] & 0x80:                       # long-form length (unlikely here)
    i = 2 + (der[1] & 0x7F)
def rd_int(d, i):
    assert d[i] == 0x02
    ln = d[i + 1]
    return int.from_bytes(d[i + 2:i + 2 + ln], "big"), i + 2 + ln
r, i = rd_int(der, i); s, i = rd_int(der, i)
W("r.bin", i32(r)); W("s.bin", i32(s))

msg = open(V + "/msg.txt", "rb").read()
W("digest.bin", hashlib.sha256(msg).digest())
W("digest2.bin", hashlib.sha256(b"some other message").digest())

# 6. ECDH expectations: two private scalars, shared x from pure python
def rand_scalar():
    while True:
        d = int.from_bytes(secrets.token_bytes(32), "big")
        if 1 <= d < n: return d
da, db = rand_scalar(), rand_scalar()
pa, pb = mul(da, G), mul(db, G)
sh = mul(da, pb)
assert sh == mul(db, pa)
W("priv_a.bin", i32(da)); W("priv_b.bin", i32(db))
W("puba_x.bin", i32(pa[0])); W("puba_y.bin", i32(pa[1]))
W("pubb_x.bin", i32(pb[0])); W("pubb_y.bin", i32(pb[1]))
W("shared.bin", i32(sh[0]))
print("vectors generated in", V)
PYEOF

clang -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
    "$ROOT/tools/test_ec_host.c" "$ROOT/src/ec.c" -o /tmp/test_ec_host
/tmp/test_ec_host
echo "EC HOST SUITE: PASS"
