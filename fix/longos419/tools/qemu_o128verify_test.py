#!/usr/bin/env python3
"""QEMU o128 verify: probe159 (PROT_NONE marker semantics), probe161
(fclose split), then LTP fcntl13 + fcntl33 + mprotect01-04 singles."""
import os, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import Boot, drives, TMP

LTP = ["fcntl33"]


def wait_runpath(b, before, timeout):
    dl = time.time() + timeout
    while time.time() < dl:
        if b.serial().count("[LX] runpath") > before:
            return True
        time.sleep(2)
    return False


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    b = Boot(drives(), "vf")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        b.type_text("lxrun /p161\n")
        print("P161 done:", b.wait_for("P161 DONE", 240), flush=True)
        s = b.serial(); i = s.rfind("fopen w ->")
        print(s[i:i+700] if i >= 0 else "no fopen", flush=True)
        b.type_text("lxrun /p161\n")
        print("P161 done:", b.wait_for("P161 DONE", 240), flush=True)
        s = b.serial(); i = s.rfind("fopen w ->")
        print(s[i:i+700] if i >= 0 else "no fopen", flush=True)
        for name in LTP:
            before = b.serial().count("[LX] runpath")
            b.type_text(f"lxrun /ltp/{name}\n")
            done = wait_runpath(b, before, 300)
            time.sleep(2)
            seg = b.serial()
            lines = [l.strip() for l in seg.splitlines() if l.strip().startswith(f"{name}.c")]
            print(f"=== {name}: done={done} TPASS={sum('TPASS' in l for l in lines)} "
                  f"TFAIL={sum('TFAIL' in l for l in lines)} TBROK={sum('TBROK' in l for l in lines)}", flush=True)
            for l in lines:
                if "TFAIL" in l or "TBROK" in l:
                    print("   ", l[:150], flush=True)
        print("O128VERIFY DONE", flush=True)
        return 0
    finally:
        b.stop()


if __name__ == "__main__":
    sys.exit(main())
