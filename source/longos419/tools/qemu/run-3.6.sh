#!/bin/sh
set -eu
: "${OVMF_CODE:?set OVMF_CODE}"
: "${OVMF_VARS:?set OVMF_VARS}"
ROOT="$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)"
exec qemu-system-x86_64 -machine q35 -m 512M -cpu qemu64 \
 -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" \
 -drive if=pflash,format=raw,file="$OVMF_VARS" \
 -drive format=raw,file=fat:rw:"$ROOT/build/esp" \
 -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 \
 -device usb-tablet,bus=xhci.0 -serial stdio -monitor none
