#!/usr/bin/env python3
"""QEMU o111c isolation #2: probe142 poll() timeout accounting on a
named AF_UNIX connection (modes 1/2/3), watching elapsed times and
kernel faults."""
import os, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from qemu_o138smp_test import Boot, check, checks
import qemu_o138smp_test as base


def main():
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
        "-device", "nvme,serial=LONGOSO111C,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        check("MOUNTED", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 180))
        for mode in (1, 2, 3):
            m = len(b.serial())
            b.type_text(f"lxrun /p142 {mode}\n")
            ok = b.wait_for(f"P142 M{mode} DONE", 300, m)
            seg = b.serial()[m:]
            check(f"M{mode}_DONE", ok)
            check(f"M{mode}_OK", f"P142 M{mode} DONE OK" in seg)
            check(f"M{mode}_NO_KFAULT", "kernel fault" not in seg)
    finally:
        b.stop()
    print(f"O111C RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
