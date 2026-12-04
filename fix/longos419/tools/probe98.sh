#!/usr/bin/bash
# o98 diag: MAP_SHARED write-back - starved-table repro + exit-flush check
/gotest
printf "FILE3: "
head -c 13 /tmp/shmtest3.bin
echo
echo SHM-DONE
