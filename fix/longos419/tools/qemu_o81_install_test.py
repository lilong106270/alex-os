#!/usr/bin/env python3
"""O81 installer acceptance: install onto a blank NVMe ns2 from the
running system, then boot the installed disk standalone.

Phase A: standard system (IDE ESP + NVMe ns1 FAT32/WAL data disk) with
a blank 320 MiB ns2 attached. The installer must refuse the running
system disk (id 1) and succeed on ns2 (id 2) - since o81 the data
partition it lays down is ext2 (ext2_format in the installer).
Phase B: the installed image boots standalone (its own ESP on IDE, its
data partition as NVMe ns1): the kernel must mount it as GPT/ext2
writable and storagetest must PASS.
Host side: the data partition carved out of the target image must be
e2fsck-clean with only lost+found in the root (the installer's seed
file is created, verified and unlinked during provisioning).
"""
import os, struct, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import qemu_o81_test as base

ROOT = os.path.dirname(HERE)
TMP = base.TMP
checks = []


def check(name, ok):
    checks.append(bool(ok))
    print(f"{name}: {bool(ok)}", flush=True)


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                           "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
    with open(f"{TMP}/target.raw", "wb") as fh:
        fh.truncate(320 * 1024 * 1024)

    # ---- Phase A: install onto blank ns2 ----
    b = base.Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-drive", f"if=none,id=d2,format=raw,file={TMP}/target.raw",
        "-device", "nvme,serial=LONGOSO81I,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "nvme-ns,drive=d2,bus=nv0,nsid=2",
    ])
    try:
        check("A_MOUNTED", b.wait_for("[NVMe STORAGE] READY", 180))
        m = len(b.serial())
        b.type_text("install\n")
        check("A_DISK_LIST", b.wait_for("[INSTALL] disk id=00000002", 120, m))
        m = len(b.serial())
        b.type_text("install 1 confirm\n")
        check("A_REFUSAL", b.wait_for("[INSTALL] FAIL refused: that is the running system disk", 120, m))
        m = len(b.serial())
        b.type_text("install 2 confirm\n")
        check("A_INSTALL_PASS", b.wait_for("[INSTALL] PASS id=00000002", 600, m))
    finally:
        b.stop()

    # ---- Host side: carve the data partition out and fsck it ----
    with open(f"{TMP}/target.raw", "rb") as fh:
        fh.seek(2 * 512)
        entries = fh.read(2 * 128)
    first_lba, last_lba = struct.unpack_from("<QQ", entries, 128 + 32)
    part_bytes = (last_lba - first_lba + 1) * 512
    with open(f"{TMP}/target.raw", "rb") as fh:
        fh.seek(first_lba * 512)
        part = fh.read(part_bytes)
    with open(f"{TMP}/data-part.img", "wb") as fh:
        fh.write(part)
    print(f"data partition: lba {first_lba}..{last_lba} ({part_bytes} bytes)", flush=True)
    r = subprocess.run(["e2fsck", "-n", f"{TMP}/data-part.img"],
                       capture_output=True, text=True)
    print(r.stdout.strip().splitlines()[-1] if r.stdout.strip() else "(no e2fsck output)", flush=True)
    check("HOST_E2FSCK_CLEAN", r.returncode == 0)
    r = subprocess.run(["debugfs", "-R", "ls /", f"{TMP}/data-part.img"],
                       capture_output=True, text=True)
    listing = r.stdout
    print(f"debugfs ls /: {listing.strip()}", flush=True)
    check("HOST_ROOT_ONLY_LAF", "lost+found" in listing and "ALEXOS.TXT" not in listing)

    # ---- Phase B: boot the installed disk standalone ----
    subprocess.check_call(["cp", f"{TMP}/target.raw", f"{TMP}/target-bootcopy.raw"])
    b = base.Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/target-bootcopy.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/target.raw",
        "-device", "nvme,drive=d1,serial=LONGOSO81IDATA",
    ])
    try:
        check("B_EXT2_MOUNT", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 180))
        m = len(b.serial())
        b.type_text("storagetest\n")
        check("B_STORETEST", b.wait_for("[NVMe STORAGE TEST] PASS", 180, m))
        check("B_NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()

    print(f"O81-INSTALL RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
