#!/bin/sh
# O163 step 3 host test driver: AES-256 / AES-GCM / SHA-384 / HKDF.
# Independent anchors: openssl enc (AES-256-ECB block vector) and
# python3 — cryptography's AESGCM for GCM, hashlib for SHA-384,
# hmac + a hand-rolled RFC 5869 HKDF. The python stage also
# re-derives every hardcoded standard vector used by the C test
# (FIPS 180-4 SHA-384, GCM spec cases 1/3/4, the McGrew AES-256 ESP
# case, RFC 5869 case 1) and aborts if a transcription disagrees.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
V=/tmp/gcmvec
rm -rf "$V"; mkdir -p "$V"
export PYTHONPATH="$HOME/workspace/.pylibs${PYTHONPATH:+:$PYTHONPATH}"

python3 - "$V" <<'PYEOF'
import sys, hashlib, hmac as hmac_mod, secrets
V = sys.argv[1]
def W(name, data): open(V + "/" + name, "wb").write(data)
def H(s): return bytes.fromhex(s)

# ---- hardcoded anchors, re-derived with independent implementations
# SHA-384 FIPS 180-4 examples
assert hashlib.sha384(b"abc").hexdigest() == (
    "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded163"
    "1a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7")
m112 = (b"abcdefghbcdefghicdefghijdefghijkefghijklfghijklm"
        b"ghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqr"
        b"smnopqrstnopqrstu")
assert hashlib.sha384(m112).hexdigest() == (
    "09330c33f71147e83d192fc782cd1b4753111b173b3b05d2"
    "2fa08086e3b0f712fcc7c71a557e2db966c3e9fa91746039")

# HKDF hand-rolled from RFC 5869 text
def hkdf(alg, salt, ikm, info, L):
    hl = hashlib.new(alg).digest_size
    if salt is None: salt = bytes(hl)
    prk = hmac_mod.new(salt, ikm, alg).digest()
    okm, t, c = b"", b"", 1
    while len(okm) < L:
        t = hmac_mod.new(prk, t + info + bytes([c]), alg).digest()
        okm += t; c += 1
    return prk, okm[:L]

prk, okm = hkdf("sha256", H("000102030405060708090a0b0c"), b"\x0b" * 22,
                H("f0f1f2f3f4f5f6f7f8f9"), 42)
assert prk.hex() == "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5"
assert okm.hex() == ("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
                     "34007208d5b887185865")

# GCM: cryptography's AESGCM must reproduce the published vectors
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
def gcm_assert(key, iv, aad, pt, ct, tag):
    out = AESGCM(key).encrypt(iv, pt, aad if aad else None)
    assert out == ct + tag, "GCM anchor mismatch"

gcm_assert(bytes(16), bytes(12), b"", b"", b"", H("58e2fccefa7e3061367f1d57a4e7455a"))
K128 = H("feffe9928665731c6d6a8f9467308308"); IV = H("cafebabefacedbaddecaf888")
PT64 = H("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
         "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b391aafd255")
CT64 = H("42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
         "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091473f5985")
gcm_assert(K128, IV, b"", PT64, CT64, H("4d5c2af327cd64a62cf35abd2ba6fab4"))   # case 3
gcm_assert(K128, IV, H("feedfacedeadbeeffeedfacedeadbeefabaddad2"),
           PT64[:60], CT64[:60], H("5bc94fbc3221a5db94fae95ae7121a47"))        # case 4
gcm_assert(H("abbccddef00112233445566778899aababbccddef00112233445566778899aab"),
           H("112233440102030405060708"), H("4a2cbfe300000002"),
           H("4500003069a6400080062690c0a801029389155e0a9e008b2dc57ee000000000"
             "7002400020bf0000020405b40101040201020201"),
           H("ff425c9b724599df7a3bcd510194e00d6a78107f1b0b1cbf06efae9d65a5d763"
             "748a637985771d347f0545659f14e99def842d8e"),
           H("b335f4eecfdbf831824b4c4915956c96"))                               # McGrew AES-256
print("hardcoded anchors re-derived: ok")

# ---- generated vectors
W("a256_key.bin", secrets.token_bytes(32))
W("a256_pt.bin", secrets.token_bytes(16))

msg = secrets.token_bytes(1000)
W("sha384_msg.bin", msg); W("sha384_dig.bin", hashlib.sha384(msg).digest())

for t, (kl, ml) in enumerate(((20, 55), (200, 300))):
    k, m = secrets.token_bytes(kl), secrets.token_bytes(ml)
    W("hmac384_%d_key.bin" % t, k); W("hmac384_%d_msg.bin" % t, m)
    W("hmac384_%d_mac.bin" % t, hmac_mod.new(k, m, hashlib.sha384).digest())

for t, (kl, al, pl) in enumerate(((16, 13, 37), (32, 0, 100), (32, 20, 0), (16, 8, 64)), 1):
    k, iv = secrets.token_bytes(kl), secrets.token_bytes(12)
    aad, pt = secrets.token_bytes(al), secrets.token_bytes(pl)
    W("g%d_key.bin" % t, k); W("g%d_iv.bin" % t, iv)
    W("g%d_aad.bin" % t, aad); W("g%d_pt.bin" % t, pt)
    W("g%d_out.bin" % t, AESGCM(k).encrypt(iv, pt, aad if aad else None))

for tag, alg, salt, ikm, info, L in (
        ("hk1", "sha256", secrets.token_bytes(16), secrets.token_bytes(32), secrets.token_bytes(9), 42),
        ("hk2", "sha384", secrets.token_bytes(24), secrets.token_bytes(40), secrets.token_bytes(12), 82),
        ("hk3", "sha384", None, secrets.token_bytes(22), b"", 48)):
    W(tag + "_salt.bin", salt if salt is not None else b"")
    W(tag + "_ikm.bin", ikm); W(tag + "_info.bin", info)
    W(tag + "_okm.bin", hkdf(alg, salt, ikm, info, L)[1])
print("vectors generated in", V)
PYEOF

# AES-256 single-block vector from openssl (ECB = raw block cipher)
KEYHEX=$(python3 -c 'import sys; print(open(sys.argv[1], "rb").read().hex())' "$V/a256_key.bin")
openssl enc -aes-256-ecb -K "$KEYHEX" -nopad -in "$V/a256_pt.bin" -out "$V/a256_ct.bin"

clang -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
    "$ROOT/tools/test_gcm_host.c" \
    "$ROOT/src/aes.c" "$ROOT/src/gcm.c" "$ROOT/src/sha256.c" \
    "$ROOT/src/sha512.c" "$ROOT/src/hmac.c" "$ROOT/src/hkdf.c" \
    -o /tmp/test_gcm_host
/tmp/test_gcm_host
echo "GCM HOST SUITE: PASS"
