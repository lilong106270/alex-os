# Building Alex OS

Alex OS is a from-scratch desktop operating system (kernel, system services,
GUI, browser — all in-tree). This document gets a fresh clone to a bootable
build.

## Layout

- `fix/longos419/` — the current development tree (P11-fix27 baseline).
  Start here.
- `pkg-p11-tree/` — the packaging tree used to cut install/update images.
- `source/` — historical trees, kept for reference.
- `docs/o152-hunt-checkpoint.md` — the running engineering log of the
  low-frequency halt investigation (in Chinese).
- `PROGRESS.md` — auto-synced progress snapshot; do not hand-edit.

## Host requirements

Ubuntu 24.04 (x86_64). Run `./setup-toolchain.sh`, which installs:
clang, lld, qemu-system-x86, ovmf, musl-tools, python3.

## Build

```sh
cd fix/longos419
python3 tools/build.py        # produces build/BOOTX64.EFI
```

Test probes under `tools/probe*.c` are built with `musl-gcc -static`.
Regression suites are the `regress_*.sh` scripts at the repo root and in
`fix/longos419/tools/`.

## Run / acceptance

The EFI boots under QEMU/OVMF (`-bios OVMF.fd`, pflash order: CODE first,
VARS second). Project acceptance standard: results count when run under
KVM on real host hardware, not under TCG emulation.

## Signing keys

`tools/release_key.pem` is intentionally NOT in this repository. Package
and update signing uses an Ed25519 key; generate your own development key
with `tools/build_ed25519.py` — never commit a private key.

## Fonts

`tools/NotoSansCJKsc-subset.ttf` is a subset of Noto Sans CJK SC
(© Google Inc., licensed under the SIL Open Font License 1.1), used by
`tools/build_cjk_font.py` to generate the in-kernel CJK font tables.

## License

Apache-2.0 — see `LICENSE`. The font above remains under its own license.
