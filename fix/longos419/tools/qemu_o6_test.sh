#!/bin/sh
# LongOS O6 acceptance: SMP load balancing + IPI wakeups.
#
# Phase B (balance): boot -smp 4, mkbin, run two CPU-bound SPIN user
# processes to completion, then read the scheduler stats through the
# kernel shell's `smp` command (printed on the serial log in hex):
#   - both spins complete (parallel throughput preserved)
#   - migrations stay low: with last_cpu affinity a busy thread should
#     overwhelmingly resume on the CPU that ran it last. Measured
#     2026-10-21: pre-affinity baseline mig=20 for this exact scenario
#     on an idle host; with affinity mig=4-5 idle and mig=10 under a
#     loaded host (more preemption churn, more steals). The gate (16)
#     stays below the no-affinity baseline while tolerating load.
#   - ipi > 0: the reschedule IPI path actually fired (spawn/wake kicks).
# Phase W (wake): spawn ONE spin, then - while it runs - spawn a second
# one; the second spawn must kick an idle AP (ipi counter grows between
# the two `smp` samples).
# Ends with storagetest to prove the storage stack is unharmed.
set -u
cd "$(dirname "$0")/.."
LOGDIR="${LONGOS_QEMU_LOG_DIR:-/tmp}"
mkdir -p "$LOGDIR"
TMP=$(mktemp -d "$LOGDIR/longos419-o6-XXXXXXXX")
EFI=build/BOOTX64.EFI
cleanup(){ rm -rf "$TMP"; }
echo "O6 test artifacts at: $TMP"
trap '[ -f "$TMP/qemu.pid" ] && kill "$(cat "$TMP/qemu.pid")" 2>/dev/null || true' EXIT HUP INT TERM

stop_vm(){ # $1 = key suffix
  [ -f "$TMP/qemu.pid" ] && kill "$(cat "$TMP/qemu.pid")" 2>/dev/null
  sleep 1
}
start_vm(){ # $1 = key suffix, $2 = extra qemu args
  python3 tools/make_uefi_disk.py --efi "$EFI" --out "$TMP/boot-$1.raw" >/dev/null
  python3 tools/make_nvme_test_disk.py --out "$TMP/data-$1.raw" >/dev/null
  cp /usr/share/OVMF/OVMF_VARS_4M.fd "$TMP/vars-$1.fd"
  qemu-system-x86_64 -machine q35,accel=tcg -cpu qemu64 -smp 4 -m 512 \
    -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
    -drive if=pflash,format=raw,file="$TMP/vars-$1.fd" \
    -drive if=ide,index=0,media=disk,format=raw,file="$TMP/boot-$1.raw" \
    -drive if=none,id=d1,format=raw,file="$TMP/data-$1.raw" \
    -device nvme,drive=d1,serial=LONGOSO6 \
    -display none -serial "file:$TMP/serial-$1.log" \
    -monitor "unix:$TMP/mon-$1.sock,server=on,wait=off" -no-reboot $2 &
  echo $! > "$TMP/qemu.pid"
  _i=0; while [ "$_i" -lt 90 ]; do
    grep -aq "READY" "$TMP/serial-$1.log" 2>/dev/null && break
    sleep 1; _i=$((_i+1))
  done
  grep -aq "READY" "$TMP/serial-$1.log"
}
type_cmd(){ # $1 = monitor socket, $2 = text
  python3 - "$1" "$2" <<'PY'
import socket, sys, time, os
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(sys.argv[1]); s.settimeout(0.3)
def cmd(c, w=0.35):
    s.sendall((c + '\n').encode()); time.sleep(w)
    try: s.recv(65536)
    except OSError: pass
cmd('', 0.6)
KEYMAP = {' ': 'spc', '/': 'slash', '.': 'dot', '-': 'minus'}
SHIFTED = {'!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7',
           '*': '8', '(': '9', ')': '0', '_': 'minus', '+': 'equal',
           '{': 'bracket_left', '}': 'bracket_right', '|': 'backslash',
           ':': 'semicolon', '"': 'apostrophe', '<': 'comma', '>': 'dot',
           '?': 'slash', '~': 'grave'}
BASE_EXTRA = {'\\': 'backslash', '[': 'bracket_left', ']': 'bracket_right',
              ';': 'semicolon', "'": 'apostrophe', ',': 'comma', '=': 'equal'}
for ch in sys.argv[2]:
    if ch in SHIFTED: key = 'shift-' + SHIFTED[ch]
    elif ch in KEYMAP: key = KEYMAP[ch]
    elif ch in BASE_EXTRA: key = BASE_EXTRA[ch]
    elif ch.isupper(): key = 'shift-' + ch.lower()
    else: key = ch
    # hyphen form + explicit hold time: the only reliable combo syntax
    cmd('sendkey ' + key + ' 200', float(os.environ.get('KEY_DELAY', '0.09')))
cmd('sendkey ret 200', 1.0)
s.close()
PY
}
wait_grep(){ # $1 = file, $2 = pattern, $3 = seconds
  _i=0; while [ "$_i" -lt "$3" ]; do
    grep -aq "$2" "$1" 2>/dev/null && return 0
    sleep 1; _i=$((_i+1))
  done; return 1
}
stats_of(){ # $1 = serial log -> "mig ipi" (decimal) of the LAST stats line
  python3 - "$1" <<'PY'
import re, sys
log = open(sys.argv[1], 'rb').read().decode('utf-8', 'replace')
mig = ipi = None
for m in re.finditer(r'\[SMP\] mig=([0-9a-fA-F]+) ipi=([0-9a-fA-F]+)', log):
    mig, ipi = int(m.group(1), 16), int(m.group(2), 16)
print(mig if mig is not None else -1, ipi if ipi is not None else -1)
PY
}

