#!/usr/bin/bash
# o97 diag: what file list does the guest go tool see for package runtime?
export GOROOT=/usr/lib/go-1.22 GOCACHE=/tmp/gocache GOPATH=/tmp/gopath HOME=/tmp GOENV=off CGO_ENABLED=0 GOPROXY=off
cd /tmp
/usr/lib/go-1.22/bin/go list -f '{{join .GoFiles " "}}' runtime > /tmp/rtfiles.txt 2>/tmp/rtfiles.err
echo RT-LIST-RC $?
ls /usr/lib/go-1.22/src/runtime > /tmp/rtls.txt 2>&1
wc -l /tmp/rtfiles.txt /tmp/rtls.txt
echo RT-DONE
