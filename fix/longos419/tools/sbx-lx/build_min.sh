#!/bin/bash
# Build the minimal Stage 2 renderer (/tmp/sbxrend) -- main.c + the
# protocol codec, musl static. The shim dir wins for types.h.
set -e
ROOT=~/workspace/longos-419/fix/longos419
musl-gcc -static -O2 -I "$ROOT/tools/sbx-lx/shim" -I "$ROOT/src" \
  -o /tmp/sbxrend "$ROOT/tools/sbx-lx/main.c" "$ROOT/src/sbx_ipc.c"
ls -la /tmp/sbxrend