python3 tools/build.py >/dev/null || { echo "BUILD FAILED"; exit 1; }

# ---------------- phase B: two spins + stats ----------------
start_vm B "" || { echo "QEMU O6 TEST: FAIL (boot)"; exit 1; }
# AP bring-up under a loaded host can take seconds per CPU (the INIT/SIPI
# waits are spin-count based), and start_vm's READY match can hit the
# earlier "[NVMe STORAGE] READY" line - so WAIT for the SMP summary.
wait_grep "$TMP/serial-B.log" "online=00000004" 90 || { stop_vm B; echo "QEMU O6 TEST: FAIL (online)"; exit 1; }
KEY_DELAY=0.2 type_cmd "$TMP/mon-B.sock" "mkbin"
sleep 2
KEY_DELAY=0.25 type_cmd "$TMP/mon-B.sock" "spawn /SPIN.ELF"
sleep 1
KEY_DELAY=0.25 type_cmd "$TMP/mon-B.sock" "spawn /SPIN.ELF"
_i=0; _done=0
while [ "$_i" -lt 150 ]; do
  _done=$(grep -ac 'spin done' "$TMP/serial-B.log" 2>/dev/null | head -1)
  case "$_done" in ''|*[!0-9]*) _done=0;; esac
  [ "$_done" -ge 2 ] && break
  sleep 1; _i=$((_i+1))
done
echo "B: spin completions=$_done"
[ "$_done" -ge 2 ] || { stop_vm B; echo "QEMU O6 TEST: FAIL (B spins)"; exit 1; }
sleep 3
type_cmd "$TMP/mon-B.sock" "smp"
sleep 2
set -- $(stats_of "$TMP/serial-B.log"); MIG_B=$1; IPI_B=$2
echo "B: mig=$MIG_B ipi=$IPI_B"
# Phase W continues on this same boot: one more spawn must add IPIs.
KEY_DELAY=0.25 type_cmd "$TMP/mon-B.sock" "spawn /SPIN.ELF"
sleep 3
type_cmd "$TMP/mon-B.sock" "smp"
sleep 2
set -- $(stats_of "$TMP/serial-B.log"); MIG_W=$1; IPI_W=$2
echo "W: mig=$MIG_W ipi=$IPI_W"
type_cmd "$TMP/mon-B.sock" "storagetest"
wait_grep "$TMP/serial-B.log" "STORAGE TEST] PASS" 60 || { stop_vm B; echo "QEMU O6 TEST: FAIL (storagetest)"; exit 1; }
stop_vm B

MIG_LIMIT=${MIG_LIMIT:-16}
[ "$MIG_B" -ge 0 ] && [ "$MIG_B" -le "$MIG_LIMIT" ] || { echo "QEMU O6 TEST: FAIL (mig $MIG_B > $MIG_LIMIT)"; exit 1; }
[ "$IPI_B" -gt 0 ] || { echo "QEMU O6 TEST: FAIL (no IPI fired)"; exit 1; }
[ "$IPI_W" -gt "$IPI_B" ] || { echo "QEMU O6 TEST: FAIL (spawn did not kick: ipi $IPI_B -> $IPI_W)"; exit 1; }
echo "QEMU O6 TEST: PASS"
