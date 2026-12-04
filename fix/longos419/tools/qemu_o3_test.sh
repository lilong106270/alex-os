#!/bin/sh
# O3 acceptance: USB mass storage (xHCI BOT/SCSI).
#   A: system volume lives on a USB stick (usb-storage) - mount + storagetest.
#   B: running from the USB system, install onto a blank NVMe disk
#      (the USB system disk itself must be refused).
#   C: the installed NVMe disk boots standalone, writable + storagetest.
#   D: informational - is the USB HID keyboard path delivering keystrokes?
#      (sendkey reaches PS/2 and USB keyboards in QEMU; a clean PASS means
#      the shell got the command exactly once.)
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
QEMU=${QEMU:-qemu-system-x86_64}
CODE=/usr/share/OVMF/OVMF_CODE_4M.fd; VARS=/usr/share/OVMF/OVMF_VARS_4M.fd
[ -f "$CODE" ] && [ -f "$VARS" ] || { echo 'SKIP: OVMF 4M files not found' >&2; exit 77; }
LOGROOT=${LONGOS_QEMU_LOG_DIR:-/tmp/longos-qemu-logs}; mkdir -p "$LOGROOT"
TMP="$LOGROOT/longos419-o3-$(date +%Y%m%d-%H%M%S)-$$"; mkdir -p "$TMP"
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
wait_exit(){ for n in $(seq 1 40); do kill -0 "$QP" 2>/dev/null || return 0; sleep .25; done; type_cmd "$1" "quit" || true; wait "$QP" 2>/dev/null || true; }
boot_vm(){
  phase=$1; shift
  "$QEMU" -machine q35,accel=tcg -cpu qemu64 -m 512 \
    -drive if=pflash,format=raw,readonly=on,file="$CODE" \
    -drive if=pflash,format=raw,file="$TMP/OVMF_VARS.fd" \
    -drive if=ide,index=0,media=disk,format=raw,file="$TMP/boot.raw" \
    "$@" \
    -display none -serial file:"$TMP/serial-$phase.log" -monitor unix:"$TMP/monitor-$phase.sock",server=on,wait=off -no-reboot \
    >"$TMP/qemu-$phase.stderr" 2>&1 & QP=$!
}
USB_ARGS="-device qemu-xhci,id=xhci0 -drive if=none,id=u1,format=raw,file=$TMP/data.raw -device usb-storage,drive=u1,bus=xhci0.0"

echo "== phase A: system volume on USB mass storage"
boot_vm A $USB_ARGS
wait_marker "$TMP/serial-A.log" '[USB MSC] PASS' 160
wait_marker "$TMP/serial-A.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 60
type_cmd "$TMP/monitor-A.sock" "storagetest"
wait_marker "$TMP/serial-A.log" '[NVMe STORAGE TEST] PASS' 60
type_cmd "$TMP/monitor-A.sock" "poweroff"
wait_exit "$TMP/monitor-A.sock"
echo "phase A ok"

echo "== phase B: install from USB system onto blank NVMe"
boot_vm B $USB_ARGS \
  -drive if=none,id=n1,format=raw,file="$TMP/blank.raw" \
  -device nvme,drive=n1,serial=LONGOSO3NV
wait_marker "$TMP/serial-B.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 160
type_cmd "$TMP/monitor-B.sock" "install"
sleep 2
BLANK_ID=$(grep -F 'sectors=00000000000A0000' "$TMP/serial-B.log" | tail -1 | sed -n 's/.*disk id=0*\([0-9][0-9]*\).*/\1/p')
SYS_ID=$(grep -F 'system=1' "$TMP/serial-B.log" | tail -1 | sed -n 's/.*disk id=0*\([0-9][0-9]*\).*/\1/p')
echo "blank id=$BLANK_ID system id=$SYS_ID"
[ -n "$BLANK_ID" ] && [ -n "$SYS_ID" ] || { echo "FAIL: could not parse install list" >&2; tail -30 "$TMP/serial-B.log" >&2; exit 1; }
type_cmd "$TMP/monitor-B.sock" "install $SYS_ID confirm"
wait_marker "$TMP/serial-B.log" '[INSTALL] FAIL refused: that is the running system disk' 60
type_cmd "$TMP/monitor-B.sock" "install $BLANK_ID confirm"
wait_marker "$TMP/serial-B.log" '[INSTALL] PASS' 120
type_cmd "$TMP/monitor-B.sock" "poweroff"
wait_exit "$TMP/monitor-B.sock"
echo "phase B ok"

echo "== phase C: installed NVMe disk boots standalone"
cp "$TMP/blank.raw" "$TMP/blank-boot.raw"
# boot from the installed disk's own ESP (as the IDE disk), data on NVMe
"$QEMU" -machine q35,accel=tcg -cpu qemu64 -m 512 \
  -drive if=pflash,format=raw,readonly=on,file="$CODE" \
  -drive if=pflash,format=raw,file="$TMP/OVMF_VARS.fd" \
  -drive if=ide,index=0,media=disk,format=raw,file="$TMP/blank-boot.raw" \
  -drive if=none,id=d1,format=raw,file="$TMP/blank.raw" \
  -device nvme,drive=d1,serial=LONGOSO3DATA \
  -display none -serial file:"$TMP/serial-C.log" -monitor unix:"$TMP/monitor-C.sock",server=on,wait=off -no-reboot \
  >"$TMP/qemu-C.stderr" 2>&1 & QP=$!
wait_marker "$TMP/serial-C.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 160
type_cmd "$TMP/monitor-C.sock" "storagetest"
wait_marker "$TMP/serial-C.log" '[NVMe STORAGE TEST] PASS' 60
type_cmd "$TMP/monitor-C.sock" "poweroff"
wait_exit "$TMP/monitor-C.sock"
echo "phase C ok"

echo "== phase D (informational): USB keyboard attached"
boot_vm D \
  -drive if=none,id=d1,format=raw,file="$TMP/data.raw" \
  -device nvme,drive=d1,serial=LONGOSO3D \
  -device qemu-xhci,id=xhci0 \
  -device usb-kbd,bus=xhci0.0
wait_marker "$TMP/serial-D.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 160
type_cmd "$TMP/monitor-D.sock" "storagetest"
if wait_marker "$TMP/serial-D.log" '[NVMe STORAGE TEST] PASS' 60; then
  echo "HID VERDICT: storagetest executed with usb-kbd attached (at least one keyboard path delivers clean commands)"
else
  echo "HID VERDICT: command did NOT execute clean; see $TMP/serial-D.log"
fi
type_cmd "$TMP/monitor-D.sock" "poweroff" || true
wait_exit "$TMP/monitor-D.sock"
echo 'QEMU O3 TEST: PASS (phases A-C; D informational)'
