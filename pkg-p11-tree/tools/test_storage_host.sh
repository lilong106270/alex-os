#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
mkdir -p "$ROOT/build"
cc -std=c11 "$ROOT/tools/wal_host_test.c" "$ROOT/src/wal.c" -o "$ROOT/build/wal_host_test"
"$ROOT/build/wal_host_test"
cc -std=c11 "$ROOT/tools/fat32_wal_crash_test.c" "$ROOT/src/fat32.c" "$ROOT/src/wal.c" "$ROOT/src/fs.c" "$ROOT/src/exfat.c" "$ROOT/src/vfs.c" "$ROOT/src/ramfs.c" "$ROOT/src/gpt.c" -o "$ROOT/build/fat32_wal_crash_test"
"$ROOT/build/fat32_wal_crash_test"

cc -std=c11 "$ROOT/tools/vfs_host_test.c" "$ROOT/src/vfs.c" -o "$ROOT/build/vfs_host_test"
"$ROOT/build/vfs_host_test"

cc -std=c11 "$ROOT/tools/writefile_host_test.c" "$ROOT/src/fat32.c" "$ROOT/src/wal.c" "$ROOT/src/fs.c" "$ROOT/src/exfat.c" "$ROOT/src/vfs.c" "$ROOT/src/ramfs.c" "$ROOT/src/gpt.c" -o "$ROOT/build/writefile_host_test"
"$ROOT/build/writefile_host_test"

cc -std=c11 "$ROOT/tools/bigfile_host_test.c" "$ROOT/src/fat32.c" "$ROOT/src/wal.c" "$ROOT/src/fs.c" "$ROOT/src/exfat.c" "$ROOT/src/vfs.c" "$ROOT/src/ramfs.c" "$ROOT/src/gpt.c" -o "$ROOT/build/bigfile_host_test"
"$ROOT/build/bigfile_host_test"

cc -std=c11 "$ROOT/tools/fat32_mount_validation_test.c" "$ROOT/src/fat32.c" "$ROOT/src/wal.c" -o "$ROOT/build/fat32_mount_validation_test"
"$ROOT/build/fat32_mount_validation_test"

cc -std=c11 "$ROOT/tools/sha256_host_test.c" "$ROOT/src/sha256.c" -o "$ROOT/build/sha256_host_test"
cc -std=c11 "$ROOT/tools/sha512_host_test.c" "$ROOT/src/sha512.c" -o "$ROOT/build/sha512_host_test"
cc -std=c11 "$ROOT/tools/ed25519_host_test.c" "$ROOT/src/ed25519.c" "$ROOT/src/sha512.c" -o "$ROOT/build/ed25519_host_test"
"$ROOT/build/ed25519_host_test"
"$ROOT/build/sha512_host_test"
"$ROOT/build/sha256_host_test"
