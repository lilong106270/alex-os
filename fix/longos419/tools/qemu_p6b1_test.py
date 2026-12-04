#!/usr/bin/env python3
"""QEMU P6b step 1: Wayland protocol skeleton round-trip (wtest).
Compositor child binds /wayland-0 and answers get_registry + sync;
client parent prints every global + callback done."""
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
        "-device", "nvme,serial=LONGOSP6B1,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        check("MOUNTED", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 180))
        m = len(b.serial())
        b.type_text("lxrun /wtest\n")
        ok = b.wait_for("WTEST DONE", 300, m)
        seg = b.serial()[m:]
        check("DONE", ok)
        for iface in ("wl_compositor", "wl_shm", "wl_seat", "xdg_wm_base"):
            check(f"GLOBAL_{iface}", f"WTEST GLOBAL" in seg and iface in seg)
        check("CALLBACK_DONE", "WTEST CALLBACK DONE" in seg)
        check("OK", "WTEST DONE OK" in seg)
        check("NO_KFAULT", "kernel fault" not in seg)
    finally:
        b.stop()
    print(f"P6B1 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
