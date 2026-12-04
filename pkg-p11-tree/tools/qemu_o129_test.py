#!/usr/bin/env python3
"""QEMU o129: probe164 write-through hardening; completion = P164 DONE in serial."""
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
    b = Boot(drives(), "o129")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        before = b.serial().count("[LX] runpath")
        b.type_text("lxrun /p164\n")
        dl = time.time() + 600
        done = False
        while time.time() < dl:
            s = b.serial()
            if "P164 DONE" in s:
                done = True; break
            time.sleep(2)
        time.sleep(3)
        s = b.serial()
        print("RUNPATH-ADVANCED:", s.count("[LX] runpath") > before, flush=True)
        print("DONE:", done, flush=True)
        lines = [ln for ln in s.splitlines() if ln.startswith("P164 ")]
        print("\n".join(lines), flush=True)
        fails = [ln for ln in lines if " FAIL" in ln]
        print("P164-FAILS:", len(fails), flush=True)
        return 0
    finally:
        b.stop()

if __name__ == "__main__":
    sys.exit(main())
