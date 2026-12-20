#!/bin/sh
set -e
cd "$(dirname "$0")/.."
clang -std=c11 -Wall -Wextra -Wno-unused-parameter -Isrc tools/test_dot11_host.c src/dot11.c src/wpa2.c src/sha1.c src/aes.c -o /tmp/test_dot11_host
/tmp/test_dot11_host
