#!/usr/bin/env python3
"""o66c isolation: spawn toybox directly (no fork) on the o66 disk.
Distinguishes 'fork+exec broken' from 'this disk/tree broken'."""
import os, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
os.environ["ANDROID_DISK_PS"] = "1"
from qemu_o66_test import Boot, TMP  # noqa: E402

ROOT = os.path.dirname(HERE)


def main():
    tree = os.environ.get("ANDROID_TREE", os.path.expanduser("~/workspace/.scratch-a2/bionic"))
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_android_disk.py"),
                           "--root", tree, "--out", f"{TMP}/android-data.raw"])
    b = Boot([
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/android-data.raw",
        "-device", "nvme,serial=LONGOSO60,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
    ])
    try:
        print("MOUNTED:", b.wait_for("[NVMe STORAGE] READY: GPT/FAT32/WAL writable", 180), flush=True)
        time.sleep(30)
        m = len(b.serial())
        b.type_text("lxrun /system/bin/toybox echo hello\n")
        ok = b.wait_for("hello", 240, m)
        print("TOYBOX-ECHO-SEEN:", ok, flush=True)
        time.sleep(5)
        ser = b.serial()[m:]
        print("faults:", ser.count("[FAULT]"), "faultkills:", ser.count("faultkill"), flush=True)
    finally:
        b.stop()
    print("O66C DONE", flush=True)


if __name__ == "__main__":
    main()
