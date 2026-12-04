#!/bin/bash
# O28 full regression: every QEMU suite + host tests + probes.
cd ~/workspace/longos-419/fix/longos419 || exit 1
LOG=~/workspace/longos-419/results/phase3-regression-part2.log
: > "$LOG"
run() {
    local name="$1"; shift
    echo "=== $name ===" >> "$LOG"
    pkill -9 -x qemu-system-x86 2>/dev/null; sleep 1
    rm -rf /tmp/longos419-o* /tmp/lq* /tmp/probe-* 2>/dev/null
    timeout 1200 "$@" >> "$LOG" 2>&1
    echo "--- $name rc=$?" >> "$LOG"
    pkill -9 -x qemu-system-x86 2>/dev/null
    echo "leftover qemu: $(pgrep -x qemu-system-x86 | wc -l)" >> "$LOG"
}
run persistence env LONGOS_QEMU_LOG_DIR=/tmp/lqP sh tools/qemu_nvme_persistence_test.sh
run o41 python3 -u tools/qemu_o41_test.py
run o42 python3 -u tools/qemu_o42_test.py
run o43 python3 -u tools/qemu_o43_test.py
run o44 python3 -u tools/qemu_o44_test.py
run o45 python3 -u tools/qemu_o45_test.py
run o46 python3 -u tools/qemu_o46_test.py
run o47 python3 -u tools/qemu_o47_test.py
run o48 python3 -u tools/qemu_o48_test.py
run o49 python3 -u tools/qemu_o49_test.py
run o50 python3 -u tools/qemu_o50_test.py
run o36g python3 -u tools/qemu_o36g_test.py
run o36h python3 -u tools/qemu_o36h_test.py
run o36i python3 -u tools/qemu_o36i_test.py
run host sh tools/test_storage_host.sh
{
  echo "=== host-bt ===";    clang -std=c11 -I src tools/test_bt_host.c src/bt.c -o /tmp/tbt && /tmp/tbt
  echo "=== host-wifi ===";  clang -std=c11 -I src tools/test_wifi_host.c src/wifi.c -o /tmp/twf && /tmp/twf
  echo "=== host-imap ===";  clang -std=c11 -Wno-string-concatenation -I src tools/test_imap_host.c src/imap.c -o /tmp/tim && /tmp/tim
  echo "=== host-tls ===";  sh tools/test_tls_host.sh
  echo "=== host-dot11 ===";  sh tools/test_dot11_host.sh
  echo "=== host-ime ===";  clang -std=c11 -I src tools/test_ime_host.c src/ime.c -o /tmp/time2 && /tmp/time2
} >> "$LOG" 2>&1
for s in boot ls write nav web persist; do
    echo "=== probe $s ===" >> "$LOG"
    pkill -9 -x qemu-system-x86 2>/dev/null; sleep 1
    timeout 600 python3 ~/workspace/longos-419/probes/probe.py "$s" >> "$LOG" 2>&1
    echo "--- probe $s rc=$?" >> "$LOG"
    pkill -9 -x qemu-system-x86 2>/dev/null
done
echo "ALL DONE" >> "$LOG"
