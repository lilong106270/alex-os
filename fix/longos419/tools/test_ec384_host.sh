#!/bin/sh
# O213 host test driver: generates independent vectors with openssl
# (P-384 key + ECDSA/SHA-384 signatures) and python3 (pure-python
# integer EC arithmetic for base_mul / ECDH expectations), cross-checks
# the FIPS 186-4 domain constants in src/ec384.c against the OpenSSL
# explicit parameter dump, then compiles and runs tools/test_ec384_host.c.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
V=/tmp/ec384vec
rm -rf "$V"; mkdir -p "$V"

# openssl P-384 key + two ECDSA/SHA-384 signatures over fixed messages
openssl ecparam -name secp384r1 -genkey -noout -out "$V/ec_key.pem" 2>/dev/null
printf 'LongOS EC384 test message' > "$V/msg.txt"
printf 'LongOS EC384 second message' > "$V/msg2.txt"
openssl dgst -sha384 -sign "$V/ec_key.pem" -out "$V/sig.der" "$V/msg.txt"
openssl dgst -sha384 -sign "$V/ec_key.pem" -out "$V/sig2.der" "$V/msg2.txt"
# explicit parameter dump for the constant cross-check
openssl ecparam -name secp384r1 -param_enc explicit -text -noout > "$V/params.txt" 2>/dev/null

python3 - "$V" "$ROOT" <<'PYEOF'
import sys, hashlib, subprocess, secrets, re
V, ROOT = sys.argv[1], sys.argv[2]

# --- anchor 1: OpenSSL explicit parameters vs the constants in ec384.c ---
txt = open(V + "/params.txt").read()
sections = {}
cur = None
for line in txt.splitlines():
    m = re.match(r"^(Prime|A|B|Order):\s*$", line)
    if m:
        cur = m.group(1); sections[cur] = []
        continue
    if line.startswith("Generator"):
        cur = "G"; sections[cur] = []
        continue
    if cur and line.startswith("    "):
        sections[cur] += [t for t in line.strip().split(":") if t]
    else:
        cur = None
def num(name):
    b = bytes(int(t, 16) for t in sections[name])
    if len(b) == 49 and b[0] == 0:   # INTEGER sign pad
        b = b[1:]
    return b
p = int.from_bytes(num("Prime"), "big")
a = int.from_bytes(num("A"), "big")
b = int.from_bytes(num("B"), "big")
n = int.from_bytes(num("Order"), "big")
g = num("G")
assert g[0] == 4 and len(g) == 97, "unexpected generator encoding"
Gx = int.from_bytes(g[1:49], "big")
Gy = int.from_bytes(g[49:97], "big")
src = open(ROOT + "/src/ec384.c").read()
def srchex(name):
    m = re.search(name + r'_HEX\[\] += "([0-9A-F]+)"', src)
    assert m, f"{name}_HEX not found in ec384.c"
    return int(m.group(1), 16)
assert srchex("P") == p, "P_HEX != OpenSSL prime"
assert srchex("B") == b, "B_HEX != OpenSSL b"
assert srchex("GX") == Gx, "GX_HEX != OpenSSL Gx"
assert srchex("GY") == Gy, "GY_HEX != OpenSSL Gy"
assert srchex("N") == n, "N_HEX != OpenSSL order"
# a == p - 3 is a property of the curve, not a stored constant
assert a == p - 3, "OpenSSL a != p - 3"
print("constants: ec384.c matches OpenSSL explicit dump (p/a/b/G/n)")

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
def i48(x): return x.to_bytes(48, "big")

G = (Gx, Gy)
W("gx.bin", i48(Gx)); W("gy.bin", i48(Gy)); W("n.bin", i48(n))

# 1. base_mul expectations: k = 1, 2, random
for tag, k in (("1", 1), ("2", 2)):
    x, y = mul(k, G)
    W("k%s.bin" % tag, i48(k)); W("k%s_x.bin" % tag, i48(x)); W("k%s_y.bin" % tag, i48(y))
while True:
    kr = int.from_bytes(secrets.token_bytes(48), "big")
    if 1 <= kr < n: break
x, y = mul(kr, G)
W("kr.bin", i48(kr)); W("kr_x.bin", i48(x)); W("kr_y.bin", i48(y))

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
assert len(raw) == 97 and raw[0] == 4, "unexpected pub key encoding"
W("pub_x.bin", raw[1:49]); W("pub_y.bin", raw[49:97])

# 3. DER ECDSA signatures -> fixed 48-byte r, s (two messages)
def rd_int(d, i):
    assert d[i] == 0x02
    ln = d[i + 1]
    return int.from_bytes(d[i + 2:i + 2 + ln], "big"), i + 2 + ln
for tag, sigfile, msgfile in (("", "sig.der", "msg.txt"), ("2", "sig2.der", "msg2.txt")):
    der = open(V + "/" + sigfile, "rb").read()
    assert der[0] == 0x30
    i = 2
    if der[1] & 0x80:
        i = 2 + (der[1] & 0x7F)
    r, i = rd_int(der, i); s, i = rd_int(der, i)
    W("r%s.bin" % tag, i48(r)); W("s%s.bin" % tag, i48(s))
    msg = open(V + "/" + msgfile, "rb").read()
    W("digest%s.bin" % tag, hashlib.sha384(msg).digest())
W("digest_wrong.bin", hashlib.sha384(b"some other message").digest())

# 4. ECDH expectations: two private scalars, shared x from pure python
def rand_scalar():
    while True:
        d = int.from_bytes(secrets.token_bytes(48), "big")
        if 1 <= d < n: return d
da, db = rand_scalar(), rand_scalar()
pa, pb = mul(da, G), mul(db, G)
sh = mul(da, pb)
assert sh == mul(db, pa)
W("priv_a.bin", i48(da)); W("priv_b.bin", i48(db))
W("puba_x.bin", i48(pa[0])); W("puba_y.bin", i48(pa[1]))
W("pubb_x.bin", i48(pb[0])); W("pubb_y.bin", i48(pb[1]))
W("shared.bin", i48(sh[0]))
print("vectors generated in", V)
PYEOF

if command -v clang >/dev/null 2>&1; then
    clang -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
        "$ROOT/tools/test_ec384_host.c" "$ROOT/src/ec384.c" -o /tmp/test_ec384_host
else
    # clang absent after a VM changeover; cc (gcc) is equivalent here.
    cc -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
        "$ROOT/tools/test_ec384_host.c" "$ROOT/src/ec384.c" -o /tmp/test_ec384_host
fi
/tmp/test_ec384_host
echo "EC384 HOST SUITE: PASS"
