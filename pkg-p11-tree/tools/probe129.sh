#!/usr/bin/bash
# o104 diag: isolate the rustc build failure.
export HOME=/tmp
mkdir -p /tmp/rshello
printf 'fn main() { println!("RUST-HELLO-42"); }\n' > /tmp/rshello/main.rs
cd /tmp/rshello && /usr/bin/rustc -O main.rs -o hello > /tmp/rsbuild.txt 2>&1
echo "RUST-RC=$?"
cat /tmp/rsbuild.txt
ls -la /tmp/rshello/
echo RUST128-DONE
