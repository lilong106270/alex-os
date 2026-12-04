# LongOS 4.14 — NVMe/WAL boot acceptance instrumentation

## Scope

4.14 builds on 4.13 and adds serial evidence to the NVMe startup path so a QEMU/OVMF run can distinguish:

- PCI NVMe class match and BAR0 presence;
- controller-ready, Identify Namespace, MSI and I/O queue setup failures;
- successful namespace registration, including namespace sector count and LBA size;
- block-device discovery and GPT/FAT32 mount result;
- WAL mount/recovery success and writable state;
- the existing first-boot write/read test, directory transaction test, and second-boot persistence readback.

The persistence script now requires both `[NVMe INIT] PASS namespace sectors=` and `[WAL] MOUNT/RECOVERY PASS; writable` before issuing guest storage commands. On failure it preserves serial logs, QEMU stderr and disposable images for diagnosis. It uses the same temporary NVMe image across both boots.

## Build and host regression

From this source directory:

```sh
python3 tools/build.py
sh tools/test_storage_host.sh
```

The current build produces `build/BOOTX64.EFI` as an x86-64 PE32+ EFI application. The build still reports a pre-existing const-qualifier warning in `src/efi_main.c`.

## QEMU/OVMF acceptance

```sh
sh tools/qemu_nvme_persistence_test.sh
```

The test expects `qemu-system-x86_64` plus OVMF CODE and VARS firmware. If firmware is not in common locations, set:

```sh
OVMF_CODE=/path/to/OVMF_CODE.fd OVMF_VARS=/path/to/OVMF_VARS.fd \
  sh tools/qemu_nvme_persistence_test.sh
```

The script creates disposable GPT/FAT32 boot and NVMe images, boots twice, verifies namespace and writable WAL mount markers, runs `storagetest` and `storageoptest` on boot one, and `storageverify` on boot two. It prints `QEMU NVMe PERSISTENCE TEST: PASS` only if all markers are observed. Failed runs retain a temp directory path containing serial logs and images.

## Actual execution status in the build environment

- `python3 tools/build.py`: PASS.
- `sh tools/test_storage_host.sh`: PASS (WAL, FAT32/WAL/VFS, VFS host tests).
- UEFI boot image generation: PASS.
- NVMe test image verification: PASS (GPT CRC, FAT32 BPB, WAL superblock, FAT mirrors).
- QEMU/OVMF guest run: **NOT RUN**. `qemu-system-x86_64` is not installed. An attempt to refresh Debian package indexes timed out due to repository network access. The QEMU script returned exit code 77 (`SKIP`).

Therefore no claim is made that the guest actually discovered NVMe, mounted WAL, or survived a reboot in QEMU. Those remain acceptance gates to be run in an environment with QEMU and OVMF.

## Safety

Use only the disposable images produced by the test script. Do not point the test at physical disks or important data. Until QEMU two-boot persistence passes, LongOS disk writes remain experimental.
