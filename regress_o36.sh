#!/bin/bash
# O28 full regression: every QEMU suite + host tests + probes.
cd ~/workspace/longos-419/fix/longos419 || exit 1
LOG=~/workspace/longos-419/results/o36-regression.log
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
run install     env LONGOS_QEMU_LOG_DIR=/tmp/lqI sh tools/qemu_install_test.sh
run power       env LONGOS_QEMU_LOG_DIR=/tmp/lqPow sh tools/qemu_power_test.sh
run o2  sh tools/qemu_o2_test.sh
run o3  sh tools/qemu_o3_test.sh
run o4  sh tools/qemu_o4_test.sh
run o5  python3 -u tools/qemu_o5_test.py
run o6  sh tools/qemu_o6_test.sh
run o7  python3 -u tools/qemu_o7_test.py
run o8  python3 -u tools/qemu_o8_test.py
run o9  python3 -u tools/qemu_o9_test.py
run o10 python3 -u tools/qemu_o10_test.py
run o12 python3 -u tools/qemu_o12_test.py
run o12b python3 -u tools/qemu_o12b_test.py
run o13 python3 -u tools/qemu_o13_test.py
run o13c python3 -u tools/qemu_o13c_test.py
run o13d python3 -u tools/qemu_o13d_test.py
run o14 python3 -u tools/qemu_o14_test.py
run o15 python3 -u tools/qemu_o15_test.py
run o16 python3 -u tools/qemu_o16_test.py
run o17 python3 -u tools/qemu_o17_test.py
run o18 python3 -u tools/qemu_o18_test.py
run o19 python3 -u tools/qemu_o19_test.py
run o20 python3 -u tools/qemu_o20_test.py
run o21 python3 -u tools/qemu_o21_test.py
run o22 python3 -u tools/qemu_o22_test.py
run o23 python3 -u tools/qemu_o23_test.py
run o24 python3 -u tools/qemu_o24_test.py
run o25 python3 -u tools/qemu_o25_test.py
run o26 python3 -u tools/qemu_o26_test.py
run o27 python3 -u tools/qemu_o27_test.py
run o28 python3 -u tools/qemu_o28_test.py
run o29 python3 -u tools/qemu_o29_test.py
run o30 python3 -u tools/qemu_o30_test.py
run o31 python3 -u tools/qemu_o31_test.py
run o32 python3 -u tools/qemu_o32_test.py
run o33 python3 -u tools/qemu_o33_test.py
run o34 python3 -u tools/qemu_o34_test.py
run o35 python3 -u tools/qemu_o35_test.py
run o36  python3 -u tools/qemu_o36_test.py
run o36b python3 -u tools/qemu_o36b_test.py
run o36c python3 -u tools/qemu_o36c_test.py
run o36d python3 -u tools/qemu_o36d_test.py
run o36e python3 -u tools/qemu_o36e_test.py
run o36f python3 -u tools/qemu_o36f_test.py
run o38 python3 -u tools/qemu_o38_test.py
run o38b python3 -u tools/qemu_o38b_test.py
run o38c python3 -u tools/qemu_o38c_test.py
run o38d python3 -u tools/qemu_o38d_test.py
run o38e python3 -u tools/qemu_o38e_test.py
run o39 python3 -u tools/qemu_o39_test.py
run o40 python3 -u tools/qemu_o40_test.py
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
