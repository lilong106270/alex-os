#!/bin/bash
# Shadow build tree for the LX renderer: symlinks to all of src/ plus
# real shim headers that shadow the kernel ones of the same name.
# Quoted #includes from a symlinked .c resolve relative to the symlink's
# directory (verified), so the shim headers win over the kernel ones.
set -e
ROOT=~/workspace/longos-419/fix/longos419
SHADOW="$ROOT/tools/sbx-lx/build"
SHIM="$ROOT/tools/sbx-lx/shim"
rm -rf "$SHADOW"
mkdir -p "$SHADOW"
for f in "$ROOT"/src/*; do
    ln -s "$f" "$SHADOW/$(basename "$f")"
done
# shim headers (real files) replace the symlinks of the same name
for f in "$SHIM"/*.h; do
    rm -f "$SHADOW/$(basename "$f")"
    cp "$f" "$SHADOW/$(basename "$f")"
done
ls "$SHADOW" | wc -l
echo "shadow tree ready: $SHADOW"
