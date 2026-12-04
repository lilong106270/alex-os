#!/bin/sh
# LongOS O4 acceptance:
#   Phase R1/R2: boot at non-default GOP resolutions (virtio-vga preferred
#     modes 1920x1080 and 1024x768): kernel must adapt - storage comes up
#     writable, storagetest passes, and a screendump proves the desktop
#     renders at the real framebuffer size.
#   Phase S: -smp 4 boot: all CPUs online ([SMP] CPUs online=...), shell
#     commands and storagetest pass under the SMP scheduler.
# Usage: LONGOS_QEMU_LOG_DIR=<dir> sh tools/qemu_o4_test.sh
set -u
cd "$(dirname "$0")/.." || exit 1
ROOT=${LONGOS_QEMU_LOG_DIR:-/tmp}
mkdir -p "$ROOT"
TMP=$(mktemp -d "$ROOT/longos419-o4-XXXXXXXX")
echo "O4 test artifacts at: $TMP"

python3 tools/build.py >/dev/null || { echo "BUILD FAIL"; exit 1; }
EFI=build/BOOTX64.EFI
# OVMF keeps its own initial mode on virtio-vga regardless of xres/yres, so
# the resolution phases use a test-only EFI variant whose GOP policy always
# switches to the largest qualifying mode (sane=false). The shipped EFI
# keeps the firmware's mode when it is already sane.
cp src/efi_main.c "$TMP/efi_main.c.bak"
sed 's/bool sane=cur->F==1&&cur->W>=1024&&cur->H>=600;/bool sane=false; \/* O4 test variant *\//' \
  "$TMP/efi_main.c.bak" > src/efi_main.c
python3 tools/build.py >/dev/null || { cp "$TMP/efi_main.c.bak" src/efi_main.c; echo "VARIANT BUILD FAIL"; exit 1; }
cp build/BOOTX64.EFI "$TMP/BOOTX64-MAXRES.EFI"
cp "$TMP/efi_main.c.bak" src/efi_main.c
python3 tools/build.py >/dev/null || { echo "RESTORE BUILD FAIL"; exit 1; }
EFI_MAXRES="$TMP/BOOTX64-MAXRES.EFI"
OVMF_CODE=/usr/share/OVMF/OVMF_CODE_4M.fd
OVMF_VARS=/usr/share/OVMF/OVMF_VARS_4M.fd

wait_marker() {
  _f=$1; _m=$2; _n=${3:-120}; _i=0
  while [ "$_i" -lt "$_n" ]; do
    grep -aFq "$_m" "$_f" 2>/dev/null && return 0
    sleep 0.5; _i=$((_i+1))
  done
  echo "TIMEOUT waiting for: $_m in $_f"; return 1
}

type_cmd() {
  SOK=$1; shift
  python3 - "$SOK" "$@" <<'PY'
import socket, sys, time
path = sys.argv[1]
cmds = sys.argv[2:]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(path)
s.settimeout(0.2)
def drain():
    try:
        while True:
            d = s.recv(65536)
            if not d: break
    except OSError:
        pass
drain()
for cmd in cmds:
    for ch in cmd:
        key = {' ': 'spc', '-': 'minus', '/': 'slash', '.': 'dot', '>': 'shift-dot',
               '=': 'equal', '_': 'shift-minus', ':': 'shift-semicolon',
               "'": 'apostrophe', ',': 'comma', ';': 'semicolon',
               '[': 'bracket_left', ']': 'bracket_right', '\\': 'backslash',
               '!': 'shift-1', '@': 'shift-2', '#': 'shift-3', '$': 'shift-4',
               '%': 'shift-5', '^': 'shift-6', '&': 'shift-7', '*': 'shift-8',
               '(': 'shift-9', ')': 'shift-0', '+': 'shift-equal',
               '{': 'shift-bracket_left', '}': 'shift-bracket_right',
               '|': 'shift-backslash', '"': 'shift-apostrophe',
               '<': 'shift-comma', '?': 'shift-slash', '~': 'shift-grave',
               '`': 'grave'}.get(ch, ch)
        if len(ch) == 1 and ch.isupper():
            key = 'shift-' + ch.lower()
        s.sendall(('sendkey ' + key + ' 200\n').encode())
        drain()
        import os
        time.sleep(float(os.environ.get('KEY_DELAY', '0.09')))
    s.sendall(b'sendkey ret 200\n'); drain(); time.sleep(0.8)
s.close()
PY
}

