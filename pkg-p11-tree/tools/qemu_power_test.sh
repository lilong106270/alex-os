#!/bin/sh
# Power management test: `poweroff` must actually exit QEMU via ACPI
# S5; `reboot` must cycle the machine (boot markers appear twice).
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
QEMU=${QEMU:-qemu-system-x86_64}
CODE=/usr/share/OVMF/OVMF_CODE_4M.fd; VARS=/usr/share/OVMF/OVMF_VARS_4M.fd
[ -f "$CODE" ] && [ -f "$VARS" ] || { echo 'SKIP: OVMF 4M files not found' >&2; exit 77; }
LOGROOT=${LONGOS_QEMU_LOG_DIR:-$ROOT/artifacts/qemu-acceptance}; mkdir -p "$LOGROOT"
TMP="$LOGROOT/longos419-power-$(date +%Y%m%d-%H%M%S)-$$"; mkdir -p "$TMP"
cp "$VARS" "$TMP/OVMF_VARS.fd"
python3 "$ROOT/tools/make_uefi_disk.py" --efi "$ROOT/build/BOOTX64.EFI" --out "$TMP/boot.raw" >/dev/null
python3 "$ROOT/tools/make_nvme_test_disk.py" --out "$TMP/nvme-data.raw" >/dev/null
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
  phase=$1
  "$QEMU" -machine q35,accel=tcg -cpu qemu64 -m 512 \
    -drive if=pflash,format=raw,readonly=on,file="$CODE" \
    -drive if=pflash,format=raw,file="$TMP/OVMF_VARS.fd" \
    -drive if=ide,index=0,media=disk,format=raw,file="$TMP/boot.raw" \
    -drive if=none,id=d1,format=raw,file="$TMP/nvme-data.raw" \
    -device nvme,drive=d1,serial=LONGOS419DATA \
    -display none -serial file:"$TMP/serial-$phase.log" -monitor unix:"$TMP/monitor-$phase.sock",server=on,wait=off \
    >"$TMP/qemu-$phase.stderr" 2>&1 & QP=$!
}
echo "== poweroff"
boot_vm off
wait_marker "$TMP/serial-off.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 120
type_cmd "$TMP/monitor-off.sock" "poweroff"
ok=0; for n in $(seq 1 60); do kill -0 "$QP" 2>/dev/null || { ok=1; break; }; sleep .25; done
if [ "$ok" != 1 ]; then echo "FAIL: QEMU still running after poweroff" >&2; kill "$QP" 2>/dev/null || true; exit 1; fi
wait "$QP" 2>/dev/null || true
grep -Fq '[POWER] poweroff via ACPI S5' "$TMP/serial-off.log" || { echo "FAIL: power marker missing" >&2; exit 1; }
echo "== reboot"
boot_vm reb
wait_marker "$TMP/serial-reb.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 120
type_cmd "$TMP/monitor-reb.sock" "reboot"
# after reboot the storage-ready marker must appear a second time
ok=0; for n in $(seq 1 160); do c=$(grep -Fc '[NVMe STORAGE] READY' "$TMP/serial-reb.log" 2>/dev/null || true); [ "$c" -ge 2 ] && { ok=1; break; }; sleep .25; done
type_cmd "$TMP/monitor-reb.sock" "quit" || true
wait "$QP" 2>/dev/null || true
[ "$ok" = 1 ] || { echo "FAIL: no second boot after reboot" >&2; tail -30 "$TMP/serial-reb.log" >&2; exit 1; }
echo 'QEMU POWER TEST: PASS (ACPI S5 poweroff exits VM; reboot boots twice)'
echo "artifacts at: $TMP" >&2
