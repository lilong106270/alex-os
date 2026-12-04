#!/bin/sh
# O163 step 2 host test driver: a pure-python RFC 7748 ladder (integer
# arithmetic, straight from the section 5 formulas) self-asserts
# against the RFC 7748 5.2 + 6.1 official vectors, then generates
# independent expectations (6.1 values + random scalar/u pairs) for
# the C test in /tmp/xvec. Compiles and runs tools/test_x25519_host.c.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
V=/tmp/xvec
rm -rf "$V"; mkdir -p "$V"

python3 - "$V" <<'PYEOF'
import sys, secrets
V = sys.argv[1]
p = 2**255 - 19
A24 = 121665

def x25519(k_bytes, u_bytes):
    k = bytearray(k_bytes)
    k[0] &= 248; k[31] &= 127; k[31] |= 64
    kint = int.from_bytes(k, "little")
    x1 = int.from_bytes(u_bytes, "little") & ((1 << 255) - 1)
    x2, z2, x3, z3 = 1, 0, x1, 1
    swap = 0
    for t in range(254, -1, -1):
        kt = (kint >> t) & 1
        swap ^= kt
        if swap:
            x2, x3 = x3, x2; z2, z3 = z3, z2
        swap = kt
        A = (x2 + z2) % p; AA = A * A % p
        B = (x2 - z2) % p; BB = B * B % p
        E = (AA - BB) % p
        C = (x3 + z3) % p; D = (x3 - z3) % p
        DA = D * A % p; CB = C * B % p
        x3 = (DA + CB) ** 2 % p
        z3 = x1 * (DA - CB) ** 2 % p
        x2 = AA * BB % p
        z2 = E * (AA + A24 * E) % p
    if swap:
        x2, x3 = x3, x2; z2, z3 = z3, z2
    return (x2 * pow(z2, p - 2, p) % p).to_bytes(32, "little")

def H(s): return bytes.fromhex(s)

# self-check: the python ladder must reproduce the RFC vectors first
assert x25519(H("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4"),
              H("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")) == \
       H("c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"), "py 5.2 v1"
assert x25519(H("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d"),
              H("e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493")) == \
       H("95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957"), "py 5.2 v2"

BASE = (9).to_bytes(32, "little")
alice_priv = H("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a")
bob_priv   = H("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb")
alice_pub = x25519(alice_priv, BASE)
bob_pub   = x25519(bob_priv, BASE)
assert alice_pub == H("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"), "py alice pub"
assert bob_pub   == H("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"), "py bob pub"
shared = x25519(alice_priv, bob_pub)
assert shared == x25519(bob_priv, alice_pub), "py dh symmetry"
assert shared == H("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"), "py shared"

def W(name, data): open(V + "/" + name, "wb").write(data)
W("alice_pub_py.bin", alice_pub)
W("bob_pub_py.bin", bob_pub)
W("shared_py.bin", shared)

for i in range(5):
    k = secrets.token_bytes(32)
    u = secrets.token_bytes(32)
    W("r%d_k.bin" % i, k); W("r%d_u.bin" % i, u); W("r%d_o.bin" % i, x25519(k, u))
print("python ladder self-check ok; vectors generated in", V)
PYEOF

clang -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
    "$ROOT/tools/test_x25519_host.c" "$ROOT/src/x25519.c" -o /tmp/test_x25519_host
/tmp/test_x25519_host
echo "X25519 HOST SUITE: PASS"
