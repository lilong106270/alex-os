#!/usr/bin/env python3
"""QEMU o126: clone3 acceptance - guest probe156 prints ok/FAIL
lines and a final P156 PASS/FAIL; harness surfaces every line."""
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
    b = Boot(drives(), "c3")
    try:
        ok = b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240)
        print("READY:", ok, flush=True)
        b.type_text("lxrun /p156\n")
        done = b.wait_for("P156 ", 420)
        print("P156_RAN:", done, flush=True)
        s = b.serial()
        keep = []
        for ln in s.splitlines():
            ln = ln.strip()
            if ln.startswith(("ok:", "FAIL:", "info:", "P156")):
                keep.append(ln)
        for ln in keep:
            print("GUEST", ln, flush=True)
        npass = sum(1 for ln in keep if ln.startswith("ok:"))
        nfail = sum(1 for ln in keep if ln.startswith("FAIL:"))
        print(f"O126 RESULT: {'PASS' if 'P156 PASS' in s and nfail == 0 else 'FAIL'} (ok={npass} fail={nfail})", flush=True)
        return 0 if ("P156 PASS" in s and nfail == 0) else 1
    finally:
        b.stop()


if __name__ == "__main__":
    sys.exit(main())
