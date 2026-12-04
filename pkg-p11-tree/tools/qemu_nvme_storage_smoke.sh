#!/bin/sh
# Disposable QEMU boot disk + separate NVMe data disk. Never points at a host block device.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
QEMU=${QEMU:-qemu-system-x86_64}; CODE=${OVMF_CODE:-}; VARS=${OVMF_VARS:-}
if ! command -v "$QEMU" >/dev/null 2>&1; then echo "SKIP: $QEMU not installed; NVMe runtime test not run" >&2; exit 77; fi
find_first(){ for p in "$@"; do [ -n "$p" ] && [ -f "$p" ] && { printf '%s\n' "$p"; return 0; }; done; return 1; }
[ -n "$CODE" ] || CODE=$(find_first /usr/share/OVMF/OVMF_CODE.fd /usr/share/edk2/x64/OVMF_CODE.fd /usr/share/qemu/OVMF_CODE.fd 2>/dev/null || true)
[ -n "$VARS" ] || VARS=$(find_first /usr/share/OVMF/OVMF_VARS.fd /usr/share/edk2/x64/OVMF_VARS.fd /usr/share/qemu/OVMF_VARS.fd 2>/dev/null || true)
if [ -z "$CODE" ] || [ -z "$VARS" ]; then echo 'SKIP: set OVMF_CODE and OVMF_VARS to readable firmware files' >&2; exit 77; fi
[ -f "$ROOT/build/BOOTX64.EFI" ] || { echo 'ERROR: run python3 tools/build.py first' >&2; exit 2; }
TMP=${TMPDIR:-/tmp}/longos411-qemu-$$;mkdir -p "$TMP";trap 'if [ -n "${QP:-}" ]; then kill "$QP" 2>/dev/null || true; fi; rm -rf "$TMP"' EXIT HUP INT TERM
cp "$VARS" "$TMP/OVMF_VARS.fd"
python3 "$ROOT/tools/make_uefi_disk.py" --efi "$ROOT/build/BOOTX64.EFI" --out "$TMP/boot.raw"
python3 "$ROOT/tools/make_nvme_test_disk.py" --out "$TMP/nvme-data.raw"
"$QEMU" -machine q35,accel=tcg -cpu qemu64 -m 512 \
  -drive if=pflash,format=raw,readonly=on,file="$CODE" \
  -drive if=pflash,format=raw,file="$TMP/OVMF_VARS.fd" \
  -drive if=ide,index=0,media=disk,format=raw,file="$TMP/boot.raw" \
  -drive if=none,id=nvmedata,format=raw,file="$TMP/nvme-data.raw" \
  -device nvme,drive=nvmedata,serial=LONGOS411DATA \
  -display none -serial file:"$TMP/serial.log" -monitor unix:"$TMP/monitor.sock",server=on,wait=off -no-reboot -no-shutdown \
  >"$TMP/qemu.stderr" 2>&1 & QP=$!
# Wait for the guest's storage mount diagnostic.
ready=0
for n in $(seq 1 300); do
  if grep -Fq '[NVMe STORAGE] READY:' "$TMP/serial.log" 2>/dev/null; then ready=1; break; fi
  if ! kill -0 "$QP" 2>/dev/null; then break; fi
  sleep 0.1
done
if [ "$ready" -ne 1 ]; then cat "$TMP/serial.log" 2>/dev/null || true; cat "$TMP/qemu.stderr" >&2; echo 'QEMU NVMe STORAGE TEST: FAIL (no mount-ready diagnostic)' >&2; exit 1; fi
if grep -Fq 'read-only' "$TMP/serial.log"; then cat "$TMP/serial.log"; echo 'QEMU NVMe STORAGE TEST: FAIL (test volume not writable)' >&2; exit 1; fi
# Send the explicit, non-destructive-to-host guest command through the QEMU monitor.
python3 - "$TMP/monitor.sock" <<'PY'
import socket,sys,time,os
p=sys.argv[1]
for _ in range(100):
    try: s=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM);s.connect(p);break
    except OSError: time.sleep(.05)
else: raise SystemExit('monitor socket unavailable')
s.settimeout(.2)
try: s.recv(4096)
except OSError: pass
for key in 'storagetest':
    s.sendall(('sendkey '+key+'\n').encode());time.sleep(.12)
s.sendall(b'sendkey ret\n');time.sleep(1.0)
s.close()
PY
for n in $(seq 1 100); do if grep -Fq '[NVMe STORAGE TEST] PASS' "$TMP/serial.log" 2>/dev/null; then cat "$TMP/serial.log"; echo 'QEMU NVMe STORAGE TEST: PASS (mount + explicit file create/write/readback)'; exit 0; fi; if grep -Fq '[NVMe STORAGE TEST] FAIL' "$TMP/serial.log" 2>/dev/null; then cat "$TMP/serial.log"; echo 'QEMU NVMe STORAGE TEST: FAIL (guest file write/readback)' >&2; exit 1; fi; sleep .1; done
cat "$TMP/serial.log" 2>/dev/null || true;cat "$TMP/qemu.stderr" >&2;echo 'QEMU NVMe STORAGE TEST: FAIL (guest did not report storagetest result)' >&2;exit 1
