#!/usr/bin/env python3
"""Produce an install media image from the CURRENT build/BOOTX64.EFI
using the installer's own Phase-0 flow (same as o55): boot the
standard boot disk + a data disk + a blank 448 MiB disk, run
`install <id> confirm` in the guest, and the blank disk becomes a
bootable install media. Used for the LONGOS_DIAG_INPUT build; the
result is copied to results/AlexOS-6.9-diag-input.img."""
import os, shutil, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qemu_o55_test as O

def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "/tmp/diag-media.raw"
    subprocess.check_call(["python3", os.path.join(O.HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(O.ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{O.TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(O.HERE, "make_nvme_test_disk.py"),
                           "--out", f"{O.TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
    with open(f"{O.TMP}/media.raw", "wb") as f:
        f.truncate(448 * 1024 * 1024)
    b = O.Boot("D", [
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={O.TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={O.TMP}/nvme-data.raw",
        "-drive", f"if=none,id=d2,format=raw,file={O.TMP}/media.raw",
        "-device", "nvme,serial=LONGOSDIAG,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "nvme-ns,drive=d2,bus=nv0,nsid=2",
    ])
    try:
        assert b.wait_for("[NVMe STORAGE] READY", 180), "no READY"
        assert b.wait_for("[SELFIMG] captured", 30), "no SELFIMG"
        m = len(b.serial())
        b.type_text("install\n")
        assert b.wait_for("[INSTALL] disk id=", 40, m), "no disk list"
        disks = O.parse_disks(b.serial()[m:])
        tgt = [d for d in disks if not d[2] and d[1] == O.MEDIA_SECS]
        assert len(tgt) == 1, f"media disk not found: {disks}"
        mid = tgt[0][0]
        m = len(b.serial())
        b.type_text(f"install {mid} confirm\n")
        assert b.wait_for(f"[INSTALL] PASS id={mid:08X}", 240, m), "install failed"
    finally:
        b.stop()
    shutil.copyfile(f"{O.TMP}/media.raw", out)
    print("DIAG MEDIA OK:", out)

if __name__ == "__main__":
    main()
