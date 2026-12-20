#!/bin/sh
set -e
cd "$(dirname "$0")/.."
clang -std=c11 -Wall -Wextra -Wno-unused-parameter -Isrc tools/test_wifi_host.c src/wifi.c -o /tmp/test_wifi_host
/tmp/test_wifi_host
