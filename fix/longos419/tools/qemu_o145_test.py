#!/usr/bin/env python3
"""QEMU o145: probe173 mount namespace (bind table) semantics; completion = P173 DONE in serial."""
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
    b = Boot(drives(), "o145")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        b.type_text("lxrun /p173\n")
        dl = time.time() + 300
        done = False
        while time.time() < dl:
            if "P173 DONE" in b.serial():
                done = True; break
            time.sleep(2)
        time.sleep(3)
        s = b.serial()
        print("DONE:", done, flush=True)
        lines = [ln for ln in s.splitlines() if ln.startswith("P173 ")]
        print("\n".join(lines), flush=True)
        fails = [ln for ln in lines if " FAIL" in ln]
        print("P173-FAILS:", len(fails), flush=True)
        return 0 if done and not fails else 1
    finally:
        b.stop()

if __name__ == "__main__":
    sys.exit(main())
