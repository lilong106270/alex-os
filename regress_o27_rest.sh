#!/bin/bash
# O27 regression continuation after a runtime restart killed the first
# pass at o18: rerun o18..o26 + the new o27 suite + host + probes.
cd ~/workspace/longos-419/fix/longos419 || exit 1
LOG=~/workspace/longos-419/results/o27-regression.log
run() {
  name=$1; shift
  echo "=== $name (rest) ===" >> "$LOG"
  ( "$@" ) >> "$LOG" 2>&1
  echo "--- $name rc=$? (rest)" >> "$LOG"
}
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
run host sh tools/test_storage_host.sh
echo "=== probes (rest) ===" >> "$LOG"
for s in boot ls write nav web persist; do
  echo "--- probe $s ---" >> "$LOG"
  timeout 600 python3 ~/workspace/longos-419/probes/probe.py "$s" >> "$LOG" 2>&1
  echo "probe $s rc=$?" >> "$LOG"
done
echo "=== ALL DONE (rest) ===" >> "$LOG"
