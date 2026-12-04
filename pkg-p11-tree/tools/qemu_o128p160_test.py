#!/usr/bin/env python3
"""QEMU o128 probe159+160 re-run after the lx_buf_denied rsv-first fix."""
import os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import Boot, drives, TMP

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    b = Boot(drives(), "p160")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        b.type_text("lxrun /p159\n")
        print("P159:", b.wait_for("P159 DONE", 240), flush=True)
        b.type_text("lxrun /p160\n")
        print("P160:", b.wait_for("P160 DONE", 240), flush=True)
        s = b.serial()
        i = s.rfind("pg=")
        print(s[i:i+1500] if i >= 0 else s[-1500:], flush=True)
        return 0
    finally:
        b.stop()

if __name__ == "__main__":
    sys.exit(main())
