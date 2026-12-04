#!/usr/bin/env python3
"""QEMU o128 diag: run the o120-failing fcntl LTP tests singly in
one boot and extract each test's verdict lines (batch results in
this family have a long history of cross-test contamination)."""
import os, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import Boot, drives, TMP

TESTS = ["fcntl05", "fcntl12", "fcntl13", "fcntl27", "fcntl33", "fcntl35", "fcntl14"]


def wait_exit(b, mark, timeout):
    dl = time.time() + timeout
    while time.time() < dl:
        if "[LX] exit code=" in b.serial()[mark:]:
            return True
        time.sleep(2)
    return False


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    b = Boot(drives(), "fc")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        for name in TESTS:
            mark = len(b.serial())
            b.type_text(f"lxrun /ltp/{name}\n")
            done = wait_exit(b, mark, 300)
            seg = b.serial()[mark:]
            tp = seg.count("TPASS"); tf = seg.count("TFAIL"); tb = seg.count("TBROK"); tc = seg.count("TCONF")
            print(f"=== {name}: done={done} TPASS={tp} TFAIL={tf} TBROK={tb} TCONF={tc}", flush=True)
            shown = 0
            for ln in seg.splitlines():
                ls = ln.strip()
                if ("TFAIL" in ls or "TBROK" in ls) and shown < 6:
                    print("   ", ls[:150], flush=True)
                    shown += 1
        print("O128DIAG DONE", flush=True)
        return 0
    finally:
        b.stop()


if __name__ == "__main__":
    sys.exit(main())
