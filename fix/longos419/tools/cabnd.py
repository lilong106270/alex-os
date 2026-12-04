#!/usr/bin/env python3
"""CA root bundle (/CA.BND) generation + release signing (P10, o166).

Single source of truth for the bundle bytes. Both disk producers
use build_bundle() from here:
  - tools/make_ext2_root.py writes it as the root-volume file /CA.BND
  - tools/make_uefi_disk.py embeds it into BOOTX64.EFI for the
    installer to seed (install.c cabnd_seed()): the producer image
    is copied, the detached Ed25519 signature of the bundle is
    written into the zeroed 64-byte reservation (src/cabnd.h), and
    bundle || BE64(len) is appended after the PE image.

Bundle format (identical to what src/tls.c load_store() reads):
3-byte big-endian length || DER, repeated. Contents: the host's
public CA roots (/etc/ssl/certs/ca-certificates.crt, Debian/Mozilla
set) plus every DER in tools/test_roots/ (acceptance anchors; a
release volume not meant for acceptance work should drop them).

Signing key: tools/release_key.pem (Ed25519, "the LongOS release
key"). The matching public key is compiled into src/install.c
(cabnd_pubkey). Needed by `python3 tools/build.py` only when the
signing step is enabled there; make_uefi_disk.py signs explicitly.
"""
import base64
import glob
import os
import re
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
KEY_PATH = os.path.join(HERE, "release_key.pem")
SIG_MARKER = bytes(64) + b"\xa5" * 64   # src/cabnd_res.c slot tail
FONT_PATH = os.path.join(HERE, "NotoSansCJKsc-subset.ttf")
FONT_SIG_MARKER = bytes(64) + b"\x5a" * 64   # src/cabnd_res.c font slot tail
SEED_MAGIC = b"ALEXSEED"   # 24-byte seed directory: magic + BE64(ca_len) + BE64(font_len)


def sig_off(image):
    at = image.find(SIG_MARKER)
    assert at > 0 and image.find(SIG_MARKER, at + 1) < 0, \
        "cabnd signature slot not found or ambiguous - see src/cabnd.h"
    return at
SIG_LEN = 64


def build_bundle():
    bundle = bytearray()
    n_pub = 0
    host_bundle = "/etc/ssl/certs/ca-certificates.crt"
    if os.path.exists(host_bundle):
        pem = open(host_bundle, "rb").read()
        for blk in re.findall(
                rb"-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----",
                pem, re.S):
            der = base64.b64decode(re.sub(rb"\s+", b"", blk))
            bundle += len(der).to_bytes(3, "big") + der
            n_pub += 1
    else:
        print(f"WARNING: {host_bundle} missing - public roots not bundled")
    n_test = 0
    test_ders = []
    for der_path in sorted(glob.glob(os.path.join(HERE, "test_roots", "*.der"))):
        der = open(der_path, "rb").read()
        bundle += len(der).to_bytes(3, "big") + der
        test_ders.append(os.path.basename(der_path))
        n_test += 1
    return bytes(bundle), n_pub, n_test, test_ders


def _load_key():
    import sys
    sys.path.insert(0, os.path.expanduser("~/workspace/.pylibs"))
    from cryptography.hazmat.primitives import serialization
    with open(KEY_PATH, "rb") as fh:
        return serialization.load_pem_private_key(fh.read(), password=None)


def sign_bundle(bundle):
    return _load_key().sign(bundle)


def trailer(bundle):
    return bundle + struct.pack(">Q", len(bundle))


def embed(image, bundle):
    """Return producer-image bytes: signature in .cabnd + trailer."""
    img = bytearray(image)
    sig = sign_bundle(bundle)
    assert len(sig) == SIG_LEN
    off = sig_off(bytes(img))
    assert bytes(img[off:off + SIG_LEN]) == b"\0" * SIG_LEN, \
        "signature reservation is not zeroed - refusing to embed"
    img[off:off + SIG_LEN] = sig
    return bytes(img) + trailer(bundle)


def font_sig_off(image):
    at = image.find(FONT_SIG_MARKER)
    assert at > 0 and image.find(FONT_SIG_MARKER, at + 1) < 0, \
        "font signature slot not found or ambiguous - see src/cabnd.h"
    return at


def embed2(image, bundle, font_bytes):
    """New seed format (o177): signature the CA bundle (0xA5 slot)
    and the font file (0x5A slot), then append
    [bundle][font][ALEXSEED + BE64(ca_len) + BE64(font_len)]."""
    img = bytearray(image)
    sig = sign_bundle(bundle)
    assert len(sig) == SIG_LEN
    off = sig_off(bytes(img))
    assert bytes(img[off:off + SIG_LEN]) == b"\0" * SIG_LEN, \
        "CA signature reservation is not zeroed - refusing to embed"
    img[off:off + SIG_LEN] = sig
    fsig = _load_key().sign(font_bytes)
    assert len(fsig) == SIG_LEN
    foff = font_sig_off(bytes(img))
    assert bytes(img[foff:foff + SIG_LEN]) == b"\0" * SIG_LEN, \
        "font signature reservation is not zeroed - refusing to embed"
    img[foff:foff + SIG_LEN] = fsig
    return (bytes(img) + bundle + font_bytes + SEED_MAGIC
            + struct.pack(">Q", len(bundle)) + struct.pack(">Q", len(font_bytes)))


def load_producer_image(path):
    """Read a BOOTX64.EFI from build/, embed bundle + font + signatures.
    If the font subset file is missing, fall back to the old CA-only
    trailer (with a warning): the guest installs fine and the runtime
    falls back to the bitmap CJK face."""
    bundle, n_pub, n_test, test_ders = build_bundle()
    if os.path.exists(FONT_PATH):
        font_bytes = open(FONT_PATH, "rb").read()
        out = embed2(open(path, "rb").read(), bundle, font_bytes)
        print(f"CA.BND: {n_pub} public roots + {n_test} test roots "
              f"{test_ders} = {len(bundle)} bytes (embedded + signed)")
        print(f"FONT: NotoSansCJKsc-subset.ttf = {len(font_bytes)} bytes "
              f"(embedded + signed, seed directory ALEXSEED)")
        return out
    print(f"WARNING: {FONT_PATH} missing - producer image keeps the old "
          f"CA-only trailer (guest falls back to bitmap CJK)")
    out = embed(open(path, "rb").read(), bundle)
    print(f"CA.BND: {n_pub} public roots + {n_test} test roots "
          f"{test_ders} = {len(bundle)} bytes (embedded + signed)")
    return out