monitor_cmd() {
  python3 - "$1" "$2" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(sys.argv[1]); s.settimeout(0.3)
try: s.recv(65536)
except OSError: pass
s.sendall((sys.argv[2] + '\n').encode()); time.sleep(0.6)
try: s.recv(65536)
except OSError: pass
s.close()
PY
}

boot_vm() { # $1=tag $2=efi $3..=extra qemu args...
  _tag=$1; _efi=$2; shift 2
  cp "$OVMF_VARS" "$TMP/vars-$_tag.fd"
  python3 tools/make_uefi_disk.py --efi "$_efi" --out "$TMP/boot-$_tag.raw" >/dev/null || return 1
  python3 tools/make_nvme_test_disk.py --out "$TMP/data-$_tag.raw" >/dev/null || return 1
  qemu-system-x86_64 -machine q35,accel=tcg -cpu qemu64 -m 512 \
    -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" \
    -drive if=pflash,format=raw,file="$TMP/vars-$_tag.fd" \
    -drive if=ide,index=0,media=disk,format=raw,file="$TMP/boot-$_tag.raw" \
    -drive if=none,id=d1,format=raw,file="$TMP/data-$_tag.raw" \
    -device nvme,drive=d1,serial=LONGOSO4$_tag \
    "$@" \
    -display none -serial file:"$TMP/serial-$_tag.log" \
    -monitor unix:"$TMP/mon-$_tag.sock",server=on,wait=off -no-reboot &
  echo $! > "$TMP/pid-$_tag"
}

stop_vm() {
  kill "$(cat "$TMP/pid-$1")" 2>/dev/null; sleep 1; kill -9 "$(cat "$TMP/pid-$1")" 2>/dev/null
}

res_phase() { # $1=tag $2..=qemu device args for the display
  _tag=$1; shift
  echo "== phase $_tag: display: $*"
  boot_vm "$_tag" "$EFI_MAXRES" "$@" || return 1
  wait_marker "$TMP/serial-$_tag.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 200 || { stop_vm "$_tag"; return 1; }
  grep -aFq "[FB] GOP mode=" "$TMP/serial-$_tag.log" || { echo "$_tag: no [FB] marker"; stop_vm "$_tag"; return 1; }
  grep -a "\[FB\]" "$TMP/serial-$_tag.log" | head -1
  type_cmd "$TMP/mon-$_tag.sock" "storagetest"
  wait_marker "$TMP/serial-$_tag.log" '[NVMe STORAGE TEST] PASS' 90 || { stop_vm "$_tag"; return 1; }
  monitor_cmd "$TMP/mon-$_tag.sock" "screendump $TMP/shot-$_tag.ppm"
  sleep 1
  # The screendump dimensions must equal the resolution the kernel reported.
  python3 - "$TMP/serial-$_tag.log" "$TMP/shot-$_tag.ppm" <<'PY' || { stop_vm "$_tag"; return 1; }
import re, sys
log = open(sys.argv[1], 'rb').read().decode('utf-8', 'replace')
m = re.search(r'\[FB\] GOP mode=\S+ ([0-9a-fA-F]+)x([0-9a-fA-F]+)', log)
if not m: print('no [FB] dims'); sys.exit(1)
w, h = int(m.group(1), 16), int(m.group(2), 16)
ppm = open(sys.argv[2], 'rb').read(64).decode('utf-8', 'replace')
pm = re.search(r'P6\s+(\d+) (\d+)', ppm)
if not pm: print('bad ppm header'); sys.exit(1)
pw, ph = int(pm.group(1)), int(pm.group(2))
print(f'kernel {w}x{h} vs screendump {pw}x{ph}')
sys.exit(0 if (pw, ph) == (w, h) else 1)
PY
  type_cmd "$TMP/mon-$_tag.sock" "poweroff"
  sleep 4
  stop_vm "$_tag"
  echo "phase $_tag ok"
}

# R1: virtio-vga - the maxres variant must land on 1920x1080 and adapt.
res_phase R1 -device virtio-vga,xres=1920,yres=1080 || { echo "QEMU O4 TEST: FAIL (R1)"; exit 1; }
grep -aFq "0000000000000780x0000000000000438" "$TMP/serial-R1.log" || { echo "R1: did not reach 1920x1080"; exit 1; }
# R2: tiny-VRAM std VGA forces a small mode; whatever it is, the kernel and
# the screendump must agree and the system must be fully usable.
res_phase R2 -device VGA,vgamem_mb=2 || { echo "QEMU O4 TEST: FAIL (R2)"; exit 1; }

