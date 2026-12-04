#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
: "${OVMF_CODE:?Set OVMF_CODE=/path/to/OVMF_CODE.fd}"
: "${OVMF_VARS:?Set OVMF_VARS=/path/to/OVMF_VARS.fd}"
EFI_DIR="$HERE/build/efi-disk"
mkdir -p "$EFI_DIR/EFI/BOOT"
cp "$HERE/build/BOOTX64.EFI" "$EFI_DIR/EFI/BOOT/BOOTX64.EFI"
exec qemu-system-x86_64 -machine q35 -m 512M \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" \
  -drive if=pflash,format=raw,file="$OVMF_VARS" \
  -drive format=raw,file=fat:rw:"$EFI_DIR" \
  -device qemu-xhci,id=xhci \
  -device usb-kbd,bus=xhci.0 \
  -device usb-tablet,bus=xhci.0 \
  -serial stdio
