#!/bin/bash
# Alex OS host toolchain (Ubuntu 24.04). Run once on a fresh machine.
set -e
sudo apt-get update
sudo apt-get install -y clang lld qemu-system-x86 ovmf musl-tools python3
which clang ld.lld qemu-system-x86_64 musl-gcc
echo "Toolchain OK. Build: cd fix/longos419 && python3 tools/build.py"
