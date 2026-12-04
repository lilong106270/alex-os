#!/bin/sh
# LongOS installer end-to-end test (disposable images only).
# Phase A: boot the standard system (IDE ESP + NVMe ns1 data disk)
#   with a blank 320 MiB NVMe ns2 attached. Refuse-test the system
#   disk, then `install 2 confirm` and expect [INSTALL] PASS.
# Phase B: boot the installed image itself - as the IDE boot disk
#   (OVMF loads its ESP) and as NVMe ns1 (kernel mounts its data
#   partition) - and expect a writable mount + storagetest PASS.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
QEMU=${QEMU:-qemu-system-x86_64}
CODE=${OVMF_CODE:-}; VARS=${OVMF_VARS:-}
find_first(){ for p in "$@"; do [ -n "$p" ] && [ -f "$p" ] && { printf '%s\n' "$p"; return 0; }; done; return 1; }
[ -n "$CODE" ] || CODE=$(find_first /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/edk2/x64/OVMF_CODE.4m.fd 2>/dev/null || true)
[ -n "$VARS" ] || VARS=$(find_first /usr/share/OVMF/OVMF_VARS_4M.fd /usr/share/OVMF/OVMF_VARS.fd /usr/share/edk2/x64/OVMF_VARS.4m.fd 2>/dev/null || true)
[ -n "$CODE" ] && [ -n "$VARS" ] || { echo 'SKIP: OVMF files not found' >&2; exit 77; }
[ -f "$ROOT/build/BOOTX64.EFI" ] || { echo 'ERROR: run python3 tools/build.py first' >&2; exit 2; }
LOGROOT=${LONGOS_QEMU_LOG_DIR:-$ROOT/artifacts/qemu-acceptance}; mkdir -p "$LOGROOT"
TMP="$LOGROOT/longos419-install-$(date +%Y%m%d-%H%M%S)-$$"; mkdir -p "$TMP"
QP=
cleanup(){ if [ -n "${QP:-}" ]; then kill "$QP" 2>/dev/null || true; wait "$QP" 2>/dev/null || true; fi; echo "install test artifacts at: $TMP" >&2; }
trap cleanup EXIT HUP INT TERM
cp "$VARS" "$TMP/OVMF_VARS.fd"
python3 "$ROOT/tools/make_uefi_disk.py" --efi "$ROOT/build/BOOTX64.EFI" --out "$TMP/boot.raw"
python3 "$ROOT/tools/make_nvme_test_disk.py" --out "$TMP/nvme-data.raw"
python3 -c "open('$TMP/target.raw','wb').truncate(320*1024*1024)"
type_cmd(){
  python3 - "$1" "$2" <<'PY'
import socket,sys,time
path,cmd=sys.argv[1:]
for _ in range(200):
    try:
        s=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM);s.connect(path);break
    except OSError:
        time.sleep(.05)
else: raise SystemExit('monitor socket unavailable')
s.settimeout(.2)
try: s.recv(4096)
except OSError: pass
if cmd=='quit':
    s.sendall(b'quit\n');time.sleep(.5)
else:
    for ch in cmd:
        key={' ':'spc','-':'minus','.':'dot','/':'slash'} .get(ch,ch)
        s.sendall(('sendkey '+key+'\n').encode());time.sleep(.09)
    s.sendall(b'sendkey ret\n');time.sleep(.8)
s.close()
PY
}
wait_marker(){ # logfile marker timeout_secs
  for n in $(seq 1 "$3"); do
    if grep -Fq "$2" "$1" 2>/dev/null; then return 0; fi
    sleep .25
  done
  echo "FAIL: marker not seen: $2" >&2; cat "$1" 2>/dev/null | tail -40 >&2; return 1
}
wait_marker_any(){ log=$1; timeout=$2; shift 2; for n in $(seq 1 "$timeout"); do for m in "$@"; do if grep -Fq "$m" "$log" 2>/dev/null; then return 0; fi; done; sleep .25; done; echo "FAIL: none of markers seen: $*" >&2; tail -40 "$log" >&2; return 1; }
boot_vm(){ # $1=phase $2=extra-drive-args...
  phase=$1; shift
  logfile="$TMP/serial-$phase.log"; sock="$TMP/monitor-$phase.sock"
  "$QEMU" -machine q35,accel=tcg -cpu qemu64 -m 512 \
    -drive if=pflash,format=raw,readonly=on,file="$CODE" \
    -drive if=pflash,format=raw,file="$TMP/OVMF_VARS.fd" \
    "$@" \
    -display none -serial file:"$logfile" -monitor unix:"$sock",server=on,wait=off -no-reboot -no-shutdown \
    >"$TMP/qemu-$phase.stderr" 2>&1 & QP=$!
}
echo "== phase A: install onto blank ns2"
boot_vm A \
  -drive if=ide,index=0,media=disk,format=raw,file="$TMP/boot.raw" \
  -drive if=none,id=d1,format=raw,file="$TMP/nvme-data.raw" \
  -drive if=none,id=d2,format=raw,file="$TMP/target.raw" \
  -device nvme,serial=LONGOS419,id=nv0 \
  -device nvme-ns,drive=d1,bus=nv0,nsid=1 \
  -device nvme-ns,drive=d2,bus=nv0,nsid=2
wait_marker_any "$TMP/serial-A.log" 120 '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' '[NVMe STORAGE] READY: GPT/exFAT writable'
wait_marker "$TMP/serial-A.log" '[SELFIMG] captured' 10
wait_marker "$TMP/serial-A.log" '[BLOCK] count=00000003' 10
type_cmd "$TMP/monitor-A.sock" "install"
wait_marker "$TMP/serial-A.log" '[INSTALL] disk id=00000002' 40
type_cmd "$TMP/monitor-A.sock" "install 1 confirm"
wait_marker "$TMP/serial-A.log" '[INSTALL] FAIL refused: that is the running system disk' 60
type_cmd "$TMP/monitor-A.sock" "install 2 confirm"
wait_marker "$TMP/serial-A.log" '[INSTALL] PASS id=00000002' 120
type_cmd "$TMP/monitor-A.sock" "quit"
wait "$QP" 2>/dev/null || true; QP=
echo "== phase B: boot the installed disk standalone"
cp "$TMP/target.raw" "$TMP/target-bootcopy.raw"
boot_vm B \
  -drive if=ide,index=0,media=disk,format=raw,file="$TMP/target-bootcopy.raw" \
  -drive if=none,id=d1,format=raw,file="$TMP/target.raw" \
  -device nvme,drive=d1,serial=LONGOS419DATA
wait_marker_any "$TMP/serial-B.log" 120 '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' '[NVMe STORAGE] READY: GPT/exFAT writable' '[NVMe STORAGE] READY: GPT/ext2 writable'
wait_marker "$TMP/serial-B.log" '[SELFIMG] captured' 10
type_cmd "$TMP/monitor-B.sock" "storagetest"
wait_marker "$TMP/serial-B.log" '[NVMe STORAGE TEST] PASS' 60
type_cmd "$TMP/monitor-B.sock" "quit"
wait "$QP" 2>/dev/null || true; QP=
echo 'QEMU INSTALL TEST: PASS (refusal + install to ns2 + standalone boot of installed disk, writable + storagetest)'
