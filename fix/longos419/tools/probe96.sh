#!/usr/bin/bash
# o96 QUIT-dump v19: up to 6 attempts in one boot; QUIT-dump the first
# attempt that wedges (no progress for 45 guest-seconds).
echo FSB-START
mkdir -p /tmp/gotiny
printf 'package main\n\nfunc main() {}\n' > /tmp/gotiny/main.go
printf 'module gotiny\n\ngo 1.22\n' > /tmp/gotiny/go.mod
cd /tmp/gotiny
for att in 1 2 3 4 5 6; do
  rm -f /tmp/gd.txt
  /gotest open > /tmp/gd.txt 2>&1 &
  GPID=$!
  echo "FSB-ATTEMPT $att pid=$GPID"
  t0=$(date +%s); wedged=0
  while :; do
    n=$(wc -l < /tmp/gd.txt)
    now=$(date +%s)
    if [ "$n" -ge 21 ]; then break; fi
    if [ $((now - t0)) -ge 45 ]; then wedged=1; break; fi
  done
  if [ "$wedged" = 0 ]; then
    wait $GPID 2>/dev/null
    echo "FSB-ATTEMPT-OK $att"
    continue
  fi
  echo "FSB-WEDGED attempt=$att lines=$n"
  kill -QUIT $GPID
  last=-1; stable=0; t1=$(date +%s)
  while [ $(( $(date +%s) - t1 )) -lt 90 ]; do
    sz=$(wc -c < /tmp/gd.txt)
    if [ "$sz" = "$last" ]; then
      stable=$((stable + 1))
      if [ "$stable" -ge 3 ]; then break; fi
    else
      stable=0; last=$sz
    fi
  done
  echo "FSB-DUMPSIZE $last"
  kill -9 $GPID 2>/dev/null
  break
done
echo FSB-DUMP-BEGIN
cat /tmp/gd.txt
echo FSB-DONE
