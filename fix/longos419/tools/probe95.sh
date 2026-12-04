#!/usr/bin/bash
# o90 main probe: go version, tiny list, full list, build, run hello.
export GOROOT=/usr/lib/go-1.22 GOCACHE=/tmp/gocache GOPATH=/tmp/gopath HOME=/tmp GOENV=off CGO_ENABLED=0 GOPROXY=off
mkdir -p /tmp/gohello /tmp/gotiny
printf 'package main\n\nfunc main() {}\n' > /tmp/gotiny/main.go
printf 'module gotiny\n\ngo 1.22\n' > /tmp/gotiny/go.mod
printf 'package main\n\nimport "fmt"\n\nfunc main() { fmt.Println("GO-HELLO-42") }\n' > /tmp/gohello/main.go
printf 'module gohello\n\ngo 1.22\n' > /tmp/gohello/go.mod
/usr/lib/go-1.22/bin/go version > /tmp/goversion.txt 2>&1 && echo GO-VERSION-OK
cd /tmp/gotiny && /usr/lib/go-1.22/bin/go list -e -deps . > /tmp/golist-tiny.txt 2>&1 && echo GO-LIST-TINY-OK
cd /tmp/gohello && /usr/lib/go-1.22/bin/go list -e -deps . > /tmp/golist.txt 2>&1 && echo GO-LIST-OK
/usr/lib/go-1.22/bin/go build -o /tmp/gohello/hello . > /tmp/gobuild.txt 2>&1 && echo GO-BUILD-OK
/tmp/gohello/hello > /tmp/gohello-out.txt 2>&1
cat /tmp/gohello-out.txt
grep -a "GO-HELLO-42" /tmp/gohello-out.txt > /dev/null && echo GO-HELLO-OK
echo GO-DONE
