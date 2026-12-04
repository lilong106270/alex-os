#!/usr/bin/env python3
"""o66i: cross-fire - toybox exec (A) vs mapcheck exec (B), back-to-back."""
import os, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
os.environ["ANDROID_DISK_MC"] = "1"
os.environ["ANDROID_DISK_FE3"] = "1"
from qemu_o66_test import Boot, TMP  # noqa: E402

ROOT = os.path.dirname(HERE)


def main():
    tree = os.environ.get("ANDROID_TREE", os.path.expanduser("~/workspace/.scratch-a2/bionic"))
    subprocess.check_call(["musl-gcc", "-static", "-O2", "-o",
                           os.path.join(tree, "system/bin/forkexec3"),
                           os.path.join(HERE, "forkexec3.c")])
    subprocess.check_call(["musl-gcc", "-static", "-O2", "-o",
                           os.path.join(tree, "system/bin/mapcheck"),
                           os.path.join(HERE, "mapcheck.c")])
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
        b.type_text("lxrun /system/bin/forkexec3 4\n")
        print("FE3-DONE-SEEN:", b.wait_for("FE3-DONE", 900, m), flush=True)
        ser = b.serial()
        import re
        print("pairs:", re.findall(r"FE3-PAIR \d+ sa=([0-9a-f]+) sb=([0-9a-f]+)", ser), flush=True)
        print("mcbad:", ser.count("MC-BAD"), flush=True)
        print("fips:", ser.count("FIPS integrity test failed"), flush=True)
    finally:
        b.stop()
    print("O66I DONE", flush=True)


if __name__ == "__main__":
    main()
