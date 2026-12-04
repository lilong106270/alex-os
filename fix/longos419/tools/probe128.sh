#!/usr/bin/bash
# o104 diag: isolate the go build failure (empty main, minimal deps).
export GOROOT=/usr/lib/go-1.22 GOCACHE=/tmp/gocache GOPATH=/tmp/gopath HOME=/tmp GOENV=off CGO_ENABLED=0 GOPROXY=off
mkdir -p /tmp/gotiny
printf 'package main\n\nfunc main() {}\n' > /tmp/gotiny/main.go
printf 'module gotiny\n\ngo 1.22\n' > /tmp/gotiny/go.mod
cd /tmp/gotiny
/usr/lib/go-1.22/bin/go build -o /tmp/gotiny/hello . > /tmp/gobuild.txt 2>&1
echo "BUILD-RC=$?"
cat /tmp/gobuild.txt
ls -la /tmp/gotiny/
echo BUILD128-DONE
