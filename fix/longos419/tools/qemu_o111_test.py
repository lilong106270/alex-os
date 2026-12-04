#!/usr/bin/env python3
"""QEMU o111 probe (P6b step 1): plain byte flow over a named AF_UNIX
stream connection (probe140). Diagnoses/fixes the o110 run-1 stall:
1-byte and 5000-byte exchanges both directions, before and after an
SCM_RIGHTS memfd pass on the same connection."""
import os, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from qemu_o138smp_test import Boot, check, checks  # reuse the boot harness


def main():
    import qemu_o138smp_test as base
    HERE = os.path.dirname(os.path.abspath(__file__))
    ROOT = os.path.dirname(HERE)
    TMP = base.TMP
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw", "--size-mb", "1024"])
    print(f"ext2 disk: {TMP}/ext2-data.raw", flush=True)
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO111,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        check("MOUNTED", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 180))
        m = len(b.serial())
        b.type_text("lxrun /p140\n")
        ok_done = b.wait_for("P140 DONE", 600, m)
        seg = b.serial()[m:]
        check("PROBE_DONE", ok_done)
        check("ALL_OK", "P140 DONE OK" in seg)
        check("NO_TIMEOUT", "timeout" not in seg)
        check("NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()
    print(f"O111 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
