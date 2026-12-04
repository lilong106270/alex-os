#!/bin/bash
cd /tmp
time /ltp/fcntl14 -n 100 > /f14out.txt 2>&1
echo F14-RC=$? >> /f14out.txt
echo F14-SCRIPT-DONE
