# LongOS 4.19

## Implemented in this increment

- FAT32 directory-chain expansion for short-name file creation and `mkdir` when no existing directory slot is available. A fresh cluster is zeroed, the previous tail is linked, both FAT copies are updated, and the directory entry is published in the same WAL transaction.
- New directory cluster reservations are excluded from regular-file data-cluster allocation, avoiding reuse of the cluster being appended to the directory.
- The operation fails closed if the complete sector set does not fit the existing `WAL_MAX_SECTORS=8` limit; no target sectors are published before WAL commit.
- Same-directory 8.3 rename remains one WAL transaction. The host crash-cut test verifies that exactly one of old/new names is visible after remount. Cross-directory and LFN rename remain deliberately rejected rather than partially applied.
- Host consistency validation checks FAT mirror equality, reachable directory/file chains, repeated/cyclic/cross-linked clusters, and allocated-but-unreachable orphan clusters. Negative tests inject a cycle, an orphan, and a FAT mirror mismatch and require rejection.

## Current limitations

- Directory growth is currently used for short 8.3 names and `mkdir`; LFN creation still requires a contiguous run in an existing directory sector and fails closed if it cannot find one.
- WAL capacity remains eight target sectors. Operations whose metadata/data footprint exceeds that limit are rejected.
- Consistency graph scanning is currently host-test validation, not a complete runtime fsck command in the kernel.
- Rename remains limited to same-directory short 8.3 names. LFN and cross-directory rename are not implemented.

## Host tests

Run `sh tools/test_storage_host.sh`. The suite includes WAL fault injection, FAT32/VFS mutation and remount checks, directory-chain growth, rename failure cuts, FAT mirror consistency, and explicit cycle/orphan/mirror-corruption rejection.

## QEMU/OVMF two-boot acceptance

Run after installing QEMU and OVMF firmware:

```sh
python3 tools/build.py
OVMF_CODE=/path/to/OVMF_CODE.fd OVMF_VARS=/path/to/OVMF_VARS.fd \
LONGOS_QEMU_LOG_DIR="$PWD/artifacts/qemu-acceptance" \
sh tools/qemu_nvme_persistence_test.sh
```

The current execution environment does not have `qemu-system-x86_64`, and package-manager setup timed out. The test therefore remains **BLOCKED / NOT VERIFIED** here: no real QEMU serial logs were collected, and NVMe discovery, writable WAL mount/recovery, and reboot persistence are not claimed as passed. The script retains serial logs and disposable images when run in a working QEMU+OVMF environment.

## Safety

Use disposable test images only. Do not run WAL formatting, fault injection, or persistence tests against real disks containing important data.
