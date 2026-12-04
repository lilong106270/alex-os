#!/usr/bin/env python3
"""QEMU o128 probe158: synth stdio close + PROT_NONE flock isolation."""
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
    b = Boot(drives(), "p158")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        b.type_text("lxrun /p158\n")
        ok = b.wait_for("P158 DONE", 240)
        print("DONE:", ok, flush=True)
        s = b.serial()
        i = s.rfind("open rdonly")
        print(s[i:i+1600] if i >= 0 else s[-1600:], flush=True)
        return 0 if ok else 1
    finally:
        b.stop()

if __name__ == "__main__":
    sys.exit(main())
