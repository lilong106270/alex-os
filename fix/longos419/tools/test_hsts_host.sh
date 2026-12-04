#!/bin/sh
# O213 host test driver: HSTS storage + enforcement.
# Runs tools/test_hsts_host.c twice: the full in-memory suite (which
# flushes to /tmp/hsts_fake.db), then the "load" mode in a fresh
# process to verify the flushed table reloads.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if command -v clang >/dev/null 2>&1; then CC=clang; else CC=cc; fi  # clang absent after a VM changeover; cc is equivalent here
"$CC" -std=c11 -Wall -Wextra -Wno-unused-parameter -I "$ROOT/src" \
    "$ROOT/tools/test_hsts_host.c" "$ROOT/src/hsts.c" "$ROOT/src/sha256.c" \
    -o /tmp/test_hsts_host
/tmp/test_hsts_host
/tmp/test_hsts_host load
echo "HSTS HOST SUITE: PASS"
