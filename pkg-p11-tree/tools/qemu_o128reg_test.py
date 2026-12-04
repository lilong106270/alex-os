#!/usr/bin/env python3
"""QEMU o128 diag round 2: re-verify the five fixed fcntl tests and
run fcntl35/fcntl14 with completion keyed on the per-lxrun
'[LX] runpath' line (plain '[LX] exit' lines also come from LTP
children and fooled round 1 into skipping the last two tests)."""
import os, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import Boot, drives, TMP

TESTS = [("fcntl24", 240), ("fcntl25", 240), ("fcntl26", 240), ("fcntl32", 240), ("fcntl17", 240)]


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    b = Boot(drives(), "fc4")
    try:
        print("READY:", b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        for name, cap in TESTS:
            before = b.serial().count("[LX] runpath")
            b.type_text(f"lxrun /ltp/{name}\n")
            dl = time.time() + cap
            done = False
            while time.time() < dl:
                if b.serial().count("[LX] runpath") > before:
                    done = True
                    break
                time.sleep(2)
            time.sleep(3)   # let trailing verdict lines flush
            seg = b.serial()
            tp = seg.count(f"{name}.c")  # not a verdict count; see below
            print(f"=== {name}: done={done}", flush=True)
            shown = 0
            for ln in seg.splitlines():
                ls = ln.strip()
                if ls.startswith(f"{name}.c") and ("TFAIL" in ls or "TBROK" in ls) and shown < 6:
                    print("   ", ls[:150], flush=True)
                    shown += 1
            # per-test verdict totals from its own file's lines
            lines = [l for l in seg.splitlines() if l.strip().startswith(f"{name}.c")]
            print(f"    verdicts: TPASS={sum('TPASS' in l for l in lines)} "
                  f"TFAIL={sum('TFAIL' in l for l in lines)} "
                  f"TBROK={sum('TBROK' in l for l in lines)} "
                  f"TCONF={sum('TCONF' in l for l in lines)}", flush=True)
        print("O128DIAG2 DONE", flush=True)
        return 0
    finally:
        b.stop()


if __name__ == "__main__":
    sys.exit(main())