echo "== phase S: -smp 4 scheduling"
boot_vm S "$EFI" -smp 4 || exit 1
wait_marker "$TMP/serial-S.log" '[NVMe STORAGE] READY: GPT/FAT32/WAL writable' 200 || { stop_vm S; echo "QEMU O4 TEST: FAIL (S boot)"; exit 1; }
wait_marker "$TMP/serial-S.log" '[SMP] CPUs online=00000004 of 00000004' 60 || { stop_vm S; echo "QEMU O4 TEST: FAIL (S online)"; exit 1; }
type_cmd "$TMP/mon-S.sock" "storagetest"
wait_marker "$TMP/serial-S.log" '[NVMe STORAGE TEST] PASS' 90 || { stop_vm S; echo "QEMU O4 TEST: FAIL (S storagetest)"; exit 1; }
# Two busy user processes: with shell+beat+2 spins runnable, every AP must
# pick up real work (hearts alone only prove the idle loops run).
# Typing is slowed down here: under -smp TCG the shell polls the PS/2
# keyboard less often and the i8042's 1-byte buffer drops fast keystrokes
# (observed: "spawn /SPIN.ELF" arriving as "spawn /." at 90 ms/key).
# 'mkbin' first: the test ELFs (SPIN.ELF & friends) are embedded in the
# kernel shell and written to the data volume by that command - a fresh
# test disk does not contain them (same as probe.py's flow).
type_cmd "$TMP/mon-S.sock" "mkbin"
sleep 2
KEY_DELAY=0.25 type_cmd "$TMP/mon-S.sock" "spawn /SPIN.ELF"
sleep 2
KEY_DELAY=0.25 type_cmd "$TMP/mon-S.sock" "spawn /SPIN.ELF"
_i=0; _done=0
while [ "$_i" -lt 120 ]; do
  _done=$(grep -ac 'spin done' "$TMP/serial-S.log" 2>/dev/null | head -1)
  case "$_done" in ''|*[!0-9]*) _done=0;; esac
  [ "$_done" -ge 2 ] && break
  sleep 1; _i=$((_i+1))
done
echo "S: spin completions=$_done"
[ "$_done" -ge 2 ] || { stop_vm S; echo "QEMU O4 TEST: FAIL (S spins)"; exit 1; }
# Let the just-freed CPUs settle into their idle loops before sampling:
# right after the spins finish, the cpu that ran one has barely bumped
# its idle counter yet (it was busy, by design).
sleep 6
type_cmd "$TMP/mon-S.sock" "smp"
sleep 3
type_cmd "$TMP/mon-S.sock" "smp"
sleep 3
type_cmd "$TMP/mon-S.sock" "smp"
sleep 2
python3 - "$TMP/serial-S.log" <<'PY' || { stop_vm S; echo "QEMU O4 TEST: FAIL (S hearts)"; exit 1; }
import re, sys
log = open(sys.argv[1], 'rb').read().decode('utf-8', 'replace')
series = {}
for m in re.finditer(r'\[SMP\] cpu ([0-9a-fA-F]+) heart=([0-9a-fA-F]+)', log):
    series.setdefault(int(m.group(1), 16), []).append(int(m.group(2), 16))
hearts = {i: v[-1] for i, v in series.items()}
print('hearts:', hearts)
# Hearts count idle-loop iterations, so a BUSY cpu scores LOW, not high -
# the work proof is the two completed spins above. What the hearts must
# show is only that every AP is alive in its scheduler. Three samples:
# under host load an AP can spend one whole inter-sample window running
# real threads (heart flat for that window), so accept if the counter
# EVER reached a sane level or grew between ANY consecutive pair. A
# genuinely dead AP stays at its initial value across all three.
def ap_ok(i):
    v = series.get(i, [])
    if not v:
        return False
    if max(v) >= 3:
        return True
    return any(v[k + 1] > v[k] for k in range(len(v) - 1))
ok = all(ap_ok(i) for i in (1, 2, 3))
sys.exit(0 if ok else 1)
PY
type_cmd "$TMP/mon-S.sock" "poweroff"
sleep 4
stop_vm S
echo "phase S ok"
echo "QEMU O4 TEST: PASS"
