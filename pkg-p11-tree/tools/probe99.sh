#!/usr/bin/bash
# o91 main probe: rustc version, compile a println hello, run it.
export HOME=/tmp
mkdir -p /tmp/rshello
printf 'fn main() { println!("RUST-HELLO-42"); }\n' > /tmp/rshello/main.rs
/usr/bin/rustc --version > /tmp/rsversion.txt 2>&1 && echo RUST-VERSION-OK
cd /tmp/rshello && /usr/bin/rustc -O main.rs -o hello > /tmp/rsbuild.txt 2>&1 && echo RUST-BUILD-OK
/tmp/rshello/hello > /tmp/rshello-out.txt 2>&1
cat /tmp/rshello-out.txt
grep -a "RUST-HELLO-42" /tmp/rshello-out.txt > /dev/null && echo RUST-HELLO-OK
echo RUST-DONE
