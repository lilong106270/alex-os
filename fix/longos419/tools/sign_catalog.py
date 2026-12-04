#!/usr/bin/env python3
"""Sign a LongOS store catalog (O17).

Usage: sign_catalog.py <catalog-in> <catalog-out> <apps-dir> [key.pem]
For every NAME|TITLE|DESC|URL entry, the package file is looked up
in <apps-dir> by the URL's basename; its SHA-256 (field 5) and an
Ed25519 signature over the package bytes (field 6) are written.
Default key: ~/workspace/longos-419/publisher_ed25519.pem - the
publisher private key; it must never ship with the OS."""
import hashlib, os, subprocess, sys

def main():
    src, dst, apps = sys.argv[1], sys.argv[2], sys.argv[3]
    key = sys.argv[4] if len(sys.argv) > 4 else os.path.expanduser(
        "~/workspace/longos-419/publisher_ed25519.pem")
    out = []
    for line in open(src, encoding="utf-8"):
        line = line.rstrip("\n")
        if not line or line.startswith("#") or "|" not in line:
            out.append(line)
            continue
        f = line.split("|")
        base = f[3].rsplit("/", 1)[-1]
        path = os.path.join(apps, base)
        data = open(path, "rb").read()
        sig = subprocess.run(["openssl", "pkeyutl", "-sign", "-inkey", key,
                              "-rawin", "-in", path],
                             capture_output=True, check=True).stdout
        assert len(sig) == 64, path
        # Canonical field order on output: NAME|Title|Desc|URL|sha|
        # sig|kv... (kv = the Ubuntu-#11 detail fields ver=/pub=/
        # size=/caps=/shot=). Input kv fields may sit anywhere past
        # the URL; they are collected in order and re-emitted after
        # the freshly computed sha/sig pair. Bare hex fields in the
        # input (a stale sha/sig) are dropped and recomputed.
        kv = [x for x in f[4:] if "=" in x]
        f = f[:4] + [hashlib.sha256(data).hexdigest(), sig.hex()] + kv
        out.append("|".join(f))
        print(f"signed {f[0]}: {len(data)} bytes")
    open(dst, "w", encoding="utf-8").write("\n".join(out) + "\n")

if __name__ == "__main__":
    main()
