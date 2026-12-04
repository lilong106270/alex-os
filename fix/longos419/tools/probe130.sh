#!/usr/bin/bash
# o104 diag2: split rustc codegen vs link.
export HOME=/tmp
mkdir -p /tmp/rshello
printf 'fn main() { println!("RUST-HELLO-42"); }\n' > /tmp/rshello/main.rs
cd /tmp/rshello
/usr/bin/rustc -O --emit=obj -o hello.o main.rs > /tmp/rs1.txt 2>&1
echo "CODEGEN-RC=$?"
cat /tmp/rs1.txt
ls -la hello.o 2>/dev/null
/usr/bin/rustc -O main.rs -o hello > /tmp/rs2.txt 2>&1
echo "FULL-RC=$?"
cat /tmp/rs2.txt
echo RUST130-DONE
