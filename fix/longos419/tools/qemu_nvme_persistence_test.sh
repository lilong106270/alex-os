#!/bin/sh
# Two-boot persistence regression on a disposable QEMU NVMe image only.
# Host power-loss/torn-sector injection is exercised by test_storage_host.sh.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
QEMU=${QEMU:-qemu-system-x86_64}; CODE=${OVMF_CODE:-}; VARS=${OVMF_VARS:-}
if ! command -v "$QEMU" >/dev/null 2>&1; then echo "SKIP: $QEMU not installed; QEMU persistence test not run" >&2; exit 77; fi
find_first(){ for p in "$@"; do [ -n "$p" ] && [ -f "$p" ] && { printf '%s\n' "$p"; return 0; }; done; return 1; }
[ -n "$CODE" ] || CODE=$(find_first /usr/share/OVMF/OVMF_CODE.fd /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/edk2/x64/OVMF_CODE.fd /usr/share/edk2/x64/OVMF_CODE.4m.fd /usr/share/qemu/OVMF_CODE.fd 2>/dev/null || true)
[ -n "$VARS" ] || VARS=$(find_first /usr/share/OVMF/OVMF_VARS.fd /usr/share/OVMF/OVMF_VARS_4M.fd /usr/share/edk2/x64/OVMF_VARS.fd /usr/share/edk2/x64/OVMF_VARS.4m.fd /usr/share/qemu/OVMF_VARS.fd 2>/dev/null || true)
if [ -z "$CODE" ] || [ -z "$VARS" ]; then echo 'SKIP: set OVMF_CODE and OVMF_VARS to readable firmware files' >&2; exit 77; fi
[ -f "$ROOT/build/BOOTX64.EFI" ] || { echo 'ERROR: run python3 tools/build.py first' >&2; exit 2; }
LOGROOT=${LONGOS_QEMU_LOG_DIR:-$ROOT/artifacts/qemu-acceptance}; mkdir -p "$LOGROOT"
TMP="$LOGROOT/longos419-persist-$(date +%Y%m%d-%H%M%S)-$$"; mkdir -p "$TMP"
QP=
RESULT=FAIL
cleanup(){ if [ -n "${QP:-}" ]; then kill "$QP" 2>/dev/null || true; wait "$QP" 2>/dev/null || true; fi; echo "QEMU serial logs and disposable images retained at: $TMP" >&2; }
trap cleanup EXIT HUP INT TERM
cp "$VARS" "$TMP/OVMF_VARS.fd"
python3 "$ROOT/tools/make_uefi_disk.py" --efi "$ROOT/build/BOOTX64.EFI" --out "$TMP/boot.raw"
python3 "$ROOT/tools/make_nvme_test_disk.py" --out "$TMP/nvme-data.raw"
monitor_cmd(){
  python3 - "$1" "$2" <<'PY'
import socket,sys,time
path,cmd=sys.argv[1:]
for _ in range(200):
    try:
        s=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM);s.connect(path);break
    except OSError:
        time.sleep(.05)
else: raise SystemExit('QEMU monitor socket unavailable')
s.settimeout(.2)
try: s.recv(4096)
except OSError: pass
if cmd == 'quit':
    s.sendall(b'quit\n');time.sleep(.5)
else:
    for key in cmd:
        s.sendall(('sendkey '+key+'\n').encode());time.sleep(.09)
    s.sendall(b'sendkey ret\n')
    time.sleep(.6)
s.close()
PY
}
boot_guest(){
  phase=$1; logfile="$TMP/serial-$phase.log"; sock="$TMP/monitor-$phase.sock"
  "$QEMU" -machine q35,accel=tcg -cpu qemu64 -m 512 \
    -drive if=pflash,format=raw,readonly=on,file="$CODE" \
    -drive if=pflash,format=raw,file="$TMP/OVMF_VARS.fd" \
    -drive if=ide,index=0,media=disk,format=raw,file="$TMP/boot.raw" \
    -drive if=none,id=nvmedata,format=raw,file="$TMP/nvme-data.raw" \
    -device nvme,drive=nvmedata,serial=LONGOS419DATA \
    -display none -serial file:"$logfile" -monitor unix:"$sock",server=on,wait=off -no-reboot -no-shutdown \
    >"$TMP/qemu-$phase.stderr" 2>&1 & QP=$!
  ready=0
  for n in $(seq 1 400); do
    if grep -Fq '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' "$logfile" 2>/dev/null; then ready=1; break; fi
    if ! kill -0 "$QP" 2>/dev/null; then break; fi
    sleep .1
  done
  if [ "$ready" -ne 1 ]; then cat "$logfile" 2>/dev/null || true;cat "$TMP/qemu-$phase.stderr" >&2;echo "QEMU $phase: FAIL (NVMe/WAL writable mount not observed)" >&2;return 1;fi
  if ! grep -Fq '[NVMe INIT] PASS namespace sectors=' "$logfile"; then cat "$logfile"; echo "QEMU $phase: FAIL (NVMe namespace proof missing)" >&2; return 1; fi
  if ! grep -Fq '[WAL] MOUNT/RECOVERY PASS; writable' "$logfile"; then cat "$logfile"; echo "QEMU $phase: FAIL (WAL mount/recovery proof missing)" >&2; return 1; fi
  sleep 1
}
expect_marker(){
  phase=$1;cmd=$2;marker=$3;logfile="$TMP/serial-$phase.log";sock="$TMP/monitor-$phase.sock"
  monitor_cmd "$sock" "$cmd"
  for n in $(seq 1 100); do
    if grep -Fq "$marker" "$logfile" 2>/dev/null; then return 0; fi
    if grep -Fq '[NVMe STORAGE TEST] FAIL' "$logfile" 2>/dev/null || grep -Fq '[NVMe DIRECTORY TEST] FAIL' "$logfile" 2>/dev/null || grep -Fq '[NVMe PERSISTENCE] FAIL' "$logfile" 2>/dev/null; then break; fi
    sleep .1
  done
  cat "$logfile" 2>/dev/null || true;cat "$TMP/qemu-$phase.stderr" >&2;echo "QEMU $phase: FAIL (missing $marker)" >&2;return 1
}
stop_guest(){
  monitor_cmd "$TMP/monitor-$1.sock" quit || true
  wait "$QP" 2>/dev/null || true; QP=
}
boot_guest first
expect_marker first storagetest '[NVMe STORAGE TEST] PASS'
expect_marker first storageoptest '[NVMe DIRECTORY TEST] PASS'
stop_guest first
boot_guest second
expect_marker second storageverify '[NVMe PERSISTENCE] PASS reboot readback'
cat "$TMP/serial-first.log" "$TMP/serial-second.log"
echo 'QEMU NVMe PERSISTENCE TEST: PASS (two boots, WAL-backed file survives restart, mkdir/create/unlink/rmdir)' 
stop_guest second
RESULT=PASS
