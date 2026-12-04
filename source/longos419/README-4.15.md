# LongOS 4.15 — FAT32 mount and path hardening

## Scope

4.15 builds on the 4.14 NVMe/WAL diagnostics and focuses on rejecting malformed FAT32 geometry before filesystem code uses it:

- validate sector size, power-of-two sectors-per-cluster, cluster-size upper bound, FAT count, reserved sectors, FAT region bounds, volume size against the block device, FAT entry capacity, and root cluster range;
- validate cluster IDs before reading FAT entries and reject links that point outside the volume's data-cluster range;
- reject path components longer than the fixed 63-byte component buffer instead of splitting a long component into multiple pseudo-components;
- add a standalone host test covering invalid BPB geometry and volume bounds.

This is a hardening release, not a claim of full FAT32 conformance. It does not add long-file-name creation, directory-chain growth, or a larger WAL transaction capacity.

## Build and host tests

```sh
python3 tools/build.py
sh tools/test_storage_host.sh
```

Expected host test lines include:

- `WAL HOST TEST: PASS`
- `FAT32+WAL/VFS TEST: PASS`
- `VFS HOST TEST: PASS`
- `FAT32 MOUNT VALIDATION TEST: PASS`

The build still emits a pre-existing const-qualifier warning in `src/efi_main.c`.

## QEMU/OVMF persistence acceptance

```sh
sh tools/qemu_nvme_persistence_test.sh
```

The script requires QEMU and OVMF CODE/VARS. This build environment does not have `qemu-system-x86_64`, so the script returns `77 (SKIP)`. QEMU guest boot, NVMe discovery, WAL mount, and reboot readback are **not verified here**.

## Safety

Use only the disposable generated QEMU images. Do not run WAL formatting or destructive tests against real disks. Keep LongOS disk writes limited to test images until QEMU two-boot persistence and hardware testing pass.
