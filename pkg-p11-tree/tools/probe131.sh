#!/usr/bin/bash
# o104 diag3: is the libgcc_s dlopen path broken, or rustc's allocator?
export HOME=/tmp
ls -la /usr/lib/x86_64-linux-gnu/libgcc_s.so.1
python3 -c "import ctypes; ctypes.CDLL('libgcc_s.so.1'); print('DL-OK')" 2>&1
echo "PY-RC=$?"
mkdir -p /tmp/rshello
printf 'fn main() { println!("RUST-HELLO-42"); }\n' > /tmp/rshello/main.rs
cd /tmp/rshello
/usr/bin/rustc -O --emit=obj -o hello.o main.rs > /tmp/rs1.txt 2>&1
echo "CODEGEN-RC=$?"
cat /tmp/rs1.txt
echo RUST131-DONE
