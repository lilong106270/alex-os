#!/usr/bin/env python3
"""QEMU o128: fcntl33 alone, completion keyed on runpath delta."""
import os, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import Boot, drives, TMP

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    b = Boot(drives(), "f17")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        before = b.serial().count("[LX] runpath")
        b.type_text("lxrun /ltp/fcntl17\n")
        dl = time.time() + 600
        done = False
        while time.time() < dl:
            if b.serial().count("[LX] runpath") > before:
                done = True; break
            time.sleep(2)
        time.sleep(3)
        print("DONE:", done, flush=True)
        s = b.serial()
        i = s.find("LTP version")
        print(s[i:i+2500] if i >= 0 else s[-2500:], flush=True)
        return 0
    finally:
        b.stop()

if __name__ == "__main__":
    sys.exit(main())
