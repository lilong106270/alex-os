#!/bin/bash
# o103: LTP subset baseline runner. Each test writes its own file
# under /ltp-out/ (one file per test: the b4 run showed a shared
# append file can lose whole tests' output when a guest write path
# aliases blocks - the results file's first block came back holding
# an LTP checkpoint page, "LTPM"). The host extracts the files from
# the disk image afterwards; serial is only trusted for the TESTING
# progress lines and the final LTP-DONE marker. Each test gets a
# 60 s python watchdog (best effort: a test wedged inside a syscall
# cannot be SIGKILLed; the host harness has a stall guard for that).
# rc bits (LTP new API): 1=fail, 2=brok, 4=warn, 32=conf(skip).
# o104: run each test under job control (set -m) so it leads its own
# process group, and SIGKILL the whole group after the main pid exits
# or times out. The old single-pid watchdog leaked live descendants
# (fzsync spinners, checkpoint waiters, daemonized helpers) as orphans
# until the 32-slot proc table filled and later tests died with
# fork(): EAGAIN (b8/b9 batches; solo runs were always fine).
mkdir -p /tmp /ltp-out
set -m
# o120: run from the bin dir like real LTP - tst_resource_copy's last
# resort is the start dir (finds *_child helpers), and fcntl07's
# execlp(TCID) needs the bin dir on PATH.
cd /ltp
export PATH="/ltp:$PATH"
for n in $(cat /ltp/order.txt); do
  t=/ltp/$n
  R=/ltp-out/$n.txt
  echo "### TEST $n" > $R
  echo "TESTING $n"
  "$t" >> $R 2>&1 &
  pid=$!
  python3 -c "
import time,os,signal,sys
time.sleep(60)
for x in (int(sys.argv[1]), -int(sys.argv[1])):
    try: os.kill(x, signal.SIGKILL)
    except OSError: pass
" $pid 2>/dev/null &
  wp=$!
  wait $pid
  rc=$?
  kill $wp 2>/dev/null
  wait $wp 2>/dev/null
  kill -KILL -$pid 2>/dev/null
  echo "### END $n rc=$rc" >> $R
done
echo done > /ltp-out/_done
echo LTP-DONE
