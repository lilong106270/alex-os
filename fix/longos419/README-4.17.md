# LongOS 4.17

LongOS 4.17 is a development build of a UEFI x86-64 hobby OS. It is not a general-purpose OS and has not been hardware-qualified.

## Build and regression

```sh
python3 tools/build.py
sh tools/test_storage_host.sh
```

The host regression exercises WAL commit/recovery and injected failure boundaries, FAT32/VFS growth/shrink/create/mkdir/unlink/rename transaction cases, FAT-copy/reachability checks, partial-sector writes, WAL corruption fail-closed behavior, VFS behavior, and FAT32 mount geometry validation.

## QEMU/OVMF dual-boot persistence acceptance

```sh
OVMF_CODE=/path/to/OVMF_CODE.fd \
OVMF_VARS=/path/to/OVMF_VARS.fd \
LONGOS_QEMU_LOG_DIR="$PWD/artifacts/qemu-acceptance" \
sh tools/qemu_nvme_persistence_test.sh
```

The test uses disposable boot/NVMe images, performs two boots, checks serial markers for NVMe namespace detection and writable WAL mount/recovery, runs storage and directory operations, then checks the persistent file after reboot. Serial logs and temporary disk images are retained in the selected log directory even on success. The logs are actual evidence only after the script completes with `QEMU NVMe PERSISTENCE TEST: PASS`.

**Environment limitation:** this build environment does not contain `qemu-system-x86_64` or discoverable OVMF firmware. The QEMU acceptance test therefore cannot be run here; no real serial logs or successful reboot persistence result are claimed. The test script should be run on a machine with QEMU and matching OVMF firmware.

## Storage safety and scope

- WAL occupies partition-relative sectors 12–21.
- WAL corruption or an invalid WAL must fail closed; never autoformat a volume.
- Existing FAT32 creation supports 8.3 short names; LFN creation and directory-chain expansion are still not implemented. Rename is limited to same-directory 8.3 entries. Empty-directory removal only.
- Keep fault injection and all write tests on disposable images; do not use real disks.

## Next filesystem milestone

Implement LFN creation with checksum validation, then directory-chain expansion under explicit WAL transaction limits. Only after the QEMU/OVMF two-boot acceptance has actually passed should user-process work become the primary focus.
