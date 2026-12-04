#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
QEMU=${QEMU:-qemu-system-x86_64}
CODE=${OVMF_CODE:-}
VARS=${OVMF_VARS:-}
if ! command -v "$QEMU" >/dev/null 2>&1; then echo "SKIP: $QEMU not installed; no QEMU/OVMF boot was run" >&2; exit 77; fi
find_first() { for p in "$@"; do [ -n "$p" ] && [ -f "$p" ] && { printf '%s\n' "$p"; return 0; }; done; return 1; }
if [ -z "$CODE" ]; then CODE=$(find_first /usr/share/OVMF/OVMF_CODE.fd /usr/share/edk2/x64/OVMF_CODE.fd /usr/share/qemu/OVMF_CODE.fd 2>/dev/null || true); fi
if [ -z "$VARS" ]; then VARS=$(find_first /usr/share/OVMF/OVMF_VARS.fd /usr/share/edk2/x64/OVMF_VARS.fd /usr/share/qemu/OVMF_VARS.fd 2>/dev/null || true); fi
if [ -z "$CODE" ] || [ -z "$VARS" ]; then echo "SKIP: set OVMF_CODE and OVMF_VARS to readable firmware files" >&2; exit 77; fi
EFI="$ROOT/build/BOOTX64.EFI"
[ -f "$EFI" ] || { echo "ERROR: build EFI first with python3 tools/build.py" >&2; exit 2; }
TMP=${TMPDIR:-/tmp}/longos410-qemu-$$; mkdir -p "$TMP"; trap 'rm -rf "$TMP"' EXIT HUP INT TERM
cp "$VARS" "$TMP/OVMF_VARS.fd"
python3 "$ROOT/tools/make_uefi_disk.py" --efi "$EFI" --out "$TMP/longos-uefi.raw"
set +e
timeout 30 "$QEMU" -machine q35,accel=tcg -cpu qemu64 -m 512 \
  -drive if=pflash,format=raw,readonly=on,file="$CODE" \
  -drive if=pflash,format=raw,file="$TMP/OVMF_VARS.fd" \
  -drive if=ide,index=0,media=disk,format=raw,file="$TMP/longos-uefi.raw" \
  -display none -serial file:"$TMP/serial.log" -monitor none -no-reboot -no-shutdown \
  >"$TMP/qemu.stderr" 2>&1
rc=$?
set -e
cat "$TMP/serial.log" 2>/dev/null || true
if grep -Fq '[USB PCI] OK' "$TMP/serial.log" 2>/dev/null; then
  echo 'QEMU/OVMF BOOT TEST: PASS (kernel reached PCI initialization; see serial output above)'
  exit 0
fi
cat "$TMP/qemu.stderr" >&2
if [ "$rc" -eq 124 ]; then echo 'QEMU/OVMF BOOT TEST: FAIL (30s timeout before [USB PCI] OK)' >&2; else echo "QEMU/OVMF BOOT TEST: FAIL (qemu exit=$rc before [USB PCI] OK)" >&2; fi
exit 1
