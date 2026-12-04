# LongOS 4.16

LongOS 4.16 is a development build of a UEFI x86-64 hobby OS. It is not yet a general-purpose OS and has not been hardware-qualified.

## Build and host regression

```sh
python3 tools/build.py
sh tools/test_storage_host.sh
```

The host regression exercises WAL commit/recovery and injected failure boundaries, FAT32/VFS growth/shrink/create/mkdir/unlink/rename transaction cases, FAT-copy/reachability checks, partial-sector writes, WAL corruption fail-closed behavior, VFS behavior, and FAT32 mount geometry validation.

## QEMU/OVMF persistence acceptance

```sh
OVMF_CODE=/path/to/OVMF_CODE.fd \
OVMF_VARS=/path/to/OVMF_VARS.fd \
sh tools/qemu_nvme_persistence_test.sh
```

The script boots twice against disposable GPT/FAT32 images, captures serial output, checks NVMe namespace and writable WAL mount markers, creates a test file and directory operations on boot one, and verifies the file after reboot. It prints both serial logs on success; on failure it retains the temporary directory and logs.

**Current environment status:** the build and host regression pass. `qemu-system-x86_64` is not installed here, so the QEMU/OVMF dual-boot test returns SKIP (exit code 77). No actual serial log proving NVMe recognition, WAL recovery, or reboot persistence has been captured in this environment. Do not interpret the generated disk images or the host tests as a successful QEMU boot.

## Filesystem scope and limitations

- FAT32 mount validates BPB geometry, FAT capacity, volume bounds, root cluster and boot signature.
- WAL-backed operations include file create/write, mkdir, unlink/rmdir (empty directories), and same-directory rename for 8.3 short names.
- Long-filename creation and directory-chain expansion are not implemented yet. Cross-directory rename and non-empty directory deletion are rejected.
- The transaction engine has a small fixed WAL budget; an operation that exceeds it fails before commit.
- The WAL occupies partition-relative sectors 12–21. Test only on disposable images. Never run formatting or fault-injection tests against a real disk.

## Planned next work

1. Run the two-boot QEMU/OVMF acceptance test in an environment with QEMU and matching OVMF firmware, and archive actual serial logs.
2. Implement LFN creation and safe directory expansion within the WAL transaction model, then broaden consistency checks.
3. Expand user-program loading, syscall validation, process exit and fault handling only after storage boot/persistence acceptance is demonstrated.
