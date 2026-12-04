#!/bin/sh
# O2 acceptance: (A) system boots and runs from a SATA/AHCI disk;
# (B) two independent NVMe controllers - install onto the disk on
# the SECOND controller.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
QEMU=${QEMU:-qemu-system-x86_64}
CODE=/usr/share/OVMF/OVMF_CODE_4M.fd; VARS=/usr/share/OVMF/OVMF_VARS_4M.fd
[ -f "$CODE" ] && [ -f "$VARS" ] || { echo 'SKIP: OVMF 4M files not found' >&2; exit 77; }
LOGROOT=${LONGOS_QEMU_LOG_DIR:-/tmp/longos-qemu-logs}; mkdir -p "$LOGROOT"
TMP="$LOGROOT/longos419-o2-$(date +%Y%m%d-%H%M%S)-$$"; mkdir -p "$TMP"
QP=
cleanup(){ if [ -n "${QP:-}" ]; then kill "$QP" 2>/dev/null || true; wait "$QP" 2>/dev/null || true; fi; }
trap cleanup EXIT HUP INT TERM
cp "$VARS" "$TMP/OVMF_VARS.fd"
python3 "$ROOT/tools/make_uefi_disk.py" --efi "$ROOT/build/BOOTX64.EFI" --out "$TMP/boot.raw" >/dev/null
python3 "$ROOT/tools/make_nvme_test_disk.py" --out "$TMP/data.raw" >/dev/null
python3 -c "open('$TMP/blank.raw','wb').truncate(320*1024*1024)"
type_cmd(){
  python3 - "$1" "$2" <<'PY'
import socket,sys,time
path,cmd=sys.argv[1:]
for _ in range(200):
    try:
        s=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM);s.connect(path);break
    except OSError: time.sleep(.05)
else: raise SystemExit('monitor socket unavailable')
s.settimeout(.2)
try: s.recv(4096)
except OSError: pass
if cmd=='quit':
    s.sendall(b'quit\n');time.sleep(.5)
else:
    for ch in cmd:
        key={' ':'spc','-':'minus'}.get(ch,ch)
        s.sendall(('sendkey '+key+'\n').encode());time.sleep(.09)
    s.sendall(b'sendkey ret\n');time.sleep(.8)
s.close()
PY
}
wait_marker(){ for n in $(seq 1 "$3"); do grep -Fq "$2" "$1" 2>/dev/null && return 0; sleep .25; done; echo "FAIL: marker not seen: $2" >&2; tail -30 "$1" >&2; return 1; }
boot_vm(){
  phase=$1; shift
  "$QEMU" -machine q35,accel=tcg -cpu qemu64 -m 512 \
    -drive if=pflash,format=raw,readonly=on,file="$CODE" \
    -drive if=pflash,format=raw,file="$TMP/OVMF_VARS.fd" \
    -drive if=ide,index=0,media=disk,format=raw,file="$TMP/boot.raw" \
    "$@" \
    -display none -serial file:"$TMP/serial-$phase.log" -monitor unix:"$TMP/monitor-$phase.sock",server=on,wait=off -no-reboot -no-shutdown \
    >"$TMP/qemu-$phase.stderr" 2>&1 & QP=$!
}
echo "== phase SATA: data disk on AHCI"
boot_vm sata \
  -device ich9-ahci,id=ahci0 \
  -drive if=none,id=d1,format=raw,file="$TMP/data.raw" \
  -device ide-hd,drive=d1,bus=ahci0.0
wait_marker "$TMP/serial-sata.log" '[AHCI INIT] PASS port 00000000' 120
wait_marker "$TMP/serial-sata.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 40
type_cmd "$TMP/monitor-sata.sock" "storagetest"
wait_marker "$TMP/serial-sata.log" '[NVMe STORAGE TEST] PASS' 60
type_cmd "$TMP/monitor-sata.sock" "quit"; wait "$QP" 2>/dev/null || true
echo "== phase DUAL: two NVMe controllers, install to the second"
boot_vm dual \
  -drive if=none,id=d1,format=raw,file="$TMP/data.raw" \
  -device nvme,drive=d1,serial=LONGOSCTRL1 \
  -drive if=none,id=d2,format=raw,file="$TMP/blank.raw" \
  -device nvme,drive=d2,serial=LONGOSCTRL2
wait_marker "$TMP/serial-dual.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 120
wait_marker "$TMP/serial-dual.log" '[BLOCK] count=00000003' 10
type_cmd "$TMP/monitor-dual.sock" "install 2 confirm"
wait_marker "$TMP/serial-dual.log" '[INSTALL] PASS id=00000002' 120
type_cmd "$TMP/monitor-dual.sock" "quit"; wait "$QP" 2>/dev/null || true
echo 'QEMU O2 TEST: PASS (AHCI boot+storagetest; dual NVMe controllers; install across controllers)'
echo "artifacts at: $TMP" >&2
