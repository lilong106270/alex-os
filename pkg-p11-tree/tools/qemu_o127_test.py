#!/usr/bin/env python3
"""QEMU o127: clock_gettime02 EINVAL + CPU-time semantics.
Runs probe157, then the real LTP clock_gettime02 and clock_gettime01.
This LTP build has no time64 variant (see o127-report): 02 runs one
variant (10 cases, one Summary), 01 runs two variants under one
Summary (16 cases). Completion is tracked by counting Summary blocks."""
import os, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from qemu_o124_test import Boot, drives, TMP


def wait_summaries(b, n, timeout):
    dl = time.time() + timeout
    while time.time() < dl:
        if b.serial().count("Summary:") >= n:
            return True
        time.sleep(2)
    return False


def slice_verdict(text, label):
    tp = text.count("TPASS")
    tf = text.count("TFAIL")
    tb = text.count("TBROK")
    print(f"LTP {label}: TPASS={tp} TFAIL={tf} TBROK={tb}", flush=True)
    return tp, tf, tb


def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(os.path.dirname(HERE), "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{TMP}/ext2-data.raw"])
    b = Boot(drives(), "cg")
    try:
        ok = b.wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240)
        print("READY:", ok, flush=True)
        b.type_text("lxrun /p157\n")
        b.wait_for("P157 ", 240)
        s1 = b.serial()
        for ln in s1.splitlines():
            ln = ln.strip()
            if ln.startswith(("ok:", "FAIL:", "info:", "P157")):
                print("GUEST", ln, flush=True)
        p157_ok = "P157 PASS" in s1

        mark = len(b.serial())
        b.type_text("lxrun /ltp/clock_gettime02\n")
        done2 = wait_summaries(b, 1, 600)
        print("CGT02 variants done:", done2, flush=True)
        s2 = b.serial()[mark:]
        tp2, tf2, tb2 = slice_verdict(s2, "clock_gettime02 (10 cases x 1 variant)")

        mark = len(b.serial())
        base = b.serial().count("Summary:")
        b.type_text("lxrun /ltp/clock_gettime01\n")
        done1 = wait_summaries(b, base + 1, 900)
        print("CGT01 variants done:", done1, flush=True)
        s3 = b.serial()[mark:]
        tp1, tf1, tb1 = slice_verdict(s3, "clock_gettime01 (8 clocks x 2 variants, 1 Summary)")

        good = (p157_ok and done2 and done1 and tf2 == 0 and tb2 == 0 and tp2 >= 10
                and tf1 == 0 and tb1 == 0 and tp1 >= 16)
        print(f"O127 RESULT: {'PASS' if good else 'FAIL'} (p157={p157_ok})", flush=True)
        return 0 if good else 1
    finally:
        b.stop()


if __name__ == "__main__":
    sys.exit(main())
