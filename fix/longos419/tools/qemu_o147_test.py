#!/usr/bin/env python3
"""QEMU o147: svc service manager. Boot; the serial must tell the
flaky story ([SVC] start/exit code=3 twice, then exit code=0 and
no further restart) with the sleeper started; then lxrun /p175
verifies the on-disk side effects. Completion = SVCK DONE."""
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
    b = Boot(drives(), "o147")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        dl = time.time() + 420
        story = False
        while time.time() < dl:
            s = b.serial()
            if (s.count("[SVC] exit flaky code=00000003") >= 2
                    and "[SVC] exit flaky code=00000000" in s
                    and "[SVC] start sleeper" in s):
                story = True
                break
            time.sleep(3)
        print("STORY:", story, flush=True)
        # give any erroneous extra restart a chance to appear, then check none did
        time.sleep(8)
        s = b.serial()
        starts = s.count("[SVC] start flaky")
        print("FLAKY-STARTS:", starts, flush=True)
        b.type_text("lxrun /p175\n")
        dl = time.time() + 300
        done = False
        while time.time() < dl:
            if "SVCK DONE" in b.serial():
                done = True; break
            time.sleep(2)
        time.sleep(3)
        s = b.serial()
        print("DONE:", done, flush=True)
        lines = [ln for ln in s.splitlines() if ln.startswith("SVCK ")]
        print("\n".join(lines), flush=True)
        fails = [ln for ln in lines if " FAIL" in ln]
        print("SVCK-FAILS:", len(fails), flush=True)
        ok = story and starts == 3 and done and not fails
        return 0 if ok else 1
    finally:
        b.stop()

if __name__ == "__main__":
    sys.exit(main())
